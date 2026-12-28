# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra DB Studio: what is changed in the window is in the file afterwards. Python's own SQLite is the judge."""

import csv, io, json, os, sqlite3, struct, tempfile, zipfile, zlib

SHOP = """
CREATE TABLE authors (id INTEGER PRIMARY KEY, name TEXT NOT NULL, country TEXT, born INTEGER);
CREATE TABLE books (id INTEGER PRIMARY KEY, title TEXT NOT NULL, author_id INTEGER NOT NULL REFERENCES authors(id), price REAL CHECK (price > 0), stock INTEGER NOT NULL DEFAULT 0);
CREATE TABLE items (order_id INTEGER, book_id INTEGER REFERENCES books(id), count INTEGER NOT NULL DEFAULT 1, note TEXT, PRIMARY KEY (order_id, book_id)) WITHOUT ROWID;
CREATE VIEW cheap AS SELECT title, price FROM books WHERE price < 9;
CREATE INDEX books_by_author ON books (author_id);
CREATE TABLE log (what TEXT);
CREATE TRIGGER gone AFTER DELETE ON books BEGIN INSERT INTO log VALUES ('gone: ' || OLD.title); END;
INSERT INTO authors VALUES (1,'Jane Austen','England',1775),(2,'Premchand','India',1880),(3,'Homer','Greece',NULL);
INSERT INTO books VALUES (1,'Emma',1,9.5,12),(2,'Persuasion',1,8.25,3),(3,'Godaan',2,8.8,22),(4,'Gaban',2,7.4,6);
INSERT INTO items VALUES (1,1,1,'a'),(1,3,2,NULL),(2,4,1,'b');
"""


def db(sql=SHOP):
    with tempfile.NamedTemporaryFile(suffix=".db") as f:
        d = sqlite3.connect(f.name)
        d.executescript(sql)
        d.commit()
        d.close()
        return open(f.name, "rb").read()


def rows(*want):
    """pairs of a statement and the rows it has to give"""

    def f(b):
        with tempfile.NamedTemporaryFile(suffix=".db") as t:
            t.write(b)
            t.flush()
            d = sqlite3.connect(t.name)
            if d.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
                return "the file is damaged"
            for q, w in want:
                g = d.execute(q).fetchall()
                if g != w:
                    return f"{q}\n gives {g}\n wanted {w}"

    return f


F = "shop.db"
OPEN = {F: db()}


def shop(name, script, *want, files=None, more=None, **kw):
    # the first table of the list is "authors"; the sheet begins at x 232 + 40
    case(
        f"databases: {name}",
        "dbstudio",
        ["~/" + F],
        script,
        files={**OPEN, **(files or {})},
        want={F: rows(*want), **(more or {})},
        size="1100x700",
        **kw,
    )


SAVE = "key ctrl+s; wait 0.2"
CELL = "click @Jane Austen; "

