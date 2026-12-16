#include "net_rewind.h"

#include <WiFi.h>
#include <lwip/sockets.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include "app_config.h"
#include "call_info.h"
#include "rewind_tx_protocol.h"
#include "rtos.h"
#include "rx_audio.h"
#include "web_server.h"

namespace {

// ------------------------------------------------------------
// Protocol constants
// ------------------------------------------------------------

constexpr char REWIND_SIGN[] = "REWIND01";
constexpr size_t HEADER_LEN = REWIND_TX_HEADER_LEN;

enum PacketType : uint16_t {
    PKT_KEEPALIVE       = 0x0000,
    PKT_CLOSE           = 0x0001,
    PKT_CHALLENGE       = 0x0002,
    PKT_AUTHENTICATION  = 0x0003,
    PKT_REDIRECTION     = 0x0008,
    PKT_REPORT          = 0x0100,
    PKT_BUSY_NOTICE     = 0x0200,
    PKT_CONFIGURATION   = 0x0900,
    PKT_SUBSCRIPTION    = 0x0901,
    PKT_CANCELLING      = 0x0902,
    PKT_DMR_HEADER_FLC  = 0x0911,
    PKT_DMR_TERMINATOR  = 0x0912,
    PKT_DMR_AUDIO       = 0x0920,
    PKT_DMR_EMBEDDED    = 0x0927,
    PKT_SUPERHEADER     = 0x0928,   // RX metadata only, never the TX opener
    PKT_FAILURE         = 0x0929,
};

constexpr uint8_t SERVICE_OPEN_TERMINAL = 0x21;
constexpr uint32_t SESSION_PRIVATE_VOICE = 5;
constexpr uint32_t SESSION_GROUP_VOICE = 7;
constexpr uint16_t REWIND_FLAG_REAL_TIME_1 = 0x0001;
constexpr uint32_t REWIND_OPTION_SUPER_HEADER = 1u << 0;

constexpr char KEEPALIVE_DESC[] = "IU2VTP-Cardputer-DMR-Terminal " IU2VTP_APP_VERSION;

// Timers.
constexpr uint32_t KEEPALIVE_PERIOD_MS = 5000;
constexpr uint32_t LOGIN_KEEPALIVE_PERIOD_MS = 20000;
constexpr uint32_t AUTH_TIMEOUT_MS = 10000;
constexpr uint32_t SUBSCRIBE_RETRY_MS = 1500;
constexpr uint32_t SERVER_SILENCE_MS = 30000;
constexpr uint32_t RECONNECT_RETRY_MS = 10000;

// TX pacing: one 27 byte packet (3 x 20 ms AMBE frames) every 60 ms.
constexpr uint32_t TX_PACKET_PERIOD_US = 60000UL;
constexpr uint32_t TX_END_FLUSH_MS = 3000;
constexpr size_t TX_QUEUE_DEPTH = 16;

// ------------------------------------------------------------
// Commands
// ------------------------------------------------------------

enum class CmdType : uint8_t { CONNECT, DISCONNECT, SWITCH_TG, TX_BEGIN, TX_END, TX_ABORT };

struct NetCmd {
    CmdType type;
    union {
        NetConnectParams connect;
        uint32_t tg;
        struct { uint32_t src; uint32_t dst; bool priv; } tx;
    };
};

struct TxPacket {
    uint8_t payload[27];
};

QueueHandle_t s_cmdQueue = nullptr;
QueueHandle_t s_txQueue = nullptr;

// Published status.
portMUX_TYPE s_statusMux = portMUX_INITIALIZER_UNLOCKED;
NetStatus s_status = {};

// ------------------------------------------------------------
// Net task private state (touched only by the net task)
// ------------------------------------------------------------

int s_sock = -1;
NetConnectParams s_params = {};
bool s_haveParams = false;
NetState s_state = NetState::OFFLINE;
uint32_t s_stateSinceMs = 0;
uint32_t s_serverIp = 0;
uint32_t s_retryAtMs = 0;

// Separate sequence spaces. Realtime is monotonic for a connection.
uint32_t s_seqNo = 0;
uint32_t s_realtimeSeqNo = 0;

uint32_t s_lastKeepaliveTxMs = 0;
uint32_t s_lastKeepaliveAckMs = 0;
uint32_t s_lastSubscribeTxMs = 0;
uint32_t s_rxAudioPackets = 0;

bool s_txAnnounced = false;
bool s_txEnding = false;
uint32_t s_txEndDeadlineMs = 0;
uint32_t s_txNextDueUs = 0;
uint32_t s_txSent = 0;
uint32_t s_txErrors = 0;

// ------------------------------------------------------------
// Helpers
// ------------------------------------------------------------

inline void put32le(uint8_t* p, uint32_t v)
{
    p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff;
}
inline uint16_t get16le(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
inline uint32_t get32le(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline uint32_t get24be(const uint8_t* p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

void printHex(const uint8_t* p, size_t n)
{
    char line[3 * 40 + 1];
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < sizeof(line); ++i)
        o += snprintf(line + o, sizeof(line) - o, i ? " %02X" : "%02X", p[i]);
    Serial.println(line);
}

void copyRewindCallsign(char* dst, size_t dstLen, const uint8_t* src10)
{
    size_t n = 0;
    while (n < 10 && n + 1 < dstLen && src10[n]) {
        dst[n] = (char)src10[n];
        ++n;
    }
    while (n > 0 && dst[n - 1] == ' ') --n;
    dst[n] = 0;
}

bool wifiUp() { return eventSet(EV_WIFI_UP); }

void publish(const char* error = nullptr)
{
    portENTER_CRITICAL(&s_statusMux);
    s_status.state = s_state;
    s_status.talkgroup = s_params.talkgroup;
    s_status.serverIp = s_serverIp;
    s_status.rxAudioPackets = s_rxAudioPackets;
    s_status.txSent = s_txSent;
    s_status.txErrors = s_txErrors;
    if (error) {
        strncpy(s_status.error, error, sizeof(s_status.error) - 1);
        s_status.error[sizeof(s_status.error) - 1] = 0;
    }
    portEXIT_CRITICAL(&s_statusMux);
}

void setState(NetState st, const char* error = nullptr)
{
    if (st != s_state) {
        s_state = st;
        s_stateSinceMs = millis();
    }
    if (st == NetState::SUBSCRIBED) xEventGroupSetBits(g_events, EV_NET_READY);
    else xEventGroupClearBits(g_events, EV_NET_READY);
    publish(error);
}

// ------------------------------------------------------------
// UDP transport (lwIP BSD socket, non blocking)
// ------------------------------------------------------------

// Never use UDP before Wi-Fi is ready.
bool ensureUdpStarted()
{
    if (s_sock >= 0) return true;
    if (!wifiUp()) {
        Serial.println("[UDP] not started: Wi-Fi not connected");
        return false;
    }

    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) {
        Serial.println("[UDP] socket() failed");
        return false;
    }

    const int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    sockaddr_in local = {};
    local.sin_family = AF_INET;
    local.sin_port = htons(DMR_LOCAL_UDP_PORT);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        Serial.printf("[UDP] bind(%u) failed\n", DMR_LOCAL_UDP_PORT);
        close(s);
        return false;
    }
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);

