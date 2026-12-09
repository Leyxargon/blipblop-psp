# PSP audio

The game uses `MusicBank` for cues and keeps the existing PCM pool, SFX voices and SDL device at 44.1 kHz stereo. The 1.00 backend decodes Vorbis in SDL_mixer, prepares decoders before play and shares a 1,152 KiB ceiling on resident compressed music pages. The build option `PSP_MEDIA_ENGINE=OFF` restores that backend and stages only Ogg.

In 1.1, a native decoder thread owns module setup, the BBAR file handle, compressed reads, the single decoder handle and its release. The thread loads the official AV codec and MP3 modules through `sceUtilityLoadModule`, uses `sceMp3` for decode and waits on a semaphore when idle or its PCM queue is full. Menu and gameplay code submit commands without waiting for storage or firmware. The SDL music hook consumes queued PCM before the original SFX postmix. This preserves the mix order, music and SFX gains and pause attenuation on the existing hardware output channel. The callback never decodes, seeks or allocates. The audio buffers remain in main RAM.

Each MP3 is stored as a bounded resource in DATA.PSAR. The native decoder requests offsets relative to that resource. The producer applies the generated per-track PCM window to skip LAME delay and tail padding. Looping resets the input and reapplies that window. Emulator playback verifies integration; codec delay and loop boundaries still require PSP listening tests.

## Rebuild music

The host needs FFmpeg with libmp3lame and FFprobe. CMake does the following during a normal MP3 build. For an offline-only check:

```sh
python3 -B port/tools/pack_music.py prepare sources/sdl2/assets/mbk \
  sources/music-original build/music-mp3 build/generated/mp3_tracks.h \
  --ffmpeg ffmpeg --ffprobe ffprobe
```

The existing music banks enumerate the 16 tracks. Two original 128 kb/s MPEG streams in `sources/music-original` are reused; a leading zero block in each `.zik` is excluded. Fourteen tracks are transcoded from the stable Ogg sources to 192 kb/s MPEG-1 Layer III. Mono is duplicated into stereo without gain adjustment. Two 22.05 kHz sources are resampled to 44.1 kHz. There is no normalization or tempo change. The packer checks complete MPEG frames and validates the encoded PCM window using the encoder's gapless data before removing its Info frame. The standalone resource tree contains the MP3 tracks in place of their Ogg counterparts. It leaves sound effects and the music-bank JSON intact.

The PSP HAL calls follow the installed PSPSDK interfaces. [PSPSDK MP3 example](https://github.com/pspdev/pspsdk/blob/master/src/samples/mp3/main.c) · [PSPSDK API](https://pspdev.github.io/pspsdk/pspmp3_8h.html) · [PPSSPP Media Engine notes](https://www.ppsspp.org/docs/development/ppsspp-internals/media-engine/)

## Locally supplied original recordings

The source update excludes the original recordings gameover.zik and tambour.zik.
Supply your authorized copies through `-DPSP_MUSIC_ORIGINALS=/path/to/original-music`.
Their upstream locations are `vc-projects/Blip_n_Blop_3/data/gameover.zik` and
`vc-projects/Blip_n_Blop_3/data/tambour.zik` at original-source revision
`68a3e6e3f85f2f7bb52314ad8f92821d079a5f97`. Configuration verifies their hashes.

| Input | SHA-256 |
|---|---|
| gameover.zik | 68366f6959066575ccf4e5183470398b31c76c7737c63fdc5bbd251fd903eb26 |
| tambour.zik | e39490783aba8031793ccb249911bc92b070ab6fd8d4e3f670bbc1ddb18ec6a2 |

The encoder uses these identical original bytes for two tracks and the existing Ogg inputs
for the remaining soundtrack. The asset formats and conversion settings are unchanged.
