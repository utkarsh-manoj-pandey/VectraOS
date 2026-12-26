# SPDX-License-Identifier: GPL-3.0-or-later
"""Images and Paint: what is in the files afterwards."""

import io
from PIL import Image, ImageDraw


def png(w=200, h=100, col=(30, 90, 200), mark=(255, 255, 0), fmt="PNG", **k):
    """one colour with a mark in the upper left corner"""
    im = Image.new("RGB", (w, h), col)
    ImageDraw.Draw(im).rectangle([0, 0, w // 4 - 1, h // 4 - 1], fill=mark)
    o = io.BytesIO()
    im.save(o, fmt, **k)
    return o.getvalue()


def exif(n):
    e = Image.Exif()
    e[0x112] = n
    return e.tobytes()


def look(size=None, **at):
    """at: x_y=(r, g, b)"""

    def f(b):
        im = Image.open(io.BytesIO(b)).convert("RGBA")
        if size and im.size != size:
            return f"size {im.size}, not {size}"
        for k, want in at.items():
            x, y = (int(v) for v in k[1:].split("_"))
            got = im.getpixel((x, y))
            if any(abs(a - b_) > 12 for a, b_ in zip(got, want if len(want) == 4 else (*want, 255))):
                return f"pixel {x},{y} is {got}, not {want}"

    return f


BLUE, YELLOW, WHITE, DARK = (30, 90, 200), (255, 255, 0), (255, 255, 255), (27, 30, 39)
P = {
    "Pictures/a.png": png(),
    "Pictures/b.png": png(120, 160, (200, 40, 40)),
    "Pictures/c.jpg": png(400, 300, fmt="JPEG", quality=95),
}


def images(name, script, arg="~/Pictures/a.png", files=None, **k):
    case("images: " + name, "images", [arg] if arg else [], script, files={**P, **(files or {})}, size="940x640", **k)


images(
    "turn to the right is saved",
    "key r\nwait .1",
    want={"Pictures/a.png": look((100, 200), p99_0=YELLOW, p0_0=BLUE, p50_150=BLUE)},
)
images("turn to the left", "key shift+r\nwait .1", want={"Pictures/a.png": look((100, 200), p0_199=YELLOW, p0_0=BLUE)})
images(
    "the next picture, by key",
    "key right\nkey r\nwait .1",
    want={"Pictures/b.png": look((160, 120)), "Pictures/a.png": look((200, 100))},
)
images("the last and round again", "key end\nkey right\nkey r\nwait .1", want={"Pictures/a.png": look((100, 200))})
images(
    "move to the trash",
    "key delete\nwait .1\nkey r\nwait .1",
    want={
        "Pictures/a.png": None,
        "Pictures/b.png": look((160, 120)),
        ".local/share/Trash/files/a.png": look((200, 100)),
    },
)
images(
    "rename",
    "key f2\nkey ctrl+a\ntype new.png\nkey enter\nwait .1",
    want={"Pictures/a.png": None, "Pictures/new.png": look((200, 100))},
)
images(
    "rename does not overwrite",
    "key f2\nkey ctrl+a\ntype b.png\nkey enter\nwait .1",
    want={"Pictures/a.png": look((200, 100)), "Pictures/b.png": look((120, 160))},
)
images(
    "filter black and white",
    "key e\nwait .1\nclick 885 74\nwait .1\nclick 885 365\nwait .1\nkey ctrl+s\nwait .1",
    want={
        "Pictures/a.png": lambda b: (
            None
            if (lambda p: p[0] == p[1] == p[2])(Image.open(io.BytesIO(b)).convert("RGB").getpixel((150, 80)))
            else "not grey"
        )
    },
)
images(
    "square cut",
    "key e\nwait .1\nclick 813 241\nwait .1\nkey down\nkey down\nkey enter\nwait .1\nkey ctrl+s\nwait .1",
    want={"Pictures/a.png": look((100, 100), p99_99=BLUE, p10_10=BLUE)},
)
images(
    "smaller size keeps the proportions",
    "key e\nwait .1\nclick 750 308\nkey ctrl+a\ntype 100\nwait .1\nkey esc\nclick 885 609\nwait .1",
    want={"Pictures/a.png": look((100, 50), p5_5=YELLOW)},
)
images(
    "edit, then cancel",
    "key e\nwait .1\nclick 855 120\nwait .1\nkey esc\nwait .1",
    want={"Pictures/a.png": look((200, 100), p0_0=YELLOW)},
)
images(
    "a photo with a turned camera",
    "key ctrl+shift+s\nkey ctrl+a\ntype up.png\nkey enter\nwait .2",
    arg="~/Pictures/x.jpg",
    files={"Pictures/x.jpg": png(200, 100, fmt="JPEG", quality=95, exif=exif(6))},
    want={"Pictures/up.png": look((100, 200), p95_5=YELLOW, p5_5=BLUE)},
)
for n, (size, corner) in {
    2: ((200, 100), "p195_5"),
    3: ((200, 100), "p195_95"),
    4: ((200, 100), "p5_95"),
    5: ((100, 200), "p5_5"),
    7: ((100, 200), "p95_195"),
    8: ((100, 200), "p5_195"),
}.items():
    images(
        f"camera position {n}",
        "key ctrl+shift+s\nkey ctrl+a\ntype up.png\nkey enter\nwait .2",
        arg="~/Pictures/x.jpg",
        files={"Pictures/x.jpg": png(200, 100, fmt="JPEG", quality=95, exif=exif(n))},
        want={"Pictures/up.png": look(size, **{corner: YELLOW})},
    )
images(
    "copy goes to the clipboard as a file",
    "key ctrl+c\nwait .1\nclip clip.txt",
    want={
        "clip.txt": lambda b: None if b.startswith(b"vectra-files copy\n") and b.endswith(b"/Picture.png") else repr(b),
        ".cache/aura/clipboard/Picture.png": look((200, 100)),
    },
)
images(
    "wallpaper",
    "click 818 22\nwait .1\nkey down\nkey down\nkey down\nkey enter\nwait .1",
    want={".config/aura/settings.conf": lambda b: None if b"/Pictures/a.png" in b else b.decode()},
)
images(
    "a damaged file",
    "key r\nkey e\nkey =\nkey right\nkey left\nwait .1",
    arg="~/Pictures/x.png",
    files={"Pictures/x.png": png()[:120]},
)
images(
    "a text file with the name of a picture",
    "key e\nkey r\nkey i\nwait .1\nkey g",
    arg="~/Pictures/x.png",
    files={"Pictures/x.png": "hello"},
)
images(
    "folder, gallery, folder above",
    "wait .1\nkey right\nkey enter\nkey esc\nclick 30 22\nwait .1\nkey g",
    arg="~/Pictures",
)
images(
    "nothing there", "key f5\nkey r\nkey delete\nkey ctrl+o\nwait .1\nkey esc", arg=None, files={"Pictures/a.png": "x"}
)
images(
    "show, zoom, keys",
    "key f5\nwait .2\nkey space\nkey right\nkey esc\nkey =\nkey =\ndrag 300 300 200 200\nkey 0\nkey 1\nmove 400 300\nscroll -5\nscroll 20\nkey t\nkey i\nwait .1",
)


def paint(name, script, want=None, arg=None, files=None, **k):
    case(
        "paint: " + name,
        "paint",
        [arg] if arg else [],
        script,
        files=files or {},
        want=want or {},
        size="1040x700",
        **k,
    )


# the sheet of 1280 x 800 is shown with 69 %: its corner is at (122, 102), one pixel of the window is 1.45 of the picture
SAVE = "\nkey ctrl+s\nwait .1\nkey ctrl+a\ntype out.png\nkey enter\nwait .2"
OUT = "Pictures/out.png"
paint("a stroke", "drag 300 200 500 200" + SAVE, {OUT: look((1280, 800), p300_142=DARK, p500_142=DARK, p300_200=WHITE)})
paint(
    "undo and redo",
    "drag 300 200 500 200\ndrag 300 400 500 400\nkey ctrl+z\nkey ctrl+z\nkey ctrl+y" + SAVE,
    {OUT: look((1280, 800), p300_142=DARK, p300_432=WHITE)},
)
paint(
    "filled shape",
    "key r\nclick 660 63\ndrag 300 200 500 400" + SAVE,
    {OUT: look((1280, 800), p400_300=DARK, p240_300=WHITE, p560_300=WHITE)},
)
paint(
    "a shape can be moved before it is put down",
    "key r\nclick 660 63\ndrag 300 200 400 300\ndrag 350 250 650 250" + SAVE,
    {OUT: look((1280, 800), p300_200=WHITE, p760_200=DARK)},
)
paint(
    "fill an area",
    "key r\ndrag 300 200 500 400\nkey enter\nkey f\nclick 24 461\nclick 400 300" + SAVE,
    {OUT: look((1280, 800), p400_300=(229, 72, 77), p100_100=WHITE, p700_300=WHITE)},
)
paint(
    "text",
    "key x\nclick 400 300\ntype MMMM\nkey enter\ntype MM\nkey esc" + SAVE,
    {
        OUT: lambda b: (
            None
            if 300 < sum(1 for p in Image.open(io.BytesIO(b)).convert("L").getdata() if p < 90) < 6000
            else "no text"
        )
    },
)
paint(
    "letters in a text do not choose tools",
    "key x\nclick 400 300\ntype rbe\nkey esc\nkey x" + SAVE,
    {OUT: look((1280, 800))},
)
paint(
    "eraser",
    "key r\nclick 660 63\ndrag 300 200 500 400\nkey enter\nkey e\ndrag 320 300 480 300" + SAVE,
    {OUT: look((1280, 800), p400_287=WHITE, p400_340=DARK)},
)
paint(
    "cut out and move",
    "key s\ndrag 122 102 157 119\ndrag 135 110 435 310\nkey ctrl+s\nwait .2",
    {"a.png": look((1280, 800), p10_10=WHITE, p445_300=YELLOW, p700_100=BLUE)},
    arg="~/a.png",
    files={"a.png": png(1280, 800)},
)
paint(
    "cut to the selection",
    "key s\ndrag 122 102 472 352\nwait .1\nclick 160 63\nwait .1\nkey ctrl+shift+s\nkey ctrl+a\ntype cut.png\nkey enter\nwait .2",
    {
        "cut.png": lambda b: (
            None
            if all(abs(a - c) < 8 for a, c in zip(Image.open(io.BytesIO(b)).size, (507, 362)))
            else str(Image.open(io.BytesIO(b)).size)
        )
    },
    arg="~/a.png",
    files={"a.png": png(1280, 800)},
)
paint(
    "hide something",
    "key h\ndrag 122 102 372 302\nkey ctrl+s\nwait .2",
    {"a.png": look((1280, 800), p1000_700=BLUE)},
    arg="~/a.png",
    files={"a.png": png(1280, 800)},
)
paint(
    "save in place and turn",
    "click 26 21\nwait .1\nkey down\nkey down\nkey down\nkey down\nkey down\nkey down\nkey enter\nwait .1\nkey ctrl+s\nwait .1",
    {"a.png": look((100, 200), p95_5=YELLOW)},
    arg="~/a.png",
    files={"a.png": png()},
)
paint(
    "paste a picture",
    "setclip clip.txt\nkey ctrl+v\nwait .1\nkey enter" + SAVE,
    {OUT: look((1280, 800), p640_430=BLUE)},
    files={"p.png": png(), "clip.txt": "vectra-files copy\n~/p.png"},
)
paint(
    "new picture",
    "key ctrl+n\nwait .1\nkey ctrl+a\ntype 300\nkey tab\nkey ctrl+a\ntype 200\nkey enter\nwait .1" + SAVE,
    {OUT: look((300, 200), p10_10=WHITE)},
)
paint(
    "jpg",
    "drag 300 200 500 200\nkey ctrl+s\nwait .1\nkey ctrl+a\ntype x.jpg\nkey enter\nwait .2",
    {"Pictures/x.jpg": look((1280, 800), p300_142=DARK)},
)
paint(
    "bmp",
    "drag 300 200 500 200\nkey ctrl+s\nwait .1\nkey ctrl+a\ntype x.bmp\nkey enter\nwait .2",
    {"Pictures/x.bmp": look((1280, 800), p300_142=DARK, p300_200=WHITE)},
)
paint(
    "all tools, all over the window",
    "\n".join(
        f"key {k}\ndrag 200 {150 + i * 25} 600 {200 + i * 25}\ndrag 100 90 90 80"
        for i, k in enumerate("sbpmefklaruoth*")
    )
    + "\nkey ctrl+a\nkey delete\nkey ctrl+z\nkey ctrl+z",
)