    s_sock = s;
    Serial.printf("[UDP] local socket %u OK\n", DMR_LOCAL_UDP_PORT);
    return true;
}

void stopUdp()
{
    if (s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
        Serial.println("[UDP] closed");
    }
}

bool sendRewindPacket(uint16_t type, uint16_t flags, uint32_t sequence,
                      const uint8_t* payload, uint16_t payloadLen)
{
    if (!wifiUp() || s_sock < 0 || !s_serverIp) return false;

    uint8_t buf[HEADER_LEN + 96];
    if (payloadLen > sizeof(buf) - HEADER_LEN) return false;

    rewindTxBuildHeader(buf, type, flags, sequence, payloadLen);
    if (payload && payloadLen) memcpy(buf + HEADER_LEN, payload, payloadLen);

    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(s_params.port ? s_params.port : DMR_DEFAULT_PORT);
    to.sin_addr.s_addr = s_serverIp;

    const size_t len = HEADER_LEN + payloadLen;
    return sendto(s_sock, buf, len, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == (int)len;
}

void sendControl(uint16_t type, const uint8_t* payload, uint16_t payloadLen)
{
    if (!sendRewindPacket(type, 0, s_seqNo++, payload, payloadLen))
        Serial.printf("[TX CTRL] failed type=0x%04X\n", type);
}

bool sendRealtime(uint16_t type, const uint8_t* payload, uint16_t payloadLen)
{
    // Reference clients use incrementAndGet(): the first realtime packet is 1.
    const uint32_t seq = ++s_realtimeSeqNo;
    if (type != PKT_DMR_AUDIO || seq < 8) {
        Serial.printf("[TX RT] type=0x%04X seq=%lu len=%u%s",
                      type, (unsigned long)seq, payloadLen,
                      (payload && payloadLen) ? " payload=" : "\n");
        if (payload && payloadLen) printHex(payload, payloadLen);
    }
    const bool ok = sendRewindPacket(type, REWIND_FLAG_REAL_TIME_1, seq, payload, payloadLen);
    if (!ok) {
        ++s_txErrors;
        Serial.printf("[TX RT] failed type=0x%04X seq=%lu\n", type, (unsigned long)seq);
    }
    return ok;
}

// ------------------------------------------------------------
// Control messages
// ------------------------------------------------------------

void sendKeepalive()
{
    uint8_t payload[5 + sizeof(KEEPALIVE_DESC) - 1];
    put32le(payload, s_params.radioId);
    payload[4] = SERVICE_OPEN_TERMINAL;
    memcpy(payload + 5, KEEPALIVE_DESC, sizeof(KEEPALIVE_DESC) - 1);
    sendControl(PKT_KEEPALIVE, payload, sizeof(payload));
    s_lastKeepaliveTxMs = millis();
}

void sendAuthentication(const uint8_t token[4])
{
    // SHA-256(challenge token || password), no heap allocation.
    uint8_t buf[4 + sizeof(s_params.password)];
    const size_t passLen = strnlen(s_params.password, sizeof(s_params.password));
    memcpy(buf, token, 4);
    memcpy(buf + 4, s_params.password, passLen);

    uint8_t digest[32];
#if MBEDTLS_VERSION_MAJOR >= 3
    mbedtls_sha256(buf, 4 + passLen, digest, 0);
#else
    mbedtls_sha256_ret(buf, 4 + passLen, digest, 0);
#endif
    memset(buf, 0, sizeof(buf));

    sendControl(PKT_AUTHENTICATION, digest, sizeof(digest));
    setState(NetState::WAIT_AUTH_ACK);
    Serial.println("[TX CTRL] AUTHENTICATION");
}

void sendConfiguration()
{
    uint8_t payload[4];
    put32le(payload, REWIND_OPTION_SUPER_HEADER);
    sendControl(PKT_CONFIGURATION, payload, sizeof(payload));
}

void sendSubscription()
{
    uint8_t payload[8];
    put32le(payload + 0, SESSION_GROUP_VOICE);
    put32le(payload + 4, s_params.talkgroup);
    sendControl(PKT_SUBSCRIPTION, payload, sizeof(payload));
    s_lastSubscribeTxMs = millis();
    setState(NetState::WAIT_SUB_ACK);
    Serial.printf("[TX CTRL] SUBSCRIBE TG %lu\n", (unsigned long)s_params.talkgroup);
}

void sendCancellation(uint32_t tg)
{
    uint8_t payload[8];
    put32le(payload + 0, SESSION_GROUP_VOICE);
    put32le(payload + 4, tg);
    sendControl(PKT_CANCELLING, payload, sizeof(payload));
    Serial.printf("[TX CTRL] CANCEL TG %lu\n", (unsigned long)tg);
}

bool subscribedOrPending()
{
    return s_state == NetState::SUBSCRIBED || s_state == NetState::WAIT_SUB_ACK;
}

// ------------------------------------------------------------
// TX session (net side)
// ------------------------------------------------------------

void txFinish(bool sendTerminator, EventBits_t extraBits)
{
    if (s_txAnnounced && sendTerminator && sendRealtime(PKT_DMR_TERMINATOR, nullptr, 0))
        Serial.println("[PTT/TX] TERMINATOR");
    s_txAnnounced = false;
    s_txEnding = false;
    xQueueReset(s_txQueue);
    xEventGroupClearBits(g_events, EV_TX_ANNOUNCED);
    xEventGroupSetBits(g_events, EV_TX_DONE | extraBits);
    publish();
}

void txAbort(const char* reason, bool sendTerminator)
{
    if (!s_txAnnounced && !s_txEnding) return;
    Serial.printf("[PTT/TX] abort: %s\n", reason);
    txFinish(sendTerminator, EV_TX_ABORT);
}

void txBegin(uint32_t src, uint32_t dst, bool priv)
{
    if (s_state != NetState::SUBSCRIBED) {
        xEventGroupSetBits(g_events, EV_TX_ABORT | EV_TX_DONE);
        return;
    }

    uint8_t lc[REWIND_TX_VOICE_LC_LEN];
    rewindTxBuildVoiceLc(lc, src, dst, priv);

    // Verified call setup: the Voice LC header (0x0911) twice before audio.
    if (!sendRealtime(PKT_DMR_HEADER_FLC, lc, sizeof(lc)) ||
        !sendRealtime(PKT_DMR_HEADER_FLC, lc, sizeof(lc))) {
        xEventGroupSetBits(g_events, EV_TX_ABORT | EV_TX_DONE);
        return;
    }

    Serial.printf("[PTT/TX] VOICE LC x2 %s src=%lu dst=%lu\n",
                  priv ? "PRIVATE" : "GROUP", (unsigned long)src, (unsigned long)dst);

    s_txAnnounced = true;
    s_txEnding = false;
    s_txSent = 0;
    s_txErrors = 0;
    s_txNextDueUs = micros();
    xEventGroupSetBits(g_events, EV_TX_ANNOUNCED);
}

void txPace()
{
    if (!s_txAnnounced) return;

    const uint32_t nowUs = micros();
    if ((int32_t)(nowUs - s_txNextDueUs) >= 0) {
        TxPacket pkt;
        if (xQueueReceive(s_txQueue, &pkt, 0) == pdTRUE) {
            if (sendRealtime(PKT_DMR_AUDIO, pkt.payload, sizeof(pkt.payload)))
                ++s_txSent;
            s_txNextDueUs += TX_PACKET_PERIOD_US;
            // After a stall do not burst old voice packets.
            if ((int32_t)(nowUs - s_txNextDueUs) > (int32_t)(TX_PACKET_PERIOD_US * 3UL))
                s_txNextDueUs = nowUs + TX_PACKET_PERIOD_US;
        }
    }

    if (s_txEnding &&
        (uxQueueMessagesWaiting(s_txQueue) == 0 ||
         (int32_t)(millis() - s_txEndDeadlineMs) >= 0)) {
        txFinish(true, 0);
    }
}

// ------------------------------------------------------------
// Connection management
// ------------------------------------------------------------

void startConnection()
{
    s_retryAtMs = 0;

    if (!s_haveParams) {
        setState(NetState::OFFLINE, "No DMR profile");
        return;
    }
    if (!wifiUp()) {
        setState(NetState::OFFLINE, "No Wi-Fi");
        return;
    }
    if (!ensureUdpStarted()) {
        s_retryAtMs = millis() + RECONNECT_RETRY_MS;
        setState(NetState::OFFLINE, "UDP unavailable");
        return;
    }

    setState(NetState::RESOLVING, "");
    IPAddress ip;
    Serial.printf("[DMR] DNS %s ...\n", s_params.host);
    if (!WiFi.hostByName(s_params.host, ip) || (uint32_t)ip == 0) {
        s_serverIp = 0;
        s_retryAtMs = millis() + RECONNECT_RETRY_MS;
        setState(NetState::OFFLINE, "DNS failed");
        return;
    }
    s_serverIp = (uint32_t)ip;
    Serial.printf("[DMR] server %s -> %s:%u\n", s_params.host,
                  ip.toString().c_str(), s_params.port);

    s_seqNo = 0;
    s_realtimeSeqNo = 0;
    s_lastKeepaliveTxMs = 0;
    s_lastKeepaliveAckMs = 0;
    s_lastSubscribeTxMs = 0;
    callInfoReset(s_params.talkgroup);
    rxAudioFlush();
    setState(NetState::WAIT_CHALLENGE);
    sendKeepalive();
}

void dropConnection(NetState st, const char* why)
{
    txAbort(why, false);
    setState(st, why);
}

// ------------------------------------------------------------
// Incoming packets
// ------------------------------------------------------------

void onCallHeader(const uint8_t* p, uint16_t flags, uint32_t seq)
{
    const uint8_t flco = p[0];
    const uint32_t dst = get24be(p + 3);
    const uint32_t src = get24be(p + 6);
    const bool priv = (flco & 0x3F) == 3;
    bool newCall = false;

    {
        CallInfoLock lock(pdMS_TO_TICKS(20));
        if (lock.locked()) {
            CallInfo& ci = lock.info();
            const bool sameCall = ci.active && ci.source == src && ci.destination == dst;
            newCall = !sameCall;
            ci.active = true;
            ci.metadataValid = (src != 0 || dst != 0);
            ci.privateCall = priv;
            ci.flcByte1 = flco;
            ci.feature = p[1];
            ci.service = p[2];
            ci.rewindFlags = flags;
            ci.source = src;
            ci.destination = dst;
            if (!sameCall) {
                ci.startMs = millis();
                ci.packets = 0;
            }
            ci.endMs = 0;
            ci.lastSeq = seq;
        }
    }
    if (newCall) webPushCallStart();
    lastHeardStart(src, dst, priv, nullptr);
    callsignLookupRequest(src);
    Serial.printf("[CALL/FLC] %s %lu <- %lu\n", priv ? "PRIVATE" : "GROUP",
                  (unsigned long)dst, (unsigned long)src);
}

void onSuperHeader(const uint8_t* p, uint16_t flags, uint32_t seq)
{
    const uint32_t sessionType = get32le(p + 0);
    const uint32_t src = get32le(p + 4);
    const uint32_t dst = get32le(p + 8);
    char srcCall[12];
    char dstCall[12];
    copyRewindCallsign(srcCall, sizeof(srcCall), p + 12);
    copyRewindCallsign(dstCall, sizeof(dstCall), p + 22);
    bool newCall = false;

    {
        CallInfoLock lock(pdMS_TO_TICKS(20));
        if (lock.locked()) {
            CallInfo& ci = lock.info();
            const bool sameCall = ci.active && ci.source == src && ci.destination == dst;
            newCall = !sameCall;
            ci.active = true;
            ci.metadataValid = (src != 0 || dst != 0);
            ci.privateCall = (sessionType == SESSION_PRIVATE_VOICE);
            ci.source = src;
            ci.destination = dst;
            ci.rewindFlags = flags;
            ci.lastSeq = seq;
            if (!sameCall) {
                ci.startMs = millis();
                ci.packets = 0;
            }
            ci.endMs = 0;
            if (srcCall[0]) snprintf(ci.callsign, sizeof(ci.callsign), "%s", srcCall);
            if (dstCall[0]) snprintf(ci.targetCall, sizeof(ci.targetCall), "%s", dstCall);
        }
    }
    // Always look up: the super header has the callsign but no name/location.
    if (newCall) webPushCallStart();
    lastHeardStart(src, dst, sessionType == SESSION_PRIVATE_VOICE, srcCall);
    callsignLookupRequest(src);
    Serial.printf("[CALL/SUPER] type=%lu %lu(%s) -> %lu(%s)\n",
                  (unsigned long)sessionType, (unsigned long)src, srcCall,
                  (unsigned long)dst, dstCall);
}

void onAudio(const uint8_t* p, uint16_t flags, uint32_t seq)
{
    const uint32_t now = millis();
    ++s_rxAudioPackets;
    callInfoNoteVoicePacket(now);

    // Half duplex: no RX playback while the microphone owns the audio path.
    if (!eventSet(EV_TX_ACTIVE)) rxAudioPush(p);
    // Web listeners get every packet immediately (no speaker prebuffer).
    webPushAudio(p);

    CallInfoLock lock(0);
    if (lock.locked()) {
        // Audio proves activity but carries no IDs: never invent metadata.
        CallInfo& ci = lock.info();
        if (!ci.active) {
            webPushCallStart();   // a call that starts without a header
            ci.active = true;
            ci.startMs = now;
            ci.packets = 0;
        }
        ci.packets++;
        ci.lastSeq = seq;
        ci.rewindFlags = flags;
    }
}

void onTerminator(const uint8_t* p, uint32_t seq)
{
    const uint32_t dst = get24be(p + 3);
    const uint32_t src = get24be(p + 6);
    {
        CallInfoLock lock(pdMS_TO_TICKS(20));
        if (lock.locked()) {
            CallInfo& ci = lock.info();
            if (src) {
                ci.source = src;
                ci.metadataValid = true;
            }
            if (dst) ci.destination = dst;
            ci.active = false;
            ci.endMs = millis();
            ci.lastSeq = seq;
        }
    }
    lastHeardEnd(src, millis());
    if (src) callsignLookupRequest(src);
    Serial.printf("[CALL] END %lu <- %lu\n", (unsigned long)dst, (unsigned long)src);
}

void handlePacket(const uint8_t* buf, size_t n)
{
    if (n < HEADER_LEN || memcmp(buf, REWIND_SIGN, 8) != 0) return;

    const uint16_t type = get16le(buf + 8);
    const uint16_t flags = get16le(buf + 10);
    const uint32_t seq = get32le(buf + 12);
    const uint16_t plen = get16le(buf + 16);
    if (HEADER_LEN + plen > n) return;
    const uint8_t* p = buf + HEADER_LEN;

    if (type != PKT_DMR_AUDIO && type != PKT_KEEPALIVE)
        Serial.printf("[RX] type=0x%04X seq=%lu len=%u\n", type, (unsigned long)seq, plen);

    switch (type) {
        case PKT_CHALLENGE:
            if (plen == 4) sendAuthentication(p);
            break;

        case PKT_KEEPALIVE:
            s_lastKeepaliveAckMs = millis();
            if (s_state == NetState::WAIT_AUTH_ACK || s_state == NetState::WAIT_CHALLENGE) {
                Serial.println("[AUTH] login accepted");
                setState(NetState::AUTHENTICATED, "");
                sendConfiguration();
                sendSubscription();
            }
            break;

        case PKT_SUBSCRIPTION:
            setState(NetState::SUBSCRIBED, "");
            Serial.printf("[RX] SUBSCRIPTION ACK TG %lu\n", (unsigned long)s_params.talkgroup);
            break;

        case PKT_DMR_HEADER_FLC:
            if (plen >= 12) onCallHeader(p, flags, seq);
            break;

        case PKT_SUPERHEADER:
            if (plen >= 32) onSuperHeader(p, flags, seq);
            break;

        case PKT_DMR_AUDIO:
            if (s_state == NetState::SUBSCRIBED && plen == 27) onAudio(p, flags, seq);
            break;

        case PKT_DMR_TERMINATOR:
            if (plen >= 9) onTerminator(p, seq);
            break;

        case PKT_BUSY_NOTICE:
            Serial.print("[RX] BUSY: ");
            printHex(p, plen);
            txAbort("server busy", true);
            publish("Server busy");
            break;

        case PKT_FAILURE:
            Serial.print("[RX] FAILURE: ");
            printHex(p, plen);
            txAbort("server failure", true);
            publish(s_state == NetState::WAIT_AUTH_ACK ? "Login rejected" : "Server failure");
            break;

        case PKT_CLOSE:
            Serial.println("[RX] SERVER CLOSE");
            txAbort("server closed", false);
            setState(NetState::WAIT_CHALLENGE, "Server closed session");
            break;

        default:
            break;
    }
}

void receiveAll()
{
    static uint8_t rx[512];
    for (int i = 0; i < 16; ++i) {
        const int n = recvfrom(s_sock, rx, sizeof(rx), MSG_DONTWAIT, nullptr, nullptr);
        if (n <= 0) return;
        handlePacket(rx, (size_t)n);
    }
}

// ------------------------------------------------------------
// Commands
// ------------------------------------------------------------

void handleCommand(const NetCmd& cmd)
{
    switch (cmd.type) {
        case CmdType::CONNECT:
            txAbort("reconnect", true);
            if (subscribedOrPending()) sendCancellation(s_params.talkgroup);
            s_params = cmd.connect;
            s_haveParams = true;
            startConnection();
            break;

        case CmdType::DISCONNECT:
            txAbort("disconnect", true);
            if (subscribedOrPending()) sendCancellation(s_params.talkgroup);
            s_haveParams = false;
            setState(NetState::OFFLINE, "");
            break;

        case CmdType::SWITCH_TG: {
            const uint32_t oldTg = s_params.talkgroup;
            if (cmd.tg == oldTg && s_state == NetState::SUBSCRIBED) break;
            if (subscribedOrPending()) sendCancellation(oldTg);
            s_params.talkgroup = cmd.tg;
            callInfoReset(cmd.tg);
            if (s_state == NetState::AUTHENTICATED || subscribedOrPending()) {
                setState(NetState::AUTHENTICATED);
                sendSubscription();
            } else {
                publish();
            }
            Serial.printf("[DMR] TG %lu -> %lu\n", (unsigned long)oldTg, (unsigned long)cmd.tg);
            break;
        }

        case CmdType::TX_BEGIN:
            txBegin(cmd.tx.src, cmd.tx.dst, cmd.tx.priv);
            break;

        case CmdType::TX_END:
            if (s_txAnnounced) {
                s_txEnding = true;
                s_txEndDeadlineMs = millis() + TX_END_FLUSH_MS;
            } else {
                xEventGroupSetBits(g_events, EV_TX_DONE);
            }
            break;

        case CmdType::TX_ABORT:
            if (s_txAnnounced || s_txEnding) txAbort("requested", true);
            else xEventGroupSetBits(g_events, EV_TX_DONE);
            break;
    }
}

void post(const NetCmd& cmd)
{
    if (xQueueSend(s_cmdQueue, &cmd, pdMS_TO_TICKS(50)) != pdTRUE)
        Serial.printf("[NET] command %u dropped\n", (unsigned)cmd.type);
}

// ------------------------------------------------------------
// Timers
// ------------------------------------------------------------

void serviceTimers(uint32_t now)
{
    static uint32_t lastPublishMs = 0;
    if (now - lastPublishMs >= 1000) {   // keep counters fresh for UI and logs
        lastPublishMs = now;
        publish();
    }

    switch (s_state) {
        case NetState::OFFLINE:
            if (s_retryAtMs && (int32_t)(now - s_retryAtMs) >= 0) startConnection();
            break;

        case NetState::RESOLVING:
            break;

        case NetState::WAIT_CHALLENGE:
            if (now - s_lastKeepaliveTxMs >= LOGIN_KEEPALIVE_PERIOD_MS) sendKeepalive();
            break;

        case NetState::WAIT_AUTH_ACK:
            if (now - s_stateSinceMs >= AUTH_TIMEOUT_MS) {
                Serial.println("[DMR] no auth reply, retrying login");
                startConnection();
            }
            break;

        case NetState::AUTHENTICATED:
        case NetState::WAIT_SUB_ACK:
        case NetState::SUBSCRIBED:
            if (now - s_lastKeepaliveTxMs >= KEEPALIVE_PERIOD_MS) sendKeepalive();
            if (s_state == NetState::WAIT_SUB_ACK && now - s_lastSubscribeTxMs >= SUBSCRIBE_RETRY_MS)
                sendSubscription();
            if (s_lastKeepaliveAckMs && now - s_lastKeepaliveAckMs >= SERVER_SILENCE_MS) {
                Serial.println("[DMR] server silent, reconnecting");
                txAbort("server timeout", false);
                publish("Server timeout");
                startConnection();
            }
            break;
    }
}

// ------------------------------------------------------------
// Task
// ------------------------------------------------------------

void netTask(void*)
{
    bool wasWifiUp = false;

    for (;;) {
        NetCmd cmd;
        // Without a socket there is nothing to poll: sleep on the command queue.
        const TickType_t idleWait = (s_sock < 0) ? pdMS_TO_TICKS(50) : 0;
        if (xQueueReceive(s_cmdQueue, &cmd, idleWait) == pdTRUE) {
            handleCommand(cmd);
            while (xQueueReceive(s_cmdQueue, &cmd, 0) == pdTRUE) handleCommand(cmd);
        }

        const bool up = wifiUp();
        if (up && !wasWifiUp) {
            Serial.println("[NET] Wi-Fi up");
            if (s_haveParams) startConnection();
        } else if (!up && wasWifiUp) {
            Serial.println("[NET] Wi-Fi lost");
            dropConnection(NetState::OFFLINE, "No Wi-Fi");
            stopUdp();
        }
        wasWifiUp = up;

        if (s_sock >= 0) {
            // Sleep until data arrives or the next TX packet is due.
            uint32_t waitUs = 20000;
            if (s_txAnnounced) {
                const int32_t due = (int32_t)(s_txNextDueUs - micros());
                waitUs = due <= 0 ? 0 : (due < 20000 ? (uint32_t)due : 20000);
                // A packet is due but the encoder has not produced it yet:
                // poll every 2 ms instead of spinning at 100% on this core.
                if (waitUs == 0 && uxQueueMessagesWaiting(s_txQueue) == 0) waitUs = 2000;
            }
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(s_sock, &rfds);
            timeval tv = {0, (long)waitUs};
            if (select(s_sock + 1, &rfds, nullptr, nullptr, &tv) > 0)
                receiveAll();
        }

        txPace();
        serviceTimers(millis());
    }
}

} // namespace

