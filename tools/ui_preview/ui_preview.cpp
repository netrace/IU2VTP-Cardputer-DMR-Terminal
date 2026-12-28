// Host side UI preview: renders every screen with the real UI code and a
// fake LCD. All callsigns, names and IDs below are fictitious (XX prefix). Built and run by tools/ui_preview/run.sh.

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
#include "ota_update.h"
#include "ui_gfx.h"
#include "ui_state.h"
#include "wifi_mgr.h"
#include "notice.h"
#include "tg_directory.h"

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
MicTestPhase g_micPhase = MIC_TEST_IDLE;
MicTestPhase txVoiceMicTestPhase() { return g_micPhase; }
uint32_t txVoiceMicTestPhaseMs() { return 1200; }
uint32_t txVoiceMicPeak() { return 15500; }
bool callInfoSnapshot(CallInfo& o, TickType_t) { o = g_ci; return true; }
RxAudioStats rxAudioStats() { RxAudioStats s = {}; s.played = 812; s.decodeAvgUs = 9100; s.decodeMaxUs = 14800; return s; }
bool wifiConnected() { return g_wifi; }
int wifiRssi() { return g_wifi ? -58 : -127; }
uint32_t wifiLocalIp() { return g_wifi ? 0x2A01A8C0 : 0; }
bool wifiConfigured() { return settings.wifi.ssid[0]; }
bool wifiScanRunning() { return false; }
uint8_t wifiScanCount() { return g_scan.size(); }
const WifiScanEntry& wifiScanEntry(uint8_t i) { return g_scan[i]; }
OtaStatus g_ota;
OtaStatus otaStatus() { return g_ota; }
bool otaTagFailedBefore(const char*) { return false; }
bool g_pairPin = false;
bool webPairPin(char pin[7], uint32_t* msLeft) {
  if (!g_pairPin) return false;
  memcpy(pin, "482913", 7); if (msLeft) *msLeft = 97000; return true; }
const char* wifiAuthText(uint8_t a) {
  static const char* const t[] = {"open", "WEP", "WPA", "WPA2", "WPA/WPA2", "WPA2-Ent", "WPA3", "WPA2/WPA3"};
  return a < 8 ? t[a] : "?"; }
