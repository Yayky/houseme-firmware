// Common area node: test every connected module and print PASS/FAIL once per round (115200 baud).
// Pins match electronics/common_area_breadboard.png.
//   I2C SDA G21, SCL G22: BME280 (0x76/0x77), TSL2561 (0x39, 0x29 or 0x49)
//   DS18B20 on G4 (4.7k pull-up to 3V3)
//   MH-Z19C on UART2: sensor TX -> G16, sensor RX -> G17, 9600 baud
//   Water level: + powered from G32 only while reading, S -> G34 (ADC)
//   KY-016: R G25, G G26, B G27 (common cathode, HIGH = on)
#include <Wire.h>
#include <Adafruit_BME280.h>
#include <OneWire.h>
#include <DallasTemperature.h>

const int PIN_1W = 4, PIN_CO2_RX = 16, PIN_CO2_TX = 17;
const int PIN_LEAK_PWR = 32, PIN_LEAK_S = 34;
const int PIN_R = 25, PIN_G = 26, PIN_B = 27;

Adafruit_BME280 bme;
OneWire oneWire(PIN_1W);
DallasTemperature ds(&oneWire);
uint8_t bmeAddr = 0, tslAddr = 0;
int round_ = 0;

static void line(const char *name, bool ok, const String &detail) {
  Serial.printf("  %-4s %-9s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
}

static bool i2cPresent(uint8_t a) {
  Wire.beginTransmission(a);
  return Wire.endTransmission() == 0;
}

static uint8_t tslRead(uint8_t reg) {
  Wire.beginTransmission(tslAddr);
  Wire.write(0x80 | reg);
  Wire.endTransmission();
  Wire.requestFrom(tslAddr, (uint8_t)1);
  return Wire.available() ? Wire.read() : 0xFF;
}
static void tslWrite(uint8_t reg, uint8_t v) {
  Wire.beginTransmission(tslAddr);
  Wire.write(0x80 | reg);
  Wire.write(v);
  Wire.endTransmission();
}

// TSL2561 lux, datasheet formula for the T/FN/CL package, gain 1x, 402 ms
static float tslLux(uint16_t ch0, uint16_t ch1) {
  if (ch0 == 0) return 0;
  float r = (float)ch1 / ch0, lux;
  if (r <= 0.50) lux = 0.0304 * ch0 - 0.062 * ch0 * pow(r, 1.4);
  else if (r <= 0.61) lux = 0.0224 * ch0 - 0.031 * ch1;
  else if (r <= 0.80) lux = 0.0128 * ch0 - 0.0153 * ch1;
  else if (r <= 1.30) lux = 0.00146 * ch0 - 0.00112 * ch1;
  else lux = 0;
  return lux;
}

// MH-Z19C: send "read CO2", expect 9 bytes starting FF 86 with a valid checksum
static int co2Read(String &why) {
  const uint8_t cmd[9] = {0xFF, 0x01, 0x86, 0, 0, 0, 0, 0, 0x79};
  while (Serial2.available()) Serial2.read();
  Serial2.write(cmd, 9);
  uint8_t b[9];
  size_t n = Serial2.readBytes(b, 9);
  if (n == 0) { why = "no reply (check green->G16, blue->G17, red 5V, black GND)"; return -1; }
  if (n < 9 || b[0] != 0xFF || b[1] != 0x86) { why = "garbled reply (" + String(n) + " bytes)"; return -1; }
  uint8_t sum = 0;
  for (int i = 1; i < 8; i++) sum += b[i];
  if ((uint8_t)(0xFF - sum + 1) != b[8]) { why = "bad checksum"; return -1; }
  return b[2] * 256 + b[3];
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== HouseMe common area module test ===");
  Wire.begin(21, 22);
  Serial2.begin(9600, SERIAL_8N1, PIN_CO2_RX, PIN_CO2_TX);
  Serial2.setTimeout(300);
  ds.begin();
  gpio_pullup_en((gpio_num_t)PIN_1W);   // weak internal pull-up, enough to test one probe without the 4.7k
  pinMode(PIN_LEAK_PWR, OUTPUT);
  digitalWrite(PIN_LEAK_PWR, LOW);

  Serial.print("I2C scan:");
  for (uint8_t a = 1; a < 127; a++)
    if (i2cPresent(a)) Serial.printf(" 0x%02X", a);
  Serial.println();
  for (uint8_t a : {0x76, 0x77}) if (!bmeAddr && i2cPresent(a) && bme.begin(a)) bmeAddr = a;
  for (uint8_t a : {0x39, 0x29, 0x49}) if (!tslAddr && i2cPresent(a)) tslAddr = a;
  if (tslAddr) { tslWrite(0x00, 0x03); tslWrite(0x01, 0x02); }   // power on, 402 ms, gain 1x
  Serial.println("MH-Z19C needs about 1-3 minutes after power-on before CO2 is right.");
}

void loop() {
  round_++;
  // PWM mixes colours: purple = red at ~70 % + blue full
  const char *colour[] = {"RED", "GREEN", "BLUE", "PURPLE"};
  const uint8_t rgb[][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {180, 0, 255}};
  int c = (round_ - 1) % 4;
  analogWrite(PIN_R, rgb[c][0]); analogWrite(PIN_G, rgb[c][1]); analogWrite(PIN_B, rgb[c][2]);
  Serial.printf("\n--- round %d (%lus) ---\n", round_, millis() / 1000);

  if (bmeAddr) {
    float t = bme.readTemperature(), h = bme.readHumidity(), p = bme.readPressure() / 100.0;
    bool ok = t > -10 && t < 50 && h > 0 && h <= 100 && p > 900 && p < 1100;
    line("BME280", ok, String(t, 1) + " C  " + String(h, 0) + " %RH  " + String(p, 0) + " hPa  (0x" + String(bmeAddr, HEX) + ")");
  } else line("BME280", false, "not found at 0x76/0x77 (check SDA g27->i27 strip, SCL, VIN 3V3, GND)");

  if (tslAddr) {
    uint8_t id = tslRead(0x0A);
    uint16_t ch0 = tslRead(0x0C) | (tslRead(0x0D) << 8), ch1 = tslRead(0x0E) | (tslRead(0x0F) << 8);
    bool ok = (id & 0xF0) == 0x50 || (id & 0xF0) == 0x10;
    line("TSL2561", ok, "lux ~" + String(tslLux(ch0, ch1), 0) + "  (raw " + String(ch0) + "/" + String(ch1) +
         ", id 0x" + String(id, HEX) + ", addr 0x" + String(tslAddr, HEX) + ")");
  } else line("TSL2561", false, "not found at 0x39/0x29/0x49 (check VIN 3V3, GND, SDA, SCL)");

  ds.requestTemperatures();
  int n = ds.getDeviceCount();
  float dt = ds.getTempCByIndex(0);
  if (n == 0 || dt == DEVICE_DISCONNECTED_C) line("DS18B20", false, "no sensor (yellow->1-Wire strip? 4.7k i10-i14? red 3V3?)");
  else if (dt == 85.0) line("DS18B20", false, "85.0 C = power-on value, check red wire and the resistor");
  else line("DS18B20", dt > -10 && dt < 50, String(dt, 2) + " C");

  String why;
  int ppm = co2Read(why);
  if (ppm < 0) line("MH-Z19C", false, why);
  else line("MH-Z19C", ppm >= 300 && ppm <= 5000, String(ppm) + " ppm" + (millis() < 180000 ? "  (still warming up)" : ""));

  digitalWrite(PIN_LEAK_PWR, HIGH);
  delay(20);
  int leak = analogRead(PIN_LEAK_S);
  digitalWrite(PIN_LEAK_PWR, LOW);
  line("LEAK", true, String(leak) + " / 4095  " + (leak > 1000 ? "WET" : "dry") + "  (dip the tip in water: number should jump)");

  line("KY-016", true, String("should be ") + colour[c] + " now (cycles red -> green -> blue -> purple)");
  delay(2000);
}
