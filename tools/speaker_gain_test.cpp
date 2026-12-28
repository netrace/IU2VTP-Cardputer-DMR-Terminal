// Host test for src/hal/speaker_gain.h: volume law and boost soft limiter.
// Build: g++ -std=c++17 -Wall -Isrc tools/speaker_gain_test.cpp -o /tmp/speaker_gain_test

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "hal/speaker_gain.h"

using namespace hal;

static int g_fail = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                               \
        }                                                           \
    } while (0)

int main()
{
    // 0..100 % keeps the original law and plain saturation.
    CHECK(speakerGainQ15(0, 0) == 0);
    CHECK(speakerGainQ15(170, 0) == speakerVolumeQ15(170));
    const int32_t unity = speakerGainQ15(255, 0);
    CHECK(unity > 32000 && unity <= 32768);
    CHECK(!speakerGainBoosted(unity));
    for (int x = -32768; x <= 32767; x += 7)
        CHECK(speakerApplyGain(x, unity, false) == speakerSat16((x * unity) >> 15));

    // Boost: monotonic, about x2 at 200 %.
    int32_t prev = unity;
    for (int b = 1; b <= 100; ++b) {
        const int32_t g = speakerGainQ15(255, b);
        CHECK(g > prev);
        CHECK(speakerGainBoosted(g));
        prev = g;
    }
    CHECK(std::abs(speakerGainQ15(255, 100) - 2 * unity) <= 1);
    CHECK(speakerGainQ15(255, 250) == speakerGainQ15(255, 100));   // clamped

    // Soft limiter: identity below the knee, odd, monotonic, never clips,
    // continuous at the knee.
    for (int x = -SPK_KNEE; x <= SPK_KNEE; ++x) CHECK(speakerSoftLimit(x) == x);
    int last = speakerSoftLimit(-65536);
    for (int x = -65536; x <= 65536; ++x) {
        const int y = speakerSoftLimit(x);
        CHECK(y >= last);
        CHECK(y == -speakerSoftLimit(-x));
        CHECK(y < 32767 && y > -32767);
        last = y;
    }
    CHECK(std::abs(speakerSoftLimit(SPK_KNEE + 1) - (SPK_KNEE + 1)) <= 1);

    // At 200 % a full scale AGC peak (28000) stays below full scale, and a
    // typical voice level (2600 RMS) is boosted by about 2x untouched.
    const int32_t g200 = speakerGainQ15(255, 100);
    const int16_t peak = speakerApplyGain(28000, g200, true);
    CHECK(peak > 28000 && peak < 32767);
    const int16_t voice = speakerApplyGain(2600, g200, true);
    CHECK(voice > 5000 && voice < 5300);

    // RMS gain on a loud sine at 200 %: louder than 100 %, distortion bounded.
    double e100 = 0, e200 = 0;
    for (int i = 0; i < 8000; ++i) {
        const int s = (int)std::lround(20000.0 * std::sin(2 * M_PI * 440.0 * i / 8000.0));
        const double a = speakerApplyGain(s, unity, false);
        const double b = speakerApplyGain(s, g200, true);
        e100 += a * a;
        e200 += b * b;
    }
    const double gainDb = 10.0 * std::log10(e200 / e100);
    CHECK(gainDb > 3.0 && gainDb < 6.1);

    if (g_fail) {
        std::printf("speaker_gain_test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("speaker_gain_test: all checks passed (loud sine at 200%%: +%.1f dB)\n", gainDb);
    return 0;
}
