// Navigation, keyboard handling and user actions.

#include <Arduino.h>
#include <string.h>

#include "audio_hw.h"
#include "call_info.h"
#include "hal/keyboard.h"
#include "net_rewind.h"
#include "notice.h"
#include "rtos.h"
#include "settings.h"
#include "tx_voice.h"
#include "ui.h"
#include "ui_gfx.h"
#include "ui_state.h"
#include "wifi_mgr.h"

UiState g_ui;

namespace {

constexpr uint32_t FRAME_INTERVAL_MS = 50;   // 20 fps cap

// ------------------------------------------------------------
// Keyboard
// ------------------------------------------------------------

struct Keys {
    bool any = false;
    bool enter = false;
    bool del = false;
    bool esc = false;
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    char chars[8] = {};
    uint8_t charCount = 0;

    bool has(char c) const
    {
        for (uint8_t i = 0; i < charCount; ++i)
            if (chars[i] == c || chars[i] == (c ^ 0x20)) return true;   // either case
        return false;
    }
};

// Converts one key press from the matrix driver into a UI key set.
Keys toKeys(const hal::KeyEvent& e)
{
    Keys k;
    k.any = true;
    k.enter = e.special == hal::KeySpecial::ENTER;
    k.del = e.special == hal::KeySpecial::BACKSPACE;
    k.esc = e.base == '`';
    // Arrow keys are ; . , / on the Cardputer. Accept them with or without
    // Fn on navigation screens; text input ignores them unless typed.
    k.up = e.base == ';';
    k.down = e.base == '.';
    k.left = e.base == ',';
    k.right = e.base == '/';
    if (!e.fn && e.ch >= 32 && e.ch <= 126) k.chars[k.charCount++] = e.ch;
    return k;
}

bool pttKeyDown()
{
    return hal::buttonG0Held() || hal::keyboardHeld('p');
}

uint8_t wrapStep(uint8_t value, int delta, uint8_t count)
{
    if (!count) return 0;
    return (uint8_t)(((int)value + delta + count) % count);
}

// ------------------------------------------------------------
// DMR actions
// ------------------------------------------------------------

void applyActiveProfile()
{
    if (!activeProfileReady()) {
        netDisconnect();
        return;
    }
    const DmrProfile& p = settings.profiles[settings.activeProfileIndex];
    NetConnectParams params = {};
    memcpy(params.host, p.host, sizeof(params.host));
    params.port = p.port ? p.port : DMR_DEFAULT_PORT;
    params.radioId = p.radioId;
    memcpy(params.password, p.password, sizeof(params.password));
    params.talkgroup = settings.activeTG;
    netConnect(params);
    Serial.printf("[UI] active profile %s (%s) TG %lu\n",
                  p.name, p.host, (unsigned long)settings.activeTG);
}

bool txBlocksChanges(const char* what)
{
    if (!txVoiceActive()) return false;
    char msg[48];
    snprintf(msg, sizeof(msg), "Release PTT before changing %s", what);
    noticeError(msg);
    return true;
}

bool tuneTalkgroup(uint32_t tg)
{
    if (txBlocksChanges("TG")) return false;
    if (!dmrIdValid(tg)) {
        noticeError("Invalid talkgroup");
        return false;
    }
    settings.activeTG = tg;
    settingsSave();   // persists "currenttg", even outside favorites
    netSwitchTalkgroup(tg);
    return true;
}

void stepFavorite(int delta)
{
    if (!settings.favoriteTGCount || txBlocksChanges("TG")) return;
    settings.activeTGIndex = wrapStep(settings.activeTGIndex, delta, settings.favoriteTGCount);
    tuneTalkgroup(settings.favoriteTGs[settings.activeTGIndex]);
}

void stepProfile(int delta)
{
    if (txBlocksChanges("server")) return;
    const uint8_t n = settings.profileCount;
    uint8_t next = settings.activeProfileIndex;
    for (uint8_t tries = 0; tries < n; ++tries) {
        next = wrapStep(next, delta, n);
        if (profileReady(next)) break;
    }
    if (next == settings.activeProfileIndex || !profileReady(next)) {
        noticePost("No other ready DMR server");
        return;
    }
    settings.activeProfileIndex = next;
    settingsSave();
    applyActiveProfile();
}

void toggleTxMode()
{
    if (txBlocksChanges("call mode")) return;
    g_ui.txMode = g_ui.txMode == TxCallMode::GROUP ? TxCallMode::PRIVATE : TxCallMode::GROUP;
    char msg[40];
    if (g_ui.txMode == TxCallMode::GROUP)
        snprintf(msg, sizeof(msg), "TX mode: GROUP");
    else if (settings.privateId)
        snprintf(msg, sizeof(msg), "TX mode: PRIVATE %lu", (unsigned long)settings.privateId);
    else
        snprintf(msg, sizeof(msg), "PRIVATE: press I to set DMR ID");
    noticePost(msg);
}

void pttPressed()
{
    if (txVoiceActive()) {
        noticeError("TX still ending, try again");
        return;
    }
    if (rxTrafficActive()) {
        noticeError("RX active: PTT blocked");
        return;
    }
    if (!eventSet(EV_NET_READY)) {
        noticeError("PTT unavailable: DMR not ready");
        return;
    }
    if (!txVoiceBackendAvailable()) {
        noticeError("PTT unavailable: no AMBE encoder");
        return;
    }
    const bool priv = g_ui.txMode == TxCallMode::PRIVATE;
    if (priv && !settings.privateId) {
        noticeError("Set private DMR ID first (I)");
        return;
    }
    TxRequest req;
    req.sourceId = profileRadioId();
    req.destinationId = priv ? settings.privateId : settings.activeTG;
    req.privateCall = priv;
    txVoiceStart(req);
}

void handlePtt()
{
    const bool down = g_ui.mode == UiMode::MAIN && pttKeyDown();
    if (down && !g_ui.pttWasDown) pttPressed();
    else if (!down && g_ui.pttWasDown) txVoiceStop();
    g_ui.pttWasDown = down;
}

// ------------------------------------------------------------
// Text input
// ------------------------------------------------------------

void beginInput(InputTarget target, const char* title, const char* initial,
                bool numeric, bool secret, uint8_t maxLen, uint8_t index = 0, uint8_t field = 0)
{
    TextInput& in = g_ui.input;
    in = TextInput();
    in.target = target;
    in.index = index;
    in.field = field;
    in.numeric = numeric;
    in.secret = secret;
    in.maxLen = maxLen < sizeof(in.buffer) ? maxLen : sizeof(in.buffer) - 1;
    snprintf(in.title, sizeof(in.title), "%s", title);
    snprintf(in.buffer, sizeof(in.buffer), "%s", initial ? initial : "");
    navigateTo(UiMode::TEXT_INPUT);
}

void beginNumberInput(InputTarget target, const char* title, uint32_t value,
                      uint8_t index = 0, uint8_t field = 0)
{
    char buf[12] = "";
    if (value) snprintf(buf, sizeof(buf), "%lu", (unsigned long)value);
    beginInput(target, title, buf, true, false, 8, index, field);
}

void routeAfterWifiConnected();
void enterServersStep(bool guided);
void enterTalkgroupStep(bool guided);

void finishSetupAndListen()
{
    g_ui.setupFlow = false;
    applyActiveProfile();
    resetNavigation(UiMode::MAIN);
}

void commitInput()
{
    TextInput& in = g_ui.input;
    const uint32_t number = (uint32_t)strtoul(in.buffer, nullptr, 10);

    switch (in.target) {
        case InputTarget::TG_DIRECT:
            tuneTalkgroup(number);
            navigateBack();
            return;

        case InputTarget::PRIVATE_ID:
            if (dmrIdValid(number)) {
                settings.privateId = number;
                settingsSave();
                g_ui.txMode = TxCallMode::PRIVATE;
                char msg[40];
                snprintf(msg, sizeof(msg), "TX mode: PRIVATE %lu", (unsigned long)number);
                noticePost(msg);
            } else {
                noticeError("Invalid private DMR ID");
            }
            navigateBack();
            return;

        case InputTarget::FAVORITE_ADD:
            if (favoriteAdd(number)) g_ui.tgIndex = settings.favoriteTGCount - 1;
            else noticeError(dmrIdValid(number) ? "Favorite list full" : "Invalid talkgroup");
            navigateBack();
            return;

        case InputTarget::FAVORITE_EDIT:
            if (dmrIdValid(number)) favoriteSet(in.index, number);
            else noticeError("Invalid talkgroup");
            navigateBack();
            return;

        case InputTarget::PROFILE_FIELD: {
            if (in.index >= settings.profileCount) break;
            DmrProfile& p = settings.profiles[in.index];
            switch (in.field) {
                case PF_NAME:
                    if (in.buffer[0]) snprintf(p.name, sizeof(p.name), "%s", in.buffer);
                    break;
                case PF_HOST:
                    snprintf(p.host, sizeof(p.host), "%s", in.buffer);
                    break;
                case PF_PORT:
                    if (number > 0 && number <= 65535) p.port = (uint16_t)number;
                    else noticeError("Invalid port");
                    break;
                case PF_RADIO_ID:
                    if (dmrIdValid(number) || number == 0) p.radioId = number;
                    else noticeError("Invalid Radio ID");
                    break;
                case PF_PASSWORD:
                    // Empty input keeps the stored password.
                    if (in.buffer[0]) snprintf(p.password, sizeof(p.password), "%s", in.buffer);
                    break;
            }
            settingsSave();
            navigateBack();
            return;
        }

        case InputTarget::WIFI_PASSWORD:
            snprintf(settings.wifi.password, sizeof(settings.wifi.password), "%s", in.buffer);
            settingsSave();
            wifiConnectSaved();
            g_ui.setupFlow = true;
            navigateReplace(UiMode::WIFI_CONNECT);
            return;

        case InputTarget::NONE:
            break;
    }
    navigateBack();
}

void handleTextInput(const Keys& k)
{
    TextInput& in = g_ui.input;
    if (k.esc) {
        navigateBack();
        return;
    }
    if (k.enter) {
        commitInput();
        return;
    }
    size_t len = strlen(in.buffer);
    if (k.del && len) in.buffer[--len] = 0;

    for (uint8_t i = 0; i < k.charCount; ++i) {
        const char c = k.chars[i];
        if (in.numeric && (c < '0' || c > '9')) continue;
        if (len >= in.maxLen) break;
        in.buffer[len++] = c;
        in.buffer[len] = 0;
    }
}

// ------------------------------------------------------------
// Screens: key handling
// ------------------------------------------------------------

void handleMain(const Keys& k)
{
    if (k.has('m')) {
        g_ui.configIndex = CI_RETURN;
        navigateTo(UiMode::CONFIG_HOME);
    } else if (k.up) {
        stepFavorite(-1);
    } else if (k.down) {
        stepFavorite(+1);
    } else if (k.left) {
        stepProfile(-1);
    } else if (k.right) {
        stepProfile(+1);
    } else if (k.enter) {
        if (!txBlocksChanges("TG"))
            beginNumberInput(InputTarget::TG_DIRECT, "Enter talkgroup", 0);
    } else if (k.has('c')) {
        toggleTxMode();
    } else if (k.has('i')) {
        if (!txBlocksChanges("private ID"))
            beginNumberInput(InputTarget::PRIVATE_ID, "Private DMR ID", settings.privateId);
    }
}

void handleConfigHome(const Keys& k)
{
    if (k.esc || k.del) {
        navigateBack();
        return;
    }
    if (k.up) g_ui.configIndex = wrapStep(g_ui.configIndex, -1, CI_COUNT);
    if (k.down) g_ui.configIndex = wrapStep(g_ui.configIndex, +1, CI_COUNT);
    if (!k.enter) return;

    switch (g_ui.configIndex) {
        case CI_RETURN:
            if (!activeProfileReady()) {
                noticeError("Configure a DMR server first");
                enterServersStep(false);
                return;
            }
            g_ui.setupFlow = false;
            resetNavigation(UiMode::MAIN);
            return;
        case CI_SERVERS:    enterServersStep(false); return;
        case CI_TALKGROUPS: enterTalkgroupStep(false); return;
        case CI_WIFI:       g_ui.setupFlow = false; navigateTo(UiMode::WIFI_HOME); return;
        case CI_VOLUME:     navigateTo(UiMode::AUDIO_VOLUME); return;
        case CI_INFO:       navigateTo(UiMode::SYSTEM_INFO); return;
        case CI_FLIP:
            settings.lcdFlip = !settings.lcdFlip;
            settingsSave();
            ui::gfxSetFlip(settings.lcdFlip);
            return;
    }
}

void selectProfile(uint8_t index)
{
    if (txBlocksChanges("server")) return;
    settings.activeProfileIndex = index;
    settingsSave();
    applyActiveProfile();
    if (g_ui.setupFlow) enterTalkgroupStep(true);
    else navigateBack(UiMode::CONFIG_HOME);
}

void openProfileEditor(uint8_t index)
{
    g_ui.editProfile = index;
    g_ui.editField = 0;
    navigateTo(UiMode::CONFIG_PROFILE_EDIT);
}

void handleProfiles(const Keys& k)
{
    const uint8_t n = settings.profileCount;
    if (k.esc) {
        navigateBack(UiMode::CONFIG_HOME);
        return;
    }
    if (k.up) g_ui.profileIndex = wrapStep(g_ui.profileIndex, -1, n);
    if (k.down) g_ui.profileIndex = wrapStep(g_ui.profileIndex, +1, n);
    if (g_ui.profileIndex >= n) g_ui.profileIndex = n ? n - 1 : 0;

    if (k.has('a')) {
        if (addProfile()) openProfileEditor(settings.profileCount - 1);
        else noticeError("Maximum number of servers");
        return;
    }
    if (k.has('d')) {
        if (n <= 1) {
            noticeError("Keep at least one server");
            return;
        }
        if (g_ui.profileIndex == settings.activeProfileIndex && txBlocksChanges("server")) return;
        const bool wasActive = g_ui.profileIndex == settings.activeProfileIndex;
        deleteProfileAt(g_ui.profileIndex);
        if (g_ui.profileIndex >= settings.profileCount) g_ui.profileIndex = settings.profileCount - 1;
        if (wasActive) applyActiveProfile();
        return;
    }
    if (k.has('e') && n) {
        openProfileEditor(g_ui.profileIndex);
        return;
    }
    if (k.enter && n) {
        // A complete profile is selected directly; an incomplete one opens the editor.
        if (profileReady(g_ui.profileIndex)) selectProfile(g_ui.profileIndex);
        else openProfileEditor(g_ui.profileIndex);
    }
}

void handleProfileEditor(const Keys& k)
{
    if (k.esc) {
        g_ui.profileIndex = g_ui.editProfile;
        navigateBack(UiMode::CONFIG_PROFILES);
        return;
    }
    if (k.up) g_ui.editField = wrapStep(g_ui.editField, -1, PF_COUNT);
    if (k.down) g_ui.editField = wrapStep(g_ui.editField, +1, PF_COUNT);
    if (!k.enter) return;

    const uint8_t idx = g_ui.editProfile;
    DmrProfile& p = settings.profiles[idx];
    switch (g_ui.editField) {
        case PF_NAME:
            beginInput(InputTarget::PROFILE_FIELD, "Server name", p.name, false, false,
                       sizeof(p.name) - 1, idx, PF_NAME);
            break;
        case PF_HOST:
            beginInput(InputTarget::PROFILE_FIELD, "Server host", p.host, false, false,
                       sizeof(p.host) - 1, idx, PF_HOST);
            break;
        case PF_PORT:
            beginNumberInput(InputTarget::PROFILE_FIELD, "UDP port", p.port, idx, PF_PORT);
            break;
        case PF_RADIO_ID:
            beginNumberInput(InputTarget::PROFILE_FIELD, "Radio ID", p.radioId, idx, PF_RADIO_ID);
            break;
        case PF_PASSWORD:
            // Never prefill: the stored password is not shown or printed.
            beginInput(InputTarget::PROFILE_FIELD, "Server password", "", false, true,
                       sizeof(p.password) - 1, idx, PF_PASSWORD);
            break;
        case PF_SAVE:
            if (!profileReady(idx)) {
                noticeError("Complete host, Radio ID, password");
                return;
            }
            g_ui.profileIndex = idx;
            // Pop the editor, then select from the list context.
            navigateBack(UiMode::CONFIG_PROFILES);
            selectProfile(idx);
            break;
    }
}

void handleTalkgroups(const Keys& k)
{
    const uint8_t n = settings.favoriteTGCount;
    if (k.esc) {
        navigateBack(UiMode::CONFIG_HOME);
        return;
    }
    if (k.up) g_ui.tgIndex = wrapStep(g_ui.tgIndex, -1, n);
    if (k.down) g_ui.tgIndex = wrapStep(g_ui.tgIndex, +1, n);
    if (g_ui.tgIndex >= n) g_ui.tgIndex = n ? n - 1 : 0;

    if (k.has('a')) {
        if (n >= MAX_FAVORITE_TGS) noticeError("Favorite list full");
        else beginNumberInput(InputTarget::FAVORITE_ADD, "New favorite TG", 0);
        return;
    }
    if (k.has('e') && n) {
        beginNumberInput(InputTarget::FAVORITE_EDIT, "Edit favorite TG",
                         settings.favoriteTGs[g_ui.tgIndex], g_ui.tgIndex);
        return;
    }
    if (k.has('d')) {
        if (n <= 1) noticeError("Keep at least one favorite");
        else favoriteDelete(g_ui.tgIndex);
        if (g_ui.tgIndex >= settings.favoriteTGCount) g_ui.tgIndex = settings.favoriteTGCount - 1;
        return;
    }
    if (k.enter && n) {
        if (!tuneTalkgroup(settings.favoriteTGs[g_ui.tgIndex])) return;
        settings.activeTGIndex = g_ui.tgIndex;
        settingsSave();
        if (g_ui.setupFlow) finishSetupAndListen();
        else resetNavigation(UiMode::MAIN);
    }
}

void handleWifiHome(const Keys& k)
{
    if (k.esc) {
        navigateBack(UiMode::CONFIG_HOME);
        return;
    }
    if (k.enter) {
        wifiScanStart();
        g_ui.wifiIndex = 0;
        navigateTo(UiMode::WIFI_SCAN);
    } else if (k.has('r')) {
        if (!wifiConfigured()) {
            noticeError("No saved network: press ENTER");
            return;
        }
        wifiConnectSaved();
        navigateTo(UiMode::WIFI_CONNECT);
    } else if (k.has('c')) {
        wifiForget();
        noticePost("Saved network cleared");
    }
}

void handleWifiScan(const Keys& k)
{
    const uint8_t n = wifiScanCount();
    if (k.esc) {
        navigateBack(UiMode::WIFI_HOME);
        return;
    }
    if (k.has('r')) {
        wifiScanStart();
        g_ui.wifiIndex = 0;
        return;
    }
    if (wifiScanRunning() || !n) return;
    if (k.up) g_ui.wifiIndex = wrapStep(g_ui.wifiIndex, -1, n);
    if (k.down) g_ui.wifiIndex = wrapStep(g_ui.wifiIndex, +1, n);
    if (!k.enter) return;

    const WifiScanEntry& e = wifiScanEntry(g_ui.wifiIndex);
    snprintf(settings.wifi.ssid, sizeof(settings.wifi.ssid), "%s", e.ssid);
    if (e.open) {
        settings.wifi.password[0] = 0;
        settingsSave();
        wifiConnectSaved();
        g_ui.setupFlow = true;
        navigateTo(UiMode::WIFI_CONNECT);
    } else {
        beginInput(InputTarget::WIFI_PASSWORD, "Wi-Fi password", "", false, true,
                   sizeof(settings.wifi.password) - 1);
    }
}

void handleWifiConnect(const Keys& k)
{
    if (k.esc) {
        wifiConnectCancel();
        g_ui.bootConnect = false;
        navigateBack(UiMode::WIFI_HOME);
    }
}

void handleVolume(const Keys& k)
{
    if (k.esc || k.del) {
        navigateBack(UiMode::CONFIG_HOME);
        return;
    }
    int v = settings.speakerVolume;
    if (k.left) v -= 10;
    if (k.right) v += 10;
    if (k.up) v += 1;
    if (k.down) v -= 1;
    v = v < 0 ? 0 : v > 255 ? 255 : v;
    if (v != settings.speakerVolume) {
        settings.speakerVolume = (uint8_t)v;
        audioHwSetVolume(settings.speakerVolume);
        settingsMarkDirty();   // debounced NVS write
    }
}

void handleSimpleBack(const Keys& k)
{
    if (k.esc || k.del || k.enter) navigateBack(UiMode::CONFIG_HOME);
}

// ------------------------------------------------------------
// Setup flow
// ------------------------------------------------------------

void enterServersStep(bool guided)
{
    g_ui.setupFlow = guided;
    g_ui.profileIndex = settings.activeProfileIndex < settings.profileCount
        ? settings.activeProfileIndex : 0;
    navigateTo(UiMode::CONFIG_PROFILES);
}

void enterTalkgroupStep(bool guided)
{
    g_ui.setupFlow = guided;
    g_ui.tgIndex = settings.activeTGIndex < settings.favoriteTGCount ? settings.activeTGIndex : 0;
    navigateTo(UiMode::CONFIG_TGS);
}

void routeAfterWifiConnected()
{
    normalizeActiveProfile();
    if (!activeProfileReady()) {
        noticePost("Wi-Fi OK. Select a DMR server.");
        enterServersStep(true);
        return;
    }
    // With exactly one usable profile, do not force a server choice.
    if (g_ui.setupFlow && readyProfileCount() > 1) {
        enterServersStep(true);
        return;
    }
    if (g_ui.setupFlow) {
        enterTalkgroupStep(true);
        return;
    }
    navigateBack(UiMode::CONFIG_HOME);
}

void serviceWifiConnect()
{
    const WifiConnectPhase phase = wifiConnectPhase();

    if (g_ui.bootConnect && phase != WifiConnectPhase::CONNECTING) {
        // Background attempt started at boot from the RX screen.
        g_ui.bootConnect = false;
        // Stay on the RX screen: the Wi-Fi manager keeps retrying the saved
        // network in background. Settings > Wi-Fi is one key away.
        if (phase == WifiConnectPhase::FAILED)
            noticeError("Wi-Fi not reachable, retrying...", 4000);
    }

    if (g_ui.mode != UiMode::WIFI_CONNECT) return;
    if (phase == WifiConnectPhase::CONNECTED) {
        routeAfterWifiConnected();
    } else if (phase == WifiConnectPhase::FAILED) {
        noticeError("Wi-Fi connection failed");
        navigateBack(UiMode::WIFI_HOME);
    }
}

void dispatchKeys(const Keys& k)
{
    switch (g_ui.mode) {
        case UiMode::MAIN:                handleMain(k); break;
        case UiMode::CONFIG_HOME:         handleConfigHome(k); break;
        case UiMode::CONFIG_PROFILES:     handleProfiles(k); break;
        case UiMode::CONFIG_PROFILE_EDIT: handleProfileEditor(k); break;
        case UiMode::CONFIG_TGS:          handleTalkgroups(k); break;
        case UiMode::WIFI_HOME:           handleWifiHome(k); break;
        case UiMode::WIFI_SCAN:           handleWifiScan(k); break;
        case UiMode::WIFI_CONNECT:        handleWifiConnect(k); break;
        case UiMode::AUDIO_VOLUME:        handleVolume(k); break;
        case UiMode::SYSTEM_INFO:         handleSimpleBack(k); break;
        case UiMode::TEXT_INPUT:          handleTextInput(k); break;
    }
}

} // namespace

