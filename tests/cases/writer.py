# SPDX-License-Identifier: GPL-3.0-or-later
# Writer. Most cases edit a Markdown file, because the result can be read here.
import io, re, zipfile, zlib, struct


def docx(*wanted, absent=()):
    """a function that looks into word/document.xml; every part of the package has to be well-formed"""

    def check(data):
        import xml.dom.minidom

        z = zipfile.ZipFile(io.BytesIO(data))
        if z.testzip():
            return "damaged package"
        for n in z.namelist():
            if n.endswith((".xml", ".rels")):
                xml.dom.minidom.parseString(z.read(n))
        t = z.read("word/document.xml").decode()
        for w in wanted:
            if not re.search(w, t):
                return f"{w} is missing in {t[-1500:]}"
        for w in absent:
            if re.search(w, t):
                return f"{w} should not be in {t[-1500:]}"

    return check


def make_docx(body, extra=None, rels=""):
    W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(
            "[Content_Types].xml", '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>'
        )
        z.writestr(
            "_rels/.rels",
            '<Relationships xmlns="x"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>',
        )
        z.writestr("word/_rels/document.xml.rels", f'<Relationships xmlns="x">{rels}</Relationships>')
        z.writestr("word/document.xml", f'<?xml version="1.0"?><w:document {W}><w:body>{body}</w:body></w:document>')
        for k, v in (extra or {}).items():
            z.writestr(k, v)
    return b.getvalue()


def png(w, h):
    def part(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))

    return (
        b"\x89PNG\r\n\x1a\n"
        + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + part(b"IDAT", zlib.compress((b"\0" + b"\x20\x60\xc0" * w) * h))
        + part(b"IEND", b"")
    )


def md(name, script, before, after, **k):
    case(
        "writer: " + name,
        "writer",
        ["~/a.md"],
        script + "\nkey ctrl+s\nwait 0.1",
        {"a.md": before},
        {"a.md": after},
        **{"size": "1000x712", **k},
    )


