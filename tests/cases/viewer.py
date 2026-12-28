# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Documents: a small PDF file is made here, changed in the window and looked at again with the PDF tools of the build machine."""

import io, os, re, shutil, struct, subprocess, tempfile, zlib

HAVE = all(shutil.which(x) for x in ("qpdf", "pdftotext", "pdfinfo"))
EXTRA = {"AURA_EXTRA": str(ROOT / "build/extra")}


def pdf(objects, root=1, info=None):
    o = b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n"
    at = {}
    for n in sorted(objects):
        at[n] = len(o)
        o += b"%d 0 obj\n" % n + objects[n] + b"\nendobj\n"
    x = len(o)
    o += b"xref\n0 %d\n0000000000 65535 f \n" % (max(at) + 1)
    for n in range(1, max(at) + 1):
        o += b"%010d 00000 n \n" % at[n]
    return o + b"trailer\n<</Size %d/Root %d 0 R%s>>\nstartxref\n%d\n%%%%EOF\n" % (
        max(at) + 1,
        root,
        b"/Info %d 0 R" % info if info else b"",
        x,
    )


def stream(s, more=b""):
    return b"<<%s/Length %d>>\nstream\n" % (more, len(s)) + s + b"\nendstream"


def book(pages=3):
    """pages 612 x 792 with a few lines, a table of contents, links, a form on page 2, a mark on page 3"""
    words = [
        "The first page has a quick brown fox.",
        "The second page is a form.",
        "The third page talks about foxes and lazy dogs.",
    ] + [f"Page number {i}" for i in range(4, pages + 1)]
    o = {
        1: b"<</Type/Catalog/Pages 2 0 R/Outlines 6 0 R/AcroForm<</Fields[20 0 R 21 0 R 22 0 R 23 0 R 24 0 R]/DR<</Font<</Helv 4 0 R>>>>/DA(/Helv 12 Tf 0 g)>>>>",
        2: b"<</Type/Pages/Count %d/Kids[%s]>>" % (pages, b" ".join(b"%d 0 R" % (100 + 2 * i) for i in range(pages))),
        3: b"<</Title(A small book)/Author(Vectra)/CreationDate(D:20261227120000Z)>>",
        4: b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>",
        5: b"<<>>",
        6: b"<</First 7 0 R/Last 9 0 R/Count 2>>",
        7: b"<</Title(Beginning)/Parent 6 0 R/Next 9 0 R/First 8 0 R/Last 8 0 R/Count 1/Dest[100 0 R/XYZ 0 792 0]>>",
        8: b"<</Title(The form)/Parent 7 0 R/Dest[102 0 R/Fit]>>",
        9: b"<</Title(The end)/Parent 6 0 R/Prev 7 0 R/Dest[104 0 R/XYZ 72 720 0]>>",
        10: b"<</Type/Annot/Subtype/Link/Rect[72 600 200 616]/Border[0 0 0]/Dest[104 0 R/XYZ 72 720 0]>>",
        11: b"<</Type/Annot/Subtype/Highlight/Rect[72 700 130 716]/QuadPoints[72 716 130 716 72 700 130 700]/C[1 .9 0]/T(Asha)/Contents(Look at this)/M(D:20261201101500Z)>>",
        20: b"<</Type/Annot/Subtype/Widget/FT/Tx/T(name)/TU(Your name)/Rect[150 640 400 660]/DA(/Helv 12 Tf 0 g)/P 102 0 R>>",
        21: b"<</Type/Annot/Subtype/Widget/FT/Tx/T(town)/V(Delhi)/Rect[150 610 400 630]/DA(/Helv 12 Tf 0 g)/P 102 0 R>>",
        22: b"<</Type/Annot/Subtype/Widget/FT/Btn/T(yes)/Rect[150 580 164 594]/AS/Off/AP<</N<</On 25 0 R/Off 26 0 R>>>>/P 102 0 R>>",
        23: b"<</Type/Annot/Subtype/Widget/FT/Ch/Ff 131072/T(fruit)/Opt[(Apple)(Mango)(Banana)]/V(Apple)/Rect[150 550 300 570]/DA(/Helv 12 Tf 0 g)/P 102 0 R>>",
        24: b"<</Type/Annot/Subtype/Widget/FT/Tx/Ff 4096/T(notes)/Rect[150 470 400 540]/DA(/Helv 12 Tf 0 g)/P 102 0 R>>",
        25: stream(b"0 0 14 14 re S 2 2 m 12 12 l 2 12 m 12 2 l S", b"/Type/XObject/Subtype/Form/BBox[0 0 14 14]"),
        26: stream(b"0 0 14 14 re S", b"/Type/XObject/Subtype/Form/BBox[0 0 14 14]"),
    }
    an = {0: b"/Annots[10 0 R]", 1: b"/Annots[20 0 R 21 0 R 22 0 R 23 0 R 24 0 R]", 2: b"/Annots[11 0 R]"}
    for i in range(pages):
        t = b"BT /F1 14 Tf 72 704 Td (%s) Tj ET" % words[i].encode()
        if i == 0:
            t += b"\nBT /F1 14 Tf 72 604 Td (Go to the end) Tj ET"
        o[100 + 2 * i] = (
            b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 4 0 R>>>>/Contents %d 0 R%s>>"
            % (101 + 2 * i, an.get(i, b""))
        )
        o[101 + 2 * i] = stream(t)
    for n in range(1, max(o)):
        o.setdefault(n, b"null")
    return pdf(o, info=3)


