# SPDX-License-Identifier: GPL-3.0-or-later
# Slides. The cases work in the window, save, and read the result from the XML of the pptx file.
import io, re, zipfile, html, zlib, struct

SIZE = "1200x832"  # with notes the slide is 714 x 402 pixels large, its corner at 200, 233
CM = 360000


def at(x, y, notes=True):
    """a place on the slide in points -> in the window"""
    z = 714.2 / 960
    return f"{200 + x * z:.0f} {(233 if notes else 279) + y * z:.0f}"


def read(b):
    """[{texts, shapes: [{name, text, xml, x, y, w, h, rot}], xml, notes}] of all slides in their order"""
    z = zipfile.ZipFile(io.BytesIO(b))
    assert z.testzip() is None
    rel = dict(re.findall(r'Id="([^"]+)"[^>]*Target="([^"]+)"', z.read("ppt/_rels/presentation.xml.rels").decode()))
    order = re.findall(r'<p:sldId [^>]*r:id="([^"]+)"', z.read("ppt/presentation.xml").decode())
    out = []
    for i in order:
        name = "ppt/" + rel[i]
        x = z.read(name).decode()
        shapes = []
        for m in re.finditer(r"<p:(sp|pic|cxnSp|graphicFrame)>.*?</p:\1>", x, re.S):
            s = m.group(0)
            o = re.search(r'<(?:a|p):xfrm([^>]*)><a:off x="(-?\d+)" y="(-?\d+)"/><a:ext cx="(\d+)" cy="(\d+)"', s)
            t = "\n".join(
                "".join(html.unescape(v) for v in re.findall(r"<a:t>([^<]*)</a:t>", p))
                for p in re.findall(r"<a:p>.*?</a:p>|<a:p/>", s, re.S)
            )
            r = re.search(r'rot="(-?\d+)"', o.group(1)) if o else None
            shapes.append(
                dict(
                    kind=m.group(1),
                    text=t,
                    xml=s,
                    rot=int(r.group(1)) / 60000 if r else 0,
                    **(dict(zip("xywh", (int(v) / 12700 for v in o.groups()[1:]))) if o else {}),
                )
            )
        rels = z.read(name.replace("slides/", "slides/_rels/") + ".rels").decode()
        n = re.search(r"notesSlides/[^\"]+", rels)
        out.append(
            dict(
                shapes=shapes,
                xml=x,
                rels=rels,
                texts=[s["text"] for s in shapes],
                notes=z.read("ppt/" + n.group(0)).decode() if n else "",
            )
        )
    return out, z


def one(
    name,
    template,
    script,
    check,
    conf="anim=0\nui_sounds=0\n",
    files=None,
    args=None,
    out="*",
    said=None,
    notes=True,
    size=SIZE,
):
    def look(home, text):
        f = sorted(p for p in home.glob("*.pptx") if out == "*" or p.name == out)
        if not f:
            return f"no file was saved: {[p.name for p in home.iterdir()]}\n{text[-800:]}"
        try:
            s, z = read(f[-1].read_bytes())
            e = check(s) if check.__code__.co_argcount == 1 else check(s, z)
        except Exception as x:
            return f"{type(x).__name__}: {x}"
        return None if e in (None, True) else f"wrong: {e if e is not False else [q['texts'] for q in s]}"

    case(
        "slides: " + name,
        "slides",
        args or [f"--template={template}"],
        script + "\nkey ctrl+s\nwait 0.1\nkey enter\nwait 0.1",
        files=files,
        conf=conf,
        size=size,
        check=look,
        said=said,
    )


