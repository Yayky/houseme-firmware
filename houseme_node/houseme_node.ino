// HouseMe! node firmware: one sketch for the room 1, common area and entrance boards.
// Pick the board in node_config.h, put the Wi-Fi and broker details in secrets.h, flash.
//
// What it does (DESIGN.md 5):
//   - reads its sensors every 2 s, averages them, and sends a reading every 10 s
//   - decides its own lights; they keep working when Wi-Fi or the broker is down
//   - keeps up to an hour of readings in memory while offline and sends them with their
//     original times when the connection is back; reports how many it had to drop
//   - a reading outside a sane range is left out and listed under "faults", never invented
//
// MQTT topics: houseme/blockA/<node>/<reading>  (node = room1 | common | entrance)
//   climate  {"room","ts","temp_c","rh_pct","pressure_hpa","surface_c"}
//   leak     {"room","ts","leak_raw","wet"}
//   motion   {"room","ts","motion":true}                      (common area, once PIRs exist)
//   light    {"room","ts","on","rgb"}            retained     (rooms, common area)
//   entry    {"room","ts","uid","granted"}                    (entrance)
//   solar    {"room","ts","panel_v","panel_mw"}               (entrance)
//   camera/meta {"room","ts","uid","bytes"} then camera = the JPEG itself (entrance, on every card)
//   status   {"room","online",...}               retained, "online":false is the last will
// Commands in: houseme/blockA/<node>/light/set  "on" | "off" | "#RRGGBB"
//
// Serial monitor 115200 baud: every sensor prints PASS/FAIL at start-up, every message is echoed.
#include <WiFi.h>
#include <PubSubClient.h>
#include <time.h>
#include <sys/time.h>
#include "node_config.h"
#if defined(HOUSEME_USB_TELEMETRY)
#define MQTT_TLS 0
#elif __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy secrets.example.h to secrets.h and fill it in"
#endif

#if MQTT_TLS
#include <WiFiClientSecure.h>
WiFiClientSecure net;
#else
WiFiClient net;
#endif
PubSubClient mqtt(net);

#if HAS_BME
#include <Wire.h>
#include <Adafruit_BME280.h>
Adafruit_BME280 bme;
bool bmeOk = false;
#endif
#if HAS_DS18B20
#include <OneWire.h>
#include <DallasTemperature.h>
OneWire oneWire(PIN_1W);
DallasTemperature ds(&oneWire);
#endif
#if HAS_RC522
#include <SPI.h>
#include <MFRC522.h>
MFRC522 rfid(PIN_SS, PIN_RST);
#endif

#define TOPIC(x) "houseme/blockA/" NODE_TOPIC "/" x

// ------------------------------------------------------------------ outage buffer
enum Kind : uint8_t { K_CLIMATE, K_LEAK, K_SOLAR, K_ENTRY, K_MOTION };
const char *const KIND_TOPIC[] = {TOPIC("climate"), TOPIC("leak"), TOPIC("solar"), TOPIC("entry"), TOPIC("motion")};

struct Sample {
  time_t ts;        // 0 = clock not set when it was taken
  uint32_t up;      // seconds since boot, sent instead when ts is unknown
  uint32_t eventId; // links an entry event to its camera burst
  Kind kind;
  uint8_t ok;       // bit i set = v[i] passed its range check
  float v[4];
  char uid[30];
};

const int QCAP = 760;   // one hour: two readings per 10 s plus room for card swipes
Sample *q = nullptr;
int qHead = 0, qLen = 0;
uint32_t dropped = 0;

static bool clockSet() { return time(nullptr) > 1700000000; }
#ifdef HOUSEME_USB_TELEMETRY
static uint32_t lastUsbSync = 0;
#endif

static Sample newSample(Kind k) {
  Sample s = {};
  s.ts = clockSet() ? time(nullptr) : 0;
  s.up = millis() / 1000;
  s.kind = k;
  return s;
}

static void push(const Sample &s) {
  if (qLen == QCAP) { qHead = (qHead + 1) % QCAP; qLen--; dropped++; }   // drop the oldest
  q[(qHead + qLen) % QCAP] = s;
  qLen++;
}

static String iso(time_t t) {
  char b[24];
  strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
  return b;
}