md(
    "nothing changes when a file is saved",
    "key end\ntype x\nkey backspace",
    "# One\n\nText with *italic*, **bold** and `code`.\n\n- a\n    - b\n- c\n\n1. x\n2. y\n\n> quote\n\n```\nint a;\n\nb\n```\n\n| A | B |\n|---|---|\n| 1 | 2 |\n\n---\n\nend\n\n",
    "# One\n\nText with *italic*, **bold** and `code`.\n\n- a\n    - b\n- c\n\n1. x\n2. y\n\n> quote\n\n```\nint a;\n\nb\n```\n\n| A   | B   |\n| --- | --- |\n| 1   | 2   |\n\n---\n\nend\n",
)
md(
    "signs at the start of a line make headings and lists",
    "type # Title\nkey enter\ntype Some\nkey space\nkey ctrl+b\ntype bold\nkey ctrl+b\nkey space\ntype text\nkey enter\ntype - one\nkey enter\nkey tab\ntype two\nkey enter\nkey enter\nkey enter\ntype 1. first\nkey enter\ntype second\nkey enter\nkey enter\ntype > said",
    "",
    "# Title\n\nSome **bold** text\n\n- one\n    - two\n\n1. first\n2. second\n\n> said\n",
)
md(
    "undo and redo",
    "key end\nkey space\ntype more\nkey ctrl+1\nkey ctrl+z\nkey ctrl+z\nkey ctrl+y",
    "text\n",
    "text more\n",
)
md(
    "a look for the selected word",
    "key shift+ctrl+right\nkey ctrl+b\nkey ctrl+right\nkey shift+ctrl+right\nkey ctrl+i",
    "one two three\n",
    "**one** two *three*\n",
)
md(
    "cut and paste keep the look",
    "key shift+end\nkey ctrl+x\nkey down\nkey end\nkey ctrl+v",
    "**bold** x\n\nend \n",
    "endbold** x\n".replace("endbold**", "end**bold**"),
)
md(
    "replace everything",
    "key ctrl+h\ntype cat\nkey tab\nkey tab\nkey tab\nkey tab\ntype dog\nclick 757 174\nwait 0.1",
    "cat and Cat\n\n| cat | x |\n|---|---|\n| y | bobcat |\n",
    "dog and dog\n\n| dog | x      |\n| --- | ------ |\n| y   | bobdog |\n",
)
md(
    "tab in the last cell adds a row",
    "key ctrl+end\nkey up\nkey tab\nkey tab\ntype new\nkey tab\ntype er",
    "| a | b |\n|---|---|\n| c | d |\n",
    "| a   | b   |\n| --- | --- |\n| c   | d   |\n| new | er  |\n",
)
md(
    "a link",
    "key ctrl+a\nkey ctrl+k\nwait 0.1\nkey ctrl+a\ntype example.com/x\nkey enter\nwait 0.1",
    "site\n",
    "[site](https://example.com/x)\n",
)
md("a check box is ticked with the mouse", "click 160 240", "- [ ] a\n- [ ] b\n", "- [x] a\n- [ ] b\n")
md(
    "paragraphs are joined and split",
    "key down\nkey backspace\nkey end\nkey left\nkey enter",
    "one\n\ntwo\n",
    "onetw\n\no\n",
)
md(
    "links to pictures that are not there stay links to pictures",
    "key end\ntype x\nkey backspace",
    "a\n\n[![Build](https://img.example/b.svg)](https://ci.example/run) ![Cover](https://img.example/c.png) ![here](no/such.png)\n",
    "a\n\n[![Build](https://img.example/b.svg)](https://ci.example/run) ![Cover](https://img.example/c.png) ![here](no/such.png)\n",
)
md(
    "lists keep their numbers",
    "key end\ntype x\nkey backspace",
    "a\n\n5. five\n6. six\n\n    below six\n\n7. seven\n    1. one\n\ntext\n\n1) one\n2) two\n",
    "a\n\n5. five\n6. six\n\n    below six\n\n7. seven\n    1. one\n\ntext\n\n1. one\n2. two\n",
)
md("letters outside of English", "key end\ntype äöü ß € 日本\nkey backspace", "a\n", "aäöü ß € 日\n")
case(
    "writer: plain text stays plain",
    "writer",
    ["~/a.txt"],
    "key ctrl+end\nkey enter\ntype three\nkey ctrl+s\nwait 0.1",
    {"a.txt": "one\n\n  two\n"},
    {"a.txt": "one\n\n  two\nthree\n"},
)
case(
    "writer: save as docx",
    "writer",
    ["~/a.md"],
    "key ctrl+shift+s\nwait 0.2\nkey ctrl+a\ntype new\nkey enter\nwait 0.2",
    {"a.md": "# Head\n\nx **y** [l](http://e.org)\n\n- p\n- q\n\n|A|B|\n|-|-|\n|1|2|\n"},
    {"new.docx": docx('w:val="Heading1"', "<w:b/>.*>y<", "<w:hyperlink", "<w:numId", "<w:tbl>.*>A<.*>2<.*</w:tbl>")},
)
case(
    "writer: page break and undo in docx",
    "writer",
    ["~/a.docx"],
    "key ctrl+end\nkey ctrl+enter\ntype next page\nkey ctrl+s\nwait 0.1",
    {"a.docx": make_docx("<w:p><w:r><w:t>first</w:t></w:r></w:p>")},
    {"a.docx": docx(">first<", "<w:pageBreakBefore/>.*>next page<")},
)
case(
    "writer: what cannot be kept is asked first",
    "writer",
    ["~/a.docx"],
    "key end\ntype !\nkey ctrl+s\nwait 0.1\nkey esc\nwait 0.1",
    {"a.docx": make_docx('<w:p><w:r><w:t>note</w:t></w:r><w:r><w:footnoteReference w:id="2"/></w:r></w:p>')},
    check=lambda h, o: (
        None
        if b"footnoteReference" in zipfile.ZipFile(h / "a.docx").read("word/document.xml")
        else "the file was overwritten"
    ),
)
case(
    "writer: fields, tabs and joined cells of docx",
    "writer",
    ["~/a.docx"],
    "key ctrl+shift+s\nwait 0.2\nkey ctrl+a\ntype b.md\nkey enter\nwait 0.2",
    {
        "a.docx": make_docx(
            '<w:tbl><w:tblGrid><w:gridCol w:w="2000"/><w:gridCol w:w="2000"/></w:tblGrid><w:tr><w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr><w:p><w:r><w:t>wide</w:t></w:r></w:p></w:tc></w:tr><w:tr><w:tc><w:p><w:r><w:t>l</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>r</w:t></w:r></w:p></w:tc></w:tr></w:tbl><w:p><w:r><w:t>see </w:t></w:r><w:hyperlink r:id="k"><w:r><w:t>here</w:t></w:r></w:hyperlink><w:del><w:r><w:delText>gone</w:delText></w:r></w:del></w:p>',
            rels='<Relationship Id="k" Target="https://e.org/" TargetMode="External"/>',
        )
    },
    {"b.md": "| wide |     |\n| ---- | --- |\n| l    | r   |\n\nsee [here](https://e.org/)\n"},
)
case(
    "writer: PDF with title, links and outline",
    "writer",
    ["~/a.md"],
    "key ctrl+p\nwait 0.2\nkey enter\nwait 0.4",
    {"a.md": "# Chapter\n\n[x](https://e.org/)\n"},
    {
        "a.pdf": lambda b: (
            None
            if b.startswith(b"%PDF-1.") and b"/Outlines" in b and b"e.org" in b and b.rstrip().endswith(b"%%EOF")
            else "not the PDF that was expected"
        )
    },
)
case(
    "writer: a picture is dropped",
    "writer",
    ["~/a.docx"],
    "drop ~/p.png\nwait 0.1\nkey ctrl+s\nwait 0.1",
    {"a.docx": make_docx("<w:p/>"), "p.png": png(40, 30)},
    {"a.docx": docx('<a:blip r:embed="rIdP0"/>', 'cx="381000" cy="285750"')},
)
case(
    "writer: a copied picture is pasted",
    "writer",
    ["~/a.docx"],
    "setclip ~/c.txt\nkey ctrl+v\nwait 0.1\nkey ctrl+s\nwait 0.1",
    {"a.docx": make_docx("<w:p/>"), "p.png": png(40, 30), "c.txt": "vectra-files copy\n~/p.png"},
    {"a.docx": docx('<a:blip r:embed="rIdP0"/>', 'cx="381000" cy="285750"')},
)
case(
    "writer: pictures next to a page are taken in, those of other places are not",
    "writer",
    ["~/d/a.html"],
    "wait 0.1\nkey ctrl+shift+s\nwait 0.2\nkey ctrl+a\ntype new\nkey enter\nwait 0.3",
    {
        "d/a.html": '<h1>T</h1><p><img src="my%20p.png" width=80 alt=near></p><p><img src="../secret.png" alt=above></p><p><img src="http://127.0.0.1:9/x.png" alt=far></p>',
        "d/my p.png": png(40, 30),
        "secret.png": png(50, 20),
    },
    check=lambda h, o: (
        lambda z: (
            None
            if [n for n in z.namelist() if n.startswith("word/media/")].__len__() == 1
            and b'cx="762000" cy="571500"' in (x := z.read("word/document.xml"))
            and b">above<" in x
            and "🖼 far<".encode() in x
            else "wrong pictures"
        )
    )(zipfile.ZipFile(h / "d/new.docx")),
)
case(
    "writer: other copied files are pasted as their paths",
    "writer",
    ["~/a.txt"],
    "setclip ~/c.txt\nkey ctrl+v\nwait 0.1\nkey ctrl+s\nwait 0.1",
    {"a.txt": "", "c.txt": "vectra-files copy\n/tmp/x.zip"},
    {"a.txt": "/tmp/x.zip\n"},
)
case(
    "writer: rtf",
    "writer",
    ["~/a.rtf"],
    "key ctrl+shift+s\nwait 0.2\nkey ctrl+a\ntype b.md\nkey enter\nwait 0.2",
    {
        "a.rtf": r"{\rtf1\ansi{\fonttbl{\f0 Arial;}}{\colortbl;\red255\green0\blue0;}\f0\fs24 Plain \b bold\b0  and \u8364?uro \'e4\par{\pict\pngblip 00}\pard next\line line\par}"
    },
    {"b.md": "Plain **bold** and €uro ä\n\nnext  \nline\n"},
)
case(
    "writer: not a document",
    "writer",
    ["~/a.docx"],
    "wait 0.1",
    {"a.docx": b"\0\1\2\3 nothing"},
    check=lambda h, o: None if not (h / ".config/aura/writer-recent").exists() else "listed as a recent document",
)
case(
    "writer: every template opens and becomes a PDF",
    "writer",
    ["--template=Invoice"],
    "key ctrl+p\nwait 0.2\nkey ctrl+a\ntype i.pdf\nkey enter\nwait 0.3",
    {"Documents/x": ""},
    {"Documents/i.pdf": lambda b: None if b.startswith(b"%PDF") else "no PDF"},
)

