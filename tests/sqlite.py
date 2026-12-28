#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The command sqlite3 of the small edition: statements, kinds of output, files, mistakes, a terminal. Python's own SQLite is the judge.
usage: sqlite.py [vapps] [WORD]"""

import csv, io, json, os, pathlib, pty, re, select, sqlite3, subprocess, sys, tempfile, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
args = sys.argv[1:]
APP = str(pathlib.Path(args.pop(0)).resolve()) if args and os.path.exists(args[0]) else str(ROOT / "build/host/vapps")
WORD = args[0] if args else ""
ENV = {**os.environ, "ASAN_OPTIONS": "detect_leaks=1", "LANG": "C.UTF-8"}
good = bad = 0

SHOP = """
CREATE TABLE authors (id INTEGER PRIMARY KEY, name TEXT NOT NULL, born INTEGER);
CREATE TABLE books (id INTEGER PRIMARY KEY, title TEXT, author INTEGER REFERENCES authors(id), price REAL);
CREATE INDEX books_by_author ON books (author);
CREATE VIEW cheap AS SELECT title FROM books WHERE price < 9;
INSERT INTO authors VALUES (1,'Jane Austen',1775),(2,'Premchand',1880),(3,'Homer',NULL);
INSERT INTO books VALUES (1,'Emma',1,9.5),(2,'Persuasion',1,8.25),(3,'Godaan',2,8.8),(4,'Say "hi", twice',2,5.0);
"""


def run(home, argv, text=None):
    p = subprocess.run(
        [APP, "sqlite3", *argv],
        input=text,
        capture_output=True,
        text=True,
        cwd=home,
        env={**ENV, "HOME": str(home)},
        timeout=30,
    )
    return p.returncode, p.stdout, p.stderr


def case(name, argv, want=None, text=None, err="", code=0, check=None):
    global good, bad
    if WORD not in name:
        return
    with tempfile.TemporaryDirectory() as t:
        home = pathlib.Path(t)
        d = sqlite3.connect(home / "shop.db")
        d.executescript(SHOP)
        d.commit()
        d.close()
        r, out, e = run(home, argv, text)
        why = ""
        if want is not None and out != want:
            why = f"printed {out!r}\n     wanted {want!r}"
        elif r != code:
            why = f"ended with {r}, not with {code}: {e[:300]}"
        elif err not in e or (e and not err):
            why = f"said {e!r}, not {err!r}"
        elif check:
            why = check(home, out) or ""
        if why:
            bad += 1
            print(f"FAIL {name}: {why}")
        else:
            good += 1


def in_file(file, *want):
    def f(home, out):
        d = sqlite3.connect(home / file)
        if d.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
            return "the file is damaged"
        for q, w in want:
            g = d.execute(q).fetchall()
            if g != w:
                return f"{q} gives {g}, not {w}"

    return f


Q = "SELECT * FROM authors"
case("a list", ["shop.db", Q], "1|Jane Austen|1775\n2|Premchand|1880\n3|Homer|\n")
case("several statements in one word", ["shop.db", "SELECT 1; SELECT 'b;c'; -- the end"], "1\nb;c\n")
case("several words", ["shop.db", "SELECT 1", "SELECT 2"], "1\n2\n")
case(
    "numbers",
    [":memory:", "SELECT 5.0, 1e100, -0.1, 3, NULL, 'a|b', 1/3.0, 9007199254740993, 1e15, 123456789012345678.0"],
    "5.0|1.0e+100|-0.1|3||a|b|0.33333333333333332|9007199254740993|1000000000000000.0|1.2345678901234568e+17\n",
)
case("headings", ["-header", "shop.db", Q + " LIMIT 1"], "id|name|born\n1|Jane Austen|1775\n")
case(
    "another separator and a word for NULL",
    ["-separator", " / ", "-nullvalue", "none", "shop.db", Q],
    "1 / Jane Austen / 1775\n2 / Premchand / 1880\n3 / Homer / none\n",
)
case(
    "CSV",
    ["-csv", "-header", "shop.db", "SELECT * FROM books"],
    check=lambda h, o: (
        None
        if list(csv.reader(io.StringIO(o)))
        == [
            ["id", "title", "author", "price"],
            ["1", "Emma", "1", "9.5"],
            ["2", "Persuasion", "1", "8.25"],
            ["3", "Godaan", "2", "8.8"],
            ["4", 'Say "hi", twice', "2", "5.0"],
        ]
        else o
    ),
)
case(
    "JSON",
    ["-json", "shop.db", "SELECT id, title, price, NULL AS n FROM books WHERE id > 2"],
    check=lambda h, o: (
        None
        if json.loads(o)
        == [
            {"id": 3, "title": "Godaan", "price": 8.8, "n": None},
            {"id": 4, "title": 'Say "hi", twice', "price": 5.0, "n": None},
        ]
        else o
    ),
)
case(
    "JSON without rows",
    ["-json", "shop.db", "SELECT id FROM books WHERE id > 20"],
    check=lambda h, o: None if json.loads(o) == [] else o,
)
case(
    "a box",
    ["-box", "shop.db", Q],
    "┌────┬─────────────┬──────┐\n│ id │ name        │ born │\n├────┼─────────────┼──────┤\n│  1 │ Jane Austen │ 1775 │\n│  2 │ Premchand   │ 1880 │\n│  3 │ Homer       │      │\n└────┴─────────────┴──────┘\n",
)
case(
    "a table",
    ["-table", "shop.db", "SELECT id, name FROM authors LIMIT 2"],
    "id  name\n──  ───────────\n 1  Jane Austen\n 2  Premchand\n",
)
case(
    "one value on each line",
    ["-line", "shop.db", "SELECT id, name FROM authors LIMIT 2"],
    "  id = 1\nname = Jane Austen\n\n  id = 2\nname = Premchand\n",
)
case("literals", ["-quote", "shop.db", "SELECT 1, 'it''s', NULL, x'4142', 2.5"], "1,'it''s',NULL,X'4142',2.5\n")
case(
    "INSERT lines",
    ["shop.db", ".mode insert copy", "SELECT id, name FROM authors WHERE id = 3"],
    "INSERT INTO copy VALUES (3, 'Homer');\n",
)
case(
    "markdown",
    ["-markdown", "shop.db", "SELECT id, name FROM authors WHERE id = 3"],
    "| id | name |\n| --- | --- |\n| 3 | Homer |\n",
)
case("tables, views, indexes", ["shop.db", ".tables", ".indexes"], "authors\nbooks\ncheap\nbooks_by_author\n")
case("tables by pattern", ["shop.db", ".tables b%"], "books\n")
case(
    "how a table was made",
    ["shop.db", ".schema authors"],
    "CREATE TABLE authors (id INTEGER PRIMARY KEY, name TEXT NOT NULL, born INTEGER);\n",
)
case(
    "statements from the input",
    ["shop.db"],
    "4\n2\n",
    text="SELECT count(*)\nFROM books;\nDELETE FROM books\n  WHERE author = 1; SELECT count(*) FROM books",
    check=in_file("shop.db", ("SELECT id FROM books", [(3,), (4,)])),
)
case(
    "dot commands from the input",
    ["shop.db"],
    "id,name\n1,Jane Austen\nbye\n",
    text=".mode csv\n.headers on\nSELECT id, name FROM authors LIMIT 1;\n.print bye\n.quit\nSELECT 1;\n",
)
case(
    "a trigger has semicolons inside",
    ["shop.db"],
    "gone\n",
    text="CREATE TRIGGER t AFTER DELETE ON books BEGIN\n  INSERT INTO authors (name) VALUES ('gone');\nEND;\nDELETE FROM books WHERE id = 1;\nSELECT name FROM authors WHERE id = 4;\n",
)
case(
    "a mistake names the line and the place",
    ["shop.db"],
    "1\n2\n",
    text="SELECT 1;\n\nSELECT nme FROM\n authors;\nSELECT 2;\n",
    err="Error in line 3: no such column: nme\n  SELECT nme FROM\n         ^--- here\n",
    code=1,
)
case(
    "stops at the first mistake when asked to",
    ["-bail", "shop.db"],
    "1\n",
    text="SELECT 1;\nSELEC 5;\nSELECT 2;\n",
    err="syntax error",
    code=1,
)
case(
    "a mistake in the command line",
    ["shop.db", "SELECT 1", "SELECT * FROM nowhere", "SELECT 2"],
    "1\n",
    err="no such table: nowhere",
    code=1,
)
case(
    "a rule of a table",
    ["shop.db", "INSERT INTO books VALUES (9, 'x', 77, 1)"],
    "",
    err="FOREIGN KEY constraint failed",
    code=1,
)
case(
    "a new file",
    ["new.db", "CREATE TABLE t (a)", "INSERT INTO t VALUES (7)"],
    "",
    check=in_file("new.db", ("SELECT a FROM t", [(7,)])),
)
case(
    "only for reading",
    ["-readonly", "shop.db", "DELETE FROM books"],
    "",
    err="attempt to write a readonly database",
    code=1,
    check=in_file("shop.db", ("SELECT count(*) FROM books", [(4,)])),
)
case("not a database", ["-list", "../../bin/sh", "SELECT 1"], "", err="Error", code=1)
case(
    "output into a file, and back",
    ["shop.db"],
    "2\n",
    text=".output out.txt\nSELECT 1;\n.output\nSELECT 2;\n",
    check=lambda h, o: None if (h / "out.txt").read_text() == "1\n" else (h / "out.txt").read_text(),
)
case(
    "once into a file",
    ["shop.db", ".once one.csv", ".mode csv", Q, "SELECT 5"],
    "5\n",
    check=lambda h, o: None if (h / "one.csv").read_text().count("\n") == 3 else (h / "one.csv").read_text(),
)
case(
    "a copy while it is open",
    ["shop.db", ".save copy.db"],
    "",
    check=in_file(
        "copy.db",
        ("SELECT count(*) FROM books", [(4,)]),
        ("SELECT name FROM sqlite_schema WHERE type = 'index'", [("books_by_author",)]),
    ),
)
case(
    "a copy comes back",
    ["shop.db", ".backup 'my copy.db'", "DELETE FROM books", ".restore 'my copy.db'", "SELECT count(*) FROM books"],
    "4\n",
)
case(
    "another file",
    ["shop.db", ".open other.db", "CREATE TABLE x (y)", ".tables"],
    "x\n",
    check=in_file("other.db", ("SELECT count(*) FROM x", [(0,)])),
)
case(
    "how many rows were changed",
    ["shop.db", ".changes on", "UPDATE books SET price = price + 1 WHERE author = 1"],
    "changes: 2   total_changes: 2\n",
)
case(
    "a plan as a tree",
    [
        "shop.db",
        "EXPLAIN QUERY PLAN SELECT a.name, count(*) FROM authors a JOIN books b ON b.author = a.id GROUP BY a.id",
    ],
    check=lambda h, o: None if o.startswith("QUERY PLAN\n├─ SCAN") and "\n└─ SEARCH b USING" in o else o,
)
case(
    "a plan with parts",
    ["shop.db", "EXPLAIN QUERY PLAN SELECT id FROM books UNION SELECT id FROM authors"],
    check=lambda h, o: None if re.search(r"└─ .*\n   ├─ ", o) and "│  └─ " in o else o,
)
case("the beginning of a command is enough", ["shop.db", ".tab"], "authors\nbooks\ncheap\n")
case("no such command", ["shop.db", ".fly"], "", err="No such command: .fly", code=1)
case("a command without its words", ["shop.db", ".import"], "", err="usage: .import FILE TABLE", code=1)
case(
    "everything as SQL",
    ["shop.db", ".dump"],
    check=lambda h, o: (
        lambda d: (
            d.executescript(o),
            None
            if d.execute("SELECT count(*), sum(price) FROM books").fetchall() == [(4, 31.55)]
            and d.execute("SELECT count(*) FROM cheap").fetchone() == (3,)
            else "not the same",
        )[1]
    )(sqlite3.connect(":memory:")),
)
case("a table of a word list", ["-separator", "\\t", "shop.db", "SELECT 1, 2"], "1\t2\n")
case("the version", ["--version"], "3.55.0\n")
case("a wrong option", ["-fly"], "", err="usage: sqlite3", code=2)
case(
    "full text search, JSON, mathematics, REGEXP",
    [
        ":memory:",
        "CREATE VIRTUAL TABLE t USING fts5(x); INSERT INTO t VALUES ('the quick fox'), ('a slow dog'); SELECT x FROM t WHERE t MATCH 'qui*'; SELECT '{\"a\":[1,2]}' ->> '$.a[1]'; SELECT round(sqrt(2), 3); SELECT 'abc' REGEXP '^a.c$'",
    ],
    "the quick fox\n2\n1.414\n1\n",
)
case(
    "a million rows",
    [
        ":memory:",
        "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n LIMIT 1000000) SELECT count(*), sum(i) FROM n",
    ],
    "1000000|500000500000\n",
)


def files(name, text, argv, want, **kw):
    global good, bad
    if WORD not in name:
        return
    with tempfile.TemporaryDirectory() as t:
        home = pathlib.Path(t)
        for f, b in text.items():
            (home / f).write_text(b)
        r, out, e = run(home, argv)
        if (r, out) == (0, want) and not e:
            good += 1
        else:
            bad += 1
            print(f"FAIL {name}: {r} {out!r} {e!r}, wanted {want!r}")


files(
    "CSV becomes a table",
    {"a b.csv": 'name,price\n"Pen, blue",1.5\nInk,12\n'},
    [":memory:", ".import 'a b.csv' things", "SELECT name, price, typeof(price) FROM things"],
    "Pen, blue|1.5|real\nInk|12.0|real\n",
)
files(
    "a file with statements and commands",
    {
        "s.sql": ".headers on\nCREATE TABLE t (a, b);\nINSERT INTO t VALUES (1, 2);\n.read more.sql\n",
        "more.sql": "SELECT * FROM t;\n",
    },
    [":memory:", ".read s.sql"],
    "a|b\n1|2\n",
)


def typed(name, keys, want):
    """in a terminal: arrow keys, older lines, two lines for one statement"""
    global good, bad
    if WORD not in name:
        return
    pid, fd = pty.fork()
    if not pid:
        os.environ.update(ENV, TERM="xterm", COLUMNS="80")
        os.execv(APP, [APP, "sqlite3", ":memory:"])
    out = b""

    def read(s):
        nonlocal out
        end = time.time() + s
        while time.time() < end and select.select([fd], [], [], max(0, end - time.time()))[0]:
            try:
                b = os.read(fd, 65536)
            except OSError:
                return
            if not b:
                return
            out += b
            if out.endswith(b"C") and re.search(rb"\r\x1b\[\d+C$", out):
                return

    read(5)
    for k in keys:
        os.write(fd, k)
        read(1)
    os.write(fd, b"\x04")
    try:
        while True:
            b = os.read(fd, 65536)
            if not b:
                break
            out += b
    except OSError:
        pass
    code = os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])
    s = out.decode(errors="replace")
    if want in s and code == 0:
        good += 1
    else:
        bad += 1
        print(f"FAIL {name}: {code} {s[-600:]!r}, wanted {want!r}")


UP, LEFT, HOME, DEL = b"\x1b[A", b"\x1b[D", b"\x1b[H", b"\x1b[3~"
typed("a word is corrected in the middle", [b"SELECT 'nmaste';", LEFT * 6, LEFT, b"a", b"\r"], "│ namaste   │")
typed(
    "an older line again, changed",
    [b"SELECT 11;\r", b"SELECT 22;\r", UP, UP, HOME, DEL * 6, b"VALUES (7),(", b"\x05", b"\x7f", b");\r"],
    "│       7 │",
)
typed("a statement of two lines", [b"SELECT 5\r", b"+ 6 AS sum;\r"], "│ sum │")
typed(
    "letters of two bytes are deleted as a whole", ["SELECT 'aéü".encode(), b"\x7f", b"\x7f", b"b' AS x;\r"], "│ ab │"
)

print(f"{good} of {good + bad} checks of sqlite3 passed")
sys.exit(bad > 0)
