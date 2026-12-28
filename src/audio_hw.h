#pragma once

// Ownership of the Cardputer audio peripherals.
//
// Operation is strictly half duplex: speaker and microphone share GPIO43 and
// are never active together. rx_audio holds the lock only while writing a
// packet; tx_voice holds it for the whole PTT session.

#include <Arduino.h>

// volume: stored 0..255 level; boostPercent: 0..100 software boost over 100 %.
bool audioHwBegin(uint8_t volume, uint8_t boostPercent);

// Streams 8 kHz mono PCM to the speaker. Fails fast (drops) while TX owns
// the audio path.
bool audioHwPlay(const int16_t* pcm8k, size_t samples);

// tx_voice: stop the speaker and own the audio path until released.
bool audioHwAcquireForTx(TickType_t wait);
void audioHwReleaseFromTx();     // restarts the speaker

// Plays 8 kHz PCM while tx_voice holds the audio path (microphone test).
bool audioHwPlayHeld(const int16_t* pcm8k, size_t samples);

void audioHwSetVolume(uint8_t volume, uint8_t boostPercent);
