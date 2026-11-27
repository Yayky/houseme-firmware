// Wiring check without any sensor library: reads each signal line with the internal pull-down on.
// A line that reads HIGH is being pulled up by a powered module (or the 4.7k to 3V3).
const struct { int pin; const char *what; } P[] = {
  {21, "SDA  (HIGH = a powered I2C module's pull-up is there)"},
  {22, "SCL  (HIGH = same)"},
  {4,  "1-Wire (HIGH = 4.7k i10-i14 sees 3V3 on column 14)"},
  {16, "CO2 TX (HIGH = MH-Z19C powered and idle)"},
};
void setup() {
  Serial.begin(115200);
  delay(300);
  for (auto &p : P) pinMode(p.pin, INPUT_PULLDOWN);
}
void loop() {
  Serial.println("--- pin check ---");
  for (auto &p : P) Serial.printf("  G%-2d %s  %s\n", p.pin, digitalRead(p.pin) ? "HIGH" : "low ", p.what);
  delay(1500);
}
