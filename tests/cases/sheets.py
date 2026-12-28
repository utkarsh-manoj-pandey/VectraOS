# SPDX-License-Identifier: GPL-3.0-or-later
# Sheets. The cases change an xlsx file and read the result from its XML.
import io, re, zipfile, html

NS = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
REL = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"


def name(c):
    s = ""
    c += 1
    while c:
        c, r = divmod(c - 1, 26)
        s = chr(65 + r) + s
    return s


def book(rows, extra="", files=None, sheets=("Data",), tail=""):
    """a small xlsx file; rows of values, "=…" are formulas"""
    x = ""
    for r, row in enumerate(rows):
        x += f'<row r="{r + 1}">'
        for c, v in enumerate(row):
            a = f"{name(c)}{r + 1}"
            if v is None:
                continue
            if isinstance(v, str) and v.startswith("="):
                x += f'<c r="{a}"><f>{html.escape(v[1:])}</f></c>'
            elif isinstance(v, str):
                x += f'<c r="{a}" t="inlineStr"><is><t>{html.escape(v)}</t></is></c>'
            else:
                x += f'<c r="{a}"><v>{v}</v></c>'
        x += "</row>"
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(
            "[Content_Types].xml", '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>'
        )
        z.writestr(
            "_rels/.rels",
            f'<Relationships xmlns="x"><Relationship Id="rId1" Type="{REL}/officeDocument" Target="xl/workbook.xml"/></Relationships>',
        )
        z.writestr(
            "xl/workbook.xml",
            f"<workbook {NS}><sheets>"
            + "".join(f'<sheet name="{n}" sheetId="{i + 1}" r:id="rId{i + 1}"/>' for i, n in enumerate(sheets))
            + "</sheets></workbook>",
        )
        z.writestr(
            "xl/_rels/workbook.xml.rels",
            '<Relationships xmlns="x">'
            + "".join(
                f'<Relationship Id="rId{i + 1}" Type="{REL}/worksheet" Target="worksheets/sheet{i + 1}.xml"/>'
                for i in range(len(sheets))
            )
            + "</Relationships>",
        )
        for i in range(len(sheets)):
            z.writestr(
                f"xl/worksheets/sheet{i + 1}.xml",
                f"<worksheet {NS}>{extra if not i else ''}<sheetData>{x if not i else ''}</sheetData>{tail if not i else ''}</worksheet>",
            )
        for k, v in (files or {}).items():
            z.writestr(k, v)
    return b.getvalue()


def cells(data, sheet=1):
    """{"A1": "=B1*2 → 6"}"""
    import xml.dom.minidom

    z = zipfile.ZipFile(io.BytesIO(data))
    for n in z.namelist():
        if n.endswith((".xml", ".rels")):
            xml.dom.minidom.parseString(z.read(n))
    text = z.read("xl/sharedStrings.xml").decode() if "xl/sharedStrings.xml" in z.namelist() else ""
    sst = [
        html.unescape("".join(re.findall(r"<t[^>]*>(.*?)</t>", s, re.S)))
        for s in re.findall(r"<si>(.*?)</si>", text, re.S)
    ]
    out = {}
    for m in re.finditer(
        r'<c r="([A-Z]+\d+)"([^>]*?)(?:/>|>(.*?)</c>)', z.read(f"xl/worksheets/sheet{sheet}.xml").decode(), re.S
    ):
        if not m[3]:
            continue
        f = re.search(r"<f>(.*?)</f>", m[3], re.S)
        v = re.search(r"<v>(.*?)</v>", m[3], re.S)
        v = html.unescape(v[1]) if v else ""
        if 't="s"' in m[2]:
            v = sst[int(v)]
        out[m[1]] = f"={html.unescape(f[1])} → {v}" if f else v
    return out


def P(a, dx=0, dy=0):
    """where a cell is, in files made by book(): 64 x 20 pixels"""
    m = re.fullmatch(r"([A-Z])(\d+)", a)
    return f"{34 + 64 * (ord(m[1]) - 65) + 32 + dx} {208 + 20 * (int(m[2]) - 1) + 10 + dy}"


