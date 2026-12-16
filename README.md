# IU2VTP Cardputer DMR Terminal

A compact **DMR-over-IP RX/TX terminal** for the **M5Stack Cardputer / StampS3**.

<p align="center">
  <img src="docs/cardputer-dmr-terminal.jpg" alt="IU2VTP Cardputer DMR Terminal running on M5Stack Cardputer" width="800">
</p>

It connects to compatible Open DMR Terminal Protocol / Rewind servers, authenticates, subscribes to a selected talkgroup, receives and decodes DMR audio, and can transmit live microphone audio with hold-to-talk PTT.

## Features

- Open DMR Terminal Protocol / Rewind
- BrandMeister and HamThings profile templates
- Group voice RX/TX
- Private-call TX by DMR ID
- Physical **G0 / BtnA** hold-to-talk PTT
- Keyboard **P** fallback PTT
- **C** toggles GROUP / PRIVATE TX mode
- **I** edits the private destination DMR ID
- Favorite talkgroups and direct TG entry
- Persistent current TG
- Multiple DMR server profiles
- On-device Wi-Fi setup
- Adjustable speaker volume
- Live caller / destination metadata
- RadioID.net caller lookup
- Half-duplex speaker/microphone handling
- Classic mbelib RX decode
- Embedded Rust `blip25-vocoder` AMBE+2 TX backend
- FreeRTOS task architecture (network, RX audio, TX voice and UI run independently)
- Own bare metal drivers for display, keyboard, speaker and microphone: no M5Stack libraries
- Flicker free UI: full framebuffer, only changed screen bands are sent to the LCD
- Non blocking Wi-Fi connect and scan, on screen notices, System info screen

## Hardware

- M5Stack Cardputer (original model)
- StampS3 / ESP32-S3

The **Cardputer ADV** is not supported: it uses a different keyboard (TCA8418 over I2C) and audio codec (ES8311).

Built with PlatformIO + the Arduino core (used only for Wi-Fi, NVS and HTTPS). The platform is pinned to `espressif32@7.1.3` (Arduino 2.0.17 / ESP-IDF 4.4): newer cores break the mbedtls headers and the ABI of the prebuilt Rust AMBE archive.

## Build

```bash
pio run -e m5stack-stamps3
```

To link a prebuilt AMBE archive (as CI does) instead of building the Rust toolchain locally:

```bash
IU2VTP_AMBE_RUST_LIB=/path/to/libiu2vtp_blip25_ffi.a pio run -e m5stack-stamps3
```

Upload:

```bash
pio run -e m5stack-stamps3 -t upload
```

The build helper can bootstrap/link the Rust AMBE encoder backend for ESP32-S3.

## First-time setup

```text
Wi-Fi
  ↓
DMR Server
  ↓
Talkgroup
  ↓
RX / PTT
```

Default server templates:

### BrandMeister

```text
2222.master.brandmeister.network
UDP 54006
```

### HamThings

```text
2221.master.hamthings.it
UDP 54006
```

These are editable templates, not mandatory services.

## Main controls

