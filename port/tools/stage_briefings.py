"""Replace briefing art and its frame geometry in the staged PSP assets."""

import json
from pathlib import Path
import struct
import sys


WIDTH, HEIGHT = 480, 257


def main(assets):
    campaign = json.loads((assets / "bb.lst.json").read_bytes())
    banks = {assets / item["path"] for item in campaign["items"] if item["type"] == "BRIEFING"}
    banks.update(path.parent for path in (assets / "gfx").glob("brief*.gfx/briefing_new.png"))
    for bank in sorted(banks):
        replacement = bank / "briefing_new.png"
        image = replacement.read_bytes()
        ihdr = b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR"
        if len(image) < 24 or not image.startswith(ihdr) or struct.unpack_from(">II", image, 16) != (WIDTH, HEIGHT):
            raise ValueError(f"{replacement}: expected a {WIDTH}x{HEIGHT} PNG")

        manifest = bank.with_suffix(".gfx.json")
        data = json.loads(manifest.read_bytes())
        sheet = next(sheet for sheet in data["sheets"] if sheet["name"] == "briefing")
        if sheet["path"] != f"{bank.name}/briefing.png" or len(sheet["frames"]) != 1:
            raise ValueError(f"{manifest}: expected one briefing frame")

        sheet["frames"][0].update(x=0, y=0, w=WIDTH, h=HEIGHT, xSpot=0, ySpot=0)
        (bank / "briefing.png").write_bytes(image)
        manifest.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
        replacement.unlink()

    print(f"Prepared {len(banks)} native PSP briefings at {WIDTH}x{HEIGHT}")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
