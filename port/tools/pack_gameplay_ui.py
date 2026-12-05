"""Prepare the gameplay text and dialogue portraits from the original art."""
import argparse
from functools import lru_cache
import json
import math
from pathlib import Path
import shutil
import struct
import zlib

from pack_controls import write_png
from pack_decor import bind_decoder
from pack_dork import frame_pixels, frame_sources
from resize_graphics import resize_rgba, scale_size


def final_size(n):
    return scale_size(scale_size(n))


@lru_cache(maxsize=512)
def kernel(source, target, mode):
    shrink = target / source
    radius = 3 if mode == "lanczos" else 2

    def sinc(x):
        return math.sin(math.pi*x)/(math.pi*x) if x else 1.

    def weight(x):
        x = abs(x)
        if mode == "lanczos":
            return sinc(x) * sinc(x/3) if x < 3 else 0.
        if x < 1:
            return 1.5*x**3 - 2.5*x*x + 1
        return -.5*x**3 + 2.5*x*x - 4*x + 2 if x < 2 else 0.

    taps = []
    for i in range(target):
        center = (i + .5)/shrink - .5
        first = max(0, math.ceil(center - radius / shrink))
        last = min(source-1, math.floor(center + radius / shrink))
        span = [(j, weight((j-center)*shrink)) for j in range(first,last+1)]
        total = sum(v for _,v in span)
        taps.append([(j,v/total) for j,v in span])
    return taps


def resample(raw, w, h, dw, dh, mode="lanczos"):
    xt = kernel(w,dw,mode)
    yt = kernel(h,dh,mode)
    def premultiplied(i):
        r,g,b,a = raw[i:i+4]
        return (r*a, g*a, b*a, a)
    source = [premultiplied(i) for i in range(0,len(raw),4)]
    def mix(items, taps):
        return tuple(sum(items[j][c]*v for j,v in taps) for c in range(4))
    rows = [[mix(source[y*w:(y+1)*w], span) for span in xt] for y in range(h)]
    result = bytearray()
    as_byte = lambda x: max(0,min(255,round(x)))
    for span in yt:
        for x in range(dw):
            r,g,b,a = mix([row[x] for row in rows], span)
            alpha = as_byte(a)
            result.extend((as_byte(r/a),as_byte(g/a),as_byte(b/a),alpha) if alpha else (0,0,0,0))
    return result


def record(stream, path, rect, raw):
    identity = f"assets/{path}:{':'.join(map(str,rect))}:".encode()
    blob = zlib.compress(raw,1)
    stream.write(struct.pack("<III",zlib.crc32(identity),len(blob),0) + blob)


def pack_go_arrow(source, target, packed, decode, arrow_image=None, bank="native_go.gfx"):
    gfx = source / "gfx"
    original = json.loads((gfx / "misc.gfx.json").read_text())
    arrow = next(sheet for sheet in original["sheets"] if sheet["name"] == "go_arrow")
    image = decode(arrow_image or gfx / arrow["path"])
    frames = [
        frame_pixels(image, (arrow["path"], *(item[key] for key in ("x", "y", "w", "h")), ""))
        for item in arrow["frames"]
    ]
    path = f"{bank}/go_arrow.png"
    (target / "gfx" / bank).mkdir(exist_ok=True)
    # Overlay edge rounding produces two widths for the same logical frame.
    # Pack both so that the GE never rescales the already filtered pixels.
    height = 23
    widths = (61, 62)
    pitch = sum(widths) * len(frames)
    pixels = bytearray(pitch * height * 4)
    sheets = []
    x = 0
    with (packed / f"{bank}.bbf").open("wb") as out:
        out.write(b"BBS2")
        for name, width in zip(("narrow", "wide"), widths):
            entries = []
            for w, h, raw in frames:
                result = resample(raw, w, h, width, height)
                for y in range(height):
                    start = (y * pitch + x) * 4
                    pixels[start:start + width * 4] = result[y * width * 4:(y + 1) * width * 4]
                record(out, f"gfx/{path}", (x, 0, width, height), result)
                entries.append({"x": x, "y": 0, "w": width, "h": height, "xSpot": 0, "ySpot": 0})
                x += width
            sheets.append({"name": name, "path": path, "frames": entries})
    write_png(target / "gfx" / path, pitch, height, pixels)
    manifest = json.dumps({"sheets": sheets}, sort_keys=True) + "\n"
    (target / "gfx" / f"{bank}.json").write_text(manifest)


