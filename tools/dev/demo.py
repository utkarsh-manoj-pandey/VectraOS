#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the sample documents that appear in the pictures of the README: demo.py DIR (pictures come from our own wallpaper generator)."""

import pathlib, subprocess, sys

R = pathlib.Path(__file__).resolve().parent.parent.parent
D = pathlib.Path(sys.argv[1])
D.mkdir(parents=True, exist_ok=True)
for name, w, h, wall in (
    ("aurora.png", 960, 600, "aurora"),
    ("dunes.png", 640, 400, "dunes"),
    ("forest.png", 640, 400, "forest"),
    ("planet.png", 640, 400, "planet"),
):
    if not (D / name).exists():
        subprocess.run(
            [R / "tools/dev/ctest.sh", "build/dev/src/wallpic.c", wall, str(w), str(h), D / name],
            check=False,
            capture_output=True,
        )

(
    D / "Night-Sky.html"
).write_text("""<!doctype html><html lang="en"><meta charset="utf-8"><title>Night Sky Guide</title><style>
:root { --ink: #e8ecff; --dim: #9aa6d6; --card: #171d3c; }
* { box-sizing: border-box } body { margin: 0; font: 16px/1.6 Inter, sans-serif; background: #0b0f24; color: var(--ink) }
header { background: linear-gradient(120deg, #3b1d8f, #0d6e8f 60%, #14b88a); padding: 44px 48px 52px } header h1 { font-size: 40px; line-height: 1.15; margin: 0 0 10px } header p { max-width: 560px; margin: 0; color: #dfe9ff }
nav { display: flex; gap: 22px; font-size: 14px; margin-bottom: 34px } nav b { margin-right: auto } nav a { color: #fff; text-decoration: none }
.tags span { display: inline-block; background: rgba(255,255,255,.16); border-radius: 99px; padding: 3px 14px; margin: 18px 8px 0 0; font-size: 13px }
main { max-width: 1040px; margin: -26px auto 40px; padding: 0 24px } .grid { display: grid; grid-template-columns: repeat(3, 1fr); gap: 18px }
article { background: var(--card); border: 1px solid #2a3364; border-radius: 14px; overflow: hidden } article img { width: 100%; height: 130px; object-fit: cover; display: block } article div { padding: 14px 18px 18px } h2 { margin: 0 0 6px; font-size: 18px } article p { margin: 0; color: var(--dim); font-size: 14px }
table { width: 100%; border-collapse: collapse; margin-top: 26px; font-size: 14px } th { text-align: left; color: var(--dim); font-weight: 500 } td, th { padding: 9px 12px; border-bottom: 1px solid #242c58 } td:last-child, th:last-child { text-align: right }
</style><header><nav><b>Night Sky Guide</b><a href="#">Places</a><a href="#">Calendar</a><a href="#">Photography</a></nav><h1>Where the sky is<br>still dark</h1><p>Three places, one clear night, and what you can see there without a telescope.</p><div class="tags"><span>New moon on 7 January</span><span>Clear sky</span><span>−8 °C</span></div></header>
<main><div class="grid"><article><img src="aurora.png"><div><h2>The northern lake</h2><p>Wind-still water doubles the lights. Come after ten and bring something warm.</p></div></article><article><img src="dunes.png"><div><h2>The high dunes</h2><p>No lamp for forty kilometres. The Milky Way rises behind the ridge.</p></div></article><article><img src="forest.png"><div><h2>The quiet forest</h2><p>A clearing on the hill, half an hour on foot from the last road.</p></div></article></div>
<table><tr><th>Night</th><th>Look for</th><th>Direction</th><th>Best time</th></tr><tr><td>3 January</td><td>Quadrantids, up to 110 meteors an hour</td><td>North-east</td><td>02:00</td></tr><tr><td>10 January</td><td>Jupiter, brighter than every star</td><td>South</td><td>21:30</td></tr><tr><td>21 January</td><td>Orion with its nebula</td><td>South-east</td><td>20:15</td></tr></table></main></html>""")

