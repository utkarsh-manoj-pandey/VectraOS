#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra System Guide against the system: every command has an entry, every option a tool names in its usage line is explained, and every
example (lines with "$ " and "> ") runs in a virtual machine without an error, in the order of the guide, in one home folder.

usage: tests/guide.py [--quick]        without the machine"""

import pathlib, re, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
KINDS = " (shell|code|apps|topic|system|users|disks)$"


def entries():
    name = None
    for x in (R / "build/share/guide").read_text().splitlines():
        if x.startswith("@"):
            name = re.sub(KINDS, "", x[1:])
            res[name] = []
        elif name and not x.startswith("#"):
            res[name].append(x)


res, bad = {}, []
entries()
box = subprocess.run([R / "build/user/box", "--list"], capture_output=True, text=True).stdout.split()
mk = (R / "tools/mksystem.py").read_text()
want = set(box) | set(re.findall(r"X\((\w\w+)\)", (R / "user/apps/apps.h").read_text()))
want |= set(re.search(r'LANGS = "([^"]+)"', mk)[1].split()) | set(
    re.findall(r'"([\w-]+)"', re.search(r"SELF = \[(.*?)\]", mk, re.S)[1])
)
want |= set(re.findall(r'"(\w+)": "\w+"', re.search(r"LINKS = \{.*\}", mk)[0]))
want |= set(re.findall(r'\{ "([^"]+)", b_', (R / "user/base/vsh.c").read_text()))
bad += [f"{n}: has no entry" for n in sorted(want - set(res))]

for n in box:  # "[-lh] [-o FILE] [--color]" against the lines "-l …"
    lines = res.get(n, [])
    use = next((x[2:] for x in lines if x.startswith(": ")), "")
    if not re.search(r"\[?-", use):
        continue
    said = set()
    for x in lines:
        if x.startswith("-"):
            said.add(x.split()[0])
        elif x.startswith("* "):
            said |= set(re.findall(r"(?<![\w-])(--?[\w][\w-]*)", x))
            if "* -0\t" in x:
                said |= {f"-{i}" for i in range(10)}
    have = set()
    for g in re.findall(r"(?<![\w-])(--?[\w][\w-]*)", use.replace("...", "")):
        have |= {g} if g.startswith("--") or n == "find" or g == "-SIGNAL" else {"-" + c for c in g[1:]}
    if "0-9" in use:
        have = (have - {"-r", "-q", "-0", "-9", "--"}) | {"-r", "-q"} | {f"-{i}" for i in range(10)}
    miss = have - said - {"-SIGNAL"}
    if miss:
        bad.append(f"{n}: does not explain {' '.join(sorted(miss))}")

ex = [(n, x[2:].split("\t")[x[0] == ">"]) for n, l in res.items() for x in l if x[:2] in ("$ ", "> ")]
print(f"guide: {len(res)} entries, {len(ex)} examples, {len(want)} commands in the system")

SETUP = r"""
export HOME=/home/live LANG=C.UTF-8 USER=live; cd ~; mkdir -p Documents Pictures Downloads Desktop Backup Projects/game; printf 'int main(void) {\n    return 0;\n}\n' > Projects/game/main.c
printf 'Dear friend,\n\nthe garden is green, and the  apples are red.\nI count 12 trees and the old bench.\nCome and see it!\nAsha\n' > Documents/letter.txt
printf 'name 1 2\napples 12 3\npears 7 5\nplums 30 1\n' > Documents/numbers.txt
printf 'red\nblue\nred\ngreen\none\ntwo\nred\n' > Documents/words.txt
printf 'a\nb\nc\n' > Documents/old.txt; printf 'a\nc\nd\n' > Documents/new.txt
printf '#!/bin/sh\necho backup\n' > Documents/backup.sh; echo draft > Documents/draft.txt
for i in 1 2 3; do head -c 3000 /dev/urandom > Pictures/p$i.png; done; printf '\211PNG\r\n\032\n0000IHDR and some more bytes that nobody reads, only to have enough of them' > Pictures/sun.png
head -c 5000 /dev/urandom > Downloads/data.bin; cp Pictures/p1.png Downloads/x.png; echo x > Downloads/old.zip; echo note > Downloads/note.txt; echo t > a.tmp
mkdir -p t/project && echo hi > t/project/readme && tar -czf Downloads/project.tar.gz -C t project && (cd t && zip -rq ../Downloads/pictures.zip project) && rm -r t
"""

if "--quick" not in sys.argv and not bad:
    with tempfile.TemporaryDirectory(prefix="guide-", dir=R / "build") as t:
        t = pathlib.Path(t)
        d = t / "ex"
        d.mkdir()
        for i, (n, c) in enumerate(ex):
            (d / f"{i:03}").write_text(c + "\n")
        (t / "run.sh").write_text(
            SETUP
            + 'for f in /system/test/ex/*; do timeout 20 sh "$f" > /tmp/out 2>&1 < /dev/null; r=$?; [ $r = 0 ] || { echo "BAD ${f##*/} $r"; head -n 5 /tmp/out; }; done; echo ALL\n'
        )
        p = subprocess.run(
            [sys.executable, R / "tools/guest.py", "--time", "120", t / "run.sh", d], capture_output=True, text=True
        )
        if "ALL" not in p.stdout.split("\n"):
            bad.append("the machine did not finish: " + p.stdout[-1500:] + p.stderr[-1500:])
        for m in re.finditer(r"^BAD (\d+) (\d+)\n((?:(?!BAD|ALL).*\n)*)", p.stdout, re.M):
            n, c = ex[int(m[1])]
            bad.append(f"{n}: {c}\n    ends with {m[2]}: {m[3].strip()[:300]}")
print("\n".join(bad) or "guide: everything is explained, and all examples work")
sys.exit(bool(bad))
