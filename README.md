# Blip & Blop: Balls of Steel for PSP

Unofficial native PSP port of LOADED Studio’s 2002 PC game. **1.00** is the stable release, tested on a PSP-1004 with 32 MB RAM and ARK-5. It includes the twelve original levels, English and Italian, GE hardware acceleration, native PSP Savedata and a standalone EBOOT.PBP.

## Install

Create a directory such as `ms0:/PSP/GAME/BLIPBLOP/`, copy the release’s `EBOOT.PBP` there and start it from the XMB. Pick a language on first launch, then press START after the intro. The PSP hardware test covers the PSP-1004 and ARK-5 configuration. On that configuration the XMB omits the version row for this title.

| Control | Action |
|---|---|
| D-pad / enabled analog stick | Move and aim |
| X / Circle | Confirm / back in menus |
| X / Square / Circle | Jump / fire / special weapon in game |
| L / R | Change weapon |
| START | Open the title menu, pause, or open name entry after a record |

Game options and high scores are stored under `ms0:/PSP/SAVEDATA/BBPS00001PROFILE/`. With Autosave off, choose Save in title Options to save changes. Use HOME → Quit Game to exit.

## Develop

[Build from source](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Performance](docs/PERFORMANCE.md) · [Assets](docs/ASSETS.md) · [Localization](docs/LOCALIZATION.md) · [Savedata](docs/SAVEDATA.md) · [Packaging](docs/PACKAGING.md) · [Contributing](CONTRIBUTING.md)

Original game by LOADED Studio. The PSP port uses the SDL2 fork published by Ben Karaban and its contributors. See the [credits and redistribution status](THIRD_PARTY_NOTICES.md) and [release notes](docs/RELEASE_1.00.md).
