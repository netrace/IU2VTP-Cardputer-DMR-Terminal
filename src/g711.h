#pragma once

// G.711 mu-law: 8 bit logarithmic voice samples. Used for the microphone
// test buffer (3 s = 24 KB) and suitable for network streaming.

#include <stdint.h>

inline uint8_t g711Encode(int16_t pcm)
{
    constexpr int BIAS = 0x84, CLIP = 32635;
    int s = pcm;
    const uint8_t sign = s < 0 ? 0x80 : 0;
    if (s < 0) s = -s;
    if (s > CLIP) s = CLIP;
    s += BIAS;
    int exponent = 7;
    for (int mask = 0x4000; (s & mask) == 0 && exponent > 0; mask >>= 1) --exponent;
    const int mantissa = (s >> (exponent + 3)) & 0x0F;
    return (uint8_t)~(sign | (exponent << 4) | mantissa);
}

inline int16_t g711Decode(uint8_t u)
{
    u = ~u;
    const int sign = u & 0x80, exponent = (u >> 4) & 0x07, mantissa = u & 0x0F;
    int s = ((mantissa << 3) + 0x84) << exponent;
    s -= 0x84;
    return (int16_t)(sign ? -s : s);
}
