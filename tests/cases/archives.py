# SPDX-License-Identifier: GPL-3.0-or-later
"""Archives: what is unpacked, and what is in the archive afterwards."""

import gzip, io, tarfile, zipfile


def zipped(**files):
    o = io.BytesIO()
    with zipfile.ZipFile(o, "w", zipfile.ZIP_DEFLATED) as z:
        for n, t in files.items():
            z.writestr(n.replace("__", "/").replace("_dot_", "."), t)
    return o.getvalue()


def tarred(mode="w:gz", **files):
    o = io.BytesIO()
    with tarfile.open(fileobj=o, mode=mode) as z:
        for n, t in files.items():
            i = tarfile.TarInfo(n.replace("__", "/").replace("_dot_", "."))
            i.size, i.mtime = len(t), 1700000000
            z.addfile(i, io.BytesIO(t.encode()))
    return o.getvalue()


def names(*want):
    def f(b):
        z = zipfile.ZipFile(io.BytesIO(b))
        bad = z.testzip()
        return f"{bad} is damaged" if bad else None if sorted(z.namelist()) == sorted(want) else f"{z.namelist()}"

    return f


A = dict(docs__a_dot_txt="one", docs__deep__b_dot_txt="two" * 500, c_dot_md="three")
arc = lambda name, file, data, script, want, more=None, **k: case(
    "archives: " + name,
    "archiver",
    ["~/Downloads/" + file],
    "wait 0.4\n" + script + "\nwait 0.5",
    {"Downloads/" + file: data, **(more or {})},
    want,
    size="780x520",
    **k,
)
ALL = {"Downloads/x/docs/a.txt": "one", "Downloads/x/docs/deep/b.txt": "two" * 500, "Downloads/x/c.md": "three"}
arc("unpack a zip file", "x.zip", zipped(**A), "click 570 23", ALL)
arc("unpack a tar.gz file", "x.tar.gz", tarred(**A), "click 570 23", ALL)
arc("unpack a tar file", "x.tar", tarred("w", **A), "click 570 23", ALL)
arc("unpack a single packed file", "x.txt.gz", gzip.compress(b"hello"), "click 570 23", {"Downloads/x.txt": "hello"})
arc(
    "one folder inside needs no folder around it",
    "x.zip",
    zipped(top__a_dot_txt="1", top__b_dot_txt="2"),
    "click 570 23",
    {"Downloads/top/a.txt": "1", "Downloads/x/top/a.txt": None},
)
arc(
    "nothing gets out of the folder",
    "x.zip",
    zipped(**{"../evil": "bad", "docs/../../../evil2": "bad", "/evil3": "bad", "ok": "good"}),
    "click 570 23",
    {"Downloads/x/ok": "good", "evil": None, "Downloads/evil": None, "evil2": None, "Downloads/evil2": None},
)
arc(
    "nothing gets out of the folder with tar",
    "x.tar.gz",
    tarred(**{"../evil": "bad", "docs/../../../evil2": "bad", "ok": "good"}),
    "click 570 23",
    {"Downloads/x/ok": "good", "evil": None, "Downloads/evil": None, "evil2": None},
)
arc(
    "delete a folder from a zip file",
    "x.zip",
    zipped(**A),
    "click 300 125\nkey delete\nwait 0.1\nclick 545 312\nwait 0.4",
    {"Downloads/x.zip": names("c.md")},
)
arc(
    "add a file to a folder of a zip file",
    "x.zip",
    zipped(**A),
    "double 300 125\nwait 0.2\ndrop ~/new.txt\nwait 0.4",
    {"Downloads/x.zip": names("docs/a.txt", "docs/deep/b.txt", "c.md", "docs/new.txt")},
    {"new.txt": "new"},
)
arc(
    "a file that is already there is replaced",
    "x.zip",
    zipped(**A),
    "drop ~/c.md\nwait 0.4",
    {
        "Downloads/x.zip": lambda b: (
            names("docs/a.txt", "docs/deep/b.txt", "c.md")(b)
            or (None if zipfile.ZipFile(io.BytesIO(b)).read("c.md") == b"newer" else "the old text is still there")
        )
    },
    {"c.md": "newer"},
)
arc("open a file inside", "x.tar.gz", tarred(**A), "double 300 159\nwait 0.4", {}, said=["launch: ", "c.md"])
arc("no archive at all", "x.zip", b"nothing of the kind", "click 570 23", {"Downloads/x.zip": b"nothing of the kind"})
arc("a file that ends too early", "x.tar.gz", tarred(**A)[:150], "click 570 23", {})
