// Host side UI preview: renders every screen with the real UI code and a
// fake LCD. Built and run by tools/ui_preview/run.sh.

#include <Arduino.h>
#include <cstdio>
#include <vector>
#include <string>
#include "hal/lcd_st7789.h"
#include "call_info.h"
#include "net_rewind.h"
#include "rx_audio.h"
#include "settings.h"
#include "tx_voice.h"
#include "ui_gfx.h"
#include "ui_state.h"
#include "wifi_mgr.h"
#include "notice.h"

uint32_t g_fakeMillis = 100000;
FakeSerial Serial;
FakeEsp ESP;
UiState g_ui;
EventGroupHandle_t g_events;
EventBits_t xEventGroupGetBits(EventGroupHandle_t) { return 0; }

// ---- fake LCD: receives DMA pushes ----
static uint16_t glass[240 * 135];
static int pushedRows = 0;
namespace hal {
bool lcdBegin(bool) { return true; }
void lcdSetFlip(bool) {}
void lcdSetBacklight(uint8_t) {}
void lcdPushRows(const uint16_t* fb, int y0, int y1) { memcpy(glass + y0 * 240, fb + y0 * 240, (y1 - y0) * 480); pushedRows += y1 - y0; }
}

// ---- scenario state ----
NetStatus g_ns = {};
TxVoiceStatus g_tx = {};
CallInfo g_ci;
bool g_wifi = true;
std::vector<WifiScanEntry> g_scan;

NetStatus netStatus() { return g_ns; }
const char* netStateLabel(NetState s) {
  switch (s) { case NetState::OFFLINE: return "OFFLINE"; case NetState::RESOLVING: return "DNS";
  case NetState::WAIT_CHALLENGE: return "LOGIN"; case NetState::WAIT_AUTH_ACK: return "AUTH";
  case NetState::AUTHENTICATED: return "AUTH OK"; case NetState::WAIT_SUB_ACK: return "TG...";
  case NetState::SUBSCRIBED: return "READY"; } return "?"; }
TxVoiceStatus txVoiceStatus() { return g_tx; }
bool txVoiceBackendAvailable() { return true; }
bool callInfoSnapshot(CallInfo& o, TickType_t) { o = g_ci; return true; }
RxAudioStats rxAudioStats() { RxAudioStats s = {}; s.played = 812; s.decodeAvgUs = 9100; s.decodeMaxUs = 14800; return s; }
bool wifiConnected() { return g_wifi; }
int wifiRssi() { return g_wifi ? -58 : -127; }
uint32_t wifiLocalIp() { return g_wifi ? 0x2A01A8C0 : 0; }
bool wifiConfigured() { return settings.wifi.ssid[0]; }
bool wifiScanRunning() { return false; }
uint8_t wifiScanCount() { return g_scan.size(); }
const WifiScanEntry& wifiScanEntry(uint8_t i) { return g_scan[i]; }
uint32_t wifiConnectElapsedMs() { return 6200; }

void renderCurrentScreen();

