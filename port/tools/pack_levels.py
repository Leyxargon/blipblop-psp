"""Move PSP level collision tables out of the runtime JSON parser."""

import base64
import json
from pathlib import Path
import struct
import sys


def pack(source, destination):
    collision_dir = destination / "psp-cache" / "terrain"
    collision_dir.mkdir(parents=True, exist_ok=True)
    levels = sorted((source / "lvl").glob("*.lvl.json"))
    for path in levels:
        data = json.loads(path.read_bytes())
        width = len(data["num_decor"]) * 640
        tables = (
            ("y_plat", 8 * width * 4),
            ("murs_opaques", 60 * (width // 8)),
            ("murs_sanglants", 60 * (width // 8)),
        )
        with (collision_dir / (path.stem + ".bin")).open("wb") as output:
            output.write(struct.pack("<4sI", b"BBT1", width))
            for key, size in tables:
                raw = base64.b64decode(data.pop(key), validate=True)
                if len(raw) != size:
                    raise ValueError(f"{path}: expected {size} bytes in {key}, got {len(raw)}")
                output.write(raw)
        (destination / "lvl" / path.name).write_text(
            json.dumps(data, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    print(f"Prepared {len(levels)} PSP collision tables")


if __name__ == "__main__":
    pack(*map(Path, sys.argv[1:]))
