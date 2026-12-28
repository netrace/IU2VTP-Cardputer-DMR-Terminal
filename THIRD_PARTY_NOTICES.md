# Third party notices

The IU2VTP Cardputer DMR Terminal firmware (`IU2VTP_Cardputer_DMR_Terminal_v*.bin`) and its web page contain code from the projects below. Their licenses require these notices to accompany the source **and the compiled firmware**: this file is attached to every release, shipped in every CI firmware artifact, and served by the device itself at `http://cardputer-dmr.local/licenses`.

The project's own code is under the MIT license (see `LICENSE`). Full texts of the Apache 2.0 and LGPL 2.1 licenses are in `LICENSES/`.

Releases v1.0.3, v1.1.0 and v1.1.1 were built on the M5Stack libraries and carry more components: see `docs/THIRD_PARTY_NOTICES_v1.0_v1.1.md`, also attached to those releases.

| Component | Used for | License | In |
|---|---|---|---|
| mbelib (classic, modified) | AMBE+2 voice decoding (RX), also compiled to WebAssembly for the web page | ISC | `lib/mbelib_classic/`, firmware, web page |
| blip25-vocoder (OpenBLIP25) | AMBE+2 voice encoding (TX) | MIT, patent notice | `codec/blip25_ffi/` (Rust crate), firmware |
| Adafruit GFX 5x7 font | display font | BSD 2-clause | `src/hal/font5x7.h`, firmware |
| Arduino ESP32 core 2.0.17 | Wi-Fi, NVS, HTTP(S) | LGPL 2.1 | firmware |
| ESP-IDF 4.4 | system, drivers, HTTP server/client, OTA | Apache 2.0 | firmware |
| Mbed TLS 2.28 | TLS, SHA-256 | Apache 2.0 | firmware |
| lwIP | TCP/IP stack | BSD 3-clause | firmware |
| FreeRTOS kernel 10.4 | tasks | MIT | firmware |
| ESP-IDF root certificate bundle | TLS certificate verification | Mozilla CA list (MPL 2.0 data), via ESP-IDF | firmware |

## mbelib

The decoder in `lib/mbelib_classic/` is mbelib (https://github.com/szechyjs/mbelib), modified for speed on the ESP32-S3 (phase accumulator, interpolated cosine table, float only synthesis). The web page decoder (`ambe.wasm`) is the same code compiled to WebAssembly.

```text
Copyright (C) 2010 mbelib Author
GPG Key ID: 0xEA5EFE2C (9E7A 5527 9CDC EBF7 BF1B  D772 4F98 E863 EA5E FE2C)

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
PERFORMANCE OF THIS SOFTWARE.
```

mbelib's own patent notice applies: compiled objects using it, and running them, may be covered by patents (see `docs/AMBE_ENCODER.md`).

## blip25-vocoder

TX encoding uses the `blip25-vocoder` crate (https://github.com/openBLIP25/blip25-vocoder), linked as a static Rust library.

```text
MIT License

Copyright (c) 2026 Chance Lindsey

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OF OR OTHER DEALINGS IN
THE SOFTWARE.
```

Upstream also states, in its `PATENT_NOTICE.md` and `ATTRIBUTION.md`, that the source is provided for research and educational purposes, that compiled objects and running them may be covered by patents (notably US8359197, anticipated expiration 2028-05-20), and that its codec engine was reverse engineered from a compiled reference vocoder image rather than written from the TIA-102 specifications. See `docs/AMBE_ENCODER.md`. This project makes no legal conclusion about it.

## Adafruit GFX font

`src/hal/font5x7.h` is the classic 5x7 glyph table of the Adafruit GFX Library (https://github.com/adafruit/Adafruit-GFX-Library).

```text
Software License Agreement (BSD License)

Copyright (c) 2012 Adafruit Industries.  All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

- Redistributions of source code must retain the above copyright notice,
  this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## Arduino ESP32 core

The firmware is built on the Arduino core for the ESP32 (https://github.com/espressif/arduino-esp32), version 2.0.17, which is distributed under the GNU Lesser General Public License, version 2.1 (full text: `LICENSES/LGPL-2.1.txt`). The core is linked statically. As the LGPL allows, the complete source of this firmware and the exact build setup (`platformio.ini`, pinned `espressif32@7.1.3`) are public in this repository, so the firmware can be rebuilt and relinked against a modified core.

## ESP-IDF and Mbed TLS

The Arduino core includes ESP-IDF 4.4 (https://github.com/espressif/esp-idf, Copyright Espressif Systems (Shanghai) Co., Ltd.) and Mbed TLS 2.28 (https://github.com/Mbed-TLS/mbedtls, Copyright The Mbed TLS Contributors), both licensed under the Apache License, Version 2.0 (full text: `LICENSES/Apache-2.0.txt`). Some ESP-IDF components carry their own notices in the ESP-IDF source tree. The firmware uses them unmodified, as prebuilt by the Arduino core.

## lwIP

```text
Copyright (c) 2001-2004 Swedish Institute of Computer Science.
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. The name of the author may not be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED
WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT
SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
OF SUCH DAMAGE.
```

## FreeRTOS

```text
FreeRTOS Kernel V10.4.3
Copyright (C) 2019 Amazon.com, Inc. or its affiliates.  All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```
