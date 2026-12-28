#include "web_server.h"

#include <ESPmDNS.h>
#include <esp_http_server.h>
#include <lwip/sockets.h>
#include <string.h>

#include "app_config.h"
#include "call_info.h"
#include "mini_json.h"
#include "net_rewind.h"
#include "settings.h"
#include "tg_directory.h"
#include "tx_voice.h"
#include "ui_state.h"
#include "web_assets.h"
#include "web_config.h"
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
// Third party notices (mbelib ISC, blip25 MIT, ...) travel with the firmware.
const Asset ASSET_LICENSES = {WEB_LICENSES_TXT, sizeof(WEB_LICENSES_TXT), "text/plain; charset=utf-8"};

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

// ------------------------------------------------------------
// Settings API (paired browsers only, see web_config.h)
// ------------------------------------------------------------

constexpr size_t MAX_BODY = 768;
constexpr uint32_t CMD_TIMEOUT_MS = 2000;

esp_err_t sendJson(httpd_req_t* req, const char* status, const Json& j)
{
    if (!j.ok()) return httpd_resp_send_500(req);
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, j.data(), j.size());
}

esp_err_t sendOk(httpd_req_t* req)
{
    Json j(32);
    j.raw("{\"ok\":true}");
    return sendJson(req, nullptr, j);
}

esp_err_t sendError(httpd_req_t* req, const char* status, const char* msg)
{
    Json j(160);
    j.raw("{\"ok\":false,");
    j.key("error"); j.str(msg);
    j.raw("}");
    return sendJson(req, status, j);
}

// Reads the request body into buf (NUL terminated). Returns its length, or
// -1 after answering with an error.
int readBody(httpd_req_t* req, char* buf, size_t cap)
{
    if (req->content_len >= cap) {
        sendError(req, "413 Payload Too Large", "Request too large");
        return -1;
    }
    size_t got = 0;
    while (got < req->content_len) {
        const int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) {
            sendError(req, "400 Bad Request", "Incomplete request");
            return -1;
        }
        got += r;
    }
    buf[got] = 0;
    if (!mjson::valid(buf, got)) {
        sendError(req, "400 Bad Request", "Malformed JSON");
        return -1;
    }
    return (int)got;
}

// Requests that change settings carry the session token in X-Token. A
// custom header also keeps other web sites from posting here: browsers
// only send it cross origin after a CORS preflight, which is not answered.
bool authorized(httpd_req_t* req)
{
    char tok[WEB_TOKEN_LEN + 2];
    if (httpd_req_get_hdr_value_str(req, "X-Token", tok, sizeof(tok)) != ESP_OK) return false;
    const bool ok = webTokenValid(tok);
    memset(tok, 0, sizeof(tok));
    return ok;
}

esp_err_t needPairing(httpd_req_t* req)
{
    return sendError(req, "401 Unauthorized", "Pair with the device first");
}

esp_err_t pairStartHandler(httpd_req_t* req)
{
    switch (webPairStart()) {
        case PairStart::OK: {
            Json j(48);
            j.raw("{\"ok\":true,");
            j.key("ttl"); j.num(WEB_PIN_TTL_MS / 1000);
            j.raw("}");
            return sendJson(req, nullptr, j);
        }
        case PairStart::COOLDOWN:
            return sendError(req, "429 Too Many Requests", "Wait a few seconds and try again");
        case PairStart::LOCKED:
        default:
            return sendError(req, "423 Locked", "Too many wrong PINs: restart the Cardputer");
    }
}

