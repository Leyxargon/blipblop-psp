"""Prepare PSP screen images and install native replacements in the staging tree."""
from pathlib import Path
import struct
import sys
import zlib

from pack_decor import bind_decoder
from pack_dork import frame_pixels, frame_sources
from resize_graphics import resize_rgba


BANKS = ("intro.gfx", "inter.gfx", "end.gfx", "theend.gfx")


def replacement_path(source):
    return source.with_stem(source.stem + "_new")


def stage_replacements(gfx):
    count = 0
    for bank in BANKS:
        for replacement in sorted((gfx / bank).glob("*_new.png")):
            original = replacement.with_stem(replacement.stem.removesuffix("_new"))
            if original.is_file():
                replacement.replace(original)
                count += 1
    print(f"Installed {count} native PSP screen PNGs")


def pack(gfx, output):
    decode = bind_decoder()
    if decode is None:
        raise RuntimeError("Host libpng 1.6 is required for the PSP screen assets.")
    output.mkdir(parents=True, exist_ok=True)
    count = 0
    for bank in BANKS:
        dest = output / (bank + ".bbf")
        temp = dest.with_suffix(".tmp")
        with temp.open("wb") as stream:
            stream.write(b"BBM4")
            for source in frame_sources(gfx, bank, decode):
                path, x, y, w, h, op = source
                replacement = replacement_path(gfx / path)
                if replacement.is_file():
                    width, height, pixels = decode(replacement)
                    if (width, height) != (480, 272) or (x, y, w, h, op) != (0, 0, 640, 480, ""):
                        raise ValueError(f"{replacement}: expected a native replacement for a 640x480 screen")
                    raw = pixels.raw
                else:
                    width, height, raw = frame_pixels(decode(gfx / path), source)
                    raw = resize_rgba(raw, width, height)
                write_frame(stream, raw, f"assets/gfx/{path}:{x}:{y}:{w}:{h}:{op}")
                count += 1
        temp.replace(dest)
    if (gfx / "inter.gfx/controls_guide.png").is_file():
        pack_guide(gfx, output, "controls_guide", "inter.gfx/controls_guide.png")
    print(f"Prepared {count} PSP intro, interface and ending frames")


def write_frame(stream, raw, identity):
    opaque = raw[3::4].count(255) == len(raw) // 4
    blob = zlib.compress(raw, 1)
    stream.write(struct.pack("<III", zlib.crc32(identity.encode()), len(blob), opaque))
    stream.write(blob)


def pack_guide(gfx, output, name, path):
    decode = bind_decoder()
    width, height, pixels = decode(gfx / path)
    raw = pixels.raw
    if (width, height) != (480, 272) or raw[3::4].count(255) != width * height:
        raise ValueError(f"{path}: expected an opaque 480x272 image")
    temp = output / f"{name}.tmp"
    with temp.open("wb") as stream:
        stream.write(b"BBM4")
        write_frame(stream, raw, f"assets/gfx/{path}:0:0:480:272:")
    temp.replace(output / f"{name}.bbf")


if __name__ == "__main__":
    if sys.argv[1] == "--stage":
        stage_replacements(Path(sys.argv[2]))
    else:
        pack(*map(Path, sys.argv[1:]))
