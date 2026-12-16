#include "ui_gfx.h"

#include <string.h>

#include <Arduino.h>

#include "hal/lcd_st7789.h"
#include "notice.h"
#include "wifi_mgr.h"

namespace ui {

namespace {

hal::Canvas s_canvas;
bool s_forceFull = true;

void drawWifiIndicator(int xRight, int y)
{
    auto& g = gfx();
    const int rssi = wifiRssi();
    const bool up = wifiConnected();
    const int level = !up ? 0 : rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
    for (int i = 0; i < 4; ++i) {
        const int h = 3 + i * 2;
        const int x = xRight - 15 + i * 4;
        g.fillRect(x, y + 10 - h, 3, h, i < level ? C_OK : C_FAINT);
    }
    if (!up) {
        g.drawLine(xRight - 15, y + 1, xRight - 4, y + 10, C_ERR);
    }
}

} // namespace

bool gfxBegin(bool flip180)
{
    if (!s_canvas.begin()) {
        Serial.println("[UI] framebuffer allocation failed");
        return false;
    }
    if (!hal::lcdBegin(flip180)) {
        Serial.println("[UI] LCD init failed");
        return false;
    }
    s_canvas.fillScreen(C_BG);
    s_canvas.present(true);
    hal::lcdSetBacklight(200);
    return true;
}

hal::Canvas& gfx() { return s_canvas; }

void gfxInvalidate() { s_forceFull = true; }

void gfxSetFlip(bool flip180)
{
    hal::lcdSetFlip(flip180);
    s_forceFull = true;
}

void gfxPresent()
{
    s_canvas.present(s_forceFull);
    s_forceFull = false;
}

// ------------------------------------------------------------
// Text
// ------------------------------------------------------------

int textWidth(const char* s, uint8_t size)
{
    return (int)strlen(s) * CHAR_W * size;
}

void text(int x, int y, const char* s, uint16_t fg, uint8_t size)
{
    gfx().drawText(x, y, s, fg, size);
}

void textRight(int xRight, int y, const char* s, uint16_t fg, uint8_t size)
{
    text(xRight - textWidth(s, size), y, s, fg, size);
}

void textFit(int x, int y, int w, const char* s, uint16_t fg, uint8_t size)
{
    const int maxChars = w / (CHAR_W * size);
    if (maxChars <= 0) return;
    const int len = (int)strlen(s);
    if (len <= maxChars) {
        text(x, y, s, fg, size);
        return;
    }
    char buf[64];
    int keep = maxChars - 1;
    if (keep > (int)sizeof(buf) - 2) keep = sizeof(buf) - 2;
    memcpy(buf, s, keep);
    buf[keep] = '~';   // truncation marker
    buf[keep + 1] = 0;
    text(x, y, buf, fg, size);
}

// ------------------------------------------------------------
// Chrome
// ------------------------------------------------------------

void drawAppHeader(const char* title)
{
    auto& g = gfx();
    g.fillRect(0, 0, SCREEN_W, APP_HEADER_H, C_HEADER);
    textFit(3, 3, SCREEN_W - 26, title, C_TEXT);
    drawWifiIndicator(SCREEN_W - 2, 2);
}

void drawFooter(const char* line1, const char* line2)
{
    auto& g = gfx();
    char msg[48];
    bool isError = false;

    if (noticeActive(msg, sizeof(msg), &isError)) {
        // Notices replace the key hints so they are always readable.
        const uint16_t bg = isError ? C_ERR : C_SELECT_TEXT;
        const uint16_t fg = isError ? C_TEXT : C_BG;
        g.fillRect(0, FOOTER_Y, SCREEN_W, APP_FOOTER_H, bg);
        const int w = textWidth(msg);
        textFit(w < SCREEN_W - 8 ? (SCREEN_W - w) / 2 : 4, FOOTER_Y + 8, SCREEN_W - 8, msg, fg);
        return;
    }

    g.fillRect(0, FOOTER_Y, SCREEN_W, APP_FOOTER_H, C_BG);
    g.drawFastHLine(0, FOOTER_Y, SCREEN_W, C_FAINT);
    if (line1 && line1[0]) textFit(4, FOOTER_Y + 4, SCREEN_W - 8, line1, C_DIM);
    if (line2 && line2[0]) textFit(4, FOOTER_Y + 14, SCREEN_W - 8, line2, C_DIM);
}

void drawScreenBase(const char* title)
{
    gfx().fillScreen(C_BG);
    drawAppHeader(title);
}

void drawScreenChrome(const char* title, const char* footer1, const char* footer2)
{
    drawScreenBase(title);
    drawFooter(footer1, footer2);
}

void drawList(int count, int selected, ListRowFn fn)
{
    drawListAt(LIST_Y, LIST_ROWS, count, selected, fn);
}

void drawListAt(int listY, int listRows, int count, int selected, ListRowFn fn)
{
    auto& g = gfx();
    if (count <= 0) return;

    int first = 0;
    if (selected >= listRows) first = selected - listRows + 1;
    const bool scroll = count > listRows;
    const int rowW = SCREEN_W - (scroll ? 8 : 4);

    for (int row = 0; row < listRows; ++row) {
        const int idx = first + row;
        if (idx >= count) break;

        ListRow r;
        r.left[0] = 0;
        r.right[0] = 0;
        r.color = C_TEXT;
        fn(idx, r);

        const int y = listY + row * LIST_ROW_H;
        const bool sel = idx == selected;
        if (sel) g.fillRoundRect(2, y, rowW, LIST_ROW_H - 1, 3, C_SELECT);

        const uint16_t fg = sel ? C_SELECT_TEXT : r.color;
        const int rightW = textWidth(r.right);
        textFit(7, y + 4, rowW - 10 - (rightW ? rightW + 6 : 0), r.left, fg);
        if (rightW) textRight(rowW - 3, y + 4, r.right, sel ? C_SELECT_TEXT : C_DIM);
    }

    if (scroll) {
        const int trackH = listRows * LIST_ROW_H - 2;
        int thumbH = trackH * listRows / count;
        if (thumbH < 4) thumbH = 4;
        const int thumbY = listY + (trackH - thumbH) * first / (count - listRows);
        g.fillRect(SCREEN_W - 4, listY, 2, trackH, C_PANEL);
        g.fillRect(SCREEN_W - 4, thumbY, 2, thumbH, C_DIM);
    }
}

void drawBar(int x, int y, int w, int h, uint32_t value, uint32_t max, uint16_t color)
{
    auto& g = gfx();
    g.drawRect(x, y, w, h, C_FAINT);
    if (!max) return;
    if (value > max) value = max;
    const int fill = (int)((uint64_t)(w - 2) * value / max);
    if (fill > 0) g.fillRect(x + 1, y + 1, fill, h - 2, color);
}

} // namespace ui