shop(
    "a cell is changed with Enter, and with a letter",
    CELL + "key enter; key end; type  (novels); key enter; wait 0.1; type P; type rem; key enter; wait 0.1; " + SAVE,
    ("SELECT id, name FROM authors", [(1, "Jane Austen (novels)"), (2, "Prem"), (3, "Homer")]),
)
shop(
    "numbers stay numbers, an empty field of numbers is NULL, one of texts is empty",
    "click @1775; type 1776; key enter; wait 0.1; key enter; key ctrl+a; key backspace; key enter; wait 0.1; click @India; key enter; key ctrl+a; key backspace; key enter; wait 0.1; "
    + SAVE,
    (
        "SELECT born, typeof(born), country FROM authors",
        [(1776, "integer", "England"), (None, "null", ""), (None, "null", "Greece")],
    ),
)
shop(
    "Esc leaves the old value, Tab goes on to the next field",
    CELL + "type x; key esc; key enter; key ctrl+a; type Jane; key tab; type France; key enter; wait 0.1; " + SAVE,
    ("SELECT name, country FROM authors WHERE id = 1", [("Jane", "France")]),
)
shop(
    "nothing is saved without Save changes",
    CELL + "type x; key enter; wait 0.2",
    ("SELECT name FROM authors WHERE id = 1", [("Jane Austen",)]),
)
shop(
    "Del means NULL, for all chosen rows; a rule of the table is kept",
    "click @England; key shift+down; key delete; wait 0.1; click @Homer; key delete; wait 0.2; " + SAVE,
    ("SELECT name, country FROM authors", [("Jane Austen", None), ("Premchand", None), ("Homer", "Greece")]),
)
shop(
    "Ctrl+Z takes changes back one by one",
    CELL
    + "type A; key enter; wait 0.1; type B; key enter; wait 0.1; type C; key enter; wait 0.1; key ctrl+z; wait 0.1; key ctrl+z; wait 0.1; "
    + SAVE,
    ("SELECT name FROM authors", [("A",), ("Premchand",), ("Homer",)]),
)
shop(
    "rows are deleted, triggers work, foreign keys protect",
    "click @books; wait 0.2; click @Persuasion; key ctrl+delete; wait 0.2; click @Emma; key ctrl+delete; wait 0.2; "
    + SAVE,
    ("SELECT title FROM books", [("Emma",), ("Godaan",), ("Gaban",)]),
    ("SELECT what FROM log", [("gone: Persuasion",)]),
)
shop(
    "deleting is taken back with everything it did",
    "click @books; wait 0.2; click @Persuasion; key ctrl+delete; wait 0.2; key ctrl+z; wait 0.2; click @log; wait 0.2; click @plus|Row; wait 0.2; type hello; key enter; wait 0.2; "
    + SAVE,
    ("SELECT count(*) FROM books", [(4,)]),
    ("SELECT what FROM log", [("hello",)]),
)
shop(
    "a table without row numbers is changed by its key",
    "click @items; wait 0.2; click @b; type changed; key enter; wait 0.1; key up; key ctrl+delete; wait 0.2; " + SAVE,
    ("SELECT * FROM items", [(1, 1, 1, "a"), (2, 4, 1, "changed")]),
)
shop(
    "a new row with the form: the author is chosen by name",
    "click @books; wait 0.2; click @plus|Row; wait 0.2; type Nirmala; click @search; wait 0.2; type prem; wait 0.2; click @Premchand; wait 0.2; click @Add; wait 0.2; "
    + SAVE,
    ("SELECT id, title, author_id, price, stock FROM books WHERE id > 4", [(5, "Nirmala", 2, None, 0)]),
)
shop(
    "the form changes a row and sets NULL",
    "click @books; wait 0.2; click @Emma; key ctrl+e; wait 0.2; type Emma (1815); click @minus#4; wait 0.1; click @Apply; wait 0.2; "
    + SAVE,
    ("SELECT title, price, stock FROM books WHERE id = 1", [("Emma (1815)", None, 12)]),
)
shop(
    "a duplicate gets a new number",
    "click @books; wait 0.2; click @Godaan; key ctrl+d; wait 0.2; " + SAVE,
    ("SELECT * FROM books WHERE id > 3", [(4, "Gaban", 2, 7.4, 6), (5, "Godaan", 2, 8.8, 22)]),
)
shop(
    "cells are pasted, and new rows below the last one",
    "setclip clip.txt; click @Homer; key ctrl+v; wait 0.2; " + SAVE,
    (
        "SELECT name, country, born FROM authors",
        [
            ("Jane Austen", "England", 1775),
            ("Premchand", "India", 1880),
            ("Sappho", "Greece", None),
            ("Kalidasa", "India", 400),
            ("O'Brien", None, 1911),
        ],
    ),
    files={"clip.txt": "Sappho\tGreece\t\nKalidasa\tIndia\t400\nO'Brien\t\t1911\n"},
)
shop(
    "one value is pasted into all chosen rows",
    "setclip clip.txt; click @England; key shift+down; key shift+down; key ctrl+v; wait 0.2; " + SAVE,
    ("SELECT DISTINCT country FROM authors", [("Earth",)]),
    files={"clip.txt": "Earth"},
)
shop(
    "a condition, a word, and copying what is left",
    "click @books; wait 0.2; key ctrl+f; type price < 9 and stock > 5; wait 0.5; click @Godaan; key ctrl+a; wait 0.1; key ctrl+c; clip a.txt; key ctrl+f; key ctrl+a; type perSUA; wait 0.5; click @Persuasion; key ctrl+c; clip b.txt",
    ("SELECT count(*) FROM books", [(4,)]),
    more={"a.txt": "3\tGodaan\t2\t8.8\t22\n4\tGaban\t2\t7.4\t6\n", "b.txt": "Persuasion"},
)
shop(
    "a filter does not hide what a wrong condition means",
    "click @books; wait 0.2; key ctrl+f; type prize > 9; wait 0.5; list a.txt",
    ("SELECT 1", [(1,)]),
    more={"a.txt": lambda b: None if b"no such column: prize" in b and b"Emma" in b else b.decode()},
)
shop(
    "the headings sort, the other way round, and not at all",
    "click @books; wait 0.2; click @Emma; click @price; wait 0.2; key ctrl+home; key ctrl+c; clip a.txt; click @price; wait 0.2; key ctrl+home; key ctrl+c; clip b.txt; click @price; wait 0.2; key ctrl+home; key ctrl+c; clip c.txt",
    ("SELECT 1", [(1,)]),
    more={"a.txt": "7.4", "b.txt": "9.5", "c.txt": "9.5"},
)
shop(
    "a view cannot be changed",
    "click @cheap; wait 0.2; click @Gaban; key enter; wait 0.1; list a.txt",
    ("SELECT 1", [(1,)]),
    more={"a.txt": lambda b: None if b"A view shows what a statement finds" in b else b.decode()},
)
shop(
    "where a value points to, and what points to a row",
    "click @books; wait 0.2; click @2#3; wait 0.1; right @Gaban; wait 0.2; click @Rows of items for it; wait 0.3; list a.txt",
    ("SELECT 1", [(1,)]),
    more={
        "a.txt": lambda b: None if b"book_id = 4" in b and b"1 row meet" in b.replace(b"rows", b"row") else b.decode()
    },
)
shop(
    "a long text is changed beside the sheet",
    CELL
    + "key ctrl+i; wait 0.2; click 960 300; key ctrl+a; type Line one; key enter; type Line two; click @Apply; wait 0.2; "
    + SAVE,
    ("SELECT name FROM authors WHERE id = 1", [("Line one\nLine two",)]),
)
shop(
    "statements: several at once, and one step back",
    "click @plus|Query; wait 0.1; type INSERT INTO log VALUES ('a')\\; UPDATE books SET price = price + 1 WHERE author_id = 2\\; SELECT count(*) FROM log\\;; key f5; wait 0.4; click @books; wait 0.3; key ctrl+z; wait 0.3; click @plus|Query; wait 0.1; type DELETE FROM log\\; INSERT INTO log VALUES ('b')\\;; key f5; wait 0.4; "
    + SAVE,
    ("SELECT what FROM log", [("b",)]),
    ("SELECT price FROM books", [(9.5,), (8.25,), (8.8,), (7.4,)]),
)
shop(
    "a mistake stops, what came before it stays until it is taken back",
    "click @plus|Query; wait 0.1; type INSERT INTO log VALUES ('a')\\; INSERT INTO nowhere VALUES (1)\\; INSERT INTO log VALUES ('b')\\;; key f5; wait 0.4; list a.txt; "
    + SAVE,
    ("SELECT what FROM log", [("a",)]),
    more={"a.txt": lambda b: None if b"no such table: nowhere" in b else b.decode()},
)
shop(
    "Ctrl+Enter runs the statement at the cursor",
    "click @plus|Query; wait 0.1; type INSERT INTO log VALUES ('a\\;1')\\;; key enter; type INSERT INTO log VALUES ('b')\\;; key enter; type INSERT INTO log VALUES ('c')\\;; key up; key ctrl+enter; wait 0.4; key up; key home; key ctrl+enter; wait 0.4; "
    + SAVE,
    ("SELECT what FROM log", [("b",), ("a;1",)]),
)
shop(
    "an endless statement can be stopped, the window stays",
    "click @plus|Query; wait 0.1; type WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n) SELECT max(i) FROM n; key f5; wait 0.4; click @Stop; wait 0.4; list a.txt; click @books; wait 0.2; click @Emma; type E; key enter; wait 0.2; "
    + SAVE,
    ("SELECT title FROM books WHERE id = 1", [("E",)]),
    more={"a.txt": lambda b: None if b"Stopped" in b else b.decode()},
)
shop(
    "stopping a change forgets only what was said",
    "click @Homer; type H; key enter; wait 0.2; click @plus|Query; wait 0.1; type INSERT INTO log WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n) SELECT i FROM n; key f5; wait 0.4; click @Stop; wait 0.2; list a.txt; click @Stop it; wait 0.6; list b.txt; click @plus|Query; wait 0.1; type INSERT INTO log VALUES ('after'); key f5; wait 0.3; "
    + SAVE,
    ("SELECT what FROM log", [("after",)]),
    ("SELECT name FROM authors WHERE id = 3", [("Homer",)]),
    more={
        "a.txt": lambda b: None if b"also forgets the other changes" in b else b.decode(),
        "b.txt": lambda b: None if b"Stopped" in b else b.decode(),
    },
)
shop(
    "words are completed: tables, and columns behind the dot of a short name",
    "click @plus|Query; wait 0.1; type SELECT b.ti; key tab; type  FROM bo; key down; key up; key tab; type  b; type  WHERE b.; key down; key down; key tab; type  = 2; key ctrl+a; key ctrl+c; clip a.txt; key f5; wait 0.4; list b.txt",
    ("SELECT 1", [(1,)]),
    more={
        "a.txt": "SELECT b.title FROM books b WHERE b.author_id = 2",
        "b.txt": lambda b: None if b"\tGodaan" in b and b"\tGaban" in b else b.decode(),
    },
)
shop(
    "the formatter keeps the meaning",
    "click @plus|Query; wait 0.1; type select a.name, count(*) from authors a join books b on b.author_id=a.id where a.name<>'x from y' group by a.id having count(*)>1 order by 2\\;; click @wand|Format; wait 0.2; key ctrl+a; key ctrl+c; clip a.txt; key right; key f5; wait 0.4; list b.txt",
    ("SELECT 1", [(1,)]),
    more={
        "a.txt": lambda b: (
            None
            if b.startswith(b"SELECT a.name")
            and b"\nFROM authors a" in b
            and b"'x from y'" in b
            and b"\nGROUP BY a.id" in b
            else b.decode()
        ),
        "b.txt": lambda b: None if b"\tPremchand" in b else b.decode(),
    },
)
CSV = 'name,price,day\nPen,1.5,2026-01-02\n"Paper, ""blue""",12,2026-02-03\n"two\nlines",,\n'
shop(
    "a CSV file becomes a table",
    "drop ~/things.csv; wait 0.3; click @Bring in; wait 0.5; " + SAVE,
    (
        "SELECT *, typeof(price) FROM things",
        [
            ("Pen", 1.5, "2026-01-02", "real"),
            ('Paper, "blue"', 12.0, "2026-02-03", "real"),
            ("two\nlines", None, "", "null"),
        ],
    ),
    files={"things.csv": CSV},
)
shop(
    "a CSV file without headings, with another name",
    "drop ~/n.csv; wait 0.3; click @field1; key ctrl+a; type city; wait 0.1; click @Bring in; wait 0.5; " + SAVE,
    ("SELECT city, field2 FROM n", [("Oslo", 700000), ("Pune", 3100000)]),
    files={"n.csv": "Oslo;700000\nPune;3100000\n"},
)
shop(
    "a CSV file for an existing table; one bad line brings nothing in",
    "drop ~/a.csv; wait 0.3; click @A new table; wait 0.2; click @authors; wait 0.2; click @Bring in; wait 0.5; key esc; drop ~/b.csv; wait 0.3; click @A new table; wait 0.2; click @authors; wait 0.2; click @Bring in; wait 0.5; key esc; wait 0.1; "
    + SAVE,
    (
        "SELECT id, name, born FROM authors",
        [(1, "Jane Austen", 1775), (2, "Premchand", 1880), (3, "Homer", None), (7, "Sappho", -630)],
    ),
    files={
        "a.csv": "id,name,country,born\n7,Sappho,Greece,-630\n",
        "b.csv": "id,name,country,born\n8,Ovid,Italy,-43\n7,Twice,,\n",
    },
)


