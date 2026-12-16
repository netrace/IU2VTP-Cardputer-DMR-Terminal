// Native reference for tools/web/wasm_check.mjs: decodes the same
// pseudo random DMR AMBE packets as the WebAssembly decoder, with the same
// code (deinterleave, mbelib, AGC), and writes the PCM to argv[1].
#include <cstdint>
#include <cstdio>

#include "audio_agc.h"
#include "dmr_ambe_mapping.h"

extern "C" {
#include "mbelib.h"
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    mbe_parms cur, prev, prevEnhanced;
    mbe_initMbeParms(&cur, &prev, &prevEnhanced);
    AudioAgc agcState = {agc::GAIN_START, 0, 0};
    agcReset(agcState);
    FILE* f = fopen(argv[1], "wb");
    if (!f) return 1;
    uint32_t st = 12345;
    for (int k = 0; k < 400; ++k) {
        uint8_t pkt[27];
        for (uint8_t& b : pkt) {
            st ^= st << 13; st ^= st >> 17; st ^= st << 5;
            b = st & 0xFF;
        }
        for (int fr = 0; fr < 3; ++fr) {
            char ambe_fr[4][24];
            char ambe_d[49] = {0};
            dmrInterleaved72ToMbelib(pkt + fr * 9, ambe_fr);
            int e1 = 0, e2 = 0;
            char es[64] = {0};
            float synth[160];
            int16_t pcm[160];
            mbe_processAmbe3600x2450Framef(synth, &e1, &e2, es, ambe_fr, ambe_d, &cur, &prev, &prevEnhanced, 1);
            agcProcess(agcState, synth, pcm, 160);
            fwrite(pcm, sizeof(int16_t), 160, f);
        }
    }
    fclose(f);
    return 0;
}
