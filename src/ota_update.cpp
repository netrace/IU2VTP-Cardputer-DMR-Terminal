#include "ota_update.h"

#include <Preferences.h>
#include <esp_http_client.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include "app_config.h"
#include "notice.h"
#include "ota_logic.h"
#include "time_util.h"
#include "wifi_mgr.h"

// ESP-IDF root certificate bundle (built into libmbedtls). Declared here
// because the Arduino WiFiClientSecure library ships its own esp_crt_bundle.h
// that hides the ESP-IDF one on the include path.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

// Arduino core hook: keep a freshly installed image in PENDING_VERIFY so
// that otaConfirmService() decides when it is good (rollback otherwise).
extern "C" bool verifyRollbackLater() { return true; }

namespace {

constexpr uint32_t CMD_CHECK = 1;
constexpr uint32_t CMD_INSTALL = 2;
constexpr size_t CHUNK = 4096;
constexpr int MAX_REDIRECTS = 5;

TaskHandle_t s_task = nullptr;
portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
OtaStatus s_status;            // guarded by s_lock
volatile bool s_cancel = false;
char s_failedTag[16] = "";     // written in otaBegin only, then read only
bool s_confirmPending = false; // loop task only

OtaStatus snapshot()
{
    taskENTER_CRITICAL(&s_lock);
    const OtaStatus s = s_status;
    taskEXIT_CRITICAL(&s_lock);
    return s;
}

void setState(OtaState st, const char* error = nullptr)
{
    taskENTER_CRITICAL(&s_lock);
    s_status.state = st;
    if (error) snprintf(s_status.error, sizeof(s_status.error), "%s", error);
    else if (st != OtaState::FAILED) s_status.error[0] = 0;
    taskEXIT_CRITICAL(&s_lock);
}

void setProgress(uint32_t done, uint32_t total)
{
    taskENTER_CRITICAL(&s_lock);
    s_status.done = done;
    s_status.total = total;
    taskEXIT_CRITICAL(&s_lock);
}

esp_http_client_handle_t newClient(const char* url)
{
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;   // verified TLS
    cfg.timeout_ms = 15000;
    cfg.buffer_size = 4096;      // GitHub sends long headers
    cfg.buffer_size_tx = 1024;
    cfg.disable_auto_redirect = true;
    cfg.user_agent = "IU2VTP-Cardputer-DMR-Terminal";
    return esp_http_client_init(&cfg);
}

// Opens the request, following redirects when asked. Returns the HTTP status
// (or -1) and leaves the response body ready to read.
int openRequest(esp_http_client_handle_t c, bool follow, int* contentLength)
{
    for (int i = 0; i <= MAX_REDIRECTS; ++i) {
        if (esp_http_client_open(c, 0) != ESP_OK) return -1;
        const int len = esp_http_client_fetch_headers(c);
        const int status = esp_http_client_get_status_code(c);
        const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 ||
                              status == 308;
        if (redirect && follow) {
            int flushed = 0;
            esp_http_client_flush_response(c, &flushed);
            esp_http_client_close(c);
            if (esp_http_client_set_redirection(c) != ESP_OK) return -1;
            continue;
        }
        if (contentLength) *contentLength = len;
        return status;
    }
    return -1;
}

// ------------------------------------------------------------
// Check
// ------------------------------------------------------------

bool fetchLatestTag(char* tag, size_t cap, const char** err)
{
    char url[128];
    snprintf(url, sizeof(url), "https://github.com/%s/releases/latest", OTA_REPO);
    esp_http_client_handle_t c = newClient(url);
    if (!c) { *err = "Out of memory"; return false; }

    bool ok = false;
    const int status = openRequest(c, false, nullptr);
    if (status == 302 || status == 301) {
        int flushed = 0;
        esp_http_client_flush_response(c, &flushed);
        char where[256];
        if (esp_http_client_set_redirection(c) == ESP_OK &&
            esp_http_client_get_url(c, where, sizeof(where)) == ESP_OK &&
            ota::tagFromReleaseUrl(where, tag, cap)) {
            ok = true;
        } else {
            *err = "Unexpected GitHub answer";
        }
    } else {
        *err = status < 0 ? "Cannot reach GitHub" : "No release found";
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

void doCheck()
{
    setState(OtaState::CHECKING);
    char tag[16] = "";
    const char* err = nullptr;
    const bool ok = fetchLatestTag(tag, sizeof(tag), &err);

    taskENTER_CRITICAL(&s_lock);
    s_status.checked = true;
    s_status.lastCheckMs = millis();
    if (ok) snprintf(s_status.latest, sizeof(s_status.latest), "%s", tag);
    taskEXIT_CRITICAL(&s_lock);

    if (!ok) {
        Serial.printf("[OTA] check failed: %s\n", err);
        setState(OtaState::FAILED, err);
        return;
    }
    const bool newer = ota::isNewer(tag, APP_VERSION);
    Serial.printf("[OTA] latest release %s, running v%s%s\n", tag, APP_VERSION,
                  newer ? ": update available" : "");
    setState(newer ? OtaState::AVAILABLE : OtaState::UP_TO_DATE);
}

// ------------------------------------------------------------
// Install
// ------------------------------------------------------------

bool fetchSha256(const char* tag, uint8_t sha[32], const char** err)
{
    char url[192];
    if (!ota::assetUrl(url, sizeof(url), OTA_REPO, tag, OTA_ASSET_PREFIX, ".bin.sha256")) {
        *err = "Bad release name";
        return false;
    }
    esp_http_client_handle_t c = newClient(url);
    if (!c) { *err = "Out of memory"; return false; }
    bool ok = false;
    if (openRequest(c, true, nullptr) == 200) {
        char text[200];
        int n = 0, r;
        while (n < (int)sizeof(text) - 1 &&
               (r = esp_http_client_read(c, text + n, sizeof(text) - 1 - n)) > 0)
            n += r;
        text[n] = 0;
        ok = ota::parseSha256File(text, sha);
        if (!ok) *err = "Bad checksum file";
    } else {
        *err = "Checksum file not found";
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

void rememberAttempt(const char* tag)
{
    Preferences p;
    if (!p.begin("ota", false)) return;
    p.putString("try", tag);
    p.end();
}

void doInstall()
{
    const OtaStatus st = snapshot();
    char tag[16];
    snprintf(tag, sizeof(tag), "%s", st.latest);
    if (!ota::isNewer(tag, APP_VERSION)) {
        setState(OtaState::UP_TO_DATE);
        return;
    }
    s_cancel = false;
    setProgress(0, 0);
    setState(OtaState::DOWNLOADING);

    const char* err = nullptr;
    uint8_t expected[32];
    if (!fetchSha256(tag, expected, &err)) {
        Serial.printf("[OTA] %s\n", err);
        setState(OtaState::FAILED, err);
        return;
    }

    const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
    char url[192];
    ota::assetUrl(url, sizeof(url), OTA_REPO, tag, OTA_ASSET_PREFIX, ".bin");
    esp_http_client_handle_t c = part ? newClient(url) : nullptr;
    uint8_t* buf = c ? static_cast<uint8_t*>(malloc(CHUNK)) : nullptr;
    if (!part || !c || !buf) {
        if (c) esp_http_client_cleanup(c);
        free(buf);
        setState(OtaState::FAILED, part ? "Out of memory" : "No OTA partition");
        return;
    }

    int length = 0;
    esp_ota_handle_t h = 0;
    bool otaOpen = false;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts_ret(&sha, 0);
    uint32_t done = 0;

    const int status = openRequest(c, true, &length);
    if (status != 200) {
        err = "Firmware file not found";
    } else if (length <= 0 || (uint32_t)length > part->size) {
        err = "Firmware size not valid";
    } else if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) {
        // Sequential: sectors are erased as they are written, in small steps,
        // instead of one long erase that would stall audio.
        err = "Cannot prepare flash";
    } else {
        otaOpen = true;
        Serial.printf("[OTA] downloading %s (%d bytes) to %s\n", tag, length, part->label);
        setProgress(0, (uint32_t)length);
        while (done < (uint32_t)length) {
            if (s_cancel) { err = "Cancelled"; break; }
            if (!wifiConnected()) { err = "Wi-Fi lost"; break; }
            const int r = esp_http_client_read(c, reinterpret_cast<char*>(buf), CHUNK);
            if (r <= 0) { err = "Download interrupted"; break; }
            mbedtls_sha256_update_ret(&sha, buf, (size_t)r);
            if (esp_ota_write(h, buf, (size_t)r) != ESP_OK) { err = "Not a valid firmware"; break; }
            done += (uint32_t)r;
            setProgress(done, (uint32_t)length);
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    free(buf);

    uint8_t got[32];
    mbedtls_sha256_finish_ret(&sha, got);
    mbedtls_sha256_free(&sha);

    if (!err && memcmp(got, expected, sizeof(got)) != 0) err = "Checksum mismatch";
    if (err) {
        if (otaOpen) esp_ota_abort(h);
        Serial.printf("[OTA] install failed: %s\n", err);
        setState(OtaState::FAILED, err);
        return;
    }
    if (esp_ota_end(h) != ESP_OK) {
        setState(OtaState::FAILED, "Image check failed");
        return;
    }
    if (esp_ota_set_boot_partition(part) != ESP_OK) {
        setState(OtaState::FAILED, "Cannot select new firmware");
        return;
    }
    rememberAttempt(tag);
    Serial.printf("[OTA] %s verified (SHA-256 OK), restarting\n", tag);
    setState(OtaState::REBOOTING);
    vTaskDelay(pdMS_TO_TICKS(1500));   // let the screen show it
    esp_restart();
}

void otaTask(void*)
{
    for (;;) {
        uint32_t cmd = 0;
        xTaskNotifyWait(0, UINT32_MAX, &cmd, portMAX_DELAY);
        if (cmd & CMD_INSTALL) doInstall();
        else if (cmd & CMD_CHECK) doCheck();
    }
}

bool request(uint32_t cmd)
{
    if (!s_task || otaBusy() || !wifiConnected()) return false;
    const OtaState prev = snapshot().state;
    setState(cmd == CMD_INSTALL ? OtaState::DOWNLOADING : OtaState::CHECKING);
    if (xTaskNotify(s_task, cmd, eSetBits) != pdPASS) {
        setState(prev);
        return false;
    }
    return true;
}

} // namespace

bool otaBegin()
{
    // Outcome of the previous attempt, if any.
    Preferences p;
    if (p.begin("ota", false)) {
        const String tried = p.getString("try", "");
        char running[16];
        snprintf(running, sizeof(running), "v%s", APP_VERSION);
        if (tried.length()) {
            if (tried == running) {
                s_confirmPending = true;   // cleared once confirmed
            } else {
                // The new image did not stay: the bootloader rolled back.
                p.putString("bad", tried);
                p.remove("try");
                Serial.printf("[OTA] %s failed to start, kept %s\n", tried.c_str(), running);
                char msg[64];
                snprintf(msg, sizeof(msg), "Update %s failed: kept v%s", tried.c_str(), APP_VERSION);
                noticeError(msg, 8000);
            }
        }
        snprintf(s_failedTag, sizeof(s_failedTag), "%s", p.getString("bad", "").c_str());
        p.end();
    }
    return xTaskCreatePinnedToCore(otaTask, "ota", 8192, nullptr, 1, &s_task, 0) == pdPASS;
}

void otaConfirmService(uint32_t nowMs)
{
    static bool done = false;
    if (done || nowMs < OTA_CONFIRM_MS) return;
    done = true;

    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (running && esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        Serial.printf("[OTA] v%s confirmed after %lu s\n", APP_VERSION, (unsigned long)(nowMs / 1000));
    }
    if (s_confirmPending) {
        Preferences p;
        if (p.begin("ota", false)) {
            p.remove("try");
            p.end();
        }
        char msg[40];
        snprintf(msg, sizeof(msg), "Firmware updated to v%s", APP_VERSION);
        noticePost(msg, 5000);
        s_confirmPending = false;
    }
}

bool otaRequestCheck() { return request(CMD_CHECK); }
bool otaRequestInstall() { return request(CMD_INSTALL); }
void otaCancel() { s_cancel = true; }
OtaStatus otaStatus() { return snapshot(); }

bool otaBusy()
{
    const OtaState s = snapshot().state;
    return s == OtaState::CHECKING || s == OtaState::DOWNLOADING || s == OtaState::REBOOTING;
}

bool otaDownloading()
{
    const OtaState s = snapshot().state;
    return s == OtaState::DOWNLOADING || s == OtaState::REBOOTING;
}

bool otaTagFailedBefore(const char* tag)
{
    return tag && s_failedTag[0] && strcmp(tag, s_failedTag) == 0;
}
