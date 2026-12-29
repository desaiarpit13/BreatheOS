#include "display.h"
#include "config.h"
#include "display_ui.h"
#include "motion.h"
#include "scheduler.h"
#include "sensors.h"

#include <U8g2lib.h>
#include <WiFi.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#if OLED_DRIVER == OLED_DRIVER_SH1106
  #if OLED_USE_FULL_BUFFER
    static U8G2_SH1106_128X64_NONAME_F_HW_I2C g_u8g2(OLED_ROTATION, U8X8_PIN_NONE);
  #else
    static U8G2_SH1106_128X64_NONAME_1_HW_I2C g_u8g2(OLED_ROTATION, U8X8_PIN_NONE);
  #endif
#else
  #if OLED_USE_FULL_BUFFER
    static U8G2_SSD1306_128X64_NONAME_F_HW_I2C g_u8g2(OLED_ROTATION, U8X8_PIN_NONE);
  #else
    static U8G2_SSD1306_128X64_NONAME_1_HW_I2C g_u8g2(OLED_ROTATION, U8X8_PIN_NONE);
  #endif
#endif

static bool g_is_awake = true;
static unsigned long g_last_wake_ms = 0;
static unsigned long g_last_refresh_ms = 0;
static unsigned long g_last_page_switch_ms = 0;
static unsigned long g_last_shake_poll_ms = 0;
static int g_page = 0;

static UiData g_ui;

// "Today 14:00", or "28 Dec 14:00" when the reading is from another day
static void formatReadingTime(const ReadingRecord& rec, char* out, size_t len) {
  static const char* const MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  int year = 0, month = 0, day = 0, hour = 0, minute = 0;
  out[0] = '\0';
  if (sscanf(rec.recorded_at, "%d-%d-%dT%d:%d", &year, &month, &day, &hour, &minute) != 5 ||
      month < 1 || month > 12) {
    return;
  }
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  bool today = schedulerIsNtpSynced() && t.tm_year + 1900 == year && t.tm_mon + 1 == month && t.tm_mday == day;
  if (today) {
    snprintf(out, len, "Today %02d:%02d", hour, minute);
  } else {
    snprintf(out, len, "%d %s %02d:%02d", day, MONTHS[month - 1], hour, minute);
  }
}

static void collectUiData() {
  memset(&g_ui, 0, sizeof(g_ui));
  g_ui.wifi_connected = WiFi.status() == WL_CONNECTED;
  g_ui.time_valid = schedulerIsNtpSynced();
  g_ui.warming_up = sensorsIsWarmingUpNow();
  if (g_ui.wifi_connected) {
    snprintf(g_ui.ip, sizeof(g_ui.ip), "%s", WiFi.localIP().toString().c_str());
  }

  ReadingRecord rec;
  g_ui.has_reading = getLatestReading(rec);
  if (g_ui.has_reading) {
    formatReadingTime(rec, g_ui.reading_time, sizeof(g_ui.reading_time));
    g_ui.has_air = rec.has_mq135;
    g_ui.co2_ppm = rec.mq135_estimated_co2_eq_ppm;
    snprintf(g_ui.air_verdict, sizeof(g_ui.air_verdict), "%s", rec.air_quality_verdict);
    g_ui.has_climate = rec.has_dht22;
    g_ui.temperature_c = rec.temperature_c;
    g_ui.humidity_pct = rec.humidity_pct;
    g_ui.comfortable = strcmp(rec.thermal_comfort_status, "comfortable") == 0;
  }

  NextSlotInfo next_slot;
  if (getNextSlot(next_slot)) {
    snprintf(g_ui.next_slot, sizeof(g_ui.next_slot), "%s", next_slot.slot);
  }
}

static void renderPage() {
  uiDrawPage(g_u8g2.getU8g2(), g_ui, g_page);
}

static void flushDisplay() {
  collectUiData();
  g_page %= uiPageCount(g_ui);
#if OLED_USE_FULL_BUFFER
  g_u8g2.clearBuffer();
  renderPage();
  g_u8g2.sendBuffer();
#else
  g_u8g2.firstPage();
  do {
    renderPage();
  } while (g_u8g2.nextPage());
#endif
}

void displayWake() {
  unsigned long now_ms = millis();
  g_last_wake_ms = now_ms;
  if (!g_is_awake) {
    g_is_awake = true;
    g_page = 0;
    g_last_page_switch_ms = now_ms;
    g_last_refresh_ms = 0;
    g_u8g2.setPowerSave(0);
  }
}

void displayInit() {
  g_u8g2.setI2CAddress((uint8_t)(OLED_I2C_ADDR << 1));
  g_u8g2.begin();
  g_is_awake = true;
  g_last_wake_ms = millis();
  g_last_page_switch_ms = g_last_wake_ms;
  g_u8g2.setPowerSave(0);

#if OLED_USE_FULL_BUFFER
  g_u8g2.clearBuffer();
  uiDrawSplash(g_u8g2.getU8g2());
  g_u8g2.sendBuffer();
#else
  g_u8g2.firstPage();
  do {
    uiDrawSplash(g_u8g2.getU8g2());
  } while (g_u8g2.nextPage());
#endif
}

void displayTick() {
  unsigned long now_ms = millis();

  // Poll MPU6050 for shake; any new shake wakes OLED or resets the 10 s sleep timer
  if ((now_ms - g_last_shake_poll_ms) >= OLED_WAKE_POLL_MS) {
    g_last_shake_poll_ms = now_ms;
    if (motionCheckWakeShake()) {
      if (!g_is_awake) {
        Serial.println("[MPU6050] Shake detected, waking display");
      }
      displayWake();
    }
  }

  // Auto-sleep OLED completely OFF after 10 s idle
  if (g_is_awake && (now_ms - g_last_wake_ms) >= OLED_SLEEP_TIMEOUT_MS) {
    g_is_awake = false;
    g_u8g2.setPowerSave(1);
    return;
  }

  if (!g_is_awake) {
    return;
  }

  if ((now_ms - g_last_page_switch_ms) >= OLED_PAGE_SWITCH_MS) {
    g_last_page_switch_ms = now_ms;
    g_page = (g_page + 1) % uiPageCount(g_ui);
    g_last_refresh_ms = now_ms - OLED_REFRESH_MS;  // show the new page at once
  }
  if ((now_ms - g_last_refresh_ms) < OLED_REFRESH_MS) {
    return;
  }
  g_last_refresh_ms = now_ms;
  flushDisplay();
}
