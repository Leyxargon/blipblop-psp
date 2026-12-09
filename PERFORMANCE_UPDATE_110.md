# PSP 1.1 performance update

Release status: stable following the project owner’s physical PSP test, which confirmed the 30 FPS gameplay target. The original measurements below describe the candidate verification and do not quantify the separate hardware gains.

Baseline source `943346f7b8c62d2a35b2d52f1fbc6740e1ef6abb` from the consolidated public repository. The hardware-tested 1.00 EBOOT remains the fallback. The diagnostic startup branch is independent.

## A. Compiler comparison

Both builds use the same source, PSPDEV GCC 15.2.0, prebuilt PSP archives and host SDL2 runtime. The 174 effective compile commands match after normalizing build directories and the final optimization flag. CMake supplies `-O3 -DNDEBUG` first. The target's last flag selects `-Os` or `-O2` for C and C++. Both preserve the original FP32 patches, floating-point warnings, section splitting, linker garbage collection and Allegrex EABI with hardware single precision. No fast-math or ABI changes.

| Bytes | A, -Os + Ogg | B, -O2 + Ogg | Difference |
| --- | ---: | ---: | ---: |
| ELF | 8,156,632 | 8,424,824 | +268,192 |
| DATA.PSP | 5,043,174 | 5,372,862 | +329,688 |
| .text | 3,664,256 | 3,943,812 | +279,556 |
| .data | 42,208 | 42,208 | 0 |
| .bss | 2,210,504 | 2,210,504 | 0 |
| EBOOT | 118,203,582 | 118,533,270 | +329,688 |

A reproduces the original EBOOT byte for byte. B has the same SFO and all 1,143 resources unchanged. Both passed an isolated PPSSPP test with an existing profile, language switching, guide pixel comparisons, briefing, gameplay and pause/resume. These tests establish functional coverage. Allegrex performance and cache pressure require hardware measurements.

`-O2` is the candidate. A small-data assembly probe showed that `-G0` changes the emitted addressing, so it remains outside this comparison. LTO tools are installed, but testing the full link and imports requires a separate study. `-O3` on individual files needs evidence of a hot path on hardware. Neither option was enabled. Set `PSP_RELEASE_OPTIMIZATION=Os` to restore the earlier compiler setting.

## B. Media Engine audio

1.00 decodes Vorbis in SDL_mixer and uses up to 1,152 KiB for 96 KiB compressed pages. That ceiling is not a measurement of current or peak usage. The 1.1 music bank keeps the same cues. A dedicated thread uses the firmware AV codec and MP3 modules, `sceMp3InitResource`, reserve/init, bounded refill, decode, reset and release. It owns one handle at a time. The game sends track and stop requests through a generation counter and semaphore. The SDL music hook consumes queued PCM before the existing SFX postmix. This retains independent gain and pause attenuation on the same hardware output channel, with no second SDL mixer or effect bank.

The fixed storage counted for the new backend is 78,880 bytes (16,384 compressed work area, 9,216 decoder output, 36,896 PCM queue and 16,384 requested thread stack). This excludes firmware reservations, kernel overhead and standard file buffering. The candidate's `.bss` grows by 62,464 bytes versus B. PSP peak usage was not measured.

The BBAR index and format stay unchanged. All 16 bank references map to MP3. Two original 128 kb/s MPEG streams are reused without re-encoding. Fourteen tracks use FFmpeg 8.1.3 and libmp3lame at 192 kb/s, 44.1 kHz stereo. The historic standalone Snuf MP3 has an incomplete last frame (407 of 418 bytes). It would lose 704 samples from the 1.00 PCM window if truncated to the last complete frame, so the new Snuf track comes from the complete baseline Ogg. The two 22.05 kHz sources are resampled at the same duration. The conversion retains the sample window and carries the measured LAME skip count separately from the tag-free MPEG stream. Transcoding is lossy; physical listening tests remain important.

The independent port's specified commit was inaccessible over Git and the web reader. Its comparison figures remain user-reported. The implementation uses the installed PSPSDK interfaces and the official sample, with no imported code from that port. [API](https://pspdev.github.io/pspsdk/pspmp3_8h.html) · [SDK example](https://github.com/pspdev/pspsdk/blob/master/src/samples/mp3/main.c)

## D. Verification

D (`-O2` + MP3) compiled and passed the XMB and 1,143-resource checks. Fourteen zero-byte intermediate objects from the interrupted build were regenerated during recovery. The Italian first-launch PPSSPP test reached gameplay and resumed from pause, with the expected Controls Guide pixels. In the English existing-profile test, recorded menu audio had RMS values of 6001.8 before muting, 0.0 at zero volume and 3181.8 after raising the setting. The isolated test folders required only the EBOOT and produced no game logs. The C (`-Os` + MP3) build passed the same first-launch/gameplay test. A manual LOAD restored the earlier volume in D and left the pre-existing PROFILE.DAT intact.

