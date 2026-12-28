# SPDX-License-Identifier: GPL-3.0-or-later
# The converter, on its command line. The sources are made here, the results are read with the libraries of Python.
import io, re, struct, zipfile, zlib

NS = " ".join(
    f'xmlns:{k}="urn:oasis:names:tc:opendocument:xmlns:{v}:1.0"'
    for k, v in dict(
        office="office",
        style="style",
        text="text",
        table="table",
        draw="drawing",
        presentation="presentation",
        chart="chart",
    ).items()
) + (
    ' xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0" xmlns:svg="urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0"'
    ' xmlns:xlink="http://www.w3.org/1999/xlink"'
)


def png(w, h, f):
    """f(x, y) -> (r, g, b)"""
    raw = b"".join(b"\0" + b"".join(bytes(f(x, y)) for x in range(w)) for y in range(h))
    k = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (
        b"\x89PNG\r\n\x1a\n"
        + k(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + k(b"IDAT", zlib.compress(raw))
        + k(b"IEND", b"")
    )


def pixels(b):
    """w, h, at(x, y) -> (r, g, b) of a PNG file with 8 bits, not interlaced"""
    w, h, bits, kind, _, _, lace = struct.unpack(">IIBBBBB", b[16:29])
    assert bits == 8 and not lace, f"a PNG with {bits} bits"
    n = {0: 1, 2: 3, 4: 2, 6: 4, 3: 1}[kind]
    data, pal, i = b"", b"", 8
    while i < len(b):
        l, t = struct.unpack(">I4s", b[i : i + 8])
        if t == b"IDAT":
            data += b[i + 8 : i + 8 + l]
        if t == b"PLTE":
            pal = b[i + 8 : i + 8 + l]
        i += l + 12
    raw, rows, up = zlib.decompress(data), [], bytes(w * n)
    for y in range(h):
        f, line = raw[y * (w * n + 1)], bytearray(raw[y * (w * n + 1) + 1 : (y + 1) * (w * n + 1)])
        for x in range(w * n):
            a, c = (line[x - n], up[x - n]) if x >= n else (0, 0)
            u = up[x]
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + u) & 255
            elif f == 3:
                line[x] = (line[x] + (a + u) // 2) & 255
            elif f == 4:
                p = a + u - c
                q = min((abs(p - a), 0, a), (abs(p - u), 1, u), (abs(p - c), 2, c))[2]
                line[x] = (line[x] + q) & 255
        up = bytes(line)
        rows.append(up)

    def at(x, y):
        v = rows[int(y)][int(x) * n : int(x) * n + n]
        return tuple(pal[v[0] * 3 : v[0] * 3 + 3]) if kind == 3 else tuple(v[:3]) if n > 2 else (v[0],) * 3

    return w, h, at


def pack(kind, parts):
    o = io.BytesIO()
    with zipfile.ZipFile(o, "w") as z:
        z.writestr("mimetype", "application/vnd.oasis.opendocument." + kind)
        man = "".join(f'<manifest:file-entry manifest:full-path="{n}" manifest:media-type=""/>' for n in parts)
        z.writestr(
            "META-INF/manifest.xml",
            f'<manifest:manifest xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0"><manifest:file-entry manifest:full-path="/" manifest:media-type="application/vnd.oasis.opendocument.{kind}"/>{man}</manifest:manifest>',
        )
        for n, b in parts.items():
            z.writestr(n, b, zipfile.ZIP_DEFLATED)
    return o.getvalue()


def odp(styles, pages, more=None, common="", master=""):
    """a presentation of 960 x 540 points; styles: automatic ones of the pages"""
    s = f"""<office:document-styles {NS} office:version="1.3"><office:styles><style:style style:name="standard" style:family="graphic"><style:graphic-properties draw:stroke="solid" svg:stroke-color="#3465a4" draw:fill="solid" draw:fill-color="#729fcf"/><style:text-properties fo:font-size="18pt" fo:color="#000000"/></style:style>{common}</office:styles><office:automatic-styles><style:page-layout style:name="PM1"><style:page-layout-properties fo:page-width="960pt" fo:page-height="540pt"/></style:page-layout><style:style style:name="Mdp1" style:family="drawing-page"><style:drawing-page-properties draw:fill="solid" draw:fill-color="#ffffff"/></style:style></office:automatic-styles><office:master-styles><style:master-page style:name="Plain" style:page-layout-name="PM1" draw:style-name="Mdp1">{master}</style:master-page></office:master-styles></office:document-styles>"""
    c = f'<office:document-content {NS} office:version="1.3"><office:automatic-styles>{styles}</office:automatic-styles><office:body><office:presentation>{pages}</office:presentation></office:body></office:document-content>'
    return pack("presentation", {"content.xml": c, "styles.xml": s, **(more or {})})


def style(name, props, kind="graphic", parent="standard", more=""):
    return f'<style:style style:name="{name}" style:family="{kind}" style:parent-style-name="{parent}"><style:{kind}-properties {props}/>{more}</style:style>'


def near(a, b, by=40):
    return all(abs(p - q) <= by for p, q in zip(a, b))


RED, GREEN, BLUE, YELLOW, WHITE = (230, 20, 20), (20, 170, 40), (20, 60, 220), (250, 220, 30), (255, 255, 255)
FOUR = png(80, 40, lambda x, y: (RED if x < 40 else GREEN) if y < 20 else (BLUE if x < 40 else YELLOW))


def look(marks, w=960, h=540):
    """marks: (x, y, colour) in points"""

    def check(b):
        pw, ph, at = pixels(b)
        if abs(pw / ph - w / h) > 0.01:
            return f"{pw} x {ph}"
        for x, y, c in marks:
            got = at(x * pw / w, y * ph / h)
            if not near(got, c):
                return f"{got} instead of {c} at {x}, {y}"

    return check


def convert(name, src, body, kind, want, args=(), more=None, **k):
    f = f"out.{kind}"
    case(
        "converter: " + name,
        "converter",
        ["--to", kind, "--out", "~/" + f, *args, "~/" + src],
        "",
        files={src: body, **(more or {})},
        want={f: want},
        **k,
    )


# ---- OpenDocument slides ------------------------------------------------------------------------------
# half of the picture (right part), turned by 90 degrees clockwise: 100 x 200 points around 400, 200
TURNED = odp(
    style("gr1", 'draw:stroke="none" draw:fill="none" fo:clip="rect(0pt 0pt 0pt 30pt)"')
    + style("gr2", 'draw:stroke="none" draw:fill="none" style:mirror="horizontal"')
    + style("gr3", 'draw:stroke="none" draw:fill="none" draw:image-opacity="50%"'),
    '<draw:page draw:name="page1" draw:master-page-name="Plain">'
    '<draw:frame draw:style-name="gr1" svg:width="200pt" svg:height="100pt" draw:transform="rotate (-1.5707963) translate (450pt 100pt)"><draw:image xlink:href="Pictures/a.png"/></draw:frame>'
    '<draw:frame draw:style-name="gr2" svg:x="600pt" svg:y="100pt" svg:width="200pt" svg:height="100pt"><draw:image xlink:href="Pictures/a.png"/></draw:frame>'
    '<draw:frame draw:style-name="gr3" svg:x="600pt" svg:y="300pt" svg:width="200pt" svg:height="100pt"><draw:image xlink:href="Pictures/a.png"/></draw:frame>'
    "</draw:page>",
    {"Pictures/a.png": FOUR},
)
half = lambda c: tuple((v + 255) // 2 for v in c)
SEEN = [
    (425, 120, GREEN),
    (425, 280, GREEN),
    (375, 120, YELLOW),
    (375, 280, YELLOW),
    (340, 200, WHITE),
    (460, 200, WHITE),
    (400, 90, WHITE),
    (400, 310, WHITE),
    (650, 125, GREEN),
    (750, 125, RED),
    (650, 175, YELLOW),
    (750, 175, BLUE),
    (650, 325, half(RED)),
    (750, 375, half(YELLOW)),
]
convert("a turned, cropped picture", "a.odp", TURNED, "png", look(SEEN), ["--dpi", "96"])
for way in ("pptx", "odp"):  # and the same after a trip through another file
    case(
        f"converter: a turned, cropped picture as {way}",
        "converter",
        ["--to", way, "--out", f"~/b.{way}", "~/a.odp"],
        "",
        files={"a.odp": TURNED},
        want={
            f"b.{way}": (
                lambda b: (
                    None
                    if b'rot="5400000"' in (x := zipfile.ZipFile(io.BytesIO(b)).read("ppt/slides/slide1.xml"))
                    and re.search(rb'<a:srcRect [^>]*l="(49|50)\d\d\d"', x)
                    and b'flipH="1"' in x
                    and b'<a:alphaModFix amt="50000"/>' in x
                    else x.decode()[:3000]
                )
            )
            if way == "pptx"
            else (
                lambda b: (
                    None
                    if re.search(r"rotate \(-1\.570", x := zipfile.ZipFile(io.BytesIO(b)).read("content.xml").decode())
                    and 'fo:clip="rect(' in x
                    and 'style:mirror="horizontal"' in x
                    and 'draw:image-opacity="50%"' in x
                    else x[:3000]
                )
            )
        },
    )


# ---- files of Office 97, made by LibreOffice (tests/files) ----------------------------------------------
import gzip


def old(kind):
    return gzip.decompress((ROOT / "tests" / "files" / f"old.{kind}.gz").read_bytes())


def has(*need):
    """a file that contains all of these"""

    def check(b):
        t = b.decode("utf-8", "replace")
        return next((f"{n!r} is missing: {t[:900]}" for n in need if n not in t), None)

    return check


def part(name, *need, absent=()):
    """a part of a zipped document that contains all of these"""

    def check(b):
        x = zipfile.ZipFile(io.BytesIO(b)).read(name).decode()
        for n in need:
            if not re.search(n, x):
                return f"{n!r} is missing in {name}: {x[:1500]}"
        for n in absent:
            if re.search(n, x):
                return f"{n!r} is in {name}"

    return check


convert(
    "an old Word file as docx",
    "o.doc",
    old("doc"),
    "docx",
    part(
        "word/document.xml",
        "Quarterly report",
        r"<w:b/>(?:(?!</w:r>).)*up by 12 %",
        r'<w:color w:val="C02020"/>',
        "<w:tbl>.*Delhi.*4711.*</w:tbl>",
        "<w:numPr>.*Bring the samples",
    ),
)
convert("its header", "o.doc", old("doc"), "docx", part("word/header1.xml", "Vectra test page"))
convert(
    "an old Word file as text",
    "o.doc",
    old("doc"),
    "txt",
    has("Quarterly report", "Sales went up by 12 % since spring.", "- Bring the samples"),
)
convert(
    "an old Word file as OpenDocument",
    "o.doc",
    old("doc"),
    "odt",
    part("content.xml", "Quarterly report", "<table:table .*Delhi", "Vectra test page|Bring the samples"),
)
convert(
    "an old Excel file as xlsx",
    "o.xls",
    old("xls"),
    "xlsx",
    lambda b: (
        part("xl/worksheets/sheet1.xml", "<f>B2\\*C2</f><v>50</v>", "<f>SUM\\(D2:D3\\)</f><v>170</v>")(b)
        or part("xl/workbook.xml", 'name="Stock"', 'name="Notes"')(b)
    ),
)
convert("an old Excel file as csv", "o.xls", old("xls"), "csv", has("Item,Count,Price,Sum", "Chair,3,40,120"))
convert(
    "an old Excel file as ods",
    "o.xls",
    old("xls"),
    "ods",
    part("content.xml", 'table:name="Stock"', r'table:formula="of:=SUM\(\[\.D2:\.D3\]\)"'),
)
convert(
    "an old PowerPoint file as pptx",
    "o.ppt",
    old("ppt"),
    "pptx",
    lambda b: (
        part("ppt/slides/slide1.xml", "Plans for spring", "New shop in Pune", 'lvl="1".*More staff')(b)
        or part("ppt/slides/slide2.xml", 'val="E02020"', "2060E0")(b)
    ),
)
case(
    "converter: an old PowerPoint file as pictures",
    "converter",
    ["--to", "png", "--dpi", "50", "--out", "~/", "~/o.ppt"],
    "",
    files={"o.ppt": old("ppt")},
    check=lambda h, o: (
        look([(150, 120, (224, 32, 32)), (480, 280, (32, 96, 224)), (30, 500, WHITE)], 720, 540)(
            sorted(h.glob("o*.png"))[1].read_bytes()
        )
        if len(list(h.glob("o*.png"))) == 2
        else str(sorted(h.iterdir()))
    ),
)


# ---- drawings of Windows --------------------------------------------------------------------------------
def wmf(*records):
    """a drawing of 400 x 200 units, 100 to an inch; records: (number, words)"""
    o = b"".join(
        struct.pack("<IH", 3 + len(w), f) + struct.pack(f"<{len(w)}H", *(v & 0xFFFF for v in w))
        for f, *w in [*records, (0,)]
    )
    return (
        struct.pack("<IHhhhhHIH", 0x9AC6CDD7, 0, 0, 0, 400, 200, 100, 0, 0)
        + struct.pack("<HHHIHIH", 1, 9, 0x300, 9 + len(o) // 2, 8, 50, 0)
        + o
    )


col = lambda r, g, b: (r | g << 8, b)
DRAWN = wmf(
    (0x020B, 0, 0),
    (0x020C, 200, 400),
    (0x02FA, 5, 0, 0, 0, 0),  # no line
    (0x02FC, 0, *col(224, 32, 32), 0),
    (0x02FC, 0, *col(32, 96, 224), 0),
    (0x012D, 0),
    (0x012D, 1),
    (0x041B, 90, 190, 10, 10),  # a rectangle from 10, 10 to 190, 90
    (0x001E,),
    (0x0416, 200, 300, 0, 200),  # only the left half of the ellipse
    (0x012D, 2),
    (0x0418, 180, 390, 20, 210),
    (0x0127, 0xFFFF),
    (0x0324, 3, 20, 110, 180, 110, 100, 190),  # a triangle in red again
)
MARKS = [
    (50, 50, (224, 32, 32)),
    (250, 100, (32, 96, 224)),
    (350, 100, WHITE),
    (100, 130, (224, 32, 32)),
    (25, 180, WHITE),
    (195, 50, WHITE),
]


convert("a WMF drawing as a picture", "d.wmf", DRAWN, "jpg", lambda b: None if b[:2] == b"\xff\xd8" else "no JPEG file")
convert("a WMF drawing on a page", "d.wmf", DRAWN, "pdf", has("/Image"), ["--paper", "picture"])


def zipped(parts):
    o = io.BytesIO()
    with zipfile.ZipFile(o, "w") as z:
        for n, b in parts.items():
            z.writestr(n, b)
    return o.getvalue()


WITH_WMF = {
    "[Content_Types].xml": '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="xml" ContentType="application/xml"/><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="wmf" ContentType="image/x-wmf"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>',
    "_rels/.rels": '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="r1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>',
    "word/_rels/document.xml.rels": '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="p1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="media/image1.wmf"/></Relationships>',
    "word/media/image1.wmf": DRAWN,
    "word/document.xml": '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture"><w:body><w:p><w:r><w:drawing><wp:inline><wp:extent cx="3657600" cy="1828800"/><wp:docPr id="1" name="d"/><a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/picture"><pic:pic><pic:nvPicPr><pic:cNvPr id="1" name="d"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed="p1"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x="0" y="0"/><a:ext cx="3657600" cy="1828800"/></a:xfrm></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r></w:p><w:sectPr><w:pgSz w:w="11906" w:h="16838"/><w:pgMar w:top="1440" w:right="1440" w:bottom="1440" w:left="1440" w:header="708" w:footer="708" w:gutter="0"/></w:sectPr></w:body></w:document>',
}
convert(
    "a WMF drawing in a document",
    "d.docx",
    zipped(WITH_WMF),
    "png",
    # 288 x 144 points at 72, 72 of a page of A4
    look([(72 + x * 0.72, 72 + y * 0.72, c) for x, y, c in MARKS], 595.3, 841.9),
    ["--dpi", "96"],
)

# ---- the window -----------------------------------------------------------------------------------------
MD = b"# Notes\n\nSome **bold** words.\n"
CSV = b"Name,Amount\nLamp,4\nChair,3\n"
case(
    "converter window: two files become PDF files",
    "converter",
    ["~/a.md", "~/b.csv"],
    "wait 0.5\nclick @Convert 2 files\nwait 4\nlist ~/l",
    files={"a.md": MD, "b.csv": CSV},
    want={"a.pdf": has("%PDF-"), "b.pdf": has("%PDF-"), "l": has("written\ta.pdf", "written\tb.pdf", "button\tOpen")},
)
case(
    "converter window: another kind, and what cannot become it",
    "converter",
    ["~/a.md", "~/p.png"],
    "wait 0.5\nclick @XLSX\nlist ~/l\nclick @Convert\nwait 3\nclick @DOCX\nclick @Convert 2 files\nwait 4",
    files={"a.md": b"| A | B |\n|---|---|\n| 1 | 2 |\n", "p.png": FOUR},
    want={
        "a.xlsx": lambda b: None if b[:2] == b"PK" else "no workbook",
        "a.docx": lambda b: None if b[:2] == b"PK" else "no document",
        "p.docx": lambda b: None if b[:2] == b"PK" else "no document",
        "l": has("cannot become Excel workbook"),
    },
)
case(
    "converter window: all files become one",
    "converter",
    ["~/a.md", "~/b.csv", "~/p.png"],
    "wait 0.5\nclick @All files become one\nclick @Convert 3 files\nwait 5\nlist ~/l",
    files={"a.md": MD, "b.csv": CSV, "p.png": FOUR},
    want={
        "a.pdf": lambda b: None if len(re.findall(rb"/Type ?/Page\b", b)) >= 3 or b"/ObjStm" in b else "not all pages"
    },
    check=lambda h, o: "more files than one" if (h / "b.pdf").exists() else None,
)
case(
    "converter window: a file is dropped, a wrong one is refused",
    "converter",
    [],
    "wait 0.3\ndrop ~/x.bin\nwait 0.2\nlist ~/l1\ndrop ~/a.md\nwait 0.2\nclick @RTF\nclick @Convert\nwait 3\nlist ~/l2",
    files={"x.bin": bytes(range(256)) * 9, "a.md": MD},
    want={"a.rtf": has("{\\rtf", "bold"), "l1": has("is no document or picture"), "l2": has("written\ta.rtf")},
)
