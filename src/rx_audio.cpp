#include "rx_audio.h"

#include <string.h>

#include "audio_agc.h"
#include "audio_hw.h"
#include "dmr_ambe_mapping.h"
#include "rtos.h"

extern "C" {
#include <mbelib.h>
}

namespace {

struct AudioPacket {
    uint8_t ambe[27];
};

constexpr size_t QUEUE_DEPTH = 160;
constexpr int PCM_PER_PACKET = 480;        // 60 ms @ 8 kHz
// Jitter prebuffer before each call starts playing (~1 s). Playback then
// streams continuously into the I2S DMA ring, paced by the hardware clock.
constexpr int PREBUFFER_PACKETS = 17;
// A call is over when no packet arrived for this long: re-arm the prebuffer.
constexpr uint32_t IDLE_FLUSH_MS = 400;

QueueHandle_t s_queue = nullptr;
volatile uint32_t s_lastPushMs = 0;

volatile uint32_t s_drops = 0;
volatile uint32_t s_played = 0;
volatile uint32_t s_framesDecoded = 0;
volatile uint32_t s_decodePackets = 0;
volatile uint64_t s_decodeUsTotal = 0;
volatile uint32_t s_decodeUsMax = 0;
volatile uint32_t s_peak = 0;
volatile uint32_t s_underruns = 0;
uint32_t s_playheadMs = 0;
AudioAgc s_agc = {agc::GAIN_START, 0, 0};   // when the audio written so far runs out

int16_t s_pcm[PCM_PER_PACKET];

// Decode one 27 byte ODTP payload into 480 PCM samples. Protected path.
void decodePacket(const AudioPacket& pkt, int16_t* pcm480,
                  mbe_parms* cur, mbe_parms* prev, mbe_parms* prevEnhanced)
{
    for (int frame = 0; frame < 3; ++frame) {
        const uint8_t* frame9 = pkt.ambe + frame * 9;
        int16_t* dst160 = pcm480 + frame * 160;

        char ambe_fr[4][24];
        char ambe_d[49];
        memset(ambe_d, 0, sizeof(ambe_d));

        // Critical: DMR specific deinterleave, not a contiguous 72 bit read.
        dmrInterleaved72ToMbelib(frame9, ambe_fr);

        int errs = 0;
        int errs2 = 0;
        char errStr[64] = {0};

        // Float output: taken before mbelib's own x7 scaling and hard clip,
        // so loudness is set by the AGC without any distortion.
        float synth[160];
        mbe_processAmbe3600x2450Framef(synth, &errs, &errs2, errStr,
                                       ambe_fr, ambe_d,
                                       cur, prev, prevEnhanced, 1);
        agcProcess(s_agc, synth, dst160, 160);

        uint32_t peak = s_peak;
        for (int i = 0; i < 160; ++i) {
            const int32_t v = dst160[i];
            const uint32_t a = (v < 0) ? (uint32_t)(-v) : (uint32_t)v;
            if (a > peak) peak = a;
        }
        s_peak = peak;
        ++s_framesDecoded;
    }
}

void rxAudioTask(void*)
{
    mbe_parms cur, prev, prevEnhanced;
    mbe_initMbeParms(&cur, &prev, &prevEnhanced);
    bool primed = false;

    Serial.printf("[AUDIO] DMR deinterleave -> mbelib -> I2S, prebuffer %d ms\n",
                  PREBUFFER_PACKETS * 60);

    for (;;) {
        if (!primed) {
            // Wait for the jitter prebuffer, or for the end of a short call.
            const UBaseType_t n = uxQueueMessagesWaiting(s_queue);
            const bool callEnded = n > 0 && millis() - s_lastPushMs > IDLE_FLUSH_MS;
            if ((int)n < PREBUFFER_PACKETS && !callEnded) {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
            primed = true;
            s_playheadMs = 0;   // new call: the first packet is not a gap
            agcReset(s_agc);
        }

        AudioPacket pkt;
        if (xQueueReceive(s_queue, &pkt, pdMS_TO_TICKS(IDLE_FLUSH_MS)) != pdTRUE) {
            primed = false;   // queue drained: the tail is already in DMA
            continue;
        }

        const uint32_t t0 = micros();
        decodePacket(pkt, s_pcm, &cur, &prev, &prevEnhanced);
        const uint32_t dt = micros() - t0;
        ++s_decodePackets;
        s_decodeUsTotal += dt;
        if (dt > s_decodeUsMax) s_decodeUsMax = dt;

        // Underrun detection: if the speaker already ran out of audio before
        // this packet was ready, the listener heard a gap.
        const uint32_t now = millis();
        if (s_playheadMs && (int32_t)(now - s_playheadMs) > 0) ++s_underruns;
        s_playheadMs = ((int32_t)(now - s_playheadMs) > 0 ? now : s_playheadMs) + 60;

        if (audioHwPlay(s_pcm, PCM_PER_PACKET)) ++s_played;
    }
}

} // namespace

bool rxAudioBegin()
{
    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(AudioPacket));
    if (!s_queue) return false;
    return xTaskCreatePinnedToCore(rxAudioTask, "rx_audio", rtos::STACK_RX_AUDIO,
                                   nullptr, rtos::PRIO_RX_AUDIO, nullptr,
                                   rtos::CORE_AUDIO) == pdPASS;
}

void rxAudioPush(const uint8_t payload27[27])
{
    AudioPacket pkt;
    memcpy(pkt.ambe, payload27, sizeof(pkt.ambe));
    s_lastPushMs = millis();

    if (xQueueSend(s_queue, &pkt, 0) == pdTRUE) return;

    // Full: drop the oldest packet to keep latency bounded.
    AudioPacket old;
    xQueueReceive(s_queue, &old, 0);
    xQueueSend(s_queue, &pkt, 0);
    ++s_drops;
}

void rxAudioFlush()
{
    if (s_queue) xQueueReset(s_queue);
}

RxAudioStats rxAudioStats()
{
    RxAudioStats s;
    s.queued = s_queue ? uxQueueMessagesWaiting(s_queue) : 0;
    s.drops = s_drops;
    s.played = s_played;
    s.framesDecoded = s_framesDecoded;
    const uint32_t n = s_decodePackets;
    s.decodeAvgUs = n ? (uint32_t)(s_decodeUsTotal / n) : 0;
    s.decodeMaxUs = s_decodeUsMax;
    s.peak = s_peak;
    s.clips = s_agc.clipped;
    s.limited = s_agc.limited;
    s.agcGainX100 = (uint32_t)(s_agc.gain * 100.0f);
    s.underruns = s_underruns;
    return s;
}
