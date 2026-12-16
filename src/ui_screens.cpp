// Screen renderers. Each one draws the whole screen from current state into
// the framebuffer; ui_gfx pushes only what changed.

#include <WiFi.h>
#include <string.h>

#include "app_config.h"
#include "call_info.h"
#include "net_rewind.h"
#include "rtos.h"
#include "rx_audio.h"
#include "settings.h"
#include "tx_voice.h"
#include "ui_gfx.h"
#include "ui_state.h"
#include "wifi_mgr.h"

using namespace ui;

namespace {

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
    snprintf(out, len, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

// ------------------------------------------------------------
// MAIN (RX / PTT)
// ------------------------------------------------------------

void drawBadge(int xRight, int y, const char* label, uint16_t color)
{
    const int w = textWidth(label) + 8;
    gfx().fillRoundRect(xRight - w, y, w, 13, 3, color);
    text(xRight - w + 4, y + 3, label, C_BG);
}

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

    // --- status band -----------------------------------------------------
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
        snprintf(state, sizeof(state), "NO SERVER");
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

    // --- talkgroup + TX mode ---------------------------------------------
    char line[48];
    snprintf(line, sizeof(line), "TG %lu", (unsigned long)settings.activeTG);
    text(5, 36, line, C_ACCENT, 2);

    if (g_ui.txMode == TxCallMode::PRIVATE) {
        if (settings.privateId) snprintf(line, sizeof(line), "PRIV %lu", (unsigned long)settings.privateId);
        else snprintf(line, sizeof(line), "PRIV ?");
        drawBadge(SCREEN_W - 4, 37, line, C_WARN);
    } else {
        drawBadge(SCREEN_W - 4, 37, "GROUP", C_OK);
    }

    // --- primary line ----------------------------------------------------
    const char* primary = line;
    uint16_t primaryColor = C_TEXT;
    if (tx.active) {
        primary = "TRANSMITTING";
        primaryColor = C_ERR;
    } else if (rxActive && ci.metadataValid) {
        if (ci.callsign[0]) primary = ci.callsign;
        else snprintf(line, sizeof(line), "%lu", (unsigned long)ci.source);
    } else if (rxActive) {
        primary = "RX audio...";
    } else if (!profileOk) {
        primary = "Set up a server";
        primaryColor = C_WARN;
    } else if (!wifiUp) {
        primary = "Wi-Fi...";
        primaryColor = C_WARN;
    } else if (ns.state == NetState::WAIT_SUB_ACK) {
        primary = "Switching TG...";
    } else if (ready) {
        primary = "Listening";
        primaryColor = C_DIM;
    } else {
        primary = "Connecting...";
        primaryColor = C_DIM;
    }
    textFit(5, 56, SCREEN_W - 10, primary, primaryColor, 2);

    // --- detail lines ----------------------------------------------------
    char l1[56] = "", l2[56] = "", l3[56] = "";
    uint16_t c2 = C_DIM;

    if (tx.active) {
        if (g_ui.txMode == TxCallMode::PRIVATE)
            snprintf(l1, sizeof(l1), "To private ID %lu", (unsigned long)settings.privateId);
        else
            snprintf(l1, sizeof(l1), "To talkgroup %lu", (unsigned long)settings.activeTG);
        snprintf(l2, sizeof(l2), "From %lu  pkts %lu  drop %lu",
                 (unsigned long)profileRadioId(), (unsigned long)tx.packets,
                 (unsigned long)tx.drops);
    } else if (haveCi && ci.source) {
        if (rxActive) {
            snprintf(l1, sizeof(l1), "ID %lu%s", (unsigned long)ci.source,
                     ci.privateCall ? "  PRIVATE" : "");
        } else {
            snprintf(l1, sizeof(l1), "Last: %s (%lu)",
                     ci.callsign[0] ? ci.callsign : "?", (unsigned long)ci.source);
        }
        if (ci.name[0]) snprintf(l2, sizeof(l2), "%s", ci.name);
        if (ci.location[0]) snprintf(l3, sizeof(l3), "%s", ci.location);
        else if (ci.targetCall[0]) snprintf(l3, sizeof(l3), "Dest: %s", ci.targetCall);
    } else if (profileOk) {
        snprintf(l1, sizeof(l1), "%s:%u", profileHost(), profilePort());
        if (ns.error[0]) {
            snprintf(l2, sizeof(l2), "%s", ns.error);
            c2 = C_WARN;
        } else if (ready) {
            snprintf(l2, sizeof(l2), "Subscribed to TG %lu", (unsigned long)ns.talkgroup);
        }
    }
    textFit(5, 76, SCREEN_W - 10, l1, C_DIM);
    textFit(5, 87, SCREEN_W - 10, l2, c2);

    if (tx.active) {
        // Live microphone level.
        text(5, 99, "MIC", C_DIM);
        drawBar(26, 98, SCREEN_W - 32, 9, tx.micPeak, 32767,
                tx.micPeak > 30000 ? C_ERR : C_OK);
    } else {
        textFit(5, 98, SCREEN_W - 10, l3, C_DIM);
    }

    drawFooter("G0/P=PTT  C=group/priv  I=priv ID",
               "UP/DN=TG  L/R=server  OK=TG#  M=menu");
}

// ------------------------------------------------------------
// Settings screens
// ------------------------------------------------------------

void configRow(int i, ListRow& r)
{
    static const char* const labels[CI_COUNT] = {
        "Return to RX", "DMR servers", "Talkgroups", "Wi-Fi", "Volume", "System info",
        "Rotate display",
    };
    snprintf(r.left, sizeof(r.left), "%s", labels[i]);
    switch (i) {
        case CI_SERVERS:    snprintf(r.right, sizeof(r.right), "%s", profileName()); break;
        case CI_TALKGROUPS: snprintf(r.right, sizeof(r.right), "TG %lu", (unsigned long)settings.activeTG); break;
        case CI_WIFI:       snprintf(r.right, sizeof(r.right), "%s", wifiConnected() ? "online" : "offline"); break;
        case CI_VOLUME:     snprintf(r.right, sizeof(r.right), "%u", settings.speakerVolume); break;
        case CI_FLIP:       snprintf(r.right, sizeof(r.right), "%s", settings.lcdFlip ? "180" : "0"); break;
        default: break;
    }
}

void renderConfigHome()
{
    drawScreenChrome("Settings", "UP/DN=move  ENTER=open", "ESC=back to RX");
    drawList(CI_COUNT, g_ui.configIndex, configRow);
}

void profileRow(int i, ListRow& r)
{
    const DmrProfile& p = settings.profiles[i];
    const bool active = i == settings.activeProfileIndex;
    const bool ready = profileReady(i);
    snprintf(r.left, sizeof(r.left), "%c %s", active ? '>' : ' ', p.name);
    snprintf(r.right, sizeof(r.right), "%s", ready ? (active ? "ACTIVE" : "READY") : "NOT SET");
    r.color = active ? C_OK : ready ? C_TEXT : C_WARN;
}

void renderProfiles()
{
    drawScreenChrome(g_ui.setupFlow ? "2/3  DMR server" : "DMR servers",
                     "ENTER=use (edit if incomplete)  E=edit",
                     "A=add  D=delete  ESC=back");
    drawList(settings.profileCount, g_ui.profileIndex, profileRow);
}

void profileFieldRow(int i, ListRow& r)
{
    const DmrProfile& p = settings.profiles[g_ui.editProfile];
    switch (i) {
        case PF_NAME:
            snprintf(r.left, sizeof(r.left), "Name  %s", p.name);
            break;
        case PF_HOST:
            snprintf(r.left, sizeof(r.left), "Host  %s", p.host[0] ? p.host : "(missing)");
            if (!p.host[0]) r.color = C_WARN;
            break;
        case PF_PORT:
            snprintf(r.left, sizeof(r.left), "Port  %u", p.port);
            break;
        case PF_RADIO_ID:
            if (p.radioId) snprintf(r.left, sizeof(r.left), "Radio ID  %lu", (unsigned long)p.radioId);
            else {
                snprintf(r.left, sizeof(r.left), "Radio ID  (missing)");
                r.color = C_WARN;
            }
            break;
        case PF_PASSWORD:
            snprintf(r.left, sizeof(r.left), "Password  %s", p.password[0] ? "********" : "(missing)");
            if (!p.password[0]) r.color = C_WARN;
            break;
        case PF_SAVE:
            snprintf(r.left, sizeof(r.left), "Save and use");
            r.color = profileReady(g_ui.editProfile) ? C_OK : C_FAINT;
            break;
    }
}

void renderProfileEditor()
{
    const DmrProfile& p = settings.profiles[g_ui.editProfile];
    drawScreenChrome(p.name[0] ? p.name : "DMR server", "UP/DN=field  ENTER=edit", "ESC=back");
    drawList(PF_COUNT, g_ui.editField, profileFieldRow);
}

void tgRow(int i, ListRow& r)
{
    const uint32_t tg = settings.favoriteTGs[i];
    const bool current = tg == settings.activeTG;
    snprintf(r.left, sizeof(r.left), "%c TG %lu", current ? '>' : ' ', (unsigned long)tg);
    if (current) {
        snprintf(r.right, sizeof(r.right), "CURRENT");
        r.color = C_OK;
    }
}

void renderTalkgroups()
{
    drawScreenChrome(g_ui.setupFlow ? "3/3  Talkgroup" : "Favorite talkgroups",
                     g_ui.setupFlow ? "ENTER=use and start RX  E=edit" : "ENTER=tune  E=edit",
                     "A=add  D=delete  ESC=back");
    drawList(settings.favoriteTGCount, g_ui.tgIndex, tgRow);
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
    snprintf(r.right, sizeof(r.right), "%d", e.rssi);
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
// Volume / info / text input
// ------------------------------------------------------------

void renderVolume()
{
    drawScreenChrome("Volume", "LEFT/RIGHT=-/+10  UP/DN=+/-1", "ESC=back (saved automatically)");
    char buf[8];
    snprintf(buf, sizeof(buf), "%u", settings.speakerVolume);
    text((SCREEN_W - textWidth(buf, 4)) / 2, 34, buf, C_TEXT, 4);
    drawBar(14, 78, SCREEN_W - 28, 14, settings.speakerVolume, 255, C_OK);
}

void renderInfo()
{
    drawScreenChrome("System info", "", "ESC=back");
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
    snprintf(buf, sizeof(buf), "RX pkts %lu  played %lu  drop %lu",
             (unsigned long)ns.rxAudioPackets, (unsigned long)rx.played, (unsigned long)rx.drops);
    row(buf);
    snprintf(buf, sizeof(buf), "Decode avg %lu us  max %lu us",
             (unsigned long)rx.decodeAvgUs, (unsigned long)rx.decodeMaxUs);
    row(buf);
    snprintf(buf, sizeof(buf), "TX sent %lu  err %lu  AMBE %s",
             (unsigned long)ns.txSent, (unsigned long)ns.txErrors,
             txVoiceBackendAvailable() ? "OK" : "missing");
    row(buf);
    snprintf(buf, sizeof(buf), "Heap %u  min %u", (unsigned)ESP.getFreeHeap(),
             (unsigned)ESP.getMinFreeHeap());
    row(buf);
    snprintf(buf, sizeof(buf), "Uptime %lu s", (unsigned long)(millis() / 1000));
    row(buf);
}

void renderTextInput()
{
    const TextInput& in = g_ui.input;
    drawScreenChrome(in.title, in.numeric ? "Digits only  ENTER=OK" : "ENTER=OK",
                     "DEL=delete  ESC=cancel");
    auto& g = gfx();

    const int boxY = 44;
    g.drawRoundRect(5, boxY, SCREEN_W - 10, 26, 4, C_ACCENT);

    char shown[sizeof(in.buffer)];
    const size_t len = strlen(in.buffer);
    if (in.secret) {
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
    if (in.target == InputTarget::PROFILE_FIELD && in.secret)
        text(6, boxY + 32, "Empty keeps current", C_FAINT);
}

} // namespace

void renderCurrentScreen()
{
    switch (g_ui.mode) {
        case UiMode::MAIN:                renderMain(); break;
        case UiMode::CONFIG_HOME:         renderConfigHome(); break;
        case UiMode::CONFIG_PROFILES:     renderProfiles(); break;
        case UiMode::CONFIG_PROFILE_EDIT: renderProfileEditor(); break;
        case UiMode::CONFIG_TGS:          renderTalkgroups(); break;
        case UiMode::WIFI_HOME:           renderWifiHome(); break;
        case UiMode::WIFI_SCAN:           renderWifiScan(); break;
        case UiMode::WIFI_CONNECT:        renderWifiConnect(); break;
        case UiMode::AUDIO_VOLUME:        renderVolume(); break;
        case UiMode::SYSTEM_INFO:         renderInfo(); break;
        case UiMode::TEXT_INPUT:          renderTextInput(); break;
    }
}
