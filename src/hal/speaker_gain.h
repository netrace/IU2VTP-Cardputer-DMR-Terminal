#pragma once

// Speaker gain law and soft limiter. Header only, so the host test
// (tools/speaker_gain_test.cpp) runs the same code as the firmware.
//
// 0..100 %: the original law, gain = (v / 257)^2 with v = 0..255, unchanged.
// 100..200 %: software boost, linear in amplitude from the 100 % gain up to
// twice that (+6 dB). Boosted samples go through a soft limiter instead of
// hard clipping: below the knee nothing changes, above it the curve bends
// smoothly towards full scale, so loud peaks get rounder, not square.

#include <stdint.h>

namespace hal {

constexpr int32_t SPK_UNITY_Q15 = 32768;
constexpr int32_t SPK_KNEE = 24576;             // 75 % of full scale
constexpr int32_t SPK_FULL = 32767;

inline int32_t speakerVolumeQ15(uint8_t v)
{
    return (int32_t)(((uint64_t)v * v * 1040400u) >> 21);
}

// volume: stored 0..255 level; boostPercent: 0..100 extra percent over 100 %.
inline int32_t speakerGainQ15(uint8_t volume, uint8_t boostPercent)
{
    if (!boostPercent) return speakerVolumeQ15(volume);
    if (boostPercent > 100) boostPercent = 100;
    return speakerVolumeQ15(255) * (100 + boostPercent) / 100;
}

inline bool speakerGainBoosted(int32_t gainQ15) { return gainQ15 > speakerVolumeQ15(255); }

// x: a sample already multiplied by the gain, up to about +-65534.
// Identity up to the knee, then y = K + R d / (R + d), which is continuous
// with slope 1 at the knee and never reaches full scale.
inline int16_t speakerSoftLimit(int32_t x)
{
    const int32_t a = x < 0 ? -x : x;
    if (a <= SPK_KNEE) return (int16_t)x;
    const int32_t r = SPK_FULL - SPK_KNEE;
    const int32_t d = a - SPK_KNEE;
    const int32_t y = SPK_KNEE + (int32_t)(((int64_t)r * d) / (r + d));
    return (int16_t)(x < 0 ? -y : y);
}

inline int16_t speakerSat16(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

// One output sample: plain saturation up to 100 %, soft limit when boosted.
inline int16_t speakerApplyGain(int32_t sample, int32_t gainQ15, bool boosted)
{
    const int32_t v = (sample * gainQ15) >> 15;
    return boosted ? speakerSoftLimit(v) : speakerSat16(v);
}

} // namespace hal
