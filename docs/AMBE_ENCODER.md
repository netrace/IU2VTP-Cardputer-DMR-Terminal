# AMBE+2 Encoder

TX uses the MIT-licensed `OpenBLIP25/blip25-vocoder` half-rate 3600×2450 encoder.

## Embedded integration

The encoder is built as a Rust static library for ESP32-S3 and exposed to C++ through a small C ABI.

Input:
```text
160 signed PCM samples
8 kHz mono
```

Output:
```text
72 AMBE+2 bits / 9 bytes
```

The Rust output represents the codec code vectors. Before ODTP transmission the firmware applies the DMR-specific 72-bit `rW/rX/rY/rZ` interleave for each 9-byte frame.

Three DMR-ordered 9-byte frames are concatenated into each 27-byte Rewind `0x0920` audio payload.

## ESP32-S3 stack

The Rust encoder requires more stack than the Arduino default loop task. Since v1.2.0 it runs in the dedicated `tx_voice` FreeRTOS task with a 32 KiB stack (`rtos::STACK_TX_VOICE`), so the UI loop task keeps a small stack.

## Patent notice and provenance

The upstream project documents that its AMBE+2 implementation may read on active patent claims and identifies US8359197 with an anticipated expiration date of 2028-05-20.

Upstream also states, in `PATENT_NOTICE.md` and `ATTRIBUTION.md` of the crate:

- the source is provided for research and educational purposes, and executable objects compiled from it, and running them, may be covered by patents;
- the codec engine (`src/engine/`, analysis and synthesis, and the AMBE+2 vector quantizer tables) was recovered by reverse engineering a compiled image of the DVSI reference software vocoder, not written from the TIA-102 specifications; the wire layer (framing, FEC, bit interpretation) is written from the published standard.

The compiled firmware of this project, including the release binaries, contains that encoder. RX decoding uses mbelib, which carries its own patent notice of the same kind.

This repository does not make an independent legal conclusion. Builders/distributors should review the upstream patent notice and attribution statement and perform their own due diligence.

Licenses and notices of all third party code: [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

Upstream:
https://github.com/OpenBLIP25/blip25-vocoder
