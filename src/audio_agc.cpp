#include "audio_agc.h"

#include <math.h>

void agcReset(AudioAgc& a)
{
    a.gain = agc::GAIN_START;
}

void agcProcess(AudioAgc& a, const float* in, int16_t* out, size_t n)
{
    if (!n) return;

    float sumSq = 0.0f;
    float peak = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const float v = in[i];
        sumSq += v * v;
        const float m = fabsf(v);
        if (m > peak) peak = m;
    }
    const float rms = sqrtf(sumSq / (float)n);

    float desired = a.gain;   // gate: hold during pauses and noise
    if (rms > agc::GATE_RMS) {
        desired = agc::TARGET_RMS / rms;
        if (desired > agc::GAIN_MAX) desired = agc::GAIN_MAX;
        if (desired < agc::GAIN_MIN) desired = agc::GAIN_MIN;
    }
    if (peak * desired > agc::LIMIT) {
        desired = agc::LIMIT / peak;
        ++a.limited;
    }

    float g0, g1;
    if (desired < a.gain) {
        g0 = g1 = desired;                                   // attack: now
    } else {
        g0 = a.gain;
        g1 = a.gain + (desired - a.gain) * agc::RELEASE;     // release: slow
    }
    a.gain = g1;

    const float step = (g1 - g0) / (float)n;
    float g = g0;
    for (size_t i = 0; i < n; ++i, g += step) {
        float v = in[i] * g;
        if (v > 32767.0f) { v = 32767.0f; ++a.clipped; }
        else if (v < -32768.0f) { v = -32768.0f; ++a.clipped; }
        out[i] = (int16_t)lrintf(v);
    }
}
