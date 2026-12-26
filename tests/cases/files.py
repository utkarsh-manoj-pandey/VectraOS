# SPDX-License-Identifier: GPL-3.0-or-later
"""Files: whatever happens, nothing may get lost that nobody wanted to lose."""

import io, os, zipfile, tarfile


def tree(home, sub=""):
    """→ {path: contents}, folders end with "/", links have "→ target"; without the settings"""
    out = {}
    for d, dirs, files in os.walk(home / sub):
        for n in dirs + files:
            p = os.path.join(d, n)
            r = os.path.relpath(p, home / sub)
            if r.split("/")[0] in (".config", ".cache", "out.png", ".local") and not sub:
                continue
            if os.path.islink(p):
                out[r] = "→ " + os.readlink(p).replace(str(home), "~")
            elif os.path.isdir(p):
                if not os.listdir(p):
                    out[r + "/"] = None
            else:
                out[r] = open(p, errors="replace").read()
    return out


def files(name, start, script, before, after, trash=None, check=None, prepare=None, **kw):
    """after: everything that is in the home folder in the end; trash: names in the trash → where they come from"""

    def look(home, out):
        got = tree(home)
        if got != after:
            miss = {k: v for k, v in after.items() if got.get(k, 0) != v}
            more = {k: v for k, v in got.items() if after.get(k, 0) != v}
            return f"missing or different: {miss}\n  instead: {more}\n{out[-600:]}"
        t = tree(home, ".local/share/Trash") if (home / ".local/share/Trash").exists() else {}
        note = {
            k[5:-10]: v.split("Path=")[1].split("\n")[0].replace(str(home), "~")
            for k, v in t.items()
            if k.startswith("info/") and v
        }
        there = {k.split("/")[1] for k in t if k.startswith("files/") and k != "files/"}
        if note != (trash or {}) or there != set(trash or {}):
            return f"in the trash: {there}, notes: {note}"
        return check(home, out) if check else None

    case("files: " + name, "files", start, "wait 0.3\n" + script + "\nwait 0.35", before, check=look, **kw)


GO = lambda p: f"key ctrl+l\nkey ctrl+a\ntype {p}\nkey enter\nwait 0.15\n"
BOTH, REPLACE, CANCEL = "\nwait 0.1\nclick 660 368\n", "\nwait 0.1\nclick 555 368\n", "\nwait 0.1\nclick 455 368\n"
AB = {"a/one.txt": "new", "b/one.txt": "old"}

# ---- copying and moving
files(
    "copy",
    ["~/a/one.txt"],
    "key ctrl+c\n" + GO("~/b") + "key ctrl+v",
    {"a/one.txt": "1", "b/x": "x"},
    {"a/one.txt": "1", "b/one.txt": "1", "b/x": "x"},
)
files(
    "move",
    ["~/a/one.txt"],
    "key ctrl+x\n" + GO("~/b") + "key ctrl+v",
    {"a/one.txt": "1", "b/x": "x"},
    {"a/": None, "b/one.txt": "1", "b/x": "x"},
)
files(
    "copy into the same folder",
    ["~/a/one.txt"],
    "key ctrl+c\nkey ctrl+v",
    {"a/one.txt": "1"},
    {"a/one.txt": "1", "a/one 2.txt": "1"},
)
files("move into the same folder", ["~/a/one.txt"], "key ctrl+x\nkey ctrl+v", {"a/one.txt": "1"}, {"a/one.txt": "1"})
files(
    "the name is taken: keep both",
    ["~/a/one.txt"],
    "key ctrl+c\n" + GO("~/b") + "key ctrl+v" + BOTH,
    AB,
    {**AB, "b/one 2.txt": "new"},
)
files(
    "the name is taken: replace",
    ["~/a/one.txt"],
    "key ctrl+c\n" + GO("~/b") + "key ctrl+v" + REPLACE,
    AB,
    {"a/one.txt": "new", "b/one.txt": "new"},
)
files(
    "the name is taken: replace by moving",
    ["~/a/one.txt"],
    "key ctrl+x\n" + GO("~/b") + "key ctrl+v" + REPLACE,
    AB,
    {"a/": None, "b/one.txt": "new"},
)
files("the name is taken: cancel", ["~/a/one.txt"], "key ctrl+x\n" + GO("~/b") + "key ctrl+v" + CANCEL, AB, AB)