def table_csv(b):
    r = list(csv.reader(io.StringIO(b.decode())))
    return (
        None
        if r
        == [
            ["id", "name", "country", "born"],
            ["1", "Jane Austen", "England", "1775"],
            ["2", "Premchand", "India", "1880"],
            ["3", "Homer", "Greece", ""],
        ]
        else str(r)
    )


def table_xlsx(b):
    z = zipfile.ZipFile(io.BytesIO(b))
    s = z.read("xl/worksheets/sheet1.xml").decode() + (
        z.read("xl/sharedStrings.xml").decode() if "xl/sharedStrings.xml" in z.namelist() else ""
    )
    return None if "Premchand" in s and "<v>1880</v>" in s else s[:3000]


def exported(kind, test):
    shop(
        f"export as {kind}",
        f"click @more; wait 0.2; click @Export; wait 0.3; key ctrl+a; type out.{kind}; key enter; wait 0.4",
        ("SELECT 1", [(1,)]),
        more={f"out.{kind}": test},
    )


exported("csv", table_csv)
exported("xlsx", table_xlsx)
exported(
    "json",
    lambda b: None if json.loads(b)[2] == {"id": 3, "name": "Homer", "country": "Greece", "born": None} else b.decode(),
)
exported(
    "sql",
    lambda b: (
        None if b.count(b"INSERT INTO authors VALUES (") == 3 and b"(3, 'Homer', 'Greece', NULL)" in b else b.decode()
    ),
)
exported(
    "md", lambda b: None if b.startswith(b"| id | name | country | born |\n") and b.count(b"\n") == 5 else b.decode()
)
exported("html", lambda b: None if b.count(b"<tr>") == 4 and b"<td>Homer</td>" in b else b.decode())
shop(
    "a new table, made with clicks",
    "click @plus|Table; wait 0.2; type wishes; click @name; type title; click @name; type author; click @–#3; wait 0.2; click @authors; wait 0.2; click @Make it; wait 0.3; "
    + SAVE,
    (
        "SELECT sql FROM sqlite_schema WHERE name = 'wishes'",
        [("CREATE TABLE wishes (\n  id INTEGER PRIMARY KEY,\n  title TEXT,\n  author TEXT REFERENCES authors(id)\n)",)],
    ),
)
shop(
    "a column is added, renamed and removed",
    "click @books; wait 0.2; click @0 Structure; wait 0.1; click @plus|Column; wait 0.2; type pages; click @NULL; type 100; click @Add; wait 0.3; click @edit#2; wait 0.2; key ctrl+a; type name; key enter; wait 0.3; click @trash#6; wait 0.2; click @Remove; wait 0.3; "
    + SAVE,
    ("SELECT * FROM books WHERE id = 1", [(1, "Emma", 1, 9.5, "100")]),
    ("SELECT group_concat(name) FROM pragma_table_info('books')", [("id,name,author_id,price,pages",)]),
)
shop(
    "a table is renamed: views, keys and triggers follow",
    "right @books; wait 0.2; click @Rename; wait 0.2; key ctrl+a; type volumes; key enter; wait 0.3; " + SAVE,
    ("SELECT count(*) FROM cheap", [(3,)]),
    ("SELECT \"table\" FROM pragma_foreign_key_list('items')", [("volumes",)]),
    ("SELECT tbl_name FROM sqlite_schema WHERE name = 'gone'", [("volumes",)]),
)
shop(
    "a table is changed as SQL, its rows, index and trigger stay",
    "click @books; wait 0.2; click @0 Structure; wait 0.1; click @code|Change as SQL; wait 0.2; key ctrl+a; type CREATE TABLE books (id INTEGER PRIMARY KEY, stock INTEGER, title TEXT NOT NULL COLLATE NOCASE, author_id INTEGER REFERENCES authors(id) ON DELETE CASCADE); click @Change it; wait 0.2; list a.txt; click @Change it; wait 0.4",
    ("SELECT * FROM books WHERE id = 3", [(3, 22, "Godaan", 2)]),
    (
        "SELECT name FROM sqlite_schema WHERE tbl_name = 'books' AND type <> 'table' ORDER BY 1",
        [("books_by_author",), ("gone",)],
    ),
    ("PRAGMA foreign_key_check", []),
    more={"a.txt": lambda b: None if b"These columns disappear with everything in them: price" in b else b.decode()},
)
shop(
    "an index is made and removed",
    "click @books; wait 0.2; click @0 Structure; wait 0.1; click @plus|Index; wait 0.2; click @title; click @price; click @Make it; wait 0.3; click @trash#8; wait 0.2; click @Remove; wait 0.3; "
    + SAVE,
    ("SELECT count(*) FROM sqlite_schema WHERE type = 'index' AND name LIKE 'books%'", [(1,)]),
)
shop(
    "a table is emptied and dropped, and comes back",
    "right @log; wait 0.2; click @Remove; wait 0.2; click @Remove; wait 0.3; key ctrl+z; wait 0.3; right @items; wait 0.2; click @Empty; wait 0.2; click @Empty it; wait 0.3; "
    + SAVE,
    ("SELECT count(*) FROM log", [(0,)]),
    ("SELECT count(*) FROM items", [(0,)]),
)


