"""Prepare native mixer PCM from the local WAV bank using host SDL2."""
import argparse
import ctypes as c
import ctypes.util
import json
from pathlib import Path
import struct
import sys
import wave


class AudioCVT(c.Structure):
    # Packed ABI from SDL_audio.h for the GNU-compatible host compiler.
    _pack_ = 1
    _fields_ = [("needed", c.c_int), ("src_format", c.c_uint16), ("dst_format", c.c_uint16),
                ("rate_incr", c.c_double), ("buf", c.c_void_p), ("len", c.c_int),
                ("len_cvt", c.c_int), ("len_mult", c.c_int), ("len_ratio", c.c_double),
                ("filters", c.c_void_p * 10), ("filter_index", c.c_int)]


def find_sdl(path):
    for candidate in (path,) if path else (c.util.find_library("SDL2-2.0"), c.util.find_library("SDL2")):
        if candidate:
            try:
                return c.CDLL(candidate)
            except OSError:
                if path:
                    raise
    return None


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--sdl2", default="")
    cli.add_argument("--layout", type=Path, required=True)
    args = cli.parse_args()
    sdl = find_sdl(args.sdl2)
    if not sdl:
        raise RuntimeError("Host SDL2 is required to prepare the PSP PCM banks.")
    sdl.SDL_GetError.restype = c.c_char_p
    sdl.SDL_SetHint.argtypes = [c.c_char_p, c.c_char_p]
    sdl.SDL_SetHint(b"SDL_CPU_FEATURE_MASK", b"-all")
    sdl.SDL_BuildAudioCVT.argtypes = [c.POINTER(AudioCVT), c.c_uint16, c.c_uint8, c.c_int,
                                     c.c_uint16, c.c_uint8, c.c_int]
    sdl.SDL_ConvertAudio.argtypes = [c.POINTER(AudioCVT)]

    converted_clips = {}
    for path in sorted(args.source.rglob("*.wav")):
        try:
            with wave.open(str(path), "rb") as source:
                if source.getsampwidth() != 2 or source.getcomptype() != "NONE":
                    continue
                pcm = source.readframes(source.getnframes())
                channels, rate = source.getnchannels(), source.getframerate()
        except (wave.Error, EOFError):
            continue
        if not pcm:
            continue
        cvt = AudioCVT()
        # AUDIO_S16LSB. The PSP mixer plays 44.1 kHz stereo.
        needed = sdl.SDL_BuildAudioCVT(c.byref(cvt), 0x8010, channels, rate, 0x8010, 2, 44100)
        if needed < 0:
            raise RuntimeError(f"{path}: {sdl.SDL_GetError().decode()}")
        if needed:
            converted = c.create_string_buffer(len(pcm) * cvt.len_mult)
            c.memmove(converted, pcm, len(pcm))
            cvt.buf = c.addressof(converted)
            cvt.len = len(pcm)
            if sdl.SDL_ConvertAudio(c.byref(cvt)) < 0:
                raise RuntimeError(f"{path}: {sdl.SDL_GetError().decode()}")
            pcm = converted.raw[:cvt.len_cvt]

        if not pcm or len(pcm) > 1024 * 1024:
            continue
        converted_clips[path.relative_to(args.source).as_posix()] = pcm

    args.output.mkdir(parents=True, exist_ok=True)
    capacities = {}
    for manifest in sorted(args.source.glob("*.sfx.json")):
        items = json.loads(manifest.read_text())["items"]
        if not items or len(items) > 256:
            raise ValueError(f"{manifest}: invalid PCM clip count")
        payload = bytearray()
        offsets = {}
        table = bytearray()
        for name in items:
            pcm = converted_clips[name]
            if len(pcm) % 4:
                raise ValueError(f"{name}: incomplete stereo frame")
            mono = pcm[::4] == pcm[2::4] and pcm[1::4] == pcm[3::4]
            if mono:
                single = bytearray(len(pcm) // 2)
                single[::2], single[1::2] = pcm[::4], pcm[1::4]
                pcm = bytes(single)
            channels = 1 if mono else 2
            key = (channels, pcm)
            if key not in offsets:
                offsets[key] = len(payload)
                payload.extend(pcm)
            table.extend(struct.pack("<III", offsets[key], len(pcm) // (2 * channels), channels))
        if len(payload) > 4 * 1024 * 1024:
            raise ValueError(f"{manifest}: bank exceeds PSP bounds")
        capacities[manifest.name.removesuffix(".json")] = len(payload)
        dest = args.output / (manifest.name.removesuffix(".json") + ".pcm")
        temp = dest.with_suffix(".tmp")
        with temp.open("wb") as out:
            out.write(struct.pack("<4sI", b"BBP3", len(items)))
            out.write(table)
            out.write(payload)
        temp.replace(dest)

    # Match the two campaign-wide banks loaded by Game::loadGame.
    shared = [capacities[name] for name in ("bb.sfx", "misc.sfx")]
    largest_level = max(size for name, size in capacities.items() if name not in ("bb.sfx", "misc.sfx"))
    bounds = [(size + 63) & ~63 for size in (*shared, largest_level)]
    args.layout.parent.mkdir(parents=True, exist_ok=True)
    args.layout.write_text("#pragma once\n"
                           "inline constexpr unsigned pcmCapacity[] = {" +
                           ", ".join(map(str, bounds)) + "};\n")
    print(f"Prepared {len(capacities)} indexed PCM banks, {sum(bounds)} bytes of reserved PCM")


if __name__ == "__main__":
    if sys.byteorder != "little":
        sys.exit("The PSP PCM packer requires a little-endian host.")
    main()