(
    D / "Lake-Report.html"
).write_text("""<!doctype html><html><meta charset="utf-8"><title>Lake Report</title><body><h1>A winter on the lake</h1><p><i>Field notes, December 2026</i></p>
<p>For six weeks we measured the ice on the northern lake every morning. This report sums up <b>what we found</b>, how we measured, and what we would do differently next time. The full tables are in the appendix.</p>
<p style="text-align:center"><img src="aurora.png" width="430" alt="Northern lights over the lake"></p><h2>What we measured</h2>
<ul><li>Thickness of the ice at twelve points along the shore</li><li>Temperature of the air and of the water below the ice</li><li>Hours of sunshine, read from the station on the hill</li></ul>
<table border="1"><tr><th>Week</th><th>Air</th><th>Water</th><th>Ice</th></tr><tr><td>48</td><td>−2.1 °C</td><td>2.8 °C</td><td>4 cm</td></tr><tr><td>49</td><td>−6.4 °C</td><td>1.9 °C</td><td>11 cm</td></tr><tr><td>50</td><td>−9.0 °C</td><td>1.2 °C</td><td>19 cm</td></tr><tr><td>51</td><td>−7.7 °C</td><td>1.1 °C</td><td>24 cm</td></tr></table>
<h2>What it means</h2><p>The ice carried a person from the second week on, ten days earlier than in the year before. Wind mattered more than we expected: at the open north end the ice stayed a third thinner.</p></body></html>""")

(D / "orbits.py").write_text('''"""The inner planets, drawn with nothing but text."""
from math import cos, sin, tau

PLANETS = [("Mercury", 0.39, 88), ("Venus", 0.72, 225), ("Earth", 1.00, 365), ("Mars", 1.52, 687)]


def sky(day, width=76, height=11):
    """Draws where every planet stands on that day."""
    grid = [[" "] * width for _ in range(height)]
    place = lambda r, a: (int(width / 2 + r * cos(a) * 24), int(height / 2 - r * sin(a) * 3.5))
    for _, radius, _ in PLANETS:
        for step in range(180):
            x, y = place(radius, step / 180 * tau)
            grid[y][x] = "·"
    for name, radius, year in PLANETS:
        x, y = place(radius, day / year * tau)
        grid[y][x] = name[0]
    grid[height // 2][width // 2] = "☼"
    return "\\n".join("".join(row) for row in grid)


print(sky(day=358))
''')