# ---- replacing must not destroy what it cannot bring back
files(
    "replace the folder that the file is in",
    ["~/a/a"],
    "key ctrl+x\n" + GO("~") + "key ctrl+v" + REPLACE,
    {"a/a": "precious", "a/b": "2"},
    {"a/a": "precious", "a/b": "2"},
)
files(
    "replace the folder that the folder is in",
    ["~/a"],
    "key down\nkey ctrl+x\n" + GO("~") + "key ctrl+v" + REPLACE,
    {"a/a/x": "1", "a/b": "2"},
    {"a/a/x": "1", "a/b": "2"},
)


D1 = {
    "x/d/1": "new 1",
    "x/d/2": "new 2",
    "x/d/deep/5": "new 5",
    "y/d/2": "old 2",
    "y/d/3": "old 3",
    "y/d/deep/4": "old 4",
}
MERGED = {"y/d/1": "new 1", "y/d/2": "new 2", "y/d/3": "old 3", "y/d/deep/4": "old 4", "y/d/deep/5": "new 5"}
files(
    "folders are merged: copy",
    ["~/x"],
    "key down\nkey ctrl+c\n" + GO("~/y") + "key ctrl+v" + REPLACE,
    D1,
    {**{k: v for k, v in D1.items() if k[0] == "x"}, **MERGED},
)
files(
    "folders are merged: move",
    ["~/x"],
    "key down\nkey ctrl+x\n" + GO("~/y") + "key ctrl+v" + REPLACE,
    D1,
    {"x/": None, **MERGED},
)
files(
    "a file in place of a folder",
    ["~/x/d"],
    "key ctrl+x\n" + GO("~/y") + "key ctrl+v" + REPLACE,
    {"x/d": "file", "y/d/1": "1"},
    {"x/": None, "y/d": "file"},
)
files(
    "a folder in place of a file",
    ["~/x"],
    "key down\nkey ctrl+x\n" + GO("~/y") + "key ctrl+v" + REPLACE,
    {"x/d/1": "1", "y/d": "file"},
    {"x/": None, "y/d/1": "1"},
)
files(
    "a folder into itself",
    ["~/a"],
    "key down\nkey ctrl+c\n" + GO("~/a/sub") + "key ctrl+v",
    {"a/sub/x": "1"},
    {"a/sub/x": "1"},
)

# ---- names
ODD = {
    "o/-rf": "1",
    'o/it\'s "odd".txt': "2",
    "o/ä ö 漢.txt": "3",
    "o/ two  spaces ": "4",
    "o/$(date);x": "5",
    "p/x": "x",
}
files(
    "odd names: copy",
    ["~/o"],
    "key ctrl+a\nkey ctrl+c\n" + GO("~/p") + "key ctrl+v",
    ODD,
    {**ODD, **{"p" + k[1:]: v for k, v in ODD.items() if k[0] == "o"}},
)
files(
    "rename",
    ["~/a/one.txt"],
    "key f2\nwait 0.1\nkey ctrl+a\ntype two words.md\nkey enter",
    {"a/one.txt": "1"},
    {"a/two words.md": "1"},
)
files(
    "rename to a name that is taken",
    ["~/a/one.txt"],
    "key f2\nwait 0.1\nkey ctrl+a\ntype two\nkey enter",
    {"a/one.txt": "1", "a/two": "2"},
    {"a/one.txt": "1", "a/two": "2"},
)
files(
    "a new folder",
    ["~/a"],
    "key ctrl+shift+n\nwait 0.1\nkey ctrl+a\ntype fresh\nkey enter",
    {"a/x": "1"},
    {"a/x": "1", "a/fresh/": None},
)

