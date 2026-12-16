#pragma once

// Software framebuffer for the 240x135 LCD with a handful of primitives.
//
// Pixels are stored big endian RGB565, exactly what the ST7789 expects, so
// rows go to the panel by DMA without any conversion. Colors are passed as
// normal RGB565 values and swapped once per primitive.

#include <stddef.h>
#include <stdint.h>

namespace hal {

class Canvas {
public:
    static constexpr int W = 240;
    static constexpr int H = 135;

    bool begin();                     // allocates the DMA capable buffer
    uint16_t* buffer() { return fb_; }

    void fillScreen(uint16_t color);
    void fillRect(int x, int y, int w, int h, uint16_t color);
    void drawFastHLine(int x, int y, int w, uint16_t color);
    void drawFastVLine(int x, int y, int h, uint16_t color);
    void drawRect(int x, int y, int w, int h, uint16_t color);
    void fillRoundRect(int x, int y, int w, int h, int r, uint16_t color);
    void drawRoundRect(int x, int y, int w, int h, int r, uint16_t color);
    void drawLine(int x0, int y0, int x1, int y1, uint16_t color);

    // Built in 5x7 font in a 6x8 cell, integer scaled. Transparent background.
    int drawText(int x, int y, const char* s, uint16_t color, uint8_t scale = 1);

    // Pushes only the 8 row bands whose contents changed since last time.
    void present(bool forceAll = false);

private:
    uint16_t* fb_ = nullptr;
    static constexpr int BAND_H = 8;
    static constexpr int BAND_COUNT = (H + BAND_H - 1) / BAND_H;
    uint32_t bandHash_[BAND_COUNT] = {};
    bool first_ = true;

    inline void pixel(int x, int y, uint16_t be)
    {
        if ((unsigned)x < (unsigned)W && (unsigned)y < (unsigned)H) fb_[y * W + x] = be;
    }
    void span(int x, int y, int w, uint16_t be);
};

inline uint16_t toPanel(uint16_t rgb565) { return (uint16_t)((rgb565 >> 8) | (rgb565 << 8)); }

} // namespace hal
