#include "tx_voice.h"

#include <string.h>

#include "app_config.h"
#include "audio_agc.h"
#include "audio_hw.h"
#include "dmr_ambe_mapping.h"
#include "hal/i2s_audio.h"
#include "net_rewind.h"
#include "notice.h"
#include "rtos.h"
#include "rx_audio.h"
#include "tx_ambe_encoder.h"

extern "C" {
#include <mbelib.h>
}

namespace {

constexpr size_t MIC_SAMPLES_16K = 320;   // 20 ms
constexpr size_t PCM_SAMPLES_8K = 160;    // 20 ms

constexpr uint32_t NOTIFY_START = 1u << 0;
constexpr uint32_t NOTIFY_MIC_TEST = 1u << 1;
constexpr uint32_t MIC_TEST_MS = 3000;

// Standard DMR AMBE+2 silence frame, used only to pad the last packet.
constexpr uint8_t DMR_SILENCE_FRAME[9] = {0xB9, 0xE8, 0x81, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00};

struct PcmFrame {
    int16_t pcm[PCM_SAMPLES_8K];
};

TaskHandle_t s_task = nullptr;

portMUX_TYPE s_reqMux = portMUX_INITIALIZER_UNLOCKED;
TxRequest s_pending = {};
volatile bool s_pttHeld = false;   // written by the UI, polled by the session


// Packet assembly (tx task only).
uint8_t s_packet[27];
uint8_t s_frameIndex = 0;

// Status (written by the tx task / mic callback, read by the UI).
volatile bool s_active = false;
volatile uint8_t s_micTestPhase = 0;      // MicTestPhase
volatile uint32_t s_micTestPhaseStartMs = 0;
volatile uint32_t s_startedMs = 0;
volatile uint32_t s_micPeak = 0;
volatile uint32_t s_micFrames = 0;
volatile uint32_t s_pcmDrops = 0;
volatile uint32_t s_recordFailures = 0;
volatile uint32_t s_ambeFrames = 0;
volatile uint32_t s_encodeFailures = 0;
volatile uint32_t s_packets = 0;
volatile uint32_t s_netDrops = 0;

// ------------------------------------------------------------
// Microphone (read straight from the I2S DMA ring, 20 ms at a time)
// ------------------------------------------------------------

int16_t s_mic16k[MIC_SAMPLES_16K];

// 16 kHz -> 8 kHz / 160 samples: average each pair (protected TX path).
bool captureFrame(PcmFrame& frame, TickType_t wait)
{
    if (!hal::micRead16k(s_mic16k, MIC_SAMPLES_16K, wait)) {
        if (wait) ++s_recordFailures;   // an empty non blocking drain is normal
        return false;
    }
    uint32_t peak = 0;
    for (size_t i = 0; i < PCM_SAMPLES_8K; ++i) {
        const int32_t mixed = (int32_t)s_mic16k[i * 2] + (int32_t)s_mic16k[i * 2 + 1];
        const int16_t v = (int16_t)(mixed / 2);
        frame.pcm[i] = v;
        const uint32_t a = (v < 0) ? (uint32_t)(-v) : (uint32_t)v;
        if (a > peak) peak = a;
    }
    s_micPeak = peak;
    ++s_micFrames;
    return true;
}

// ------------------------------------------------------------
// Encoding and packetizing
// ------------------------------------------------------------

void pushPacket()
{
    ++s_packets;
    if (s_packets == 1) {
        Serial.print("[PTT/AMBE] first 27 byte payload:");
        for (uint8_t b : s_packet) Serial.printf(" %02X", b);
        Serial.println();
    }
    // Back pressure instead of silent drops: the net task drains one
    // packet every 60 ms, the same rate we produce them.
    if (!netTxAudio(s_packet, pdMS_TO_TICKS(200))) ++s_netDrops;
    s_frameIndex = 0;
}

void encodeFrame(const PcmFrame& frame)
{
    uint8_t canonical[TX_AMBE_FRAME_BYTES];
    if (!txAmbeEncodePcm160(frame.pcm, canonical)) {
        ++s_encodeFailures;
        return;
    }
    ++s_ambeFrames;

    // blip25 returns canonical c0..c3 order; ODTP carries the DMR 72 bit
    // rW/rX/rY/rZ interleaved order for each of the three 9 byte frames.
    dmrCanonical72ToInterleaved(canonical, s_packet + s_frameIndex * 9);
    if (++s_frameIndex == 3) pushPacket();
}

void padAndPushPartialPacket()
{
    if (s_frameIndex == 0) return;
    // Keep the real final frames, pad only the missing tail.
    while (s_frameIndex < 3) {
        memcpy(s_packet + s_frameIndex * 9, DMR_SILENCE_FRAME, 9);
        ++s_frameIndex;
    }
    pushPacket();
}

bool encoderStart()
{
    if (!txAmbeEncoderBegin()) return false;
    txAmbeEncoderReset();
    // The vocoder has one frame of algorithmic history: prime it with 20 ms
    // of silence so the first on-air frame matches the first mic frame.
    int16_t primePcm[TX_AMBE_PCM_SAMPLES] = {0};
    uint8_t primeAmbe[TX_AMBE_FRAME_BYTES];
    if (!txAmbeEncodePcm160(primePcm, primeAmbe)) {
        txAmbeEncoderEnd();
        return false;
    }
    return true;
}

// ------------------------------------------------------------
// Session
// ------------------------------------------------------------

void resetCounters()
{
    s_micPeak = 0;
    s_micFrames = 0;
    s_pcmDrops = 0;
    s_recordFailures = 0;
    s_ambeFrames = 0;
    s_encodeFailures = 0;
    s_packets = 0;
    s_netDrops = 0;
    s_frameIndex = 0;
}

bool stopRequested()
{
    return !s_pttHeld;
}

void runSession(const TxRequest& req)
{
    xEventGroupClearBits(g_events, EV_TX_ABORT | EV_TX_ANNOUNCED | EV_TX_DONE);
    xEventGroupSetBits(g_events, EV_TX_ACTIVE);
    s_startedMs = millis();
    s_active = true;
    resetCounters();

    bool haveAudio = false;
    bool haveEncoder = false;
    bool announced = false;
    const char* failure = nullptr;

    // Half duplex: stop RX playback and take the audio hardware.
    rxAudioFlush();
    if (!audioHwAcquireForTx(pdMS_TO_TICKS(800))) failure = "PTT: audio busy";
    else haveAudio = true;

    if (!failure) {
        haveEncoder = encoderStart();
        if (!haveEncoder) failure = "PTT: AMBE encoder failed";
    }
    if (!failure && !hal::micStart()) failure = "PTT: microphone failed";

    if (!failure) {
        netTxBegin(req.sourceId, req.destinationId, req.privateCall);
        const EventBits_t bits = xEventGroupWaitBits(
            g_events, EV_TX_ANNOUNCED | EV_TX_ABORT, pdFALSE, pdFALSE, pdMS_TO_TICKS(1000));
        announced = (bits & EV_TX_ANNOUNCED) && !(bits & EV_TX_ABORT);
        if (!announced) failure = "PTT: TX start failed";
    }

    if (!failure) {
        Serial.printf("[PTT] TX START %s dst=%lu src=%lu\n",
                      req.privateCall ? "PRIVATE" : "GROUP",
                      (unsigned long)req.destinationId, (unsigned long)req.sourceId);

        bool graceful = false;
        for (;;) {
            if (stopRequested()) { graceful = true; break; }
            if (eventSet(EV_TX_ABORT)) {
                noticeError("PTT stopped by server/network");
                break;
            }
            if (millis() - s_startedMs >= TX_MAX_MS) {
                netTxAbort();
                noticeError("PTT stopped: TX timeout");
                break;
            }
            PcmFrame frame;
            if (captureFrame(frame, pdMS_TO_TICKS(40)))
                encodeFrame(frame);
        }

        if (graceful) {
            // Send every complete frame already captured in DMA before
            // release, pad the tail, then let net flush the paced queue
            // and send 0x0912.
            PcmFrame frame;
            while (!eventSet(EV_TX_ABORT) && captureFrame(frame, 0))
                encodeFrame(frame);
        }
        hal::micStop();

        if (graceful) {
            if (!eventSet(EV_TX_ABORT)) padAndPushPartialPacket();
            netTxEnd();
        }
        xEventGroupWaitBits(g_events, EV_TX_DONE, pdFALSE, pdFALSE, pdMS_TO_TICKS(4000));
    } else {
        Serial.printf("[PTT] %s\n", failure);
        noticeError(failure);
        hal::micStop();
        if (announced) netTxAbort();
    }

    if (haveEncoder) txAmbeEncoderEnd();
    if (haveAudio) audioHwReleaseFromTx();
    rxAudioFlush();

    Serial.printf("[PTT] TX END %lu ms mic=%lu drops=%lu recfail=%lu ambe=%lu encfail=%lu pkts=%lu netdrop=%lu\n",
                  (unsigned long)(millis() - s_startedMs),
                  (unsigned long)s_micFrames, (unsigned long)s_pcmDrops,
                  (unsigned long)s_recordFailures, (unsigned long)s_ambeFrames,
                  (unsigned long)s_encodeFailures, (unsigned long)s_packets,
                  (unsigned long)s_netDrops);

    s_active = false;
    xEventGroupClearBits(g_events, EV_TX_ACTIVE);
}

// Microphone test "as others hear you": records MIC_TEST_MS through the TX
// chain (mic gain, blip25 AMBE+2 encoder, DMR interleave), then plays it
// back through the RX chain (DMR deinterleave, mbelib, AGC with the current
// settings, speaker volume). Only the 9 byte AMBE frames are stored.
void runMicTest()
{
    const size_t maxFrames = MIC_TEST_MS / 20;
    uint8_t* rec = static_cast<uint8_t*>(malloc(maxFrames * 9));
    if (!rec) {
        s_micTestPhase = MIC_TEST_IDLE;
        noticeError("Mic test: not enough memory");
        return;
    }
    rxAudioFlush();
    if (!audioHwAcquireForTx(pdMS_TO_TICKS(800))) {
        free(rec);
        s_micTestPhase = MIC_TEST_IDLE;
        noticeError("Mic test: audio busy");
        return;
    }
    s_micPeak = 0;
    s_micTestPhaseStartMs = millis();
    s_micTestPhase = MIC_TEST_RECORDING;

    size_t got = 0;
    const bool haveEncoder = encoderStart();
    if (!haveEncoder) {
        noticeError("Mic test: AMBE encoder failed");
    } else if (hal::micStart()) {
        PcmFrame frame;
        // Discard the first 100 ms while the PDM filter and DC blocker settle.
        for (int i = 0; i < 5; ++i) captureFrame(frame, pdMS_TO_TICKS(40));
        uint8_t canonical[TX_AMBE_FRAME_BYTES];
        while (got < maxFrames && captureFrame(frame, pdMS_TO_TICKS(40))) {
            if (!txAmbeEncodePcm160(frame.pcm, canonical)) continue;
            dmrCanonical72ToInterleaved(canonical, rec + got * 9);   // exactly as on air
            ++got;
        }
        hal::micStop();
    } else {
        noticeError("Mic test: microphone failed");
    }
    if (haveEncoder) txAmbeEncoderEnd();

    if (got) {
        s_micTestPhaseStartMs = millis();
        s_micTestPhase = MIC_TEST_PLAYING;

        // Decode with a private decoder state, like a fresh incoming call.
        static mbe_parms cur, prev, prevEnhanced;
        mbe_initMbeParms(&cur, &prev, &prevEnhanced);
        AudioAgc agcState = {agc::GAIN_START, 0, 0};
        agcReset(agcState);

        float synth[PCM_SAMPLES_8K];
        int16_t pcm[PCM_SAMPLES_8K];
        for (size_t f = 0; f < got; ++f) {
            char ambe_fr[4][24];
            char ambe_d[49] = {0};
            dmrInterleaved72ToMbelib(rec + f * 9, ambe_fr);
            int errs = 0, errs2 = 0;
            char errStr[64] = {0};
            mbe_processAmbe3600x2450Framef(synth, &errs, &errs2, errStr, ambe_fr, ambe_d,
                                           &cur, &prev, &prevEnhanced, 1);
            agcProcess(agcState, synth, pcm, PCM_SAMPLES_8K);
            if (!audioHwPlayHeld(pcm, PCM_SAMPLES_8K)) break;
        }
        vTaskDelay(pdMS_TO_TICKS(260));   // let the DMA ring drain before releasing
    }
    audioHwReleaseFromTx();
    free(rec);
    s_micTestPhase = MIC_TEST_IDLE;
    Serial.printf("[MICTEST] %u AMBE frames, mic peak %lu\n", (unsigned)got, (unsigned long)s_micPeak);
}

void txVoiceTask(void*)
{
    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, NOTIFY_START | NOTIFY_MIC_TEST, &bits, portMAX_DELAY);
        if (bits & NOTIFY_MIC_TEST) {
            runMicTest();
            continue;
        }
        // A press that was already released never opens a call.
        if (!(bits & NOTIFY_START) || !s_pttHeld) continue;

