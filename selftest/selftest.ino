// ESP32 DevKit self-test: prints chip facts, tests RAM and flash, scans Wi-Fi,
// and blinks the on-board LED (GPIO2). Prints PASS/FAIL per test at 115200 baud.
#include <WiFi.h>
#include <esp_flash.h>
#include <esp_partition.h>

const int LED = 2;

static bool testRam() {
  const size_t n = 64 * 1024;
  uint8_t *p = (uint8_t *)malloc(n);
  if (!p) return false;
  for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 7 + 3);
  bool ok = true;
  for (size_t i = 0; i < n; i++) if (p[i] != (uint8_t)(i * 7 + 3)) { ok = false; break; }
  free(p);
  return ok;
}

// Erase, write, read back one 4 KB sector in the spare SPIFFS partition.
static bool testFlash() {
  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "spiffs");
  if (!part) return false;
  static uint8_t buf[4096], back[4096];
  for (int i = 0; i < 4096; i++) buf[i] = (uint8_t)(i ^ 0x5A);
  if (esp_partition_erase_range(part, 0, 4096) != ESP_OK) return false;
  if (esp_partition_write(part, 0, buf, 4096) != ESP_OK) return false;
  if (esp_partition_read(part, 0, back, 4096) != ESP_OK) return false;
  return memcmp(buf, back, 4096) == 0;
}

static void result(const char *name, bool ok, const String &detail = "") {
  Serial.printf("%-6s %-10s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
}

void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(LED, OUTPUT);
  Serial.println("\n=== HouseMe ESP32 self-test ===");
  Serial.printf("chip   %s rev %d, %d cores, %lu MHz\n", ESP.getChipModel(), ESP.getChipRevision(),
                ESP.getChipCores(), (unsigned long)ESP.getCpuFreqMHz());
  Serial.printf("mac    %s\n", WiFi.macAddress().c_str());

  uint32_t flashSize = 0;
  esp_flash_get_size(NULL, &flashSize);
  result("flashsize", flashSize >= 4 * 1024 * 1024, String(flashSize / 1024 / 1024) + " MB");
  result("ram", testRam(), String(ESP.getFreeHeap() / 1024) + " KB free heap");
  result("flashrw", testFlash(), "erase/write/read 4 KB");

  WiFi.mode(WIFI_STA);
  int n = WiFi.scanNetworks();
  String best = n > 0 ? WiFi.SSID(0) + " " + String(WiFi.RSSI(0)) + " dBm" : "none";
  result("wifi", n > 0, String(n) + " networks, strongest: " + best);
  WiFi.mode(WIFI_OFF);

  Serial.println("=== done; LED on GPIO2 now blinks once per second ===");
}

void loop() {
  digitalWrite(LED, HIGH);
  delay(500);
  digitalWrite(LED, LOW);
  delay(500);
}
