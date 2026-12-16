#pragma once

// Read only web page: http://cardputer-dmr.local
//
//   GET /            page (gzip, from flash)
//   GET /app.js      page logic
//   GET /ambe.wasm   AMBE+2 decoder compiled to WebAssembly
//   GET /api/status  JSON: network, talkgroup, current caller, last heard
//   WS  /ws          raw DMR AMBE packets, decoded in the browser
//
// Runs in the ESP-IDF httpd task on core 0, below the DMR net task.
// Nothing here can change settings or transmit.

#include <Arduino.h>

constexpr const char* WEB_HOSTNAME = "cardputer-dmr";

void webServerService();                    // loop task: starts once Wi-Fi is up
bool webServerRunning();
uint8_t webClientCount();                   // WebSocket listeners

// Called by the net task. Cheap no-ops when nobody is listening.
void webPushCallStart();
void webPushAudio(const uint8_t payload27[27]);
