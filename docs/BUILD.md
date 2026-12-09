# Build the PSP package

Build on Linux x86-64 or WSL2. The reference environment used WSL2, PSPDEV with PSPSDK, Allegrex GCC 15.2.0, CMake 3.28.3, Ninja 1.11.1 and Python 3.12.3. Install CMake, Ninja, pkg-config, GNU patch, Python 3.11+ and the host SDL2 and libpng 1.6 shared libraries. PSPDEV must provide PSP SDL2, SDL2_image and SDL2_mixer with PNG, Ogg Vorbis and zlib support. The Python packers use the standard library and ctypes. MP3 builds also require host `ffmpeg` and `ffprobe` with the libmp3lame encoder. The reference conversion uses FFmpeg 8.1.3. See [Audio](AUDIO.md).

For MP3 builds, set `PSP_MUSIC_ORIGINALS` to your locally supplied original music directory as described in [Audio](AUDIO.md).

Set `PSPDEV` to the installed PSPDEV prefix and add its `bin` to PATH. From the repository root run:

```sh
export PATH="$PSPDEV/bin:$PATH"
psp-cmake -S port -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPSP_PORT_VERSION=1.1 -DPSP_STANDALONE=ON -DPSP_LOGGING=OFF \
  -DPSP_RELEASE_OPTIMIZATION=O2 -DPSP_MEDIA_ENGINE=ON \
  -DPSP_MUSIC_ORIGINALS="$PSP_MUSIC_ORIGINALS" \
  -DPSP_DEV_TOOLS=OFF -DPSP_LEVEL_JUMPS=OFF
cmake --build build --parallel 2
PBP=build/stage/BLIPBLOP_1.1/EBOOT.PBP
python3 -B port/tools/verify_xmb.py "$PBP" sources/xmb/ICON0.png sources/xmb/PIC1.png
python3 -B port/tools/pack_resources.py verify build/resource-tree/assets "$PBP"
sha256sum "$PBP"
```

The SDL2 host library does PCM preparation according to the host SDL implementation. `PSP_HOST_SDL2_LIBRARY` can select an explicit shared library. When using an isolated runtime with a different glibc, `PSP_HOST_SDL2_LOADER` selects its loader. The reference build used SDL2 supplied with the PPSSPP Flatpak and the Freedesktop 26.08 runtime through these flags. Use native distro SDL2 when available. Exact PCM hashes across SDL versions require verification. No emulator is needed by the build.

Configuration copies and patches the upstream source into the build overlay. The `stage` target creates the resource tree, generates the packed banks and assembles the standalone PBP. Approved ending and credit inputs are bundled under `port/approved-assets`. Build intermediates stay under `build/`.

The CMake options `PSP_HOST_FFMPEG` and `PSP_HOST_FFPROBE` can select explicit host tools. Use fresh build directories to compare `-DPSP_RELEASE_OPTIMIZATION=Os` and `-DPSP_RELEASE_OPTIMIZATION=O2`, or to use `-DPSP_MEDIA_ENGINE=OFF` for software Ogg. Install the tested EBOOT in its own directory under PSP/GAME.

A new build may differ in its PRX as a result of build provenance and tools. Use the hardware-tested EBOOT and the published checksum as the release artifact. For developer diagnostics, configure a separate directory with `PSP_LOGGING=ON`; shortcuts require `PSP_DEV_TOOLS=ON`.

For the byte-for-byte reference comparison, the Flatpak library and loader were discovered as follows. Their reference SHA-256 values are `23c27b0327079eb13e138b3392568115f751c5af0212fc81b5f3bbb07974c0e2` and `6b887f408400b77f99a5c0e99f380c84264eef29156c191713b3343189cb0391` respectively.

```sh
flat=$(flatpak info --show-location org.ppsspp.PPSSPP)/files
runtime=$(flatpak info --show-location org.freedesktop.Platform//26.08)/files/lib/x86_64-linux-gnu
psp-cmake -S port -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPSP_PORT_VERSION=1.00 -DPSP_STANDALONE=ON -DPSP_LOGGING=OFF \
  -DPSP_RELEASE_OPTIMIZATION=Os -DPSP_MEDIA_ENGINE=OFF \
  -DPSP_DEV_TOOLS=OFF -DPSP_LEVEL_JUMPS=OFF \
  -DPSP_HOST_SDL2_LIBRARY="$flat/lib/libSDL2-2.0.so.0" \
  -DPSP_HOST_SDL2_LOADER="$runtime/ld-linux-x86-64.so.2"
cmake --build build --parallel 2
```

The clean source export with these dependencies reproduced the reference PBP byte for byte, including the executable and all 1,143 embedded entries.
