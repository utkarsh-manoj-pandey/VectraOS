#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What an app draws is written down, painted strip by strip and packed. The result has to look like the same window drawn at once.
Shows how much memory the packed pictures take.

usage: tests/strips.py [WORD ...]      only apps with one of the words in their name. KEEP=DIR keeps the pictures that differ"""

import os, pathlib, re, struct, subprocess, sys, tempfile, zlib
from concurrent.futures import ThreadPoolExecutor

R = pathlib.Path(__file__).resolve().parent.parent
BIN = pathlib.Path(os.environ.get("BIN", R / "build/host")).resolve()
SIZES = [("900x640@1", ""), ("1920x1034@1", "dark=0\n"), ("700x500@1.5", "style=2\nradius=20\n")]
# something to look at, for apps that start empty
FIRST = {
    "terminal": "wait 0.4\ntype echo some words in the terminal\nkey enter\nwait 0.4",
    "editor": "type int main(void) { return 0\\; }\nkey enter\ntype // a line of text",
    "writer": "wait 0.2\ntype Dear reader, this is a letter with some words in it.",
    "files": "wait 0.4",
    "sheets": "wait 0.3\ntype 12\nkey enter\ntype =A1*3\nkey enter",
}


def png(path):
    d = path.read_bytes()
    w, h = struct.unpack(">II", d[16:24])
    n = {2: 3, 6: 4}[d[25]]
    at, z = 8, b""
    while at < len(d):
        size = struct.unpack(">I", d[at : at + 4])[0]
        if d[at + 4 : at + 8] == b"IDAT":
            z += d[at + 8 : at + 8 + size]
        at += size + 12
    raw = zlib.decompress(z)
    out, last, k = [], bytearray(w * n), w * n
    for y in range(h):
        f, row = raw[y * (k + 1)], bytearray(raw[y * (k + 1) + 1 : (y + 1) * (k + 1)])
        if f == 1:
            for i in range(n, k):
                row[i] = (row[i] + row[i - n]) & 255
        elif f == 2:
            row = bytearray((a + b) & 255 for a, b in zip(row, last))
        elif f == 3:
            for i in range(k):
                row[i] = (row[i] + ((row[i - n] if i >= n else 0) + last[i] >> 1)) & 255
        elif f == 4:
            for i in range(k):
                a, b, c = row[i - n] if i >= n else 0, last[i], last[i - n] if i >= n else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[i] = (row[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out.append(row)
        last = row
    return w, h, n, out


def shot(app, size, conf, direct, t):
    home = pathlib.Path(t, "d" if direct else "s")
    (home / ".config/aura").mkdir(parents=True)
    (home / "Documents").mkdir()
    (home / "Documents/letter.txt").write_text("Dear reader,\n" * 40)
    (home / ".config/aura/settings.conf").write_text("anim=0\n" + conf)
    env = {
        "PATH": "/usr/bin:/bin",
        "HOME": "/tmp/home",
        "USER": "demo",
        "LANG": "C.UTF-8",
        "TZ": "UTC",
        "AURA_SHARE": f"{R}/build/share",
        "AURA_HEADLESS": "/tmp/home/out.png",
        "AURA_SIZE": size,
        "AURA_SCRIPT": "wait 0.3\n" + FIRST.get(app, "") + "\nmove 300 200\nwait 0.1",
        "AURA_SIZES": "1",
        "ASAN_OPTIONS": "detect_leaks=0",
        "UBSAN_OPTIONS": "print_stacktrace=1",
        "SHELL": "/bin/sh",
        **({"AURA_DIRECT": "1"} if direct else {}),
    }
    lock = f"bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /home --tmpfs /run --tmpfs /tmp --ro-bind {R} {R} --bind {home} /tmp/home --chdir /tmp/home"
    p = subprocess.run(
        [*lock.split(), BIN / "vapps", app], env=env, capture_output=True, text=True, errors="replace", timeout=60
    )
    if p.returncode:
        return None, f"ended with {p.returncode}: {p.stderr[-900:]}"
    return home / "out.png", p.stderr


def one(job):
    app, (size, conf) = job
    with tempfile.TemporaryDirectory(prefix="vx-strips-") as t:
        a, ea = shot(app, size, conf, True, t)
        b, eb = shot(app, size, conf, False, t)
        if not a or not b:
            return app, size, ea if not a else eb, ""
        sizes = re.search(r"picture: .*", eb)
        if a.read_bytes() == b.read_bytes():
            return app, size, "", sizes[0]
        (w, h, n, p), (w1, h1, n1, q) = png(a), png(b)
        far = [
            (x // n, y, abs(i - j))
            for y in range(h)
            if p[y] != q[y]
            for x, (i, j) in enumerate(zip(p[y], q[y]))
            if abs(i - j) > 2
        ]
        if far and os.environ.get("KEEP"):
            for f, name in ((a, "at-once"), (b, "strips")):
                pathlib.Path(os.environ["KEEP"], f"{app}-{size}-{name}.png").write_bytes(f.read_bytes())
        return app, size, f"{len(far)} values differ, the first at {far[0]}" if far else "", sizes[0]


SKIP = {"open", "installer", "screenshot", "recorder", "sqlite3"}  # no window of their own, or a picture of the screen
CHANGES = {"clock", "monitor", "snake", "g2048", "wellbeing", "ambience"}  # time or chance is part of them
apps = subprocess.run([BIN / "vapps", "--list"], capture_output=True, text=True, check=True).stdout.split()
apps = [a for a in apps if a not in SKIP and (not sys.argv[1:] or any(w in a for w in sys.argv[1:]))]
bad = 0
with ThreadPoolExecutor(int(os.environ.get("JOBS", "8"))) as ex:
    for app, size, wrong, sizes in ex.map(one, [(a, s) for a in apps for s in SIZES]):
        if sys.argv[1:] or wrong:
            print(f"{'WRONG' if wrong and app not in CHANGES else 'ok   '} {app:12} {size:12} {sizes} {wrong}")
        bad += bool(wrong) and app not in CHANGES
print(f"strips: {len(apps)} apps in {len(SIZES)} sizes, {bad} pictures wrong")
sys.exit(bad > 0)