def png(w, h):
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + bytes([i, 80, 120]) * w for i in range(h))))
        + chunk(b"IEND", b"")
    )


PIC = png(40, 30)
case(
    "databases: a picture goes into a field and out again",
    "dbstudio",
    ["~/p.db"],
    "click @Data; wait 0.1; click @NULL; key ctrl+i; wait 0.2; click @File; wait 0.2; click @Read from a file; wait 0.3; click @p.png; wait 0.1; click @Open; wait 0.3; list a.txt; key ctrl+s; wait 0.2; click @File; wait 0.2; click @Write to a file; wait 0.3; key ctrl+a; type q.png; key enter; wait 0.3",
    files={
        "p.db": db("CREATE TABLE t (id INTEGER PRIMARY KEY, pic BLOB); INSERT INTO t VALUES (1, NULL)"),
        "p.png": PIC,
    },
    want={
        "q.png": lambda b: None if b == PIC else "not the same",
        "p.db": rows(("SELECT typeof(pic), length(pic) FROM t", [("blob", len(PIC))])),
        "a.txt": lambda b: None if "Picture, 40 × 30".encode() in b else b.decode(),
    },
    size="1100x700",
)
case(
    "databases: from nothing to a file",
    "dbstudio",
    [],
    "click @Just try something; wait 0.3; type CREATE TABLE t (a, b)\\; INSERT INTO t VALUES (1, 'x'), (2, 'y')\\;; key f5; wait 0.4; click @database; wait 0.2; click @Save a copy; wait 0.3; key ctrl+a; type ~/new.db; key enter; wait 0.5; click @t; wait 0.2; click @y; type z; key enter; wait 0.1; key ctrl+s; wait 0.3",
    want={"new.db": rows(("SELECT * FROM t", [(1, "x"), (2, "z")]))},
    size="1100x700",
)
case(
    "databases: the example, and its file is only made once",
    "dbstudio",
    [],
    "click @Example: a bookshop; wait 0.6; click @Gora; type Gora!; key enter; wait 0.1; key ctrl+s; wait 0.3; click @database; wait 0.2; click @The bookshop example; wait 0.4",
    want={
        "Documents/Bookshop.db": rows(
            ("SELECT count(*) FROM books", [(30,)]),
            ("SELECT title FROM books WHERE id = 8", [("Gora!",)]),
            ("SELECT count(*) FROM orders", [(300,)]),
            ("PRAGMA foreign_key_check", []),
        )
    },
    size="1100x700",
)
case(
    "databases: every lesson accepts its answer and not its example",
    "dbstudio",
    ["--check"],
    "",
    said=["20 lessons", "everything is in order"],
)
