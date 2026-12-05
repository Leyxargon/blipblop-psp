"""Generate the PSP gameplay sprite and glyph textures at 3/4 scale."""
import json
from pathlib import Path
import struct
import sys
import zlib

from pack_decor import bind_decoder
from pack_dork import frame_pixels, frame_sources
from resize_graphics import resize_rgba


GAME_BANKS = {"bb.gfx", "blip.gfx", "blop.gfx", "misc.gfx", "rpg_bb.gfx"}
GAME_FONTS = ("ammo1", "ammo2", "cool", "rpg", "scorei", "scoreo")


def gameplay_banks(assets):
    banks = set(GAME_BANKS)
    for level_path in sorted((assets / "lvl").glob("*.lvl.json")):
        level = json.loads(level_path.read_bytes())
        banks.update(filter(None, (level["gfx_niveau"], level["gfx_ennemis"], level["gfx_rpg"])))
    return banks


def write_pack(path, base, folder, frames, decode):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    count = 0
    with tmp.open("wb") as out:
        out.write(b"BBS2")
        for source in frames:
            png, x, y, w, h, op = source
            fw, fh, raw = frame_pixels(decode(folder / png), source)
            raw = resize_rgba(raw, fw, fh)
            count += 1
            key = f"assets/{base}/{png}:{x}:{y}:{w}:{h}:{op}".encode()
            data = zlib.compress(raw, 1)
            out.write(struct.pack("<III", zlib.crc32(key), len(data), 1))
            out.write(data)
    tmp.replace(path)
    return count


def main(assets, output):
    decode = bind_decoder()
    if decode is None:
        raise RuntimeError("Host libpng 1.6 is required for the PSP sprite textures.")
    gfx = assets / "gfx"
    banks = gameplay_banks(assets)
    scaled = 0
    for bank in sorted(banks):
        frames = frame_sources(gfx, bank, decode)
        scaled += write_pack(output / (bank + ".bbf"), "gfx", gfx, frames, decode)
    glyphs = 0
    for font in GAME_FONTS:
        lft = assets / "lft"
        data = json.loads((lft / (font + ".lft.json")).read_bytes())
        frames = ((data["path"], *(g[k] for k in ("x", "y", "w", "h")), "")
                  for _, g in sorted(data["glyphs"].items()))
        glyphs += write_pack(output / (font + ".lft.bbf"), "lft", lft, frames, decode)
    print(f"Prepared {scaled} gameplay frames in {len(banks)} banks, "
          f"{glyphs} glyphs in {len(GAME_FONTS)} fonts")


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
