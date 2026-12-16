#pragma once

// Rewind / Open DMR Terminal Protocol client running in its own task.
//
// The net task owns the UDP socket, both sequence spaces and the session
// state. Other tasks only post commands and read a status snapshot.

#include <Arduino.h>

enum class NetState : uint8_t {
    OFFLINE,          // no Wi-Fi or no profile
    RESOLVING,
    WAIT_CHALLENGE,
    WAIT_AUTH_ACK,
    AUTHENTICATED,
    WAIT_SUB_ACK,
    SUBSCRIBED,
};

struct NetConnectParams {
    char host[64];
    uint16_t port;
    uint32_t radioId;
    char password[48];
    uint32_t talkgroup;
};

struct NetStatus {
    NetState state;
    uint32_t talkgroup;        // TG requested from the server
    uint32_t serverIp;         // network byte order, 0 when unknown
    uint32_t rxAudioPackets;
    uint32_t txSent;
    uint32_t txErrors;
    char error[28];            // last notable problem, empty when fine
};

bool netBegin();

// Commands (non blocking, safe from any task).
void netConnect(const NetConnectParams& params);   // (re)connect to a server
void netDisconnect();
void netSwitchTalkgroup(uint32_t tg);

// TX interface used by tx_voice. The verified call setup is
//   0x0911 Voice LC, 0x0911 Voice LC, 0x0920 audio..., 0x0912 terminator.
void netTxBegin(uint32_t sourceId, uint32_t destinationId, bool privateCall);
bool netTxAudio(const uint8_t payload27[27], TickType_t wait);
void netTxEnd();     // send queued audio paced, then the terminator
void netTxAbort();   // drop queued audio, send the terminator now

NetStatus netStatus();
const char* netStateLabel(NetState s);

inline bool netSessionReady(const NetStatus& s) { return s.state == NetState::SUBSCRIBED; }
inline bool netTransportUp(const NetStatus& s)
{
    return s.state == NetState::AUTHENTICATED ||
           s.state == NetState::WAIT_SUB_ACK ||
           s.state == NetState::SUBSCRIBED;
}
