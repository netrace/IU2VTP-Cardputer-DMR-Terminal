#pragma once

// Settings from the web page, guarded by pairing with the device.
//
// Pairing: the page asks for a PIN; the device shows a random 6 digit PIN
// for two minutes; the page sends it back and receives a random session
// token, kept in RAM only (lost at reboot, replaced by the next pairing).
// Every request that changes something must carry the token in the
// X-Token header. A PIN allows 3 attempts; after 10 wrong PINs pairing is
// disabled until the device restarts.
//
// Changes are not applied by the httpd task: they are queued to the UI task,
// which owns the settings, applies them like the keyboard would (PTT blocks
// changes to the active network) and answers with a result.

#include <Arduino.h>

#include "settings.h"

constexpr uint32_t WEB_PIN_TTL_MS = 120000;
constexpr uint32_t WEB_PIN_COOLDOWN_MS = 10000;
constexpr uint8_t WEB_PIN_MAX_TRIES = 3;
constexpr uint8_t WEB_PIN_MAX_FAILURES = 10;
constexpr size_t WEB_TOKEN_LEN = 32;   // hex characters

void webConfigBegin();   // loop task, before the web server starts

// ---- httpd task
enum class PairStart : uint8_t { OK, COOLDOWN, LOCKED };
PairStart webPairStart();
enum class PairCheck : uint8_t { OK, WRONG, NO_PIN, LOCKED };
PairCheck webPairVerify(const char* pin, char token[WEB_TOKEN_LEN + 1]);
bool webTokenValid(const char* token);
void webUnpair();

enum class WebOp : uint8_t { SAVE_PROFILE, DELETE_PROFILE, ACTIVATE_PROFILE };

struct WebCmd {
    uint32_t seq = 0;
    WebOp op = WebOp::SAVE_PROFILE;
    int8_t index = -1;          // -1 with SAVE_PROFILE adds a network
    bool keepPassword = true;   // SAVE_PROFILE: empty password keeps the stored one
    DmrProfile profile;
};

struct WebResult {
    uint32_t seq = 0;
    bool ok = false;
    int8_t index = -1;
    char error[48] = "";
};

// Queues cmd to the UI task and waits for its answer.
bool webCmdRun(WebCmd& cmd, WebResult& res, uint32_t timeoutMs);

// ---- UI task
bool webPairPin(char pin[7], uint32_t* msLeft);   // PIN to show, if any
void webPairCancel();
bool webCmdTake(WebCmd& cmd);
void webCmdDone(const WebResult& res);
