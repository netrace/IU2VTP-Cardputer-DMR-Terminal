#pragma once

// Minimal ST7789V2 driver: init, orientation, backlight and DMA pushes of
// rows from a 240x135 big endian RGB565 framebuffer.

#include <stddef.h>
#include <stdint.h>

namespace hal {

constexpr int LCD_W = 240;
constexpr int LCD_H = 135;

bool lcdBegin(bool flip180);
void lcdSetFlip(bool flip180);
void lcdSetBacklight(uint8_t level);   // 0..255

// Pushes rows [y0, y1) of the framebuffer (which must be DMA capable).
void lcdPushRows(const uint16_t* framebuffer, int y0, int y1);

} // namespace hal
