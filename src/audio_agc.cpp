#include "audio_agc.h"

#include <math.h>

AgcConfig g_agcConfig;

void agcApplySettings(bool enabled, uint8_t level, uint8_t maxBoostDb)
{
    static const float TARGETS[3] = {1800.0f, agc::TARGET_RMS, 3700.0f};   // ~-25, -22, -19 dBFS
    g_agcConfig.targetRms = TARGETS[level <= 2 ? level : 1];
    g_agcConfig.gainMax = agc::GAIN_START * powf(10.0f, (float)maxBoostDb / 20.0f);
    g_agcConfig.enabled = enabled;
}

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
    if (!g_agcConfig.enabled) {
        desired = agc::GAIN_START;   // the classic fixed level, still peak limited
    } else if (rms > agc::GATE_RMS) {
        const float gainMax = g_agcConfig.gainMax;
        desired = g_agcConfig.targetRms / rms;
        if (desired > gainMax) desired = gainMax;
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
