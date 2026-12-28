#include "audio_hw.h"

#include "hal/i2s_audio.h"
#include "hal/speaker_gain.h"

namespace {
SemaphoreHandle_t s_lock = nullptr;
volatile int32_t s_gainQ15 = hal::speakerGainQ15(170, 0);   // one word: no lock
}

bool audioHwBegin(uint8_t volume, uint8_t boostPercent)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return false;
    s_gainQ15 = hal::speakerGainQ15(volume, boostPercent);
    return hal::speakerStart();
}

bool audioHwPlay(const int16_t* pcm8k, size_t samples)
{
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) return false;
    // The DMA ring holds ~120 ms; blocking here paces the decoder.
    const bool ok = hal::speakerWrite8k(pcm8k, samples, s_gainQ15, pdMS_TO_TICKS(500));
    xSemaphoreGive(s_lock);
    return ok;
}

bool audioHwAcquireForTx(TickType_t wait)
{
    if (xSemaphoreTake(s_lock, wait) != pdTRUE) return false;
    hal::speakerStop();
    return true;
}

void audioHwReleaseFromTx()
{
    hal::speakerStart();
    xSemaphoreGive(s_lock);
}

bool audioHwPlayHeld(const int16_t* pcm8k, size_t samples)
{
    if (!hal::speakerStart()) return false;   // no-op when already running
    return hal::speakerWrite8k(pcm8k, samples, s_gainQ15, pdMS_TO_TICKS(500));
}

void audioHwSetVolume(uint8_t volume, uint8_t boostPercent)
{
    s_gainQ15 = hal::speakerGainQ15(volume, boostPercent);
}
