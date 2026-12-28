#pragma once

// Direct I2S drivers for the Cardputer speaker (NS4168, I2S1) and the PDM
// microphone (SPM1423, I2S0). The two share GPIO43, so only one may be
// started at a time: the caller (audio_hw) enforces that.

#include <freertos/FreeRTOS.h>
#include <stddef.h>
#include <stdint.h>

namespace hal {

constexpr uint32_t SPEAKER_RATE = 16000;   // 8 kHz voice is upsampled 2x
constexpr uint32_t MIC_RATE = 16000;

bool speakerStart();
void speakerStop();
bool speakerRunning();
// Plays 8 kHz mono PCM with a Q15 gain from speakerGainQ15() (speaker_gain.h;
// above unity the soft limiter is applied). Blocks while the DMA ring is
// full (natural pacing). Returns false on timeout.
bool speakerWrite8k(const int16_t* pcm, size_t samples, int32_t gainQ15, TickType_t wait);

bool micStart();
void micSetGainDb(int db);   // 0 dB = reference gain (x8)
void micStop();
// Reads 16 kHz mono PCM with DC removal and the reference gain applied.
bool micRead16k(int16_t* out, size_t samples, TickType_t wait);

} // namespace hal
