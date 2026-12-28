#include "settings.h"
#include "time_util.h"

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

Settings settings;

namespace {

constexpr const char* NVS_NAMESPACE = "dmrrx";
constexpr uint32_t SAVE_DEBOUNCE_MS = 1500;

bool s_dirty = false;
uint32_t s_dirtySinceMs = 0;

void makePresetProfiles()
{
    for (DmrProfile& p : settings.profiles) p = DmrProfile();
    settings.profileCount = 2;

    DmrProfile& bm = settings.profiles[0];
    snprintf(bm.name, sizeof(bm.name), "BrandMeister");
    snprintf(bm.host, sizeof(bm.host), "2222.master.brandmeister.network");
    bm.port = DMR_DEFAULT_PORT;
    bm.enabled = true;

    DmrProfile& ht = settings.profiles[1];
    snprintf(ht.name, sizeof(ht.name), "HamThings");
    snprintf(ht.host, sizeof(ht.host), "2221.master.hamthings.it");
    ht.port = DMR_DEFAULT_PORT;
    ht.enabled = true;

    settings.activeProfileIndex = 0;
    // Starter favorites; names come from the built in TG directory.
    static const uint32_t STARTER[] = {222, 91, 92, 22221};
    settings.favoriteTGCount = 0;
    for (uint32_t tg : STARTER) {
        settings.favoriteNames[settings.favoriteTGCount][0] = 0;
        settings.favoriteTGs[settings.favoriteTGCount++] = tg;
    }
    settings.activeTGIndex = 0;
    settings.activeTG = 222;
}

void terminateStrings()
{
    // NVS blobs come from flash: never trust them to be NUL terminated.
    settings.wifi.ssid[sizeof(settings.wifi.ssid) - 1] = 0;
    settings.wifi.password[sizeof(settings.wifi.password) - 1] = 0;
    for (DmrProfile& p : settings.profiles) {
        p.name[sizeof(p.name) - 1] = 0;
        p.host[sizeof(p.host) - 1] = 0;
        p.password[sizeof(p.password) - 1] = 0;
        if (p.port == 0) p.port = DMR_DEFAULT_PORT;
    }
    for (auto& n : settings.favoriteNames) n[sizeof(n) - 1] = 0;
}

} // namespace

void settingsSave()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.putUChar("pcount", settings.profileCount);
    prefs.putUChar("pactive", settings.activeProfileIndex);
    prefs.putBytes("profiles", settings.profiles, sizeof(settings.profiles));
    prefs.putUChar("tgcount", settings.favoriteTGCount);
    prefs.putUChar("tgactive", settings.activeTGIndex);
    prefs.putUInt("currenttg", settings.activeTG);
    prefs.putBytes("tgs", settings.favoriteTGs, sizeof(settings.favoriteTGs));
    prefs.putBytes("wifi", &settings.wifi, sizeof(settings.wifi));
    prefs.putUChar("volume", settings.speakerVolume);
    prefs.putUChar("volboost", settings.volumeBoost);
    prefs.putUInt("privid", settings.privateId);
    prefs.putBool("lcdflip", settings.lcdFlip);
    prefs.putUChar("bright", settings.brightness);
    prefs.putChar("micgain", settings.micGainDb);
    prefs.putBool("agcon", settings.agcEnabled);
    prefs.putUChar("agclvl", settings.agcLevel);
    prefs.putUChar("agcmax", settings.agcMaxBoostDb);
    prefs.putUChar("otamode", settings.otaMode);
    prefs.putBytes("tgnames", settings.favoriteNames, sizeof(settings.favoriteNames));
    prefs.end();
    s_dirty = false;
}

void settingsMarkDirty()
{
    if (!s_dirty) s_dirtySinceMs = millis();
    s_dirty = true;
}

void settingsService(uint32_t nowMs)
{
    if (s_dirty && elapsedMs(nowMs, s_dirtySinceMs) >= SAVE_DEBOUNCE_MS)
        settingsSave();
}