def has(wanted=None, sheet=1, absent=(), xml=(), workbook=(), part=None, no=()):
    def check(data):
        c = cells(data, sheet)
        for k, v in (wanted or {}).items():
            if c.get(k) != str(v):
                return f"{k} is {c.get(k)!r}, not {str(v)!r}: {c}"
        for k in absent:
            if k in c:
                return f"{k} should be empty: {c}"
        z = zipfile.ZipFile(io.BytesIO(data))
        t = z.read(part or f"xl/worksheets/sheet{sheet}.xml").decode()
        for w in xml:
            if not re.search(w, t):
                return f"{w} is missing in {t[:3000]}"
        for w in no:
            if re.search(w, t):
                return f"{w} should not be in {t[:3000]}"
        w = z.read("xl/workbook.xml").decode()
        for k in workbook:
            if not re.search(k, w):
                return f"{k} is missing in {w}"

    return check


NUM = [["Name", "Points", "Extra"], ["Cara", 30, 1], ["Anna", 10, 2], ["Ben", 20, 3]]
BLANK = [[None]]
SAVE = "key ctrl+s\nwait 0.1"
GO = "click 52 169\nkey ctrl+a\ntype %s\nkey enter\n"


def sheet(name, rows, script, want, **kw):
    case(
        "sheets: " + name,
        "sheets",
        ["~/t.xlsx"],
        script + "\n" + SAVE,
        files={"t.xlsx": rows if isinstance(rows, bytes) else book(rows), **kw.pop("files", {})},
        want={"t.xlsx": want} if want else {},
        **{"size": "1000x712", **kw},
    )


