// WebAssembly entry points of the browser side AMBE+2 decoder.
//
// Same code as the firmware RX path: DMR rW/rX/rY/rZ deinterleave, the
// ESP32-optimized classic mbelib and the loudness normalization (AGC).
// One call decodes one 9 byte DMR AMBE frame into 160 PCM samples (8 kHz).

#include <stdint.h>

#include "audio_agc.h"
#include "dmr_ambe_mapping.h"

extern "C" {
#include "mbelib.h"
}

#define WASM_EXPORT(name) extern "C" __attribute__((export_name(name)))

static mbe_parms s_cur, s_prev, s_prevEnhanced;
static AudioAgc s_agc = {agc::GAIN_START, 0, 0};
static uint8_t s_in[27];
static int16_t s_out[480];

WASM_EXPORT("input_ptr") uint8_t* inputPtr() { return s_in; }
WASM_EXPORT("output_ptr") int16_t* outputPtr() { return s_out; }

// Starts a new call: fresh decoder state and AGC.
WASM_EXPORT("reset") void reset()
{
    mbe_initMbeParms(&s_cur, &s_prev, &s_prevEnhanced);
    agcReset(s_agc);
}

WASM_EXPORT("configure_agc") void configureAgc(int enabled, int level, int maxBoostDb)
{
    agcApplySettings(enabled != 0, (uint8_t)level, (uint8_t)maxBoostDb);
}

// Decodes the 27 byte ODTP payload in input_ptr (3 frames) to 480 samples
// in output_ptr. Returns the number of samples.
WASM_EXPORT("decode_packet") int decodePacket()
{
    for (int f = 0; f < 3; ++f) {
        char ambe_fr[4][24];
        char ambe_d[49] = {0};
        dmrInterleaved72ToMbelib(s_in + f * 9, ambe_fr);
        int errs = 0, errs2 = 0;
        char errStr[64] = {0};
        float synth[160];
        mbe_processAmbe3600x2450Framef(synth, &errs, &errs2, errStr, ambe_fr, ambe_d,
                                       &s_cur, &s_prev, &s_prevEnhanced, 1);
        agcProcess(s_agc, synth, s_out + f * 160, 160);
    }
    return 480;
}
