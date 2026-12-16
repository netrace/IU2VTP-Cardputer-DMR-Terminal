// Host test for the RX loudness normalization (src/audio_agc.cpp).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../src/audio_agc.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

// Runs `frames` frames of a 400 Hz tone with the given mbelib-scale amplitude.
static double run(AudioAgc& a, float amp, int frames, int16_t* lastPeak)
{
    static double phase = 0;
    float in[160];
    int16_t out[160];
    double sumSq = 0;
    int peak = 0;
    for (int f = 0; f < frames; ++f) {
        for (int i = 0; i < 160; ++i) {
            in[i] = amp * (float)std::sin(phase);
            phase += 2 * M_PI * 400 / 8000;
        }
        agcProcess(a, in, out, 160);
        if (f >= frames - 10) {   // measure the settled tail
            for (int i = 0; i < 160; ++i) {
                sumSq += (double)out[i] * out[i];
                if (std::abs(out[i]) > peak) peak = std::abs(out[i]);
            }
        }
    }
    if (lastPeak) *lastPeak = (int16_t)peak;
    return std::sqrt(sumSq / 1600.0);
}

int main()
{
    AudioAgc a = {0, 0, 0};
    int16_t peak = 0;

    // 1. Very loud input: the old fixed path (x7 then clip) saturated it.
    agcReset(a);
    double rms = run(a, 20000.0f, 100, &peak);
    CHECK(a.clipped == 0, "loud input clipped %u samples", a.clipped);
    CHECK(peak <= (int)agc::LIMIT, "loud peak %d above limit", peak);
    CHECK(std::fabs(rms - agc::TARGET_RMS) < agc::TARGET_RMS * 0.15, "loud rms %.0f", rms);
    std::printf("loud   in=20000  -> rms %.0f peak %d gain %.3f\n", rms, peak, a.gain);

    // 2. Quiet input is raised towards the target, bounded by GAIN_MAX.
    agcReset(a);
    rms = run(a, 150.0f, 300, &peak);
    CHECK(a.gain <= agc::GAIN_MAX + 1e-3f, "quiet gain %.3f above max", a.gain);
    CHECK(rms > 150 * 0.707 * agc::GAIN_START * 2, "quiet input not raised: rms %.0f", rms);
    std::printf("quiet  in=150    -> rms %.0f peak %d gain %.3f\n", rms, peak, a.gain);

    // 3. Silence after speech holds the gain (no noise pumping).
    agcReset(a);
    run(a, 3000.0f, 100, nullptr);
    const float held = a.gain;
    run(a, 5.0f, 100, nullptr);
    CHECK(std::fabs(a.gain - held) < 1e-4f, "gain moved in silence %.3f -> %.3f", held, a.gain);
    std::printf("gate   silence   -> gain held at %.3f\n", a.gain);

    // 4. Sudden jump from quiet to very loud: no clipping on the attack.
    agcReset(a);
    run(a, 300.0f, 100, nullptr);
    const uint32_t before = a.clipped;
    run(a, 30000.0f, 5, &peak);
    CHECK(a.clipped == before, "attack clipped %u samples", a.clipped - before);
    CHECK(peak <= (int)agc::LIMIT, "attack peak %d", peak);
    std::printf("attack 300->30000 -> peak %d, clipped %u\n", peak, a.clipped - before);

    // 5. AGC off: fixed classic gain, limiter still prevents clipping.
    agcApplySettings(false, 1, 12);
    agcReset(a);
    rms = run(a, 1000.0f, 50, &peak);
    CHECK(std::fabs(a.gain - agc::GAIN_START) < 1e-4f, "AGC off gain %.3f", a.gain);
    const uint32_t clipBefore = a.clipped;
    run(a, 30000.0f, 20, &peak);
    CHECK(a.clipped == clipBefore && peak <= (int)agc::LIMIT, "AGC off must still limit");
    std::printf("off    in=1000   -> rms %.0f gain %.3f (fixed)\n", rms, a.gain);

    // 6. Loudness levels are ordered, and the max boost caps quiet stations.
    double lv[3];
    for (int l = 0; l < 3; ++l) {
        agcApplySettings(true, (uint8_t)l, 18);
        agcReset(a);
        lv[l] = run(a, 2000.0f, 200, nullptr);
    }
    CHECK(lv[0] < lv[1] && lv[1] < lv[2], "levels not ordered %.0f %.0f %.0f", lv[0], lv[1], lv[2]);
    agcApplySettings(true, 1, 6);
    agcReset(a);
    run(a, 50.0f, 400, nullptr);
    CHECK(a.gain <= agc::GAIN_START * 2.0f + 0.01f, "max boost 6 dB exceeded: %.3f", a.gain);
    std::printf("levels low/med/high rms %.0f / %.0f / %.0f\n", lv[0], lv[1], lv[2]);
    agcApplySettings(true, 1, 12);   // defaults

    if (failures) return 1;
    std::printf("RX AGC OK\n");
    return 0;
}