sheet(
    "typing",
    BLANK,
    "type 12\nkey tab\ntype 3.5\nkey tab\ntype hello\nkey enter\ntype =A1*B1\nkey enter\ntype 50%\nkey enter\ntype TRUE\nkey down\ntype '007",
    has({"A1": 12, "B1": 3.5, "C1": "hello", "A2": "=A1*B1 → 42", "A3": "0.5", "A4": 1, "A5": "007"}),
)
sheet(
    "references by keys",
    NUM,
    GO % "D2" + "type =\nkey left\nkey left\ntype +\nkey left\nkey enter\ntype =SUM(\nkey up\nkey shift+up\nkey enter",
    has({"D2": "=B2+C2 → 31", "D3": "=SUM(D1:D2) → 31"}),
)
sheet(
    "references by mouse",
    NUM,
    GO % "E2" + f"type =SUM(\ndrag {P('B2')} {P('B4')}\ntype )*2\nkey enter",
    has({"E2": "=SUM(B2:B4)*2 → 120"}),
)
sheet("F4", NUM, GO % "E2" + "type =B2\nkey f4\ntype *C2\nkey f4\nkey f4\nkey enter", has({"E2": "=$B$2*C$2 → 30"}))
sheet(
    "missing bracket, small letters",
    NUM,
    GO % "E2" + "type =sum(b2:b4\nkey enter\ntype =average(b2:b4\nkey enter",
    has({"E2": "=SUM(B2:B4) → 60", "E3": "=AVERAGE(B2:B4) → 20"}),
)
sheet("wrong formula", NUM, GO % "E2" + "type =2*\nkey enter\nkey esc\ntype 5\nkey enter", has({"E2": 5}))
sheet("suggestions", NUM, GO % "E2" + "type =aver\nkey tab\ntype B2:B4\nkey enter", has({"E2": "=AVERAGE(B2:B4) → 20"}))
sheet(
    "undo and redo",
    NUM,
    GO % "B2" + "type 99\nkey enter\nkey delete\nkey ctrl+z\nkey ctrl+z\nkey ctrl+y",
    has({"B2": 99, "B3": 10}),
)
sheet(
    "edit with F2",
    NUM,
    GO % "A2" + "key f2\ntype x\nkey left\nkey left\nkey backspace\nkey enter",
    has({"A2": "Caax"[0:2] + "ax"}),
)
sheet("line break", NUM, GO % "A2" + "key f2\nkey alt+enter\ntype two\nkey enter", has({"A2": "Cara\ntwo"}))
sheet(
    "several cells at once",
    BLANK,
    "key shift+down\nkey shift+down\nkey shift+right\ntype =ROW()*2\nkey ctrl+enter",
    has({"A1": "=ROW()*2 → 2", "B3": "=ROW()*2 → 6"}),
)
sheet(
    "walk through a selection",
    BLANK,
    "key shift+down\nkey shift+down\nkey shift+right\n" + "".join(f"type {i}\nkey enter\n" for i in range(1, 8)),
    has({"A1": 7, "A2": 2, "A3": 3, "B1": 4, "B2": 5, "B3": 6}),
)
sheet(
    "walk across",
    BLANK,
    "key shift+down\nkey shift+right\n" + "".join(f"type {i}\nkey tab\n" for i in range(1, 5)),
    has({"A1": 1, "B1": 2, "A2": 3, "B2": 4}),
)
sheet(
    "copy and paste",
    [[1, "=A1*10"], [2], [3]],
    GO % "B1" + "key ctrl+c\nkey down\nkey shift+down\nkey ctrl+v",
    has({"B2": "=A2*10 → 20", "B3": "=A3*10 → 30"}),
)
sheet(
    "paste values",
    [[4, "=A1*10"]],
    GO % "B1" + "key ctrl+c\nkey down\nkey ctrl+shift+v",
    has({"B1": "=A1*10 → 40", "B2": 40}),
)
sheet(
    "cut and paste",
    [[4, "=A1*10"], [None, "=B1+1"]],
    GO % "A1" + "key ctrl+x\n" + GO % "D5" + "key ctrl+v",
    has({"D5": 4, "B1": "=D5*10 → 40", "B2": "=B1+1 → 41"}, absent=["A1"]),
)
sheet(
    "paste from elsewhere",
    BLANK,
    "setclip in.txt\nkey ctrl+v\nwait 0.1",
    has({"A1": "a", "B1": 1.5, "A2": "b", "B2": 2}),
    files={"in.txt": "a\t1.5\nb\t2\n"},
)
sheet(
    "fill down",
    [[1, "=A1+1"], [None], [None]],
    "key shift+right\nkey shift+down\nkey shift+down\nkey ctrl+d",
    has({"A3": 1, "B3": "=A3+1 → 2"}),
)
sheet(
    "fill handle",
    [["Monday", 1], ["Tuesday", 3]],
    f"key shift+right\nkey shift+down\ndrag {P('B2', 32, 10)} {P('B5')}",
    has({"A5": "Friday", "B5": 9}),
)
sheet(
    "move by the edge", [[5, "=A1"]], f"drag {P('A1', 0, 10)} {P('A4')}", has({"A4": 5, "B1": "=A4 → 5"}, absent=["A1"])
)
sheet(
    "insert rows",
    NUM + [[None, "=SUM(B2:B4)"]],
    "drag 15 238 15 258\nright 15 258\nclick 110 377",
    has({"B7": "=SUM(B4:B6) → 60", "A4": "Cara"}, absent=["A2", "A3"]),
)
sheet(
    "delete a column",
    [[1, 2, "=A1+B1", "=C1*2"]],
    "right 130 197\nclick 220 346",
    has({"A1": 1, "B1": "=A1+#REF! → #REF!", "C1": "=B1*2 → #REF!"}),
)
sheet(
    "sort",
    NUM,
    GO % "B2" + "click @Data\nwait 0.1\nclick @Sort upwards",
    has({"A2": "Anna", "A3": "Ben", "A4": "Cara", "B2": 10, "A1": "Name"}),
)
sheet(
    "filter",
    NUM,
    GO % "B2" + f"key ctrl+shift+l\nclick {P('B1', 21)}\nwait 0.1\ntype 10\nkey enter",
    has(
        {"A3": "Anna"},
        xml=[
            r'<autoFilter ref="A1:C4"><filterColumn colId="1">',
            r'<row r="2"[^>]* hidden="1"',
            r'<row r="4"[^>]* hidden="1"',
        ],
        no=[r'<row r="3"[^>]* hidden="1"'],
    ),
)
sheet(
    "look",
    NUM,
    "key shift+right\nkey shift+right\nkey ctrl+b\n" + GO % "B2:B4" + "key ctrl+shift+$",
    has(part="xl/styles.xml", xml=["<b/>", r'formatCode="[^"]*#,##0.00']),
)
sheet(
    "decimals",
    [[1234.5678]],
    "click 838 119\nclick 838 119",
    has(part="xl/styles.xml", xml=[r'formatCode="0\.000000"']),
)
sheet(
    "join cells",
    [["Title", None, 7]],
    "key shift+right\nclick 672 119",
    has({"A1": "Title"}, xml=['<mergeCell ref="A1:B1"/>']),
)
sheet(
    "tables",
    [[21]],
    "click 15 757\ntype ='Data'!A1*2\nkey enter\ndouble 118 757\nkey ctrl+a\ntype Second one\nkey enter\nwait 0.1",
    has({"A1": "='Data'!A1*2 → 42"}, sheet=2, workbook=['name="Second one"']),
    size="1000x772",
)
sheet(
    "a reference to another table",
    [[21]],
    "click 15 757\ntype =\nclick 60 757\nclick 66 218\ntype *3\nkey enter",
    has({"A1": "=Data!A1*3 → 63"}, sheet=2),
    size="1000x772",
)
sheet(
    "rename keeps formulas",
    book([[5]], sheets=("One", "Two")),
    "click 118 757\ntype =One!A1\nkey enter\ndouble 60 757\nkey ctrl+a\ntype New name\nkey enter\nwait 0.1",
    has({"A1": "='New name'!A1 → 5"}, sheet=2, workbook=['name="New name"']),
    size="1000x772",
)
sheet(
    "names",
    NUM,
    GO % "B2:B4"
    + "click 52 169\nkey ctrl+a\ntype Points_all\nkey enter\n"
    + GO % "E1"
    + "type =SUM(Points_all)\nkey enter",
    has({"E1": "=SUM(Points_all) → 60"}, workbook=[r'<definedName name="Points_all">Data!\$B\$2:\$B\$4</definedName>']),
)
sheet("chart", NUM, GO % "A1:B4" + "click @Insert\nwait 0.1\nclick @Chart\nwait 0.1", has(xml=["<drawing "]))
sheet(
    "chart in the file",
    NUM,
    GO % "A1:B4" + "click @Insert\nwait 0.1\nclick @Chart\nwait 0.1",
    has(part="xl/charts/chart1.xml", xml=["<c:barChart>", r"Data!\$B\$2:\$B\$4", r"Data!\$A\$2:\$A\$4"]),
)
sheet(
    "find and replace",
    [["one two", "two"], ['=LEN("two")', 3]],
    "key ctrl+f\ntype two\nwait 0.1\nclick 538 205\ntype six\nclick 757 205\nwait 0.1",
    has({"A1": "one six", "B1": "six", "A2": '=LEN("six") → 3'}),
)
sheet("freeze", NUM, GO % "B2" + "click 27 20\nclick 120 367", has(xml=['xSplit="1" ySplit="1"', 'state="frozen"']))
sheet("column width", NUM, "drag 98 197 158 197", has(xml=[r'<col min="1" max="1" width="[\d.]+" customWidth="1"/>']))
sheet(
    "width of the text",
    [["A rather long text in this cell"]],
    "double 98 197",
    has(xml=[r'<col min="1" max="1" width="(2\d|3\d)\.\d+" customWidth="1"/>']),
)
sheet("sum button", [[1], [2], [3]], GO % "A4" + "key alt+=\nkey enter", has({"A4": "=SUM(A1:A3) → 6"}))
sheet(
    "colours by value",
    NUM,
    GO % "B2:B4" + "click 27 20\nclick 120 337\nwait 0.1\nclick 860 305\ntype 15\nclick 860 384",
    has(xml=[r'<cfRule priority="1" dxfId="0" type="cellIs" operator="greaterThan"><formula>15</formula>']),
)
sheet(
    "nothing is lost",
    book(
        NUM,
        extra='<sheetPr><tabColor rgb="FFFF0000"/></sheetPr>',
        tail='<mergeCells count="1"><mergeCell ref="E1:F2"/></mergeCells>',
    ),
    GO % "A9" + "type x\nkey enter",
    has({"A1": "Name", "C4": 3, "A9": "x"}, xml=['tabColor rgb="FFFF0000"', 'mergeCell ref="E1:F2"']),
)
case(
    "sheets: csv stays csv",
    "sheets",
    ["~/t.csv"],
    GO % "B2" + "type 7,x\nkey enter\n" + SAVE,
    files={"t.csv": 'a,b\n1,2\n3,"x, y"\n'},
    want={"t.csv": 'a,b\n1,"7,x"\n3,"x, y"\n'},
)
case(
    "sheets: csv asks about formulas",
    "sheets",
    ["~/t.csv"],
    GO % "B2" + "type =A2*4\nkey enter\n" + SAVE + "\nwait 0.1\nkey esc\nwait 0.1\ntype 1\nkey enter",
    files={"t.csv": "a,b\n1,2\n"},
    want={"t.csv": "a,b\n1,2\n"},
)
case("sheets: damaged file", "sheets", ["~/t.xlsx"], "wait 0.2", files={"t.xlsx": b"PK\3\4" + b"nonsense" * 50})
case(
    "sheets: pdf",
    "sheets",
    ["~/t.xlsx"],
    "key ctrl+p\nwait 0.1\nkey enter\nwait 0.3",
    files={"t.xlsx": book(NUM)},
    want={"t.pdf": lambda d: None if d.startswith(b"%PDF-1.") and d.rstrip().endswith(b"%%EOF") else "no PDF"},
)
case(
    "sheets: recovery",
    "sheets",
    [],
    "wait 0.1\nclick 300 252\nwait 0.1\nkey ctrl+home\ntype 5\nkey enter",
    size="1000x772",
)

