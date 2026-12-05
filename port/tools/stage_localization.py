"""Validate approved localization inputs and stage only the language-specific frames."""

from functools import lru_cache
import hashlib
import json
from pathlib import Path
import shutil
import sys

from pack_decor import bind_decoder
from pack_dork import frame_pixels, frame_sources
from pack_gameplay_ui import pack_go_arrow
from pack_menu import write_frame, pack_guide
from resize_graphics import resize_rgba

MENU_BANKS = ("intro.gfx", "inter.gfx", "theend.gfx")


def manifest(package):
    return json.loads((package / "asset_manifest.json").read_bytes())


def hotspots(package):
    result = {}
    for image in manifest(package):
        if "hotspot" not in image:
            continue
        x, y = image["hotspot"]
        if (image["lang"] != "it" or Path(image["logical"]).parent.as_posix() != "gfx/intro.gfx"
                or not isinstance(x, int) or not isinstance(y, int)):
            raise ValueError(f"Invalid localized hotspot: {image['path']}")
        result[image["logical"]] = (x, y)
    return result


def entries(package):
    images = {}
    for image in manifest(package):
        lang, logical = image["lang"], image["logical"]
        path = package / image["path"]
        if path != package / "assets" / lang / logical or (lang, logical) in images:
            raise ValueError(f"Invalid or duplicate localization entry: {path}")
        if hashlib.sha256(path.read_bytes()).hexdigest() != image["sha256"]:
            raise ValueError(f"Localization checksum mismatch: {path}")
        images[lang, logical] = (path, image["width"], image["height"])
    if len(images) != 29:
        raise ValueError("Expected 29 approved localization images")
    return images


def runtime_path(logical):
    return logical.removeprefix("gfx/").replace("the_end_new.png", "the_end.png")


def header(package, output):
    catalog = json.loads((package / "ui_strings.json").read_bytes())
    if len(catalog) != 49 or any(set(pair) != {"en", "it"} for pair in catalog.values()):
        raise ValueError("Expected 49 bilingual entries")
    if any(not value.isascii() for pair in catalog.values() for value in pair.values()):
        raise ValueError("UI text must be ASCII")
    keys = ",\n    ".join(key.replace(".", "_") for key in catalog)
    strings = "\n".join("    {" + ", ".join(json.dumps(pair[lang]) for lang in ("en", "it")) + "},"
                        for pair in catalog.values())
    paths = "\n".join(f'    "assets/gfx/{runtime_path(path)}",'
                      for lang, path in entries(package)
                      if lang == "it" and not path.endswith(("go_arrow.png", "controls_guide.png")))
    offsets = hotspots(package)
    geometry = "\n".join(f'    {{"assets/gfx/it/{runtime_path(path)}", {x}, {y}}},'
                         for path, (x, y) in offsets.items())
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(
        "#pragma once\n#include <array>\n#include <string_view>\n\nnamespace PspLocale {\n"
        f"enum class Key {{\n    {keys}\n}};\n"
        f"inline constexpr const char* strings[][2] = {{\n{strings}\n}};\n"
        f"inline constexpr std::string_view localizedFrames[] = {{\n{paths}\n}};\n"
        "struct LocalizedGeometry { std::string_view path; int xSpot; int ySpot; };\n"
        f"inline constexpr std::array<LocalizedGeometry, {len(offsets)}> localizedGeometry{{{{\n{geometry}\n}}}};\n"
        "}\n", encoding="ascii")


def stage(package, assets, source):
    decoder = bind_decoder()
    if decoder is None:
        raise RuntimeError("Host libpng 1.6 is required")
    decode = lru_cache(maxsize=8)(decoder)
    images = entries(package)
    offsets = hotspots(package)
    gfx = assets / "gfx"
    menu = assets / "psp-cache/menu"
    remaining = set(images)
    substitutions = {}
    for (lang, logical), (path, width, height) in images.items():
        w, h, rgba = decode(path)
        if (w, h) != (width, height) or len(rgba.raw) != w * h * 4:
            raise ValueError(f"Localization geometry mismatch: {path}")
        if logical.endswith("go_arrow.png"):
            pack_go_arrow(source, assets, assets / "psp-cache/sprites", decode,
                          arrow_image=path, bank="native_go_it.gfx")
            remaining.remove((lang, logical))
            continue
        name = runtime_path(logical)
        dest = gfx / ("it" if lang == "it" else "") / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
        if logical.endswith("controls_guide.png"):
            suffix = "_it" if lang == "it" else ""
            pack_guide(gfx, menu, f"controls_guide{suffix}", dest.relative_to(gfx).as_posix())
            remaining.remove((lang, logical))
        elif logical.startswith("gfx/brief"):
            if (width, height) != (480, 257) or decode(gfx / name)[:2] != (width, height):
                raise ValueError(f"Incorrect briefing geometry: {path}")
            remaining.remove((lang, logical))
        else:
            substitutions[name] = logical

    for bank in MENU_BANKS:
        with (menu / f"{bank}.it.bbf").open("wb") as stream:
            stream.write(b"BBM4")
            for path, x, y, w, h, op in frame_sources(source / "gfx", bank, decode):
                if path not in substitutions:
                    continue
                actual = f"it/{path}"
                image = decode(gfx / actual)
                logical = substitutions[path]
                if logical in offsets:
                    if (x, y, op) != (0, 0, "") or (w, h) != decode(source / "gfx" / path)[:2]:
                        raise ValueError(f"Localized hotspot requires a single full-sprite frame: {path}")
                    w, h = image[:2]
                    raw = resize_rgba(image[2].raw, w, h)
                elif image[:2] == (480, 272) and (x, y, w, h, op) == (0, 0, 640, 480, ""):
                    raw = image[2].raw
                else:
                    if image[:2] != decode(source / "gfx" / path)[:2]:
                        raise ValueError(f"Italian sheet does not match the source geometry: {path}")
                    width, height, raw = frame_pixels(image, (actual, x, y, w, h, op))
                    raw = resize_rgba(raw, width, height)
                write_frame(stream, raw, f"assets/gfx/{actual}:{x}:{y}:{w}:{h}:{op}")
                remaining.discard(("it", substitutions[path]))
    if remaining:
        raise ValueError(f"Unmapped localized files: {remaining}")

    dictionary = package / "assets/it/it.dat.json"
    english = json.loads((source / "uk.dat.json").read_bytes())["items"]
    italian = json.loads(dictionary.read_bytes())["items"]
    if (list(english) != list(italian) or len(italian) != 138 or
            sum(not value for value in italian.values()) != 9 or
            any(not value.isascii() for value in italian.values())):
        raise ValueError("Italian dictionary does not match the approved text IDs")
    shutil.copyfile(dictionary, assets / "it.dat.json")
    print("Validated 138 Italian strings and 29 localized PNGs")


if __name__ == "__main__":
    if sys.argv[1] == "--header":
        header(*map(Path, sys.argv[2:]))
    else:
        stage(*map(Path, sys.argv[1:]))