def png(w=60, h=40):
    raw = b"".join(b"\0" + b"\xe0\x30\x20" * w for _ in range(h))
    c = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    return (
        b"\x89PNG\r\n\x1a\n"
        + c(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + c(b"IDAT", zlib.compress(raw))
        + c(b"IEND", b"")
    )


def tool(*a, data=None):
    return subprocess.run(a, capture_output=True, input=data, timeout=30)


def text(b, *more):
    with tempfile.NamedTemporaryFile(suffix=".pdf") as f:
        f.write(b)
        f.flush()
        return tool("pdftotext", *more, "-layout", f.name, "-").stdout.decode(errors="replace")


def plain(b, *more):
    """the file with everything unpacked"""
    with tempfile.NamedTemporaryFile(suffix=".pdf") as f:
        f.write(b)
        f.flush()
        r = tool("qpdf", *more, "--qdf", "--object-streams=disable", f.name, "-")
        return r.stdout.decode("latin-1") if r.returncode in (0, 3) else "BROKEN " + r.stderr.decode()


def good(b):
    with tempfile.NamedTemporaryFile(suffix=".pdf") as f:
        f.write(b)
        f.flush()
        r = tool("qpdf", "--check", f.name)
        return None if r.returncode == 0 else r.stdout.decode()[-400:] + r.stderr.decode()[-400:]


def has(*words, no=(), pages=None):
    def f(b):
        e = good(b)
        if e:
            return e
        t = text(b)
        q = plain(b)
        for w in words:
            if w not in t and w not in q:
                return f"{w!r} is not in the file"
        for w in no:
            if w in t:
                return f"{w!r} is still in the file"
        if pages and t.count("\f") != pages:
            return f"{t.count(chr(12))} pages"

    return f


def each(*want):
    """the first words of every page"""

    def f(b):
        e = good(b)
        if e:
            return e
        got = [" ".join(p.split())[: len(w)] for p, w in zip(text(b).split("\f"), list(want) + [""] * 9)]
        return None if got[: len(want)] == list(want) and text(b).count("\f") == len(want) else f"pages: {got}"

    return f


def lists(*words, no=()):
    def f(b):
        t = b.decode(errors="replace")
        for w in words:
            if w not in t:
                return f"{w!r} is not in the window"
        for w in no:
            if w in t:
                return f"{w!r} is in the window"

    return f


def V(name, script, want=None, files=None, args=("~/book.pdf",), conf="1 1 1 1 0 0 200 1 1", **k):
    if not HAVE:
        return
    f = {"book.pdf": book(), ".config/aura/viewer": conf + "\n\n"}
    f.update(files or {})
    k.setdefault("limit", 90)
    case("viewer: " + name, "viewer", list(args), script, f, want, size="940x660", env=EXTRA, **k)


M = "click @more; "
V("a file is shown with its pages", "list l", {"l": lists("book.pdf", "page\t2", "/ 3")})
V(
    "the table of contents leads to its place",
    "click @Contents; click @The end; list l",
    {"l": lists("Beginning", "The form", "The end")},
    check=lambda h, o: (
        None if "\t3\n" in (h / "l").read_text() or "written\t3" in (h / "l").read_text() else "page 3 is not shown"
    ),
)
V(
    "a link leads to another page",
    "click 330 316; list l",
    check=lambda h, o: None if re.search(r"written\t3$", (h / "l").read_text(), re.M) else "the page has not changed",
)
V(
    "words are found",
    "key ctrl+f; type fox; list l; key enter; list m",
    {"l": lists("1 of 2", "Page 3", "lazy dogs"), "m": lists("2 of 2")},
)
V("whole words only", "key ctrl+f; type fox; click @Whole words; list l", {"l": lists("1 of 1")})
V("nothing is found", "key ctrl+f; type xylophone; list l", {"l": lists("Not found")})

# 612 points on 706 units of the window: x = 217 + 1.154 x, y = 104 + 1.154 (792 - y)
V("words are marked", "double 380 200; click @Highlight#2; key ctrl+s", {"book.pdf": has("/Highlight", "/QuadPoints")})
V("words are copied", "double 380 200; key ctrl+c; clip c", {"c": "page"})
V(
    "three clicks take the line",
    "double 380 200; click 380 200; key ctrl+c; clip c",
    {"c": "The first page has a quick brown fox."},
)
V(
    "a mark gets a comment",
    "double 380 200; click @Highlight and write a note; type Check this; key ctrl+s",
    {"book.pdf": has("/Highlight", "Check this")},
)
V(
    "writing on the page",
    "click @Write on the page; click 400 400; type Signed in Delhi; key ctrl+s",
    {"book.pdf": has("/FreeText", "Signed in Delhi")},
)
V(
    "text of two lines makes the box higher",
    "click @Write on the page; click 400 400; type One; key enter; type Two; key ctrl+s",
    check=lambda h, o: (lambda m: None if m and float(m[4]) - float(m[2]) > 30 else f"box {m and m.group(0)}")(
        re.search(
            r"/Rect \[\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)",
            plain((h / "book.pdf").read_bytes()).split("/FreeText")[0].rsplit("<<", 1)[-1]
            + plain((h / "book.pdf").read_bytes()).split("/FreeText")[1],
        )
    ),
)
V("a note", "click @Note; click 500 500; type Remember; key ctrl+s", {"book.pdf": has("/Subtype /Text", "Remember")})
V(
    "shapes and lines",
    "click @Rectangle; drag 300 300 400 350; key esc; click @Arrow; drag 450 300 560 380; key esc; click @Oval; drag 300 400 400 480; key ctrl+s",
    {"book.pdf": has("/Square", "/ClosedArrow", "/Circle")},
)
V(
    "the pen",
    "click @Pen; drag 300 300 400 350; drag 400 350 300 400; key ctrl+s",
    {"book.pdf": lambda b: None if plain(b).count("/Ink\n") == 2 else "not two drawings"},
)
V(
    "the eraser",
    "click @Rectangle; drag 300 300 400 350; key esc; click @Rub out notes and drawings; click 350 300; key ctrl+s",
    {"book.pdf": lambda b: "it is still there" if "/Square" in plain(b) else None},
)
V(
    "a stamp",
    "click @Stamp; click @Confidential; click 500 400; key ctrl+s",
    {"book.pdf": has("/Stamp", "/Confidential")},
)
V(
    "a stamp of one's own",
    "click @Stamp; click @Other words; type Paid by Asha; key enter; click 500 400; key ctrl+s",
    {"book.pdf": has("/Stamp", "PAID BY ASHA")},
)
V(
    "a signature",
    "click @Signature; drag 300 330 500 370; drag 500 330 350 380; click @Use it; click 500 500; key ctrl+s",
    {"book.pdf": has("/Ink"), ".config/aura/signatures": lambda b: None if len(b.split()) > 20 else "too short"},
)
V(
    "a picture on the page",
    "click @Picture; click @red.png; click @Open; click 500 400; key ctrl+s",
    {"book.pdf": has("/Stamp", "/Picture", "/Image")},
    {"red.png": png()},
)
V(
    "a note is moved with the mouse",
    "click @Rectangle; drag 300 300 400 350; drag 350 325 450 425; key ctrl+s",
    check=lambda h, o: (
        lambda r: None if r and abs(float(r[1]) - (400 - 217) / 1.154) < 4 else f"rect {r and r.group(0)}"
    )(
        re.search(
            r"/Rect \[\s*([\d.]+)",
            plain((h / "book.pdf").read_bytes()).split("/Square")[0].rsplit("/Rect", 1)[-1].join(["/Rect", ""]),
        )
    ),
)
V(
    "a note is deleted with the key",
    "click @Rectangle; drag 300 300 400 350; key delete; key ctrl+s; list l",
    {"l": lists("book.pdf")},
    check=lambda h, o: "it is there" if "/Square" in plain((h / "book.pdf").read_bytes()) else None,
)
V("notes in the side", "click @Notes; list l", {"l": lists("Look at this", "Asha", "Page 3")})
V("notes as text", "click @Notes; click @Copy all as text; clip c", {"c": "Page 3: Highlight (Asha): Look at this\n"})
V(
    "taken back and done again",
    "click @Rectangle; drag 300 300 400 350; key ctrl+z; key ctrl+z; key ctrl+y; key ctrl+s",
    {"book.pdf": has("/Square")},
)
V(
    "taken back",
    "click @Rectangle; drag 300 300 400 350; key esc; key ctrl+z; list l",
    {"l": lists("book.pdf", no=["• book.pdf"])},
)

V(
    "notes carry a name",
    M + "click @My name on notes…; type Ravi K; key enter; click @Note; click 500 500; type Remember; key ctrl+s",
    {"book.pdf": has("(Ravi K)"), ".config/aura/viewer": lists("Ravi K")},
)
V(
    "taken back after saving",
    "click @Rectangle; drag 300 300 400 350; key esc; key ctrl+s; key ctrl+z; key ctrl+s",
    check=lambda h, o: "it is there" if "/Square" in plain((h / "book.pdf").read_bytes()) else None,
)

V(
    "a form is filled in",
    "click @2; click 520 262; type Meera; key tab; type Pune; key enter; key ctrl+s",
    {"book.pdf": has("(Meera)", "(Pune)")},
)
V(
    "a check box and a choice",
    "click @2; click 405 334; click 480 365; click @Mango; key ctrl+s",
    {"book.pdf": lambda b: None if re.search(r"/AS /On", plain(b)) and "(Mango)" in plain(b) else "not filled in"},
)
V(
    "a choice with the keys",
    "click @2; click 520 297; key tab; key down; key down; key enter; key ctrl+s",
    {"book.pdf": has("(Banana)")},
)
V(
    "a field of several lines",
    "click @2; click 500 420; type One; key enter; type Two; key shift+tab; key ctrl+s",
    {"book.pdf": has("One\\nTwo")},
)
V(
    "the text of the page is changed",
    "click @Change text of the page; click 380 205; type A new first line; click @Change; key ctrl+s",
    {"book.pdf": has("A new first line", no=["quick brown"])},
)
V(
    "a line is deleted",
    "click @Change text of the page; click 380 205; click @Delete line; key ctrl+s",
    {"book.pdf": has("Go to the end", no=["quick brown"])},
)

O = M + "click @Put the pages in order…; "
V(
    "pages in another order",
    O + "drag 154 200 540 200; click @Done; key ctrl+s",
    {"book.pdf": each("The second page", "The third page", "The first page")},
)
V("a page is deleted", O + "click @2; key delete; key ctrl+s", {"book.pdf": each("The first page", "The third page")})
V("all but one", O + "key ctrl+a; key delete; list l", {"l": lists("one page at least")})
V("a page is turned", O + "click @1; key r; click @Done; key ctrl+s", {"book.pdf": has("/Rotate 90")})
V(
    "a page is doubled",
    O + "click @1; click @Double; key ctrl+s",
    {"book.pdf": each("The first page", "The first page", "The second page", "The third page")},
)
V(
    "an empty page",
    O + "click @1; click @Insert; click @An empty page; key ctrl+s",
    {
        "book.pdf": lambda b: (
            None if text(b).count("\f") == 4 and not text(b).split("\f")[1].strip() else "no empty second page"
        )
    },
)
V(
    "another file is inserted",
    O + "click @1; click @Insert; click @A file or document…; click @more.pdf; click @Open; key ctrl+s",
    {"book.pdf": lambda b: None if text(b).count("\f") == 7 else f"{text(b).count(chr(12))} pages"},
    {"more.pdf": book(4)},
)
V(
    "one page as a file",
    O + "click @3; click @Save as a file of their own; click @Save",
    {
        "book page 3.pdf": each("The third page"),
        "book.pdf": each("The first page", "The second page", "The third page"),
    },
)

V(
    "page numbers",
    M + "click @Headers, footers, page numbers…; click @Page numbers; click @Put them in; key ctrl+s",
    {"book.pdf": has("1 / 3", "3 / 3")},
)
V("a watermark", M + "click @Watermark…; type DRAFT; click @Put it in; key ctrl+s", {"book.pdf": has("DRAFT")})
V(
    "properties",
    M + "click @Properties…; list l; click @A small book; key ctrl+a; type Another title; click @Change; key ctrl+s",
    {"l": lists("27 December 2026", "Letter"), "book.pdf": has("Another title")},
)
V(
    "a password",
    M
    + "click @Save a protected or smaller copy…; click @A password is needed to open it; click @Password for reading; type tiger; click @Save a copy…; click @Save",
    check=lambda h, o: (
        None
        if tool("qpdf", "--password=tiger", "--check", str(h / "book protected.pdf")).returncode == 0
        and tool("qpdf", "--check", str(h / "book protected.pdf")).returncode != 0
        else "the password is not right"
    ),
)
V(
    "only some things are allowed",
    M
    + "click @Save a protected or smaller copy…; click @Only some things are allowed; click @Password for everything else; type lion; click @Save a copy…; click @Save",
    check=lambda h, o: (lambda t: None if re.search(r"Encrypted:\s+yes.*print:yes copy:yes change:no", t) else t)(
        tool("pdfinfo", str(h / "book protected.pdf")).stdout.decode()
    ),
)
V(
    "a page turned at a fixed size is painted",  # it has another width then: this never came to an end
    "key ctrl+1; wait 0.2; key ctrl+r; wait 0.3; list l; key ctrl+r; wait 0.3",
    {"l": lists("book.pdf")},
)
V(
    "notes become a part of the pages",
    M
    + "click @Save a protected or smaller copy…; click @Notes and forms become a part of the pages; click @Save a copy…; click @Save; list l",
    {
        "book copy.pdf": lambda b: good(b) or ("notes are left" if "/Highlight" in plain(b) else None),
        "l": lists("book.pdf", no=["• book.pdf"]),
    },
)


def locked():
    with tempfile.TemporaryDirectory() as d:
        open(d + "/a.pdf", "wb").write(book())
        tool("qpdf", "--encrypt", "tiger", "lion", "256", "--modify=none", "--", d + "/a.pdf", d + "/b.pdf")
        return open(d + "/b.pdf", "rb").read()


if HAVE:
    L = {"locked.pdf": locked()}
    V(
        "a locked file asks",
        "list l; type wolf; key enter; list m; type tiger; key enter; list n",
        {"l": lists("This file is protected"), "m": lists("That is not the password"), "n": lists("page\t2")},
        L,
        args=("~/locked.pdf",),
    )
    V(
        "what the author does not allow",
        "type tiger; key enter; click @Rectangle; click 400 300; list l; type lion; key enter; drag 300 300 400 350; key ctrl+s",
        {"l": lists("The author of this file does not allow that")},
        L,
        args=("~/locked.pdf",),
        check=lambda h, o: (
            None if "/Square" in plain((h / "locked.pdf").read_bytes(), "--password=lion") else "no rectangle"
        ),
    )

V(
    "pictures of the pages",
    M + "click @Export as pictures or text…; click @150 dots; click @72 dots; click @Choose a folder…; click @Choose",
    check=lambda h, o: (
        lambda l: (
            None
            if len(l) == 3 and all(open(x, "rb").read(24)[16:] == struct.pack(">II", 612, 792) for x in l)
            else str(l)
        )
    )(sorted(str(x) for x in h.glob("book-*.png"))),
)
V(
    "JPEG pictures of one page",
    M
    + "click @Export as pictures or text…; click @JPEG pictures; click @All, or; type 2; click @Choose a folder…; click @Choose",
    check=lambda h, o: (
        None
        if [x.name for x in h.glob("*.jpg")] == ["book-2.jpg"]
        and (h / "book-2.jpg").read_bytes()[:3] == b"\xff\xd8\xff"
        else "no picture"
    ),
)
V(
    "the text of all pages",
    M + "click @Export as pictures or text…; click @Text; click @Choose a folder…; click @Choose",
    {
        "book.txt": lambda b: (
            None if b.count(b"\f") == 2 and b"quick brown fox" in b and b"lazy dogs" in b else repr(b[:200])
        )
    },
)

V(
    "an empty document",
    "click @Empty document; click @Write on the page; click 500 300; type Hello; key ctrl+s; click @Save",
    {"New document.pdf": has("Hello", pages=1)},
    args=(),
)
V(
    "files are joined",
    "click @Join files; click @book.pdf; click @Open; click @Insert; click @A file or document…; click @more.pdf; click @Open; key ctrl+s; click @Save",
    {"Joined.pdf": lambda b: good(b) or (None if text(b).count("\f") == 7 else "not 7 pages"), "book.pdf": book()},
    {"more.pdf": book(4)},
    args=(),
)
V(
    "a picture becomes a PDF file",
    "click @Pictures to PDF; click @red.png; click @Open; key ctrl+s; click @Save",
    check=lambda h, o: (lambda l: None if l and "/Image" in plain(open(l[0], "rb").read()) else str(l))(
        [str(x) for x in h.glob("*.pdf") if x.name != "book.pdf"]
    ),
    files={"red.png": png()},
    args=(),
)
V(
    "files read lately",
    "list l; click @book.pdf; list m",
    {"l": lists("page 2"), "m": lists("page\t1", "written\t2")},
    {".config/aura/viewer-recent": "1 ~/book.pdf\n"},
    args=(),
)
V(
    "no PDF file",
    "list l",
    {"l": lists("Vectra Documents", "Open a file")},
    {"bad.pdf": "this is not a PDF file at all"},
    args=("~/bad.pdf",),
)
V("on the whole screen", "key f5; key space; list l; key esc; list m", {"l": lists("2 / 3"), "m": lists("written\t2")})
V(
    "two pages in a row, dark",
    M + "click @Two pages in a row; " + M + "click @Dark pages; list l",
    {".config/aura/viewer": lambda b: None if b.split()[3] == b"2" and b.split()[5] == b"1" else repr(b)},
)
V("a page by its number", "click @/ 3; list l", {"l": lists("/ 3")})
