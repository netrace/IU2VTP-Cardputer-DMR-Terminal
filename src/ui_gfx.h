#pragma once

// Low level drawing for the 240x135 Cardputer display.
//
// Every frame is rendered in full into an off screen framebuffer, then only
// the 8 row bands whose content hash changed are pushed over SPI. Screens
// therefore never track "what is already on the glass".

#include <stdint.h>

#include "hal/canvas.h"

namespace ui {

constexpr int SCREEN_W = 240;
constexpr int SCREEN_H = 135;
constexpr int APP_HEADER_H = 14;
constexpr int APP_FOOTER_H = 24;
constexpr int CONTENT_Y = APP_HEADER_H;
constexpr int CONTENT_H = SCREEN_H - APP_HEADER_H - APP_FOOTER_H;   // 97
constexpr int FOOTER_Y = SCREEN_H - APP_FOOTER_H;                   // 111
constexpr int CHAR_W = 6;
constexpr int LIST_ROW_H = 16;
constexpr int LIST_Y = CONTENT_Y + 1;
constexpr int LIST_ROWS = CONTENT_H / LIST_ROW_H;                  // 6

// Palette (RGB565).
constexpr uint16_t C_BG = 0x0000;
constexpr uint16_t C_PANEL = 0x18E3;
constexpr uint16_t C_HEADER = 0x2945;
constexpr uint16_t C_TEXT = 0xFFFF;
constexpr uint16_t C_DIM = 0x9CF3;
constexpr uint16_t C_FAINT = 0x52AA;
constexpr uint16_t C_ACCENT = 0x07FF;   // cyan
constexpr uint16_t C_OK = 0x07E0;       // green
constexpr uint16_t C_WARN = 0xFD20;     // orange
constexpr uint16_t C_ERR = 0xF800;      // red
constexpr uint16_t C_SELECT = 0x3186;
constexpr uint16_t C_SELECT_TEXT = 0xFFE0;   // yellow
constexpr uint16_t C_RX_BAND = 0x0320;
constexpr uint16_t C_TX_BAND = 0xA000;
constexpr uint16_t C_IDLE_BAND = 0x2945;
constexpr uint16_t C_BUSY_BAND = 0x0010;
constexpr uint16_t C_FAIL_BAND = 0x7800;

bool gfxBegin(bool flip180);
hal::Canvas& gfx();
void gfxPresent();          // push changed bands
void gfxInvalidate();       // force a full push on next present
void gfxSetFlip(bool flip180);

// Text helpers (built in 6x8 font, scaled by size).
void text(int x, int y, const char* s, uint16_t fg, uint8_t size = 1);
void textRight(int xRight, int y, const char* s, uint16_t fg, uint8_t size = 1);
void textFit(int x, int y, int w, const char* s, uint16_t fg, uint8_t size = 1);
int textWidth(const char* s, uint8_t size = 1);

// Shared screen chrome.
void drawAppHeader(const char* title);
void drawFooter(const char* line1, const char* line2);
void drawScreenBase(const char* title);
void drawScreenChrome(const char* title, const char* footer1, const char* footer2);

// Generic scrolling list inside the content area.
struct ListRow {
    char left[40];
    char right[16];
    uint16_t color;
};
using ListRowFn = void (*)(int index, ListRow& row);
void drawList(int count, int selected, ListRowFn fn);
void drawListAt(int y, int rows, int count, int selected, ListRowFn fn);

void drawBar(int x, int y, int w, int h, uint32_t value, uint32_t max, uint16_t color);

} // namespace ui