static String head(time_t ts, uint32_t up) {
  String j = "{\"room\":\"" ROOM_ID "\"";
  if (ts) j += ",\"ts\":\"" + iso(ts) + "\"";
  else j += ",\"ts\":null,\"uptime_s\":" + String(up);   // flagged, the server records arrival time
  return j;
}

static void field(String &j, const Sample &s, int i, const char *key, int dp) {
  if (s.ok & (1 << i)) { j += ",\""; j += key; j += "\":"; j += String(s.v[i], dp); }
}

static String toJson(const Sample &s) {
  String j = head(s.ts, s.up), faults;
  switch (s.kind) {
    case K_CLIMATE:
      field(j, s, 0, "temp_c", 2); field(j, s, 1, "rh_pct", 1); field(j, s, 2, "pressure_hpa", 1);
      if (HAS_BME && (s.ok & 7) != 7) faults += "\"bme280\"";
      if (HAS_DS18B20) {
        field(j, s, 3, "surface_c", 2);
        if (!(s.ok & 8)) faults += String(faults.length() ? "," : "") + "\"ds18b20\"";
      }
      break;
    case K_LEAK:
      j += ",\"leak_raw\":" + String((int)s.v[0]) + ",\"wet\":" + (s.v[0] > LEAK_WET ? "true" : "false");
      break;
    case K_SOLAR:
      field(j, s, 0, "panel_v", 2); field(j, s, 1, "panel_mw", 1);
      if ((s.ok & 3) != 3) faults += "\"solar\"";
      break;
    case K_ENTRY:
      j += ",\"uid\":\"" + String(s.uid) + "\",\"granted\":" + (s.v[0] > 0 ? "true" : "false");
      j += ",\"event_id\":" + String(s.eventId);
      break;
    case K_MOTION:
      j += ",\"motion\":true";
      break;
  }
  if (faults.length()) j += ",\"faults\":[" + faults + "]";
  return j + "}";
}

static void flush() {
#ifdef HOUSEME_USB_TELEMETRY
  for (int n = 0; n < 20 && qLen && clockSet() && millis() - lastUsbSync < 3000; n++) {
    Sample s = q[qHead];
    if (!s.ts) s.ts = time(nullptr) - (millis() / 1000 - s.up);
    String j = toJson(s);
    Serial.printf("HOUSEME %s %s\n", KIND_TOPIC[s.kind], j.c_str());
    qHead = (qHead + 1) % QCAP;
    qLen--;
  }
#else
  for (int n = 0; n < 20 && qLen && mqtt.connected(); n++) {
    const Sample &s = q[qHead];
    String j = toJson(s);
    if (!mqtt.publish(KIND_TOPIC[s.kind], j.c_str())) break;   // keep it, try again later
    Serial.printf("-> %s %s\n", KIND_TOPIC[s.kind], j.c_str());
    qHead = (qHead + 1) % QCAP;
    qLen--;
  }
#endif
}

// ------------------------------------------------------------------ lights
#if HAS_RGB
uint8_t rgb[3] = {255, 170, 80};     // warm white on a KY-016
bool lightOn = false, lightShown = true;
uint32_t lastMotion = 0;

static void publishLight() {
#ifdef HOUSEME_USB_TELEMETRY
  if (!clockSet() || millis() - lastUsbSync >= 3000) return;
#else
  if (!mqtt.connected()) return;
#endif
  char hex[8];
  snprintf(hex, sizeof hex, "#%02x%02x%02x", rgb[0], rgb[1], rgb[2]);
  String j = head(clockSet() ? time(nullptr) : 0, millis() / 1000) +
             ",\"on\":" + (lightOn ? "true" : "false") + ",\"rgb\":\"" + hex + "\"}";
#ifdef HOUSEME_USB_TELEMETRY
  Serial.printf("HOUSEME %s %s\n", TOPIC("light"), j.c_str());
#else
  mqtt.publish(TOPIC("light"), j.c_str(), true);
  Serial.printf("-> %s %s\n", TOPIC("light"), j.c_str());
#endif
}

static void lightTick() {
#if HAS_PIR
  if (lightOn && millis() - lastMotion > PIR_HOLD_MS) lightOn = false;
#endif
  static bool shown = false;
  static uint8_t shownRgb[3];
  if (lightShown && shown == lightOn && !memcmp(shownRgb, rgb, 3)) return;
  analogWrite(PIN_R, lightOn ? rgb[0] : 0);
  analogWrite(PIN_G, lightOn ? rgb[1] : 0);
  analogWrite(PIN_B, lightOn ? rgb[2] : 0);
  shown = lightOn;
  memcpy(shownRgb, rgb, 3);
  lightShown = true;
  publishLight();
}
#endif

