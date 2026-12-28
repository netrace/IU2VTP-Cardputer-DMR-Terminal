// Screen renderers. Each one draws the whole screen from current state into
// the framebuffer; ui_gfx pushes only what changed.

#include <WiFi.h>
#include <string.h>

#include "app_config.h"
#include "call_info.h"
#include "net_rewind.h"
#include "ota_update.h"
#include "rtos.h"
#include "rx_audio.h"
#include "settings.h"
#include "tg_directory.h"
#include "tx_voice.h"
#include "ui_gfx.h"
#include "ui_state.h"
#include "web_config.h"
#include "web_server.h"
#include "wifi_mgr.h"

using namespace ui;

namespace {

// ------------------------------------------------------------
// Formatting helpers
// ------------------------------------------------------------

void formatIp(char* out, size_t len, uint32_t ip)
{
    if (!ip) {
        snprintf(out, len, "-");
        return;
    }
    snprintf(out, len, "%u.%u.%u.%u",
             (unsigned)(ip & 0xFF), (unsigned)((ip >> 8) & 0xFF),
             (unsigned)((ip >> 16) & 0xFF), (unsigned)(ip >> 24));
}

void formatDuration(char* out, size_t len, uint32_t ms)
{
    const uint32_t s = ms / 1000;
    snprintf(out, len, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

// "now", "45s", "12m", "3h"
void formatAgo(char* out, size_t len, uint32_t ms)
{
    const uint32_t s = ms / 1000;
    if (s < 5) snprintf(out, len, "now");
    else if (s < 60) snprintf(out, len, "%lus", (unsigned long)s);
    else if (s < 3600) snprintf(out, len, "%lum", (unsigned long)(s / 60));
    else snprintf(out, len, "%luh", (unsigned long)(s / 3600));
}

uint8_t brightnessPercent() { return (uint8_t)((settings.brightness * 100 + 127) / 255); }

void drawBadge(int xRight, int y, const char* label, uint16_t color)
{
    const int w = textWidth(label) + 8;
    gfx().fillRoundRect(xRight - w, y, w, 13, 3, color);
    text(xRight - w + 4, y + 3, label, C_BG);
}

// Name of a private call contact: a known service from the directory
// (e.g. Parrot), else callsign and name from the last heard list.
void privateContactName(uint32_t id, char* out, size_t len)
{
    out[0] = 0;
    if (!id) return;
    const char* service = tgDirectoryName(id);
    if (service[0]) {
        snprintf(out, len, "%s", service);
        return;
    }
    HeardEntry list[LAST_HEARD_MAX];
    const size_t n = lastHeardSnapshot(list, LAST_HEARD_MAX);
    for (size_t i = 0; i < n; ++i) {
        if (list[i].id != id) continue;
        snprintf(out, len, "%s", list[i].callsign[0] ? list[i].callsign : list[i].name);
        return;
    }
}

// Big centered value with a bar, used by the volume popup and the slider.
// Volume bar over 0..200 %: green up to 100 %, orange boost beyond, with a
// tick at 100 % so the boost zone is obvious.
void drawVolumeBar(int x, int y, int w, int h, uint8_t percent)
{
    auto& g = gfx();
    const bool boost = percent > 100;
    drawBar(x, y, w, h, percent, VOLUME_MAX_PERCENT, boost ? C_WARN : C_OK);
    if (boost) {   // the part up to 100 % stays green
        const int fill100 = (int)((uint64_t)(w - 2) * 100 / VOLUME_MAX_PERCENT);
        g.fillRect(x + 1, y + 1, fill100, h - 2, C_OK);
    }
    const int tick = x + 1 + (int)((uint64_t)(w - 2) * 100 / VOLUME_MAX_PERCENT);
    g.fillRect(tick, y - 2, 1, h + 4, C_TEXT);
}

void drawVolumePanel(int y, int h)
{
    auto& g = gfx();
    const int x = 20, w = SCREEN_W - 40;
    const uint8_t pct = volumePercent();
    const uint16_t color = pct > 100 ? C_WARN : C_OK;
    g.fillRoundRect(x - 6, y, w + 12, h, 4, C_PANEL);
    g.drawRoundRect(x - 6, y, w + 12, h, 4, color);
    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", pct);
    text(x, y + 8, pct > 100 ? "Volume BOOST" : "Volume", pct > 100 ? C_WARN : C_DIM);
    textRight(x + w, y + 6, buf, C_TEXT, 2);
    drawVolumeBar(x, y + h - 18, w, 11, pct);
}

// ------------------------------------------------------------
// MAIN (RX / PTT)
// ------------------------------------------------------------

void renderMain()
{
    const uint32_t now = millis();
    const NetStatus ns = netStatus();
    const TxVoiceStatus tx = txVoiceStatus();
    CallInfo ci;
    const bool haveCi = callInfoSnapshot(ci, pdMS_TO_TICKS(5));
    const bool wifiUp = wifiConnected();
    const bool ready = netSessionReady(ns);
    const bool profileOk = activeProfileReady();
    const bool rxActive = haveCi && ci.active;

    drawScreenBase(APP_HEADER_TITLE);
    auto& g = gfx();

    // --- status band: network + state ------------------------------------
    char state[20];
    uint16_t band;
    if (tx.active) {
        char d[8];
        formatDuration(d, sizeof(d), now - tx.startedMs);
        snprintf(state, sizeof(state), "TX %s", d);
        band = C_TX_BAND;
    } else if (rxActive) {
        char d[8];
        formatDuration(d, sizeof(d), now - ci.startMs);
        snprintf(state, sizeof(state), "RX %s", d);
        band = C_RX_BAND;
    } else if (!profileOk) {
        snprintf(state, sizeof(state), "NO NETWORK");
        band = C_FAIL_BAND;
    } else if (!wifiUp) {
        snprintf(state, sizeof(state), "NO WI-FI");
        band = C_FAIL_BAND;
    } else {
        snprintf(state, sizeof(state), "%s", netStateLabel(ns.state));
        band = ready ? C_IDLE_BAND : C_BUSY_BAND;
    }
    g.fillRect(0, CONTENT_Y, SCREEN_W, 18, band);
    textFit(5, CONTENT_Y + 5, SCREEN_W - textWidth(state) - 16, profileName(), C_TEXT);
    textRight(SCREEN_W - 5, CONTENT_Y + 5, state, C_TEXT);

    // --- PTT destination: talkgroup in GROUP mode, contact in PRIVATE ---
    const bool privMode = g_ui.txMode == TxCallMode::PRIVATE;
    char line[48];
    char destName[48] = "";
    if (privMode) {
        if (settings.privateId) snprintf(line, sizeof(line), "%lu", (unsigned long)settings.privateId);
        else snprintf(line, sizeof(line), "ID ?");
        privateContactName(settings.privateId, destName, sizeof(destName));
    } else {
        snprintf(line, sizeof(line), "TG %lu", (unsigned long)settings.activeTG);
        snprintf(destName, sizeof(destName), "%s", tgDisplayName(settings.activeTG));
    }
    text(5, 36, line, privMode ? C_SELECT_TEXT : C_ACCENT, 2);
    int x = 5 + textWidth(line, 2) + 6;

    const char* badge = privMode ? "PRIVATE" : "GROUP";
    const int badgeX = SCREEN_W - 4 - textWidth(badge) - 8;
    drawBadge(SCREEN_W - 4, 37, badge, privMode ? C_SELECT_TEXT : C_OK);

    // Favorite marker (talkgroups only), then the name.
    if (!privMode && favoriteFind(settings.activeTG) >= 0) {
        text(x, 37, "*", C_SELECT_TEXT);
        x += 8;
    }
    textFit(x, 41, badgeX - x - 4, destName, C_DIM);

    // --- who is talking ---------------------------------------------------
    char l1[56] = "", l2[56] = "", l3[56] = "";
    uint16_t c1 = C_TEXT, c3 = C_DIM;
    const char* primary = line;
    uint16_t primaryColor = C_TEXT;

    if (tx.active) {
        primary = "TRANSMITTING";
        primaryColor = C_ERR;
        if (g_ui.txMode == TxCallMode::PRIVATE)
            snprintf(l1, sizeof(l1), "To private ID %lu", (unsigned long)settings.privateId);
        else
            snprintf(l1, sizeof(l1), "To TG %lu", (unsigned long)settings.activeTG);
        snprintf(l2, sizeof(l2), "From %lu", (unsigned long)profileRadioId());
    } else if (rxActive && ci.source) {
        if (ci.callsign[0]) primary = ci.callsign;
        else snprintf(line, sizeof(line), "%lu", (unsigned long)ci.source);
        snprintf(l1, sizeof(l1), "%s", ci.name[0] ? ci.name : "");
        snprintf(l2, sizeof(l2), "%s", ci.location);
        if (ci.privateCall)
            snprintf(l3, sizeof(l3), "ID %lu  PRIVATE CALL", (unsigned long)ci.source);
        else if (privMode)   // the TG is hidden in PRIVATE mode: say where audio comes from
            snprintf(l3, sizeof(l3), "ID %lu  on TG %lu", (unsigned long)ci.source,
                     (unsigned long)ci.destination);
        else
            snprintf(l3, sizeof(l3), "ID %lu", (unsigned long)ci.source);
        if (ci.privateCall) c3 = C_WARN;
    } else if (rxActive) {
        primary = "Receiving...";
    } else if (!profileOk) {
        primary = "Choose a network";
        primaryColor = C_WARN;
        snprintf(l1, sizeof(l1), "Press N");
    } else if (!wifiUp) {
        primary = "Wi-Fi...";
        primaryColor = C_WARN;
    } else if (!ready) {
        primary = ns.state == NetState::WAIT_SUB_ACK ? "Switching TG..." : "Connecting...";
        primaryColor = C_DIM;
        if (ns.error[0]) {
            snprintf(l1, sizeof(l1), "%s", ns.error);
            c1 = C_WARN;
        }
    } else {
        primary = "Listening";
        primaryColor = C_DIM;
        // Show the last station heard, with its name.
        HeardEntry last;
        if (lastHeardSnapshot(&last, 1)) {
            char ago[8];
            formatAgo(ago, sizeof(ago), now - last.lastMs);
            snprintf(l1, sizeof(l1), "Last: %s  %s ago",
                     last.callsign[0] ? last.callsign : "?", ago);
            c1 = C_DIM;
            snprintf(l2, sizeof(l2), "%s", last.name);
            snprintf(l3, sizeof(l3), "%s", last.location);
        } else if (ns.error[0]) {
            snprintf(l1, sizeof(l1), "%s", ns.error);
            c1 = C_WARN;
        }
    }

    textFit(5, 56, SCREEN_W - 10, primary, primaryColor, 2);
    textFit(5, 75, SCREEN_W - 10, l1, c1);
    textFit(5, 86, SCREEN_W - 10, l2, C_DIM);

    if (tx.active) {
        text(5, 99, "MIC", C_DIM);
        drawBar(26, 98, SCREEN_W - 32, 9, tx.micPeak, 32767,
                tx.micPeak > 30000 ? C_ERR : C_OK);
    } else {
        textFit(5, 97, SCREEN_W - 10, l3, c3);
    }

    drawFooter("N=network  T=talkgroup  F=fav  H=heard",
               "-/= volume  M=menu  G0=PTT  C=grp/priv");

    // Quick volume popup over the content.
    if ((int32_t)(g_ui.volumeOverlayUntilMs - now) > 0)
        drawVolumePanel(56, 44);
}

// ------------------------------------------------------------
// Settings menu
// ------------------------------------------------------------

void menuRow(int i, ListRow& r)
{
    switch (i) {
        case MI_NETWORKS:
            snprintf(r.left, sizeof(r.left), "Networks");
            snprintf(r.right, sizeof(r.right), "%s", profileName());
            break;
        case MI_TALKGROUPS:
            snprintf(r.left, sizeof(r.left), "Talkgroups");
            snprintf(r.right, sizeof(r.right), "TG %lu", (unsigned long)settings.activeTG);
            break;
        case MI_LAST_HEARD:
            snprintf(r.left, sizeof(r.left), "Last heard");
            break;
        case MI_AUDIO:
            snprintf(r.left, sizeof(r.left), "Audio");
            snprintf(r.right, sizeof(r.right), "vol < %u%% >", volumePercent());
            break;
        case MI_PRIVATE_ID:
            snprintf(r.left, sizeof(r.left), "Private call ID");
            if (settings.privateId) snprintf(r.right, sizeof(r.right), "%lu", (unsigned long)settings.privateId);
            else snprintf(r.right, sizeof(r.right), "not set");
            break;
        case MI_WIFI:
            snprintf(r.left, sizeof(r.left), "Wi-Fi");
            snprintf(r.right, sizeof(r.right), "%s", wifiConnected() ? "online" : "offline");
            break;
        case MI_BRIGHTNESS:
            snprintf(r.left, sizeof(r.left), "Brightness");
            snprintf(r.right, sizeof(r.right), "< %u%% >", brightnessPercent());
            break;
        case MI_ROTATE:
            snprintf(r.left, sizeof(r.left), "Rotate display");
            snprintf(r.right, sizeof(r.right), "%s", settings.lcdFlip ? "180" : "0");
            break;
        case MI_UPDATE: {
            static const char* const MODES[3] = {"off", "notify", "auto"};
            const OtaStatus st = otaStatus();
            snprintf(r.left, sizeof(r.left), "Firmware update");
            if (st.state == OtaState::AVAILABLE) {
                snprintf(r.right, sizeof(r.right), "%.10s new!", st.latest);
                r.color = C_WARN;
            } else {
                snprintf(r.right, sizeof(r.right), "%s", MODES[settings.otaMode % 3]);
            }
            break;
        }
        case MI_INFO:
            snprintf(r.left, sizeof(r.left), "System info");
            snprintf(r.right, sizeof(r.right), "v%s", APP_VERSION);
            break;
    }
}

void audioRow(int i, ListRow& r)
{
    static const char* const LEVELS[3] = {"Low", "Medium", "High"};
    switch (i) {
        case AI_VOLUME:
            snprintf(r.left, sizeof(r.left), "Volume");
            snprintf(r.right, sizeof(r.right), "< %u%% >", volumePercent());
            break;
        case AI_MIC_GAIN:
            snprintf(r.left, sizeof(r.left), "Mic gain");
            snprintf(r.right, sizeof(r.right), "< %+d dB >", settings.micGainDb);
            break;
        case AI_AGC:
            snprintf(r.left, sizeof(r.left), "RX auto level (AGC)");
            snprintf(r.right, sizeof(r.right), "< %s >", settings.agcEnabled ? "On" : "Off");
            break;
        case AI_AGC_LEVEL:
            snprintf(r.left, sizeof(r.left), "AGC loudness");
            snprintf(r.right, sizeof(r.right), "< %s >", LEVELS[settings.agcLevel <= 2 ? settings.agcLevel : 1]);
            if (!settings.agcEnabled) r.color = C_FAINT;
            break;
        case AI_AGC_MAX:
            snprintf(r.left, sizeof(r.left), "AGC max boost");
            snprintf(r.right, sizeof(r.right), "< +%u dB >", settings.agcMaxBoostDb);
            if (!settings.agcEnabled) r.color = C_FAINT;
            break;
        case AI_MIC_TEST:
            snprintf(r.left, sizeof(r.left), "Mic test: hear yourself");
            snprintf(r.right, sizeof(r.right), "ENTER");
            r.color = C_ACCENT;
            break;
    }
}

void renderAudio()
{
    drawScreenChrome("Audio", "UP/DN=move  L/R or -/= : adjust",
                     "ENTER=open/test  ESC=back (auto saved)");
    drawList(AI_COUNT, g_ui.audioIndex, audioRow);

    const MicTestPhase phase = txVoiceMicTestPhase();
    if (phase == MIC_TEST_IDLE) return;

    // Microphone test panel over the list.
    auto& g = gfx();
    const int x = 14, y = 30, w = SCREEN_W - 28, h = 66;
    g.fillRoundRect(x, y, w, h, 4, C_PANEL);
    const uint32_t ms = txVoiceMicTestPhaseMs();
    char buf[40];
    if (phase == MIC_TEST_RECORDING) {
        g.drawRoundRect(x, y, w, h, 4, C_ERR);
        const uint32_t left = ms < 3000 ? (3000 - ms + 999) / 1000 : 0;
        snprintf(buf, sizeof(buf), "Recording... speak now  %lus", (unsigned long)left);
        text(x + 8, y + 8, buf, C_TEXT);
        const uint32_t peak = txVoiceMicPeak();
        text(x + 8, y + 26, "Level", C_DIM);
        drawBar(x + 44, y + 25, w - 52, 10, peak, 32767,
                peak > 30000 ? C_ERR : peak > 8000 ? C_OK : C_WARN);
        text(x + 8, y + 46, peak > 30000 ? "Too loud: lower mic gain" :
                            peak < 3000 ? "Quiet: speak up or raise gain" : "Good level", C_DIM);
    } else {
        g.drawRoundRect(x, y, w, h, 4, C_OK);
        text(x + 8, y + 8, "As others hear you...", C_TEXT);
        drawBar(x + 8, y + 26, w - 16, 10, ms > 3000 ? 3000 : ms, 3000, C_OK);
        snprintf(buf, sizeof(buf), "Mic %+d dB  AGC %s", settings.micGainDb,
                 settings.agcEnabled ? "on" : "off");
        text(x + 8, y + 46, buf, C_DIM);
    }
}

void renderMenu()
{
    drawScreenChrome("Settings", "UP/DN=move  ENTER=open  L/R=adjust", "ESC=back");
    drawList(MI_COUNT, g_ui.menuIndex, menuRow);
}

// ------------------------------------------------------------
// Networks
// ------------------------------------------------------------

void networkRow(int i, ListRow& r)
{
    const DmrProfile& p = settings.profiles[i];
    const bool active = i == settings.activeProfileIndex;
    const bool ready = profileReady(i);
    snprintf(r.left, sizeof(r.left), "%c %s", active ? '>' : ' ', p.name);
    snprintf(r.right, sizeof(r.right), "%s", ready ? (active ? "IN USE" : "") : "SET UP");
    r.color = active ? C_OK : ready ? C_TEXT : C_WARN;
}

void renderNetworks()
{
    drawScreenChrome(g_ui.setupFlow ? "2/3  Choose a network" : "Networks",
                     "ENTER=use  E=edit  A=add  D=delete",
                     "ESC=back");
    drawList(settings.profileCount, g_ui.networkIndex, networkRow);
}

void networkFieldRow(int i, ListRow& r)
{
    const DmrProfile& p = settings.profiles[g_ui.editProfile];
    switch (i) {
        case PF_NAME:
            snprintf(r.left, sizeof(r.left), "Name");
            snprintf(r.right, sizeof(r.right), "%.15s", p.name);
            break;
        case PF_HOST:
            snprintf(r.left, sizeof(r.left), "Host  %s", p.host[0] ? p.host : "(missing)");
            if (!p.host[0]) r.color = C_WARN;
            break;
        case PF_PORT:
            snprintf(r.left, sizeof(r.left), "Port");
            snprintf(r.right, sizeof(r.right), "%u", p.port);
            break;
        case PF_RADIO_ID:
            snprintf(r.left, sizeof(r.left), "Your DMR ID");
            if (p.radioId) snprintf(r.right, sizeof(r.right), "%lu", (unsigned long)p.radioId);
            else {
                snprintf(r.right, sizeof(r.right), "missing");
                r.color = C_WARN;
            }
            break;
        case PF_PASSWORD:
            snprintf(r.left, sizeof(r.left), "Password");
            snprintf(r.right, sizeof(r.right), "%s", p.password[0] ? "********" : "missing");
            if (!p.password[0]) r.color = C_WARN;
            break;
        case PF_SAVE:
            snprintf(r.left, sizeof(r.left), "Save and connect");
            r.color = profileReady(g_ui.editProfile) ? C_OK : C_FAINT;
            break;
    }
}

void renderNetworkEditor()
{
    const DmrProfile& p = settings.profiles[g_ui.editProfile];
    drawScreenChrome(p.name[0] ? p.name : "Network", "UP/DN=field  ENTER=edit", "ESC=back");
    drawList(PF_COUNT, g_ui.editField, networkFieldRow);
}

// ------------------------------------------------------------
// Talkgroups
// ------------------------------------------------------------

void talkgroupRow(int i, ListRow& r)
{
    if (i == 0) {
        snprintf(r.left, sizeof(r.left), "+ Enter TG number");
        r.color = C_ACCENT;
        return;
    }
    if (i == 1) {
        snprintf(r.left, sizeof(r.left), "+ Search directory");
        snprintf(r.right, sizeof(r.right), "%u TGs", tgDirectoryCount());
        r.color = C_ACCENT;
        return;
    }
    const uint32_t tg = settings.favoriteTGs[i - 2];
    const char* name = tgDisplayName(tg);
    const bool current = tg == settings.activeTG;
    snprintf(r.left, sizeof(r.left), "%c TG %-8lu %s", current ? '>' : '*', (unsigned long)tg, name);
    if (current) {
        snprintf(r.right, sizeof(r.right), "NOW");
        r.color = C_OK;
    }
}

void renderTalkgroups()
{
    drawScreenChrome(g_ui.setupFlow ? "3/3  Choose a talkgroup" : "Talkgroups",
                     "ENTER=tune  A=add  R=rename",
                     "E=edit number  D=delete  ESC=back");
    drawList(settings.favoriteTGCount + 2, g_ui.tgIndex, talkgroupRow);
}

// ------------------------------------------------------------
// Talkgroup directory with live search
// ------------------------------------------------------------

void directoryRow(int i, ListRow& r)
{
    const uint16_t entry = g_ui.dirResults[i];
    const uint32_t tg = tgDirectoryId(entry);
    const bool fav = favoriteFind(tg) >= 0;
    snprintf(r.left, sizeof(r.left), "%c %-7lu %s", fav ? '*' : ' ', (unsigned long)tg,
             tgDirectoryNameAt(entry));
    if (tgDirectoryIsPrivateAt(entry)) {
        snprintf(r.right, sizeof(r.right), "PRIV");
        r.color = C_WARN;
    } else if (tg == settings.activeTG) {
        snprintf(r.right, sizeof(r.right), "NOW");
        r.color = C_OK;
    }
}

void renderDirectory()
{
    drawScreenChrome("TG directory", "Type to search  ENTER=tune  TAB=fav",
                     "UP/DN=move  L/R=page  ESC=back");
    auto& g = gfx();

    // Search box.
    const int boxY = CONTENT_Y + 2;
    g.drawRoundRect(3, boxY, SCREEN_W - 6, 14, 3, C_ACCENT);
    char found[16];
    snprintf(found, sizeof(found), "%u found", g_ui.dirCount);
    const int foundW = textWidth(found);
    if (g_ui.dirQuery[0]) textFit(8, boxY + 3, SCREEN_W - foundW - 24, g_ui.dirQuery, C_TEXT);
    else text(8, boxY + 3, "name or number...", C_FAINT);
    if ((millis() / 500) % 2 == 0) {
        const int cx = 8 + (int)strlen(g_ui.dirQuery) * CHAR_W;
        if (cx < SCREEN_W - foundW - 16) g.fillRect(cx, boxY + 2, 2, 10, C_TEXT);
    }
    textRight(SCREEN_W - 8, boxY + 3, found, C_DIM);

    if (!g_ui.dirCount) {
        text(8, boxY + 30, "No talkgroup matches", C_WARN);
        return;
    }
    const int listY = boxY + 16;
    drawListAt(listY, (FOOTER_Y - listY) / LIST_ROW_H, g_ui.dirCount, g_ui.dirIndex, directoryRow);
}

// ------------------------------------------------------------
// Last heard (two line rows)
// ------------------------------------------------------------

void renderLastHeard()
{
    drawScreenChrome("Last heard", "UP/DN=scroll  ENTER=private call", "ESC=back");
    auto& g = gfx();

    HeardEntry list[LAST_HEARD_MAX];
    const size_t n = lastHeardSnapshot(list, LAST_HEARD_MAX);
    if (!n) {
        text(8, 50, "Nobody heard yet", C_DIM);
        return;
    }
    if (g_ui.heardIndex >= n) g_ui.heardIndex = (uint8_t)(n - 1);

    constexpr int ROW_H = 32;
    constexpr int ROWS = CONTENT_H / ROW_H;   // 3
    const int first = g_ui.heardIndex >= ROWS ? g_ui.heardIndex - ROWS + 1 : 0;
    const uint32_t now = millis();

    for (int row = 0; row < ROWS && first + row < (int)n; ++row) {
        const HeardEntry& h = list[first + row];
        const int y = LIST_Y + row * ROW_H;
        const bool sel = first + row == g_ui.heardIndex;
        if (sel) g.fillRoundRect(2, y, SCREEN_W - 4, ROW_H - 2, 3, C_SELECT);

        char call[16], right[24], ago[8];
        snprintf(call, sizeof(call), "%s", h.callsign[0] ? h.callsign : "");
        if (!call[0]) snprintf(call, sizeof(call), "%lu", (unsigned long)h.id);
        formatAgo(ago, sizeof(ago), now - h.lastMs);
        if (h.active) snprintf(right, sizeof(right), "TG %lu  LIVE", (unsigned long)h.talkgroup);
        else snprintf(right, sizeof(right), "TG %lu  %s", (unsigned long)h.talkgroup, ago);

        const uint16_t callColor = h.active ? C_OK : sel ? C_SELECT_TEXT : C_TEXT;
        text(7, y + 4, call, callColor);
        const int nameX = 7 + textWidth(call) + 8;
        const int rightW = textWidth(right);
        textFit(nameX, y + 4, SCREEN_W - 12 - rightW - nameX, h.name, sel ? C_TEXT : C_DIM);
        textRight(SCREEN_W - 7, y + 4, right, h.active ? C_OK : C_DIM);

        char second[56];
        if (h.location[0]) snprintf(second, sizeof(second), "%s", h.location);
        else snprintf(second, sizeof(second), "ID %lu", (unsigned long)h.id);
        textFit(7, y + 16, SCREEN_W - 14, second, C_DIM);
    }
}

// ------------------------------------------------------------
// Wi-Fi
// ------------------------------------------------------------

void renderWifiHome()
{
    drawScreenChrome(g_ui.setupFlow ? "1/3  Wi-Fi" : "Wi-Fi",
                     "ENTER=scan networks  R=reconnect",
                     "C=clear saved  ESC=back");
    const bool up = wifiConnected();

    text(6, 22, "Saved network", C_DIM);
    textFit(6, 34, SCREEN_W - 12, wifiConfigured() ? settings.wifi.ssid : "(none)",
            wifiConfigured() ? C_TEXT : C_WARN, 2);

    text(6, 60, "Status", C_DIM);
    char buf[40];
    if (up) {
        char ip[16];
        formatIp(ip, sizeof(ip), wifiLocalIp());
        snprintf(buf, sizeof(buf), "Connected  %d dBm", wifiRssi());
        text(6, 72, buf, C_OK);
        snprintf(buf, sizeof(buf), "IP %s", ip);
        text(6, 84, buf, C_DIM);
    } else {
        text(6, 72, "Not connected", C_WARN);
        if (!wifiConfigured()) text(6, 84, "Press ENTER to choose a network", C_DIM);
    }
}

void wifiRow(int i, ListRow& r)
{
    const WifiScanEntry& e = wifiScanEntry(i);
    snprintf(r.left, sizeof(r.left), "%s %s", e.open ? " " : "*", e.ssid);
    // Security type next to the signal, so unsupported networks (WEP, WPA
    // only, Enterprise) are recognizable before typing a password.
    snprintf(r.right, sizeof(r.right), "%s %d", wifiAuthText(e.auth), e.rssi);
}

void renderWifiScan()
{
    drawScreenChrome("Wi-Fi networks", "UP/DN=move  ENTER=select  *=secured",
                     "R=rescan  ESC=back");
    if (wifiScanRunning()) {
        static const char* const spin[4] = {"|", "/", "-", "\\"};
        char buf[24];
        snprintf(buf, sizeof(buf), "Scanning %s", spin[(millis() / 150) % 4]);
        text(8, 50, buf, C_TEXT, 2);
    } else if (!wifiScanCount()) {
        text(8, 50, "No networks found", C_WARN);
    } else {
        drawList(wifiScanCount(), g_ui.wifiIndex, wifiRow);
    }
}

void renderWifiConnect()
{
    drawScreenChrome("Wi-Fi", "Connecting...", "ESC=cancel");
    text(8, 26, "Connecting to", C_DIM);
    textFit(8, 40, SCREEN_W - 16, settings.wifi.ssid, C_TEXT, 2);
    const uint32_t elapsed = wifiConnectElapsedMs();
    drawBar(8, 72, SCREEN_W - 16, 10, elapsed, WIFI_CONNECT_TIMEOUT_MS, C_ACCENT);
    char buf[24];
    snprintf(buf, sizeof(buf), "%lu s", (unsigned long)(elapsed / 1000));
    text(8, 88, buf, C_DIM);
}

// ------------------------------------------------------------
// Slider / info / text input
// ------------------------------------------------------------

void renderSlider()
{
    const bool vol = g_ui.slider == SliderTarget::VOLUME;
    drawScreenChrome(vol ? "Volume" : "Brightness",
                     "LEFT/RIGHT or -/= : 5%   UP/DN: 1%",
                     "ENTER/ESC=done (saved automatically)");
    const uint8_t pct = vol ? volumePercent() : brightnessPercent();
    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", pct);
    text((SCREEN_W - textWidth(buf, 4)) / 2, 30, buf, vol && pct > 100 ? C_WARN : C_TEXT, 4);
    if (vol) drawVolumeBar(14, 74, SCREEN_W - 28, 16, pct);
    else drawBar(14, 74, SCREEN_W - 28, 16, pct, 100, C_SELECT_TEXT);
    if (vol && pct == 0) text(14, 96, "Muted", C_WARN);
    if (vol && pct > 100) text(14, 96, "Software boost: may distort", C_WARN);
}

const char* otaStateText(const OtaStatus& st)
{
    switch (st.state) {
        case OtaState::IDLE:        return st.checked ? "" : "Not checked yet";
        case OtaState::CHECKING:    return "Checking GitHub...";
        case OtaState::UP_TO_DATE:  return "Up to date";
        case OtaState::AVAILABLE:   return otaTagFailedBefore(st.latest)
                                        ? "Failed to start before: install by hand only"
                                        : "Update available";
        case OtaState::DOWNLOADING: return st.total ? "Downloading and verifying..." : "Connecting...";
        case OtaState::REBOOTING:   return "Verified. Restarting...";
        case OtaState::FAILED:      return st.error[0] ? st.error : "Failed";
    }
    return "";
}

void renderUpdate()
{
    static const char* const MODES[3] = {"Off", "Notify only", "Install automatically"};
    const OtaStatus st = otaStatus();
    const bool busy = st.state == OtaState::DOWNLOADING || st.state == OtaState::REBOOTING;
    drawScreenChrome("Firmware update",
                     busy ? "ESC=cancel download" : st.state == OtaState::AVAILABLE
                         ? "ENTER=install now  L/R=auto mode" : "ENTER=check now  L/R=auto mode",
                     "ESC=back  source: GitHub releases");
    char buf[48];
    snprintf(buf, sizeof(buf), "v%s", APP_VERSION);
    text(6, 24, "Installed", C_DIM);
    text(78, 24, buf, C_TEXT);
    text(6, 38, "Latest", C_DIM);
    text(78, 38, st.latest[0] ? st.latest : "?",
         st.state == OtaState::AVAILABLE ? C_WARN : C_TEXT);

    const uint16_t sc = st.state == OtaState::FAILED ? C_ERR
                      : st.state == OtaState::AVAILABLE ? C_WARN
                      : st.state == OtaState::UP_TO_DATE ? C_OK : C_ACCENT;
    textFit(6, 54, SCREEN_W - 12, otaStateText(st), sc);
    if (busy && st.total) {
        drawBar(6, 68, SCREEN_W - 12, 10, st.done, st.total, C_ACCENT);
        snprintf(buf, sizeof(buf), "%lu / %lu KB", (unsigned long)(st.done / 1024),
                 (unsigned long)(st.total / 1024));
        textRight(SCREEN_W - 6, 82, buf, C_DIM);
    }
    snprintf(buf, sizeof(buf), "Auto: < %s >", MODES[settings.otaMode % 3]);
    text(6, 96, buf, C_TEXT);
}

// Automatic install countdown, or download progress, over any screen.
static void drawOtaOverlay()
{
    const OtaStatus st = otaStatus();
    const bool busy = st.state == OtaState::DOWNLOADING || st.state == OtaState::REBOOTING;
    if (g_ui.mode == UiMode::UPDATE || (!busy && !g_ui.otaCountdownUntilMs)) return;
    auto& g = gfx();
    const int x = 16, y = 30, w = SCREEN_W - 32, h = 66;
    g.fillRoundRect(x, y, w, h, 5, C_PANEL);
    g.drawRoundRect(x, y, w, h, 5, C_WARN);
    char buf[48];
    if (busy) {
        snprintf(buf, sizeof(buf), "Updating to %s", st.latest);
        text(x + 8, y + 8, buf, C_WARN);
        drawBar(x + 8, y + 26, w - 16, 10, st.done, st.total ? st.total : 1, C_ACCENT);
        text(x + 8, y + 42, st.state == OtaState::REBOOTING ? "Verified, restarting..."
                                                             : "Do not power off", C_TEXT);
        text(x + 8, y + 54, "ESC = cancel", C_FAINT);
    } else {
        const int32_t left = (int32_t)(g_ui.otaCountdownUntilMs - millis());
        snprintf(buf, sizeof(buf), "Firmware %s available", st.latest);
        text(x + 8, y + 8, buf, C_WARN);
        snprintf(buf, sizeof(buf), "Installing in %ld s", (long)(left > 0 ? (left + 999) / 1000 : 0));
        text(x + 8, y + 26, buf, C_TEXT, 1);
        text(x + 8, y + 42, "The radio restarts when done", C_DIM);
        text(x + 8, y + 54, "ESC = not now", C_FAINT);
    }
}

void renderInfo()
{
    drawScreenChrome("System info", "Licenses: cardputer-dmr.local/licenses", "ESC=back");
    const NetStatus ns = netStatus();
    const RxAudioStats rx = rxAudioStats();
    char ip[16], srv[16], buf[56];
    formatIp(ip, sizeof(ip), wifiLocalIp());
    formatIp(srv, sizeof(srv), ns.serverIp);

    int y = 18;
    auto row = [&](const char* s) {
        textFit(6, y, SCREEN_W - 12, s, C_DIM);
        y += 11;
    };
    snprintf(buf, sizeof(buf), "Firmware v%s", APP_VERSION);
    row(buf);
    snprintf(buf, sizeof(buf), "IP %s  RSSI %d", ip, wifiRssi());
    row(buf);
    snprintf(buf, sizeof(buf), "Server %s  %s", srv, netStateLabel(ns.state));
    row(buf);
    snprintf(buf, sizeof(buf), "RX pkts %lu  played %lu  gaps %lu",
             (unsigned long)ns.rxAudioPackets, (unsigned long)rx.played, (unsigned long)rx.underruns);
    row(buf);
    snprintf(buf, sizeof(buf), "Decode avg %lu us  max %lu us",
             (unsigned long)rx.decodeAvgUs, (unsigned long)rx.decodeMaxUs);
    row(buf);
    snprintf(buf, sizeof(buf), "TX sent %lu  err %lu  AMBE %s",
             (unsigned long)ns.txSent, (unsigned long)ns.txErrors,
             txVoiceBackendAvailable() ? "OK" : "missing");
    row(buf);
    if (webServerRunning()) {
        snprintf(buf, sizeof(buf), "Web %s.local  %u listening", WEB_HOSTNAME,
                 webClientCount());
        row(buf);
    }
    snprintf(buf, sizeof(buf), "Heap %u  min %u  up %lus", (unsigned)ESP.getFreeHeap(),
             (unsigned)ESP.getMinFreeHeap(), (unsigned long)(millis() / 1000));
    row(buf);
}

void renderTextInput()
{
    const TextInput& in = g_ui.input;
    drawScreenChrome(in.title, in.numeric ? "Digits only  ENTER=OK" : "ENTER=OK",
                     in.numeric ? "DEL=delete  ESC=cancel" : "DEL=delete  FN+ESC=cancel");
    auto& g = gfx();

    const int boxY = 44;
    g.drawRoundRect(5, boxY, SCREEN_W - 10, 26, 4, C_ACCENT);

    char shown[sizeof(in.buffer)];
    const size_t len = strlen(in.buffer);
    const bool wifiPassword = in.target == InputTarget::WIFI_PASSWORD;
    if (in.secret && !(wifiPassword && in.showWifiPassword)) {
        memset(shown, '*', len);
        shown[len] = 0;
    } else {
        memcpy(shown, in.buffer, len + 1);
    }

    constexpr int maxChars = (SCREEN_W - 24) / CHAR_W;   // 36
    const char* visible = len > (size_t)maxChars ? shown + (len - maxChars) : shown;

    if (len) text(11, boxY + 9, visible, C_TEXT);
    else text(11, boxY + 9, in.secret ? "password" : "type here", C_FAINT);

    // Blinking cursor.
    if ((millis() / 500) % 2 == 0) {
        const int cx = 11 + (len ? (int)strlen(visible) * CHAR_W : 0);
        g.fillRect(cx, boxY + 7, 2, 12, C_TEXT);
    }

    char count[16];
    snprintf(count, sizeof(count), "%u/%u", (unsigned)len, (unsigned)in.maxLen);
    textRight(SCREEN_W - 6, boxY + 32, count, C_FAINT);
    if (wifiPassword)
        text(6, boxY + 32, in.showWifiPassword ? "TAB=hide password" : "TAB=show password", C_ACCENT);
    if (in.target == InputTarget::PROFILE_FIELD && in.secret)
        text(6, boxY + 32, "Empty keeps current", C_FAINT);
    if (in.target == InputTarget::FAVORITE_ADD_NAME)
        text(6, boxY + 32, "FN+ESC = no name", C_FAINT);
}

} // namespace

// PIN requested by a browser (web_config.h), drawn over any screen.
static void drawWebPairing()
{
    char pin[7];
    uint32_t msLeft = 0;
    if (!webPairPin(pin, &msLeft)) return;
    auto& g = gfx();
    const int x = 20, y = 24, w = SCREEN_W - 40, h = 84;
    g.fillRoundRect(x, y, w, h, 5, C_PANEL);
    g.drawRoundRect(x, y, w, h, 5, C_ACCENT);
    text(x + 10, y + 8, "Web pairing PIN", C_ACCENT);
    char spaced[8];
    snprintf(spaced, sizeof(spaced), "%.3s %.3s", pin, pin + 3);
    text(x + (w - 7 * CHAR_W * 3) / 2, y + 26, spaced, C_TEXT, 3);
    char buf[40];
    snprintf(buf, sizeof(buf), "Type it in the browser  %lus", (unsigned long)((msLeft + 999) / 1000));
    text(x + 10, y + 56, buf, C_DIM);
    text(x + 10, y + 68, "ESC = cancel", C_FAINT);
    memset(pin, 0, sizeof(pin));
}

void renderCurrentScreen()
{
    switch (g_ui.mode) {
        case UiMode::MAIN:         renderMain(); break;
        case UiMode::MENU:         renderMenu(); break;
        case UiMode::NETWORKS:     renderNetworks(); break;
        case UiMode::NETWORK_EDIT: renderNetworkEditor(); break;
        case UiMode::TALKGROUPS:   renderTalkgroups(); break;
        case UiMode::TG_DIRECTORY: renderDirectory(); break;
        case UiMode::LAST_HEARD:   renderLastHeard(); break;
        case UiMode::WIFI_HOME:    renderWifiHome(); break;
        case UiMode::WIFI_SCAN:    renderWifiScan(); break;
        case UiMode::WIFI_CONNECT: renderWifiConnect(); break;
        case UiMode::SLIDER:       renderSlider(); break;
        case UiMode::AUDIO:        renderAudio(); break;
        case UiMode::SYSTEM_INFO:  renderInfo(); break;
        case UiMode::UPDATE:       renderUpdate(); break;
        case UiMode::TEXT_INPUT:   renderTextInput(); break;
    }
    drawOtaOverlay();
    drawWebPairing();
}
