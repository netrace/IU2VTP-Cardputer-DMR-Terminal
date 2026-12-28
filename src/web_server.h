#pragma once

// Web page: http://cardputer-dmr.local
//
//   GET  /            page (gzip, from flash)
//   GET  /app.js      page logic
//   GET  /ambe.wasm   AMBE+2 decoder compiled to WebAssembly
//   GET  /licenses    third party notices and license texts (plain text)
//   GET  /api/status  JSON: network, talkgroup, current caller, last heard
//   WS   /ws          raw DMR AMBE packets, decoded in the browser
//
// Settings (DMR networks), only for a browser paired with the PIN shown on
// the device (web_config.h); every call below except pairing needs X-Token:
//
//   POST /api/pair/start          show a PIN on the device
//   POST /api/pair                {"pin"} -> {"token"}
//   POST /api/unpair
//   GET  /api/networks            list, passwords never included
//   POST /api/networks/save       {"index" (-1 = new), "name", "host", "port", "id", "password"}
//   POST /api/networks/delete     {"index"}
//   POST /api/networks/activate   {"index"}
//
// Runs in the ESP-IDF httpd task on core 0, below the DMR net task. Changes
// are applied by the UI task. Nothing here can transmit or touch Wi-Fi.

#include <Arduino.h>

constexpr const char* WEB_HOSTNAME = "cardputer-dmr";

void webServerService();                    // loop task: starts once Wi-Fi is up
bool webServerRunning();
uint8_t webClientCount();                   // WebSocket listeners

// Called by the net task. Cheap no-ops when nobody is listening.
void webPushCallStart();
void webPushAudio(const uint8_t payload27[27]);
