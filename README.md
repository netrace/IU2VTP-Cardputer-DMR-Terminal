# IU2VTP Cardputer DMR Terminal

[![Build](https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/actions/workflows/build-ptt-feature.yml/badge.svg?branch=main)](https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/actions/workflows/build-ptt-feature.yml)
[![Release](https://img.shields.io/github/v/release/netrace/IU2VTP-Cardputer-DMR-Terminal?label=release)](https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/netrace/IU2VTP-Cardputer-DMR-Terminal/total?label=downloads)](https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-ESP32--S3%20%7C%20M5Stack%20Cardputer-orange)](#hardware)

A compact **DMR-over-IP RX/TX terminal** for the **M5Stack Cardputer**.

<p align="center">
  <img src="docs/cardputer-dmr-terminal.jpg" alt="IU2VTP Cardputer DMR Terminal running on M5Stack Cardputer" width="800">
</p>

It connects to Open DMR Terminal Protocol / Rewind servers (BrandMeister, HamThings and compatible), subscribes to a talkgroup, decodes DMR voice to the built in speaker, shows who is talking with name and location from RadioID.net, and can transmit with hold-to-talk PTT.

<p align="center">
  <img src="docs/ui_home.png" alt="Home screen while receiving a call" width="720">
</p>

## Features

**Radio**
- Rewind / Open DMR Terminal Protocol client with automatic reconnection
- Group voice RX/TX and private call TX by DMR ID
- Hold-to-talk PTT on **G0 / BtnA**, keyboard **P** as fallback
- Strictly half duplex, bounded TX time, BUSY / FAILURE / network loss abort TX

**Audio**
- Classic mbelib AMBE+2 decoder, optimized to decode a 60 ms packet in about 10 ms
- Loudness normalization (AGC) with peak limiter: every station at the same level, no clipping
- Jitter prebuffer and continuous I2S DMA streaming: no gaps, call tails played immediately
- Embedded Rust `blip25-vocoder` AMBE+2 encoder for TX

**Interface**
- One key network and talkgroup pickers, named favorite talkgroups
- Built in directory of 1853 known talkgroups (BrandMeister / HamThings numbering) with live search by name or number
- Live caller identity (callsign, name, city, country) from RadioID.net, cached on device
- Last heard list of the 20 most recent stations
- Volume with on screen popup, brightness, display rotation, settings menu
- Guided first setup: Wi-Fi, network, talkgroup
- Flicker free rendering and non blocking Wi-Fi

**Firmware**
- FreeRTOS task architecture: network, RX audio, TX voice and UI run independently
- Own low level drivers for display, keyboard, speaker and microphone: **no M5Stack libraries**
- Built in web page with in-browser AMBE+2 decoding (WebAssembly) to listen from a phone or PC

## Screens

<p align="center">
  <img src="docs/ui_tour.png" alt="Home, talkgroups, last heard and settings screens" width="800">
</p>

<details>
<summary>All screens</summary>

<p align="center">
  <img src="docs/ui_preview.png" alt="Every UI screen" width="800">
</p>

</details>

These images are rendered on a PC by `tools/ui_preview/run.sh` with the real firmware UI code and a simulated LCD. All callsigns, names and IDs shown are fictitious.

## Web page: listen and set up networks from a phone or PC

Open **http://cardputer-dmr.local** (or the IP shown in Settings > System info) from any device on the same Wi-Fi. No app needed.

- **Listen**: the Cardputer forwards the raw DMR AMBE+2 frames over a WebSocket the moment they arrive, and the browser decodes them with the same decoder as the firmware compiled to WebAssembly (DMR deinterleave, mbelib, AGC with the device settings). 3.6 kbit/s per listener, up to 4 listeners, about 150 ms of browser buffer.
- **Now talking**: callsign, name and location from RadioID.net, talkgroup and duration.
- **Last heard** list, network and talkgroup, GROUP / PRIVATE mode.
- **DMR networks**: add, edit, delete and select networks (name, server host, port, DMR ID, hotspot password) after pairing the browser with the device.

Listening needs nothing. **Changing settings needs pairing**: press *Pair with device* on the page, the Cardputer shows a 6 digit PIN for two minutes (ESC dismisses it), type it in the page. The browser then gets a random session token, kept in that tab and in the device RAM only: a restart, *Unpair this browser* or a new pairing ends it. A PIN allows 3 attempts; after 10 wrong PINs pairing is disabled until the Cardputer restarts. Hotspot passwords are write only: the page never receives them, an empty field keeps the stored one. Changes are applied by the device UI task with the same rules as the keyboard (the active network cannot change while PTT is held). The page cannot transmit and cannot change Wi-Fi settings. The connection is plain HTTP on your local network, so pair only on a network you trust.

The phone or PC must be able to reach the Cardputer: some routers isolate Wi-Fi clients from each other or keep IoT and guest networks apart (on a FRITZ!Box: "WLAN devices may communicate with each other"). If the name resolves but the page does not load, check that setting. Tap Listen once (browsers require a gesture before playing audio).

The page and the decoder live in `tools/web/`; `python3 tools/web/build_web.py` compiles the decoder with clang (wasm32, no Emscripten) and regenerates `src/web_assets.h`, which is committed and checked by CI.

## Controls

### Home screen

```text
N               Choose the DMR network
T / ENTER       Choose the talkgroup (favorites, or type a number)
F               Add / remove the current TG from favorites
H               Last heard
- / =           Volume down / up (5% steps, on screen popup, 0 to 200%)
UP / DOWN       Previous / next favorite TG
LEFT / RIGHT    Previous / next ready network
M               Settings menu
G0 / BtnA       Hold-to-talk PTT
P               Keyboard fallback PTT
C               Toggle GROUP / PRIVATE TX
I               Private call destination DMR ID
```

On every list: UP/DOWN move, ENTER selects, ESC (the `` ` `` key) goes back. In text fields `` ` `` and `~` are ordinary characters (they can be part of a password): cancel with **Fn+`** there. Digit only fields still accept plain `` ` ``. The arrow keys are `;` `.` `,` `/` and work with or without Fn.

### Other screens

| Screen | Keys |
|---|---|
| **Talkgroups** | Row 1: type any TG number. Row 2: search the directory. Then favorites with their names. ENTER tunes, `A` adds (name prefilled from the directory), `R` renames, `E` edits the number, `D` deletes. |
| **TG directory** | Type part of a name (`lomb`, `ital`, `cisar`) or the start of a number (`222`): the list filters as you type, best matches first. ENTER tunes, TAB adds to favorites, LEFT/RIGHT page. |
| **Networks** | ENTER connects (opens the editor if the network is incomplete), `E` edits, `A` adds, `D` deletes. |
| **Last heard** | The 20 most recent stations with name, location, TG and time. ENTER sets the station as private call destination (transmitting still needs PTT). |
| **Settings** (`M`) | Networks, Talkgroups, Last heard, Audio, Private call ID, Wi-Fi, Brightness, Rotate display, System info. LEFT/RIGHT adjust volume and brightness directly in the list. |
| **Audio** | Volume 0 to 200% (above 100% see *Volume boost* below); microphone gain (-6 to +12 dB, default +2); RX auto level (AGC) on/off, loudness (low, medium, high) and max boost (+6, +12, +18 dB); **mic test "hear yourself"**: records 3 s with a live level meter through the TX chain (mic gain, AMBE+2 encoder) and plays it back through the RX chain (AMBE decoder, AGC, volume), so you hear yourself as other stations do and can tune every setting without going on air. LEFT/RIGHT or `-`/`=` adjust, settings are saved automatically. |

**Parrot (echo test)**: search `parrot` in the directory and press ENTER on **9990 Parrot** (marked PRIV). The Parrot is a private call, not a talkgroup, so the terminal sets 9990 as private destination (PRIVATE mode) and keeps listening to your current TG: hold PTT, talk, release, and the Parrot plays your audio back. `C` returns to GROUP mode. TG 310997 is BrandMeister's North American group parrot.

Talkgroup names come from the built in directory, so the home screen shows a name for any known TG, not only for favorites; a favorite's own label always wins. New installs start with 222 Italia, 91 World-wide, 92 Europe and 22221 Lombardia as favorites. The directory is generated from the BrandMeister API by `tools/gen_tg_directory.py` and compiled into flash (works offline); run the script again to refresh it.

Private call mode is independent of the current talkgroup: switching TX mode never changes the TG you are listening to.

### Volume boost

The volume goes up to **200%**. Up to 100% nothing changes. Above 100% the firmware adds a software gain, linear up to twice the 100% level (+6 dB on normal speech), and the bar turns orange. Boosted audio goes through a soft limiter: below 75% of full scale it is untouched, above it the peaks are rounded smoothly instead of clipped, so loud voices get compressed and somewhat distorted rather than harsh. The boost also applies to the microphone test playback. It cannot make the speaker louder than its amplifier allows: past a point you mostly get more distortion.

### Firmware updates over the air

Settings > **Firmware update** shows the installed and the latest version. ENTER checks now, or installs when an update is available; LEFT/RIGHT choose the automatic mode:

- **Install automatically** (default): a minute after Wi-Fi comes up, then every 12 hours, the Cardputer asks GitHub for the latest release of this project. When a newer one exists and the radio has been idle for a minute (no call, no PTT, no key), a 15 second countdown appears; ESC means *not now* (until the next restart), any activity postpones it. Then it downloads, verifies and restarts.
- **Notify only**: shows *Update vX available* and waits for ENTER on the update screen.
- **Off**: never contacts GitHub.

How it stays safe:
- Only plain releases newer than the installed one (`vX.Y.Z`, no pre-releases, never a downgrade). Only the application is replaced: Wi-Fi, networks, favorites and audio settings stay.
- HTTPS with certificate verification (ESP-IDF root bundle) for github.com and its download host.
- The image is written to the free OTA slot while its SHA-256 is computed, and is booted only if it matches the `.sha256` file of the release and ESP-IDF validates it. The running firmware is not touched until then. ESC cancels a download; PTT is blocked while downloading.
- The new firmware confirms itself after 20 seconds of normal running. If it crashes or is reset before, the bootloader goes back to the previous firmware, which shows *Update vX failed* and does not install that version automatically again.

The checksum comes from the same release as the image, so it protects against corrupted downloads, not against someone able to publish releases in this repository.

## First time setup

Press **TAB** while typing a Wi-Fi password to show or hide it. Each new entry starts masked. Saved passwords are never displayed.

The network list shows each network's security next to the signal. Supported: WPA2 Personal, WPA2/WPA3, WPA3 Personal (SAE), WPA/WPA2 and open networks, on 2.4 GHz only. Not supported: WEP, WPA only (TKIP), Enterprise (802.1X, user + password, e.g. eduroam) and 5 GHz only networks. If a connection fails, the notice says why: `network not found`, `wrong password?`, `auth rejected`, `assoc rejected`, `signal lost` or `timeout`; the serial log prints the driver reason code.

```text
1/3 Wi-Fi  →  2/3 Network  →  3/3 Talkgroup  →  listening
```

Network templates (editable, not mandatory):

| Network | Host | Port |
|---|---|---|
| BrandMeister | `2222.master.brandmeister.network` | 54006 |
| HamThings | `2221.master.hamthings.it` | 54006 |

Each network needs your DMR ID and hotspot password. Settings live in NVS and survive firmware updates.

If the screen appears upside down: `M` → **Rotate display**.

## Hardware

- **M5Stack Cardputer**, original model (StampS3, ESP32-S3, 8 MB flash, no PSRAM)

The **Cardputer ADV is not supported**: it has a different keyboard controller (TCA8418 over I2C) and audio codec (ES8311).

| Peripheral | Part | Interface | Pins |
|---|---|---|---|
| Display | ST7789V2, 135×240 | SPI3 + DMA, 40 MHz | MOSI 35, SCK 36, CS 37, DC 34, RST 33, BL 38 |
| Keyboard | 74HC138 matrix, 4×14 keys | GPIO | address 8, 9, 11; columns 13, 15, 3, 4, 5, 6, 7 |
| PTT button | G0 | GPIO, active low | 0 |
| Speaker | NS4168 class D | I2S1, 16 kHz | BCK 41, WS 43, DOUT 42 |
| Microphone | SPM1423 PDM | I2S0 PDM RX, 16 kHz | CLK 43, DATA 46 |

GPIO 43 is shared by the speaker word select and the microphone clock, which is one more reason the firmware is strictly half duplex.

## Architecture

```mermaid
flowchart LR
    subgraph core0[Core 0]
        NET[net task<br/>Rewind UDP, login,<br/>keepalive, TX pacing]
        LOOK[lookup task<br/>RadioID HTTPS]
    end
    subgraph core1[Core 1]
        RX[rx_audio task<br/>mbelib + AGC]
        TX[tx_voice task<br/>blip25 encoder]
        UI[UI loop<br/>keyboard, PTT,<br/>Wi-Fi, rendering]
    end
    SRV[(DMR server)] <-->|UDP 54006| NET
    NET -->|27 byte voice queue| RX
    RX -->|I2S DMA| SPK[Speaker]
    MIC[Microphone] -->|I2S PDM DMA| TX
    TX -->|27 byte voice queue| NET
    NET -->|call metadata| CI[(call info,<br/>last heard)]
    LOOK -->|name, location| CI
    CI --> UI
    UI -->|commands| NET
    UI -->|PTT| TX
    UI -->|SPI DMA| LCD[Display]
```

| Task | Core | Priority | Owns |
|---|---|---|---|
| `net` | 0 | 6 | UDP socket (lwIP), Rewind state machine, both sequence spaces, TX packet pacing at 60 ms |
| `lookup` | 0 | 1 | RadioID.net HTTPS requests, 32 entry identity cache |
| `ota` | 0 | 1 | firmware update: checks GitHub releases, downloads and verifies into the free OTA slot |
| `tx_voice` | 1 | 5 | microphone, blip25 encoder (32 KB stack), DMR interleave |
| `rx_audio` | 1 | 4 | mbelib state, AGC, speaker streaming |
| `loopTask` | 1 | 1 | UI only: keyboard, PTT, Wi-Fi manager, settings, rendering |

Tasks share no mutable state. They communicate through FreeRTOS queues, task notifications and one event group (`src/rtos.h`: Wi-Fi up, session ready, TX active / announced / abort / done). `audio_hw` hands the shared audio hardware to either the speaker or the microphone, never both.

The network task reconnects on its own after a DNS failure, a login that gets no answer, a server that goes silent or a Wi-Fi drop, and it never touches UDP before Wi-Fi is up.

### Display pipeline

Every frame is drawn in full into a 240×135 RGB565 framebuffer in DMA capable RAM, then split into 8 row bands. A hash of each band decides what changed, and only those rows are sent to the panel by SPI DMA straight from the framebuffer, with no copies. A static screen sends nothing; a running RX timer sends 16 of 135 rows.

### RX audio pipeline

```text
ODTP 0x0920, 27 bytes
→ 3 × 9 byte DMR AMBE+2 frames
→ DMR rW/rX/rY/rZ deinterleave
→ classic mbelib (float output)
→ AGC: about -22 dBFS per call, up to +12 dB, peak limit -1.4 dBFS (defaults; tunable in Settings > Audio)
→ 8 kHz mono, 2x upsampled to 16 kHz
→ I2S DMA (240 ms ring) → NS4168 speaker
```

About 1 s of prebuffer is collected at the start of each call to absorb network jitter; when a call ends, its tail is played immediately.

The mbelib synthesizer was optimized for the ESP32-S3, whose FPU has no double precision: every `cos(a·n + b)` is generated by a 32 bit phase accumulator and an interpolated table, the noise source is xorshift, and all math is single precision. A host test against the original decoder gives an SNR of 73 dB, so the audio is the same.

Measured live on a Cardputer during real calls:

| | Before optimization | v1.2.0 |
|---|---|---|
| Decode time per 60 ms packet, average | 34 ms | **10 ms** |
| Decode time, worst case | 56 ms | 28 ms |
| Audio gaps (underruns) | audible | **0** in 2868 packets |
| Clipped samples | 17 in 3 minutes | **0** |

### TX audio pipeline

```text
G0 / P held
→ PDM microphone, 16 kHz, DC removal
→ 2:1 to 8 kHz, 160 samples per 20 ms
→ blip25 AMBE+2 encoder
→ DMR 72 bit rW/rX/rY/rZ interleave
→ 3 × 9 byte frames → 27 byte ODTP payload
→ net task, paced every 60 ms
```

Verified call setup against live Open DMR Terminal servers:

```text
0x0911  DMR Voice LC header
0x0911  DMR Voice LC header
0x0920  DMR audio (27 bytes)
...
0x0912  DMR terminator
```

The 12 byte Voice LC carries the group (FLCO 0x00) or private (0x03) opcode, 24 bit destination and source IDs and RS(12,9) parity with the Voice LC mask 0x96. The Rewind `0x0928` super header is used for RX metadata only, never to open a TX call.

### PTT safety

- hold to talk only, allowed only when the DMR session is ready
- group TX is blocked while the talkgroup is busy; private TX is allowed anyway (it does not reach the TG), and incoming TG audio is dropped while transmitting
- group TX goes to the current TG; private TX needs a valid destination ID
- network and TG changes are blocked while transmitting
- BUSY, FAILURE, server close or network loss abort TX; an aborted PTT stays latched until released
- maximum continuous TX: 3 minutes

### Rewind transport

```text
"REWIND01"        8 bytes
type              uint16 little endian
flags             uint16 little endian
sequence          uint32 little endian
payload length    uint16 little endian
```

Main types: `0x0000` keepalive, `0x0002` challenge, `0x0003` authentication (SHA-256 of challenge + password), `0x0900` configuration, `0x0901` subscription, `0x0902` cancel, `0x0911` voice header, `0x0912` terminator, `0x0920` audio, `0x0928` super header, `0x0929` failure. Routine and realtime packets use separate sequence counters; the realtime one is monotonic for a connection.

## Project structure

```text
.
├── platformio.ini              pinned platform, no third party libraries
├── include/                    app_config.h, protected protocol / mapping headers
├── src/
│   ├── main.cpp                boot, task start, stats
│   ├── rtos.h                  task layout and event group bits
│   ├── hal/                    low level drivers
│   │   ├── board.h             Cardputer pin map
│   │   ├── lcd_st7789.*        ST7789 init, orientation, SPI DMA row push
│   │   ├── canvas.*            framebuffer, primitives, band diff push
│   │   ├── font5x7.h           6x8 bitmap font
│   │   ├── keyboard.*          74HC138 matrix scan, debounce, G0 button
│   │   └── i2s_audio.*         NS4168 speaker, PDM microphone
│   ├── net_rewind.*            net task: Rewind client
│   ├── rx_audio.*              rx_audio task: decode and playback
│   ├── audio_agc.*             loudness normalization
│   ├── tx_voice.*              tx_voice task: capture and encode
│   ├── audio_hw.*              half duplex audio ownership
│   ├── call_info.*             live call, last heard, RadioID lookup task
│   ├── wifi_mgr.*              non blocking Wi-Fi
│   ├── settings.*              NVS persistence
│   ├── tg_directory*           built in talkgroup directory and search
│   ├── notice.*                on screen messages from any task
│   ├── web_server.*            web page, status JSON, WebSocket audio, settings API
│   ├── web_config.*            PIN pairing, session token, commands to the UI task
│   ├── ota_update.*            firmware update from GitHub releases, rollback confirm
│   ├── ota_logic.h             release tags, versions, asset URLs, .sha256 parsing
│   ├── mini_json.h             flat JSON reader for the settings API
│   ├── web_assets.h            generated: gzipped page, script, decoder
│   ├── ui_app.cpp              navigation, keys, actions
│   ├── ui_screens.cpp          screen rendering
│   ├── ui_gfx.*                shared chrome, lists, text helpers
│   ├── dmr_ambe_mapping.cpp    DMR AMBE interleave (protected)
│   └── rewind_tx_protocol.cpp  Voice LC and header framing (protected)
├── lib/mbelib_classic/         mbelib, optimized for the ESP32-S3
├── codec/blip25_ffi/           Rust AMBE+2 encoder with C ABI
├── tools/
│   ├── dmr_mapping_test.cpp    host test
│   ├── rewind_tx_test.cpp      host test
│   ├── audio_agc_test.cpp      host test
│   ├── tg_directory_test.cpp   host test
│   ├── web_json_test.cpp       host test (settings API JSON parser)
│   ├── speaker_gain_test.cpp   host test (volume law, boost soft limiter)
│   ├── ota_logic_test.cpp      host test (update versions, tags, checksums)
│   ├── gen_tg_directory.py     regenerates the talkgroup directory
│   ├── ui_preview/             renders every screen on a PC
│   └── web/                    web page, WebAssembly decoder, build_web.py
└── docs/
```

## Build and flash

The platform is pinned to `espressif32@7.1.3` (Arduino 2.0.17, ESP-IDF 4.4): newer cores break the mbedtls headers and the ABI of the prebuilt Rust AMBE archive. The Arduino core is used only for Wi-Fi, NVS and HTTPS; there are no other libraries.

```bash
pio run -e m5stack-stamps3
```

```bash
pio run -e m5stack-stamps3 -t upload
```

Building the AMBE encoder needs the Xtensa Rust toolchain, which the build script installs with `espup`. To skip it, link the prebuilt archive that CI publishes as the `ambe-rust-esp32s3` artifact:

```bash
IU2VTP_AMBE_RUST_LIB=/path/to/libiu2vtp_blip25_ffi.a pio run -e m5stack-stamps3
```

### Flashing a CI build

Every CI run publishes `IU2VTP_Cardputer_DMR_Terminal_v<version>.bin` with its SHA-256. Writing only the application partition keeps your Wi-Fi, networks and talkgroups. Erase the OTA selector (`0xe000`) in the same command: after an over the air update the device runs from the second slot, and without the erase it would keep booting that one instead of the file you just wrote:

```bash
esptool --chip esp32s3 --port /dev/cu.usbmodemXXXX erase-region 0xe000 0x2000
```

```bash
esptool --chip esp32s3 --port /dev/cu.usbmodemXXXX write-flash 0x10000 IU2VTP_Cardputer_DMR_Terminal_v1.8.2.bin
```

For a first install (or a device that ran other firmware) use the full image, which contains bootloader, partition table and application and is written at `0x0`. It erases saved settings, and also works with browser based ESP flashers:

```bash
esptool --chip esp32s3 --port /dev/cu.usbmodemXXXX write-flash 0x0 IU2VTP_Cardputer_DMR_Terminal_v1.8.2_full_0x0.bin
```

Both files are attached to each [GitHub release](https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/releases).

### Tests

```bash
g++ -std=c++17 -Iinclude tools/dmr_mapping_test.cpp src/dmr_ambe_mapping.cpp -o /tmp/t1 && /tmp/t1
```

```bash
g++ -std=c++17 -Iinclude tools/rewind_tx_test.cpp src/rewind_tx_protocol.cpp -o /tmp/t2 && /tmp/t2
```

```bash
g++ -std=c++17 tools/audio_agc_test.cpp src/audio_agc.cpp -o /tmp/t3 && /tmp/t3
```

```bash
g++ -std=c++17 -Itools/ui_preview/mock -Isrc -Iinclude tools/tg_directory_test.cpp src/tg_directory.cpp src/settings.cpp -o /tmp/t4 && /tmp/t4
g++ -std=c++17 -Isrc tools/web_json_test.cpp -o /tmp/t5 && /tmp/t5
g++ -std=c++17 -Isrc tools/speaker_gain_test.cpp -o /tmp/t6 && /tmp/t6
g++ -std=c++17 -Isrc tools/ota_logic_test.cpp -o /tmp/t7 && /tmp/t7
```

```bash
tools/ui_preview/run.sh
```

CI runs all of them, builds the Rust encoder and the firmware, and uploads the firmware, the encoder archive and the UI preview as artifacts.

## AMBE+2 encoder

TX uses the MIT licensed `OpenBLIP25/blip25-vocoder` half rate 3600×2450 codec through a Rust static library and C ABI. Upstream states that the source is for research and educational purposes, that compiled code may be covered by patents (US8359197, anticipated expiration 2028-05-20), and that its codec engine was reverse engineered from a compiled reference vocoder. See [docs/AMBE_ENCODER.md](docs/AMBE_ENCODER.md) for implementation, patent notice and provenance details.

## Licenses

The project's own code is MIT licensed ([LICENSE](LICENSE)). The firmware also contains third party code, each under its own license:

- **mbelib** (RX AMBE+2 decoder, also compiled to WebAssembly for the web page): **ISC** license, Copyright (C) 2010 mbelib Author;
- **blip25-vocoder** (TX AMBE+2 encoder): MIT, with the upstream patent notice;
- **Adafruit GFX** 5x7 font: BSD 2-clause;
- **Arduino ESP32 core**: LGPL 2.1; **ESP-IDF** and **Mbed TLS**: Apache 2.0; **lwIP**: BSD 3-clause; **FreeRTOS**: MIT.

These licenses require their notices to travel with the compiled firmware too. The full texts are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [LICENSES/](LICENSES/); the same file is attached to every release as `IU2VTP_Cardputer_DMR_Terminal_v<version>_THIRD_PARTY_NOTICES.txt`, included in every CI firmware artifact, and served by the device at **http://cardputer-dmr.local/licenses** (linked from the web page footer).

## Current release

```text
v1.8.2
```

v1.8.2 updates the notices built into the firmware (`/licenses`) with the pointer to the separate notices of the early M5Stack based releases.

v1.8.1 shipped the third party notices with the firmware: mbelib's ISC license (and those of blip25, the font and the ESP32 core) are now attached to every release, included in the CI artifacts and served by the device at `/licenses`.

v1.8.0 added over the air updates from GitHub releases: automatic check, verified download (TLS and SHA-256), install when the radio is idle, automatic rollback if the new firmware does not start.

v1.7.0 added a volume boost up to 200%, with a soft limiter instead of hard clipping.

v1.6.0 added DMR network setup from the web page (add, edit, delete, select), protected by pairing with a PIN shown on the Cardputer. It also fixes text entry: `` ` `` and `~` can now be typed in passwords; Fn+` cancels a text field. And it fixes Wi-Fi connections that failed at once with "timeout" when started from the Wi-Fi menu (they only worked after a restart).

v1.5.2 explained Wi-Fi failures: the notice shows the reason (for example `wrong password?` or `network not found`) and the network list shows each network's security type (WPA2, WPA3, WPA2-Ent, ...).

v1.5.1 added a TAB shortcut to show or hide the Wi-Fi password during entry.

v1.5.0 added the web page: listen from a phone or PC browser with the AMBE+2 decoder running in WebAssembly, see who is talking and the last heard list, at http://cardputer-dmr.local.

v1.4.0 added the Audio settings: microphone gain, RX auto level (AGC) on/off with loudness and maximum boost, and a "hear yourself" microphone test: 3 seconds go through the AMBE+2 encoder and back through the decoder and AGC, exactly as other stations receive you.

v1.3.1 showed the PTT destination on the home screen: the talkgroup with a green GROUP tag, or the private contact (number and callsign or service name, e.g. 9990 Parrot) with a yellow PRIVATE tag. It lets private calls start while the listened talkgroup is busy (group calls are still blocked so you never talk over someone on the TG), and fixes a restart during longer transmissions: while transmitting, the network task polled with a zero timeout and kept core 0 busy, so the ESP32 task watchdog reset the device after about 5 seconds of TX. It also raises the microphone gain by 2 dB after the first on air test, and adds crash diagnostics: at boot the serial log shows the reset reason and, after a crash, a core dump summary (task, program counter, backtrace, never memory contents), and the screen shows a notice.

v1.3.0 added the built in talkgroup directory: 1853 known talkgroups with live search by name or number, names shown for any tuned TG, directory names prefilled when adding favorites, and new starter favorites for fresh installs.

v1.2.0 rebuilt the firmware from scratch:

- FreeRTOS task architecture and own hardware drivers, with no M5Stack libraries (static RAM 89 KB → 63 KB)
- redesigned interface: network and talkgroup pickers, named favorites, last heard, volume popup, brightness, settings menu
- caller name and location from RadioID.net with an on device cache
- realtime capable mbelib decoding, loudness normalization, gap free playback
- automatic recovery from DNS failures, stuck logins, silent servers and Wi-Fi drops
- many UI fixes from v1.1.x: notices were never shown, back navigation broke, text overlapped, input screens went stale, Wi-Fi blocked the screen

Protocol framing, the DMR AMBE mapping and the stored settings are unchanged: configuration is kept on upgrade.

**Validation status.** Tested live on a Cardputer with real traffic: RX, display, keyboard, Wi-Fi, the Rewind login and **TX with G0 PTT, both group calls on a talkgroup and private calls** (BrandMeister Parrot 9990), including transmissions longer than 15 seconds and private call RX of the Parrot reply. The RadioID caller lookup (callsign, name, location) is confirmed on real calls, and the web page with in-browser audio decoding was tested from a phone on live traffic.

## Development

Read [AGENTS.md](AGENTS.md), [STEERING.md](STEERING.md) and [.github/copilot-instructions.md](.github/copilot-instructions.md). The central rule: **preserve the verified RX and TX protocol and audio paths unless a change specifically targets them.**

Test carefully after changes to:

- DMR authentication and subscription
- RX audio continuity
- PTT press and release, Voice LC call setup
- group and private destination handling
- network pacing
- Wi-Fi loss, BUSY and FAILURE aborts
- speaker restoration after TX

## Author

**IU2VTP**

Amateur radio software project for M5Stack Cardputer, developed with the help of [Claude Code](https://claude.com/claude-code).