        TxRequest req;
        portENTER_CRITICAL(&s_reqMux);
        req = s_pending;
        portEXIT_CRITICAL(&s_reqMux);

        runSession(req);
    }
}

} // namespace

bool txVoiceBegin()
{
    if (!txAmbeEncoderAvailable())
        Serial.printf("[PTT/AMBE] backend unavailable (%s)\n", txAmbeEncoderBackendName());
    return xTaskCreatePinnedToCore(txVoiceTask, "tx_voice", rtos::STACK_TX_VOICE,
                                   nullptr, rtos::PRIO_TX_VOICE, &s_task,
                                   rtos::CORE_AUDIO) == pdPASS;
}

bool txVoiceBackendAvailable() { return txAmbeEncoderAvailable(); }

void txVoiceStart(const TxRequest& req)
{
    portENTER_CRITICAL(&s_reqMux);
    s_pending = req;
    portEXIT_CRITICAL(&s_reqMux);
    s_pttHeld = true;
    xTaskNotify(s_task, NOTIFY_START, eSetBits);
}

void txVoiceStop()
{
    s_pttHeld = false;
}

bool txVoiceActive() { return s_active; }

void txVoiceMicTest()
{
    if (s_active || s_micTestPhase != MIC_TEST_IDLE) return;
    s_micTestPhase = MIC_TEST_RECORDING;   // visible immediately to the UI
    s_micTestPhaseStartMs = millis();
    xTaskNotify(s_task, NOTIFY_MIC_TEST, eSetBits);
}

MicTestPhase txVoiceMicTestPhase() { return (MicTestPhase)s_micTestPhase; }
uint32_t txVoiceMicTestPhaseMs() { return millis() - s_micTestPhaseStartMs; }
uint32_t txVoiceMicPeak() { return s_micPeak; }

TxVoiceStatus txVoiceStatus()
{
    TxVoiceStatus s;
    s.active = s_active;
    s.startedMs = s_startedMs;
    s.micPeak = s_micPeak;
    s.micFrames = s_micFrames;
    s.ambeFrames = s_ambeFrames;
    s.packets = s_packets;
    s.drops = s_pcmDrops + s_netDrops;
    return s;
}