def workbook(path):
    """A small budget with formulas, formats and two charts, as .xlsx."""
    import zipfile

    names = ["Cabin", "Food", "Transport", "Instruments", "Insurance"]
    months = ["October", "November", "December", "January"]
    data = [[1200, 1200, 1200, 1200], [430, 465, 610, 480], [260, 190, 340, 210], [900, 150, 75, 320], [85, 85, 85, 85]]
    cell = lambda ref, v, s: (
        f'<c r="{ref}" s="{s}"><f>{v[1:]}</f></c>'
        if str(v).startswith("=")
        else f'<c r="{ref}" s="{s}"><v>{v}</v></c>'
        if isinstance(v, (int, float))
        else f'<c r="{ref}" s="{s}" t="inlineStr"><is><t>{v}</t></is></c>'
    )
    rows = [
        [("A1", "Expedition budget", 1)],
        [],
        [("A3", "", 2)]
        + [(f"{'BCDE'[i]}3", m, 3) for i, m in enumerate(months)]
        + [("F3", "Total", 3), ("G3", "Share", 3)],
    ]
    for r, n in enumerate(names):
        rows.append(
            [(f"A{r + 4}", n, 4)]
            + [(f"{'BCDE'[i]}{r + 4}", v, 5) for i, v in enumerate(data[r])]
            + [(f"F{r + 4}", f"=SUM(B{r + 4}:E{r + 4})", 6), (f"G{r + 4}", f"=F{r + 4}/F$9", 7)]
        )
    rows.append(
        [("A9", "Total", 8)] + [(f"{c}9", f"=SUM({c}4:{c}8)", 9) for c in "BCDEF"] + [("G9", "=SUM(G4:G8)", 10)]
    )
    rows += [
        [],
        [("A11", "Most expensive month", 4), ("C11", "=INDEX(B3:E3,MATCH(MAX(B9:E9),B9:E9,0))", 4)],
        [("A12", "Average per month", 4), ("C12", "=AVERAGE(B9:E9)", 5)],
    ]
    sheet = "".join(
        f'<row r="{i + 1}"{' ht="30" customHeight="1"' if i == 0 else ""}>' + "".join(cell(*c) for c in r) + "</row>"
        for i, r in enumerate(rows)
        if r
    )
    N = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
    REL = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
    HEAD = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
    C = 'xmlns:c="http://schemas.openxmlformats.org/drawingml/2006/chart" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"'
    colours = ["7C5CFF", "22B8CF", "FF8A5C", "35C98E", "F5B83D"]
    fill = lambda c: f'<c:spPr><a:solidFill><a:srgbClr val="{c}"/></a:solidFill></c:spPr>'
    title = lambda t: (
        f'<c:title><c:tx><c:rich><a:bodyPr/><a:p><a:r><a:t>{t}</a:t></a:r></a:p></c:rich></c:tx></c:title><c:autoTitleDeleted val="0"/>'
    )
    ser = lambda i: (
        f'<c:ser><c:idx val="{i}"/><c:order val="{i}"/><c:tx><c:strRef><c:f>Budget!$A${i + 4}</c:f></c:strRef></c:tx>{fill(colours[i])}<c:cat><c:strRef><c:f>Budget!$B$3:$E$3</c:f></c:strRef></c:cat><c:val><c:numRef><c:f>Budget!$B${i + 4}:$E${i + 4}</c:f></c:numRef></c:val></c:ser>'
    )
    bars = f'{title("Cost per month")}<c:plotArea><c:layout/><c:barChart><c:barDir val="col"/><c:grouping val="stacked"/>{"".join(ser(i) for i in range(5))}<c:gapWidth val="60"/><c:overlap val="100"/><c:axId val="1"/><c:axId val="2"/></c:barChart><c:catAx><c:axId val="1"/><c:scaling/><c:delete val="0"/><c:axPos val="b"/><c:crossAx val="2"/></c:catAx><c:valAx><c:axId val="2"/><c:scaling/><c:delete val="0"/><c:axPos val="l"/><c:majorGridlines/><c:crossAx val="1"/></c:valAx></c:plotArea><c:legend><c:legendPos val="b"/></c:legend>'
    pts = "".join(f'<c:dPt><c:idx val="{i}"/>{fill(c)}</c:dPt>' for i, c in enumerate(colours))
    ring = f'{title("Where the money goes")}<c:plotArea><c:layout/><c:doughnutChart><c:varyColors val="1"/><c:ser><c:idx val="0"/><c:order val="0"/>{pts}<c:cat><c:strRef><c:f>Budget!$A$4:$A$8</c:f></c:strRef></c:cat><c:val><c:numRef><c:f>Budget!$F$4:$F$8</c:f></c:numRef></c:val></c:ser><c:holeSize val="55"/></c:doughnutChart></c:plotArea><c:legend><c:legendPos val="r"/></c:legend>'
    anchor = lambda i, c0, r0, c1, r1: (
        f'<xdr:twoCellAnchor><xdr:from><xdr:col>{c0}</xdr:col><xdr:colOff>0</xdr:colOff><xdr:row>{r0}</xdr:row><xdr:rowOff>0</xdr:rowOff></xdr:from><xdr:to><xdr:col>{c1}</xdr:col><xdr:colOff>0</xdr:colOff><xdr:row>{r1}</xdr:row><xdr:rowOff>0</xdr:rowOff></xdr:to><xdr:graphicFrame macro=""><xdr:nvGraphicFramePr><xdr:cNvPr id="{i + 1}" name="Chart {i}"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x="0" y="0"/><a:ext cx="0" cy="0"/></xdr:xfrm><a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/chart"><c:chart xmlns:c="http://schemas.openxmlformats.org/drawingml/2006/chart" r:id="rId{i}"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:twoCellAnchor>'
    )
    xf = lambda num=0, font=0, fil=0, border=0, al="": (
        f'<xf numFmtId="{num}" fontId="{font}" fillId="{fil}" borderId="{border}" xfId="0" applyNumberFormat="1" applyFont="1" applyFill="1" applyBorder="1" applyAlignment="1">{f'<alignment horizontal="{al}"/>' if al else ""}</xf>'
    )
    font = lambda sz=11, b=0, c="FF1C2033": (
        f'<font>{"<b/>" if b else ""}<sz val="{sz}"/><color rgb="{c}"/><name val="Inter"/></font>'
    )
    files = {
        "[Content_Types].xml": '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/><Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/><Override PartName="/xl/drawings/drawing1.xml" ContentType="application/vnd.openxmlformats-officedocument.drawing+xml"/><Override PartName="/xl/charts/chart1.xml" ContentType="application/vnd.openxmlformats-officedocument.drawingml.chart+xml"/><Override PartName="/xl/charts/chart2.xml" ContentType="application/vnd.openxmlformats-officedocument.drawingml.chart+xml"/></Types>',
        "_rels/.rels": f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}/officeDocument" Target="xl/workbook.xml"/></Relationships>',
        "xl/workbook.xml": f'<workbook {N}><sheets><sheet name="Budget" sheetId="1" r:id="rId1"/></sheets></workbook>',
        "xl/_rels/workbook.xml.rels": f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}/worksheet" Target="worksheets/sheet1.xml"/><Relationship Id="rId2" Type="{REL}/styles" Target="styles.xml"/></Relationships>',
        "xl/styles.xml": f'<styleSheet {N}><numFmts count="1"><numFmt numFmtId="164" formatCode="#,##0\\ &quot;€&quot;"/></numFmts><fonts count="4">{font()}{font(18, 1)}{font(11, 1, "FFFFFFFF")}{font(11, 1)}</fonts><fills count="4"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill><fill><patternFill patternType="solid"><fgColor rgb="FF5B3FD6"/></patternFill></fill><fill><patternFill patternType="solid"><fgColor rgb="FFEDE9FF"/></patternFill></fill></fills><borders count="2"><border/><border><top style="medium"><color rgb="FF5B3FD6"/></top></border></borders><cellStyleXfs count="1"><xf/></cellStyleXfs><cellXfs count="11">'
        + xf()
        + xf(font=1)
        + xf(font=2, fil=2)
        + xf(font=2, fil=2, al="right")
        + xf()
        + xf(164)
        + xf(164, 3)
        + xf(9, 0, 3)
        + xf(font=3, border=1)
        + xf(164, 3, 0, 1)
        + xf(9, 3, 3, 1)
        + "</cellXfs></styleSheet>",
        "xl/worksheets/sheet1.xml": f'<worksheet {N}><sheetViews><sheetView workbookViewId="0" showGridLines="1"/></sheetViews><cols><col min="1" max="1" width="17" customWidth="1"/><col min="2" max="7" width="12" customWidth="1"/></cols><sheetData>{sheet}</sheetData><drawing r:id="rId1"/></worksheet>',
        "xl/worksheets/_rels/sheet1.xml.rels": f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}/drawing" Target="../drawings/drawing1.xml"/></Relationships>',
        "xl/drawings/drawing1.xml": f'<xdr:wsDr xmlns:xdr="http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:r="{REL}">{anchor(1, 0, 13, 4, 30)}{anchor(2, 4, 13, 8, 30)}</xdr:wsDr>',
        "xl/drawings/_rels/drawing1.xml.rels": f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}/chart" Target="../charts/chart1.xml"/><Relationship Id="rId2" Type="{REL}/chart" Target="../charts/chart2.xml"/></Relationships>',
        "xl/charts/chart1.xml": f"<c:chartSpace {C}><c:chart>{bars}</c:chart></c:chartSpace>",
        "xl/charts/chart2.xml": f"<c:chartSpace {C}><c:chart>{ring}</c:chart></c:chartSpace>",
    }
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for n, t in files.items():
            z.writestr(n, HEAD + t)


workbook(D / "Expedition.xlsx")