# the ribbon
sheet(
    "rows that are there twice",
    [["Name", "Points"], ["Anna", 1], ["Ben", 2], ["anna", 1], ["Cara", 3], ["Ben", 2]],
    GO % "A2" + "click @Data\nwait 0.1\nclick @No row twice",
    has({"A2": "Anna", "A3": "Ben", "A4": "Cara", "B4": 3}, absent=["A5", "B5", "A6"]),
)
sheet(
    "one text in several columns",
    [["a, 12, x y"], ["b"], ["c,3"]],
    GO % "A1:A3" + "click @Data\nwait 0.1\nclick @Split texts\nwait 0.1\nclick @At every comma",
    has({"A1": "a", "B1": 12, "C1": "x y", "A2": "b", "A3": "c", "B3": 3}),
)
sheet(
    "function from the ribbon",
    [[4]],
    GO % "B1" + "click @Formulas\nwait 0.1\nclick @If\nwait 0.1\ntype A1>3,1,2)\nkey enter",
    has({"B1": "=IF(A1>3,1,2) → 1"}),
)
sheet(
    "paper on its side",
    [[4]],
    "click @Page\nwait 0.1\nclick @Direction\nwait 0.1\nclick @Sideways\nwait 0.1\nclick @As wide as the page",
    has(xml=['orientation="landscape"', "fitToPage"]),
)
sheet(
    "thousands and a line through",
    [[1234.5]],
    "click 776 119\nwait 0.1\nclick 412 119",
    has(part="xl/styles.xml", xml=['#,##0.00|numFmtId="4"', "<strike"]),
)
