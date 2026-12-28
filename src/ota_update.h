#pragma once

// Over the air firmware update from the GitHub releases of this project.
//
//   check:   GET https://github.com/<repo>/releases/latest, which redirects
//            to .../releases/tag/<tag>; newer plain releases only
//   install: download <prefix><tag>.bin.sha256, then stream <prefix><tag>.bin
//            into the free OTA slot while hashing it; the image is booted
//            only if its SHA-256 matches and esp_ota_end() validates it
//   confirm: the new firmware marks itself valid after OTA_CONFIRM_MS of
//            normal running. If it crashes or resets before, the bootloader
//            rolls back to the previous one, and that tag is remembered so
//            it is not installed again automatically.
//
// TLS is verified with the ESP-IDF root certificate bundle. Downloads run in
// their own task (core 0, priority 1, below audio and the DMR net task).
// When to check and when to install is decided by the UI task.

#include <Arduino.h>

constexpr const char* OTA_REPO = "netrace/IU2VTP-Cardputer-DMR-Terminal";
constexpr const char* OTA_ASSET_PREFIX = "IU2VTP_Cardputer_DMR_Terminal_";
constexpr uint32_t OTA_CONFIRM_MS = 20000;
constexpr uint32_t OTA_FIRST_CHECK_MS = 60000;               // after Wi-Fi is up
constexpr uint32_t OTA_CHECK_INTERVAL_MS = 12UL * 3600 * 1000;
constexpr uint32_t OTA_IDLE_BEFORE_INSTALL_MS = 60000;       // auto install only when idle
constexpr uint32_t OTA_COUNTDOWN_MS = 15000;

enum class OtaState : uint8_t { IDLE, CHECKING, UP_TO_DATE, AVAILABLE, DOWNLOADING, REBOOTING, FAILED };

struct OtaStatus {
    OtaState state = OtaState::IDLE;
    char latest[16] = "";        // newest release tag seen, e.g. "v1.8.0"
    uint32_t done = 0;           // bytes written while downloading
    uint32_t total = 0;
    char error[48] = "";
    bool checked = false;        // at least one check finished
    uint32_t lastCheckMs = 0;
};

// Auto update policy (Settings > Firmware update), stored as "otamode".
enum : uint8_t { OTA_MODE_OFF = 0, OTA_MODE_NOTIFY = 1, OTA_MODE_AUTO = 2 };

bool otaBegin();                          // setup: task, previous attempt bookkeeping
void otaConfirmService(uint32_t nowMs);   // loop: marks a new image valid once healthy

bool otaRequestCheck();                   // false when busy
bool otaRequestInstall();                 // installs status.latest; false when busy
void otaCancel();                         // aborts a download in progress
OtaStatus otaStatus();
bool otaBusy();                           // checking or downloading
bool otaDownloading();                    // PTT is blocked while true
bool otaTagFailedBefore(const char* tag); // rolled back once: no automatic retry
