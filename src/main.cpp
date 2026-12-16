// IU2VTP Cardputer DMR Terminal
//
// DMR over IP RX/TX terminal for the M5Stack Cardputer using the Rewind /
// Open DMR Terminal Protocol. See rtos.h for the task layout.

#include <Arduino.h>

#include "app_config.h"
#include "audio_hw.h"
#include "call_info.h"
#include "dmr_ambe_mapping.h"
#include "net_rewind.h"
#include "rtos.h"
#include "rx_audio.h"
#include "settings.h"
#include "tx_voice.h"
#include "ui.h"
#include "wifi_mgr.h"

// The loop task now only runs the UI; the heavy AMBE encoder has its own
// task with a dedicated stack.
SET_LOOP_TASK_STACK_SIZE(12 * 1024);

EventGroupHandle_t g_events = nullptr;

namespace {

[[noreturn]] void halt(const char* why)
{
    Serial.printf("[STOP] %s\n", why);
    for (;;) delay(1000);
}

void logStats()
{
    const RxAudioStats rx = rxAudioStats();
    const NetStatus ns = netStatus();
    Serial.printf("[STATS] net=%s rx=%lu played=%lu frames=%lu drops=%lu q=%lu "
                  "decode_avg=%luus max=%luus underruns=%lu peak=%lu clips=%lu limited=%lu agc=%lu heap=%u min=%u loop_stack=%u\n",
                  netStateLabel(ns.state),
                  (unsigned long)ns.rxAudioPackets, (unsigned long)rx.played,
                  (unsigned long)rx.framesDecoded, (unsigned long)rx.drops,
                  (unsigned long)rx.queued, (unsigned long)rx.decodeAvgUs,
                  (unsigned long)rx.decodeMaxUs, (unsigned long)rx.underruns, (unsigned long)rx.peak,
                  (unsigned long)rx.clips, (unsigned long)rx.limited,
                  (unsigned long)rx.agcGainX100, (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMinFreeHeap(),
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr));
}

} // namespace

void setup()
{
    Serial.begin(115200);
    delay(300);
    Serial.printf("\n==== %s v%s ====\n", APP_NAME, APP_VERSION);

    if (!dmrAmbeMappingSelfTest()) halt("DMR AMBE mapping self-test failed");
    Serial.println("[DMR MAP] canonical <-> interleaved self-test OK");

    g_events = xEventGroupCreate();
    if (!g_events) halt("event group");

    settingsLoad();

    // Display, keyboard and framebuffer first: the framebuffer is the largest
    // DMA capable allocation, done while the heap is least fragmented.
    uiBegin();

    if (!callInfoBegin()) halt("call info");
    if (!audioHwBegin(settings.speakerVolume)) halt("speaker");
    if (!rxAudioBegin()) halt("rx_audio task");
    if (!txVoiceBegin()) halt("tx_voice task");
    if (!netBegin()) halt("net task");
    wifiMgrBegin();

    Serial.printf("[BOOT] tasks started, free heap %u\n", (unsigned)ESP.getFreeHeap());
    uiBootRoute();
}

void loop()
{
    static uint32_t lastStatsMs = 0;

    const uint32_t now = millis();
    uiService(now);
    settingsService(now);

    if (now - lastStatsMs >= 10000) {
        lastStatsMs = now;
        logStats();
    }
    delay(5);
}
