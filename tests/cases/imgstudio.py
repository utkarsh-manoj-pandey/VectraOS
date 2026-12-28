# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Image Studio: what is in the saved files, from the window and from the command."""

import io
import struct
from PIL import Image, ImageDraw


def pic(w=300, h=200, fmt="PNG", mode="RGB", **k):
    """grey-blue with a red square on the left at the top, a green one on the right at the bottom"""
    im = Image.new("RGB", (w, h), (90, 110, 160))
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w // 6 - 1, h // 4 - 1], fill=(220, 30, 40))
    d.rectangle([w * 5 // 6, h * 3 // 4, w, h], fill=(30, 180, 60))
    o = io.BytesIO()
    im.convert(mode).save(o, fmt, **k)
    return o.getvalue()


def clear():
    im = Image.new("RGBA", (120, 80), (0, 0, 0, 0))
    ImageDraw.Draw(im).rectangle([30, 20, 89, 59], fill=(200, 60, 20, 255))
    o = io.BytesIO()
    im.save(o, "PNG")
    return o.getvalue()


def spot():
    im = Image.new("RGB", (300, 200), (90, 110, 160))
    ImageDraw.Draw(im).ellipse([147, 97, 153, 103], fill=(255, 255, 0))
    o = io.BytesIO()
    im.save(o, "PNG")
    return o.getvalue()


def seen(size=None, fmt=None, near=12, **at):
    """pX_Y=(r, g, b[, a])"""

    def f(b):
        im = Image.open(io.BytesIO(b))
        if fmt and im.format != fmt:
            return f"{im.format}, not {fmt}"
        if size and im.size != size:
            return f"size {im.size}, not {size}"
        im = im.convert("RGBA")
        for k, want in at.items():
            x, y = (int(v) for v in k[1:].split("_"))
            got = im.getpixel((x, y))
            if any(abs(a - c) > near for a, c in zip(got, want if len(want) == 4 else (*want, 255))):
                return f"pixel {x},{y} is {got}, not {want}"

    return f


BACK, RED, GREEN = (90, 110, 160), (220, 30, 40), (30, 180, 60)
SAME = dict(p5_5=RED, p150_100=BACK, p295_195=GREEN)


def words(name, args, want, files=None, **k):
    case(
        "imgstudio command: " + name,
        "imgstudio",
        args,
        "",
        files={"a.png": pic(), "b.jpg": pic(fmt="JPEG", quality=95), "clear.png": clear(), **(files or {})},
        want=want,
        **k,
    )


def studio(name, script, want=None, files=None, arg="~/Pictures/a.png", **k):
    case(
        "imgstudio: " + name,
        "imgstudio",
        [arg] if arg else [],
        "wait .4\n" + script,
        files={"Pictures/a.png": pic(), "Pictures/clear.png": clear(), **(files or {})},
        want=want or {},
        size="1200x780",
        **k,
    )


# ---- kinds
words("PNG to WebP", ["--to", "webp", "a.png"], {"a.webp": seen((300, 200), "WEBP", **SAME)})
words(
    "WebP without loss",
    ["--to", "webp", "--quality", "100", "a.png"],
    {"a.webp": seen((300, 200), "WEBP", near=0, **SAME)},
)
words("PNG to TIFF", ["--to", "tiff", "a.png"], {"a.tiff": seen((300, 200), "TIFF", near=0, **SAME)})
words("few colours are kept in GIF", ["--to", "gif", "a.png"], {"a.gif": seen((300, 200), "GIF", near=0, **SAME)})
words(
    "GIF with transparent parts",
    ["--to", "gif", "clear.png"],
    {
        "clear.gif": lambda b: (
            seen((120, 80), "GIF", near=0, p60_40=(200, 60, 20))(b)
            or (None if Image.open(io.BytesIO(b)).convert("RGBA").getpixel((60, 5))[3] == 0 else "not transparent")
        )
    },
)
words(
    "a photo as GIF",
    ["--to", "gif", "g.png"],
    {"g.gif": seen((256, 128), "GIF", near=30, p10_60=(10, 120, 100), p240_60=(240, 120, 100))},
    files={
        "g.png": (
            lambda o: (
                Image.merge(
                    "RGB",
                    [
                        Image.linear_gradient("L").rotate(90).resize((256, 128)),
                        Image.new("L", (256, 128), 120),
                        Image.new("L", (256, 128), 100),
                    ],
                ).save(o, "PNG"),
                o.getvalue(),
            )[1]
        )(io.BytesIO())
    },
)
words(
    "an icon in all sizes",
    ["--to", "ico", "clear.png"],
    {
        "clear.ico": lambda b: (
            None
            if {(16, 16), (32, 32), (48, 48)} <= set(Image.open(io.BytesIO(b)).info["sizes"])
            else str(Image.open(io.BytesIO(b)).info["sizes"])
        )
    },
)
words(
    "BMP and transparency",
    ["--to", "bmp", "clear.png"],
    {"clear.bmp": seen((120, 80), "BMP", p5_5=(255, 255, 255), p60_40=(200, 60, 20))},
)
for n, k in {
    "LZW": dict(compression="tiff_lzw"),
    "PackBits": dict(compression="packbits"),
    "Deflate": dict(compression="tiff_adobe_deflate"),
    "fax": dict(compression="group4", mode="1"),
    "CMYK": dict(mode="CMYK"),
    "a palette": dict(mode="P"),
    "grey": dict(mode="L"),
    "JPEG inside": dict(compression="jpeg", quality=95),
}.items():
    g = {"grey": dict(p5_5=(88, 88, 88), p150_100=(110, 110, 110)), "fax": {}}.get(n, SAME)
    words(
        "reads TIFF with " + n,
        ["--to", "png", "t.tif"],
        {"t.png": seen((300, 200), "PNG", near=45 if n == "a palette" else 14, **g)},
        files={"t.tif": pic(fmt="TIFF", **k)},
    )
words(
    "reads WebP",
    ["--to", "png", "t.webp"],
    {"t.png": seen((300, 200), "PNG", **SAME)},
    files={"t.webp": pic(fmt="WEBP", quality=90)},
)
words(
    "reads an icon",
    ["--to", "png", "t.ico"],
    {"t.png": seen((64, 64), "PNG", p2_2=RED)},
    files={"t.ico": pic(64, 64, fmt="ICO", sizes=[(64, 64), (16, 16)])},
)
words(
    "reads SVG",
    ["--to", "png", "t.svg"],
    {"t.png": seen((1200, 600), "PNG", p100_300=(255, 0, 0), p900_300=(0, 0, 255))},
    files={
        "t.svg": b'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50"><rect width="50" height="50" fill="red"/><rect x="50" width="50" height="50" fill="blue"/></svg>'
    },
)
words(
    "a camera held upright",
    ["--to", "png", "t.jpg"],
    {"t.png": seen((200, 300), "PNG", near=20, p195_5=RED, p5_295=GREEN)},
    files={
        "t.jpg": pic(fmt="JPEG", quality=95, exif=(lambda e: (e.__setitem__(0x112, 6), e.tobytes())[1])(Image.Exif()))
    },
)

# ---- the command
words(
    "the longest side",
    ["--size", "150", "--to", "png", "--out", "small", "a.png", "b.jpg"],
    {"small/a.png": seen((150, 100), "PNG"), "small/b.png": seen((150, 100), "PNG")},
)
words("smaller pictures stay", ["--size", "900", "--to", "png", "--out", "o", "a.png"], {"o/a.png": seen((300, 200))})
words(
    "larger",
    ["--scale", "200", "--to", "png", "--out", "o", "a.png"],
    {"o/a.png": seen((600, 400), p10_10=RED, p300_200=BACK)},
)
words("nothing is replaced", ["--to", "png", "a.png"], {"a 2.png": seen((300, 200), **SAME), "a.png": pic()})
words(
    "a look",
    ["--look", "black and white", "--to", "png", "--out", "o", "a.png"],
    {
        "o/a.png": lambda b: (
            None
            if all(
                max(c) - min(c) < 6
                for c in [
                    Image.open(io.BytesIO(b)).convert("RGB").getpixel(p) for p in ((5, 5), (150, 100), (295, 195))
                ]
            )
            else "there are colours"
        )
    },
)
words(
    "text on it",
    ["--text", "MINE", "--to", "png", "--out", "o", "a.png"],
    {
        "o/a.png": lambda b: (
            None
            if any(
                sum(Image.open(io.BytesIO(b)).convert("RGB").getpixel((x, y))) > 650
                for x in range(240, 300)
                for y in range(180, 198)
            )
            else "no text"
        )
    },
)
words("an unknown look", ["--look", "Nonsense", "a.png"], {}, ends=2)
words("an unknown kind", ["--to", "xyz", "a.png"], {}, ends=2)
words("a damaged file", ["--to", "png", "bad.jpg"], {}, files={"bad.jpg": b"\xff\xd8\xff\xe0nothing"}, ends=1)

# ---- the window
SAVE = "\nkey ctrl+s\nwait .2\nclick @Save\nwait 1.2"
studio(
    "as it is",
    "key ctrl+s\nwait .2\nclick @Save\nwait 1",
    {"Pictures/a 2.png": seen((300, 200), "PNG", near=0, **SAME)},
)
studio(
    "a quarter to the right",
    "key c\nwait .1\nclick @A quarter to the right" + SAVE,
    {"Pictures/a 2.png": seen((200, 300), near=0, p195_5=RED, p5_295=GREEN)},
)
studio(
    "mirrored",
    "key c\nwait .1\nclick @Mirror" + SAVE,
    {"Pictures/a 2.png": seen((300, 200), near=0, p295_5=RED, p5_195=GREEN)},
)
studio(
    "cut to a square",
    "key c\nwait .1\nclick @1:1" + SAVE,
    {"Pictures/a 2.png": seen((200, 200), near=0, p100_100=BACK)},
)
studio(
    "undo and redo",
    "key c\nclick @1:1\nwait .1\nkey ctrl+z\nwait .1" + SAVE,
    {"Pictures/a 2.png": seen((300, 200), near=0, **SAME)},
)
studio("another size", "key s\nwait .1\nclick @50 %" + SAVE, {"Pictures/a 2.png": seen((150, 100), p2_2=RED)})
studio(
    "a negative",
    "key e\nwait .1\nclick @Negative" + SAVE,
    {
        "Pictures/a 2.png": lambda b: (
            None
            if (lambda c: c[2] < 130 and c[0] > 130)(Image.open(io.BytesIO(b)).convert("RGB").getpixel((150, 100)))
            else "not a negative"
        )
    },
)
studio(
    "a spot goes away",
    "key r\nwait .1\nclick 485 414\nwait .3" + SAVE,
    {"Pictures/s 2.png": seen((300, 200), p150_100=BACK, p147_98=BACK)},
    files={"Pictures/s.png": spot()},
    arg="~/Pictures/s.png",
)
studio(
    "a covered part",
    "key h\nclick @Cover\ndrag 400 370 560 460\nwait .3" + SAVE,
    {"Pictures/a 2.png": seen((300, 200), p150_100=(0, 0, 0), p20_20=RED)},
)
studio(
    "a filled rectangle",
    "key o\nclick @Rectangle\ndrag 400 370 560 460\nwait .2" + SAVE,
    {"Pictures/a 2.png": seen((300, 200), p150_100=BACK, p65_100=(229, 72, 77), near=40)},
)
studio(
    "a frame",
    "key f\nclick @Border\nwait .1" + SAVE,
    {"Pictures/a 2.png": seen((300, 200), p0_0=(255, 255, 255), p150_100=BACK)},
)
studio(
    "a layer is removed again",
    "key o\nclick @Rectangle\ndrag 400 370 560 460\nwait .1\nkey delete\nwait .1" + SAVE,
    {"Pictures/a 2.png": seen((300, 200), near=0, **SAME)},
)
studio(
    "text",
    "key t\nclick @Heading\nwait .2\ntype Hello\nwait .3" + SAVE,
    {
        "Pictures/a 2.png": lambda b: (
            None
            if any(
                Image.open(io.BytesIO(b)).convert("RGB").getpixel((x, y)) == (255, 255, 255)
                for x in range(100, 200, 2)
                for y in range(10, 60)
            )
            else "no white letters"
        )
    },
)
studio(
    "many at once",
    "click @Many at once\nwait .2\ndrop ~/Pictures\nwait .2\nclick @Start\nwait 1.5",
    {
        "Pictures/Studio/a.jpg": seen((300, 200), "JPEG", **SAME),
        "Pictures/Studio/clear.jpg": seen((120, 80), "JPEG", p60_40=(200, 60, 20), near=30),
    },
    arg=None,
)
