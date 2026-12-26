# Third-party code

The M5StickC Plus wiring, display power, motion detection and tests adapt [BLE Button Bridge](https://github.com/usernamefourzerofour/ble-button-bridge/tree/650fc98a9bb5ec6c6f6459c7f498e8ba0cbb5f4a), MIT, Copyright (c) 2026 usernamefourzerofour, Copyright (c) 2025 Beat (original s3xy-virtual-button). The MIT terms below apply.

The display uses Inter, Copyright 2020 The Inter Project Authors. ESPHome downloads it at build time. See [SIL Open Font License 1.1](docs/Inter-OFL.txt).

In `components/commander_link/`:

- `pb.*`, `sec1.*` and `tests/golden_handshake.json`: [Wattline Embedded](https://github.com/cchvuth/wattline-embedded), commit `7670be0`. MIT, Copyright (c) 2026 the Wattline authors. Changed: include paths and C++ guards.
- `tiny_aes.*`: [tiny-AES-c](https://github.com/kokke/tiny-AES-c), public domain (Unlicense). Changed: file names, AES-256 selected, C++ guards.
- `monocypher.*`: [Monocypher](https://monocypher.org), BSD-2-Clause or CC0-1.0, Copyright (c) 2017-2019 Loup Vaillant.

The regen states and the request to refresh values were checked against Wattline and the S3XYCommander Swift library (MIT, Copyright (c) 2026 Niklas).

## MIT License (Wattline Embedded)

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
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
