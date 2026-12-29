#include "display_ui.h"

#include <stdio.h>
#include <string.h>

#define FONT_TEXT u8g2_font_helvR08_tf
#define FONT_BOLD u8g2_font_helvB08_tf
#define FONT_SMALL u8g2_font_5x7_tf
#define FONT_BIG u8g2_font_logisoso24_tn
#define FONT_MEDIUM u8g2_font_logisoso18_tn

static const int SCREEN_W = 128;

// --- Text helpers -----------------------------------------------------------

static void textAt(u8g2_t* g, const uint8_t* font, int x, int y, const char* s) {
  u8g2_SetFont(g, font);
  u8g2_DrawStr(g, x, y, s);
}

static void textCenter(u8g2_t* g, const uint8_t* font, int cx, int y, const char* s) {
  u8g2_SetFont(g, font);
  u8g2_DrawStr(g, cx - (int)u8g2_GetStrWidth(g, s) / 2, y, s);
}

// --- Icons ------------------------------------------------------------------

static void iconWifi(u8g2_t* g, int cx, int base_y, bool connected) {
  const uint8_t top = U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT;
  if (connected) {
    u8g2_DrawBox(g, cx - 1, base_y - 1, 2, 2);
    u8g2_DrawCircle(g, cx, base_y, 4, top);
    u8g2_DrawCircle(g, cx, base_y, 7, top);
  } else {
    for (int i = 0; i < 2; ++i) {  // bold X
      u8g2_DrawLine(g, cx - 4 + i, base_y - 7, cx + 3 + i, base_y);
      u8g2_DrawLine(g, cx + 3 + i, base_y - 7, cx - 4 + i, base_y);
    }
  }
}