void settingsLoad()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);
    const bool initialized = prefs.getBool("init", false);
    prefs.end();

    if (!initialized) {
        makePresetProfiles();
        prefs.begin(NVS_NAMESPACE, false);
        prefs.putBool("init", true);
        prefs.end();
        settingsSave();
        return;
    }

    prefs.begin(NVS_NAMESPACE, true);
    settings.profileCount = prefs.getUChar("pcount", 0);
    settings.activeProfileIndex = prefs.getUChar("pactive", 0);
    prefs.getBytes("profiles", settings.profiles, sizeof(settings.profiles));
    settings.favoriteTGCount = prefs.getUChar("tgcount", 0);
    settings.activeTGIndex = prefs.getUChar("tgactive", 0);
    const uint32_t persistedCurrentTG = prefs.getUInt("currenttg", 0);
    prefs.getBytes("tgs", settings.favoriteTGs, sizeof(settings.favoriteTGs));
    prefs.getBytes("wifi", &settings.wifi, sizeof(settings.wifi));
    settings.speakerVolume = prefs.getUChar("volume", 170);
    settings.volumeBoost = prefs.getUChar("volboost", 0);
    if (settings.volumeBoost > VOLUME_MAX_PERCENT - 100) settings.volumeBoost = VOLUME_MAX_PERCENT - 100;
    if (settings.volumeBoost) settings.speakerVolume = 255;
    settings.privateId = prefs.getUInt("privid", 0);
    settings.lcdFlip = prefs.getBool("lcdflip", false);
    settings.brightness = prefs.getUChar("bright", 200);
    settings.micGainDb = prefs.getChar("micgain", 2);
    settings.agcEnabled = prefs.getBool("agcon", true);
    settings.agcLevel = prefs.getUChar("agclvl", 1);
    settings.agcMaxBoostDb = prefs.getUChar("agcmax", 12);
    settings.otaMode = prefs.getUChar("otamode", 2);
    if (settings.otaMode > 2) settings.otaMode = 2;
    if (settings.micGainDb < -6 || settings.micGainDb > 12) settings.micGainDb = 2;
    if (settings.agcLevel > 2) settings.agcLevel = 1;
    if (settings.agcMaxBoostDb != 6 && settings.agcMaxBoostDb != 12 && settings.agcMaxBoostDb != 18)
        settings.agcMaxBoostDb = 12;
    prefs.getBytes("tgnames", settings.favoriteNames, sizeof(settings.favoriteNames));
    prefs.end();

    terminateStrings();

    bool repair = false;

    if (settings.profileCount == 0 || settings.profileCount > MAX_PROFILES) {
        makePresetProfiles();
        repair = true;
    }
    normalizeActiveProfile();

    if (settings.favoriteTGCount == 0 || settings.favoriteTGCount > MAX_FAVORITE_TGS) {
        settings.favoriteTGCount = 1;
        settings.favoriteTGs[0] = 222;
        settings.activeTGIndex = 0;
        repair = true;
    }
    if (settings.activeTGIndex >= settings.favoriteTGCount)
        settings.activeTGIndex = 0;

    if (!dmrIdValid(settings.privateId))
        settings.privateId = 0;

    // currenttg was added in v1.0.3. For old NVS data, migrate from the
    // previously selected favorite TG once, then persist the explicit value.
    if (dmrIdValid(persistedCurrentTG)) {
        settings.activeTG = persistedCurrentTG;
    } else {
        settings.activeTG = settings.favoriteTGs[settings.activeTGIndex];
        repair = true;
    }

    if (repair) settingsSave();
}

// ------------------------------------------------------------
// Profiles
// ------------------------------------------------------------

bool profileReady(uint8_t index)
{
    if (index >= settings.profileCount) return false;
    const DmrProfile& p = settings.profiles[index];
    return p.enabled && p.host[0] && p.radioId > 0 && p.password[0];
}

bool activeProfileReady()
{
    return profileReady(settings.activeProfileIndex);
}

int firstReadyProfile()
{
    for (uint8_t i = 0; i < settings.profileCount; ++i)
        if (profileReady(i)) return i;
    return -1;
}

uint8_t readyProfileCount()
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < settings.profileCount; ++i)
        if (profileReady(i)) ++n;
    return n;
}

void normalizeActiveProfile()
{
    if (settings.profileCount == 0) {
        settings.activeProfileIndex = 0;
        return;
    }
    if (profileReady(settings.activeProfileIndex))
        return;

    const int ready = firstReadyProfile();
    if (ready >= 0) {
        settings.activeProfileIndex = (uint8_t)ready;
        return;
    }
    if (settings.activeProfileIndex >= settings.profileCount)
        settings.activeProfileIndex = 0;
}

bool addProfile()
{
    if (settings.profileCount >= MAX_PROFILES) return false;
    const uint8_t i = settings.profileCount++;
    DmrProfile& p = settings.profiles[i];
    p = DmrProfile();
    snprintf(p.name, sizeof(p.name), "Profile %u", (unsigned)(i + 1));
    p.port = DMR_DEFAULT_PORT;
    p.enabled = true;
    settingsSave();
    return true;
}