# the ribbon
md("heading from the gallery", "click @Heading 2", "One", "## One\n", size="1300x712")
md("select all and bold", "click @Select all\nkey ctrl+b", "one\n\ntwo", "**one**\n\n**two**\n", size="1700x712")
md(
    "copy the look",
    "key ctrl+home\nclick @Copy the look\nwait 0.1\nclick 310 332\nclick 310 332\nwait 0.1",
    "**one**\n\ntwo",
    "**one**\n\n**two**\n",
    size="1300x712",
)
md("a sign", "key end\nkey space\nclick @Insert\nwait 0.1\nclick @Sign\nwait 0.1\nclick @€", "5", "5 €\n")
md(
    "a line and a caption",
    "key end\nclick @References\nwait 0.1\nclick @Caption\ntype x",
    "One",
    "One\n\nFigure 1: x\n",
)
case(
    "writer: list of contents",
    "writer",
    ["~/a.docx"],
    "key ctrl+home\nclick @References\nwait 0.1\nclick @Contents\nwait 0.2\nkey ctrl+s\nwait 0.1",
    {
        "a.docx": make_docx(
            '<w:p><w:r><w:t>Intro</w:t></w:r></w:p><w:p><w:pPr><w:pStyle w:val="Heading1"/></w:pPr><w:r><w:t>First part</w:t></w:r></w:p>'
            '<w:p><w:r><w:br w:type="page"/></w:r></w:p><w:p><w:pPr><w:pStyle w:val="Heading2"/></w:pPr><w:r><w:t>Below</w:t></w:r></w:p>',
            extra={
                "word/styles.xml": '<w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/></w:style><w:style w:type="paragraph" w:styleId="Heading2"><w:name w:val="heading 2"/></w:style></w:styles>'
            },
            rels='<Relationship Id="rId9" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>',
        )
    },
    {
        "a.docx": docx(
            "Contents",
            'w:val="right"[^>]*w:leader="dot"|w:leader="dot"[^>]*w:val="right"',
            "First part</w:t>",
            "<w:tab/>",
        )
    },
    size="1000x712",
)
case(
    "writer: paragraph window",
    "writer",
    ["~/a.docx"],
    "click @Layout\nwait 0.1\nclick @More…\nwait 0.1\nclick 449 213\nkey ctrl+a\ntype 2\nclick @Apply\nwait 0.1\nkey ctrl+s\nwait 0.1",
    {"a.docx": make_docx("<w:p><w:r><w:t>Intro</w:t></w:r></w:p>")},
    {"a.docx": docx(r'<w:ind [^>]*w:(left|start)="11(3[0-9]|4[0-9])"')},
    size="1000x712",
)