// ------------------------------------------------------------
// Navigation
// ------------------------------------------------------------

void navigateTo(UiMode target)
{
    if (target == g_ui.mode) return;

    // Going to a screen already on the stack unwinds to it, so repeated
    // round trips can never fill the stack.
    for (int i = g_ui.navDepth - 1; i >= 0; --i) {
        if (g_ui.navStack[i] == target) {
            g_ui.navDepth = (uint8_t)i;
            g_ui.mode = target;
            return;
        }
    }
    if (g_ui.navDepth < UiState::NAV_STACK_MAX) g_ui.navStack[g_ui.navDepth++] = g_ui.mode;
    g_ui.mode = target;
}

void navigateBack(UiMode fallback)
{
    g_ui.mode = g_ui.navDepth ? g_ui.navStack[--g_ui.navDepth] : fallback;
    if (g_ui.mode == UiMode::MAIN) g_ui.navDepth = 0;
}

void navigateReplace(UiMode target)
{
    g_ui.mode = target;
}

void resetNavigation(UiMode target)
{
    g_ui.navDepth = 0;
    g_ui.mode = target;
}

// ------------------------------------------------------------
// Entry points
// ------------------------------------------------------------

void uiBegin()
{
    hal::keyboardBegin();
    ui::gfxBegin(settings.lcdFlip);
}

