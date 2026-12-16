#pragma once

// RX voice path (protected, known good):
//
//   27 byte ODTP DMR audio
//   -> 3 x 9 byte AMBE frames
//   -> DMR rW/rX/rY/rZ deinterleave
//   -> classic mbelib
//   -> 8 kHz mono PCM
//   -> Cardputer speaker

#include <Arduino.h>

bool rxAudioBegin();
void rxAudioPush(const uint8_t payload27[27]);   // called by net
void rxAudioFlush();

struct RxAudioStats {
    uint32_t queued;
    uint32_t drops;
    uint32_t played;
    uint32_t framesDecoded;
    uint32_t decodeAvgUs;
    uint32_t decodeMaxUs;
    uint32_t peak;
    uint32_t clips;
    uint32_t underruns;   // gaps heard during a call (decoder too slow / jitter)
};

RxAudioStats rxAudioStats();
