# PSP Savedata

The native slot is `ms0:/PSP/SAVEDATA/BBPS00001PROFILE/`. Use game name `BBPS00001`, save name `PROFILE` and file `PROFILE.DAT`. Preserve the existing fixed 16-byte application key and `secureVersion=0` in `port/src/savedata.cpp`.

`port/src/savedata_format.h` defines BBSD schema 1 with a 4096-byte capacity, payload sizes and CRC32. The two payloads carry settings and high-score JSON. Settings include music and SFX volumes, analog stick, mapped controls, Autosave and language. Older profiles without a language field default to English. The first launch can import old loose settings where the native slot is missing. Keep read compatibility by adding optional keys with defaults, and validate changes before applying loaded settings.

AUTOLOAD runs at launch regardless of the Autosave preference. SAVE and LOAD are manual actions from the title Options. Changed preferences and records can trigger AUTOSAVE when it is on. Switching Autosave off performs zero automatic writes, including the switch itself. Save manually to persist the off preference. Preserve the existing protection for unreadable profiles. Save, Load, Language and Autosave controls are unavailable in pause Options.
