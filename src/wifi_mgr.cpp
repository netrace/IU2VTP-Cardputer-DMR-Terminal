#include "wifi_mgr.h"

#include <WiFi.h>
#include <string.h>

#include "rtos.h"
#include "settings.h"
#include "time_util.h"

namespace {

WifiConnectPhase s_phase = WifiConnectPhase::IDLE;
uint32_t s_connectStartMs = 0;
bool s_everConnected = false;
uint32_t s_lastReconnectMs = 0;

WifiScanEntry s_scan[MAX_WIFI_SCAN];
uint8_t s_scanCount = 0;
bool s_scanRunning = false;

// Last disconnect reason reported by the driver (wifi_err_reason_t), written
// by the Wi-Fi event task, read by the UI task. One byte: no lock needed.
volatile uint8_t s_lastReason = 0;

void onWifiEvent(arduino_event_id_t event, arduino_event_info_t info)
{
    switch (event) {
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            s_lastReason = 0;
            xEventGroupSetBits(g_events, EV_WIFI_UP);
            break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
            // ASSOC_LEAVE is our own disconnect(): keep the real cause.
            const uint8_t r = info.wifi_sta_disconnected.reason;
            if (r != WIFI_REASON_ASSOC_LEAVE) s_lastReason = r;
            xEventGroupClearBits(g_events, EV_WIFI_UP);
            break;
        }
        case ARDUINO_EVENT_WIFI_STA_LOST_IP:
        case ARDUINO_EVENT_WIFI_STA_STOP:
            xEventGroupClearBits(g_events, EV_WIFI_UP);
            break;
        default:
            break;
    }
}

void collectScanResults(int n)
{
    s_scanCount = 0;
    for (int i = 0; i < n; ++i) {
        const String ssid = WiFi.SSID(i);
        if (!ssid.length()) continue;
        const int rssi = WiFi.RSSI(i);
        const wifi_auth_mode_t auth = WiFi.encryptionType(i);
        const bool open = auth == WIFI_AUTH_OPEN;

        // Merge duplicates (several APs with one SSID), keep the strongest.
        int found = -1;
        for (int j = 0; j < s_scanCount; ++j)
            if (strcmp(s_scan[j].ssid, ssid.c_str()) == 0) { found = j; break; }

        if (found >= 0) {
            if (rssi > s_scan[found].rssi) {
                s_scan[found].rssi = (int8_t)rssi;
                s_scan[found].open = open;
                s_scan[found].auth = (uint8_t)auth;
            }
            continue;
        }
        if (s_scanCount >= MAX_WIFI_SCAN) continue;
        WifiScanEntry& e = s_scan[s_scanCount++];
        snprintf(e.ssid, sizeof(e.ssid), "%s", ssid.c_str());
        e.rssi = (int8_t)rssi;
        e.open = open;
        e.auth = (uint8_t)auth;
    }
    WiFi.scanDelete();

    // Strongest first (insertion sort, at most 20 entries).
    for (int i = 1; i < s_scanCount; ++i) {
        const WifiScanEntry key = s_scan[i];
        int j = i - 1;
        while (j >= 0 && s_scan[j].rssi < key.rssi) {
            s_scan[j + 1] = s_scan[j];
            --j;
        }
        s_scan[j + 1] = key;
    }
}

} // namespace

void wifiMgrBegin()
{
    WiFi.onEvent(onWifiEvent);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);   // lower latency for realtime voice
}

bool wifiConfigured() { return settings.wifi.ssid[0] != 0; }
bool wifiConnected() { return eventSet(EV_WIFI_UP); }
int wifiRssi() { return wifiConnected() ? WiFi.RSSI() : -127; }
uint32_t wifiLocalIp() { return wifiConnected() ? (uint32_t)WiFi.localIP() : 0; }

void wifiConnectSaved()
{
    if (!wifiConfigured()) {
        s_phase = WifiConnectPhase::FAILED;
        return;
    }
    Serial.printf("[WIFI] connecting to \"%s\" (password %u chars)\n", settings.wifi.ssid,
                  (unsigned)strlen(settings.wifi.password));
    s_lastReason = 0;
    WiFi.mode(WIFI_STA);
    WiFi.begin(settings.wifi.ssid, settings.wifi.password);
    s_phase = WifiConnectPhase::CONNECTING;
    s_connectStartMs = millis();
}