// ------------------------------------------------------------
// Public API
// ------------------------------------------------------------

bool netBegin()
{
    s_cmdQueue = xQueueCreate(8, sizeof(NetCmd));
    s_txQueue = xQueueCreate(TX_QUEUE_DEPTH, sizeof(TxPacket));
    if (!s_cmdQueue || !s_txQueue) return false;
    publish("");
    return xTaskCreatePinnedToCore(netTask, "net", rtos::STACK_NET, nullptr,
                                   rtos::PRIO_NET, nullptr, rtos::CORE_NET) == pdPASS;
}

void netConnect(const NetConnectParams& params)
{
    NetCmd cmd;
    cmd.type = CmdType::CONNECT;
    cmd.connect = params;
    post(cmd);
}

void netDisconnect()
{
    NetCmd cmd;
    cmd.type = CmdType::DISCONNECT;
    post(cmd);
}

void netSwitchTalkgroup(uint32_t tg)
{
    NetCmd cmd;
    cmd.type = CmdType::SWITCH_TG;
    cmd.tg = tg;
    post(cmd);
}

void netTxBegin(uint32_t sourceId, uint32_t destinationId, bool privateCall)
{
    xQueueReset(s_txQueue);
    NetCmd cmd;
    cmd.type = CmdType::TX_BEGIN;
    cmd.tx.src = sourceId;
    cmd.tx.dst = destinationId;
    cmd.tx.priv = privateCall;
    post(cmd);
}

bool netTxAudio(const uint8_t payload27[27], TickType_t wait)
{
    TxPacket pkt;
    memcpy(pkt.payload, payload27, sizeof(pkt.payload));
    return xQueueSend(s_txQueue, &pkt, wait) == pdTRUE;
}

void netTxEnd()
{
    NetCmd cmd;
    cmd.type = CmdType::TX_END;
    post(cmd);
}

void netTxAbort()
{
    NetCmd cmd;
    cmd.type = CmdType::TX_ABORT;
    post(cmd);
}

NetStatus netStatus()
{
    NetStatus s;
    portENTER_CRITICAL(&s_statusMux);
    s = s_status;
    portEXIT_CRITICAL(&s_statusMux);
    return s;
}

const char* netStateLabel(NetState s)
{
    switch (s) {
        case NetState::OFFLINE:        return "OFFLINE";
        case NetState::RESOLVING:      return "DNS";
        case NetState::WAIT_CHALLENGE: return "LOGIN";
        case NetState::WAIT_AUTH_ACK:  return "AUTH";
        case NetState::AUTHENTICATED:  return "AUTH OK";
        case NetState::WAIT_SUB_ACK:   return "TG...";
        case NetState::SUBSCRIBED:     return "READY";
    }
    return "?";
}