esp_err_t pairHandler(httpd_req_t* req)
{
    char body[128];
    const int len = readBody(req, body, sizeof(body));
    if (len < 0) return ESP_OK;
    mjson::Value pin;
    if (!mjson::get(body, len, "pin", pin) || pin.type != mjson::Type::STRING)
        return sendError(req, "400 Bad Request", "Missing PIN");

    char token[WEB_TOKEN_LEN + 1] = "";
    const PairCheck r = webPairVerify(pin.str, token);
    memset(&pin, 0, sizeof(pin));
    memset(body, 0, sizeof(body));
    switch (r) {
        case PairCheck::OK: {
            Json j(96);
            j.raw("{\"ok\":true,");
            j.key("token"); j.str(token);
            j.raw("}");
            memset(token, 0, sizeof(token));
            return sendJson(req, nullptr, j);
        }
        case PairCheck::WRONG:  return sendError(req, "403 Forbidden", "Wrong PIN");
        case PairCheck::NO_PIN: return sendError(req, "410 Gone", "PIN expired: request a new one");
        case PairCheck::LOCKED:
        default:                return sendError(req, "423 Locked", "Too many wrong PINs: restart the Cardputer");
    }
}

esp_err_t unpairHandler(httpd_req_t* req)
{
    if (!authorized(req)) return needPairing(req);
    webUnpair();
    return sendOk(req);
}

// Networks without their passwords: only whether one is stored.
esp_err_t networksHandler(httpd_req_t* req)
{
    if (!authorized(req)) return needPairing(req);
    Json j(2048);
    j.raw("{\"ok\":true,");
    j.key("active"); j.num(settings.activeProfileIndex);
    j.raw(","); j.key("max"); j.num(MAX_PROFILES);
    j.raw(","); j.key("tx"); j.raw(txVoiceActive() ? "true" : "false");
    j.raw(","); j.key("list"); j.raw("[");
    const uint8_t n = settings.profileCount < MAX_PROFILES ? settings.profileCount : MAX_PROFILES;
    for (uint8_t i = 0; i < n; ++i) {
        const DmrProfile& p = settings.profiles[i];
        if (i) j.raw(",");
        j.raw("{"); j.key("name"); j.str(p.name);
        j.raw(","); j.key("host"); j.str(p.host);
        j.raw(","); j.key("port"); j.num(p.port);
        j.raw(","); j.key("id"); j.num((long)p.radioId);
        j.raw(","); j.key("hasPassword"); j.raw(p.password[0] ? "true" : "false");
        j.raw(","); j.key("ready"); j.raw(profileReady(i) ? "true" : "false");
        j.raw("}");
    }
    j.raw("]}");
    return sendJson(req, nullptr, j);
}

esp_err_t runCommand(httpd_req_t* req, WebCmd& cmd)
{
    WebResult res;
    if (!webCmdRun(cmd, res, CMD_TIMEOUT_MS))
        return sendError(req, "503 Service Unavailable", "Device busy, try again");
    if (!res.ok) return sendError(req, "409 Conflict", res.error);
    Json j(48);
    j.raw("{\"ok\":true,");
    j.key("index"); j.num(res.index);
    j.raw("}");
    return sendJson(req, nullptr, j);
}

bool readIndex(const char* body, int len, int8_t& index, bool allowNew)
{
    mjson::Value v;
    if (!mjson::get(body, len, "index", v) || v.type != mjson::Type::NUMBER) return false;
    if (v.num < (allowNew ? -1 : 0) || v.num >= MAX_PROFILES) return false;
    index = (int8_t)v.num;
    return true;
}

// Reads a string field into out. Missing is allowed when optional.
bool readText(const char* body, int len, const char* key, char* out, size_t cap, bool optional)
{
    mjson::Value v;
    const bool has = mjson::get(body, len, key, v) && v.type == mjson::Type::STRING;
    if (!has) {
        out[0] = 0;
        return optional;
    }
    const bool ok = !v.tooLong && strlen(v.str) < cap && mjson::printable(v.str);
    if (ok) memcpy(out, v.str, strlen(v.str) + 1);
    memset(&v, 0, sizeof(v));
    return ok;
}