WifiConnectPhase wifiConnectPhase() { return s_phase; }
uint32_t wifiConnectElapsedMs() { return elapsedMs(millis(), s_connectStartMs); }

void wifiConnectCancel()
{
    if (s_phase == WifiConnectPhase::CONNECTING) WiFi.disconnect(false, false);
    s_phase = WifiConnectPhase::IDLE;
}

void wifiForget()
{
    WiFi.disconnect(true, false);
    memset(&settings.wifi, 0, sizeof(settings.wifi));
    settingsSave();
    s_everConnected = false;
    s_phase = WifiConnectPhase::IDLE;
}

void wifiScanStart()
{
    s_scanCount = 0;
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, false);
    s_phase = WifiConnectPhase::IDLE;
    s_scanRunning = WiFi.scanNetworks(true /* async */, true /* hidden */) == WIFI_SCAN_RUNNING;
}

const char* wifiAuthText(uint8_t auth)
{
    switch (auth) {
        case WIFI_AUTH_OPEN:            return "open";
        case WIFI_AUTH_WEP:             return "WEP";
        case WIFI_AUTH_WPA_PSK:         return "WPA";
        case WIFI_AUTH_WPA2_PSK:        return "WPA2";
        case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
        case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Ent";
        case WIFI_AUTH_WPA3_PSK:        return "WPA3";
        case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
        default:                        return "?";
    }
}

uint8_t wifiLastFailReason() { return s_lastReason; }

const char* wifiFailReasonText()
{
    switch (s_lastReason) {
        case 0:                                    return "timeout";
        case WIFI_REASON_NO_AP_FOUND:              return "network not found";
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_MIC_FAILURE:              return "wrong password?";
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_AUTH_EXPIRE:              return "auth rejected";
        case WIFI_REASON_ASSOC_FAIL:
        case WIFI_REASON_ASSOC_EXPIRE:             return "assoc rejected";
        case WIFI_REASON_BEACON_TIMEOUT:           return "signal lost";
        case WIFI_REASON_802_1X_AUTH_FAILED:       return "802.1X not supported";
        default:                                   return "driver error";
    }
}

bool wifiScanRunning() { return s_scanRunning; }
uint8_t wifiScanCount() { return s_scanCount; }
const WifiScanEntry& wifiScanEntry(uint8_t index) { return s_scan[index < s_scanCount ? index : 0]; }

void wifiMgrService(uint32_t nowMs, bool allowAutoReconnect)
{
    if (s_scanRunning) {
        const int n = WiFi.scanComplete();
        if (n >= 0) {
            collectScanResults(n);
            s_scanRunning = false;
        } else if (n == WIFI_SCAN_FAILED) {
            s_scanRunning = false;
        }
    }

    const bool up = wifiConnected();
    if (up) s_everConnected = true;

    if (s_phase == WifiConnectPhase::CONNECTING) {
        if (up) {
            Serial.printf("[WIFI] OK IP=%s RSSI=%d\n",
                          WiFi.localIP().toString().c_str(), WiFi.RSSI());
            s_phase = WifiConnectPhase::CONNECTED;
        } else if (elapsedMs(nowMs, s_connectStartMs) >= WIFI_CONNECT_TIMEOUT_MS) {
            Serial.printf("[WIFI] connection failed: reason %u (%s)\n", (unsigned)s_lastReason,
                          wifiFailReasonText());
            WiFi.disconnect(false, false);
            s_phase = WifiConnectPhase::FAILED;
        }
        return;
    }

    // Gentle background reconnect, never while the user is choosing a network.
    if (!up && allowAutoReconnect && wifiConfigured() &&
        elapsedMs(nowMs, s_lastReconnectMs) >= WIFI_RECONNECT_INTERVAL_MS) {
        s_lastReconnectMs = nowMs;
        Serial.println(s_everConnected ? "[WIFI] link lost, reconnecting"
                                       : "[WIFI] retrying saved network");
        WiFi.begin(settings.wifi.ssid, settings.wifi.password);
    }
}
