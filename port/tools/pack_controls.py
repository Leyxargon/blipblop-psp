"""Rasterize monochrome PSP glyphs and pack native RGBA frames as BBS2."""
import json
from pathlib import Path
import struct
import sys
import zlib


LETTERS = {
    "A": ("010", "101", "111", "101", "101"),
    "C": ("111", "100", "100", "100", "111"),
    "E": ("111", "100", "110", "100", "111"),
    "L": ("100", "100", "100", "100", "111"),
    "R": ("110", "101", "110", "101", "101"),
    "S": ("111", "100", "111", "001", "111"),
    "T": ("111", "010", "010", "010", "010"),
}


def rounded_box(x, y, w, h, radius):
    dx = max(radius - x, x - (w - radius), 0)
    dy = max(radius - y, y - (h - radius), 0)
    return dx * dx + dy * dy <= radius * radius


def front_mark(name, x, y):
    x, y = abs(x - 6), abs(y - 6)
    if name == "cross":
        return max(x, y) < 3 and abs(x - y) < .70
    if name == "circle":
        return 2.05 ** 2 <= x*x + y*y <= 3.2 ** 2
    if name == "square":
        return 1.9 <= max(x, y) <= 3.0
    # Triangle uses signed height measured from the lower edge.
    return False


def ink(name, x, y, w, h):
    if name == "triangle":
        t = y - 2.5
        return 0 <= t <= 6.4 and abs(x - 6) <= t * .55 and (t >= 5.25 or abs(x - 6) >= t * .55 - 1.22)
    if name in ("cross", "circle", "square"):
        return front_mark(name, x, y)
    if name == "dpad":
        return (4.6 <= x <= 7.4 and 2.65 <= y <= 9.35) or (2.65 <= x <= 9.35 and 4.6 <= y <= 7.4)
    if name == "analog":
        d2 = (x - 6)**2 + (y - 6)**2
        return 2.4**2 <= d2 <= 3.4**2 or d2 <= .8**2
    label = name.upper()
    lx, ly = int(x - (w - (4 * len(label) - 1)) / 2), int(y - (h - 5) / 2)
    return (x >= (w - (4 * len(label) - 1)) / 2 and y >= (h - 5) / 2
            and 0 <= lx < 4 * len(label) and lx % 4 < 3 and 0 <= ly < 5
            and LETTERS[label[lx // 4]][ly][lx % 4] == "1")


def rasterize(name, w, h):
    raw = bytearray()
    for py in range(h):
        for px in range(w):
            covered = white = 0
            for row in range(8):
                for col in range(8):
                    x, y = px + (col + .5) / 8, py + (row + .5) / 8
                    if not rounded_box(x, y, w, h, h/2 if w == h else 4):
                        continue
                    covered += 1
                    # White rim defines the otherwise black button on dark artwork.
                    rim = not rounded_box(x-.7, y-.7, w-1.4, h-1.4, h/2-.7 if w == h else 3.3)
                    white += rim or ink(name, x, y, w, h)
            gray = (255*white + covered//2)//covered if covered else 0
            raw.extend((gray, gray, gray, (255*covered+32)//64))
    return raw


def write_png(path, w, h, pixels):
    def chunk(kind, value):
        return struct.pack(">I", len(value)) + kind + value + struct.pack(">I", zlib.crc32(kind + value))

    rows = b"".join(b"\0" + pixels[i:i+4*w] for i in range(0, len(pixels), 4*w))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", w,h,8,6,0,0,0))
                     + chunk(b"IDAT", zlib.compress(rows,9)) + chunk(b"IEND", b""))


def main(assets):
    bank = "psp_controls.gfx"
    folder = assets / "gfx" / bank
    folder.mkdir(parents=True, exist_ok=True)
    packed = assets / "psp-cache" / "sprites" / f"{bank}.bbf"
    packed.parent.mkdir(parents=True, exist_ok=True)
    frames = []
    with packed.open("wb") as out:
        out.write(b"BBS2")
        for name in ("cross", "circle", "square", "triangle", "l", "r", "start", "select", "dpad", "analog"):
            w, h = {"start": (25, 10), "select": (29, 10), "l": (14, 10), "r": (14, 10)}.get(name,(12,12))
            png = f"{bank}/{name}.png"
            raw = rasterize(name, w, h)
            write_png(assets / "gfx" / png, w, h, raw)
            blob = zlib.compress(raw, 1)
            key = f"assets/gfx/{png}:0:0:{w}:{h}:".encode()
            out.write(struct.pack("<III", zlib.crc32(key), len(blob), 0) + blob)
            frames.append({"name": name, "frames": [{"path":png,"xSpot":0,"ySpot":0}]})
        # One strip, four 5×9 frames. Selected ticks use the menu's red highlight.
        w, h = 5, 9
        path = f"{bank}/volume_ticks.png"
        colors = ((70, 70, 70), (228, 228, 228), (112, 52, 52), (246, 85, 85))
        strip = bytearray()
        ticks = []
        for i, color in enumerate(colors):
            x = i * w
            pixels = bytes((*color, 255)) * (w * h)
            blob = zlib.compress(pixels, 1)
            key = f"assets/gfx/{path}:{x}:0:{w}:{h}:".encode()
            out.write(struct.pack("<III", zlib.crc32(key), len(blob), 0) + blob)
            ticks.append({"x":x,"y":0,"w":w,"h":h,"xSpot":0,"ySpot":0})
            strip.extend(bytes((*color, 255)) * w)
        write_png(assets / "gfx" / path, w * len(colors), h, strip * h)
        frames.append({"name":"volume_ticks","path":path,"frames":ticks})
    (assets / "gfx" / f"{bank}.json").write_text(json.dumps({"sheets":frames}, indent=2) + "\n")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
