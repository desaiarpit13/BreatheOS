#pragma once

// Pure drawing code for the 128x64 OLED: takes plain data, knows nothing about
// Wi-Fi, sensors or the database.

#ifdef ARDUINO
#include <U8g2lib.h>
#else
#include "u8g2.h"
#endif

struct UiData {
  bool wifi_connected;
  bool time_valid;
  bool warming_up;

  bool has_reading;
  char reading_time[16];  // "Today 14:00" or "28 Dec 14:00"
  bool has_air;
  float co2_ppm;
  char air_verdict[24];
  bool has_climate;
  float temperature_c;
  float humidity_pct;
  bool comfortable;

  char next_slot[12];
  char ip[20];
};

int uiPageCount(const UiData& d);
void uiDrawPage(u8g2_t* g, const UiData& d, int page);
void uiDrawSplash(u8g2_t* g);
