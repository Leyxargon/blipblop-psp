# Credits and redistribution

- **Original game** — LOADED Studio, 2002. See the in-game credits for original contributors and artwork and audio attribution.
- **SDL2 port** — Ben Karaban and upstream contributors. The SDL2 source revision is pinned in the architecture guide. Original source headers and the upstream README are retained. [Source project](https://github.com/benkaraban/blip-blop)
- **PSP port and Italian localization** — PSP port contributors and Italian localization contributors. The game preserves the upstream credits and the PSP port credit.
- **Libraries** — Vendored nlohmann/json headers declare MIT. The base64 header references Tobias Locker’s MIT-licensed base64 project. Build and runtime use PSPSDK/PSPDEV, SDL2, SDL2_image, SDL2_mixer, libpng, zlib and Vorbis components under their respective licenses. Follow the notices and redistribution terms of the exact toolchain packages used. [nlohmann/json](https://github.com/nlohmann/json) · [base64](https://github.com/tobiaslocker/base64) · [SDL](https://www.libsdl.org/) · [PSPSDK](https://github.com/pspdev/pspsdk)

The upstream README explicitly states that the original authors made the game's source open. This source update preserves that provenance and the existing author notices. The PSP-specific Media Engine implementation and build tooling were developed for this port. Changes to upstream interfaces are applied through the existing PSP patches. No Android-port code was imported.

The Android port at https://github.com/smartties/Blip-Blop-for-Android declares GPL-3.0. That declaration does not automatically establish redistribution terms for all original game recordings or art. The two original recordings newly required by the 1.1 conversion pipeline are supplied locally as described in [Audio](docs/AUDIO.md). No blanket license is assigned to the combined game, original resources or localized derivatives.


## MIT notice for the bundled headers

nlohmann/json — Copyright (c) 2013–2023 Niels Lohmann.
base64 — Copyright (c) 2019 Tobias Locker.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
