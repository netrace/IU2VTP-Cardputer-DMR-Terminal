#pragma once

// UI internals shared by ui_app.cpp (navigation, input, actions) and
// ui_screens.cpp (rendering). Only the UI task touches this state.

#include <Arduino.h>

#include "tg_directory.h"

enum class UiMode : uint8_t {
    MAIN,           // RX / PTT home screen
    MENU,           // settings menu
    NETWORKS,       // DMR server list (pick / add / edit / delete)
    NETWORK_EDIT,   // one server's fields
    TALKGROUPS,     // direct entry, directory search, favorites
    TG_DIRECTORY,   // built in talkgroup directory with live search
    LAST_HEARD,     // recent stations with RadioID name / location
    WIFI_HOME,
    WIFI_SCAN,
    WIFI_CONNECT,
    SLIDER,         // volume or brightness
    AUDIO,          // volume, microphone gain, AGC, microphone test
    SYSTEM_INFO,
    UPDATE,         // firmware update from GitHub releases
    TEXT_INPUT,
};

enum class TxCallMode : uint8_t { GROUP, PRIVATE };

enum class InputTarget : uint8_t {
    NONE,
    TG_DIRECT,
    PRIVATE_ID,
    FAVORITE_ADD,
    FAVORITE_ADD_NAME,
    FAVORITE_EDIT,
    FAVORITE_RENAME,
    PROFILE_FIELD,
    WIFI_PASSWORD,
};

enum class SliderTarget : uint8_t { VOLUME, BRIGHTNESS };

enum ProfileField : uint8_t {
    PF_NAME,
    PF_HOST,
    PF_PORT,
    PF_RADIO_ID,
    PF_PASSWORD,
    PF_SAVE,
    PF_COUNT,
};

enum AudioItem : uint8_t {
    AI_VOLUME,
    AI_MIC_GAIN,
    AI_AGC,
    AI_AGC_LEVEL,
    AI_AGC_MAX,
    AI_MIC_TEST,
    AI_COUNT,
};

enum MenuItem : uint8_t {
    MI_NETWORKS,
    MI_TALKGROUPS,
    MI_LAST_HEARD,
    MI_AUDIO,
    MI_PRIVATE_ID,
    MI_WIFI,
    MI_BRIGHTNESS,
    MI_ROTATE,
    MI_UPDATE,
    MI_INFO,
    MI_COUNT,
};

struct TextInput {
    InputTarget target = InputTarget::NONE;
    uint8_t index = 0;           // favorite / profile index
    uint8_t field = 0;           // profile field
    char title[24] = "";
    char buffer[65] = "";
    uint8_t maxLen = 64;
    bool numeric = false;
    bool secret = false;
    bool showWifiPassword = false;
};

struct UiState {
    UiMode mode = UiMode::MAIN;

    static constexpr uint8_t NAV_STACK_MAX = 8;
    UiMode navStack[NAV_STACK_MAX];
    uint8_t navDepth = 0;

    // One cursor per screen, so screens never fight over an index.
    uint8_t menuIndex = 0;
    uint8_t networkIndex = 0;
    uint8_t editProfile = 0;
    uint8_t editField = 0;
    uint8_t tgIndex = 0;         // 0 = enter number, 1 = directory, then favorites
    char dirQuery[24] = "";
    uint16_t dirIndex = 0;
    uint16_t dirCount = 0;
    uint16_t dirResults[TG_DIRECTORY_MAX];
    uint8_t heardIndex = 0;
    uint8_t audioIndex = 0;
    uint8_t wifiIndex = 0;
    SliderTarget slider = SliderTarget::VOLUME;

    bool setupFlow = false;      // guided first run: Wi-Fi -> network -> TG -> RX
    bool bootConnect = false;    // initial background Wi-Fi attempt in progress

    TxCallMode txMode = TxCallMode::GROUP;
    bool pttWasDown = false;

    uint32_t volumeOverlayUntilMs = 0;   // quick volume popup on the home screen

    // Firmware update policy (decided here, executed by ota_update).
    uint32_t lastActivityMs = 0;         // last key, RX call or TX
    uint32_t otaCountdownUntilMs = 0;    // automatic install countdown, 0 = none
    char otaSkipTag[16] = "";            // ESC on the countdown: not this version again until reboot
    char otaNotifiedTag[16] = "";        // "update available" notice already shown

    TextInput input;
};

extern UiState g_ui;

// Navigation (implemented in ui_app.cpp).
void navigateTo(UiMode target);
void navigateBack(UiMode fallback = UiMode::MAIN);
void navigateReplace(UiMode target);
void resetNavigation(UiMode target);

// Rendering (implemented in ui_screens.cpp).
void renderCurrentScreen();
