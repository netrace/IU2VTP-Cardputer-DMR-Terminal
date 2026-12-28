// IU2VTP Cardputer DMR Terminal
//
// DMR over IP RX/TX terminal for the M5Stack Cardputer using the Rewind /
// Open DMR Terminal Protocol. See rtos.h for the task layout.

#include <Arduino.h>
#include <esp_core_dump.h>
#include <esp_system.h>

#include "app_config.h"
#include "audio_hw.h"
#include "call_info.h"
#include "dmr_ambe_mapping.h"
#include "net_rewind.h"
#include "ota_update.h"
#include "notice.h"
#include "rtos.h"
#include "rx_audio.h"
#include "settings.h"
#include "tx_voice.h"
#include "ui.h"
#include "web_server.h"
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

const char* resetReasonText(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "CRASH (panic / exception)";
        case ESP_RST_INT_WDT:   return "CRASH (interrupt watchdog)";
        case ESP_RST_TASK_WDT:  return "CRASH (task watchdog)";
        case ESP_RST_WDT:       return "CRASH (watchdog)";
        case ESP_RST_BROWNOUT:  return "brownout (low supply voltage)";
        case ESP_RST_DEEPSLEEP: return "deep sleep wake";
        case ESP_RST_EXT:       return "external reset";
        default:                return "unknown";
    }
}

// Prints why the device restarted and, after a crash, the core dump summary.
// Only the summary is printed (task, PC, exception cause, backtrace
// addresses), never memory contents: RAM holds passwords.
bool reportPreviousReset()
{
    const esp_reset_reason_t reason = esp_reset_reason();
    const bool crashed = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT ||
                         reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
    Serial.printf("[BOOT] reset reason: %s (%d)\n", resetReasonText(reason), (int)reason);

    esp_core_dump_summary_t* sum = (esp_core_dump_summary_t*)malloc(sizeof(esp_core_dump_summary_t));
    if (sum && esp_core_dump_get_summary(sum) == ESP_OK) {
        Serial.printf("[COREDUMP] task=%s pc=0x%08lx cause=%lu vaddr=0x%08lx elf_sha=%s\n",
                      sum->exc_task, (unsigned long)sum->exc_pc,
                      (unsigned long)sum->ex_info.exc_cause, (unsigned long)sum->ex_info.exc_vaddr,
                      (const char*)sum->app_elf_sha256);
        Serial.printf("[COREDUMP] backtrace%s:", sum->exc_bt_info.corrupted ? " (corrupted)" : "");
        for (uint32_t i = 0; i < sum->exc_bt_info.depth; ++i)
            Serial.printf(" 0x%08lx", (unsigned long)sum->exc_bt_info.bt[i]);
        Serial.println();
    }
    free(sum);
    return crashed;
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
    const bool crashed = reportPreviousReset();

    if (!dmrAmbeMappingSelfTest()) halt("DMR AMBE mapping self-test failed");
    Serial.println("[DMR MAP] canonical <-> interleaved self-test OK");

    g_events = xEventGroupCreate();
    if (!g_events) halt("event group");

    settingsLoad();

    // Display, keyboard and framebuffer first: the framebuffer is the largest
    // DMA capable allocation, done while the heap is least fragmented.
    uiBegin();

    if (!callInfoBegin()) halt("call info");
    if (!audioHwBegin(settings.speakerVolume, settings.volumeBoost)) halt("speaker");
    if (!rxAudioBegin()) halt("rx_audio task");
    if (!txVoiceBegin()) halt("tx_voice task");
    if (!netBegin()) halt("net task");
    if (!otaBegin()) halt("ota task");
    wifiMgrBegin();

    Serial.printf("[BOOT] tasks started, free heap %u\n", (unsigned)ESP.getFreeHeap());
    uiBootRoute();
    if (crashed) noticeError("Restarted after a crash (see serial log)", 6000);
}

void loop()
{
    static uint32_t lastStatsMs = 0;

    const uint32_t now = millis();
    uiService(now);
    settingsService(now);
    otaConfirmService(now);
    webServerService();

    if (now - lastStatsMs >= 10000) {
        lastStatsMs = now;
        logStats();
    }
    delay(5);
}
