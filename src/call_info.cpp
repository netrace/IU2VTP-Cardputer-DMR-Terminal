#include "call_info.h"
#include "time_util.h"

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

// ------------------------------------------------------------
// Lookup cache and last heard list (both guarded by s_mutex)
// ------------------------------------------------------------

struct CacheEntry {
    uint32_t id;
    char callsign[12];
    char name[24];
    char location[40];
};
constexpr size_t CACHE_SIZE = 32;
CacheEntry s_cache[CACHE_SIZE];
size_t s_cacheNext = 0;

HeardEntry s_heard[LAST_HEARD_MAX];
size_t s_heardCount = 0;

const CacheEntry* cacheFind(uint32_t id)
{
    for (const CacheEntry& e : s_cache)
        if (e.id == id) return &e;
    return nullptr;
}

// Writes lookup data into the live call and the last heard entries.
void applyIdentity(uint32_t id, const char* call, const char* name, const char* loc)
{
    if (s_call.source == id) {
        if (call[0]) snprintf(s_call.callsign, sizeof(s_call.callsign), "%s", call);
        snprintf(s_call.name, sizeof(s_call.name), "%s", name);
        snprintf(s_call.location, sizeof(s_call.location), "%s", loc);
    }
    for (size_t i = 0; i < s_heardCount; ++i) {
        HeardEntry& h = s_heard[i];
        if (h.id != id) continue;
        if (call[0]) snprintf(h.callsign, sizeof(h.callsign), "%s", call);
        snprintf(h.name, sizeof(h.name), "%s", name);
        snprintf(h.location, sizeof(h.location), "%s", loc);
    }
}

void storeLookupResult(uint32_t id, const char* call, const char* name, const char* loc)
{
    CallInfoLock lock(pdMS_TO_TICKS(100));
    if (!lock.locked()) return;
    CacheEntry& c = s_cache[s_cacheNext];
    s_cacheNext = (s_cacheNext + 1) % CACHE_SIZE;
    c.id = id;
    snprintf(c.callsign, sizeof(c.callsign), "%s", call);
    snprintf(c.name, sizeof(c.name), "%s", name);
    snprintf(c.location, sizeof(c.location), "%s", loc);
    applyIdentity(id, call, name, loc);
}

// "SANTA CRISTINA D ASPROMONTE" -> "Santa Cristina D Aspromonte".
void titleCase(char* s)
{
    bool start = true;
    for (; *s; ++s) {
        const char c = *s;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            if (start) { if (c >= 'a') *s = c - 32; }
            else if (c <= 'Z') *s = c + 32;
            start = false;
        } else {
            start = (c == ' ' || c == '-' || c == '\'' || c == '/' || c == '.');
        }
    }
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
                const int code = http.GET();
                if (code == HTTP_CODE_OK) {
                    const String body = http.getString();
                    const char* js = body.c_str();

                    char first[24], last[24], city[32], state[32], country[24];
                    jsonStringField(js, "callsign", call, sizeof(call));
                    jsonStringField(js, "fname", first, sizeof(first));
                    jsonStringField(js, "surname", last, sizeof(last));
                    jsonStringField(js, "city", city, sizeof(city));
                    jsonStringField(js, "state", state, sizeof(state));
                    jsonStringField(js, "country", country, sizeof(country));
                    titleCase(first);
                    titleCase(last);
                    titleCase(city);

                    appendPart(name, sizeof(name), " ", first);
                    appendPart(name, sizeof(name), " ", last);
                    // City and country fit one line; the region only as fallback.
                    appendPart(loc, sizeof(loc), ", ", city[0] ? city : state);
                    appendPart(loc, sizeof(loc), ", ", country);
                    Serial.printf("[LOOKUP] %lu -> %s | %s | %s\n",
                                  (unsigned long)id, call, name, loc);
                } else {
                    Serial.printf("[LOOKUP] %lu failed\n", (unsigned long)id);
                }
                http.end();
            }
        }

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
    if (!last || elapsedMs(nowMs, last) <= VOICE_HANG_MS) return;

    uint32_t ended = 0;
    {
        CallInfoLock lock(0);
        if (lock.locked() && lock.info().active) {
            lock.info().active = false;
            lock.info().endMs = nowMs;
            ended = lock.info().source ? lock.info().source : 1;
        }
    }
    if (ended) lastHeardEnd(0, nowMs);   // terminator was lost: close it here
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
    if (!dmrId) return;
    {
        CallInfoLock lock(pdMS_TO_TICKS(20));
        if (lock.locked()) {
            if (const CacheEntry* c = cacheFind(dmrId)) {
                applyIdentity(dmrId, c->callsign, c->name, c->location);
                return;
            }
        }
    }
    static uint32_t lastId = 0;
    if (dmrId == lastId) return;   // already in flight
    lastId = dmrId;
    s_lookupRequestedId = dmrId;
    if (s_lookupTask) xTaskNotifyGive(s_lookupTask);
}

void lastHeardStart(uint32_t id, uint32_t talkgroup, bool privateCall, const char* callsign)
{
    if (!id) return;
    CallInfoLock lock(pdMS_TO_TICKS(20));
    if (!lock.locked()) return;

    // Move (or insert) the station to the front.
    size_t pos = s_heardCount;
    for (size_t i = 0; i < s_heardCount; ++i)
        if (s_heard[i].id == id) { pos = i; break; }
    HeardEntry e = {};
    if (pos < s_heardCount) {
        e = s_heard[pos];
    } else {
        pos = s_heardCount < LAST_HEARD_MAX ? s_heardCount++ : LAST_HEARD_MAX - 1;
        if (const CacheEntry* c = cacheFind(id)) {
            snprintf(e.callsign, sizeof(e.callsign), "%s", c->callsign);
            snprintf(e.name, sizeof(e.name), "%s", c->name);
            snprintf(e.location, sizeof(e.location), "%s", c->location);
        }
    }
    for (size_t i = pos; i > 0; --i) s_heard[i] = s_heard[i - 1];

    e.id = id;
    e.talkgroup = talkgroup;
    e.privateCall = privateCall;
    const uint32_t now = millis();
    if (!e.active) {
        e.startMs = now;
        e.durationMs = 0;
    }
    e.active = true;
    e.lastMs = now;
    if (callsign && callsign[0] && !e.callsign[0])
        snprintf(e.callsign, sizeof(e.callsign), "%s", callsign);
    s_heard[0] = e;
}

void lastHeardEnd(uint32_t id, uint32_t nowMs)
{
    CallInfoLock lock(pdMS_TO_TICKS(20));
    if (!lock.locked()) return;
    for (size_t i = 0; i < s_heardCount; ++i) {
        HeardEntry& h = s_heard[i];
        if (h.active && (h.id == id || !id)) {
            h.durationMs = nowMs - h.startMs;
            h.lastMs = nowMs;
            h.active = false;
        }
    }
}

size_t lastHeardSnapshot(HeardEntry* out, size_t max)
{
    CallInfoLock lock(pdMS_TO_TICKS(10));
    if (!lock.locked()) return 0;
    const size_t n = s_heardCount < max ? s_heardCount : max;
    for (size_t i = 0; i < n; ++i) out[i] = s_heard[i];
    return n;
}
