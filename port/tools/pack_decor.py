"""Filter the scrolling backgrounds at 3/4 scale and pack independent strips."""
import argparse
import ctypes
import ctypes.util
from functools import lru_cache
import json
from pathlib import Path
import struct
import zlib

from resize_graphics import resize_rgba, scale_size


TILE_WIDTH = 24
PNG_FORMAT_RGBA = 0x03


class PngImage(ctypes.Structure):
    # Public libpng 1.6 simplified API, png_image.
    _fields_ = [("opaque", ctypes.c_void_p)] + [
        (field, ctypes.c_uint32) for field in (
            "version", "width", "height", "format", "flags", "colormap_entries", "warning_or_error"
        )
    ] + [("message", ctypes.c_char * 64)]


def bind_decoder():
    name = ctypes.util.find_library("png16")
    if not name:
        return None
    try:
        library = ctypes.CDLL(name)
        begin = library.png_image_begin_read_from_file
        finish = library.png_image_finish_read
        free = library.png_image_free
    except (OSError, AttributeError):
        return None
    begin.argtypes = [ctypes.POINTER(PngImage), ctypes.c_char_p]
    begin.restype = ctypes.c_int
    finish.argtypes = [ctypes.POINTER(PngImage), ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p]
    finish.restype = ctypes.c_int
    free.argtypes = [ctypes.POINTER(PngImage)]
    free.restype = None

    @lru_cache(maxsize=1)
    def decode(path):
        pic = PngImage()
        pic.version = 1
        try:
            if not begin(ctypes.byref(pic), bytes(path)):
                raise ValueError(f"{path}: {pic.message.decode(errors='replace')}")
            pic.format = PNG_FORMAT_RGBA
            pixels = ctypes.create_string_buffer(pic.width * pic.height * 4)
            if not finish(ctypes.byref(pic), None, pixels, 0, None):
                raise ValueError(f"{path}: {pic.message.decode(errors='replace')}")
            return pic.width, pic.height, pixels
        finally:
            free(ctypes.byref(pic))

    return decode


def pack_frame(path, image, region):
    width, height, pixels = image
    x, y, w, h = region
    if min(x, y) < 0 or w <= 0 or h <= 0 or x + w > width or y + h > height:
        raise ValueError(f"{path}: invalid crop {region}")
    if w not in (640, 641) or h != 480:
        raise ValueError(f"{path}: unexpected scrolling background size {w}x{h}")
    # Scrolling advances 640 logical columns. Exclude the original one-pixel margin.
    w = 640
    view = memoryview(pixels).cast("B")
    frame = b"".join(view[(row * width + x) * 4:(row * width + x + w) * 4]
                     for row in range(y, y + h))
    view = resize_rgba(frame, w, h)
    w, h = scale_size(w), scale_size(h)
    pitch = w * 4
    tiles = []
    for left in range(0, w, TILE_WIDTH):
        n = min(TILE_WIDTH, w - left) * 4
        start = left * 4
        raw = b"".join(view[start + row * pitch:start + row * pitch + n] for row in range(h))
        tiles.append(zlib.compress(raw, level=1))

    offset = 4 + 4 * (len(tiles) + 1)
    offsets = [offset]
    for tile in tiles:
        offsets.append(offsets[-1] + len(tile))
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(".tmp")
    with temp.open("wb") as out:
        out.write(b"BBD3")
        out.write(struct.pack(f"<{len(offsets)}I", *offsets))
        out.writelines(tiles)
    temp.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("gfx", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    decode = bind_decoder()
    if not decode:
        print("PSP decor cache skipped: host libpng 1.6 unavailable. The EBOOT falls back to PNG.")
        return

    count = 0
    for manifest in sorted(args.gfx.glob("*.gfx.json")):
        sheets = json.loads(manifest.read_text())["sheets"]
        if len(sheets) != 1 or sheets[0]["name"] != "screens":
            continue
        sheet = sheets[0]
        for frame in sheet["frames"]:
            explicit = frame.get("path")
            relative = Path(explicit if explicit else sheet["path"])
            image = decode(args.gfx / relative)
            region = (0, 0, image[0], image[1]) if explicit else tuple(frame[k] for k in ("x", "y", "w", "h"))
            suffix = "." + "-".join(map(str, region)) + ".bgd"
            pack_frame(args.out / relative.with_suffix(suffix), image, region)
            count += 1
    print(f"Prepared {count} PSP backgrounds at 480x360")


if __name__ == "__main__":
    main()
