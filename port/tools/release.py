#!/usr/bin/env python3
"""Publish a successfully staged PSP build in its own version directory."""

import argparse
import ctypes
import errno
import re
import struct
import sys
from pathlib import Path

GAME = Path(__file__).resolve().parents[1] / "build/PSP/GAME"
PACKAGE = re.compile(r"BLIPBLOP_(0\.(\d{2})(?:\.[1-9]\d*)?|1\.00|1\.1)")
STANDALONE_APP_VER = {"1.00": "1.00", "1.1": "1.10"}


def next_version():
    # Patch releases share their minor release slot.
    versions = [45]
    if GAME.exists():
        versions.extend(int(match[2]) for path in GAME.iterdir() if (match := PACKAGE.fullmatch(path.name)) and match[2])
    minor = max(versions) + 1
    if minor > 99:
        raise ValueError("No version remains in the 0.xx series.")
    return f"0.{minor:02d}"


def app_version(pbp):
    with pbp.open("rb") as file:
        magic, _, sfo_start, sfo_end = struct.unpack("<4s3I", file.read(16))
        if magic != b"\0PBP" or sfo_start != 40 or not 20 <= sfo_end - sfo_start <= 4096:
            raise ValueError(f"Invalid EBOOT.PBP: {pbp}")
        file.seek(sfo_start)
        data = file.read(sfo_end - sfo_start)
    magic, _, keys, values, count = struct.unpack_from("<4s4I", data)
    if magic != b"\0PSF":
        raise ValueError(f"Invalid PARAM.SFO: {pbp}")
    for i in range(count):
        name, kind, size, _, start = struct.unpack_from("<HHIII", data, 20 + 16 * i)
        if data[keys + name:keys + name + 8] == b"APP_VER\0" and kind == 0x0204:
            return data[values + start:values + start + size].rstrip(b"\0").decode()
    raise ValueError(f"APP_VER missing from {pbp}")


def publish(stage):
    stage = stage.resolve()
    name = PACKAGE.fullmatch(stage.name)
    if not name or stage.is_relative_to(GAME):
        raise ValueError("Expected a staged BLIPBLOP version directory outside PSP/GAME.")
    eboot = stage / "EBOOT.PBP"
    if app_version(eboot) != STANDALONE_APP_VER.get(name[1], name[1]):
        raise ValueError(f"EBOOT version does not match {stage}")
    if name[1] in STANDALONE_APP_VER:
        if set(stage.iterdir()) != {eboot}:
            raise ValueError(f"{name[1]} must consist of a standalone EBOOT.PBP.")
        with eboot.open("rb") as package:
            package.seek(36)
            offset, = struct.unpack("<I", package.read(4))
            package.seek(offset)
            if package.read(4) != b"BBAR":
                raise ValueError("Standalone DATA.PSAR is missing.")
    elif not (stage / "assets/uk.dat.json").is_file():
        raise ValueError(f"EBOOT version or runtime assets do not match {stage}")
    GAME.mkdir(parents=True, exist_ok=True)
    destination = GAME / stage.name
    # Linux RENAME_NOREPLACE also protects an empty existing version directory.
    rename = ctypes.CDLL(None, use_errno=True).renameat2
    rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    if rename(-100, bytes(stage), -100, bytes(destination), 1):
        error = ctypes.get_errno()
        if error == errno.EEXIST:
            raise ValueError(f"{destination} already exists. Keep the existing distribution and choose a new version.")
        raise OSError(error, f"Cannot publish {destination}")
    print(destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("next")
    commands.add_parser("publish").add_argument("stage", type=Path)
    args = parser.parse_args()
    if args.command == "next":
        print(next_version())
    else:
        publish(args.stage)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, struct.error) as error:
        sys.exit(str(error))
