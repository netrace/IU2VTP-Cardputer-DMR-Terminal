#pragma once

// UI internals shared by ui_app.cpp (navigation, input, actions) and
// ui_screens.cpp (rendering). Only the UI task touches this state.

#include <Arduino.h>

enum class UiMode : uint8_t {
    MAIN,
    CONFIG_HOME,
    CONFIG_PROFILES,
    CONFIG_PROFILE_EDIT,
    CONFIG_TGS,
    WIFI_HOME,
    WIFI_SCAN,
    WIFI_CONNECT,
    AUDIO_VOLUME,
    SYSTEM_INFO,
    TEXT_INPUT,
};

enum class TxCallMode : uint8_t { GROUP, PRIVATE };

enum class InputTarget : uint8_t {
    NONE,
    TG_DIRECT,
    PRIVATE_ID,
    FAVORITE_ADD,
    FAVORITE_EDIT,
    PROFILE_FIELD,
    WIFI_PASSWORD,
};

enum ProfileField : uint8_t {
    PF_NAME,
    PF_HOST,
    PF_PORT,
    PF_RADIO_ID,
    PF_PASSWORD,
    PF_SAVE,
    PF_COUNT,
};

enum ConfigItem : uint8_t {
    CI_RETURN,
    CI_SERVERS,
    CI_TALKGROUPS,
    CI_WIFI,
    CI_VOLUME,
    CI_INFO,
    CI_FLIP,
    CI_COUNT,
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
};

struct UiState {
    UiMode mode = UiMode::MAIN;

    static constexpr uint8_t NAV_STACK_MAX = 8;
    UiMode navStack[NAV_STACK_MAX];
    uint8_t navDepth = 0;

    // One cursor per screen, so screens never fight over an index.
    uint8_t configIndex = 0;
    uint8_t profileIndex = 0;
    uint8_t editProfile = 0;
    uint8_t editField = 0;
    uint8_t tgIndex = 0;
    uint8_t wifiIndex = 0;

    bool setupFlow = false;      // guided first run: Wi-Fi -> server -> TG -> RX
    bool bootConnect = false;    // initial background Wi-Fi attempt in progress

    TxCallMode txMode = TxCallMode::GROUP;
    bool pttWasDown = false;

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
