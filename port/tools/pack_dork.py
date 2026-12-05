"""Prepare independently decompressible level animation frames in manifest order."""
import json
from pathlib import Path
import struct
import sys
import zlib

from pack_decor import bind_decoder


def frame_sources(gfx, bank, decode):
    frames = {}
    for sheet in json.loads((gfx / (bank + ".json")).read_text())["sheets"]:
        seq = frames[sheet["name"]] = []
        for f in sheet["frames"]:
            if "from" in f:
                path, x, y, w, h, op = frames[f["from"]][f["frame"]]
                if f["op"] != "copy":
                    assert not op
                    op = f["op"]
            else:
                path = f.get("path", sheet.get("path"))
                width, height, _ = decode(gfx / path)
                x, y, w, h = (0, 0, width, height) if "path" in f else (f[k] for k in ("x", "y", "w", "h"))
                op = ""
            source = path, x, y, w, h, op
            seq.append(source)
            yield source


def frame_pixels(image, source):
    path, x, y, w, h, op = source
    width, height, pixels = image
    if min(x, y) < 0 or min(w, h) < 1 or x + w > width or y + h > height:
        raise ValueError(f"{path}: invalid frame rectangle")
    data = memoryview(pixels).cast("B").cast("I")
    rows = [data[i * width + x:i * width + x + w] for i in range(y, y + h)]
    if op in ("flip_v", "rot180"):
        rows.reverse()
    if op in ("", "flip_h", "flip_v", "rot180"):
        raw = b"".join((row[::-1] if op in ("flip_h", "rot180") else row).tobytes() for row in rows)
        return w, h, raw
    # The turned surface has h columns and w rows, matching SDL::deriveFrame.
    mapper = {
        "rot90ccw": lambda col, row: (w - 1 - row, col),
        "rot90cw": lambda col, row: (row, h - 1 - col),
        "transpose": lambda col, row: (row, col),
        "transverse": lambda col, row: (w - 1 - row, h - 1 - col),
    }[op]
    values = (rows[sy][sx] for row in range(w) for col in range(h)
              for sx, sy in [mapper(col, row)])
    return h, w, struct.pack(f"<{w*h}I", *values)


def pack(gfx, bank, out, decode):
    records = []
    for source in frame_sources(gfx, bank, decode):
        path, x, y, w, h, op = source
        _, _, raw = frame_pixels(decode(gfx / path), source)
        key = f"assets/gfx/{path}:{x}:{y}:{w}:{h}:{op}".encode()
        blob = zlib.compress(raw, 1)
        records.append(struct.pack("<II", zlib.crc32(key), len(blob)) + blob)
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_suffix(".tmp")
    tmp.write_bytes(b"BBF2" + b"".join(records))
    tmp.replace(out)


if __name__ == "__main__":
    gfx, out = map(Path, sys.argv[1:3])
    banks = sys.argv[3:] or ("dorkfonda.gfx", "pokeenn.gfx")
    decode = bind_decoder()
    if decode is None:
        print("No host libpng. Original level PNGs will be used.")
    else:
        for bank in banks:
            pack(gfx, bank, out / (bank + ".bbf"), decode)
