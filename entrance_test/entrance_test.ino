// Entrance board: test each outside part on its own. Prints one block every 2 s at 115200 baud.
// A part whose power wire is unplugged shows FAIL / "not connected"; plug it in and reset to see PASS.
// Pins as in the wiring guide (same as firmware/houseme_node, NODE 3):
//   BME280 outdoor  I2C SDA G21, SCL G22, VCC + rail (3V3)
//   RC522           SDA(SS) G5, SCK G18, MOSI G23, MISO G19, RST G14, 3.3V + rail
//   Door RGB LED    red leg G25, green leg G26 (220 ohm each), longest leg via jumper to - rail
//   KY-012 buzzer   S G33
//   Solar panel     divider tap -> G34 (panel V / 3), 220 ohm load
//   Camera VC0706   brown (TX) -> G16, red (RX) -> G17, grey V5, purple GND, 38400 baud
// To see a camera picture: close the serial monitor and run  python3 cam_view.py /dev/ttyUSB0
// (it sends 'p'; the board answers "JPEG <n>\n", n raw JPEG bytes, then "\nEND\n").
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_BME280.h>
#include <MFRC522.h>

const bool LED_COMMON_ANODE = false;     // tested: this LED is common cathode
const int GREEN_LEVEL = 40;              // 0..255: the green chip is far brighter than red, so dim it
const int PIN_R = 25, PIN_G = 26, PIN_BUZZ = 33, PIN_SOLAR = 34;
const int PIN_SS = 5, PIN_RST = 14;

Adafruit_BME280 bme;
MFRC522 rfid(PIN_SS, PIN_RST);
HardwareSerial &cam = Serial2;
uint8_t bmeAddr = 0;
int round_ = 0;

static void line(const char *name, bool ok, const String &detail) {
  Serial.printf("  %-4s %-8s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
}

static void led(bool r, bool g) {
  int rv = r ? 255 : 0, gv = g ? GREEN_LEVEL : 0;
  if (LED_COMMON_ANODE) { rv = 255 - rv; gv = 255 - gv; }
  analogWrite(PIN_R, rv);
  analogWrite(PIN_G, gv);
}

static void beep(int ms) { digitalWrite(PIN_BUZZ, HIGH); delay(ms); digitalWrite(PIN_BUZZ, LOW); }

// VC0706 command; reply must start 76 00 <cmd> 00
static int camCmd(std::initializer_list<uint8_t> body, uint8_t *r, size_t expect) {
  while (cam.available()) cam.read();
  cam.write(0x56); cam.write((uint8_t)0x00);
  for (uint8_t b : body) cam.write(b);
  size_t n = cam.readBytes(r, expect);
  return (n == expect && r[0] == 0x76 && r[1] == 0 && r[3] == 0) ? (int)n : -(int)n;
}

// One camera picture to the laptop, read in 512-byte pieces and passed straight through.
static void sendPicture() {
  uint8_t r[16];
  if (camCmd({0x36, 0x01, 0x00}, r, 5) < 0 || camCmd({0x34, 0x01, 0x00}, r, 9) < 0) {
    Serial.println("JPEG 0");
    Serial.println("END camera did not answer");
    return;
  }
  uint32_t n = (uint32_t)r[5] << 24 | r[6] << 16 | r[7] << 8 | r[8];
  Serial.printf("JPEG %lu\n", (unsigned long)n);
  static uint8_t buf[512];
  uint32_t failAt = 0xFFFFFFFF;
  for (uint32_t addr = 0; addr < n;) {
    uint32_t k = std::min<uint32_t>(sizeof buf, n - addr);
    bool ok = failAt == 0xFFFFFFFF;
    if (ok) {
      while (cam.available()) cam.read();
      uint8_t c[16] = {0x56, 0x00, 0x32, 0x0C, 0x00, 0x0A,
                       (uint8_t)(addr >> 24), (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr,
                       (uint8_t)(k >> 24), (uint8_t)(k >> 16), (uint8_t)(k >> 8), (uint8_t)k, 0x00, 0x0A};
      cam.write(c, sizeof c);
      uint8_t h[5];
      ok = cam.readBytes(h, 5) == 5 && h[0] == 0x76 && cam.readBytes(buf, k) == k && cam.readBytes(h, 5) == 5;
      if (!ok) failAt = addr;
    }
    if (!ok) memset(buf, 0, k);           // keep the byte count right so the laptop stays in step
    Serial.write(buf, k);
    addr += k;
  }
  camCmd({0x36, 0x01, 0x03}, r, 5);       // back to live video
  if (failAt == 0xFFFFFFFF) Serial.println("\nEND");
  else Serial.printf("\nEND camera stopped at byte %lu\n", (unsigned long)failAt);
}

void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.println("\n=== HouseMe entrance part test ===");
  pinMode(PIN_R, OUTPUT); pinMode(PIN_G, OUTPUT); pinMode(PIN_BUZZ, OUTPUT);
  led(false, false);
  digitalWrite(PIN_BUZZ, LOW);
  Wire.begin(21, 22);
  SPI.begin(18, 19, 23, PIN_SS);
  rfid.PCD_Init();
  cam.setRxBufferSize(1024);
  cam.begin(38400, SERIAL_8N1, 16, 17);
  cam.setTimeout(500);
  Serial.print("I2C scan:");
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) Serial.printf(" 0x%02X", a);
  }
  Serial.println("   (BME280 = 0x76 or 0x77)");
}