void deleteProfileAt(uint8_t index)
{
    if (settings.profileCount <= 1 || index >= settings.profileCount) return;

    const uint8_t oldActive = settings.activeProfileIndex;

    for (uint8_t i = index; i + 1 < settings.profileCount; ++i)
        settings.profiles[i] = settings.profiles[i + 1];

    settings.profiles[settings.profileCount - 1] = DmrProfile();
    settings.profileCount--;

    if (oldActive == index) {
        // Deleted the active profile: choose another complete one if possible.
        settings.activeProfileIndex = 0;
        normalizeActiveProfile();
    } else if (oldActive > index) {
        // Same logical profile shifted one position left.
        settings.activeProfileIndex = oldActive - 1;
    }

    if (settings.activeProfileIndex >= settings.profileCount)
        settings.activeProfileIndex = 0;

    settingsSave();
}

static const DmrProfile* activeProfile()
{
    if (settings.activeProfileIndex >= settings.profileCount) return nullptr;
    return &settings.profiles[settings.activeProfileIndex];
}

const char* profileName()
{
    const DmrProfile* p = activeProfile();
    return p ? p->name : "No profile";
}

const char* profileHost()
{
    const DmrProfile* p = activeProfile();
    return p ? p->host : "";
}

uint16_t profilePort()
{
    const DmrProfile* p = activeProfile();
    return (p && p->port) ? p->port : DMR_DEFAULT_PORT;
}

uint32_t profileRadioId()
{
    const DmrProfile* p = activeProfile();
    return p ? p->radioId : 0;
}

const char* profilePassword()
{
    const DmrProfile* p = activeProfile();
    return p ? p->password : "";
}

// ------------------------------------------------------------
// Favorite talkgroups
// ------------------------------------------------------------

bool favoriteAdd(uint32_t tg, const char* name)
{
    if (!dmrIdValid(tg) || settings.favoriteTGCount >= MAX_FAVORITE_TGS || favoriteFind(tg) >= 0)
        return false;
    const uint8_t i = settings.favoriteTGCount++;
    settings.favoriteTGs[i] = tg;
    snprintf(settings.favoriteNames[i], sizeof(settings.favoriteNames[i]), "%s", name ? name : "");
    settingsSave();
    return true;
}

void favoriteSet(uint8_t index, uint32_t tg)
{
    if (index >= settings.favoriteTGCount || !dmrIdValid(tg)) return;
    settings.favoriteTGs[index] = tg;
    settingsSave();
}

void favoriteRename(uint8_t index, const char* name)
{
    if (index >= settings.favoriteTGCount) return;
    snprintf(settings.favoriteNames[index], sizeof(settings.favoriteNames[index]), "%s", name ? name : "");
    settingsSave();
}

void favoriteDelete(uint8_t index)
{
    if (settings.favoriteTGCount <= 1 || index >= settings.favoriteTGCount) return;

    for (uint8_t i = index; i + 1 < settings.favoriteTGCount; ++i) {
        settings.favoriteTGs[i] = settings.favoriteTGs[i + 1];
        memcpy(settings.favoriteNames[i], settings.favoriteNames[i + 1], sizeof(settings.favoriteNames[i]));
    }
    settings.favoriteTGCount--;
    settings.favoriteTGs[settings.favoriteTGCount] = 0;
    settings.favoriteNames[settings.favoriteTGCount][0] = 0;

    if (settings.activeTGIndex > index ||
        settings.activeTGIndex >= settings.favoriteTGCount) {
        if (settings.activeTGIndex > 0) settings.activeTGIndex--;
    }
    settingsSave();
}

int favoriteFind(uint32_t tg)
{
    for (uint8_t i = 0; i < settings.favoriteTGCount; ++i)
        if (settings.favoriteTGs[i] == tg) return i;
    return -1;
}

const char* favoriteName(uint32_t tg)
{
    const int i = favoriteFind(tg);
    return i >= 0 ? settings.favoriteNames[i] : "";
}

uint8_t volumePercent()
{
    if (settings.volumeBoost) return (uint8_t)(100 + settings.volumeBoost);
    return (uint8_t)((settings.speakerVolume * 100 + 127) / 255);
}

void volumeSetPercent(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > VOLUME_MAX_PERCENT) percent = VOLUME_MAX_PERCENT;
    if (percent > 100) {
        settings.speakerVolume = 255;
        settings.volumeBoost = (uint8_t)(percent - 100);
        return;
    }
    settings.volumeBoost = 0;
    settings.speakerVolume = (uint8_t)((percent * 255 + 50) / 100);
}