esp_err_t netSaveHandler(httpd_req_t* req)
{
    if (!authorized(req)) return needPairing(req);
    char body[MAX_BODY];
    const int len = readBody(req, body, sizeof(body));
    if (len < 0) return ESP_OK;

    WebCmd cmd;
    cmd.op = WebOp::SAVE_PROFILE;
    DmrProfile& p = cmd.profile;
    const char* err = nullptr;
    mjson::Value port, id;
    if (!readIndex(body, len, cmd.index, true)) {
        err = "Invalid network index";
    } else if (!readText(body, len, "name", p.name, sizeof(p.name), false) || !p.name[0]) {
        err = "Name: 1 to 17 characters";
    } else if (!readText(body, len, "host", p.host, sizeof(p.host), false) || strchr(p.host, ' ')) {
        err = "Server host: up to 63 characters, no spaces";
    } else if (!mjson::get(body, len, "port", port) || port.type != mjson::Type::NUMBER ||
               port.num < 1 || port.num > 65535) {
        err = "Port: 1 to 65535";
    } else if (!mjson::get(body, len, "id", id) || id.type != mjson::Type::NUMBER || id.num < 0 ||
               (id.num != 0 && !dmrIdValid((uint32_t)id.num))) {
        err = "Invalid DMR ID";
    } else if (!readText(body, len, "password", p.password, sizeof(p.password), true)) {
        err = "Password: up to 47 printable characters";
    } else {
        p.port = (uint16_t)port.num;
        p.radioId = (uint32_t)id.num;
        cmd.keepPassword = !p.password[0];   // empty or missing keeps the stored one
    }
    memset(body, 0, sizeof(body));
    if (err) {
        memset(p.password, 0, sizeof(p.password));
        return sendError(req, "400 Bad Request", err);
    }
    p.enabled = true;
    return runCommand(req, cmd);
}

esp_err_t netIndexHandler(httpd_req_t* req, WebOp op)
{
    if (!authorized(req)) return needPairing(req);
    char body[96];
    const int len = readBody(req, body, sizeof(body));
    if (len < 0) return ESP_OK;
    WebCmd cmd;
    cmd.op = op;
    if (!readIndex(body, len, cmd.index, false))
        return sendError(req, "400 Bad Request", "Invalid network index");
    return runCommand(req, cmd);
}

esp_err_t netDeleteHandler(httpd_req_t* req) { return netIndexHandler(req, WebOp::DELETE_PROFILE); }
esp_err_t netActivateHandler(httpd_req_t* req) { return netIndexHandler(req, WebOp::ACTIVATE_PROFILE); }

void addRoute(const char* uri, esp_err_t (*handler)(httpd_req_t*), void* ctx, bool ws = false,
              httpd_method_t method = HTTP_GET)
{
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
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
    cfg.stack_size = 8192;          // settings API parses JSON on the stack
    cfg.max_open_sockets = 7;
    cfg.max_uri_handlers = 16;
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
    addRoute("/licenses", assetHandler, (void*)&ASSET_LICENSES);
    addRoute("/api/status", statusHandler, nullptr);
    addRoute("/ws", wsHandler, nullptr, true);
    addRoute("/api/pair/start", pairStartHandler, nullptr, false, HTTP_POST);
    addRoute("/api/pair", pairHandler, nullptr, false, HTTP_POST);
    addRoute("/api/unpair", unpairHandler, nullptr, false, HTTP_POST);
    addRoute("/api/networks", networksHandler, nullptr);
    addRoute("/api/networks/save", netSaveHandler, nullptr, false, HTTP_POST);
    addRoute("/api/networks/delete", netDeleteHandler, nullptr, false, HTTP_POST);
    addRoute("/api/networks/activate", netActivateHandler, nullptr, false, HTTP_POST);
    return true;
}

} // namespace

void webServerService()
{
    static bool started = false;
    static bool mdnsStarted = false;
    if (!wifiConnected()) return;

    if (!started) {
        webConfigBegin();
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