static void onMessage(char *topic, byte *p, unsigned int n) {
  String m;
  for (unsigned i = 0; i < n; i++) m += (char)p[i];
  m.trim();
  m.toLowerCase();
  Serial.printf("<- %s %s\n", topic, m.c_str());
#if HAS_RGB
  if (m == "on") lightOn = true;
  else if (m == "off") lightOn = false;
  else if (m.length() == 7 && m[0] == '#') {
    long c = strtol(m.c_str() + 1, nullptr, 16);
    rgb[0] = c >> 16; rgb[1] = c >> 8; rgb[2] = c;
    lightOn = true;
  }
  lastMotion = millis();     // a manual "on" also gets the full hold time
  lightShown = false;
#endif
}

// ------------------------------------------------------------------ climate (every 2 s, averaged)
float sum[4];
int cnt[4];

static void readClimate() {
#if HAS_BME
  if (bmeOk) {
    float t = bme.readTemperature(), h = bme.readHumidity(), p = bme.readPressure() / 100.0;
    if (t > -30 && t < 60) { sum[0] += t; cnt[0]++; }
    if (h >= 0 && h <= 100) { sum[1] += h; cnt[1]++; }
    if (p > 870 && p < 1085) { sum[2] += p; cnt[2]++; }
  }
#endif
#if HAS_DS18B20
  float s = ds.getTempCByIndex(0);           // the conversion started 2 s ago
  if (s != DEVICE_DISCONNECTED_C && s != 85.0 && s > -30 && s < 60) { sum[3] += s; cnt[3]++; }
  ds.requestTemperatures();                  // non-blocking, ready by the next read
#endif
}

static void sendClimate() {
#if HAS_BME || HAS_DS18B20
  Sample s = newSample(K_CLIMATE);
  for (int i = 0; i < 4; i++) {
    if (cnt[i]) { s.v[i] = sum[i] / cnt[i]; s.ok |= 1 << i; }
    sum[i] = 0; cnt[i] = 0;
  }
  push(s);
#endif
#if HAS_BME
  if (!bmeOk) bmeOk = bme.begin(0x76) || bme.begin(0x77);   // plugged in late or came loose
#endif
}

// ------------------------------------------------------------------ leak probe, solar
#if HAS_LEAK
static void sendLeak() {
  digitalWrite(PIN_LEAK_PWR, HIGH);          // powered only while read, so it corrodes slowly
  delay(20);
  int raw = analogRead(PIN_ANALOG);
  digitalWrite(PIN_LEAK_PWR, LOW);
  Sample s = newSample(K_LEAK);
  s.v[0] = raw;
  s.ok = 1;
  push(s);
}
#endif

#if HAS_SOLAR
static void sendSolar() {
  uint32_t mv = 0;
  for (int i = 0; i < 32; i++) mv += analogReadMilliVolts(PIN_ANALOG);
  float v = mv / 32.0 / 1000.0 * SOLAR_DIVIDER;
  // The ADC reads ~0.14 V for anything below ~0.15 V on the pin; treat that floor as no output.
  if (v < 0.16 * SOLAR_DIVIDER) v = 0;
  Sample s = newSample(K_SOLAR);
  if (v >= 0 && v < 9) {
    s.v[0] = v;
    s.v[1] = v * v / SOLAR_LOAD_OHM * 1000.0;   // P = V^2 / R, in mW
    s.ok = 3;
  }
  push(s);
}
#endif

// ------------------------------------------------------------------ motion (common area)
#if HAS_PIR
static void pirTick() {
  static bool was = false;
  static uint32_t lastEvent = 0;
  bool now = digitalRead(PIN_PIR);
  if (now) {
    lastMotion = millis();
    if (!lightOn) { lightOn = true; lightShown = false; }   // no light sensor yet: always "dark enough"
  }
  if (now && !was && (!lastEvent || millis() - lastEvent > 5000)) {
    push(newSample(K_MOTION));
    lastEvent = millis();
  }
  was = now;
}
#endif