A 150-second PPSSPP recording reached the first reset of the embedded menu theme. Four recurring waveform windows matched 0.993–0.998 in correlation and within two samples of the expected 6,232,000-sample period. The first waveform probe sampled pre-music silence and was corrected using the recording already collected. These tests establish repeat playback and phase in the emulator. Analog output, hardware gaplessness, frame budgets and power consumption remain unmeasured.

The final PBP has APP_VER=1.10. All other SFO fields, XMB artwork and 1,127 non-music entries match 1.00 byte for byte. It contains all twelve levels and both languages, with embedded copies of the 16 MP3 tracks and no duplicate Ogg music. No extraction was observed in the isolated runs. The 1.00 EBOOT still hashes to `9e106f672bec830afd82aa0d35bac690e2dbfeb5814551059db4dbabfdfd5d59`.

Full-campaign gameplay, SFX saturation, stress I/O and decoder errors, actual HOME exit and resource recovery, and hardware comparison at Dork remain to be tested. No Allegrex timing or PSP peak-RAM result is claimed.

## C. Quantitative comparison

| Bytes | A: Os + Ogg | B: O2 + Ogg | C: Os + MP3 | D: O2 + MP3 |
| --- | ---: | ---: | ---: | ---: |
| EBOOT | 118,203,582 | 118,533,270 | 136,620,923 | 136,948,451 |
| DATA.PSP | 5,043,174 | 5,372,862 | 5,039,158 | 5,366,686 |
| DATA.PSAR | 113,069,301 | 113,069,301 | 131,490,658 | 131,490,658 |
| Music files | 16,686,371 | 16,686,371 | 35,107,728 | 35,107,728 |
| ELF | 8,156,632 | 8,424,824 | 8,151,320 | 8,418,228 |
| .text | 3,664,256 | 3,943,812 | 3,660,916 | 3,938,056 |
| .data | 42,208 | 42,208 | 42,208 | 42,208 |
| .bss | 2,210,504 | 2,210,504 | 2,272,968 | 2,272,968 |

D adds 18,744,869 EBOOT bytes over A. The soundtrack accounts for 18,421,357 bytes of the increase. Both MP3 builds share identical BBAR resource bytes. The 173 effective compilation commands differ only in the final optimization flag between C and D.

| Runtime metric | 1.00 | 1.1 |
| --- | --- | --- |
| Music storage under application control | 1,179,648-byte Ogg paging ceiling, excluding decoder | 78,880 bytes fixed, excluding firmware and file overhead |
| Peak/free RAM and largest block | N/A for this comparison | N/A |
| Allegrex decode CPU and per-frame work | N/A for this comparison | N/A |
| VBlank slack, P95/P99, late frames and underruns | N/A for this comparison | N/A |

Using the native decode path removes Vorbis decoding from the mix callback. The effect on frame-time margins, cache pressure and Dork's busiest scenes requires paired PSP-1000 data. Emulator recordings establish playback behavior only.

## E. Distribution and rollback

Local installation artifact `port/build/PSP/GAME/BLIPBLOP_1.1/EBOOT.PBP`, relative to the parent workspace. This directory contains just the EBOOT. Size **136,948,451 bytes**, SHA-256 `6cc3ca940ebda15ecce3dec0de68441bb79092bcbaee5e8e8502d49c1a5b759a`. It was generated by the official PSPSDK packer and published locally through the checked release tool.

Source lives on `performance/1.1` in the separate checkout. Checkpoints `f80cd5d` for the compiler comparison and `28ccc85` for the MP3 backend keep the changes independently recoverable. To build with software Ogg, set `PSP_MEDIA_ENGINE=OFF` in a fresh staging directory. To restore the smaller-code compiler setting, set `PSP_RELEASE_OPTIMIZATION=Os`. For immediate rollback, launch the hardware-tested 1.00 in its original directory. Keep the existing PSP Savedata. Evidence and the asset manifests are in `reports/verification-1.1/` in this checkout.

## Hardware checklist

- Install the candidate alongside 1.00. Boot with a copy of an existing profile and check that language, SFX and music volumes persist. Test SAVE, LOAD and HOME exit.
- Listen to the intro, menu and theme loop. Check music at zero and after restoring it. Verify simultaneous music and effects, pause attenuation and resume. Listen to cue switches during a level transition, after Game Over and during the ending and credits.
- Compare the same stretches of Dork and another busy level with the 1.00. Assess audio dropout, pacing and available margin under effects load while gameplay stays capped at 30 FPS.
- Keep the 1.00 EBOOT available for rollback. The candidate uses the same profile format.