static void savePpm(const char* name) {
  std::string path = std::string(OUTDIR) + "/" + name + ".ppm";
  FILE* f = fopen(path.c_str(), "wb");
  fprintf(f, "P6\n240 135\n255\n");
  for (int i = 0; i < 240 * 135; ++i) {
    uint16_t be = glass[i]; uint16_t c = (be >> 8) | (be << 8);
    unsigned char rgb[3] = { (unsigned char)(((c >> 11) & 31) * 255 / 31), (unsigned char)(((c >> 5) & 63) * 255 / 63), (unsigned char)((c & 31) * 255 / 31) };
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}
static void shot(const char* name, UiMode m) {
  g_ui.mode = m; pushedRows = 0;
  renderCurrentScreen(); ui::gfxPresent();
  savePpm(name);
  printf("%-22s pushed rows: %d\n", name, pushedRows);
}

int main() {
  settingsLoad();
  ui::gfxBegin(false);
  snprintf(settings.wifi.ssid, 33, "CasaIU2VTP");
  DmrProfile& p = settings.profiles[1];
  p.radioId = 2229999; snprintf(p.password, 48, "x");
  settings.activeProfileIndex = 1; settings.activeTG = 222998;
  settings.favoriteTGs[1] = 2222; settings.favoriteTGs[2] = 91; settings.favoriteTGs[3] = 222998; settings.favoriteTGCount = 4;

  g_ns.state = NetState::SUBSCRIBED; g_ns.talkgroup = 222998; g_ns.serverIp = 0x0A0A0A0A;
  shot("01_main_idle", UiMode::MAIN);
  g_fakeMillis += 50; shot("01b_main_idle_again", UiMode::MAIN);

  g_ci.active = true; g_ci.metadataValid = true; g_ci.source = 2220123; g_ci.destination = 222998; g_ci.startMs = g_fakeMillis - 23000;
  snprintf(g_ci.callsign, 20, "IU2ABC"); snprintf(g_ci.name, 32, "Mario Rossi"); snprintf(g_ci.location, 48, "Milano, Lombardia - Italy");
  shot("02_main_rx", UiMode::MAIN);
  g_fakeMillis += 1000; shot("02b_main_rx_1s_later", UiMode::MAIN);

  g_ci.active = false;
  g_tx.active = true; g_tx.startedMs = g_fakeMillis - 7000; g_tx.micPeak = 14000; g_tx.packets = 116;
  g_ui.txMode = TxCallMode::PRIVATE; settings.privateId = 2220456;
  shot("03_main_tx_private", UiMode::MAIN);
  g_tx.active = false; g_ui.txMode = TxCallMode::GROUP;

  noticeError("PTT unavailable: DMR not ready");
  shot("04_main_notice", UiMode::MAIN);
  g_fakeMillis += 5000;

  g_ns.state = NetState::WAIT_CHALLENGE; snprintf(g_ns.error, 28, "Login rejected"); g_ci = CallInfo();
  shot("05_main_login_error", UiMode::MAIN);
  g_ns.error[0] = 0; g_wifi = false; g_ns.state = NetState::OFFLINE;
  shot("06_main_no_wifi", UiMode::MAIN);
  g_wifi = true; g_ns.state = NetState::SUBSCRIBED;

  g_ui.configIndex = 2; shot("07_settings", UiMode::CONFIG_HOME);
  g_ui.configIndex = 6; shot("07b_settings_scrolled", UiMode::CONFIG_HOME);
  settings.profileCount = 6;
  for (int i = 2; i < 6; ++i) snprintf(settings.profiles[i].name, 18, "Profile %d", i + 1);
  g_ui.profileIndex = 5; shot("08_servers_6", UiMode::CONFIG_PROFILES);
  g_ui.editProfile = 1; g_ui.editField = 3; shot("09_profile_editor", UiMode::CONFIG_PROFILE_EDIT);
  g_ui.tgIndex = 1; shot("10_talkgroups", UiMode::CONFIG_TGS);
  shot("11_wifi_home", UiMode::WIFI_HOME);
  const char* ss[] = {"CasaIU2VTP", "TIM-12345678", "Vodafone-WiFi", "FASTWEB-ABCDEF", "Guest", "HotspotIU2VTP", "Very long network name exceeding"};
  for (int i = 0; i < 7; ++i) { WifiScanEntry e = {}; snprintf(e.ssid, 33, "%s", ss[i]); e.rssi = -45 - i * 6; e.open = i == 4; g_scan.push_back(e); }
  g_ui.wifiIndex = 6; shot("12_wifi_scan", UiMode::WIFI_SCAN);
  shot("13_wifi_connect", UiMode::WIFI_CONNECT);
  shot("14_volume", UiMode::AUDIO_VOLUME);
  shot("15_info", UiMode::SYSTEM_INFO);
  g_ui.input = TextInput(); snprintf(g_ui.input.title, 24, "Enter talkgroup"); snprintf(g_ui.input.buffer, 65, "2222");
  g_ui.input.numeric = true; g_ui.input.maxLen = 8; g_ui.input.target = InputTarget::TG_DIRECT;
  shot("16_input_tg", UiMode::TEXT_INPUT);
  g_ui.input = TextInput(); snprintf(g_ui.input.title, 24, "Wi-Fi password"); snprintf(g_ui.input.buffer, 65, "secret123");
  g_ui.input.secret = true; g_ui.input.target = InputTarget::WIFI_PASSWORD;
  shot("17_input_password", UiMode::TEXT_INPUT);
  g_ui.setupFlow = true; shot("18_setup_servers", UiMode::CONFIG_PROFILES);
  return 0;
}
