# Asset pipeline

Edit authoritative PNGs, WAVs, Ogg files, JSON manifests, fonts, levels, dialogue and scripts in `sources/sdl2/assets`, or the language-specific inputs listed in the [localization guide](LOCALIZATION.md). Maintain original transparency, crop anchors and frame names. XMB icons and the Savedata icon source are in `sources/xmb`.

CMake invokes `pack_decor.py` for 480×360 background strips, `pack_levels.py` for terrain collision caches, `pack_menu.py` for BBM4 screens, `pack_sprites.py` for BBS2 sprite and glyph banks, and `pack_audio.py` for native PCM banks. `pack_gameplay_ui.py` produces resized glyphs and interface graphics using Lanczos with premultiplied alpha. Native font variants preserve the corresponding anchors and metrics. GE atlas placement happens at runtime. Ogg files are streamed in pages.

To replace a texture or font, update the source image and its sheet or glyph JSON together, preserving logical identifiers. For briefings, replace the matching source PNG at 480×257, preserving the footer. For localized graphics update the manifest path, geometry and SHA-256. Rebuild `stage` in a fresh directory as in [Build](BUILD.md). The resource tree and baked banks are generated. Use `pack_resources.py verify` and test the rendered result in PPSSPP and on the target PSP where visual impact warrants it.

The approved credits pages and ending override in `port/approved-assets` are explicit compatibility inputs sourced from tested releases. Graphics changes that affect these overrides require rebuilding and validating the relevant packed bank together with its PNGs and metadata. [Packaging](PACKAGING.md)
