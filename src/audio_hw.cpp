#include "audio_hw.h"

#include "hal/i2s_audio.h"

namespace {
SemaphoreHandle_t s_lock = nullptr;
volatile uint8_t s_volume = 170;
}

bool audioHwBegin(uint8_t volume)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return false;
    s_volume = volume;
    return hal::speakerStart();
}

bool audioHwPlay(const int16_t* pcm8k, size_t samples)
{
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) return false;
    // The DMA ring holds ~120 ms; blocking here paces the decoder.
    const bool ok = hal::speakerWrite8k(pcm8k, samples, s_volume, pdMS_TO_TICKS(500));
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
    return hal::speakerWrite8k(pcm8k, samples, s_volume, pdMS_TO_TICKS(500));
}

void audioHwSetVolume(uint8_t volume)
{
    s_volume = volume;
}
