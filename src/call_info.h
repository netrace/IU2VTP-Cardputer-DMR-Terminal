#pragma once

// Live RX call metadata shared between the network loop (writer), the UI
// (reader) and the RadioID lookup task (writer of callsign/name/location).

#include <Arduino.h>

struct CallInfo {
    bool active = false;
    bool metadataValid = false;
    bool privateCall = false;
    uint8_t flcByte1 = 0;
    uint8_t feature = 0;
    uint8_t service = 0;
    uint16_t rewindFlags = 0;
    uint32_t source = 0;
    uint32_t destination = 222;
    uint32_t startMs = 0;
    uint32_t endMs = 0;
    uint32_t packets = 0;
    uint32_t lastSeq = 0;
    char callsign[20] = "";
    char targetCall[20] = "";
    char name[32] = "";
    char location[48] = "";
};

bool callInfoBegin();   // mutex + RadioID lookup task

// Scoped access to the shared call state. Check locked() before use.
class CallInfoLock {
public:
    explicit CallInfoLock(TickType_t wait);
    ~CallInfoLock();
    bool locked() const { return locked_; }
    CallInfo& info();
    CallInfoLock(const CallInfoLock&) = delete;
    CallInfoLock& operator=(const CallInfoLock&) = delete;
private:
    bool locked_;
};

bool callInfoSnapshot(CallInfo& out, TickType_t wait);
void callInfoReset(uint32_t destination);

// Voice activity, used for half duplex PTT blocking and terminator fallback.
void callInfoNoteVoicePacket(uint32_t nowMs);
void callInfoExpire(uint32_t nowMs);     // ends a call whose terminator was lost
bool rxTrafficActive();

void callsignLookupRequest(uint32_t dmrId);
