# SPDX-License-Identifier: GPL-3.0-or-later
"""The start page of Vectra Office: new documents, templates, the last files, and the right app for a file."""

FILES = {
    "Documents/plan.docx": "x",
    "Documents/money.xlsx": "x",
    "Documents/talk.pptx": "x",
    "Documents/paper.pdf": "x",
    "Documents/picture.png": "x",
}
SIZE = "1180x740"

case("office: new document", "office", [], "click @New Document", said=["launch: writer"], size=SIZE)
case("office: new spreadsheet", "office", [], "click @New Spreadsheet", said=["launch: sheets"], size=SIZE)
case("office: new presentation", "office", [], "click @New Presentation", said=["launch: slides"], size=SIZE)
case("office: template", "office", [], "click @Budget", said=["launch: sheets '--template=Budget'"], size=SIZE)
case(
    "office: files of the documents folder",
    "office",
    [],
    "list ~/l",
    FILES,
    size=SIZE,
    check=lambda home, out: (
        next(
            (
                f"{n} is missing"
                for n in ("plan.docx", "money.xlsx", "talk.pptx", "paper.pdf")
                if n not in (home / "l").read_text()
            ),
            None,
        )
        or ("a picture is no document" if "picture.png" in (home / "l").read_text() else None)
    ),
)
case(
    "office: one kind only",
    "office",
    [],
    "click 88 105\nwait 0.1\nlist ~/l",
    FILES,
    size=SIZE,
    check=lambda home, out: (
        None
        if "plan.docx" in (t := (home / "l").read_text())
        and "money.xlsx" not in t
        and "Letter" in t
        and "Budget" not in t
        else t
    ),
)
case(
    "office: search",
    "office",
    [],
    "click 618 21\ntype mon\nwait 0.1\nlist ~/l",
    FILES,
    size=SIZE,
    check=lambda home, out: None if "money.xlsx" in (t := (home / "l").read_text()) and "plan.docx" not in t else t,
)
case("office: a file goes to its app", "office", ["~/Documents/money.xlsx"], "", FILES, said=["sheets"], size=SIZE)
case(
    "office: converter and help",
    "office",
    [],
    "click @Convert files…\nwait 0.1\nclick @Help",
    said=["launch: converter", "launch: help"],
    size=SIZE,
)
