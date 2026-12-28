#pragma once

// Build wide constants for the IU2VTP Cardputer DMR Terminal.
// Wi-Fi, DMR servers, Radio ID, passwords and talkgroups are configured
// on the device and persisted in NVS; nothing secret lives here.

#include <stddef.h>
#include <stdint.h>

#define IU2VTP_APP_VERSION "1.8.1"

static constexpr const char* APP_NAME = "IU2VTP Cardputer DMR Terminal";
static constexpr const char* APP_VERSION = IU2VTP_APP_VERSION;
static constexpr const char* APP_HEADER_TITLE = "IU2VTP DMR v" IU2VTP_APP_VERSION;

// Rewind / Open DMR Terminal Protocol.
static constexpr uint16_t DMR_DEFAULT_PORT = 54006;
static constexpr uint16_t DMR_LOCAL_UDP_PORT = 54007;

// Persistent configuration limits. Changing these changes the NVS blob
// layout, so keep them stable.
static constexpr uint8_t MAX_PROFILES = 6;
static constexpr uint8_t MAX_FAVORITE_TGS = 16;
static constexpr uint32_t DMR_ID_MAX = 0xFFFFFFu;

// Wi-Fi.
static constexpr uint8_t MAX_WIFI_SCAN = 20;
// Speaker volume range in percent; above 100 % is a soft limited software boost.
static constexpr uint8_t VOLUME_MAX_PERCENT = 200;
static constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000;
static constexpr uint32_t WIFI_RECONNECT_INTERVAL_MS = 10000;

// PTT / TX. The maximum TX duration must stay bounded.
static constexpr uint32_t TX_MAX_MS = 180000UL;