void loop() {
  round_++;
  Serial.printf("\n--- round %d (%lus) ---\n", round_, millis() / 1000);

  // BME280
  if (!bmeAddr) for (uint8_t a : {0x76, 0x77}) if (!bmeAddr && bme.begin(a)) bmeAddr = a;
  if (bmeAddr) {
    float t = bme.readTemperature(), h = bme.readHumidity(), p = bme.readPressure() / 100.0;
    bool ok = t > -20 && t < 60 && h > 0 && h <= 100 && p > 870 && p < 1085;
    line("BME280", ok, String(t, 1) + " C  " + String(h, 0) + " %RH  " + String(p, 0) + " hPa  (breathe on it: %RH goes up)");
  } else line("BME280", false, "not found (VCC + rail, GND - rail, SDA G21, SCL G22)");

  // RC522: version register answers when it has power and SPI is right
  byte ver = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  if (ver == 0x00 || ver == 0xFF) {
    rfid.PCD_Init();
    line("RC522", false, "no answer (3.3V + rail NOT 5V, GND, SDA G5, SCK G18, MOSI G23, MISO G19, RST G14)");
  } else {
    String card = "hold a card on it";
    if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
      card = "CARD ";
      for (byte i = 0; i < rfid.uid.size; i++) card += (i ? ":" : "") + String(rfid.uid.uidByte[i] < 16 ? "0" : "") + String(rfid.uid.uidByte[i], HEX);
      card.toUpperCase();
      rfid.PICC_HaltA();
      led(false, true); beep(120);
    }
    line("RC522", true, "chip 0x" + String(ver, HEX) + "  " + card);
  }

  // Door LED: red, green, both, off
  const char *names[] = {"RED", "GREEN", "RED+GREEN", "OFF"};
  int c = (round_ - 1) % 4;
  led(c == 0 || c == 2, c == 1 || c == 2);
  line("LED", true, String("should be ") + names[c] + " now (cycles red -> green -> both -> off)");

  // Buzzer: one short beep every round
  beep(60);
  line("BUZZER", true, "should click/beep once per round");

  // Solar: panel voltage = G34 voltage x 3, power into the 220 ohm load.
  // The ESP32 ADC cannot read below about 0.15 V on the pin: it shows ~0.14 V for anything lower,
  // which would look like a steady 0.43 V panel. So below that we say "under 0.45 V".
  uint32_t mv = 0;
  for (int i = 0; i < 32; i++) mv += analogReadMilliVolts(PIN_SOLAR);
  float pinV = mv / 32.0 / 1000.0, v = pinV * 3.0;
  if (pinV < 0.16)
    line("SOLAR", true, "under 0.45 V (too little light for the 220 ohm load, or G34 wire loose). "
         "Hold a phone torch on the panel: the volts should jump");
  else
    line("SOLAR", true, String(v, 2) + " V  " + String(v * v / 220.0 * 1000.0, 1) +
         " mW  (cover the panel: should drop)");

  // Camera: version string, then take a frame and read its size (no download)
  uint8_t r[24];
  int n = camCmd({0x11, 0x00}, r, 16);
  if (n < 0) {
    line("CAMERA", false, "no reply, " + String(-n) + " bytes (grey V5, purple GND, brown G16, red G17)");
  } else {
    String verStr;
    for (int i = 5; i < 16; i++) if (r[i] >= 32 && r[i] < 127) verStr += (char)r[i];
    String frame = "frame ?";
    if (camCmd({0x36, 0x01, 0x00}, r, 5) > 0 && camCmd({0x34, 0x01, 0x00}, r, 9) > 0) {
      uint32_t len = (uint32_t)r[5] << 24 | r[6] << 16 | r[7] << 8 | r[8];
      frame = "picture " + String(len) + " bytes";
    }
    camCmd({0x36, 0x01, 0x03}, r, 5);   // back to live video
    line("CAMERA", true, verStr + "  " + frame);
  }
  // wait 2 s, but answer a picture request from cam_view.py straight away
  for (uint32_t t0 = millis(); millis() - t0 < 2000; delay(20))
    if (Serial.available() && Serial.read() == 'p') sendPicture();
}
