#pragma once

// Persistent configuration: Wi-Fi credentials, DMR server profiles,
// favorite talkgroups, current talkgroup and speaker volume.
//
// The structures below are stored in NVS as raw blobs. Their layout must not
// change, otherwise existing devices lose their configuration on upgrade.

#include <stddef.h>
#include <stdint.h>

#include "app_config.h"

struct WifiConfig {
    char ssid[33] = "";
    char password[65] = "";
};

struct DmrProfile {
    char name[18] = "";
    char host[64] = "";
    uint16_t port = DMR_DEFAULT_PORT;
    uint32_t radioId = 0;
    char password[48] = "";
    bool enabled = true;
};

static_assert(sizeof(WifiConfig) == 98, "WifiConfig NVS layout changed");
static_assert(sizeof(DmrProfile) == 140, "DmrProfile NVS layout changed");

struct Settings {
    WifiConfig wifi;

    DmrProfile profiles[MAX_PROFILES];
    uint8_t profileCount = 0;
    uint8_t activeProfileIndex = 0;

    // Favorites are a list; the current group TG is independent of it.
    uint32_t favoriteTGs[MAX_FAVORITE_TGS] = {222};
    char favoriteNames[MAX_FAVORITE_TGS][14] = {};   // optional labels
    uint8_t favoriteTGCount = 1;
    uint8_t activeTGIndex = 0;   // favorite cursor used by UP/DOWN
    uint32_t activeTG = 222;     // current group TG, persisted as "currenttg"

    uint32_t privateId = 0;      // private TX destination, never alters activeTG
    uint8_t speakerVolume = 170; // 0..255 (0..100 %)
    uint8_t volumeBoost = 0;     // 0..100: software boost over 100 %, needs speakerVolume 255
    bool lcdFlip = false;        // rotate the display 180 degrees
    uint8_t brightness = 200;    // LCD backlight 0..255

    // Audio tuning (Settings > Audio).
    int8_t micGainDb = 2;        // relative to the reference mic gain (x8), -6..+12
    bool agcEnabled = true;      // RX loudness normalization
    uint8_t agcLevel = 1;        // 0 low, 1 medium, 2 high target loudness
    uint8_t agcMaxBoostDb = 12;  // 6, 12 or 18 dB over the old fixed level

    uint8_t otaMode = 2;         // firmware updates: 0 off, 1 notify, 2 install automatically
};

extern Settings settings;

void settingsLoad();
void settingsSave();                 // write now
void settingsMarkDirty();            // write later (debounced)
void settingsService(uint32_t nowMs);

// Profiles. Always use settings.activeProfileIndex, never assume profile 0.
bool profileReady(uint8_t index);
bool activeProfileReady();
int firstReadyProfile();
uint8_t readyProfileCount();
void normalizeActiveProfile();
bool addProfile();                   // returns false when full
void deleteProfileAt(uint8_t index);

const char* profileName();
const char* profileHost();
uint16_t profilePort();
uint32_t profileRadioId();
const char* profilePassword();

// Favorites. Editing the list never changes the current TG.
bool favoriteAdd(uint32_t tg, const char* name = nullptr);
void favoriteSet(uint8_t index, uint32_t tg);
void favoriteRename(uint8_t index, const char* name);
void favoriteDelete(uint8_t index);
int favoriteFind(uint32_t tg);                 // index or -1
const char* favoriteName(uint32_t tg);         // label or "" when none

// Volume shown to the user as 0..200 %: 0..100 % is the raw 0..255 level,
// above that the software boost (volumeBoost), up to twice the 100 % gain.
uint8_t volumePercent();
void volumeSetPercent(int percent);

inline bool dmrIdValid(uint32_t id) { return id > 0 && id <= DMR_ID_MAX; }
