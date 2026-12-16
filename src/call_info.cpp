#include "call_info.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <string.h>

namespace {

constexpr uint32_t VOICE_HANG_MS = 1500;

CallInfo s_call;
SemaphoreHandle_t s_mutex = nullptr;
volatile uint32_t s_lastVoicePacketMs = 0;

volatile uint32_t s_lookupRequestedId = 0;
TaskHandle_t s_lookupTask = nullptr;

// Minimal JSON string field extractor for the RadioID reply. Copies the
// value of "key":"..." into out, handling backslash escapes. Returns the
// number of characters written.
size_t jsonStringField(const char* json, const char* key, char* out, size_t outLen)
{
    if (!outLen) return 0;
    out[0] = 0;

    char needle[24];
    const int nl = snprintf(needle, sizeof(needle), "\"%s\":", key);
    if (nl <= 0 || (size_t)nl >= sizeof(needle)) return 0;

    const char* p = strstr(json, needle);
    if (!p) return 0;
    p += nl;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '"') return 0;
    ++p;

    size_t n = 0;
    bool esc = false;
    for (; *p && n + 1 < outLen; ++p) {
        const char c = *p;
        if (esc) {
            out[n++] = c;
            esc = false;
        } else if (c == '\\') {
            esc = true;
        } else if (c == '"') {
            break;
        } else {
            out[n++] = c;
        }
    }
    out[n] = 0;
    return n;
}

void appendPart(char* dst, size_t dstLen, const char* sep, const char* part)
{
    if (!part[0]) return;
    const size_t used = strlen(dst);
    if (used >= dstLen - 1) return;
    snprintf(dst + used, dstLen - used, "%s%s", used ? sep : "", part);
}

void storeLookupResult(uint32_t id, const char* call, const char* name, const char* loc)
{
    CallInfoLock lock(pdMS_TO_TICKS(100));
    if (!lock.locked()) return;
    CallInfo& ci = lock.info();
    if (ci.source != id) return;   // the call moved on meanwhile
    snprintf(ci.callsign, sizeof(ci.callsign), "%s", call);
    snprintf(ci.name, sizeof(ci.name), "%s", name);
    snprintf(ci.location, sizeof(ci.location), "%s", loc);
}

void lookupTask(void*)
{
    for (;;) {
        // Sleep until a lookup is requested.
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        const uint32_t id = s_lookupRequestedId;
        if (!id || WiFi.status() != WL_CONNECTED) continue;

        char call[20] = "";
        char name[32] = "";
        char loc[48] = "";

        {
            WiFiClientSecure secure;
            secure.setInsecure();
            HTTPClient http;

            char url[80];
            snprintf(url, sizeof(url),
                     "https://database.radioid.net/api/dmr/user/?id=%lu",
                     (unsigned long)id);

            if (http.begin(secure, url)) {
                http.setConnectTimeout(2500);
                http.setTimeout(3000);
                if (http.GET() == HTTP_CODE_OK) {
                    const String body = http.getString();
                    const char* js = body.c_str();

                    char first[24], last[24], city[24], state[24], country[24];
                    jsonStringField(js, "callsign", call, sizeof(call));
                    jsonStringField(js, "fname", first, sizeof(first));
                    jsonStringField(js, "surname", last, sizeof(last));
                    jsonStringField(js, "city", city, sizeof(city));
                    jsonStringField(js, "state", state, sizeof(state));
                    jsonStringField(js, "country", country, sizeof(country));

                    appendPart(name, sizeof(name), " ", first);
                    appendPart(name, sizeof(name), " ", last);
                    appendPart(loc, sizeof(loc), ", ", city);
                    appendPart(loc, sizeof(loc), ", ", state);
                    appendPart(loc, sizeof(loc), " - ", country);
                }
                http.end();
            }
        }

        if (!call[0]) snprintf(call, sizeof(call), "DMR %lu", (unsigned long)id);
        storeLookupResult(id, call, name, loc);
    }
}

} // namespace

CallInfoLock::CallInfoLock(TickType_t wait)
    : locked_(s_mutex && xSemaphoreTake(s_mutex, wait) == pdTRUE) {}

CallInfoLock::~CallInfoLock()
{
    if (locked_) xSemaphoreGive(s_mutex);
}

CallInfo& CallInfoLock::info() { return s_call; }

bool callInfoBegin()
{
    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) return false;

    if (xTaskCreatePinnedToCore(lookupTask, "dmr_lookup", 6144, nullptr, 1,
                                &s_lookupTask, 0) != pdPASS) {
        s_lookupTask = nullptr;
        Serial.println("[WARN] callsign lookup task not started");
    }
    return true;
}

bool callInfoSnapshot(CallInfo& out, TickType_t wait)
{
    CallInfoLock lock(wait);
    if (!lock.locked()) return false;
    out = lock.info();
    return true;
}

void callInfoReset(uint32_t destination)
{
    CallInfoLock lock(pdMS_TO_TICKS(20));
    if (!lock.locked()) return;
    CallInfo fresh;
    fresh.destination = destination;
    lock.info() = fresh;
}

void callInfoNoteVoicePacket(uint32_t nowMs)
{
    s_lastVoicePacketMs = nowMs ? nowMs : 1;
}

void callInfoExpire(uint32_t nowMs)
{
    const uint32_t last = s_lastVoicePacketMs;
    if (!last || nowMs - last <= VOICE_HANG_MS) return;

    CallInfoLock lock(0);
    if (lock.locked() && lock.info().active) {
        lock.info().active = false;
        lock.info().endMs = nowMs;
    }
}

bool rxTrafficActive()
{
    // A recent voice packet is sufficient to consider the channel busy even
    // if the call state mutex is momentarily unavailable.
    const uint32_t last = s_lastVoicePacketMs;
    if (last && millis() - last <= VOICE_HANG_MS) return true;
    if (!s_mutex) return false;

    CallInfoLock lock(pdMS_TO_TICKS(5));
    // Fail closed: do not key TX while RX state cannot be inspected.
    return lock.locked() ? lock.info().active : true;
}

void callsignLookupRequest(uint32_t dmrId)
{
    static uint32_t lastId = 0;
    if (!dmrId || dmrId == lastId) return;
    lastId = dmrId;
    s_lookupRequestedId = dmrId;
    if (s_lookupTask) xTaskNotifyGive(s_lookupTask);
}