// ------------------------------------------------------------------ camera (VC0706 on UART2)
#if HAS_CAMERA
#ifdef HOUSEME_USB_TELEMETRY
#include <mbedtls/base64.h>
#endif
HardwareSerial &cam = Serial2;
bool camOk = false;

static bool camCmd(std::initializer_list<uint8_t> body, uint8_t *r, size_t expect) {
  while (cam.available()) cam.read();
  cam.write(0x56);
  cam.write((uint8_t)0x00);
  for (uint8_t b : body) cam.write(b);
  return cam.readBytes(r, expect) == expect && r[0] == 0x76 && r[1] == 0 && r[3] == 0;
}

static void camInit() {
  cam.setRxBufferSize(4096);
  cam.begin(38400, SERIAL_8N1, PIN_UART_RX, PIN_UART_TX);
  cam.setTimeout(1500);
  uint8_t r[9];
  camOk = camCmd({0x31, 0x05, 0x04, 0x01, 0x00, 0x19, 0x11}, r, 5) &&   // 320x240, applies after reset
          camCmd({0x26, 0x00}, r, 5);
  delay(3000);                                                          // boot text "VC0703 1.00 ... Init end"
  while (cam.available()) cam.read();
}

// Capture one JPEG. The caller owns the returned buffer.
static uint8_t *camCapture(uint32_t &n) {
  uint8_t r[9];
  if (!camCmd({0x36, 0x01, 0x00}, r, 5)) return nullptr;
  if (!camCmd({0x34, 0x01, 0x00}, r, 9)) {
    camCmd({0x36, 0x01, 0x03}, r, 5);
    return nullptr;
  }
  n = (uint32_t)r[5] << 24 | r[6] << 16 | r[7] << 8 | r[8];
  uint8_t *jpg = (n >= 4 && n < 60000) ? (uint8_t *)malloc(n) : nullptr;
  bool good = jpg != nullptr;
  for (uint32_t addr = 0; good && addr < n;) {
    uint32_t k = std::min<uint32_t>(1024, n - addr);
    while (cam.available()) cam.read();
    const uint8_t req[] = {0x56, 0x00, 0x32, 0x0C, 0x00, 0x0A,
                           (uint8_t)(addr >> 24), (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr,
                           (uint8_t)(k >> 24), (uint8_t)(k >> 16), (uint8_t)(k >> 8), (uint8_t)k, 0x00, 0x0A};
    cam.write(req, sizeof req);
    uint8_t hdr[5], tail[5];
    good = cam.readBytes(hdr, 5) == 5 && hdr[0] == 0x76 && hdr[3] == 0 &&
           cam.readBytes(jpg + addr, k) == k && cam.readBytes(tail, 5) == 5;
    addr += k;
  }
  camCmd({0x36, 0x01, 0x03}, r, 5);                                     // back to live video
  if (good && jpg[0] == 0xFF && jpg[1] == 0xD8) return jpg;
  free(jpg);
  return nullptr;
}

#ifdef HOUSEME_USB_TELEMETRY
struct CameraFrame {
  uint8_t *jpeg;
  uint32_t bytes;
  time_t timestamp;
  uint32_t uptime;
  uint32_t eventId;
  uint8_t shot;
};
static QueueHandle_t cameraFrames;
static QueueHandle_t cameraRequests;
static TaskHandle_t cameraWorker;

static void captureFrames(void *) {
  for (;;) {
    uint32_t eventId;
    xQueueReceive(cameraRequests, &eventId, portMAX_DELAY);
    const uint8_t shots = eventId ? 3 : 1;
    for (uint8_t shot = 1; shot <= shots; shot++) {
      CameraFrame frame = {};
      frame.timestamp = clockSet() ? time(nullptr) : 0;
      frame.uptime = millis() / 1000;
      frame.eventId = eventId;
      frame.shot = shot;
      frame.jpeg = camCapture(frame.bytes);
      if (frame.jpeg && xQueueSend(cameraFrames, &frame, pdMS_TO_TICKS(5000)) != pdTRUE) free(frame.jpeg);
    }
  }
}

static void usbCameraTick() {
  if (!cameraWorker || !clockSet() || millis() - lastUsbSync >= 3000) return;
  static uint32_t nextFrame = 0, offset = 0;
  static CameraFrame frame = {};
  if ((int32_t)(millis() - nextFrame) >= 0) {
    nextFrame = millis() + 10000;
    const uint32_t preview = 0;
    if (!uxQueueMessagesWaiting(cameraRequests)) xQueueSend(cameraRequests, &preview, 0);
  }
  if (!frame.jpeg && xQueueReceive(cameraFrames, &frame, 0) == pdTRUE) {
    offset = 0;
    time_t ts = frame.timestamp ? frame.timestamp : time(nullptr) - (millis() / 1000 - frame.uptime);
    String meta = head(ts, frame.uptime) + ",\"bytes\":" + String(frame.bytes);
    if (frame.eventId) meta += ",\"event_id\":" + String(frame.eventId) + ",\"shot\":" + String(frame.shot);
    meta += "}";
    Serial.printf("HOUSEME_FRAME %s\n", meta.c_str());
  }
  if (!frame.jpeg || Serial.availableForWrite() < 80) return;
  const size_t count = std::min<uint32_t>(48, frame.bytes - offset);
  unsigned char encoded[65];
  size_t encodedSize = 0;
  mbedtls_base64_encode(encoded, sizeof encoded, &encodedSize, frame.jpeg + offset, count);
  Serial.printf("HOUSEME_JPEG %.*s\n", (int)encodedSize, (const char *)encoded);
  offset += count;
  if (offset == frame.bytes) {
    free(frame.jpeg);
    frame.jpeg = nullptr;
  }
}
#else
static void camSnap(const char *uid) {
  uint32_t n = 0;
  uint8_t *jpg = camCapture(n);
  if (!jpg) Serial.printf("camera: picture failed (%lu bytes announced)\n", (unsigned long)n);
  else if (!mqtt.connected()) Serial.println("camera: picture taken but offline, not kept");
  else {
    String meta = head(clockSet() ? time(nullptr) : 0, millis() / 1000) +
                  ",\"uid\":\"" + uid + "\",\"bytes\":" + String(n) + "}";
    mqtt.publish(TOPIC("camera/meta"), meta.c_str());
    bool sent = mqtt.beginPublish(TOPIC("camera"), n, false) && mqtt.write(jpg, n) == n && mqtt.endPublish();
    Serial.printf("-> %s %s  JPEG %s\n", TOPIC("camera/meta"), meta.c_str(), sent ? "sent" : "FAILED");
  }
  free(jpg);
}
#endif
#endif

// ------------------------------------------------------------------ door LED, card reader, buzzer
#if HAS_DOOR
// Common anode LEDs light when the pin is LOW, so the level is flipped for them.
static void door(bool red, bool green) {
  int r = red ? 255 : 0, g = green ? DOOR_GREEN_LEVEL : 0;
  if (DOOR_COMMON_ANODE) { r = 255 - r; g = 255 - g; }
  analogWrite(PIN_R, r);
  analogWrite(PIN_G, g);
}
#endif
#if HAS_RC522
static void beep(int times, int ms) {
  for (int i = 0; i < times; i++) {
#if HAS_BUZZER
    digitalWrite(PIN_BUZZER, HIGH); delay(ms); digitalWrite(PIN_BUZZER, LOW);
#endif
    if (i + 1 < times) delay(ms);
  }
}

uint32_t doorUntil = 0;
bool closingBeepPending = false;
uint8_t denialFlashes = 0;
uint32_t nextDenialFlash = 0;

static void cardTick() {
  if (denialFlashes && (int32_t)(millis() - nextDenialFlash) >= 0) {
    door(--denialFlashes % 2 == 0, false);
    nextDenialFlash += 120;
  }
  if (closingBeepPending && (int32_t)(millis() - (doorUntil - 250)) >= 0) {
    closingBeepPending = false;
    beep(1, 120);
  }
  if (doorUntil && (int32_t)(millis() - doorUntil) >= 0) {
    door(true, false);
    doorUntil = 0;
  }
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) return;
  char uid[30] = "";
  for (byte i = 0; i < rfid.uid.size && i < 10; i++)
    snprintf(uid + strlen(uid), sizeof uid - strlen(uid), "%s%02X", i ? ":" : "", rfid.uid.uidByte[i]);
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();

  static char lastUid[30];
  static uint32_t lastT = 0;
  if (!strcmp(uid, lastUid) && millis() - lastT < 3000) return;    // same card still held there
  strcpy(lastUid, uid);
  lastT = millis();

  bool granted = false;
  for (const char *a : ALLOWED_UIDS) if (!strcasecmp(a, uid)) granted = true;
  Serial.printf("card %s %s\n", uid, granted ? "GRANTED" : "DENIED (add it to ALLOWED_UIDS in node_config.h)");
  door(!granted, granted);                                        // decided here, not on the server
  doorUntil = granted ? lastT + 2000 : 0;
  closingBeepPending = granted;
  denialFlashes = granted ? 0 : 6;
  nextDenialFlash = lastT + 120;

  Sample s = newSample(K_ENTRY);
  s.eventId = esp_random();
  if (!s.eventId) s.eventId = 1;
  strncpy(s.uid, uid, sizeof s.uid - 1);
  s.v[0] = granted;
  s.ok = 1;
  push(s);
#if HAS_CAMERA && defined(HOUSEME_USB_TELEMETRY)
  if (!granted && cameraWorker && xQueueSendToFront(cameraRequests, &s.eventId, 0) != pdTRUE)
    Serial.println("camera: denial queue full");
#endif
  beep(1, 90);
  flush();
#if HAS_CAMERA && !defined(HOUSEME_USB_TELEMETRY)
  if (camOk) camSnap(uid);
#endif
}
#endif

