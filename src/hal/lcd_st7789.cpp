#include "lcd_st7789.h"

#include <driver/ledc.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

#include "board.h"

namespace hal {

namespace {

// ST7789 commands.
constexpr uint8_t CMD_SWRESET = 0x01;
constexpr uint8_t CMD_SLPOUT = 0x11;
constexpr uint8_t CMD_NORON = 0x13;
constexpr uint8_t CMD_INVON = 0x21;
constexpr uint8_t CMD_DISPON = 0x29;
constexpr uint8_t CMD_CASET = 0x2A;
constexpr uint8_t CMD_RASET = 0x2B;
constexpr uint8_t CMD_RAMWR = 0x2C;
constexpr uint8_t CMD_MADCTL = 0x36;
constexpr uint8_t CMD_IDMOFF = 0x38;
constexpr uint8_t CMD_COLMOD = 0x3A;

// MADCTL bits.
constexpr uint8_t MAD_MY = 0x80, MAD_MX = 0x40, MAD_MV = 0x20, MAD_ML = 0x10;
constexpr uint8_t MAD_BGR = 0x08, MAD_MH = 0x04;

// Landscape orientations of the 135x240 glass at controller offset (52, 40).
struct Orientation {
    uint8_t madctl;
    uint16_t colStart;
    uint16_t rowStart;
};
constexpr Orientation LANDSCAPE = {MAD_MV | MAD_MX | MAD_MH | MAD_BGR, 40, 53};
constexpr Orientation LANDSCAPE_FLIPPED = {MAD_MV | MAD_MY | MAD_ML | MAD_BGR, 40, 52};

// Vendor init sequence for this panel (gate, VCOM, power, gamma).
constexpr uint8_t INIT_SEQ[] = {
    0xB7, 1, 0x35,
    0xBB, 1, 0x28,
    0xC0, 1, 0x0C,
    0xC2, 2, 0x01, 0xFF,
    0xC3, 1, 0x10,
    0xC4, 1, 0x20,
    0xD0, 2, 0xA4, 0xA1,
    0xB0, 2, 0x00, 0xC0,
    0xE0, 14, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17,
    0xE1, 14, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E,
    0x00,   // end
};

constexpr ledc_channel_t BL_CHANNEL = LEDC_CHANNEL_7;
constexpr ledc_timer_t BL_TIMER = LEDC_TIMER_3;

spi_device_handle_t s_spi = nullptr;
Orientation s_orient = LANDSCAPE;

inline void dc(bool data) { gpio_set_level(board::LCD_DC, data ? 1 : 0); }

void send(const void* data, size_t len, bool keepCs = false)
{
    if (!len) return;
    spi_transaction_t t = {};
    t.length = len * 8;
    if (keepCs) t.flags |= SPI_TRANS_CS_KEEP_ACTIVE;   // bus is acquired
    if (len <= 4) {
        t.flags |= SPI_TRANS_USE_TXDATA;
        memcpy(t.tx_data, data, len);
    } else {
        t.tx_buffer = data;
    }
    spi_device_polling_transmit(s_spi, &t);
}

void command(uint8_t cmd)
{
    dc(false);
    send(&cmd, 1);
    dc(true);
}

void commandData(uint8_t cmd, const uint8_t* data, size_t len)
{
    command(cmd);
    send(data, len);
}

void setWindow(int x0, int y0, int x1, int y1)
{
    const uint16_t xs = x0 + s_orient.colStart, xe = x1 + s_orient.colStart;
    const uint16_t ys = y0 + s_orient.rowStart, ye = y1 + s_orient.rowStart;
    const uint8_t ca[4] = {(uint8_t)(xs >> 8), (uint8_t)xs, (uint8_t)(xe >> 8), (uint8_t)xe};
    const uint8_t ra[4] = {(uint8_t)(ys >> 8), (uint8_t)ys, (uint8_t)(ye >> 8), (uint8_t)ye};
    commandData(CMD_CASET, ca, 4);
    commandData(CMD_RASET, ra, 4);
    command(CMD_RAMWR);
}

void backlightBegin()
{
    ledc_timer_config_t timer = {};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_8_BIT;
    timer.timer_num = BL_TIMER;
    timer.freq_hz = 1000;
    timer.clk_cfg = LEDC_AUTO_CLK;
    ledc_timer_config(&timer);

    ledc_channel_config_t ch = {};
    ch.gpio_num = board::LCD_BACKLIGHT;
    ch.speed_mode = LEDC_LOW_SPEED_MODE;
    ch.channel = BL_CHANNEL;
    ch.timer_sel = BL_TIMER;
    ch.duty = 0;
    ledc_channel_config(&ch);
}

} // namespace

bool lcdBegin(bool flip180)
{
    gpio_config_t io = {};
    io.pin_bit_mask = (1ULL << board::LCD_DC) | (1ULL << board::LCD_RST);
    io.mode = GPIO_MODE_OUTPUT;
    gpio_config(&io);

    spi_bus_config_t bus = {};
    bus.mosi_io_num = board::LCD_MOSI;
    bus.miso_io_num = -1;
    bus.sclk_io_num = board::LCD_SCLK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = LCD_W * LCD_H * 2;
    if (spi_bus_initialize(board::LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;

    spi_device_interface_config_t dev = {};
    dev.clock_speed_hz = board::LCD_SPI_HZ;
    dev.mode = 0;
    dev.spics_io_num = board::LCD_CS;
    dev.queue_size = 1;
    dev.flags = SPI_DEVICE_HALFDUPLEX;   // write only, no MISO
    if (spi_bus_add_device(board::LCD_SPI_HOST, &dev, &s_spi) != ESP_OK) return false;

    backlightBegin();

    // Hardware then software reset.
    gpio_set_level(board::LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(board::LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
    command(CMD_SWRESET);
    vTaskDelay(pdMS_TO_TICKS(120));

    for (const uint8_t* p = INIT_SEQ; *p; ) {
        const uint8_t cmd = p[0], len = p[1];
        commandData(cmd, p + 2, len);
        p += 2 + len;
    }

    const uint8_t colmod = 0x55;   // 16 bit RGB565
    commandData(CMD_COLMOD, &colmod, 1);
    lcdSetFlip(flip180);
    command(CMD_INVON);            // this glass needs inversion for true colors
    command(CMD_SLPOUT);
    vTaskDelay(pdMS_TO_TICKS(130));
    command(CMD_IDMOFF);
    command(CMD_NORON);
    command(CMD_DISPON);
    return true;
}

void lcdSetFlip(bool flip180)
{
    s_orient = flip180 ? LANDSCAPE_FLIPPED : LANDSCAPE;
    commandData(CMD_MADCTL, &s_orient.madctl, 1);
}

void lcdSetBacklight(uint8_t level)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL, level);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL);
}

void lcdPushRows(const uint16_t* framebuffer, int y0, int y1)
{
    if (y1 <= y0) return;
    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    setWindow(0, y0, LCD_W - 1, y1 - 1);
    // Rows are contiguous in the framebuffer, so they stream straight from
    // it by DMA. One SPI DMA transaction is limited to 32 KB on the ESP32-S3,
    // so send at most 64 rows (30 KB) per transaction, keeping CS asserted
    // between chunks so the panel sees one continuous RAMWR.
    constexpr int MAX_ROWS = 64;
    for (int y = y0; y < y1; y += MAX_ROWS) {
        const int rows = (y1 - y) < MAX_ROWS ? (y1 - y) : MAX_ROWS;
        send(framebuffer + y * LCD_W, (size_t)rows * LCD_W * 2, y + rows < y1);
    }
    spi_device_release_bus(s_spi);
}

} // namespace hal