```text
N               Choose the DMR network
T / ENTER       Choose the talkgroup (favorites, or type a number)
F               Add / remove the current TG from favorites
H               Last heard: callsign, name and location of recent stations
- / =           Volume down / up (5% steps, on screen popup)
UP / DOWN       Previous / next favorite TG
LEFT / RIGHT    Previous / next ready network
M               Settings menu
G0 / BtnA       Hold-to-talk PTT
P               Keyboard fallback PTT
C               Toggle GROUP / PRIVATE TX
I               Enter private destination DMR ID
ESC (`)         Back / cancel
```

Arrow keys are `;` `.` `,` `/` and work with or without Fn on every navigation screen.

- **Talkgroups**: the first row lets you type any TG number; then your favorites, each with an optional name shown on the home screen. ENTER tunes, `A` adds, `R` renames, `E` edits the number, `D` deletes.
- **Networks**: ENTER connects (or opens the editor if the network is incomplete), `E` edits, `A` adds, `D` deletes.
- **Last heard**: the last 20 stations with RadioID.net name and location, time and TG. ENTER on a station sets it as private call destination (you still need PTT to transmit).
- **Settings** (`M`): Networks, Talkgroups, Last heard, Volume, Private call ID, Wi-Fi, Brightness, Rotate display, System info. LEFT/RIGHT adjust volume and brightness directly in the list.

Caller identity comes from database.radioid.net and is cached in RAM (32 stations), so frequent stations are not looked up again.

![UI preview](docs/ui_preview.png)

The preview above is rendered on a PC by `tools/ui_preview/run.sh`, using the real firmware UI code and a fake LCD.

Private-call mode is independent of the current group talkgroup: changing TX mode does not alter the active RX/group TG.

## RX audio pipeline

```text
ODTP 0x0920 payload
→ 3 × 9-byte DMR AMBE+2 frames
→ rW/rX/rY/rZ deinterleave
→ classic mbelib
→ 160 PCM samples/frame
→ 8 kHz mono
→ Cardputer speaker
```

Decoded audio goes through a loudness normalization (AGC, `src/audio_agc.cpp`): every call is brought to the same average level (about -22 dBFS), quiet stations are raised up to +12 dB, pauses are not amplified and a peak limiter prevents clipping. mbelib's own fixed x7 gain and hard clip are bypassed by using its float output.

Each call is prebuffered for about 1 s of jitter protection, then streamed continuously into the I2S DMA ring (2x linear upsampling to 16 kHz, NS4168 amplifier). The end of a call is played immediately, not held until the next call.

The RX path is known-good and should remain isolated from unrelated TX/UI work.

## TX audio pipeline

```text
G0 / PTT
→ Cardputer microphone 16 kHz
→ 2:1 downsample to 8 kHz / 160 samples
→ blip25 AMBE+2 encoder
→ DMR 72-bit rW/rX/rY/rZ interleave
→ 3 × 9-byte frames
→ 27-byte ODTP audio payload
→ Rewind UDP
```

TX is half-duplex. Speaker playback is stopped while the microphone owns the shared audio peripheral (speaker word select and microphone clock share GPIO43). The microphone is read directly from the I2S PDM DMA ring by the `tx_voice` task, with DC removal and the same gain as the previous vendor library path.

## Verified ODTP TX sequence

The working call flow was validated against live Open DMR Terminal servers:

```text
0x0911  DMR Voice LC Header
0x0911  DMR Voice LC Header
0x0920  DMR Audio (27 bytes)
0x0920  DMR Audio (27 bytes)
...
0x0912  DMR Terminator
```

The 12-byte Voice LC contains the group/private FLCO, destination ID, source DMR ID and RS(12,9) parity with the DMR Voice-LC mask.

A Rewind `0x0928 SUPERHEADER` is useful for RX metadata but is **not** used to start the working TX call path.

## Rewind transport

Packet header:

```text
"REWIND01"        8 bytes
type              uint16 little-endian
flags             uint16 little-endian
sequence          uint32 little-endian
payload length    uint16 little-endian
```

Important types:

```text
0x0000 KEEPALIVE
0x0002 CHALLENGE
0x0003 AUTHENTICATION
0x0900 CONFIGURATION
0x0901 SUBSCRIPTION
0x0902 CANCELLING
0x0911 DMR HEADER FLC
0x0912 DMR TERMINATOR
0x0920 DMR AUDIO
0x0928 SUPERHEADER
0x0929 FAILURE
```

Authentication:

```text
SHA-256(raw challenge + hotspot password)
```

## PTT safety / runtime behavior

- hold-to-talk only; no toggle PTT
- PTT allowed only when the DMR session is ready
- group TX targets the current TG
- private TX requires a valid destination DMR ID
- server/TG switching is blocked during TX
- BUSY / FAILURE / network loss aborts TX
- forced abort latches PTT until physical release
- maximum continuous TX timeout: 3 minutes
- RX queue is suppressed/reset around TX to keep operation half-duplex

## AMBE+2 encoder

TX uses the MIT-licensed `OpenBLIP25/blip25-vocoder` half-rate 3600×2450 codec through a Rust static library and C ABI.

See [docs/AMBE_ENCODER.md](docs/AMBE_ENCODER.md) for implementation and patent-notice details.

## Architecture

```text
core 0  net       Rewind UDP socket (lwIP), protocol state machine, TX pacing
core 0  lookup    RadioID HTTPS callsign lookup
core 1  tx_voice  PDM mic -> blip25 AMBE+2 -> DMR interleave -> net
core 1  rx_audio  ODTP audio -> deinterleave -> mbelib -> I2S speaker
core 1  loopTask  UI only: keyboard, PTT, Wi-Fi manager, rendering
```

Tasks share no mutable state: they communicate through queues, task notifications and one event group (`src/rtos.h`). The network task owns both Rewind sequence spaces and reconnects by itself after DNS failures, a stuck login or a silent server.

## Project structure

```text
.
├── platformio.ini
├── codec/blip25_ffi/      Rust AMBE+2 encoder (C ABI)
├── docs/
├── include/               protected protocol/mapping headers, app_config.h
├── lib/mbelib_classic/
├── scripts/
├── src/
│   ├── hal/               ST7789 LCD, framebuffer + font, keyboard matrix,
│   │                      G0 button, I2S speaker and PDM microphone
│   ├── net_rewind.*       network task
│   ├── rx_audio.*         RX decode task
│   ├── tx_voice.*         TX encode task
│   ├── audio_hw.*         half duplex audio ownership
│   ├── call_info.*        live call metadata + RadioID lookup task
│   ├── wifi_mgr.*         non blocking Wi-Fi
│   ├── settings.*         NVS persistence (layout compatible with v1.1.x)
│   ├── ui_*.{h,cpp}       navigation, input, screens
│   └── main.cpp
└── tools/                 host tests and UI preview
```

## Development guidance

Read:

- [AGENTS.md](AGENTS.md)
- [STEERING.md](STEERING.md)
- [.github/copilot-instructions.md](.github/copilot-instructions.md)

The central rule is now: **preserve the verified RX and TX protocol/audio paths unless a change specifically targets them**.

## Current release

```text
v1.2.0
```

v1.2.0 is a complete rewrite of the firmware structure: FreeRTOS tasks, own hardware drivers with no M5Stack libraries, a new flicker free UI and many UI fixes (notices were never shown, broken back navigation, overlapping text, stale input screens, blocking Wi-Fi). Protocol framing, the DMR AMBE mapping and the NVS settings format are unchanged, and saved configuration is kept on upgrade.

**v1.2.0 has been compiled and host tested but not yet validated on a live Cardputer.** The new drivers follow the vendor pin map and init sequences; please report display orientation, audio levels and PTT behavior.

v1.1.1 was a maintenance release that drains all pending TX audio on PTT release, prevents stale buffered speech from leaking into the next transmission, pads only the final incomplete 27-byte DMR packet with silence, and blocks PTT while RX traffic is active. It includes all v1.1.0 live ODTP RX/TX features.

## Status

Active amateur-radio software project. Test carefully after changes to:

- DMR authentication/subscription
- RX audio continuity
- PTT press/release
- Voice-LC call setup
- group/private destination handling
- network pacing
- Wi-Fi loss / BUSY / FAILURE aborts
- speaker restoration after TX

## Author

**IU2VTP**

Amateur radio software project for M5Stack Cardputer, developed with the help of [Claude Code](https://claude.com/claude-code).
