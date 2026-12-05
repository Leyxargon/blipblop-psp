#!/usr/bin/env python3
"""Build and verify the uncompressed indexed DATA.PSAR resource archive."""
import argparse
import hashlib
import shutil
import struct
from pathlib import Path

HEADER = struct.Struct("<4sIII")
ROW = struct.Struct("<III")
BUILD_ONLY = {"gamecontrollerdb.txt", "fr.dat.json"}


def inventory(root):
    entries = {}
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        relative = path.relative_to(root).as_posix()
        if relative in BUILD_ONLY or path.suffix == ".stamp":
            continue
        with path.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").digest()
        entries[f"assets/{relative}"] = path, path.stat().st_size, digest
    return dict(sorted(entries.items()))


def pack(root, output):
    entries = inventory(root)
    names = bytearray()
    for path in entries:
        names += path.encode("ascii") + b"\0"
    names_start = ROW.size * len(entries)
    size = names_start + len(names)
    position = HEADER.size + size
    assert 0 < len(entries) <= 4096 and size <= 512 * 1024
    records, unique = [], {}
    name_offset = names_start
    for name, (path, length, digest) in entries.items():
        key = length, digest
        if key not in unique:
            unique[key] = position, path
            position += length
        records.append((name_offset, unique[key][0], length))
        name_offset += len(name) + 1
    temp = output.with_suffix(".tmp")
    with temp.open("wb") as stream:
        stream.write(HEADER.pack(b"BBAR", 1, len(entries), size))
        stream.writelines(ROW.pack(*row) for row in records)
        stream.write(names)
        for offset, path in unique.values():
            assert stream.tell() == offset
            with path.open("rb") as source:
                shutil.copyfileobj(source, stream, length=65536)
    temp.replace(output)
    print(f"{len(entries)} entries, {len(unique)} unique byte ranges, {size} index bytes, {position} PSAR bytes")


def verify(root, pbp):
    expected = inventory(root)
    with pbp.open("rb") as stream:
        magic, _, *offsets = struct.unpack("<4sI8I", stream.read(40))
        end = pbp.stat().st_size
        assert magic == b"\0PBP" and offsets == sorted(offsets) and offsets[0] == 40
        psar = offsets[-1]
        assert offsets[-2] < psar < end
        stream.seek(psar)
        magic, version, count, size = HEADER.unpack(stream.read(HEADER.size))
        assert (magic, version, count) == (b"BBAR", 1, len(expected))
        assert count * ROW.size <= size <= 512 * 1024 and psar + HEADER.size + size <= end
        index = stream.read(size)
        next_name = count * ROW.size
        for row, (path, (_, length, digest)) in enumerate(expected.items()):
            start, offset, n = ROW.unpack_from(index, row * ROW.size)
            assert start == next_name and n == length
            assert HEADER.size + size <= offset <= end - psar and n <= end - psar - offset
            name = path.encode("ascii") + b"\0"
            assert index[start:start + len(name)] == name
            next_name += len(name)
            stream.seek(psar + offset)
            h = hashlib.sha256()
            remaining = n
            while remaining:
                data = stream.read(min(remaining, 65536))
                assert data
                remaining -= len(data)
                h.update(data)
            assert h.digest() == digest, path
            print(f"{digest.hex()} {n:9} {offset + psar:9} {path}")
        assert next_name == size


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=("pack", "verify"))
    parser.add_argument("assets", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    (pack if args.operation == "pack" else verify)(args.assets, args.output)