// ------------------------------------------------------------------ Wi-Fi, clock, broker
String clientId;

static void netTick() {
#ifdef HOUSEME_USB_TELEMETRY
  static char line[24];
  static size_t length = 0;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n') {
      line[length] = '\0';
      if (length == 18 && strncmp(line, "TIME ", 5) == 0) {
        char *end;
        long long epoch = strtoll(line + 5, &end, 10);
        if (*end == '\0' && epoch > 1700000000000LL) {
#if HAS_RGB
          if (!clockSet() || millis() - lastUsbSync >= 3000) lightShown = false;
#endif
          timeval at = {epoch / 1000, (suseconds_t)(epoch % 1000 * 1000)};
          settimeofday(&at, nullptr);
          lastUsbSync = millis();
        }
      }
      length = 0;
    } else if (length < sizeof line - 1) {
      line[length++] = ch;
    }
  }
#else
  static wl_status_t last = WL_IDLE_STATUS;
  wl_status_t st = WiFi.status();
  if (st != last) {
    if (st == WL_CONNECTED) {
      Serial.printf("wifi: connected, IP %s\n", WiFi.localIP().toString().c_str());
      configTime(0, 0, "pool.ntp.org", "time.google.com");          // UTC; ts is always UTC
    } else if (last == WL_CONNECTED) Serial.println("wifi: lost, storing readings");
    last = st;
  }
  if (st != WL_CONNECTED) return;
  if (mqtt.connected()) { mqtt.loop(); return; }

  static uint32_t lastTry = 0;
  if (lastTry && millis() - lastTry < 5000) return;
  lastTry = millis();
  const char *will = "{\"room\":\"" ROOM_ID "\",\"online\":false}";
  bool ok = mqtt.connect(clientId.c_str(), MQTT_USER[0] ? MQTT_USER : nullptr, MQTT_PASS[0] ? MQTT_PASS : nullptr,
                         TOPIC("status"), 1, true, will);
  if (!ok) {
    Serial.printf("mqtt: cannot reach %s:%d (state %d), storing readings\n", MQTT_HOST, MQTT_PORT, mqtt.state());
    return;
  }
  String st_ = head(clockSet() ? time(nullptr) : 0, millis() / 1000) + ",\"online\":true,\"ip\":\"" +
               WiFi.localIP().toString() + "\",\"backlog\":" + String(qLen) + ",\"dropped\":" + String(dropped) +
               ",\"clock_set\":" + (clockSet() ? "true" : "false") + "}";
  mqtt.publish(TOPIC("status"), st_.c_str(), true);
  Serial.printf("mqtt: connected to %s:%d -> %s\n", MQTT_HOST, MQTT_PORT, st_.c_str());
  dropped = 0;
  mqtt.subscribe(TOPIC("light/set"));
