// Navigation, keyboard handling and user actions.

#include <Arduino.h>
#include <string.h>

#include "audio_agc.h"
#include "audio_hw.h"
#include "call_info.h"
#include "hal/i2s_audio.h"
#include "hal/keyboard.h"
#include "hal/lcd_st7789.h"
#include "net_rewind.h"
#include "notice.h"
#include "ota_update.h"
#include "rtos.h"
#include "settings.h"
#include "tg_directory.h"
#include "tx_voice.h"
#include "ui.h"
#include "ui_gfx.h"
#include "ui_state.h"
#include "time_util.h"
#include "web_config.h"
#include "wifi_mgr.h"

UiState g_ui;

namespace {

constexpr uint32_t FRAME_INTERVAL_MS = 50;      // 20 fps cap
constexpr uint32_t VOLUME_OVERLAY_MS = 1500;
constexpr int VOLUME_STEP = 5;                  // percent per key press
constexpr int BRIGHTNESS_MIN = 5;               // percent, never fully dark

// Rows of the Talkgroups screen before the favorites.
constexpr uint8_t TG_ROW_NUMBER = 0;
constexpr uint8_t TG_ROW_DIRECTORY = 1;
constexpr uint8_t TG_ROW_FIRST_FAVORITE = 2;

// ------------------------------------------------------------
// Keyboard
// ------------------------------------------------------------

struct Keys {
    bool any = false;
    bool enter = false;
    bool del = false;
    bool esc = false;
    bool fn = false;        // Fn held (Fn+` is the Esc legend on the key)
    bool tab = false;
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    char base = 0;          // unshifted key, for symbol shortcuts
    char chars[8] = {};
    uint8_t charCount = 0;

