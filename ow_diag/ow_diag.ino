// DS18B20 check on G4 without any library, using only the ESP32's internal pull-up.
// Prints the presence pulse and a real temperature (skip ROM, convert, read scratchpad).
const int PIN = 4;
int SAMPLE_US = 4;
// open-drain pin set up once: switching levels is a fast register write, not a slow pinMode()
#include <driver/gpio.h>
static void release() { gpio_set_level((gpio_num_t)PIN, 1); }
static void low() { gpio_set_level((gpio_num_t)PIN, 0); }
#define digitalRead(p) gpio_get_level((gpio_num_t)(p))
static bool reset() {
  low(); delayMicroseconds(480); release();
  delayMicroseconds(70);
  bool present = !digitalRead(PIN);
  delayMicroseconds(410);
  return present;
}
static void writeBit(bool b) {
  noInterrupts();
  low(); delayMicroseconds(b ? 6 : 60); release(); delayMicroseconds(b ? 64 : 10);
  interrupts();
}
static bool readBit() {
  noInterrupts();
  low(); delayMicroseconds(2); release(); delayMicroseconds(SAMPLE_US);
  bool b = digitalRead(PIN);
  interrupts();
  delayMicroseconds(53);
  return b;
}
static void writeByte(uint8_t v) { for (int i = 0; i < 8; i++) writeBit(v >> i & 1); }
static uint8_t readByte() { uint8_t v = 0; for (int i = 0; i < 8; i++) v |= readBit() << i; return v; }
static uint8_t crc8(const uint8_t *d, int n) {
  uint8_t c = 0;
  while (n--) { uint8_t b = *d++; for (int i = 0; i < 8; i++) { uint8_t m = (c ^ b) & 1; c >>= 1; if (m) c ^= 0x8C; b >>= 1; } }
  return c;
}
void setup() {
  Serial.begin(115200); delay(300);
  gpio_set_direction((gpio_num_t)PIN, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_pullup_en((gpio_num_t)PIN);
  release();
}
void loop() {
  if (!reset()) { Serial.println("FAIL DS18B20  no presence pulse (check yellow -> G4, red 3V3, black GND)"); delay(1500); return; }
  writeByte(0xCC); writeByte(0x44);           // all sensors: start conversion
  delay(800);
  reset(); writeByte(0xCC); writeByte(0xBE);  // read scratchpad
  uint8_t sp[9];
  for (int i = 0; i < 9; i++) sp[i] = readByte();
  Serial.printf("sample %2d us raw:", SAMPLE_US);
  for (int i = 0; i < 9; i++) Serial.printf(" %02X", sp[i]);
  Serial.println();
  SAMPLE_US = SAMPLE_US >= 13 ? 4 : SAMPLE_US + 3;   // sweep 4,7,10,13 us
  if (crc8(sp, 8) != sp[8]) { Serial.println("FAIL DS18B20  answered, but data has a bad checksum"); return; }
  float t = (int16_t)(sp[1] << 8 | sp[0]) / 16.0;
  Serial.printf("%s DS18B20  %.2f C%s\n", t == 85.0 ? "FAIL" : "PASS", t, t == 85.0 ? "  (85 = power-on value)" : "");
  delay(700);
}