void uiBootRoute()
{
    normalizeActiveProfile();

    if (!wifiConfigured()) {
        Serial.println("[SETUP] 1/3 configure Wi-Fi");
        g_ui.setupFlow = true;
        resetNavigation(UiMode::WIFI_HOME);
        return;
    }

    wifiConnectSaved();

    if (activeProfileReady()) {
        // Straight to the RX screen; Wi-Fi and login finish in background.
        applyActiveProfile();
        g_ui.bootConnect = true;
        resetNavigation(UiMode::MAIN);
    } else {
        g_ui.setupFlow = true;
        resetNavigation(UiMode::WIFI_HOME);
        navigateTo(UiMode::WIFI_CONNECT);
    }
}

void uiService(uint32_t nowMs)
{
    static uint32_t lastFrameMs = 0;

    handlePtt();

    hal::keyboardPoll();
    bool anyKey = false;
    hal::KeyEvent ev;
    while (hal::keyboardNext(ev)) {
        dispatchKeys(toKeys(ev));
        anyKey = true;
    }

    const bool wifiUiBusy = g_ui.mode == UiMode::WIFI_SCAN ||
                            g_ui.mode == UiMode::WIFI_CONNECT ||
                            (g_ui.mode == UiMode::TEXT_INPUT &&
                             g_ui.input.target == InputTarget::WIFI_PASSWORD);
    wifiMgrService(nowMs, !wifiUiBusy);
    serviceWifiConnect();
    callInfoExpire(nowMs);

    // Render at most 20 fps; unchanged bands are not pushed at all.
    if (anyKey || nowMs - lastFrameMs >= FRAME_INTERVAL_MS) {
        lastFrameMs = nowMs;
        renderCurrentScreen();
        ui::gfxPresent();
    }
}
