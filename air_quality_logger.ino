#include <WiFi.h>
#include <Wire.h>

#include "config.h"
#include "display.h"
#include "scheduler.h"
#include "secrets.h"
#include "webserver.h"

// SQLite plus the reading/alert buffers need more than the default 8 KB loop stack.
SET_LOOP_TASK_STACK_SIZE(24 * 1024);

static volatile uint8_t g_wifi_fail_reason = 0;

static const char* wifiFailHint(uint8_t reason) {
  switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
      return "network not found: check the name, and that the hotspot is on and set to 2.4 GHz";
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
      return "network found but login failed: check the password, and use WPA2 security";
    default:
      return "see the reason number";
  }
}

static void connectWiFi() {
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
    uint8_t reason = info.wifi_sta_disconnected.reason;
    if (reason != WIFI_REASON_ASSOC_LEAVE) {  // ignore our own disconnects
      g_wifi_fail_reason = reason;
    }
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.printf("[WIFI] Connecting to %s", WIFI_SSID);

  unsigned long start_ms = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start_ms) < WIFI_CONNECT_TIMEOUT_MS) {
    delay(WIFI_RETRY_DELAY_MS);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[WIFI] Connected, IP=%s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("[WIFI] WARNING: Connection timed out; continuing offline");
    Serial.printf("[WIFI] Reason %u: %s\n", g_wifi_fail_reason, wifiFailHint(g_wifi_fail_reason));
  }
}

static void handleSerialCommands() {
  if (!Serial.available()) {
    return;
  }
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  cmd.toLowerCase();

  if (cmd == "status") {
    schedulerPrintStatus();
  } else if (cmd == "test") {
    schedulerRunSelfTests();
  } else if (cmd == "shake") {
    displayWake();
    Serial.println("[OLED] Woke display via Serial command (10s timer reset)");
  } else if (cmd.length() > 0) {
    Serial.println("Serial commands: status | test | shake");
  }
}

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
  delay(200);
  Serial.println("\n=== ESP32 Air-Quality Logger ===");

  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(I2C_CLOCK_HZ);

  displayInit();
  connectWiFi();

  if (!schedulerInit()) {
    Serial.println("[BOOT] ERROR: scheduler/database initialization failed");
  }
  webserverInit();
  displayWake();  // start the 10 s screen timer now, not before the Wi-Fi wait
  Serial.println("Serial commands ready: status | test | shake");
}

void loop() {
  handleSerialCommands();
  webserverTick();
  schedulerTick();
  displayTick();
}
