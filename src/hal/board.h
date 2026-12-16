#pragma once

// M5Stack Cardputer (original, StampS3) hardware map.
//
// Values taken from the vendor board definitions (M5GFX / M5Unified /
// M5Cardputer). The Cardputer ADV uses a different keyboard (TCA8418 over
// I2C) and audio codec (ES8311) and is not supported by these drivers.

#include <driver/gpio.h>
#include <driver/i2s.h>
#include <driver/spi_master.h>

namespace board {

// ST7789V2 LCD, 135x240 glass inside a 240x320 controller, SPI write only.
constexpr spi_host_device_t LCD_SPI_HOST = SPI3_HOST;
constexpr int LCD_SPI_HZ = 40 * 1000 * 1000;
constexpr gpio_num_t LCD_MOSI = GPIO_NUM_35;
constexpr gpio_num_t LCD_SCLK = GPIO_NUM_36;
constexpr gpio_num_t LCD_CS = GPIO_NUM_37;
constexpr gpio_num_t LCD_DC = GPIO_NUM_34;
constexpr gpio_num_t LCD_RST = GPIO_NUM_33;
constexpr gpio_num_t LCD_BACKLIGHT = GPIO_NUM_38;

// Keyboard matrix: a 74HC138 decoder drives 8 rows from 3 address lines,
// 7 column inputs with pull ups read low when a key is pressed.
constexpr gpio_num_t KB_ADDR[3] = {GPIO_NUM_8, GPIO_NUM_9, GPIO_NUM_11};
constexpr gpio_num_t KB_COL[7] = {GPIO_NUM_13, GPIO_NUM_15, GPIO_NUM_3, GPIO_NUM_4,
                                  GPIO_NUM_5, GPIO_NUM_6, GPIO_NUM_7};

// G0 / BtnA on the StampS3, active low.
constexpr gpio_num_t BUTTON_G0 = GPIO_NUM_0;

// NS4168 I2S class D speaker amplifier.
constexpr i2s_port_t SPK_I2S = I2S_NUM_1;
constexpr gpio_num_t SPK_BCK = GPIO_NUM_41;
constexpr gpio_num_t SPK_WS = GPIO_NUM_43;
constexpr gpio_num_t SPK_DOUT = GPIO_NUM_42;

// SPM1423 PDM microphone. Its clock shares GPIO43 with the speaker word
// select, which is one more reason operation is strictly half duplex.
constexpr i2s_port_t MIC_I2S = I2S_NUM_0;   // PDM RX exists only on I2S0
constexpr gpio_num_t MIC_CLK = GPIO_NUM_43;
constexpr gpio_num_t MIC_DATA = GPIO_NUM_46;

} // namespace board