uint32_t wifiConnectElapsedMs() { return 6200; }
bool webServerRunning() { return true; }
uint8_t webClientCount() { return 1; }
std::vector<HeardEntry> g_heard;
size_t lastHeardSnapshot(HeardEntry* out, size_t max) {
  size_t n = g_heard.size() < max ? g_heard.size() : max;
  for (size_t i = 0; i < n; ++i) out[i] = g_heard[i];
  return n;
}
static HeardEntry heard(uint32_t id, const char* call, const char* name, const char* loc, uint32_t agoS, bool active) {
  HeardEntry h = {}; h.id = id; h.talkgroup = 222; h.active = active; h.lastMs = g_fakeMillis - agoS * 1000;
  snprintf(h.callsign, sizeof h.callsign, "%s", call); snprintf(h.name, sizeof h.name, "%s", name);
  snprintf(h.location, sizeof h.location, "%s", loc); return h;
}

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
  settings.activeProfileIndex = 1; settings.activeTG = 222;
  // Starter favorites from settingsLoad(): 222, 91, 92, 22221 (names from the directory).
  g_ns.state = NetState::SUBSCRIBED; g_ns.talkgroup = 222; g_ns.serverIp = 0x0A0A0A0A;
  g_heard.push_back(heard(2229001, "XX0ABC", "Mario Rossi", "Santa Cristina D Aspromonte, Italy", 40, false));
  g_heard.push_back(heard(2229002, "XX0DEF", "Luca Bianchi", "Verona, Italy", 260, false));
  g_heard.push_back(heard(2229003, "XX0GHI", "Anna Esposito", "Napoli, Italy", 900, false));
  g_heard.push_back(heard(2229004, "", "", "", 4000, false));

  shot("01_home_idle_last_heard", UiMode::MAIN);

  g_ci.active = true; g_ci.metadataValid = true; g_ci.source = 2229001; g_ci.destination = 222; g_ci.startMs = g_fakeMillis - 23000;
  snprintf(g_ci.callsign, 20, "XX0ABC"); snprintf(g_ci.name, 32, "Mario Rossi"); snprintf(g_ci.location, 48, "Santa Cristina D Aspromonte, Italy");
  g_heard[0].active = true;
  shot("02_home_rx_lookup", UiMode::MAIN);

  g_ui.volumeOverlayUntilMs = g_fakeMillis + 1000; settings.speakerVolume = 166;
  shot("03_home_volume_popup", UiMode::MAIN);
  { const uint8_t v = settings.speakerVolume, b = settings.volumeBoost;
    volumeSetPercent(175); shot("03b_home_volume_boost", UiMode::MAIN);
    settings.speakerVolume = v; settings.volumeBoost = b; }
  g_ui.volumeOverlayUntilMs = 0;

  g_ci = CallInfo(); g_heard[0].active = false;
  g_tx.active = true; g_tx.startedMs = g_fakeMillis - 7000; g_tx.micPeak = 14000;
  g_ui.txMode = TxCallMode::PRIVATE; settings.privateId = 2229001;
  shot("04_home_tx_private", UiMode::MAIN);
  g_tx.active = false;
  settings.privateId = 9990; shot("04b_home_private_parrot", UiMode::MAIN);
  settings.privateId = 2229002; shot("04c_home_private_contact", UiMode::MAIN);
  g_ui.txMode = TxCallMode::GROUP;

  settings.activeTG = 22251;   // not a favorite: name from the directory
  noticePost("Tuned TG 22251 Toscana");
  shot("05_home_directory_name", UiMode::MAIN);
  g_fakeMillis += 5000;

  g_ui.menuIndex = 3; shot("06_menu_volume_row", UiMode::MENU);
  g_ui.menuIndex = 8; shot("07_menu_scrolled", UiMode::MENU);
  g_ui.networkIndex = 1; shot("08_networks", UiMode::NETWORKS);
  g_ui.editProfile = 1; g_ui.editField = 3; shot("09_network_edit", UiMode::NETWORK_EDIT);
  g_ui.tgIndex = 2; shot("10_talkgroups", UiMode::TALKGROUPS);
  g_ui.tgIndex = 1; shot("11_talkgroups_directory_row", UiMode::TALKGROUPS);
  g_ui.dirQuery[0] = 0; g_ui.dirCount = tgDirectorySearch(g_ui.dirQuery, g_ui.dirResults, TG_DIRECTORY_MAX);
  g_ui.dirIndex = 3; shot("11b_directory_all", UiMode::TG_DIRECTORY);
  snprintf(g_ui.dirQuery, sizeof g_ui.dirQuery, "lomb"); g_ui.dirCount = tgDirectorySearch(g_ui.dirQuery, g_ui.dirResults, TG_DIRECTORY_MAX);
  g_ui.dirIndex = 0; shot("11c_directory_search_name", UiMode::TG_DIRECTORY);
  snprintf(g_ui.dirQuery, sizeof g_ui.dirQuery, "2222"); g_ui.dirCount = tgDirectorySearch(g_ui.dirQuery, g_ui.dirResults, TG_DIRECTORY_MAX);
  g_ui.dirIndex = 1; shot("11d_directory_search_number", UiMode::TG_DIRECTORY);
  g_ui.heardIndex = 1; shot("12_last_heard", UiMode::LAST_HEARD);
  g_ui.audioIndex = 1; shot("12b_audio", UiMode::AUDIO);
  g_micPhase = MIC_TEST_RECORDING; g_ui.audioIndex = 5; shot("12c_audio_mic_test_rec", UiMode::AUDIO);
  g_micPhase = MIC_TEST_PLAYING; shot("12d_audio_mic_test_play", UiMode::AUDIO);
  g_micPhase = MIC_TEST_IDLE;
  g_ui.slider = SliderTarget::VOLUME; shot("13_slider_volume", UiMode::SLIDER);
  { const uint8_t v = settings.speakerVolume, b = settings.volumeBoost;
    volumeSetPercent(160); shot("13b_slider_volume_boost", UiMode::SLIDER);
    settings.speakerVolume = v; settings.volumeBoost = b; }
  g_ui.slider = SliderTarget::BRIGHTNESS; shot("14_slider_brightness", UiMode::SLIDER);
  shot("15_wifi_home", UiMode::WIFI_HOME);
  g_ui.input = TextInput(); snprintf(g_ui.input.title, 24, "Name (optional)"); snprintf(g_ui.input.buffer, 65, "Lombardia");
  g_ui.input.maxLen = 13; g_ui.input.target = InputTarget::FAVORITE_ADD_NAME;
  shot("16_input_fav_name", UiMode::TEXT_INPUT);
  g_ns.state = NetState::WAIT_CHALLENGE; snprintf(g_ns.error, 28, "Login rejected"); g_heard.clear();
  shot("17_home_login_error", UiMode::MAIN);
  g_ui.setupFlow = true; g_ui.tgIndex = 1; shot("18_setup_talkgroup", UiMode::TALKGROUPS);
  g_ui.input = TextInput();
  g_ui.input.target = InputTarget::WIFI_PASSWORD;
  g_ui.input.secret = true;
  snprintf(g_ui.input.title, 24, "Wi-Fi password");
  snprintf(g_ui.input.buffer, 65, "Sample text 123!");
  shot("19_wifi_masked", UiMode::TEXT_INPUT);
  g_ui.input.showWifiPassword = true;
  shot("20_wifi_visible", UiMode::TEXT_INPUT);
  g_scan = {{"HomeNet", -48, false, 3}, {"HomeNet-6", -55, false, 7}, {"Office", -67, false, 5},
            {"Guest", -71, true, 0}, {"OldRouter", -80, false, 2}};
  g_ui.wifiIndex = 1; shot("21_wifi_scan_security", UiMode::WIFI_SCAN);
  g_wifi = false; noticeError("Wi-Fi failed: wrong password?", 5000);
  shot("22_wifi_failed_reason", UiMode::WIFI_HOME);
  g_wifi = true; g_pairPin = true;
  shot("23_web_pairing_pin", UiMode::MAIN);
  g_pairPin = false;
  g_fakeMillis += 20000;   // let the earlier notice expire
  g_ota.checked = true; g_ota.state = OtaState::AVAILABLE; snprintf(g_ota.latest, 16, "v1.8.0");
  g_ui.menuIndex = MI_UPDATE; shot("24_menu_update_available", UiMode::MENU);
  shot("25_update_available", UiMode::UPDATE);
  g_ota.state = OtaState::DOWNLOADING; g_ota.total = 1612000; g_ota.done = 702000;
  shot("26_update_downloading", UiMode::UPDATE);
  shot("27_home_update_progress", UiMode::MAIN);
  g_ota.state = OtaState::AVAILABLE; g_ui.otaCountdownUntilMs = g_fakeMillis + 11500;
  shot("28_home_update_countdown", UiMode::MAIN);
  g_ui.otaCountdownUntilMs = 0; g_ota = OtaStatus();
  return 0;
}
