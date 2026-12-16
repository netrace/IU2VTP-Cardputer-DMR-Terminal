#include "web_server.h"

#include <ESPmDNS.h>
#include <esp_http_server.h>
#include <lwip/sockets.h>
#include <string.h>

#include "app_config.h"
#include "call_info.h"
#include "net_rewind.h"
#include "settings.h"
#include "tg_directory.h"
#include "ui_state.h"
#include "web_assets.h"
#include "wifi_mgr.h"

namespace {

constexpr int MAX_LISTENERS = 4;
constexpr uint8_t MSG_AUDIO = 1;
constexpr uint8_t MSG_CALL_START = 2;

httpd_handle_t s_server = nullptr;
int s_fds[MAX_LISTENERS] = {-1, -1, -1, -1};   // touched only in the httpd task
volatile uint8_t s_clientCount = 0;

struct Asset {
    const uint8_t* data;
    size_t len;
    const char* type;
};
const Asset ASSET_INDEX = {WEB_INDEX_HTML, sizeof(WEB_INDEX_HTML), "text/html; charset=utf-8"};
const Asset ASSET_APP = {WEB_APP_JS, sizeof(WEB_APP_JS), "application/javascript"};
const Asset ASSET_WASM = {WEB_AMBE_WASM, sizeof(WEB_AMBE_WASM), "application/wasm"};

// ------------------------------------------------------------
// WebSocket listeners
// ------------------------------------------------------------

void recount()
{
    uint8_t n = 0;
    for (int fd : s_fds) if (fd >= 0) ++n;
    s_clientCount = n;
}

void removeFd(int fd)
{
    for (int& f : s_fds) if (f == fd) f = -1;
    recount();
}

bool addFd(int fd)
{
    for (int f : s_fds) if (f == fd) return true;
    for (int& f : s_fds) {
        if (f < 0) {
            f = fd;
            recount();
            return true;
        }
    }
    return false;
}

void onSocketClose(httpd_handle_t, int fd)
{
    removeFd(fd);
    close(fd);
}

struct WsMsg {
    size_t len;
    uint8_t data[28];
};

// Runs in the httpd task (queued with httpd_queue_work).
void sendToListeners(void* arg)
{
    WsMsg* m = static_cast<WsMsg*>(arg);
    httpd_ws_frame_t frame = {};
    frame.final = true;
    frame.type = HTTPD_WS_TYPE_BINARY;
    frame.payload = m->data;
    frame.len = m->len;
    for (int& fd : s_fds) {
        if (fd < 0) continue;
        if (httpd_ws_get_fd_info(s_server, fd) != HTTPD_WS_CLIENT_WEBSOCKET ||
            httpd_ws_send_frame_async(s_server, fd, &frame) != ESP_OK) {
            fd = -1;
        }
    }
    recount();
    free(m);
}

void queueMessage(const uint8_t* data, size_t len)
{
    if (!s_server || !s_clientCount) return;
    WsMsg* m = static_cast<WsMsg*>(malloc(sizeof(WsMsg)));
    if (!m) return;
    m->len = len;
    memcpy(m->data, data, len);
    if (httpd_queue_work(s_server, sendToListeners, m) != ESP_OK) free(m);
}

esp_err_t wsHandler(httpd_req_t* req)
{
    if (req->method == HTTP_GET) {
        // Handshake done: register the listener (or refuse when full).
        return addFd(httpd_req_to_sockfd(req)) ? ESP_OK : ESP_FAIL;
    }
    // Clients do not send anything meaningful: read and drop.
    httpd_ws_frame_t frame = {};
    if (httpd_ws_recv_frame(req, &frame, 0) != ESP_OK) return ESP_FAIL;
    if (frame.len && frame.len <= 128) {
        uint8_t buf[128];
        frame.payload = buf;
        httpd_ws_recv_frame(req, &frame, frame.len);
    }
    return ESP_OK;
}

// ------------------------------------------------------------
// Static files and status JSON
// ------------------------------------------------------------

esp_err_t assetHandler(httpd_req_t* req)
{
    const Asset* a = static_cast<const Asset*>(req->user_ctx);
    httpd_resp_set_type(req, a->type);
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, reinterpret_cast<const char*>(a->data), a->len);
}

class Json {
public:
    explicit Json(size_t cap) : buf_(static_cast<char*>(malloc(cap))), cap_(cap) {}
    ~Json() { free(buf_); }
    bool ok() const { return buf_ && len_ < cap_; }
    const char* data() const { return buf_; }
    size_t size() const { return len_; }

    void raw(const char* s)
    {
        if (!buf_) return;
        while (*s && len_ + 1 < cap_) buf_[len_++] = *s++;
        buf_[len_] = 0;
    }
    void num(long v)
    {
        char t[16];
        snprintf(t, sizeof(t), "%ld", v);
        raw(t);
    }
    void str(const char* s)
    {
        raw("\"");
        char e[8];
        for (; s && *s; ++s) {
            const unsigned char c = (unsigned char)*s;
            if (c == '"' || c == '\\') { e[0] = '\\'; e[1] = c; e[2] = 0; raw(e); }
            else if (c < 0x20) { snprintf(e, sizeof(e), "\\u%04x", c); raw(e); }
            else { e[0] = c; e[1] = 0; raw(e); }
        }
        raw("\"");
    }
    void key(const char* k) { str(k); raw(":"); }

private:
    char* buf_;
    size_t cap_;
    size_t len_ = 0;
};

