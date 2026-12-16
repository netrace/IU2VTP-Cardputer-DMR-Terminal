#pragma once

// TX voice path (protected, known good), run by the tx_voice task:
//
//   Cardputer mic 16 kHz
//   -> 8 kHz / 160 PCM samples
//   -> blip25 half rate AMBE+2
//   -> DMR rW/rX/rY/rZ interleave
//   -> 3 x 9 byte frames
//   -> ODTP 0x0920 (paced by the net task)
//
// Half duplex only. BUSY / FAILURE / network loss abort TX, and the maximum
// TX duration is bounded by TX_MAX_MS.

#include <Arduino.h>

struct TxRequest {
    uint32_t sourceId;
    uint32_t destinationId;
    bool privateCall;
};

struct TxVoiceStatus {
    bool active;
    uint32_t startedMs;
    uint32_t micPeak;
    uint32_t micFrames;
    uint32_t ambeFrames;
    uint32_t packets;
    uint32_t drops;
};

bool txVoiceBegin();
bool txVoiceBackendAvailable();

void txVoiceStart(const TxRequest& req);   // PTT pressed
void txVoiceStop();                        // PTT released

bool txVoiceActive();

// Microphone test "as others hear you": records 3 s through the TX chain
// (mic gain, AMBE+2 encoder) and plays it back through the RX chain
// (AMBE decoder, AGC, volume).
enum MicTestPhase : uint8_t { MIC_TEST_IDLE, MIC_TEST_RECORDING, MIC_TEST_PLAYING };
void txVoiceMicTest();
MicTestPhase txVoiceMicTestPhase();
uint32_t txVoiceMicTestPhaseMs();   // time spent in the current phase
uint32_t txVoiceMicPeak();          // live microphone peak, 0..32767
TxVoiceStatus txVoiceStatus();
