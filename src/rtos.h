#pragma once

// FreeRTOS layout of the firmware.
//
//   core 0  net       Rewind UDP socket, protocol state machine, TX pacing
//   core 0  lookup    RadioID HTTPS callsign lookup (low priority)
//   core 1  tx_voice  microphone -> blip25 AMBE+2 -> DMR interleave -> net
//   core 1  rx_audio  27 byte ODTP audio -> deinterleave -> mbelib -> speaker
//   core 1  loopTask  UI only: keyboard, PTT button, Wi-Fi manager, display
//
// Tasks never share mutable state directly. They talk through queues, task
// notifications and the system event group below.

#include <Arduino.h>
#include <freertos/event_groups.h>

namespace rtos {

constexpr BaseType_t CORE_NET = 0;
constexpr BaseType_t CORE_AUDIO = 1;

constexpr UBaseType_t PRIO_LOOKUP = 1;
constexpr UBaseType_t PRIO_RX_AUDIO = 4;
constexpr UBaseType_t PRIO_TX_VOICE = 5;
constexpr UBaseType_t PRIO_NET = 6;

constexpr uint32_t STACK_NET = 6144;
constexpr uint32_t STACK_RX_AUDIO = 8192;
// blip25 AMBE encoding uses substantially more stack than the default.
constexpr uint32_t STACK_TX_VOICE = 32 * 1024;
constexpr uint32_t STACK_LOOKUP = 6144;

} // namespace rtos

// System event group bits.
enum : EventBits_t {
    EV_WIFI_UP      = 1 << 0,  // station has an IP address
    EV_NET_READY    = 1 << 1,  // Rewind session subscribed
    EV_TX_ACTIVE    = 1 << 2,  // tx_voice owns mic + speaker
    EV_TX_ANNOUNCED = 1 << 3,  // net sent Voice LC x2 for this TX
    EV_TX_ABORT     = 1 << 4,  // net or UI requests immediate TX abort
    EV_TX_DONE      = 1 << 5,  // net finished the TX (terminator handled)
};

extern EventGroupHandle_t g_events;

inline bool eventSet(EventBits_t bit)
{
    return (xEventGroupGetBits(g_events) & bit) != 0;
}