#if HAS_RGB
  lightShown = false;          // re-announce the light state
#endif
#endif
}

// ------------------------------------------------------------------ start-up
static void report(const char *name, bool ok, const char *hint) {
  Serial.printf("  %-4s %-9s %s\n", ok ? "PASS" : "FAIL", name, ok ? "" : hint);
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== HouseMe node " NODE_TOPIC " (" ROOM_ID ") ===");
  q = (Sample *)calloc(QCAP, sizeof(Sample));
  if (!q) { Serial.println("out of memory for the outage buffer"); while (true) delay(1000); }

#if HAS_BME
  Wire.begin(PIN_SDA, PIN_SCL);
  bmeOk = bme.begin(0x76) || bme.begin(0x77);
  report("BME280", bmeOk, "not on 0x76/0x77: VCC 3V3, GND, SDA G21, SCL G22");
#endif
#if HAS_DS18B20
  ds.begin();
  ds.setWaitForConversion(false);
  ds.requestTemperatures();
  report("DS18B20", ds.getDeviceCount() > 0, "none on G4: red 3V3, black GND, yellow G4, 4.7k yellow-red");
#endif
#if HAS_LEAK
  pinMode(PIN_LEAK_PWR, OUTPUT);
  digitalWrite(PIN_LEAK_PWR, LOW);
  report("LEAK", true, "");
#endif
#if HAS_RGB
  report("KY-016", true, "");
#endif
#if HAS_PIR
  pinMode(PIN_PIR, INPUT_PULLDOWN);
#endif
#if HAS_DOOR
  pinMode(PIN_R, OUTPUT);
  pinMode(PIN_G, OUTPUT);
  door(true, false);
#endif
#if HAS_BUZZER
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, HIGH); delay(80); digitalWrite(PIN_BUZZER, LOW);
#endif
#if HAS_RC522
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_SS);
  rfid.PCD_Init();
  byte ver = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  report("RC522", ver != 0x00 && ver != 0xFF, "no answer: 3.3V (NOT 5V), GND, SDA G5, SCK G18, MOSI G23, MISO G19, RST G14");
