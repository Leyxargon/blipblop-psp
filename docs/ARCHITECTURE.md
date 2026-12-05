# Architecture

The PSP build vendors the SDL2 port at revision `3bd0f3d9fa92e9c41eab698856b68aef4c66691e`. Original engine logic is under `sources/sdl2/src`. The PSP target adds `port/src` and applies `psp.patch`, `fp32.patch`, `native_renderer.patch`, `asset_pacing.patch`, `refinement.patch`, then `final_release.patch`. CMake substitutes the patched files at compile time. The compiler overlay is disposable.

- **Boot and loop.** PSP code in the compiled `core/main.cpp` uses `port/src/platform.cpp` for clock, input and worker setup. `core/startup.cpp` loads settings and initializes SDL. `core/game.cpp` runs the fixed-step simulation. `core/game_screens.cpp` runs the title, briefings, score entry and transitions.
- **Levels.** `assets/bb.lst.json` determines campaign order. Level data lives under `assets/lvl`. `level/events`, `entities` and `level/world` drive events, entities and collisions. `cinematics` handles dialogue and cinematics. Make level and behavior changes in the corresponding source inputs.
- **Rendering.** `port/src/graphics.cpp` owns the native framebuffers, DMA transfers and presentation. `gameplay_ge.cpp` handles the GE, atlas, batches and water pass. The patched `level/scroll.cpp` and scroll-view code stage and repair the scrolling world. [Performance](PERFORMANCE.md)
- **Audio and asset I/O.** `asset_io.cpp` owns the asset worker. `sound.cpp` loads PCM banks. `music_stream.cpp` feeds the Ogg decoder through SDL_RWops. `resources.cpp` translates logical asset paths into bounded reads from the launched PBP.
- **Input and menus.** `platform.cpp` translates PSP inputs. The patched `engine/input.cpp` and `menus` consume them. `core/config.cpp`, `core/app.cpp`, `localization.h` and `savedata.cpp` combine game options, language and profile storage.