const char* stateText(const NetStatus& ns)
{
    if (!activeProfileReady()) return "NO NETWORK";
    if (!wifiConnected()) return "NO WI-FI";
    return netStateLabel(ns.state);
}

esp_err_t statusHandler(httpd_req_t* req)
{
    const uint32_t now = millis();
    const NetStatus ns = netStatus();
    CallInfo ci;
    const bool haveCi = callInfoSnapshot(ci, pdMS_TO_TICKS(20));
    static HeardEntry heard[LAST_HEARD_MAX];   // httpd runs one request at a time
    const size_t nHeard = lastHeardSnapshot(heard, LAST_HEARD_MAX);
    const bool priv = g_ui.txMode == TxCallMode::PRIVATE;

    Json j(6144);
    j.raw("{");
    j.key("v"); j.str(APP_VERSION);
    j.raw(","); j.key("net"); j.str(profileName());
    j.raw(","); j.key("state"); j.str(stateText(ns));
    j.raw(","); j.key("tg"); j.num(settings.activeTG);
    j.raw(","); j.key("tgName"); j.str(tgDisplayName(settings.activeTG));
    j.raw(","); j.key("mode"); j.str(priv ? "PRIVATE" : "GROUP");
    if (priv) {
        const char* name = tgDirectoryName(settings.privateId);
        for (size_t i = 0; !name[0] && i < nHeard; ++i)
            if (heard[i].id == settings.privateId) name = heard[i].callsign;
        j.raw(","); j.key("priv"); j.num(settings.privateId);
        j.raw(","); j.key("privName"); j.str(name);
    }
    j.raw(","); j.key("rssi"); j.num(wifiRssi());
    j.raw(","); j.key("agc"); j.raw("{");
    j.key("on"); j.raw(settings.agcEnabled ? "true" : "false");
    j.raw(","); j.key("level"); j.num(settings.agcLevel);
    j.raw(","); j.key("max"); j.num(settings.agcMaxBoostDb);
    j.raw("}");

    j.raw(","); j.key("call");
    if (haveCi && ci.active) {
        j.raw("{\"active\":true,");
        j.key("src"); j.num(ci.source);
        j.raw(","); j.key("dst"); j.num(ci.destination);
        j.raw(","); j.key("priv"); j.raw(ci.privateCall ? "true" : "false");
        j.raw(","); j.key("call"); j.str(ci.callsign);
        j.raw(","); j.key("name"); j.str(ci.name);
        j.raw(","); j.key("loc"); j.str(ci.location);
        j.raw(","); j.key("ms"); j.num(now - ci.startMs);
        j.raw("}");
    } else {
        j.raw("null");
    }

    j.raw(","); j.key("heard"); j.raw("[");
    for (size_t i = 0; i < nHeard; ++i) {
        const HeardEntry& h = heard[i];
        if (i) j.raw(",");
        j.raw("{"); j.key("id"); j.num(h.id);
        j.raw(","); j.key("call"); j.str(h.callsign);
        j.raw(","); j.key("name"); j.str(h.name);
        j.raw(","); j.key("loc"); j.str(h.location);
        j.raw(","); j.key("tg"); j.num(h.talkgroup);
        j.raw(","); j.key("ago"); j.num((now - h.lastMs) / 1000);
        j.raw(","); j.key("active"); j.raw(h.active ? "true" : "false");
        j.raw("}");
    }
    j.raw("]}");

    if (!j.ok()) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, j.data(), j.size());
}

void addRoute(const char* uri, esp_err_t (*handler)(httpd_req_t*), void* ctx, bool ws = false)
{
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = HTTP_GET;
    u.handler = handler;
    u.user_ctx = ctx;
    u.is_websocket = ws;
    httpd_register_uri_handler(s_server, &u);
}

bool startServer()
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.core_id = 0;
    cfg.task_priority = 2;          // below the DMR net task (6)
    cfg.stack_size = 6144;
    cfg.max_open_sockets = 7;
    cfg.lru_purge_enable = true;
    cfg.close_fn = onSocketClose;
    if (httpd_start(&s_server, &cfg) != ESP_OK) {
        s_server = nullptr;
        return false;
    }
    addRoute("/", assetHandler, (void*)&ASSET_INDEX);
    addRoute("/index.html", assetHandler, (void*)&ASSET_INDEX);
    addRoute("/app.js", assetHandler, (void*)&ASSET_APP);
    addRoute("/ambe.wasm", assetHandler, (void*)&ASSET_WASM);
    addRoute("/api/status", statusHandler, nullptr);
    addRoute("/ws", wsHandler, nullptr, true);
    return true;
}

} // namespace

void webServerService()
{
    static bool started = false;
    static bool mdnsStarted = false;
    if (!wifiConnected()) return;

    if (!started) {
        started = startServer();
        Serial.printf("[WEB] server %s, http://%s.local\n", started ? "started" : "FAILED", WEB_HOSTNAME);
    }
    if (!mdnsStarted && MDNS.begin(WEB_HOSTNAME)) {
        MDNS.addService("http", "tcp", 80);
        mdnsStarted = true;
    }
}

bool webServerRunning() { return s_server != nullptr; }
uint8_t webClientCount() { return s_clientCount; }

void webPushCallStart()
{
    const uint8_t msg = MSG_CALL_START;
    queueMessage(&msg, 1);
}

void webPushAudio(const uint8_t payload27[27])
{
    uint8_t msg[28];
    msg[0] = MSG_AUDIO;
    memcpy(msg + 1, payload27, 27);
    queueMessage(msg, sizeof(msg));
}
