#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes a presentation the way PowerPoint does, with the things that LibreOffice never writes: references to the theme, groups inside groups, table styles
known only by their number, a diagram with its drawing, outlines with formulas, links between slides, animations.  pptx_sample.py OUT.pptx"""

import struct, sys, zipfile, zlib

A, R, P = (
    "http://schemas.openxmlformats.org/drawingml/2006/main",
    "http://schemas.openxmlformats.org/officeDocument/2006/relationships",
    "http://schemas.openxmlformats.org/presentationml/2006/main",
)
NS, REL, H = (
    f'xmlns:a="{A}" xmlns:r="{R}" xmlns:p="{P}"',
    "http://schemas.openxmlformats.org/package/2006/relationships",
    '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n',
)


def png(w, h):
    rows = b"".join(b"\0" + b"".join(bytes((x * 255 // w, y * 255 // h, 160)) for x in range(w)) for y in range(h))
    c = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (
        b"\x89PNG\r\n\x1a\n"
        + c(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + c(b"IDAT", zlib.compress(rows))
        + c(b"IEND", b"")
    )


def rels(*l):
    return (
        H
        + f'<Relationships xmlns="{REL}">'
        + "".join(
            f'<Relationship Id="{i}" Type="{t if t.startswith("http") else R + "/" + t}" Target="{g}"{" TargetMode=" + chr(34) + "External" + chr(34) if g.startswith("http") else ""}/>'
            for i, t, g in l
        )
        + "</Relationships>"
    )


E = 12700


def xf(x, y, w, h, more="", tag="a:xfrm"):
    return (
        f'<{tag}{more}><a:off x="{int(x * E)}" y="{int(y * E)}"/><a:ext cx="{int(w * E)}" cy="{int(h * E)}"/></{tag}>'
    )


def t(s, r="", p=""):
    return f'<a:p>{p}<a:r><a:rPr lang="en-US"{r}/><a:t>{s}</a:t></a:r></a:p>'


N = [1]


def nid():
    N[0] += 1
    return N[0]


STYLE = '<p:style><a:lnRef idx="2"><a:schemeClr val="accent1"><a:shade val="50000"/></a:schemeClr></a:lnRef><a:fillRef idx="{f}"><a:schemeClr val="{c}"/></a:fillRef><a:effectRef idx="{e}"><a:schemeClr val="accent1"/></a:effectRef><a:fontRef idx="minor"><a:schemeClr val="lt1"/></a:fontRef></p:style>'


def sp(
    geo,
    box,
    text="",
    c="accent1",
    f=1,
    e=0,
    fill="",
    av="",
    more="",
    body='<a:bodyPr rtlCol="0" anchor="ctr"/>',
    link="",
    style=True,
):
    g = geo if geo.startswith("<") else f'<a:prstGeom prst="{geo}"><a:avLst>{av}</a:avLst></a:prstGeom>'
    return f'<p:sp><p:nvSpPr><p:cNvPr id="{nid()}" name="{"Shape" if geo.startswith("<") else geo}">{link}</p:cNvPr><p:cNvSpPr/><p:nvPr/></p:nvSpPr><p:spPr>{xf(*box, more)}{g}{fill}</p:spPr>{STYLE.format(c=c, f=f, e=e) if style else ""}<p:txBody>{body}<a:lstStyle/>{text or "<a:p><a:endParaRPr/></a:p>"}</p:txBody></p:sp>'


def ph(typ, text, box=None, idx="", body="<a:bodyPr/>"):
    return f'<p:sp><p:nvSpPr><p:cNvPr id="{nid()}" name="{typ or "Content"}"/><p:cNvSpPr><a:spLocks noGrp="1"/></p:cNvSpPr><p:nvPr><p:ph{" type=" + chr(34) + typ + chr(34) if typ else ""}{idx}/></p:nvPr></p:nvSpPr><p:spPr>{xf(*box) if box else ""}</p:spPr><p:txBody>{body}<a:lstStyle/>{text}</p:txBody></p:sp>'


def frame(box, uri, inner, holder=""):
    return f'<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id="{nid()}" name="Frame"/><p:cNvGraphicFramePr/><p:nvPr>{holder}</p:nvPr></p:nvGraphicFramePr>{xf(*box, "", "p:xfrm")}<a:graphic><a:graphicData uri="{uri}">{inner}</a:graphicData></a:graphic></p:graphicFrame>'


def group(box, ch, inner, more=""):
    return f'<p:grpSp><p:nvGrpSpPr><p:cNvPr id="{nid()}" name="Group"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm{more}><a:off x="{int(box[0] * E)}" y="{int(box[1] * E)}"/><a:ext cx="{int(box[2] * E)}" cy="{int(box[3] * E)}"/><a:chOff x="{int(ch[0] * E)}" y="{int(ch[1] * E)}"/><a:chExt cx="{int(ch[2] * E)}" cy="{int(ch[3] * E)}"/></a:xfrm></p:grpSpPr>{inner}</p:grpSp>'


TREE = '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'


def slide(inner, after="", bg=""):
    N[0] = 1
    return (
        H
        + f"<p:sld {NS}><p:cSld>{bg}<p:spTree>{TREE}{inner}</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr>{after}</p:sld>"
    )


theme = (
    H
    + f'<a:theme xmlns:a="{A}" name="Office Theme"><a:themeElements><a:clrScheme name="Office"><a:dk1><a:sysClr val="windowText" lastClr="000000"/></a:dk1><a:lt1><a:sysClr val="window" lastClr="FFFFFF"/></a:lt1><a:dk2><a:srgbClr val="1F3864"/></a:dk2><a:lt2><a:srgbClr val="E7E6E6"/></a:lt2>'
    + "".join(
        f'<a:accent{i + 1}><a:srgbClr val="{c}"/></a:accent{i + 1}>'
        for i, c in enumerate("4472C4 ED7D31 A5A5A5 FFC000 5B9BD5 70AD47".split())
    )
    + '<a:hlink><a:srgbClr val="0563C1"/></a:hlink><a:folHlink><a:srgbClr val="954F72"/></a:folHlink></a:clrScheme><a:fontScheme name="Office"><a:majorFont><a:latin typeface="Calibri Light"/></a:majorFont><a:minorFont><a:latin typeface="Calibri"/></a:minorFont></a:fontScheme><a:fmtScheme name="Office"><a:fillStyleLst><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:gradFill rotWithShape="1"><a:gsLst><a:gs pos="0"><a:schemeClr val="phClr"><a:lumMod val="110000"/><a:tint val="67000"/></a:schemeClr></a:gs><a:gs pos="100000"><a:schemeClr val="phClr"><a:shade val="78000"/></a:schemeClr></a:gs></a:gsLst><a:lin ang="5400000" scaled="0"/></a:gradFill><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:fillStyleLst><a:lnStyleLst>'
    + "".join(
        f'<a:ln w="{w}"><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:prstDash val="solid"/></a:ln>'
        for w in (6350, 12700, 19050)
    )
    + '</a:lnStyleLst><a:effectStyleLst><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst><a:outerShdw blurRad="57150" dist="19050" dir="5400000"><a:srgbClr val="000000"><a:alpha val="63000"/></a:srgbClr></a:outerShdw></a:effectLst></a:effectStyle></a:effectStyleLst><a:bgFillStyleLst><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:solidFill><a:schemeClr val="phClr"><a:tint val="95000"/></a:schemeClr></a:solidFill><a:gradFill><a:gsLst><a:gs pos="0"><a:schemeClr val="phClr"/></a:gs><a:gs pos="100000"><a:schemeClr val="phClr"><a:lumMod val="50000"/></a:schemeClr></a:gs></a:gsLst><a:lin ang="5400000"/></a:gradFill></a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>'
)
lv = "".join(
    f'<a:lvl{i + 1}pPr marL="{228600 + 457200 * i}" indent="-228600" algn="l"><a:lnSpc><a:spcPct val="90000"/></a:lnSpc><a:spcBef><a:spcPts val="{1000 if not i else 500}"/></a:spcBef><a:buFont typeface="Arial"/><a:buChar char="•"/><a:defRPr sz="{[2800, 2400, 2000, 1800, 1800][i]}"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill><a:latin typeface="+mn-lt"/></a:defRPr></a:lvl{i + 1}pPr>'
    for i in range(5)
)
master = (
    H
    + f'<p:sldMaster {NS}><p:cSld><p:bg><p:bgRef idx="1001"><a:schemeClr val="bg1"/></p:bgRef></p:bg><p:spTree>{TREE}{ph("title", t("Click"), (66, 28.75, 828, 104.4), "", "<a:bodyPr anchor=" + chr(34) + "ctr" + chr(34) + "><a:normAutofit/></a:bodyPr>")}{ph("body", t("Click"), (66, 143.75, 828, 342.6), " idx=" + chr(34) + "1" + chr(34), "<a:bodyPr><a:normAutofit/></a:bodyPr>")}{ph("sldNum", "<a:p><a:fld id=" + chr(34) + "{1}" + chr(34) + " type=" + chr(34) + "slidenum" + chr(34) + "><a:t>1</a:t></a:fld></a:p>", (678, 500, 216, 28), " idx=" + chr(34) + "4" + chr(34))}</p:spTree></p:cSld><p:clrMap bg1="lt1" tx1="dk1" bg2="lt2" tx2="dk2" accent1="accent1" accent2="accent2" accent3="accent3" accent4="accent4" accent5="accent5" accent6="accent6" hlink="hlink" folHlink="folHlink"/><p:sldLayoutIdLst><p:sldLayoutId id="2147483649" r:id="rId1"/><p:sldLayoutId id="2147483650" r:id="rId2"/></p:sldLayoutIdLst><p:txStyles><p:titleStyle><a:lvl1pPr algn="l"><a:lnSpc><a:spcPct val="90000"/></a:lnSpc><a:buNone/><a:defRPr sz="4400" cap="all"><a:solidFill><a:schemeClr val="tx2"/></a:solidFill><a:latin typeface="+mj-lt"/></a:defRPr></a:lvl1pPr></p:titleStyle><p:bodyStyle>{lv}</p:bodyStyle><p:otherStyle/></p:txStyles></p:sldMaster>'
)
lay = lambda name, typ, inner: (
    H
    + f'<p:sldLayout {NS} type="{typ}"><p:cSld name="{name}"><p:spTree>{TREE}{inner}</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>'
)
q = chr(34)
i1, i2 = f" idx={q}1{q}", f" idx={q}2{q}"
blob = '<a:custGeom><a:avLst/><a:gdLst><a:gd name="a" fmla="*/ w 1 4"/><a:gd name="b1" fmla="+- r 0 a"/><a:gd name="m" fmla="*/ h 1 2"/></a:gdLst><a:pathLst><a:path><a:moveTo><a:pt x="l" y="m"/></a:moveTo><a:arcTo wR="a" hR="m" stAng="cd2" swAng="cd4"/><a:lnTo><a:pt x="b1" y="t"/></a:lnTo><a:arcTo wR="a" hR="m" stAng="3cd4" swAng="cd2"/><a:lnTo><a:pt x="a" y="b"/></a:lnTo><a:arcTo wR="a" hR="m" stAng="cd4" swAng="cd4"/><a:close/></a:path></a:pathLst></a:custGeom>'


def cell(s, more="", pr=""):
    return f"<a:tc{more}><a:txBody><a:bodyPr/><a:lstStyle/>{t(s) if s else '<a:p><a:endParaRPr/></a:p>'}</a:txBody><a:tcPr{pr}/></a:tc>"


def table(guid):
    return (
        f'<a:tbl><a:tblPr firstRow="1" bandRow="1"><a:tableStyleId>{guid}</a:tableStyleId></a:tblPr><a:tblGrid>'
        + "".join(f'<a:gridCol w="{int(130 * E)}"/>' for _ in range(3))
        + "</a:tblGrid>"
        + "".join(
            f'<a:tr h="{int(h * E)}">{c}</a:tr>'
            for h, c in (
                (29.2, cell("Name") + cell("Both", ' gridSpan="2"') + cell("", ' hMerge="1"')),
                (29.2, cell("One", ' rowSpan="2"') + cell("1") + cell("2")),
                (60, cell("", ' vMerge="1"') + cell("3", "", ' anchor="ctr"') + cell("4")),
            )
        )
        + "</a:tbl>"
    )


def ser(i, col, vals):
    return (
        f'<c:ser><c:idx val="{i}"/><c:order val="{i}"/><c:tx><c:strRef><c:f>Sheet1!$B$1</c:f><c:strCache><c:ptCount val="1"/><c:pt idx="0"><c:v>Series {i + 1}</c:v></c:pt></c:strCache></c:strRef></c:tx><c:spPr><a:solidFill><a:schemeClr val="{col}"/></a:solidFill></c:spPr><c:invertIfNegative val="0"/><c:cat><c:strRef><c:f>Sheet1!$A$2:$A$4</c:f><c:strCache><c:ptCount val="3"/>'
        + "".join(f'<c:pt idx="{k}"><c:v>Cat {k + 1}</c:v></c:pt>' for k in range(3))
        + f'</c:strCache></c:strRef></c:cat><c:val><c:numRef><c:f>x</c:f><c:numCache><c:ptCount val="3"/>'
        + "".join(f'<c:pt idx="{k}"><c:v>{v}</c:v></c:pt>' for k, v in enumerate(vals))
        + "</c:numCache></c:numRef></c:val></c:ser>"
    )


chart = (
    H
    + f'<c:chartSpace xmlns:c="http://schemas.openxmlformats.org/drawingml/2006/chart" xmlns:a="{A}" xmlns:r="{R}"><c:chart><c:title><c:tx><c:rich><a:p><a:r><a:t>Two series</a:t></a:r></a:p></c:rich></c:tx></c:title><c:plotArea><c:barChart><c:barDir val="col"/><c:grouping val="clustered"/>{ser(0, "accent1", (4.3, 2.5, 3.5))}{ser(1, "accent2", (2.4, 4.4, 1.8))}<c:axId val="1"/><c:axId val="2"/></c:barChart><c:catAx><c:axId val="1"/></c:catAx><c:valAx><c:axId val="2"/></c:valAx></c:plotArea><c:legend/></c:chart></c:chartSpace>'
)


def dsp(x, s):
    return f'<dsp:sp modelId="{{{x}}}"><dsp:nvSpPr><dsp:cNvPr id="0" name=""/><dsp:cNvSpPr/></dsp:nvSpPr><dsp:spPr>{xf(x, 20, 100, 60)}<a:prstGeom prst="roundRect"><a:avLst><a:gd name="adj" fmla="val 10000"/></a:avLst></a:prstGeom></dsp:spPr>{STYLE.format(c="accent6", f=1, e=0).replace("p:style", "dsp:style")}<dsp:txBody><a:bodyPr anchor="ctr"/><a:lstStyle/>{t(s, " sz=" + q + "1400" + q, "<a:pPr algn=" + q + "ctr" + q + "/>")}</dsp:txBody></dsp:sp>'


ctr = f"<a:pPr algn={q}ctr{q}/>"
slides = [
    slide(ph("ctrTitle", t("A title in capitals")) + ph("subTitle", t("With a subtitle"), None, i1)),
    slide(
        ph("title", t("Lists"))
        + ph(
            "",
            t("First level")
            + t("Second level", "", '<a:pPr lvl="1"/>')
            + t("Third level, bold", f" b={q}1{q}", '<a:pPr lvl="2"/>')
            + '<a:p><a:pPr marL="514350" indent="-514350"><a:buFont typeface="+mj-lt"/><a:buAutoNum type="arabicPeriod"/></a:pPr><a:r><a:rPr/><a:t>Number one</a:t></a:r></a:p><a:p><a:pPr marL="0" indent="0"><a:buNone/></a:pPr><a:r><a:rPr><a:hlinkClick r:id="rId9"/></a:rPr><a:t>a link</a:t></a:r><a:r><a:rPr><a:highlight><a:srgbClr val="FFFF00"/></a:highlight></a:rPr><a:t> and marked H</a:t></a:r><a:r><a:rPr baseline="-25000"/><a:t>2</a:t></a:r><a:r><a:rPr/><a:t>O</a:t></a:r></a:p>',
            None,
            i1,
        )
        + ph(
            "sldNum",
            f'<a:p><a:fld id="{{1}}" type="slidenum"><a:rPr/><a:t>2</a:t></a:fld></a:p>',
            None,
            f" idx={q}4{q}",
        ),
        '<p:transition spd="med" advTm="4000"><p:push dir="u"/></p:transition><p:timing><p:tnLst><p:par><p:cTn id="1"><p:childTnLst><p:seq/></p:childTnLst></p:cTn></p:par></p:tnLst></p:timing>',
    ),
    slide(
        sp("roundRect", (40, 40, 180, 80), t("Theme fill", "", ctr))
        + sp("rect", (250, 40, 180, 80), t("Gradient and shadow", "", ctr), "accent2", 2, 3)
        + sp(blob, (460, 40, 180, 80), t("Formulas", "", ctr), "accent6")
        + sp("star7", (680, 30, 110, 100), "", "accent4")
        + sp("leftBrace", (820, 30, 30, 100), "", "tx1", 0)
        + sp("mathMultiply", (860, 40, 80, 80), "", "accent5")
        + group(
            (60, 170, 300, 200),
            (0, 0, 600, 400),
            sp("rect", (0, 0, 280, 180), t("in a group", "", ctr))
            + group(
                (320, 200, 280, 200),
                (0, 0, 280, 200),
                sp("ellipse", (0, 0, 280, 90), "", "accent2") + sp("triangle", (40, 100, 200, 100), "", "accent4"),
            ),
            ' rot="1200000"',
        )
        + group(
            (420, 170, 200, 200),
            (0, 0, 200, 200),
            sp("rightArrow", (0, 0, 200, 90), t("flipped", "", ctr))
            + sp("rtTriangle", (0, 110, 200, 90), "", "accent6"),
            ' flipH="1"',
        )
        + sp(
            "rect",
            (680, 170, 60, 200),
            t("Up the side", "", ctr),
            "accent1",
            1,
            0,
            "",
            "",
            "",
            '<a:bodyPr vert="vert270" anchor="ctr"/>',
        )
        + sp(
            "wedgeRectCallout",
            (780, 180, 140, 80),
            t("To slide 1", "", ctr),
            "accent2",
            1,
            0,
            "",
            "",
            "",
            '<a:bodyPr anchor="ctr"/>',
            '<a:hlinkClick r:id="rId8" action="ppaction://hlinksldjump"/>',
        )
        + f'<p:cxnSp><p:nvCxnSpPr><p:cNvPr id="{nid()}" name="c"/><p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr><p:spPr>{xf(400, 420, 60, 200, " rot=" + q + "5400000" + q)}<a:prstGeom prst="straightConnector1"><a:avLst/></a:prstGeom><a:ln w="28575"><a:tailEnd type="triangle"/></a:ln></p:spPr>{STYLE.format(c="accent1", f=0, e=0)}</p:cxnSp>'
    ),
    slide(
        ph("title", t("Tables and a chart"))
        + frame(
            (40, 150, 390, 118),
            "http://schemas.openxmlformats.org/drawingml/2006/table",
            table("{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}"),
        )
        + frame(
            (40, 320, 390, 118),
            "http://schemas.openxmlformats.org/drawingml/2006/table",
            table("{5940675A-B579-460E-94D1-54222C63F5DA}"),
        )
        + frame(
            (480, 150, 420, 300),
            "http://schemas.openxmlformats.org/drawingml/2006/chart",
            '<c:chart xmlns:c="http://schemas.openxmlformats.org/drawingml/2006/chart" r:id="rId5"/>',
            f"<p:ph idx={q}1{q}/>",
        )
    ),
    slide(
        f'<p:pic><p:nvPicPr><p:cNvPr id="4" name="Picture" descr="A gradient"/><p:cNvPicPr/><p:nvPr/></p:nvPicPr><p:blipFill><a:blip r:embed="rId3"/><a:srcRect l="25000" t="10000" r="25000"/><a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr>{xf(60, 60, 200, 200)}<a:prstGeom prst="ellipse"><a:avLst/></a:prstGeom><a:ln w="38100"><a:solidFill><a:schemeClr val="bg1"/></a:solidFill></a:ln></p:spPr></p:pic>'
        + sp(
            "roundRect",
            (300, 60, 200, 200),
            t("picture as fill", "", ctr),
            "accent1",
            0,
            0,
            '<a:blipFill><a:blip r:embed="rId3"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>',
        )
        + frame(
            (40, 300, 400, 120),
            "http://schemas.openxmlformats.org/drawingml/2006/diagram",
            '<dgm:relIds xmlns:dgm="http://schemas.openxmlformats.org/drawingml/2006/diagram" r:dm="rId4" r:lo="x" r:qs="x" r:cs="x"/>',
        )
        + '<mc:AlternateContent xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006"><mc:Choice Requires="x"><p:contentPart/></mc:Choice><mc:Fallback>'
        + sp("plus", (560, 80, 100, 100), "", "accent4")
        + "</mc:Fallback></mc:AlternateContent>",
        "",
        '<p:bg><p:bgRef idx="1003"><a:schemeClr val="accent1"/></p:bgRef></p:bg>',
    ),
]
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    w = z.writestr
    L = ("slideLayout", "../slideLayouts/slideLayout%d.xml")
    w(
        "[Content_Types].xml",
        H
        + '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="xml" ContentType="application/xml"/><Default Extension="png" ContentType="image/png"/><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        + "".join(
            f'<Override PartName="/{n}" ContentType="application/vnd.openxmlformats-officedocument.{c}+xml"/>'
            for n, c in [
                ("ppt/presentation.xml", "presentationml.presentation.main"),
                ("ppt/slideMasters/slideMaster1.xml", "presentationml.slideMaster"),
                ("ppt/slideLayouts/slideLayout1.xml", "presentationml.slideLayout"),
                ("ppt/slideLayouts/slideLayout2.xml", "presentationml.slideLayout"),
                ("ppt/theme/theme1.xml", "theme"),
                ("ppt/charts/chart1.xml", "drawingml.chart"),
            ]
            + [(f"ppt/slides/slide{i + 1}.xml", "presentationml.slide") for i in range(len(slides))]
        )
        + "</Types>",
    )
    w("_rels/.rels", rels(("rId1", "officeDocument", "ppt/presentation.xml")))
    w(
        "ppt/presentation.xml",
        H
        + f'<p:presentation {NS}><p:sldMasterIdLst><p:sldMasterId id="2147483648" r:id="rId1"/></p:sldMasterIdLst><p:sldIdLst>'
        + "".join(f'<p:sldId id="{256 + i}" r:id="rId{i + 2}"/>' for i in range(len(slides)))
        + '</p:sldIdLst><p:sldSz cx="12192000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/><p:defaultTextStyle><a:lvl1pPr marL="0" algn="l"><a:defRPr sz="1800"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill><a:latin typeface="+mn-lt"/></a:defRPr></a:lvl1pPr></p:defaultTextStyle></p:presentation>',
    )
    w(
        "ppt/_rels/presentation.xml.rels",
        rels(
            ("rId1", "slideMaster", "slideMasters/slideMaster1.xml"),
            *((f"rId{i + 2}", "slide", f"slides/slide{i + 1}.xml") for i in range(len(slides))),
        ),
    )
    w("ppt/theme/theme1.xml", theme)
    w("ppt/slideMasters/slideMaster1.xml", master)
    w(
        "ppt/slideMasters/_rels/slideMaster1.xml.rels",
        rels(
            ("rId1", "slideLayout", L[1] % 1),
            ("rId2", "slideLayout", L[1] % 2),
            ("rId3", "theme", "../theme/theme1.xml"),
        ),
    )
    w(
        "ppt/slideLayouts/slideLayout1.xml",
        lay(
            "Title Slide",
            "title",
            ph("ctrTitle", t("Click"), (120, 88, 720, 188), "", f"<a:bodyPr anchor={q}b{q}><a:normAutofit/></a:bodyPr>")
            + ph("subTitle", t("Click"), (120, 283, 720, 130), i1).replace(
                "<a:lstStyle/>",
                '<a:lstStyle><a:lvl1pPr marL="0" indent="0" algn="ctr"><a:buNone/><a:defRPr sz="2400"/></a:lvl1pPr></a:lstStyle>',
            ),
        ),
    )
    w(
        "ppt/slideLayouts/slideLayout2.xml",
        lay(
            "Title and Content",
            "obj",
            ph("title", t("Click"))
            + ph("", t("Click"), None, i1)
            + ph("sldNum", "<a:p/>", None, f" sz={q}quarter{q} idx={q}12{q}"),
        ),
    )
    for i in (1, 2):
        w(
            f"ppt/slideLayouts/_rels/slideLayout{i}.xml.rels",
            rels(("rId1", "slideMaster", "../slideMasters/slideMaster1.xml")),
        )
    extra = {
        2: [("rId9", "hyperlink", "https://example.org/page?a=1&amp;b=2")],
        3: [("rId8", "slide", "slide1.xml")],
        4: [("rId5", "chart", "../charts/chart1.xml")],
        5: [
            ("rId3", "image", "../media/image1.png"),
            ("rId4", "diagramData", "../diagrams/data1.xml"),
            (
                "rId6",
                "http://schemas.microsoft.com/office/2007/relationships/diagramDrawing",
                "../diagrams/drawing1.xml",
            ),
        ],
    }
    for i, s in enumerate(slides):
        w(f"ppt/slides/slide{i + 1}.xml", s)
        w(
            f"ppt/slides/_rels/slide{i + 1}.xml.rels",
            rels(("rId1", "slideLayout", L[1] % (1 if i == 0 else 2)), *extra.get(i + 1, [])),
        )
    w("ppt/media/image1.png", png(160, 90))
    w("ppt/charts/chart1.xml", chart)
    w(
        "ppt/diagrams/data1.xml",
        H
        + '<dgm:dataModel xmlns:dgm="http://schemas.openxmlformats.org/drawingml/2006/diagram" xmlns:a="'
        + A
        + '"><dgm:ptLst/><dgm:extLst><a:ext uri="x"><dsp:dataModelExt xmlns:dsp="http://schemas.microsoft.com/office/drawing/2008/diagram" relId="rId6"/></a:ext></dgm:extLst></dgm:dataModel>',
    )
    w(
        "ppt/diagrams/drawing1.xml",
        H
        + f'<dsp:drawing xmlns:dsp="http://schemas.microsoft.com/office/drawing/2008/diagram" xmlns:a="{A}" xmlns:r="{R}"><dsp:spTree><dsp:nvGrpSpPr/><dsp:grpSpPr/>{dsp(0, "Plan")}{dsp(140, "Do")}{dsp(280, "Check")}</dsp:spTree></dsp:drawing>',
    )
