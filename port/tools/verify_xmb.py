#!/usr/bin/env python3
"""Verify the source PNGs and their slots in a PSP EBOOT.PBP."""

import argparse
import struct
from pathlib import Path

from pack_decor import bind_decoder


PBP_HEADER = struct.Struct("<4sI8I")
PNG_IHDR = b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR"


def verify(pbp, icon, background):
    decode = bind_decoder()
    if decode is None:
        raise ValueError("Host libpng 1.6 is required to verify XMB images.")

    with pbp.open("rb") as package:
        signature, _, *offsets = PBP_HEADER.unpack(package.read(PBP_HEADER.size))
        if (signature != b"\0PBP" or offsets[0] != PBP_HEADER.size
                or offsets != sorted(offsets) or offsets[-1] > pbp.stat().st_size):
            raise ValueError(f"{pbp}: invalid PBP header.")

        assets = (("ICON0.PNG", icon, 1, (144, 80)), ("PIC1.PNG", background, 4, (480, 272)))
        for name, path, slot, expected in assets:
            image = path.read_bytes()
            if len(image) < 24 or not image.startswith(PNG_IHDR):
                raise ValueError(f"{path}: invalid PNG header.")
            width, height = struct.unpack_from(">II", image, 16)
            if (width, height) != expected:
                raise ValueError(f"{path}: {width}x{height}, expected {expected[0]}x{expected[1]}.")
            decode(path)

            package.seek(offsets[slot])
            if offsets[slot + 1] - offsets[slot] != len(image) or package.read(len(image)) != image:
                raise ValueError(f"{pbp}: {name} is missing or differs from {path}.")
            print(f"Verified {name} ({width}x{height}, {len(image)} bytes)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pbp", type=Path)
    parser.add_argument("icon", type=Path)
    parser.add_argument("background", type=Path)
    args = parser.parse_args()
    try:
        verify(args.pbp, args.icon, args.background)
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
