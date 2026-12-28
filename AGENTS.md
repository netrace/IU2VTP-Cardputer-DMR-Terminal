# AGENTS.md

Mandatory project guidance for **IU2VTP Cardputer DMR Terminal**.

## Project mission

Maintain a stable DMR-over-IP terminal for M5Stack Cardputer with verified **RX and PTT/TX** support over Rewind / Open DMR Terminal Protocol.

## Protected known-good RX path

```text
27-byte ODTP DMR audio
→ 3 × 9-byte AMBE frames
→ DMR rW/rX/rY/rZ deinterleave
→ classic mbelib
→ 8 kHz mono PCM
→ Cardputer speaker
```

Do not replace the DMR deinterleave with a generic contiguous 72-bit interpretation.

## Protected known-good TX path

```text
Cardputer mic 16 kHz
→ 8 kHz / 160 PCM samples
→ blip25 half-rate AMBE+2
→ DMR rW/rX/rY/rZ interleave
→ 3 × 9-byte frames
→ ODTP 0x0920
```

Working call setup:

```text
0x0911 Voice LC
0x0911 Voice LC
0x0920 audio...
0x0912 terminator
```

Do not replace this with a SUPERHEADER-only TX start. `0x0928` is RX metadata, not the verified TX opener.

Voice LC uses:
- FLCO 0x00 group
- FLCO 0x03 private
- 24-bit destination and source IDs
- RS(12,9) parity with Voice-LC mask 0x96

## PTT behavior

- G0 / BtnA is primary hold-to-talk
- P is keyboard fallback
- C switches GROUP / PRIVATE
- I edits private destination DMR ID
- group mode targets `activeTG`
- private mode does not alter `activeTG`
- group PTT is blocked while the TG is busy; private PTT is not (it does not reach the TG)
- half-duplex only
- BUSY / FAILURE / network loss abort TX
- maximum TX duration must remain bounded
- profile/TG changes are blocked during active PTT

## Architecture

Keep RX and TX subsystems isolated. Do not casually modify working audio/protocol code while fixing unrelated UI or configuration issues.

The firmware is split into FreeRTOS tasks (see `src/rtos.h`):

- `net` (`src/net_rewind.cpp`) owns the UDP socket, the Rewind state machine, both sequence spaces and TX pacing,
- `rx_audio` (`src/rx_audio.cpp`) owns mbelib state and speaker streaming,
- `tx_voice` (`src/tx_voice.cpp`) owns the microphone and the blip25 encoder (32 KiB stack),
- `ota` (`src/ota_update.cpp`, core 0, priority 1) checks GitHub releases and writes verified images to the free OTA slot; the UI task decides when (idle only, never during PTT), and a new image must confirm itself (`otaConfirmService`) or the bootloader rolls back,
- the Arduino loop task runs only the UI,
- the ESP-IDF httpd task (`src/web_server.cpp`, core 0, priority 2) serves the web page, status JSON, WebSocket audio and the DMR network settings API. Listening is open; any endpoint that changes settings must require the on-device PIN pairing (`src/web_config.*`, `X-Token` header) and must hand the change to the UI task through the web command queue instead of writing settings from the httpd task. Never return stored passwords to the browser. Regenerate `src/web_assets.h` with `tools/web/build_web.py` after changing `tools/web/`.

Tasks communicate through queues, task notifications and the `g_events` event group; do not share mutable globals between tasks. `audio_hw` enforces half duplex ownership of the speaker and microphone, which share GPIO43.

Hardware access goes through `src/hal/` (ST7789 LCD, framebuffer, keyboard matrix, G0 button, I2S speaker, PDM microphone). There are no M5Stack library dependencies; do not reintroduce them. Only the original Cardputer is supported (not the ADV).

The PlatformIO platform is pinned to `espressif32@7.1.3`: newer cores break mbedtls and the prebuilt Rust AMBE archive ABI.

## UI

Use centralized navigation:

```cpp
navigateTo(...)
navigateBack(...)
resetNavigation(...)
renderCurrentScreen()
```

Screens are rendered in full every frame into the framebuffer (`ui::gfx()`), and `ui::gfxPresent()` pushes only changed bands; do not add partial redraw bookkeeping. Show user feedback with `noticePost()` / `noticeError()`.

Use shared screen helpers (namespace `ui`):

```cpp
drawAppHeader()
drawFooter(...)
drawScreenBase()
drawScreenChrome(...)
```

UI language is en-US.

## Profiles and talkgroups

Profiles are independent. Use `activeProfileIndex`; never assume profile 0.

Keep separate:
- active/current TG
- favorite TG list
- favorite TG index
- private TX destination

The actual current group TG persists in NVS under `currenttg`.

## Networking

Never use UDP before Wi-Fi is ready. Keep the `ensureUdpStarted()` pattern.

Maintain separate routine and realtime Rewind sequence spaces. Realtime sequence is monotonic for a connection.

## Persistence and secrets

Do not hard-code or print Wi-Fi passwords, hotspot passwords or other user secrets.

## Compile / regression checklist

Before finalizing:
1. compile the ESP32-S3 firmware,
2. run DMR mapping tests,
3. run Rewind TX framing tests,
4. run `tools/ui_preview/run.sh` and inspect the screens,
5. verify boot/Wi-Fi/profile setup,
6. verify RX subscription/audio,
7. verify G0 PTT press/release,
8. verify group TX Last Heard,
9. verify private destination behavior,
10. verify speaker restoration,
11. verify network-loss/BUSY/FAILURE abort behavior.

## Release discipline

When user-visible behavior changes:
- bump `APP_VERSION`,
- update README/docs,
- keep firmware artifact names versioned,
- attach `IU2VTP_Cardputer_DMR_Terminal_v<version>_THIRD_PARTY_NOTICES.txt` (from the CI artifact) to every release, and update `THIRD_PARTY_NOTICES.md` and `LICENSES/` when third party code is added or changed (mbelib ISC and the other licenses require their notices with the compiled firmware),
- do not claim live TX validation unless actually tested.