// mood: 1 = happy, 0 = neutral, -1 = sad
static void iconFace(u8g2_t* g, int cx, int cy, int mood) {
  u8g2_DrawCircle(g, cx, cy, 12, U8G2_DRAW_ALL);
  u8g2_DrawBox(g, cx - 5, cy - 5, 3, 3);
  u8g2_DrawBox(g, cx + 3, cy - 5, 3, 3);
  if (mood > 0) {
    u8g2_DrawCircle(g, cx, cy + 1, 6, U8G2_DRAW_LOWER_LEFT | U8G2_DRAW_LOWER_RIGHT);
  } else if (mood < 0) {
    u8g2_DrawCircle(g, cx, cy + 9, 5, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  } else {
    u8g2_DrawHLine(g, cx - 5, cy + 5, 11);
  }
}

static void iconThermometer(u8g2_t* g, int x, int y) {
  u8g2_DrawRFrame(g, x + 2, y, 5, 14, 2);
  u8g2_DrawDisc(g, x + 4, y + 15, 4, U8G2_DRAW_ALL);
  u8g2_DrawVLine(g, x + 4, y + 5, 9);
}

static void iconDrop(u8g2_t* g, int x, int y) {
  u8g2_DrawTriangle(g, x + 4, y, x - 1, y + 12, x + 10, y + 12);
  u8g2_DrawDisc(g, x + 4, y + 14, 5, U8G2_DRAW_ALL);
}

static void iconClock(u8g2_t* g, int cx, int cy) {
  u8g2_DrawCircle(g, cx, cy, 12, U8G2_DRAW_ALL);
  u8g2_DrawLine(g, cx, cy, cx, cy - 8);
  u8g2_DrawLine(g, cx, cy, cx + 5, cy + 3);
}

static void iconWarning(u8g2_t* g, int cx, int y) {
  u8g2_DrawLine(g, cx, y, cx - 11, y + 19);
  u8g2_DrawLine(g, cx, y, cx + 11, y + 19);
  u8g2_DrawHLine(g, cx - 11, y + 19, 23);
  u8g2_DrawBox(g, cx - 1, y + 7, 3, 6);
  u8g2_DrawBox(g, cx - 1, y + 15, 3, 2);
}

static void iconWind(u8g2_t* g, int x, int y) {
  const uint8_t hook = U8G2_DRAW_UPPER_RIGHT | U8G2_DRAW_LOWER_RIGHT;
  u8g2_DrawHLine(g, x, y + 8, 22);
  u8g2_DrawCircle(g, x + 22, y + 4, 4, hook);
  u8g2_DrawHLine(g, x + 4, y + 12, 28);
  u8g2_DrawCircle(g, x + 32, y + 8, 4, hook);
  u8g2_DrawHLine(g, x, y + 16, 18);
  u8g2_DrawCircle(g, x + 18, y + 20, 4, hook);
}

// --- Shared layout ----------------------------------------------------------

static void drawHeader(u8g2_t* g, const UiData& d, const char* title) {
  textAt(g, FONT_BOLD, 0, 9, title);
  iconWifi(g, 119, 8, d.wifi_connected);
  u8g2_DrawHLine(g, 0, 12, SCREEN_W);
}

static void drawFooter(u8g2_t* g, const char* text, int page, int pages) {
  textAt(g, FONT_SMALL, 0, 63, text);
  for (int i = 0; pages > 1 && i < pages; ++i) {
    int cx = SCREEN_W - 4 - (pages - 1 - i) * 8;
    if (i == page) {
      u8g2_DrawDisc(g, cx, 60, 2, U8G2_DRAW_ALL);
    } else {
      u8g2_DrawPixel(g, cx, 60);
    }
  }
}

static void drawMessage(u8g2_t* g, const char* title, const char* hint) {
  iconWarning(g, 14, 20);
  textAt(g, FONT_BOLD, 34, 30, title);
  textAt(g, FONT_TEXT, 34, 42, hint);
}

// --- Pages ------------------------------------------------------------------

static void drawAir(u8g2_t* g, const UiData& d) {
  drawHeader(g, d, "Air quality");
  if (!d.has_air) {
    drawMessage(g, "Sensor error", "Check MQ-135");
    return;
  }

  const char* label = "Unknown";
  int mood = 0;
  if (strcmp(d.air_verdict, "good") == 0) {
    label = "Good";
    mood = 1;
  } else if (strcmp(d.air_verdict, "moderate") == 0) {
    label = "Moderate";
  } else if (strcmp(d.air_verdict, "poor") == 0) {
    label = "Poor";
    mood = -1;
  }

  char num[12];
  if (d.co2_ppm > 9999.0f) {
    snprintf(num, sizeof(num), "9999");
  } else {
    snprintf(num, sizeof(num), "%.0f", d.co2_ppm);
  }
  textAt(g, FONT_BIG, 0, 41, num);
  if (d.co2_ppm > 9999.0f) {
    int w = (int)u8g2_GetStrWidth(g, num);
    textAt(g, FONT_BOLD, w + 2, 25, "+");
  }
  textAt(g, FONT_SMALL, 0, 51, "ppm CO2 (est.)");
  iconFace(g, 102, 28, mood);
  textCenter(g, FONT_BOLD, 102, 51, label);
}

static void drawClimate(u8g2_t* g, const UiData& d) {
  drawHeader(g, d, "Climate");
  if (!d.has_climate) {
    drawMessage(g, "Sensor error", "Check DHT22");
    return;
  }
  char num[12];
  const bool wide = d.temperature_c <= -0.5f || d.humidity_pct >= 99.5f;
  const uint8_t* num_font = wide ? FONT_MEDIUM : FONT_BIG;  // 3 characters need the smaller font

  iconThermometer(g, 0, 17);
  snprintf(num, sizeof(num), "%.0f", d.temperature_c);
  textAt(g, num_font, 13, 41, num);
  int x = 13 + (int)u8g2_GetStrWidth(g, num) + 2;
  u8g2_DrawCircle(g, x + 2, 19, 2, U8G2_DRAW_ALL);
  textAt(g, FONT_BOLD, x + 6, 25, "C");

  iconDrop(g, 69, 18);
  snprintf(num, sizeof(num), "%.0f", d.humidity_pct);
  textAt(g, num_font, 83, 41, num);
  x = 83 + (int)u8g2_GetStrWidth(g, num) + 2;
  textAt(g, FONT_BOLD, x, 25, "%");

  textCenter(g, FONT_TEXT, SCREEN_W / 2, 52, d.comfortable ? "Comfortable" : "Outside comfort range");
}

static void drawNext(u8g2_t* g, const UiData& d) {
  if (!d.time_valid) {
    drawHeader(g, d, "Status");
    if (d.wifi_connected) {
      iconClock(g, 16, 32);
      textAt(g, FONT_BOLD, 34, 30, "Getting time");
      textAt(g, FONT_TEXT, 34, 42, "Please wait...");
    } else {
      drawMessage(g, "No Wi-Fi", "Check hotspot");
    }
    return;
  }
  drawHeader(g, d, d.has_reading ? "Next reading" : "First reading");
  iconClock(g, 16, 34);
  textAt(g, FONT_BIG, 42, 46, d.next_slot);
}

int uiPageCount(const UiData& d) {
  return d.has_reading ? 3 : 1;
}

void uiDrawPage(u8g2_t* g, const UiData& d, int page) {
  int pages = uiPageCount(d);
  if (pages == 1 || page == 2) {
    drawNext(g, d);
    drawFooter(g, d.wifi_connected ? d.ip : (d.time_valid ? "Wi-Fi offline" : ""), page, pages);
    return;
  }
  if (page == 0) {
    drawAir(g, d);
  } else {
    drawClimate(g, d);
  }
  drawFooter(g, d.warming_up ? "Warming up..." : d.reading_time, page, pages);
}

void uiDrawSplash(u8g2_t* g) {
  iconWind(g, 45, 4);
  textCenter(g, FONT_BOLD, SCREEN_W / 2, 45, "Air Quality Logger");
  textCenter(g, FONT_TEXT, SCREEN_W / 2, 59, "Connecting...");
}