def emit(source, target, report=None, credits_from=None):
    decode = bind_decoder()
    if decode is None:
        raise RuntimeError("Host libpng 1.6 is required")
    decode = lru_cache(maxsize=10)(decode)
    packed = target/"psp-cache/sprites"
    packed.mkdir(parents=True,exist_ok=True)
    (target/"lft").mkdir(parents=True,exist_ok=True)
    (target/"gfx").mkdir(parents=True,exist_ok=True)
    pack_go_arrow(source, target, packed, decode)
    metadata, samples = [], []
    # Approved reduced textures for the illustrations.
    def ui_size(n):
        return max(1, (n * 17 + 20) // 40) if n else 0

    def visual_size(n):
        return (n * 272 + 240) // 480

    fonts = [(f"native_{name}", name, final_size) for name in ("rpg", "cool")]
    fonts += [(f"small_{name}", name, visual_size) for name in ("menu", "menus", "cool", "rpg", "scorei", "scoreo")]
    for variant, name, size in fonts:
        original = json.loads((source/"lft"/f"{name}.lft.json").read_text())
        glyphs = {}
        with (packed/f"{variant}.lft.bbf").open("wb") as out:
            out.write(b"BBS2")
            for code, item in sorted(original["glyphs"].items()):
                x,y,w,h = (item[k] for k in ("x","y","w","h"))
                _,_,raw = frame_pixels(decode(source/"lft"/original["path"]), (original["path"],x,y,w,h,""))
                dw,dh = size(w),size(h)
                result = resample(raw,w,h,dw,dh)
                record(out,f'lft/{original["path"]}',(x,y,dw,dh),result)
                glyphs[code] = {"x":x,"y":y,"w":dw,"h":dh}
                old_size = scale_size if variant.startswith("native_") else lambda n: max(1, (n*272+240)//480)
                metadata.append((f'{variant}:lft/{original["path"]}:{code}',old_size(w),old_size(h),dw,dh,"Lanczos"))
                if code in ("65","97","224"):
                    samples.append((w,h,raw,dw,dh,result))
        resized = {**original,"h":size(original["h"]),"spc":size(original["spc"]),"glyphs":glyphs}
        (target/"lft"/f"{variant}.lft.json").write_text(json.dumps(resized,sort_keys=True)+"\n")

    banks = {"rpg_bb.gfx"}
    for path in (source/"lvl").glob("*.lvl.json"):
        bank = json.loads(path.read_text())["gfx_rpg"]
        if bank:
            banks.add(bank)
    for bank in sorted(banks):
        original = json.loads((source/"gfx"/f"{bank}.json").read_text())
        frames = iter(frame_sources(source/"gfx",bank,decode))
        sheets = []
        folder = f"native_{bank}"
        (target/"gfx"/folder).mkdir(exist_ok=True)
        with (packed/f"{folder}.bbf").open("wb") as out:
            out.write(b"BBS2")
            for sheet in original["sheets"]:
                pictures = []
                for index,item in enumerate(sheet["frames"]):
                    frame = next(frames)
                    w,h,raw = frame_pixels(decode(source/"gfx"/frame[0]),frame)
                    dw,dh = final_size(w),final_size(h)
                    result = resample(raw,w,h,dw,dh)
                    name = f'{folder}/{sheet["name"]}-{index}.png'
                    write_png(target/"gfx"/name,dw,dh,result)
                    record(out,"gfx/"+name,(0,0,dw,dh),result)
                    pictures.append({"path":name,"xSpot":round(item["xSpot"]*9/16),"ySpot":round(item["ySpot"]*9/16)})
                    metadata.append((f"gfx/{frame[0]}:{sheet['name']}/{index}",scale_size(w),scale_size(h),dw,dh,"Lanczos"))
                    if index == 0 and len(samples) < 13:
                        samples.append((w,h,raw,dw,dh,result))
                sheets.append({"name":sheet["name"],"frames":pictures})
        assert next(frames,None) is None
        (target/"gfx"/f"{folder}.json").write_text(json.dumps({"sheets":sheets},sort_keys=True)+"\n")
    # Preserve the artwork aspect ratio using the smaller baseline display scale.
    bank = "small_credits.gfx"
    (target/"gfx"/bank).mkdir(exist_ok=True)
    if credits_from is not None:
        shutil.copyfile(credits_from/"gfx"/f"{bank}.json",target/"gfx"/f"{bank}.json")
        for index in range(9):
            page = f"{bank}/page-{index}.png"
            shutil.copyfile(credits_from/"gfx"/page,target/"gfx"/page)
        shutil.copyfile(credits_from/"psp-cache/sprites"/f"{bank}.bbf",packed/f"{bank}.bbf")
    else:
        pictures = []
        with (packed/f"{bank}.bbf").open("wb") as out:
            out.write(b"BBS2")
            for index, frame in enumerate(frame_sources(source/"gfx", "credits.gfx", decode)):
                w,h,raw = frame_pixels(decode(source/"gfx"/frame[0]),frame)
                dw,dh = ui_size(w),ui_size(h)
                result = resample(raw,w,h,dw,dh)
                name = f"{bank}/page-{index}.png"
                write_png(target/"gfx"/name,dw,dh,result)
                record(out,"gfx/"+name,(0,0,dw,dh),result)
                pictures.append({"path":name,"xSpot":0,"ySpot":0})
                metadata.append((f"gfx/{frame[0]}:page-{index}",scale_size(w),(h*272+240)//480,dw,dh,"Lanczos"))
        (target/"gfx"/f"{bank}.json").write_text(json.dumps({
            "sheets": [{"name":"pages","frames":pictures}]
        })+"\n")
    if report:
        report.mkdir(parents=True,exist_ok=True)
        (report/"offline-scales.tsv").write_text("asset\told_w\told_h\tnew_w\tnew_h\tfilter\told_rgba_bytes\tnew_rgba_bytes\tdraw\n"+
            "".join(f"{name}\t{ow}\t{oh}\t{w}\t{h}\t{mode}\t{ow*oh*4}\t{w*h*4}\t1:1\n"
                    for name,ow,oh,w,h,mode in metadata))
        for i,(w,h,original,dw,dh,new) in enumerate(samples):
            ow,oh=scale_size(w),scale_size(h)
            current=resize_rgba(original,w,h)
            nearest=b"".join(current[(y*oh//dh*ow+x*ow//dw)*4:(y*oh//dh*ow+x*ow//dw)*4+4]
                             for y in range(dh) for x in range(dw))
            for label,iw,ih,data in (("before",ow,oh,current),("nearest",dw,dh,nearest),
                                     ("lanczos",dw,dh,new),("bicubic",dw,dh,resample(original,w,h,dw,dh,"bicubic"))):
                write_png(report/f"{i:02d}-{label}.png",iw,ih,data)
    print(f"Prepared {len(metadata)} native gameplay UI frames")


if __name__ == "__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source",type=Path)
    cli.add_argument("target",type=Path)
    cli.add_argument("--report",type=Path)
    cli.add_argument("--credits-from", type=Path, help="Reuse approved credits from this assets directory")
    args=cli.parse_args()
    emit(args.source,args.target,args.report,args.credits_from)