def png(w=60, h=40):
    raw = b"".join(
        b"\0" + bytes((x * 4 % 256, y * 6 % 256, 90)) * 1
        if False
        else b"\0" + b"".join(bytes((x * 4 % 256, y * 6 % 256, 90)) for x in range(w))
        for y in range(h)
    )
    c = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (
        b"\x89PNG\r\n\x1a\n"
        + c(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + c(b"IDAT", zlib.compress(raw))
        + c(b"IEND", b"")
    )


near = lambda a, b, d=2.5: abs(a - b) <= d
shape = lambda s, text: next(q for q in s["shapes"] if q["text"] == text)

# text
one(
    "template as a file",
    "Pitch",
    "",
    lambda s: len(s) == 6 and s[0]["texts"][0] == "Name of your idea" and "short story" in s[1]["notes"],
)
one(
    "type into an empty title",
    "Blank",
    f"click {at(200, 220, False)}\ntype Hello & <you>",
    lambda s: s[0]["texts"][0] == "Hello & <you>",
)
one("typing without a click fills the title", "Blank", "type Straight on", lambda s: s[0]["texts"][0] == "Straight on")
one(
    "second click edits, Enter makes a line",
    "Pitch",
    f"key pgdn\nclick {at(300, 200)}\nclick {at(300, 200)}\nkey ctrl+end\nkey enter\ntype Fourth",
    lambda s: s[1]["texts"][1].split("\n")[-1] == "Fourth" and len(s[1]["texts"][1].split("\n")) == 4,
)
one(
    "Tab makes a second level",
    "Pitch",
    f"key pgdn\nclick {at(300, 200)}\nclick {at(300, 200)}\nkey ctrl+end\nkey enter\nkey tab\ntype Deep",
    lambda s: 'lvl="1"' in s[1]["xml"] and "Deep" in s[1]["texts"][1],
)
one(
    "typing on a chosen object adds to its text",
    "Pitch",
    f"click {at(200, 250)}\nkey esc\nclick {at(200, 250)}\nkey esc\nclick {at(200, 250)}\nkey enter\ntype !",
    lambda s: s[0]["texts"][0] == "Name of your idea!",
)
one(
    "Ctrl+Enter goes from title to subtitle",
    "Blank",
    f"click {at(200, 220, False)}\ntype One\nkey ctrl+enter\ntype Two\nkey ctrl+enter\ntype Three",
    lambda s: s[0]["texts"] == ["One", "Two"] and s[1]["texts"][0] == "Three",
)
one(
    "bold for a chosen object",
    "Pitch",
    f"key pgdn\nclick {at(300, 200)}\nclick 358 119",
    lambda s: s[1]["shapes"][1]["xml"].count('b="1"') >= 3,
)
one(
    "undo typing, then the slide",
    "Pitch",
    f"key ctrl+m\ntype Gone\nkey ctrl+z\nkey ctrl+z\nkey ctrl+z",
    lambda s: len(s) == 6,
)
one(
    "redo",
    "Pitch",
    f"key ctrl+m\ntype Back\nkey esc\nkey ctrl+z\nkey ctrl+z\nkey ctrl+y\nkey ctrl+y",
    lambda s: len(s) == 7 and s[1]["texts"][0] == "Back",
)
one(
    "notes",
    "Blank",
    f"click 896 819\nclick 500 762\ntype Do not forget\nkey enter\ntype this",
    lambda s: "Do not forget" in s[0]["notes"] and "this" in s[0]["notes"],
)

# objects
B = "click " + at(480, 255)  # the shape "Test" of the pitch, slide 5
P5 = "key pgdn\n" * 4
one(
    "drag moves",
    "Pitch",
    P5 + f"drag {at(480, 270)} {at(560, 330)}",
    lambda s: near(shape(s[4], "Test")["x"], 306 + 80, 9) and near(shape(s[4], "Test")["y"], 200 + 60, 9),
)
one(
    "drag with Shift keeps one direction",
    "Pitch",
    P5 + f"{B}\nkey shift+down\nkey down",
    lambda s: near(shape(s[4], "Test")["y"], 212, 0.1) and near(shape(s[4], "Test")["x"], 306, 0.1),
)
one(
    "the corner resizes",
    "Pitch",
    P5 + f"{B}\ndrag {at(596, 310)} {at(650, 400)}",
    lambda s: (
        near(shape(s[4], "Test")["w"], 344, 4)
        and near(shape(s[4], "Test")["h"], 200, 4)
        and near(shape(s[4], "Test")["x"], 306, 0.1)
    ),
)
one(
    "the round handle turns",
    "Pitch",
    P5 + f"{B}\ndrag {at(451, 168)} {at(600, 255)}",
    lambda s: shape(s[4], "Test")["rot"] == 90,
)
one(
    "the yellow handle changes the form",
    "Pitch",
    P5 + f"{B}\ndrag {at(541, 200)} {at(500, 200)}",
    lambda s: (
        re.search(r'chevron"><a:avLst><a:gd name="adj" fmla="val (\d+)"', shape(s[4], "Test")["xml"])
        and int(re.search(r'fmla="val (\d+)"', shape(s[4], "Test")["xml"]).group(1)) > 80000
    ),
)
one(
    "Delete empties a used place, then drops it",
    "Pitch",
    f"key pgdn\nclick {at(300, 200)}\nkey delete",
    lambda s: len(s[1]["shapes"]) == 2 and s[1]["texts"][1] == "",
)
one(
    "Delete drops a shape",
    "Pitch",
    P5 + f"{B}\nkey delete",
    lambda s: "Test" not in s[4]["texts"] and "Build" in s[4]["texts"],
)
one("Ctrl+D copies", "Pitch", P5 + f"{B}\nkey ctrl+d", lambda s: s[4]["texts"].count("Test") == 2)
one(
    "copy to another slide",
    "Pitch",
    P5 + f"{B}\nkey ctrl+c\nkey pgup\nkey ctrl+v",
    lambda s: "Test" in s[3]["texts"] and near(shape(s[3], "Test")["x"], 306, 0.1),
)
one(
    "cut and paste",
    "Pitch",
    P5 + f"{B}\nkey ctrl+x\nkey pgup\nkey ctrl+v",
    lambda s: "Test" in s[3]["texts"] and "Test" not in s[4]["texts"],
)
one(
    "text from elsewhere becomes a box",
    "Pitch",
    "setclip ~/t.txt\nclick 500 672\nkey ctrl+v",
    lambda s: any("from elsewhere" in t for t in s[0]["texts"]),
    files={"t.txt": "from elsewhere"},
)
one(
    "rubber band, group, move together",
    "Pitch",
    P5 + f"drag {at(20, 180)} {at(940, 330)}\nkey ctrl+g\nkey esc\ndrag {at(150, 255)} {at(150, 300)}",
    lambda s: (
        all(near(shape(s[4], t)["y"], 245, 6) for t in ("Build", "Test", "Launch")) and "<p:grpSp>" in s[4]["xml"]
    ),
)
one("bring to front", "Pitch", P5 + f"{B}\nkey ctrl+shift+]", lambda s: s[4]["texts"][-1] == "Test")
one(
    "align with the menu",
    "Pitch",
    P5
    + f"{B}\nkey down\nkey down\nkey down\nkey esc\ndrag {at(20, 180)} {at(940, 340)}\nclick @Arrange\nwait 0.1\nclick @Align at the top",
    lambda s: shape(s[4], "Test")["y"] == shape(s[4], "Build")["y"],
)

# new things
one(
    "text box",
    "Pitch",
    "key pgdn\nclick @Text\ntype A new box",
    lambda s: shape(s[1], "A new box")["w"] > 100 and 'txBox="1"' in shape(s[1], "A new box")["xml"],
)
one(
    "an unused text box leaves nothing",
    "Pitch",
    "key pgdn\nclick @Text\nkey esc\nkey esc",
    lambda s: len(s[1]["shapes"]) == 2,
)
one(
    "shape with text",
    "Pitch",
    "key pgdn\nclick @Shape\nwait 0.1\nclick 284 175\ntype Inside",
    lambda s: 'prst="rect"' in shape(s[1], "Inside")["xml"],
)
one(
    "arrow",
    "Pitch",
    "key pgdn\nclick @Insert\nwait 0.1\nclick @Line\nwait 0.1\nclick @Arrow",
    lambda s: any(q["kind"] == "cxnSp" and "tailEnd" in q["xml"] for q in s[1]["shapes"]),
)
one(
    "table in the empty place",
    "Blank",
    "key ctrl+m\nclick @Insert\nwait 0.1\nclick @Table\nwait 0.1\nclick 335 205\ntype A1\nkey tab\ntype B1\nkey tab\ntype C1\nkey tab\nkey tab\ntype B2",
    lambda s: (
        s[1]["shapes"][-1]["xml"].count("<a:tr ") == 3
        and s[1]["shapes"][-1]["xml"].count("<a:gridCol ") == 4
        and near(s[1]["shapes"][-1]["w"], 848, 1)
    ),
    size=SIZE,
)
one(
    "chart with own numbers",
    "Blank",
    "key ctrl+m\nclick @Insert\nwait 0.1\nclick @Chart\nwait 0.1\nclick @Columns\nwait 0.1\nkey ctrl+a\ntype 77\nkey ctrl+enter",
    lambda s, z: "77" in z.read("ppt/charts/chart1.xml").decode() and "graphicFrame" in s[1]["xml"],
)
one(
    "picture from a dropped file",
    "Pitch",
    "key pgdn\ndrop ~/p.png\nwait 0.1",
    lambda s, z: (
        any(n.startswith("ppt/media/") for n in z.namelist())
        and any(q["kind"] == "pic" and near(q["w"] / q["h"], 1.5, 0.02) for q in s[1]["shapes"])
    ),
    files={"p.png": png()},
)
one(
    "a copied picture",
    "Pitch",
    "key pgdn\nsetclip ~/c.txt\nkey ctrl+v\nwait 0.1",
    lambda s, z: (
        any(n.startswith("ppt/media/") for n in z.namelist())
        and any(q["kind"] == "pic" and near(q["w"] / q["h"], 1.5, 0.02) for q in s[1]["shapes"])
    ),
    files={"c.txt": "vectra-files copy\n~/p.png", "p.png": png()},
)
one(
    "fill colour",
    "Pitch",
    P5 + f"{B}\nclick 787 90\nwait 0.1\nclick 692 207",
    lambda s: "srgbClr" in shape(s[4], "Test")["xml"].split("</a:prstGeom>")[1][:120],
)

# slides
one("new slide", "Pitch", "key ctrl+m", lambda s: len(s) == 7)
one(
    "delete a slide in the list",
    "Pitch",
    "click 96 280\nkey delete",
    lambda s: len(s) == 5 and s[1]["texts"][0] == "Our answer",
)
one(
    "drag a slide in the list",
    "Pitch",
    "drag 96 280 96 572",
    lambda s: (
        [q["texts"][0] for q in s][3:5] == ["How we get there", "The problem"]
        or [q["texts"][0] for q in s].index("The problem") > 2
    ),
)
one("duplicate a slide", "Pitch", "click 96 280\nkey ctrl+d", lambda s: len(s) == 7 and s[1]["texts"] == s[2]["texts"])
one(
    "design",
    "Pitch",
    "click 1007 460",
    lambda s, z: "Terminal" in z.read("ppt/theme/theme1.xml").decode() and s[0]["texts"][0] == "Name of your idea",
)
one(
    "layout",
    "Pitch",
    "key pgdn\nclick 987 597",
    lambda s: s[1]["texts"][0] == "The problem" and len(s[1]["shapes"]) == 3,
)
one(
    "change between slides, for all",
    "Pitch",
    "click 1146 177\nclick 1060 282\nclick 1065 550",
    lambda s: all("<p:transition" in q["xml"] for q in s),
)
one(
    "replace everywhere",
    "Pitch",
    "key ctrl+f\ntype the\nclick 539 175\ntype THE\nclick 758 175\nkey esc",
    lambda s: "THE market is growing" in s[3]["texts"],
    size=SIZE,
)
one(
    "link of an object",
    "Pitch",
    P5 + f"{B}\nkey ctrl+k\nwait 0.1\ntype example.com/a?b=1&c\nkey enter",
    lambda s: "https://example.com/a?b=1&amp;c" in s[4]["rels"] and "hlinkClick" in shape(s[4], "Test")["xml"],
)

# the slide show and the exports
case(
    "slides: the show follows keys and ends",
    "slides",
    ["--template=Pitch"],
    "key f5\nkey space\nkey right\nkey 5\nkey enter\nshot ~/five.png\nkey esc\nwait 0.1\nkey ctrl+shift+s\nwait 0.1\nkey enter\nwait 0.1",
    size=SIZE,
    check=lambda home, out: None if (home / "five.png").stat().st_size > 5000 else "no picture",
)
case(
    "slides: a link in the show",
    "slides",
    ["--template=Pitch"],
    P5
    + f"{B}\nkey ctrl+k\nwait 0.1\ntype https://example.com\nkey enter\nkey shift+f5\nclick 600 452\nwait 0.1\nkey esc",
    size=SIZE,
    said=["launch: browser 'https://example.com'"],
)


def pdf(home, out):
    b = (home / "Name of your idea.pdf").read_bytes()
    return (
        None
        if b.startswith(b"%PDF") and len(re.findall(rb"/Type\s*/Page\b", b)) == 6
        else f"{len(re.findall(rb'/Type */Page', b))} pages"
    )


case("slides: PDF", "slides", ["--template=Pitch"], "key ctrl+p\nwait 0.1\nkey enter\nwait 0.2", size=SIZE, check=pdf)
case(
    "slides: a slide as a picture",
    "slides",
    ["--template=Pitch"],
    "click 27 21\nwait 0.1\nclick @Save this slide as a picture\nwait 0.3",
    size=SIZE,
    check=lambda home, out: None if (home / "Pictures/Name of your idea.png").exists() else "no picture",
)
