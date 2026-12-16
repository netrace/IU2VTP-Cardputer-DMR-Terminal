#include "canvas.h"

#include <stdlib.h>
#include <string.h>

#include "font5x7.h"
#include "lcd_st7789.h"

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

namespace hal {

bool Canvas::begin()
{
#if defined(ESP_PLATFORM)
    fb_ = static_cast<uint16_t*>(heap_caps_malloc(W * H * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
#else
    fb_ = static_cast<uint16_t*>(malloc(W * H * 2));
#endif
    if (!fb_) return false;
    memset(fb_, 0, W * H * 2);
    first_ = true;
    return true;
}

void Canvas::span(int x, int y, int w, uint16_t be)
{
    if ((unsigned)y >= (unsigned)H) return;
    if (x < 0) { w += x; x = 0; }
    if (x + w > W) w = W - x;
    if (w <= 0) return;
    uint16_t* p = fb_ + y * W + x;
    while (w--) *p++ = be;
}

void Canvas::fillScreen(uint16_t color)
{
    const uint16_t be = toPanel(color);
    if ((be >> 8) == (be & 0xFF)) {
        memset(fb_, be & 0xFF, W * H * 2);
    } else {
        for (int i = 0; i < W * H; ++i) fb_[i] = be;
    }
}

void Canvas::fillRect(int x, int y, int w, int h, uint16_t color)
{
    const uint16_t be = toPanel(color);
    if (y < 0) { h += y; y = 0; }
    if (y + h > H) h = H - y;
    for (int r = 0; r < h; ++r) span(x, y + r, w, be);
}

void Canvas::drawFastHLine(int x, int y, int w, uint16_t color) { span(x, y, w, toPanel(color)); }

void Canvas::drawFastVLine(int x, int y, int h, uint16_t color)
{
    const uint16_t be = toPanel(color);
    for (int r = 0; r < h; ++r) pixel(x, y + r, be);
}

void Canvas::drawRect(int x, int y, int w, int h, uint16_t color)
{
    drawFastHLine(x, y, w, color);
    drawFastHLine(x, y + h - 1, w, color);
    drawFastVLine(x, y, h, color);
    drawFastVLine(x + w - 1, y, h, color);
}

// Rounded corners via a tiny per row inset table (radius up to 4 is all
// this UI uses; larger radii fall back to the same shape).
static int cornerInset(int r, int row)
{
    static const uint8_t inset[5][4] = {
        {0, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {2, 1, 0, 0}, {2, 1, 1, 0},
    };
    if (r > 4) r = 4;
    return row < 4 ? inset[r][row] : 0;
}

void Canvas::fillRoundRect(int x, int y, int w, int h, int r, uint16_t color)
{
    const uint16_t be = toPanel(color);
    for (int row = 0; row < h; ++row) {
        const int fromEdge = row < h - 1 - row ? row : h - 1 - row;
        const int in = cornerInset(r, fromEdge);
        span(x + in, y + row, w - 2 * in, be);
    }
}

void Canvas::drawRoundRect(int x, int y, int w, int h, int r, uint16_t color)
{
    const uint16_t be = toPanel(color);
    for (int row = 0; row < h; ++row) {
        const int fromEdge = row < h - 1 - row ? row : h - 1 - row;
        const int in = cornerInset(r, fromEdge);
        if (row == 0 || row == h - 1) {
            span(x + in, y + row, w - 2 * in, be);
        } else {
            pixel(x + in, y + row, be);
            pixel(x + w - 1 - in, y + row, be);
        }
    }
}

void Canvas::drawLine(int x0, int y0, int x1, int y1, uint16_t color)
{
    const uint16_t be = toPanel(color);
    const int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        pixel(x0, y0, be);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

int Canvas::drawText(int x, int y, const char* s, uint16_t color, uint8_t scale)
{
    const uint16_t be = toPanel(color);
    if (!scale) scale = 1;
    for (; *s; ++s, x += 6 * scale) {
        char c = *s;
        if (c < FONT_FIRST || c > FONT_LAST) c = '?';
        if (x >= W) break;
        if (x + 6 * scale <= 0) continue;
        const uint8_t* g = FONT_5X7 + (c - FONT_FIRST) * 5;
        for (int col = 0; col < 5; ++col) {
            uint8_t bits = g[col];
            for (int row = 0; bits; ++row, bits >>= 1) {
                if (!(bits & 1)) continue;
                if (scale == 1) {
                    pixel(x + col, y + row, be);
                } else {
                    for (int sy = 0; sy < scale; ++sy)
                        span(x + col * scale, y + row * scale + sy, scale, be);
                }
            }
        }
    }
    return x;
}

void Canvas::present(bool forceAll)
{
    // FNV-1a over 32 bit words: ~1k words per band, a few microseconds.
    auto hashBand = [this](int b) {
        const int y0 = b * BAND_H;
        const int rows = (y0 + BAND_H <= H) ? BAND_H : H - y0;
        const uint32_t* p = reinterpret_cast<const uint32_t*>(fb_ + y0 * W);
        uint32_t h = 2166136261u;
        for (int i = 0; i < rows * W / 2; ++i) h = (h ^ p[i]) * 16777619u;
        return h;
    };

    int runStart = -1;
    for (int b = 0; b <= BAND_COUNT; ++b) {
        bool changed = false;
        if (b < BAND_COUNT) {
            const uint32_t h = hashBand(b);
            changed = forceAll || first_ || h != bandHash_[b];
            bandHash_[b] = h;
        }
        if (changed) {
            if (runStart < 0) runStart = b;
        } else if (runStart >= 0) {
            const int y0 = runStart * BAND_H;
            const int y1 = b * BAND_H < H ? b * BAND_H : H;
            lcdPushRows(fb_, y0, y1);   // contiguous rows: one DMA burst
            runStart = -1;
        }
    }
    first_ = false;
}

} // namespace hal
