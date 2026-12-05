# Localization

English and Italian use the same event scripts. The original English dictionary is `sources/sdl2/assets/uk.dat.json` and the Italian dictionary is `BlipBlop_090_localization/assets/it/it.dat.json`. Both have 138 entries and preserve empty strings. Original IDs drive menu and RPG text. PSP-specific text comes from the 49 entries in `BlipBlop_090_localization/ui_strings.json`, compiled into `localization_data.h` by `port/tools/stage_localization.py`.

The overlay’s `core/app.cpp` loads a dictionary and replaces the localized interface bank when the language changes. The language picker and title Options select the active language, and the settings JSON retains it. Legacy profiles default to English. Cinematics and graphics banks use the active language to select replacement frames. The English base supplies shared art; staged Italian texture banks contain the substitutions. See `PspLocale` in `port/src/localization.h` and the patched picture-bank loader.

## Graphics

| Bank | Contents |
|---|---|
| `brief1.gfx` | Mission 1 |
| `brief2.gfx` | Bonus Stage 1 |
| `brief3.gfx` | Mission 2 |
| `brief4.gfx` | Mission 3 |
| `brief5.gfx` | Bonus Stage 2 |
| `brief6.gfx` | Mission 4, Video |
| `brief7.gfx` | Final mission |

Briefings are native 480×257, with 15 rows reserved for the footer. Intermediate briefing illustrations retain their shared base paths. Controls Guides are 480×272. Full-screen native menu overlays target 480×272; original animation sheets use their per-frame geometry. The manifest lists all language-specific sources and the required PNG geometry, including the 17 intro replacements, character-selection title, VAI! arrow and FINE. The English GO!, THE END and shared intro geometry come from the upstream tree. The six animated words in the Italian intro have explicit hotspots.

| Language | Logical path | Input size |
|---|---|---|
| it | `gfx/inter.gfx/select_title_en.png` | 550×31 |
| it | `gfx/intro.gfx/they_are_coming.png` | 640×480 |
| it | `gfx/intro.gfx/who_can_stop_them.png` | 640×480 |
| it | `gfx/intro.gfx/word_are.png` | 144×68 |
| it | `gfx/intro.gfx/word_bad.png` | 59×22 |
| it | `gfx/intro.gfx/word_can.png` | 148×72 |
| it | `gfx/intro.gfx/word_coming.png` | 364×68 |
| it | `gfx/intro.gfx/word_dumb.png` | 69×18 |
| it | `gfx/intro.gfx/word_evil.png` | 53×18 |
| it | `gfx/intro.gfx/word_nasty.png` | 115×27 |
| it | `gfx/intro.gfx/word_rude.png` | 65×18 |
| it | `gfx/intro.gfx/word_sadistic.png` | 88×13 |
| it | `gfx/intro.gfx/word_stop_them.png` | 396×56 |
| it | `gfx/intro.gfx/word_stupid.png` | 67×13 |
| it | `gfx/intro.gfx/word_they.png` | 304×68 |
| it | `gfx/intro.gfx/word_ugly.png` | 76×22 |
| it | `gfx/intro.gfx/word_vicious.png` | 105×18 |
| it | `gfx/intro.gfx/word_who.png` | 116×60 |
| it | `gfx/misc.gfx/go_arrow.png` | 545×39 |
| it | `gfx/theend.gfx/the_end_new.png` | 480×272 |
| it | `gfx/brief1.gfx/briefing.png` | 480×257 |
| it | `gfx/brief2.gfx/briefing.png` | 480×257 |
| it | `gfx/brief3.gfx/briefing.png` | 480×257 |
| it | `gfx/brief4.gfx/briefing.png` | 480×257 |
| it | `gfx/brief5.gfx/briefing.png` | 480×257 |
| it | `gfx/brief6.gfx/briefing.png` | 480×257 |
| it | `gfx/brief7.gfx/briefing.png` | 480×257 |
| en | `gfx/inter.gfx/controls_guide.png` | 480×272 |
| it | `gfx/inter.gfx/controls_guide.png` | 480×272 |

## Add a third language

1. Start with a copy of the dictionary. Preserve ID order, placeholders and empty entries. Keep the existing language IDs and give the new language a distinct ID.
2. Extend the explicit two-language conditions in the app, language menu, first-launch picker and settings deserializer. Keep existing profile values valid, and retain the fallback for absent or unknown values.
3. Extend the PSP catalog with the same keys plus labels for the new language. Update the generator’s language columns, entry-count validation, runtime lookup and native Savedata metadata bounds checks.
4. Add artwork under the new language namespace in the localization input tree. Register its logical path, dimensions, SHA-256 and any applicable hotspot in `asset_manifest.json`. Extend the stage script’s approved-language restrictions and variant bank generation, then select those banks from the compiled resource loaders.
5. Check every glyph in the relevant font JSON and sheet. Italian runtime text uses letter-plus-apostrophe for accents; images can contain normal diacritics. For a different alphabet, evaluate the glyph atlas, text decoding, width and wrapping instead of copying the Italian convention. Check long lines at native resolution.
6. Rebuild and verify from a clean stage. Confirm that BBAR contains the new files, then check boot, settings across restart, both existing languages, new menus, briefings, dialogue, intro, ending and native utility labels.
