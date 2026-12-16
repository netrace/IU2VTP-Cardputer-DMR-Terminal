#include "i2s_audio.h"

#include <driver/i2s.h>
#include <math.h>
#include <string.h>

#include "board.h"

namespace hal {

namespace {

// Speaker gain follows the vendor library law, out = in * 16 * v^2 * 255^2 / 2^36,
// i.e. roughly (v / 257)^2, kept here as a Q15 factor.
inline int32_t volumeToQ15(uint8_t v)
{
    return (int32_t)(((uint64_t)v * v * 1040400u) >> 21);
}

// Microphone: the vendor PDM path averages 2x oversampled data with a
// magnification of 16, a net gain of about 8 after DC removal. That x8 is
// the 0 dB reference of the user setting; the default +2 dB (about x10)
// was chosen after the first on air test with the Parrot. Q8 fixed point.
volatile int32_t s_micGainQ8 = 2578;   // 8 * 10^(2/20) * 256

constexpr size_t SPK_CHUNK = 160;             // 8 kHz input samples per pass
constexpr size_t MIC_CHUNK = 320;

bool s_spkRunning = false;
bool s_micRunning = false;
int16_t s_spkPrev = 0;
int16_t s_spkOut[SPK_CHUNK * 2 * 2];         // 2x upsample, stereo

int32_t s_dcX1 = 0, s_dcY1 = 0;               // mic DC blocker state (Q8)
int16_t s_micRaw[MIC_CHUNK];

inline int16_t sat16(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

} // namespace

// ------------------------------------------------------------
// Speaker
// ------------------------------------------------------------

bool speakerStart()
{
    if (s_spkRunning) return true;

    i2s_config_t cfg = {};
    cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    cfg.sample_rate = SPEAKER_RATE;
    cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.dma_buf_count = 8;
    cfg.dma_buf_len = 480;              // 8 x 30 ms = 240 ms of jitter headroom
    cfg.use_apll = false;
    cfg.tx_desc_auto_clear = true;      // underrun plays silence, not a loop
    if (i2s_driver_install(board::SPK_I2S, &cfg, 0, nullptr) != ESP_OK) return false;

    i2s_pin_config_t pins = {};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = board::SPK_BCK;
    pins.ws_io_num = board::SPK_WS;
    pins.data_out_num = board::SPK_DOUT;
    pins.data_in_num = I2S_PIN_NO_CHANGE;
    if (i2s_set_pin(board::SPK_I2S, &pins) != ESP_OK) {
        i2s_driver_uninstall(board::SPK_I2S);
        return false;
    }
    i2s_zero_dma_buffer(board::SPK_I2S);
    s_spkPrev = 0;
    s_spkRunning = true;
    return true;
}

void speakerStop()
{
    if (!s_spkRunning) return;
    i2s_driver_uninstall(board::SPK_I2S);
    s_spkRunning = false;
}

bool speakerRunning() { return s_spkRunning; }

bool speakerWrite8k(const int16_t* pcm, size_t samples, uint8_t volume, TickType_t wait)
{
    if (!s_spkRunning) return false;
    const int32_t g = volumeToQ15(volume);

    while (samples) {
        const size_t n = samples < SPK_CHUNK ? samples : SPK_CHUNK;
        int16_t* o = s_spkOut;
        int32_t prev = s_spkPrev;
        for (size_t i = 0; i < n; ++i) {
            const int32_t cur = pcm[i];
            // Linear interpolation 8 -> 16 kHz, then volume, both channels.
            const int16_t mid = sat16((((prev + cur) >> 1) * g) >> 15);
            const int16_t now = sat16((cur * g) >> 15);
            *o++ = mid; *o++ = mid;
            *o++ = now; *o++ = now;
            prev = cur;
        }
        s_spkPrev = (int16_t)prev;

        const size_t bytes = n * 2 * 2 * sizeof(int16_t);
        size_t written = 0;
        if (i2s_write(board::SPK_I2S, s_spkOut, bytes, &written, wait) != ESP_OK || written != bytes)
            return false;
        pcm += n;
        samples -= n;
    }
    return true;
}

// ------------------------------------------------------------
// Microphone
// ------------------------------------------------------------

bool micStart()
{
    if (s_micRunning) return true;

    i2s_config_t cfg = {};
    cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
    cfg.sample_rate = MIC_RATE;
    cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    cfg.channel_format = I2S_CHANNEL_FMT_ONLY_RIGHT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.dma_buf_count = 8;
    cfg.dma_buf_len = 320;              // 8 x 20 ms of capture headroom
    cfg.use_apll = false;
    if (i2s_driver_install(board::MIC_I2S, &cfg, 0, nullptr) != ESP_OK) return false;

    i2s_pin_config_t pins = {};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = I2S_PIN_NO_CHANGE;
    pins.ws_io_num = board::MIC_CLK;
    pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.data_in_num = board::MIC_DATA;
    if (i2s_set_pin(board::MIC_I2S, &pins) != ESP_OK) {
        i2s_driver_uninstall(board::MIC_I2S);
        return false;
    }
    i2s_zero_dma_buffer(board::MIC_I2S);
    s_dcX1 = s_dcY1 = 0;
    s_micRunning = true;
    return true;
}

void micSetGainDb(int db)
{
    if (db < -12) db = -12;
    if (db > 18) db = 18;
    s_micGainQ8 = (int32_t)lrintf(8.0f * 256.0f * powf(10.0f, (float)db / 20.0f));
}

void micStop()
{
    if (!s_micRunning) return;
    i2s_driver_uninstall(board::MIC_I2S);
    s_micRunning = false;
}

bool micRead16k(int16_t* out, size_t samples, TickType_t wait)
{
    if (!s_micRunning) return false;

    while (samples) {
        const size_t n = samples < MIC_CHUNK ? samples : MIC_CHUNK;
        size_t got = 0;
        if (i2s_read(board::MIC_I2S, s_micRaw, n * sizeof(int16_t), &got, wait) != ESP_OK ||
            got != n * sizeof(int16_t))
            return false;

        for (size_t i = 0; i < n; ++i) {
            // One pole DC blocker, pole 0.996 (about 10 Hz at 16 kHz), Q8 state.
            const int32_t x = (int32_t)s_micRaw[i] << 8;
            const int32_t y = x - s_dcX1 + ((s_dcY1 * 255) >> 8);
            s_dcX1 = x;
            s_dcY1 = y;
            out[i] = sat16(((y >> 8) * s_micGainQ8) >> 8);
        }
        out += n;
        samples -= n;
    }
    return true;
}

} // namespace hal