#endif
#if HAS_SOLAR
  report("SOLAR", true, "");
#endif
#if HAS_CAMERA
  camInit();
  report("CAMERA", camOk, "no answer: grey V5, purple GND, brown (TX) G16, red (RX) G17");
#ifdef HOUSEME_USB_TELEMETRY
  if (camOk) {
    cameraFrames = xQueueCreate(1, sizeof(CameraFrame));
    cameraRequests = xQueueCreate(4, sizeof(uint32_t));
    if (cameraFrames && cameraRequests) xTaskCreate(captureFrames, "camera", 4096, nullptr, 1, &cameraWorker);
  }
#endif
#endif
#ifndef HOUSEME_USB_TELEMETRY
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char suffix[8];
  snprintf(suffix, sizeof suffix, "%02x%02x%02x", mac[3], mac[4], mac[5]);
  clientId = String("houseme-" NODE_TOPIC "-") + suffix;
#if MQTT_TLS
  net.setCACert(MQTT_CA_CERT);
#endif
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(512);
  mqtt.setSocketTimeout(4);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("wifi: joining \"%s\" (must be 2.4 GHz)\n", WIFI_SSID);
#endif
}

// ------------------------------------------------------------------ main loop
void loop() {
  static uint32_t nextRead = 0, nextSend = millis() + esp_random() % SEND_MS;   // boards not in step (D4)
  static uint32_t nextLight = 0, nextPoll = 0;
  uint32_t now = millis();

  netTick();

  if ((int32_t)(now - nextPoll) >= 0) {
    nextPoll = now + POLL_MS;
#if HAS_PIR
    pirTick();
#endif
#if HAS_RC522
    cardTick();
#endif
  }
#if HAS_RGB
  if ((int32_t)(now - nextLight) >= 0) { nextLight = now + LIGHT_MS; lightTick(); }
#endif
  if ((int32_t)(now - nextRead) >= 0) { nextRead = now + READ_MS; readClimate(); }
  if ((int32_t)(now - nextSend) >= 0) {
    nextSend = now + SEND_MS;
    sendClimate();
#if HAS_LEAK
    sendLeak();
#endif
#if HAS_SOLAR
    sendSolar();
#endif
#ifndef HOUSEME_USB_TELEMETRY
    if (!mqtt.connected()) Serial.printf("offline: %d readings stored, %lu dropped\n", qLen, (unsigned long)dropped);
#endif
  }
  flush();
#if HAS_CAMERA && defined(HOUSEME_USB_TELEMETRY)
  usbCameraTick();
#endif
}
