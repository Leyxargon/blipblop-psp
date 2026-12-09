# Changelog

## 1.1 — Milestone VIII
- Selects `-O2` for the Release target and uses the PSP native MP3 decoder for the standalone soundtrack.
- Keeps the software Ogg backend as a build-time rollback. Physical PSP-1000-class testing confirmed the 30 FPS gameplay target and improved frame pacing. Native widescreen presentation and the standalone distribution are preserved. 1.00 remains the rollback release.

## 1.00
- Hardware-tested standalone EBOOT with an indexed DATA.PSAR and no loose runtime assets. Public logging and developer shortcuts are off.

## 0.95–0.95.2
- Three release candidates. RC1 reduced the public diagnostic surface. RC2 standardized loading notices, added START before high-score name entry, and added volume ticks. RC3 removed Autosave decorations and restored the RC1 timer rendering. RC3 was verified on PSP.

## 0.90–0.91.1
- 0.90 introduced full English/Italian selection, localized graphics and a compatible language preference. 0.90.1 refined Italian content and removed the control-remapping screen.
- 0.90.2 added PRESS START and fixed briefing input carry-over. A Bisous 3 rain experiment was reversed in 0.91, which also restored epilogue performance. 0.91.1 corrected Italian intro overlay geometry.

## 0.81–0.81.7
- Improved GE menus, character selection, final scenes and credits. Added native PSP profiles and a compatible legacy import. 0.81.2 restored crisp native-resolution UI fonts.
- 0.81.3 stabilized the Savedata key settings on hardware. 0.81.4 added manual and automatic profile operations.
- 0.81.5 and 0.81.5.1 were rejected after hardware boot failures. 0.81.6 recovered the validated PSP packaging. 0.81.7 stabilized pause Options and is the hardware-approved pre-localization baseline.

## 0.74–0.80.1
- 0.74/0.74.1 expanded Options and controls, added native OSK and refined frame pacing. 0.75 improved music activation; 0.75.1 recovered the approved baseline and packed Controls Guide.
- 0.76–0.79 explored atlas residency, snow and framebuffer transfers. Some variants remained experimental. 0.79.1 became the seventh milestone with the moving RAM scrolling window.
- 0.80/0.80.1 refined offline graphics, PSP glyphs, native UI assets and gameplay input. 0.80.1 restored the approved menu layout.

## 0.63.1–0.73
- 0.63.1 milestone 1 brought native ABGR8888. 0.64.3 milestone 2 stabilized asset I/O and frame pacing. 0.65 milestone 3 introduced GE sprite composition and its atlas.
- 0.67 milestone 4 preserved clipped world composition. 0.70 milestone 5 established persistent scrolling. 0.73 milestone 6 delivered the GE water pass approved on hardware.

## 0.40–0.62
- Early PSP adaptations established native 480×272 presentation, adaptive camera, ABGR experiments, offline asset preparation, input mapping, analog hysteresis and XMB artwork.
- 0.52 was the playable beta baseline with the twelve levels started in emulation and a fix for the first water-frame allocation failure. 0.54 became a graphical checkpoint. 0.57 and 0.62 served as rollback references for subsequent rendering experiments.
