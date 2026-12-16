#pragma once

// RX loudness normalization (automatic gain control) for decoded voice.
//
// Works on mbelib's float output in its native scale (the scale the old
// mbe_floattoshort() multiplied by 7 before hard clipping at +-32760) and
// produces int16 PCM. Every call is brought to the same average loudness;
// peaks are never allowed to clip.
//
// Per 20 ms frame (160 samples):
//   desired gain = TARGET_RMS / frame RMS, bounded to [GAIN_MIN, GAIN_MAX]
//   and lowered further so the frame peak stays under LIMIT.
//   Lower desired gain: applied at once (no clipping on attack).
//   Higher desired gain: approached slowly (release), ramped per sample.
//   Near silent frames hold the gain, so noise and pauses are not boosted.

#include <stddef.h>
#include <stdint.h>

struct AudioAgc {
    float gain;
    uint32_t limited;   // frames where the peak limiter lowered the gain
    uint32_t clipped;   // output samples still clamped (should stay 0)
};

namespace agc {
constexpr float TARGET_RMS = 2600.0f;      // ~ -22 dBFS in the int16 output
constexpr float LIMIT = 28000.0f;          // ~ -1.4 dBFS peak ceiling
constexpr float GAIN_START = 7.0f / 4.0f;  // the previous fixed level (x7, /4)
constexpr float GAIN_MIN = 0.05f;
constexpr float GAIN_MAX = 7.0f;           // +12 dB over the previous level
constexpr float GATE_RMS = 40.0f;          // input RMS below this: hold gain
constexpr float RELEASE = 0.03f;           // per frame, ~0.65 s time constant
} // namespace agc

// Runtime tuning, written by the UI task, read per frame by rx_audio.
struct AgcConfig {
    volatile bool enabled = true;                 // false: fixed GAIN_START, limiter kept
    volatile float targetRms = agc::TARGET_RMS;
    volatile float gainMax = agc::GAIN_MAX;
};
extern AgcConfig g_agcConfig;

// Maps the user settings (level 0..2, max boost 6/12/18 dB) to g_agcConfig.
void agcApplySettings(bool enabled, uint8_t level, uint8_t maxBoostDb);

void agcReset(AudioAgc& a);                // call at the start of each call
void agcProcess(AudioAgc& a, const float* in, int16_t* out, size_t n);
