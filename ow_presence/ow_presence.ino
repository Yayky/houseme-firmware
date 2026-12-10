// Live DS18B20 presence check on G13, once a second. Wiggle wires and watch it flip.
const int PIN = 13;
void setup() { Serial.begin(115200); delay(300); }
void loop() {
  pinMode(PIN, INPUT_PULLUP);
  delay(5);
  int idle = digitalRead(PIN);
  pinMode(PIN, OUTPUT); digitalWrite(PIN, LOW);
  delayMicroseconds(480);
  pinMode(PIN, INPUT_PULLUP);
  int lowCount = 0;
  for (int i = 0; i < 48; i++) { delayMicroseconds(5); if (!digitalRead(PIN)) lowCount++; }
  Serial.printf("idle %-4s  DS18B20 %s\n", idle ? "HIGH" : "LOW!", lowCount > 5 ? "ANSWERS  <-- probe alive and connected" : "silent");
  delay(1000);
}
