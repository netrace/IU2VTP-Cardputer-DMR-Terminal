#include "web_config.h"

#include <esp_system.h>
#include <string.h>

#include "notice.h"
#include "rtos.h"
#include "time_util.h"

namespace {

// Pairing state: written by the httpd task (start, verify) and the UI task
// (cancel), so every access holds the lock. Copies are tiny.
portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
char s_pin[7] = "";
uint32_t s_pinStartMs = 0;
uint32_t s_lastStartMs = 0;
bool s_everStarted = false;
uint8_t s_tries = 0;
uint8_t s_failures = 0;
char s_token[WEB_TOKEN_LEN + 1] = "";

QueueHandle_t s_cmdQueue = nullptr;
QueueHandle_t s_resQueue = nullptr;
uint32_t s_seq = 0;   // httpd task only

void wipe(void* p, size_t n)
{
    volatile uint8_t* b = static_cast<volatile uint8_t*>(p);
    while (n--) *b++ = 0;
}

// Constant time comparison of two strings of the same expected length.
bool sameSecret(const char* a, const char* b, size_t len)
{
    if (strlen(a) != len || strlen(b) != len) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

bool pinExpiredLocked(uint32_t now)
{
    return !s_pin[0] || elapsedMs(now, s_pinStartMs) >= WEB_PIN_TTL_MS;
}

} // namespace

void webConfigBegin()
{
    if (!s_cmdQueue) s_cmdQueue = xQueueCreate(1, sizeof(WebCmd));
    if (!s_resQueue) s_resQueue = xQueueCreate(1, sizeof(WebResult));
}

// ------------------------------------------------------------
// httpd task
// ------------------------------------------------------------

PairStart webPairStart()
{
    const uint32_t now = millis();
    char pin[7];
    snprintf(pin, sizeof(pin), "%06lu", (unsigned long)(esp_random() % 1000000UL));

    PairStart r = PairStart::OK;
    taskENTER_CRITICAL(&s_lock);
    if (s_failures >= WEB_PIN_MAX_FAILURES) {
        r = PairStart::LOCKED;
    } else if (s_everStarted && elapsedMs(now, s_lastStartMs) < WEB_PIN_COOLDOWN_MS) {
        r = PairStart::COOLDOWN;
    } else {
        memcpy(s_pin, pin, sizeof(s_pin));
        s_pinStartMs = now;
        s_lastStartMs = now;
        s_everStarted = true;
        s_tries = 0;
    }
    taskEXIT_CRITICAL(&s_lock);
    wipe(pin, sizeof(pin));
    if (r == PairStart::OK) Serial.println("[WEB] pairing requested, PIN shown on display");
    return r;
}

PairCheck webPairVerify(const char* pin, char token[WEB_TOKEN_LEN + 1])
{
    // Prepare a fresh token outside the lock.
    char fresh[WEB_TOKEN_LEN + 1];
    for (size_t i = 0; i < WEB_TOKEN_LEN; i += 8) {
        snprintf(fresh + i, 9, "%08lx", (unsigned long)esp_random());
    }

    const uint32_t now = millis();
    PairCheck r;
    taskENTER_CRITICAL(&s_lock);
    if (s_failures >= WEB_PIN_MAX_FAILURES) {
        r = PairCheck::LOCKED;
    } else if (pinExpiredLocked(now)) {
        s_pin[0] = 0;
        r = PairCheck::NO_PIN;
    } else if (sameSecret(pin, s_pin, 6)) {
        memcpy(s_token, fresh, sizeof(s_token));   // replaces any older session
        s_pin[0] = 0;
        r = PairCheck::OK;
    } else {
        ++s_failures;
        if (++s_tries >= WEB_PIN_MAX_TRIES) s_pin[0] = 0;
        r = s_failures >= WEB_PIN_MAX_FAILURES ? PairCheck::LOCKED : PairCheck::WRONG;
    }
    taskEXIT_CRITICAL(&s_lock);

    if (r == PairCheck::OK) {
        memcpy(token, fresh, WEB_TOKEN_LEN + 1);
        noticePost("Web browser paired");
        Serial.println("[WEB] browser paired");
    } else if (r == PairCheck::WRONG || r == PairCheck::LOCKED) {
        Serial.println(r == PairCheck::LOCKED ? "[WEB] wrong PIN, pairing locked until restart"
                                              : "[WEB] wrong PIN");
    }
    wipe(fresh, sizeof(fresh));
    return r;
}

bool webTokenValid(const char* token)
{
    if (!token) return false;
    taskENTER_CRITICAL(&s_lock);
    const bool ok = s_token[0] && sameSecret(token, s_token, WEB_TOKEN_LEN);
    taskEXIT_CRITICAL(&s_lock);
    return ok;
}

void webUnpair()
{
    taskENTER_CRITICAL(&s_lock);
    wipe(s_token, sizeof(s_token));
    taskEXIT_CRITICAL(&s_lock);
}

bool webCmdRun(WebCmd& cmd, WebResult& res, uint32_t timeoutMs)
{
    if (!s_cmdQueue || !s_resQueue) return false;
    cmd.seq = ++s_seq;
    xQueueReset(s_resQueue);   // drop a late answer to an earlier timeout
    const bool sent = xQueueSend(s_cmdQueue, &cmd, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
    wipe(cmd.profile.password, sizeof(cmd.profile.password));
    if (!sent) return false;

    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeoutMs);
    for (;;) {
        const TickType_t now = xTaskGetTickCount();
        if ((int32_t)(deadline - now) <= 0) break;
        if (xQueueReceive(s_resQueue, &res, deadline - now) != pdTRUE) break;
        if (res.seq == cmd.seq) return true;
    }
    // Not taken in time: withdraw it so it is not applied after we answered.
    WebCmd stale;
    if (xQueueReceive(s_cmdQueue, &stale, 0) == pdTRUE) wipe(&stale, sizeof(stale));
    return false;
}

// ------------------------------------------------------------
// UI task
// ------------------------------------------------------------

bool webPairPin(char pin[7], uint32_t* msLeft)
{
    const uint32_t now = millis();
    bool active;
    taskENTER_CRITICAL(&s_lock);
    active = !pinExpiredLocked(now);
    if (active) {
        memcpy(pin, s_pin, 7);
        if (msLeft) *msLeft = WEB_PIN_TTL_MS - elapsedMs(now, s_pinStartMs);
    } else {
        s_pin[0] = 0;
    }
    taskEXIT_CRITICAL(&s_lock);
    return active;
}

void webPairCancel()
{
    taskENTER_CRITICAL(&s_lock);
    s_pin[0] = 0;
    taskEXIT_CRITICAL(&s_lock);
}

bool webCmdTake(WebCmd& cmd)
{
    return s_cmdQueue && xQueueReceive(s_cmdQueue, &cmd, 0) == pdTRUE;
}

void webCmdDone(const WebResult& res)
{
    if (s_resQueue) xQueueOverwrite(s_resQueue, &res);
}