    // Letter shortcut, either case.
    bool has(char c) const
    {
        for (uint8_t i = 0; i < charCount; ++i)
            if (chars[i] == c || chars[i] == (c ^ 0x20)) return true;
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
    k.fn = e.fn;
    k.tab = e.special == hal::KeySpecial::TAB;
    // Arrow keys are ; . , / on the Cardputer. Accept them with or without
    // Fn on navigation screens; text input ignores them unless typed.
    k.up = e.base == ';';
    k.down = e.base == '.';
    k.left = e.base == ',';
    k.right = e.base == '/';
    k.base = e.fn ? 0 : e.base;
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

void moveCursor(uint8_t& cursor, const Keys& k, uint8_t count)
{
    if (k.up) cursor = wrapStep(cursor, -1, count);
    if (k.down) cursor = wrapStep(cursor, +1, count);
    if (count && cursor >= count) cursor = count - 1;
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
    Serial.printf("[UI] network %s (%s) TG %lu\n",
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

void usePrivateService(uint32_t id);

bool tuneTalkgroup(uint32_t tg)
{
    if (tgDirectoryIsPrivate(tg)) {
        // Not a group: e.g. Parrot 9990 is reached with a private call.
        usePrivateService(tg);
        return true;
    }
    if (txBlocksChanges("TG")) return false;
    if (!dmrIdValid(tg)) {
        noticeError("Invalid talkgroup");
        return false;
    }
    settings.activeTG = tg;
    const int fav = favoriteFind(tg);
    if (fav >= 0) settings.activeTGIndex = (uint8_t)fav;
    settingsSave();   // persists "currenttg", even outside favorites
    netSwitchTalkgroup(tg);
    return true;
}

// Sets a private call service (Parrot) as TX destination. The talkgroup
// being listened to does not change.
void usePrivateService(uint32_t id)
{
    if (txBlocksChanges("private ID")) return;
    settings.privateId = id;
    settingsSave();
    g_ui.txMode = TxCallMode::PRIVATE;
    char msg[48];
    snprintf(msg, sizeof(msg), "PRIVATE %lu %.16s: hold PTT", (unsigned long)id, tgDirectoryName(id));
    noticePost(msg, 4000);
}

void stepFavorite(int delta)
{
    if (!settings.favoriteTGCount || txBlocksChanges("TG")) return;
    // Continue from the current TG when it is a favorite.
    const int cur = favoriteFind(settings.activeTG);
    if (cur >= 0) settings.activeTGIndex = (uint8_t)cur;
    else if (delta > 0) settings.activeTGIndex = settings.favoriteTGCount - 1;
    else settings.activeTGIndex = 0;
    settings.activeTGIndex = wrapStep(settings.activeTGIndex, delta, settings.favoriteTGCount);
    tuneTalkgroup(settings.favoriteTGs[settings.activeTGIndex]);
}

void toggleFavorite()
{
    const int i = favoriteFind(settings.activeTG);
    char msg[40];
    if (i >= 0) {
        if (settings.favoriteTGCount <= 1) {
            noticeError("Keep at least one favorite");
            return;
        }
        favoriteDelete((uint8_t)i);
        snprintf(msg, sizeof(msg), "TG %lu removed from favorites", (unsigned long)settings.activeTG);
    } else if (favoriteAdd(settings.activeTG)) {
        snprintf(msg, sizeof(msg), "TG %lu added to favorites", (unsigned long)settings.activeTG);
    } else {
        noticeError("Favorite list full");
        return;
    }
    noticePost(msg);
}

void selectNetwork(uint8_t index);

void stepNetwork(int delta)
{
    if (txBlocksChanges("network")) return;
    const uint8_t n = settings.profileCount;
    uint8_t next = settings.activeProfileIndex;
    for (uint8_t tries = 0; tries < n; ++tries) {
        next = wrapStep(next, delta, n);
        if (profileReady(next)) break;
    }
    if (next == settings.activeProfileIndex || !profileReady(next)) {
        noticePost("No other ready network");
        return;
    }
    settings.activeProfileIndex = next;
    settingsSave();
    applyActiveProfile();
    noticePost(profileName());
}

void changeVolume(int deltaPercent)
{
    volumeSetPercent(volumePercent() + deltaPercent);
    audioHwSetVolume(settings.speakerVolume, settings.volumeBoost);
    settingsMarkDirty();   // debounced NVS write
}

void changeBrightness(int deltaPercent)
{
    int pct = (settings.brightness * 100 + 127) / 255 + deltaPercent;
    pct = pct < BRIGHTNESS_MIN ? BRIGHTNESS_MIN : pct > 100 ? 100 : pct;
    settings.brightness = (uint8_t)((pct * 255 + 50) / 100);
    hal::lcdSetBacklight(settings.brightness);
    settingsMarkDirty();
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
    if (otaDownloading()) {
        noticeError("Firmware update in progress");
        return;
    }
    if (txVoiceMicTestPhase() != MIC_TEST_IDLE) {
        noticeError("Microphone test running");
        return;
    }
    if (txVoiceActive()) {
        noticeError("TX still ending, try again");
        return;
    }
    // Do not talk over someone on the same talkgroup. A private call goes to
    // another destination, so TG traffic does not block it (the TG audio is
    // dropped while transmitting, half duplex, and resumes on release).
    const bool privateMode = g_ui.txMode == TxCallMode::PRIVATE;
    if (!privateMode && rxTrafficActive()) {
        noticeError("TG busy: PTT blocked");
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
    const bool priv = privateMode;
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
void enterNetworksStep(bool guided);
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
            if (tuneTalkgroup(number)) {
                if (g_ui.setupFlow) finishSetupAndListen();
                else resetNavigation(UiMode::MAIN);
            } else {
                navigateBack();
            }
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
            if (favoriteAdd(number)) {
                const uint8_t idx = settings.favoriteTGCount - 1;
                g_ui.tgIndex = idx + TG_ROW_FIRST_FAVORITE;   // row of the new favorite
                // Offer a label right away, prefilled from the directory;
                // ESC keeps the directory name.
                navigateBack();
                beginInput(InputTarget::FAVORITE_ADD_NAME, "Name (optional)", tgDirectoryName(number),
                           false, false, sizeof(settings.favoriteNames[0]) - 1, idx);
                return;
            }
            noticeError(!dmrIdValid(number) ? "Invalid talkgroup"
                        : favoriteFind(number) >= 0 ? "Already a favorite" : "Favorite list full");
            navigateBack();
            return;

        case InputTarget::FAVORITE_ADD_NAME:
        case InputTarget::FAVORITE_RENAME:
            favoriteRename(in.index, in.buffer);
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
    // In text fields ` and ~ are characters (they can be part of a Wi-Fi or
    // hotspot password): only Fn+` cancels. Digit fields keep plain `.
    if (k.esc && (k.fn || in.numeric)) {
        navigateBack();
        return;
    }
    if (k.enter) {
        commitInput();
        return;
    }
    if (k.tab && in.target == InputTarget::WIFI_PASSWORD) {
        in.showWifiPassword = !in.showWifiPassword;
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

void openSlider(SliderTarget t)
{
    g_ui.slider = t;
    navigateTo(UiMode::SLIDER);
}

void openTalkgroups()
{
    const int fav = favoriteFind(settings.activeTG);
    g_ui.tgIndex = fav >= 0 ? (uint8_t)(fav + TG_ROW_FIRST_FAVORITE) : TG_ROW_NUMBER;
    navigateTo(UiMode::TALKGROUPS);
}

void refreshDirectory()
{
    g_ui.dirCount = tgDirectorySearch(g_ui.dirQuery, g_ui.dirResults, TG_DIRECTORY_MAX);
    if (g_ui.dirIndex >= g_ui.dirCount) g_ui.dirIndex = g_ui.dirCount ? g_ui.dirCount - 1 : 0;
}

void openDirectory()
{
    g_ui.dirQuery[0] = 0;
    g_ui.dirIndex = 0;
    refreshDirectory();
    navigateTo(UiMode::TG_DIRECTORY);
}

void handleMain(const Keys& k)
{
    if (k.base == '-' || k.base == '=') {
        changeVolume(k.base == '-' ? -VOLUME_STEP : VOLUME_STEP);
        g_ui.volumeOverlayUntilMs = millis() + VOLUME_OVERLAY_MS;
    } else if (k.has('m') || k.esc) {
        if (k.has('m')) {
            g_ui.menuIndex = 0;
            navigateTo(UiMode::MENU);
        }
    } else if (k.has('n')) {
        enterNetworksStep(false);
    } else if (k.has('t') || k.enter) {
        if (!txBlocksChanges("TG")) openTalkgroups();
    } else if (k.has('f')) {
        toggleFavorite();
    } else if (k.has('h')) {
        g_ui.heardIndex = 0;
        navigateTo(UiMode::LAST_HEARD);
    } else if (k.up) {
        stepFavorite(-1);
    } else if (k.down) {
        stepFavorite(+1);
    } else if (k.left) {
        stepNetwork(-1);
    } else if (k.right) {
        stepNetwork(+1);
    } else if (k.has('c')) {
        toggleTxMode();
    } else if (k.has('i')) {
        if (!txBlocksChanges("private ID"))
            beginNumberInput(InputTarget::PRIVATE_ID, "Private call DMR ID", settings.privateId);
    }
}

void handleMenu(const Keys& k)
{
    if (k.esc || k.del) {
        navigateBack();
        return;
    }
    moveCursor(g_ui.menuIndex, k, MI_COUNT);

    // Left / right adjust the sliders and toggles in place.
    if (k.left || k.right) {
        const int dir = k.right ? 1 : -1;
        if (g_ui.menuIndex == MI_AUDIO) changeVolume(dir * VOLUME_STEP);
        else if (g_ui.menuIndex == MI_BRIGHTNESS) changeBrightness(dir * 10);
        return;
    }
    if (!k.enter) return;

    switch (g_ui.menuIndex) {
        case MI_NETWORKS:    enterNetworksStep(false); return;
        case MI_TALKGROUPS:  openTalkgroups(); return;
        case MI_LAST_HEARD:  g_ui.heardIndex = 0; navigateTo(UiMode::LAST_HEARD); return;
        case MI_AUDIO:       g_ui.audioIndex = 0; navigateTo(UiMode::AUDIO); return;
        case MI_PRIVATE_ID:
            beginNumberInput(InputTarget::PRIVATE_ID, "Private call DMR ID", settings.privateId);
            return;
        case MI_WIFI:        g_ui.setupFlow = false; navigateTo(UiMode::WIFI_HOME); return;
        case MI_BRIGHTNESS:  openSlider(SliderTarget::BRIGHTNESS); return;
        case MI_ROTATE:
            settings.lcdFlip = !settings.lcdFlip;
            settingsSave();
            ui::gfxSetFlip(settings.lcdFlip);
            return;
        case MI_UPDATE:      navigateTo(UiMode::UPDATE); return;
        case MI_INFO:        navigateTo(UiMode::SYSTEM_INFO); return;
    }
}

void selectNetwork(uint8_t index)
{
    if (txBlocksChanges("network")) return;
    settings.activeProfileIndex = index;
    settingsSave();
    applyActiveProfile();
    if (g_ui.setupFlow) {
        enterTalkgroupStep(true);
    } else {
        noticePost(profileName());
        resetNavigation(UiMode::MAIN);
    }
}

void openNetworkEditor(uint8_t index)
{
    g_ui.editProfile = index;
    g_ui.editField = 0;
    navigateTo(UiMode::NETWORK_EDIT);
}

void handleNetworks(const Keys& k)
{
    const uint8_t n = settings.profileCount;
    if (k.esc) {
        navigateBack();
        return;
    }
    moveCursor(g_ui.networkIndex, k, n);

    if (k.has('a')) {
        if (addProfile()) openNetworkEditor(settings.profileCount - 1);
        else noticeError("Maximum number of networks");
        return;
    }
    if (k.has('d')) {
        if (n <= 1) {
            noticeError("Keep at least one network");
            return;
        }
        if (g_ui.networkIndex == settings.activeProfileIndex && txBlocksChanges("network")) return;
        const bool wasActive = g_ui.networkIndex == settings.activeProfileIndex;
        deleteProfileAt(g_ui.networkIndex);
        if (g_ui.networkIndex >= settings.profileCount) g_ui.networkIndex = settings.profileCount - 1;
        if (wasActive) applyActiveProfile();
        return;
    }
    if (k.has('e') && n) {
        openNetworkEditor(g_ui.networkIndex);
        return;
    }
    if (k.enter && n) {
        // A complete network is used directly; an incomplete one opens the editor.
        if (profileReady(g_ui.networkIndex)) selectNetwork(g_ui.networkIndex);
        else openNetworkEditor(g_ui.networkIndex);
    }
}

void handleNetworkEditor(const Keys& k)
{
    if (k.esc) {
        g_ui.networkIndex = g_ui.editProfile;
        navigateBack(UiMode::NETWORKS);
        return;
    }
    moveCursor(g_ui.editField, k, PF_COUNT);
    if (!k.enter) return;

    const uint8_t idx = g_ui.editProfile;
    DmrProfile& p = settings.profiles[idx];
    switch (g_ui.editField) {
        case PF_NAME:
            beginInput(InputTarget::PROFILE_FIELD, "Network name", p.name, false, false,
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
            beginNumberInput(InputTarget::PROFILE_FIELD, "Your DMR ID", p.radioId, idx, PF_RADIO_ID);
            break;
        case PF_PASSWORD:
            // Never prefill: the stored password is not shown or printed.
            beginInput(InputTarget::PROFILE_FIELD, "Hotspot password", "", false, true,
                       sizeof(p.password) - 1, idx, PF_PASSWORD);
            break;
        case PF_SAVE:
            if (!profileReady(idx)) {
                noticeError("Fill in host, DMR ID, password");
                return;
            }
            g_ui.networkIndex = idx;
            navigateBack(UiMode::NETWORKS);
            selectNetwork(idx);
            break;
    }
}

void handleTalkgroups(const Keys& k)
{
    const uint8_t n = settings.favoriteTGCount;
    const uint8_t rows = n + TG_ROW_FIRST_FAVORITE;
    if (k.esc) {
        navigateBack();
        return;
    }
    moveCursor(g_ui.tgIndex, k, rows);
    const bool onFavorite = g_ui.tgIndex >= TG_ROW_FIRST_FAVORITE;
    const uint8_t fav = onFavorite ? g_ui.tgIndex - TG_ROW_FIRST_FAVORITE : 0;

    if (k.has('a')) {
        if (n >= MAX_FAVORITE_TGS) noticeError("Favorite list full");
        else beginNumberInput(InputTarget::FAVORITE_ADD, "Add favorite TG", 0);
        return;
    }
    if (k.has('e') && onFavorite) {
        beginNumberInput(InputTarget::FAVORITE_EDIT, "Edit favorite TG",
                         settings.favoriteTGs[fav], fav);
        return;
    }
    if (k.has('r') && onFavorite) {
        beginInput(InputTarget::FAVORITE_RENAME, "Favorite name", settings.favoriteNames[fav],
                   false, false, sizeof(settings.favoriteNames[0]) - 1, fav);
        return;
    }
    if (k.has('d') && onFavorite) {
        if (n <= 1) noticeError("Keep at least one favorite");
        else favoriteDelete(fav);
        const uint8_t last = settings.favoriteTGCount + TG_ROW_FIRST_FAVORITE - 1;
        if (g_ui.tgIndex > last) g_ui.tgIndex = last;
        return;
    }
    if (!k.enter) return;

    if (g_ui.tgIndex == TG_ROW_NUMBER) {
        beginNumberInput(InputTarget::TG_DIRECT, "Talkgroup number", 0);
        return;
    }
    if (g_ui.tgIndex == TG_ROW_DIRECTORY) {
        openDirectory();
        return;
    }
    if (!tuneTalkgroup(settings.favoriteTGs[fav])) return;
    if (g_ui.setupFlow) finishSetupAndListen();
    else resetNavigation(UiMode::MAIN);
}

void handleDirectory(const Keys& k)
{
    if (k.esc) {
        navigateBack(UiMode::TALKGROUPS);
        return;
    }
    // Arrow keys navigate; every other printable key edits the search.
    if (k.up && g_ui.dirIndex > 0) --g_ui.dirIndex;
    if (k.down && g_ui.dirIndex + 1 < g_ui.dirCount) ++g_ui.dirIndex;
    if (k.left) g_ui.dirIndex = g_ui.dirIndex > 5 ? g_ui.dirIndex - 5 : 0;   // page up
    if (k.right && g_ui.dirCount) {                                           // page down
        g_ui.dirIndex += 5;
        if (g_ui.dirIndex >= g_ui.dirCount) g_ui.dirIndex = g_ui.dirCount - 1;
    }

    size_t len = strlen(g_ui.dirQuery);
    bool changed = false;
    if (k.del && len) {
        g_ui.dirQuery[--len] = 0;
        changed = true;
    }
    if (!(k.up || k.down || k.left || k.right || k.esc)) {
        for (uint8_t i = 0; i < k.charCount; ++i) {
            if (len + 1 >= sizeof(g_ui.dirQuery)) break;
            g_ui.dirQuery[len++] = k.chars[i];
            g_ui.dirQuery[len] = 0;
            changed = true;
        }
    }
    if (changed) {
        g_ui.dirIndex = 0;
        refreshDirectory();
    }
    if (!g_ui.dirCount) return;

    const uint16_t entry = g_ui.dirResults[g_ui.dirIndex];
    const uint32_t tg = tgDirectoryId(entry);

    if (k.tab) {
        char msg[48];
        if (tgDirectoryIsPrivateAt(entry)) {
            noticeError("Private call service: press ENTER");
        } else if (favoriteFind(tg) >= 0) {
            snprintf(msg, sizeof(msg), "TG %lu is already a favorite", (unsigned long)tg);
            noticePost(msg);
        } else if (favoriteAdd(tg)) {
            snprintf(msg, sizeof(msg), "Added TG %lu %.18s", (unsigned long)tg, tgDirectoryNameAt(entry));
            noticePost(msg);
        } else {
            noticeError("Favorite list full");
        }
        return;
    }
    if (k.enter) {
        if (!tuneTalkgroup(tg)) return;
        if (g_ui.setupFlow) finishSetupAndListen();
        else resetNavigation(UiMode::MAIN);
    }
}

void handleLastHeard(const Keys& k)
{
    if (k.esc || k.del) {
        navigateBack();
        return;
    }
    HeardEntry list[LAST_HEARD_MAX];
    const size_t n = lastHeardSnapshot(list, LAST_HEARD_MAX);
    moveCursor(g_ui.heardIndex, k, (uint8_t)n);
    if (!k.enter || !n) return;

    // Quick private call to the selected station (still needs PTT).
    if (txBlocksChanges("private ID")) return;
    const HeardEntry& h = list[g_ui.heardIndex];
    settings.privateId = h.id;
    settingsSave();
    g_ui.txMode = TxCallMode::PRIVATE;
    char msg[48];
    snprintf(msg, sizeof(msg), "PRIVATE to %s", h.callsign[0] ? h.callsign : "station");
    noticePost(msg);
    resetNavigation(UiMode::MAIN);
}

void handleWifiHome(const Keys& k)
{
    if (k.esc) {
        navigateBack(UiMode::MENU);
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
    moveCursor(g_ui.wifiIndex, k, n);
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

void handleSlider(const Keys& k)
{
    if (k.esc || k.del || k.enter) {
        navigateBack(UiMode::MENU);
        return;
    }
    int delta = 0;
    if (k.right || k.base == '=') delta = 5;
    if (k.left || k.base == '-') delta = -5;
    if (k.up) delta = 1;
    if (k.down) delta = -1;
    if (!delta) return;
    if (g_ui.slider == SliderTarget::VOLUME) changeVolume(delta);
    else changeBrightness(delta);
}

void applyAudioSettings()
{
    audioHwSetVolume(settings.speakerVolume, settings.volumeBoost);
    hal::micSetGainDb(settings.micGainDb);
    agcApplySettings(settings.agcEnabled, settings.agcLevel, settings.agcMaxBoostDb);
}

void handleAudio(const Keys& k)
{
    // While the microphone test runs, keys wait (it lasts about 6 s).
    if (txVoiceMicTestPhase() != MIC_TEST_IDLE) return;
    if (k.esc || k.del) {
        navigateBack(UiMode::MENU);
        return;
    }
    moveCursor(g_ui.audioIndex, k, AI_COUNT);

    const int dir = k.right || k.base == '=' ? 1 : (k.left || k.base == '-') ? -1 : 0;
    if (dir) {
        switch (g_ui.audioIndex) {
            case AI_VOLUME:
                changeVolume(dir * VOLUME_STEP);
                return;
            case AI_MIC_GAIN: {
                int g = settings.micGainDb + dir;
                settings.micGainDb = (int8_t)(g < -6 ? -6 : g > 12 ? 12 : g);
                break;
            }
            case AI_AGC:
                settings.agcEnabled = !settings.agcEnabled;
                break;
            case AI_AGC_LEVEL: {
                int l = settings.agcLevel + dir;
                settings.agcLevel = (uint8_t)(l < 0 ? 0 : l > 2 ? 2 : l);
                break;
            }
            case AI_AGC_MAX: {
                int m = settings.agcMaxBoostDb + dir * 6;
                settings.agcMaxBoostDb = (uint8_t)(m < 6 ? 6 : m > 18 ? 18 : m);
                break;
            }
            default:
                return;
        }
        applyAudioSettings();
        settingsMarkDirty();
        return;
    }
    if (!k.enter) return;
    if (g_ui.audioIndex == AI_VOLUME) {
        openSlider(SliderTarget::VOLUME);
    } else if (g_ui.audioIndex == AI_AGC) {
        settings.agcEnabled = !settings.agcEnabled;
        applyAudioSettings();
        settingsMarkDirty();
    } else if (g_ui.audioIndex == AI_MIC_TEST) {
        if (txVoiceActive()) noticeError("Release PTT first");
        else txVoiceMicTest();
    }
}

// Settings > Firmware update.
void handleUpdate(const Keys& k)
{
    const OtaStatus st = otaStatus();
    if (k.esc || k.del) {
        if (st.state == OtaState::DOWNLOADING) {
            otaCancel();
            noticePost("Update cancelled");
            return;
        }
        navigateBack(UiMode::MENU);
        return;
    }
    const int dir = k.right || k.base == '=' ? 1 : (k.left || k.base == '-') ? -1 : 0;
    if (dir) {
        settings.otaMode = (uint8_t)((settings.otaMode + 3 + dir) % 3);
        g_ui.otaCountdownUntilMs = 0;
        settingsMarkDirty();
        return;
    }
    if (!k.enter) return;
    if (otaBusy()) return;
    if (!wifiConnected()) {
        noticeError("Wi-Fi not connected");
        return;
    }
    if (st.state == OtaState::AVAILABLE) {
        if (txBlocksChanges("firmware")) return;
        g_ui.otaCountdownUntilMs = 0;
        otaRequestInstall();
    } else {
        otaRequestCheck();
    }
}

void handleSimpleBack(const Keys& k)
{
    if (k.esc || k.del || k.enter) navigateBack(UiMode::MENU);
}

// ------------------------------------------------------------
// Setup flow
// ------------------------------------------------------------

void enterNetworksStep(bool guided)
{
    g_ui.setupFlow = guided;
    g_ui.networkIndex = settings.activeProfileIndex < settings.profileCount
        ? settings.activeProfileIndex : 0;
    navigateTo(UiMode::NETWORKS);
}

void enterTalkgroupStep(bool guided)
{
    g_ui.setupFlow = guided;
    openTalkgroups();
}

void routeAfterWifiConnected()
{
    normalizeActiveProfile();
    if (!activeProfileReady()) {
        noticePost("Wi-Fi OK. Choose a DMR network.");
        enterNetworksStep(true);
        return;
    }
    // With exactly one usable network, do not force a choice.
    if (g_ui.setupFlow && readyProfileCount() > 1) {
        enterNetworksStep(true);
        return;
    }
    if (g_ui.setupFlow) {
        enterTalkgroupStep(true);
        return;
    }
    navigateBack(UiMode::MENU);
}

void serviceWifiConnect()
{
    const WifiConnectPhase phase = wifiConnectPhase();

    if (g_ui.bootConnect && phase != WifiConnectPhase::CONNECTING) {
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
        char msg[48];
        snprintf(msg, sizeof(msg), "Wi-Fi failed: %s", wifiFailReasonText());
        noticeError(msg, 5000);
        navigateBack(UiMode::WIFI_HOME);
    }
}

void dispatchKeys(const Keys& k)
{
    // ESC postpones an automatic update countdown, or cancels a download
    // started from anywhere but the update screen (which handles its own).
    const bool escKey = k.esc && (k.fn || g_ui.mode != UiMode::TEXT_INPUT);
    if (escKey && g_ui.otaCountdownUntilMs) {
        snprintf(g_ui.otaSkipTag, sizeof(g_ui.otaSkipTag), "%s", otaStatus().latest);
        g_ui.otaCountdownUntilMs = 0;
        noticePost("Update postponed: Settings > Firmware update");
        return;
    }
    if (escKey && g_ui.mode != UiMode::UPDATE && otaStatus().state == OtaState::DOWNLOADING) {
        otaCancel();
        noticePost("Update cancelled");
        return;
    }

    // ESC dismisses a web pairing PIN shown over any screen.
    char pin[7];
    if (k.esc && (k.fn || g_ui.mode != UiMode::TEXT_INPUT) && webPairPin(pin, nullptr)) {
        webPairCancel();
        noticePost("Web pairing cancelled");
        return;
    }
    switch (g_ui.mode) {
        case UiMode::MAIN:         handleMain(k); break;
        case UiMode::MENU:         handleMenu(k); break;
        case UiMode::NETWORKS:     handleNetworks(k); break;
        case UiMode::NETWORK_EDIT: handleNetworkEditor(k); break;
        case UiMode::TALKGROUPS:   handleTalkgroups(k); break;
        case UiMode::TG_DIRECTORY: handleDirectory(k); break;
        case UiMode::LAST_HEARD:   handleLastHeard(k); break;
        case UiMode::WIFI_HOME:    handleWifiHome(k); break;
        case UiMode::WIFI_SCAN:    handleWifiScan(k); break;
        case UiMode::WIFI_CONNECT: handleWifiConnect(k); break;
        case UiMode::SLIDER:       handleSlider(k); break;
        case UiMode::AUDIO:        handleAudio(k); break;
        case UiMode::SYSTEM_INFO:  handleSimpleBack(k); break;
        case UiMode::UPDATE:       handleUpdate(k); break;
        case UiMode::TEXT_INPUT:   handleTextInput(k); break;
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
    hal::lcdSetBacklight(settings.brightness);
    applyAudioSettings();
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

// Settings changes from a paired web browser (web_config.h). Applied here,
// in the UI task that owns the settings, with the same rules as the keys.
static void leaveStaleNetworkScreens()
{
    while (g_ui.mode == UiMode::NETWORK_EDIT ||
           (g_ui.mode == UiMode::TEXT_INPUT && g_ui.input.target == InputTarget::PROFILE_FIELD))
        navigateBack(UiMode::NETWORKS);
    if (g_ui.networkIndex >= settings.profileCount)
        g_ui.networkIndex = settings.profileCount ? settings.profileCount - 1 : 0;
}

static void serviceWebCommands()
{
    WebCmd cmd;
    if (!webCmdTake(cmd)) return;

    WebResult res;
    res.seq = cmd.seq;
    res.index = cmd.index;
    const char* err = nullptr;
    const bool txBusy = txVoiceActive();
    const int n = settings.profileCount;

    switch (cmd.op) {
        case WebOp::SAVE_PROFILE: {
            if (cmd.index >= n) { err = "No such network"; break; }
            if (cmd.index == settings.activeProfileIndex && txBusy) { err = "Release PTT first"; break; }
            if (cmd.index < 0) {
                if (!addProfile()) { err = "Maximum number of networks"; break; }
                res.index = settings.profileCount - 1;
            }
            DmrProfile& p = settings.profiles[res.index];
            if (cmd.keepPassword) memcpy(cmd.profile.password, p.password, sizeof(p.password));
            p = cmd.profile;
            settingsSave();
            if (res.index == settings.activeProfileIndex) applyActiveProfile();
            noticePost("Network saved from web");
            break;
        }
        case WebOp::DELETE_PROFILE: {
            if (cmd.index < 0 || cmd.index >= n) { err = "No such network"; break; }
            if (n <= 1) { err = "Keep at least one network"; break; }
            const bool wasActive = cmd.index == settings.activeProfileIndex;
            if (wasActive && txBusy) { err = "Release PTT first"; break; }
            deleteProfileAt(cmd.index);
            if (wasActive) applyActiveProfile();
            noticePost("Network deleted from web");
            break;
        }
        case WebOp::ACTIVATE_PROFILE: {
            if (cmd.index < 0 || cmd.index >= n) { err = "No such network"; break; }
            if (!profileReady(cmd.index)) { err = "Fill in host, DMR ID, password"; break; }
            if (txBusy) { err = "Release PTT first"; break; }
            if (cmd.index != settings.activeProfileIndex) {
                settings.activeProfileIndex = cmd.index;
                settingsSave();
                applyActiveProfile();
            }
            noticePost("Network selected from web");
            break;
        }
    }
    memset(cmd.profile.password, 0, sizeof(cmd.profile.password));

    res.ok = err == nullptr;
    if (err) snprintf(res.error, sizeof(res.error), "%s", err);
    else leaveStaleNetworkScreens();
    webCmdDone(res);
}

// When to check GitHub and when to install (ota_update.h does the work).
static void serviceOta(uint32_t nowMs)
{
    static uint32_t wifiUpSinceMs = 0;
    if (rxTrafficActive() || txVoiceActive() || txVoiceMicTestPhase() != MIC_TEST_IDLE)
        g_ui.lastActivityMs = nowMs;

    if (!wifiConnected()) {
        wifiUpSinceMs = 0;
        g_ui.otaCountdownUntilMs = 0;
        return;
    }
    if (!wifiUpSinceMs) wifiUpSinceMs = nowMs ? nowMs : 1;
    if (settings.otaMode == OTA_MODE_OFF) {
        g_ui.otaCountdownUntilMs = 0;
        return;
    }

    const OtaStatus st = otaStatus();
    // First check a minute after Wi-Fi comes up, then every 12 hours
    // (every hour while GitHub could not be reached).
    const uint32_t interval = st.state == OtaState::FAILED && !st.latest[0]
                                  ? 3600UL * 1000 : OTA_CHECK_INTERVAL_MS;
    const bool due = !st.checked ? elapsedMs(nowMs, wifiUpSinceMs) >= OTA_FIRST_CHECK_MS
                                 : elapsedMs(nowMs, st.lastCheckMs) >= interval;
    if (due && !otaBusy() && !g_ui.otaCountdownUntilMs) {
        otaRequestCheck();
        return;
    }

    if (st.state != OtaState::AVAILABLE) {
        g_ui.otaCountdownUntilMs = 0;
        return;
    }
    const bool autoInstall = settings.otaMode == OTA_MODE_AUTO && !otaTagFailedBefore(st.latest) &&
                             strcmp(g_ui.otaSkipTag, st.latest) != 0;
    if (!autoInstall) {
        if (strcmp(g_ui.otaNotifiedTag, st.latest) != 0) {
            snprintf(g_ui.otaNotifiedTag, sizeof(g_ui.otaNotifiedTag), "%s", st.latest);
            char msg[56];
            snprintf(msg, sizeof(msg), "Update %s available: Settings > Firmware update", st.latest);
            noticePost(msg, 6000);
        }
        return;
    }

    // Automatic install: only after a minute without calls, PTT or keys,
    // and after a countdown that any activity or ESC interrupts.
    if (!g_ui.otaCountdownUntilMs) {
        const bool idle = elapsedMs(nowMs, g_ui.lastActivityMs) >= OTA_IDLE_BEFORE_INSTALL_MS &&
                          g_ui.mode != UiMode::TEXT_INPUT;
        if (idle) {
            g_ui.otaCountdownUntilMs = (nowMs + OTA_COUNTDOWN_MS) | 1;
            Serial.printf("[OTA] installing %s in %lu s unless cancelled\n", st.latest,
                          (unsigned long)(OTA_COUNTDOWN_MS / 1000));
        }
        return;
    }
    const uint32_t startMs = g_ui.otaCountdownUntilMs - OTA_COUNTDOWN_MS;
    if ((int32_t)(g_ui.lastActivityMs - startMs) > 0) {
        g_ui.otaCountdownUntilMs = 0;   // someone is using the radio: wait again
        return;
    }
    if ((int32_t)(nowMs - g_ui.otaCountdownUntilMs) >= 0) {
        g_ui.otaCountdownUntilMs = 0;
        otaRequestInstall();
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
        g_ui.lastActivityMs = millis();
    }

    const bool wifiUiBusy = g_ui.mode == UiMode::WIFI_SCAN ||
                            g_ui.mode == UiMode::WIFI_CONNECT ||
                            (g_ui.mode == UiMode::TEXT_INPUT &&
                             g_ui.input.target == InputTarget::WIFI_PASSWORD);
    wifiMgrService(nowMs, !wifiUiBusy);
    serviceWifiConnect();
    serviceWebCommands();
    serviceOta(nowMs);
    callInfoExpire(nowMs);

    // Render at most 20 fps; unchanged bands are not pushed at all.
    if (anyKey || nowMs - lastFrameMs >= FRAME_INTERVAL_MS) {
        lastFrameMs = nowMs;
        renderCurrentScreen();
        ui::gfxPresent();
    }
}
