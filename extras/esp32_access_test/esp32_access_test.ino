#include <WiFi.h>

const int LED_PIN = 2;  // onboard LED on most ESP32 DevKit boards

void setup() {
  Serial.begin(115200);
  delay(1000);
  pinMode(LED_PIN, OUTPUT);

  Serial.println();
  Serial.println("=== ESP32 ACCESS TEST ===");
  Serial.printf("Chip: %s rev %d, %d cores @ %u MHz\n", ESP.getChipModel(),
                (int)ESP.getChipRevision(), (int)ESP.getChipCores(),
                (unsigned)ESP.getCpuFreqMHz());
  Serial.printf("Flash: %u MB\n", (unsigned)(ESP.getFlashChipSize() / (1024 * 1024)));
  Serial.printf("Free RAM: %u bytes\n", (unsigned)ESP.getFreeHeap());

  // Count only: proves the radio works without logging anyone's network names.
  WiFi.mode(WIFI_STA);
  int found = WiFi.scanNetworks();
  Serial.printf("Wi-Fi radio OK: %d networks in range\n", found);
  WiFi.scanDelete();
}

void loop() {
  static unsigned long beat = 0;
  digitalWrite(LED_PIN, HIGH);
  delay(500);
  digitalWrite(LED_PIN, LOW);
  delay(500);
  Serial.printf("heartbeat %lu\n", ++beat);
}