# ---- trash
files(
    "into the trash",
    ["~/a/one.txt"],
    "key delete",
    {"a/one.txt": "1", "a/two": "2"},
    {"a/two": "2"},
    {"one.txt": "~/a/one.txt"},
)
files(
    "two of the same name in the trash",
    ["~/a/one.txt"],
    "key delete\nwait 0.3\n" + GO("~/b") + "key down\nkey delete",
    {"a/one.txt": "1", "b/one.txt": "2"},
    {"a/": None, "b/": None},
    {"one.txt": "~/a/one.txt", "one 2.txt": "~/b/one.txt"},
)
files(
    "back out of the trash",
    ["~/a/one.txt"],
    "key delete\nwait 0.3\n" + GO("~/.local/share/Trash/files") + "key ctrl+a\nwait 0.1\nclick 835 70",
    {"a/one.txt": "1", "a/two": "2"},
    {"a/one.txt": "1", "a/two": "2"},
)
files(
    "out of the trash into another folder",
    ["~/a/one.txt"],
    "key delete\nwait 0.3\n" + GO("~/.local/share/Trash/files") + "key ctrl+a\nkey ctrl+x\n" + GO("~/a") + "key ctrl+v",
    {"a/one.txt": "1", "a/two": "2"},
    {"a/one.txt": "1", "a/two": "2"},
)
files(
    "a folder beside the trash is not in the trash",
    ["--trash", "~/.local/share/Trash-old"],
    "",
    {".local/share/Trash-old/x": "1", "a": "1"},
    {"a": "1"},
    {"Trash-old": "~/.local/share/Trash-old"},
)
files(
    "--copy-to",
    ["--copy-to", "~/b", "~/a/one.txt", "~/a/two"],
    "",
    {**AB, "a/two": "2"},
    {**AB, "a/two": "2", "b/one 2.txt": "new", "b/two": "2"},
)

# ---- menus: what is written is what happens
files(
    "menu of an empty place, while something is selected",
    ["~/a/one.txt"],
    "right 800 500\nwait 0.1\nkey esc",
    {"a/one.txt": "1"},
    {"a/one.txt": "1"},
)

# ---- files from other windows
files(
    "three files dropped",
    ["~/b"],
    "drop ~/a/1\ndrop ~/a/2\ndrop ~/a/3",
    {"a/1": "1", "a/2": "2", "a/3": "3", "b/x": "x"},
    {"a/1": "1", "a/2": "2", "a/3": "3", "b/x": "x", "b/1": "1", "b/2": "2", "b/3": "3"},
)
files(
    "dropped into the trash",
    ["trash:"],
    "drop ~/a/1\ndrop ~/a/2",
    {"a/1": "1", "a/2": "2", "a/3": "3"},
    {"a/3": "3"},
    {"1": "~/a/1", "2": "~/a/2"},
)

# ---- archives
MANY = {f"m/{i:03} -x": str(i) for i in range(300)} | {"m/-rf": "minus"}


def packed(ending):
    def look(home, out):
        b = (home / f"m/m.{ending}").read_bytes()
        if ending == "zip":
            got = {
                n: zipfile.ZipFile(io.BytesIO(b)).read(n).decode() for n in zipfile.ZipFile(io.BytesIO(b)).namelist()
            }
        else:
            t = tarfile.open(fileobj=io.BytesIO(b))
            got = {m.name: t.extractfile(m).read().decode() for m in t.getmembers()}
        want = {k[2:]: v for k, v in MANY.items()}
        return None if got == want else f"{len(got)} files in the archive instead of {len(want)}"

    return look


for ending, go in (("zip", "key enter"), ("tar.gz", "click 640 390")):
    case(
        f"files: 301 files into a {ending} archive",
        "files",
        ["~/m"],
        f"wait 0.4\nkey ctrl+a\nright 250 95\nwait 0.1\nclick 327 342\nwait 0.15\nkey ctrl+a\ntype m.{ending}\n{go}\nwait 1.5",
        MANY,
        check=packed(ending),
    )
