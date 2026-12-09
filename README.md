# Blip & Blop: Balls of Steel — PSP

**Version 1.1** · Stable, tested on physical PSP hardware

[English](README.md) | [Italiano](README.it.md)

**AI-assisted development:** This PSP port was developed with the support of AI for implementation, optimization, debugging, localization and documentation. Development was directed by me, also testing and validation on my PSP 1004.

An unofficial native PlayStation Portable port of the 2002 run-and-gun game developed by LOADED Studio, based on the [SDL2 source project maintained by Ben Karaban](https://github.com/benkaraban/blip-blop).

Play as Blip or Blop and fight your way through a chaotic world of twisted parodies, bizarre enemies, powerful weapons and challenging boss battles. The PSP port preserves the original campaign, visual identity, soundtrack and irreverent humour while adapting the game to handheld hardware.

## Features

- Complete single-player campaign with all 12 original levels, including bonus stages and boss encounters.
- Native PSP implementation using PSPSDK and hardware-accelerated rendering through the PSP Graphics Engine (GE).
- Optimized graphics, scrolling, memory management, audio and frame pacing, designed with the 32 MB RAM budget of the original PSP in mind.
- Native 480 × 272 PSP display presentation.
- English and Italian language support, including menus, dialogues, mission briefings and localized graphical assets.
- PSP-specific controls, optional analog stick support and an in-game controls guide.
- Independent music and sound effects volume controls.
- Native PSP Savedata integration for settings and high scores, with automatic and manual saving and loading options.
- Native PSP on-screen keyboard for high-score names.
- Standalone distribution: all game resources are embedded in a single `EBOOT.PBP`, with no external asset directory required.
- Diagnostic logging disabled in the public release.

## Download and installation

The game is available on [PSPStore](https://pspstore.baboonlabs.io/app/blip-blop-balls-of-steel). Prebuilt binaries can also be distributed through this repository's GitHub Releases section.

1. Download the release `EBOOT.PBP`.
2. Create a dedicated game folder on your PSP storage, for example `PSP/GAME/BLIPBLOP/`.
3. Copy `EBOOT.PBP` into that folder.
4. Open **Game** in the PSP XMB and launch *Blip & Blop: Balls of Steel*.

The resulting installation should look like this:

```text
PSP/
└── GAME/
    └── BLIPBLOP/
        └── EBOOT.PBP
```

A homebrew-capable PSP environment is required. No additional game resources need to be copied or extracted. Settings and high scores are stored separately through the native PSP Savedata system.

## Controls

| PSP control | Action |
| --- | --- |
| D-pad | Move |
| Analog stick | Move (when enabled in Options) |
| Square | Shoot |
| Cross (X) | Jump |
| Circle | Special weapon |
| L / R | Switch weapon |
| START | Pause |

The controls guide is available from the Options menu in both supported languages.

## Compatibility and known issues

Version 1.00 was successfully tested on real PSP-1004 hardware (32 MB RAM) running ARK-5 custom firmware. Compatibility with every PSP model, firmware combination or emulator has not been established.

A community report describes a black screen before the opening cinematic on another PSP-1000. The cause has not yet been confirmed. If you encounter this issue, please report it through GitHub Issues, including your PSP model, firmware and custom firmware, enabled plugins, storage type and whether the language selection or Savedata dialog appears. Do not delete your existing save data to troubleshoot without making a backup.

## 1.1 performance update

The 1.1 release improves gameplay performance and frame pacing. It uses `-O2` and hardware-assisted MP3 decoding through the PSP Media Engine, reducing CPU work during music playback. Physical testing on a PSP-1000-class console confirmed the stable 30 FPS gameplay target. Native 480 × 272 widescreen presentation, graphical quality, 1.00 Savedata compatibility and the single-file standalone EBOOT are preserved. See [Audio](docs/AUDIO.md) and [Performance Update](PERFORMANCE_UPDATE_110.md).

## Building from source

This repository contains the source tree, PSP-specific code and patches, editable game resources, localization data and the tools required to build the standalone release.

The development environment uses PSPDEV / PSPSDK, CMake, Ninja and Python on Linux or WSL2. Follow the repository's build instructions in [AGENTS.md](AGENTS.md) and the [technical documentation](docs/) for the exact toolchain requirements, configuration flags, asset preparation and release commands. Use the existing build and packaging pipeline rather than copying or modifying generated runtime files manually.

The consolidated 1.00 source snapshot was verified by an isolated build that reproduced the tested EBOOT byte for byte, including its PBP sections and 1,143 embedded resources. This is a result for the reference build environment, not a guarantee of identical output with every toolchain version.

## Development and localization

Contributions, bug reports and new translations are welcome, subject to the applicable rights and distribution terms of the original material.

The project documentation is intended to help both human contributors and coding agents understand the existing implementation without requiring access to historical development sessions. Start with [AGENTS.md](AGENTS.md), then consult the [technical documentation](docs/) and the [changelog](CHANGELOG.md).

New localizations should preserve text identifiers, font compatibility and the existing Savedata format, and should include any necessary translated graphical assets. Use the established asset packing and standalone packaging tools. Preserve the 32 MB memory target and avoid loading the entire embedded resource archive into RAM or extracting it to storage.

## Credits and attribution

- **Original game (2002):** LOADED Studio and the original game contributors.
- **Upstream SDL2 source project:** Ben Karaban and its contributors — [benkaraban/blip-blop](https://github.com/benkaraban/blip-blop).
- **Native PSP port and Italian localization (2026):** me.

The original in-game credits have been preserved. This is an independent, unofficial homebrew port, not an official release by the original developers or Sony.

The original code, artwork, audio and other third-party material remain subject to their respective rights and applicable terms. Attribution does not constitute a license grant. Refer to the applicable notices and licenses accompanying the source material.

## Content notice

The original game contains cartoon violence, strong language, dark humour and satirical depictions of fictional characters.
