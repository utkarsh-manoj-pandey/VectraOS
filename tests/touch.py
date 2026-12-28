#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fingers on a touchpad: whether the desktop moves, taps, drags, scrolls, zooms and swipes as it should. The desktop runs in memory on the
build machine and gets the same messages as from the kernel, one frame every 8 ms.

usage: tests/touch.py [WORD ...]      only the cases with one of the words in their name"""

import os, pathlib, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

R = pathlib.Path(__file__).resolve().parent.parent
BIN = pathlib.Path(os.environ.get("BIN", R / "build/host")).resolve()
W, H, X, Y = 1280, 800, 640, 400  # the screen and where the pointer is at first
CTRL = 2


def line(*paths, ms=200, press=False, hold=0):
    """fingers that move evenly: each path is (x0, y0, x1, y1) in mm on a pad of 110 x 60 mm"""
    n = max(ms // 8, 1)
    out = []
    for i in range(n + 1 + hold // 8):
        k = min(i / n, 1)
        xy = " ".join(f"{a + (c - a) * k:.2f},{b + (d - b) * k:.2f}" for a, b, c, d in paths)
        out.append(f"pad {xy}" + (" press" if press else ""))
    return out


UP = ["pad"]
wait = lambda s: [f"wait {s}"]
tap = lambda *p: line(*[(x, y, x, y) for x, y in p], ms=56) + UP


def run(conf, steps):
    """→ lines of the trace, where the pointer is, the workspace, parts of the desktop that are open"""
    with tempfile.TemporaryDirectory(prefix="vx-touch-") as t:
        t = pathlib.Path(t)
        (t / "home/.config/aura").mkdir(parents=True)
        (t / "apps").mkdir()
        (t / "conf").write_text("anim=0\nui_sounds=0\nwelcome=0\nhot_corner=0\nworkspaces=4\n" + conf)
        env = {
            "PATH": "/usr/bin:/bin",
            "HOME": f"{t}/home",
            "USER": "demo",
            "SHELL": "/bin/sh",
            "AURA_SHARE": f"{R}/build/share",
            "AURA_SCREEN": f"{W}x{H}",
            "AURA_SOCKET": f"{t}/sock",
            "AURA_CONF": f"{t}/conf",
            "AURA_APPS": f"{t}/apps",
            "AURA_TRACE": f"{t}/trace",
            "AURA_SCRIPT": ";".join([f"wait 0.3;move {X} {Y}", *steps, "wait 0.05", f"list {t}/list", "quit"]),
            "ASAN_OPTIONS": "detect_leaks=0",
            "UBSAN_OPTIONS": "print_stacktrace=1",
        }
        lock = f"bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /home --tmpfs /root --tmpfs /run --tmpfs /tmp --ro-bind {R} {R} --bind {t} {t} --chdir {t}/home"
        p = subprocess.run([*lock.split(), BIN / "aura"], env=env, capture_output=True, text=True, timeout=60)
        if p.returncode:
            raise SystemExit(f"the desktop ended with {p.returncode}: {p.stderr[-1500:]}")
        trace = (t / "trace").read_text().splitlines() if (t / "trace").exists() else []
        rows = [x.split("\t") for x in (t / "list").read_text().splitlines()]
        at = next(x for x in rows if x[4] == "pointer")
        return trace, (int(at[0]) - X, int(at[1]) - Y), int(at[5].split()[-1]), {x[-1] for x in rows}


def pressed(t):
    return [x.split(" at ")[0] for x in t if x[0] in "pr"]


def scrolled(t, mods=0):
    v = [x.split() for x in t if x.startswith("scroll")]
    v = [(float(a), float(b)) for _, a, b, m in v if int(m) & 15 == mods]
    return sum(a for a, _ in v), sum(b for _, b in v), len(v)


CLICK = ["press 1", "release 1"]
RIGHT = ["press 2", "release 2"]
MIDDLE = ["press 3", "release 3"]
none = lambda t, at, ws, on: not t and at == (0, 0)
# name, settings, fingers, what must be true of the trace, the way of the pointer, the workspace and the open parts
CASES = [
    ("move", "", line((30, 30, 50, 30)) + UP, lambda t, at, ws, on: not t and 180 < at[0] < 420 and abs(at[1]) < 3),
    (
        "move slowly, for small things",
        "",
        line((30, 30, 35, 30), ms=1000) + UP,
        lambda t, at, ws, on: not t and 12 < at[0] < 30 and at[1] == 0,
    ),
    (
        "move fast across the screen",
        "",
        line((20, 20, 70, 45), ms=120) + UP,
        lambda t, at, ws, on: not t and at[0] > 590 and at[1] > 300,
    ),
    ("speed", "touch_speed=2\n", line((30, 30, 35, 30), ms=1000) + UP, lambda t, at, ws, on: not t and 30 < at[0] < 60),
    (
        "a finger that rests and trembles",
        "",
        ["pad 50,30", "pad 50.05,30", "pad 50,30.05", "pad 50.04,29.98"] * 60 + UP,
        none,
    ),
    ("tap", "", tap((50, 30)) + wait(0.4), lambda t, at, ws, on: pressed(t) == CLICK and at == (0, 0)),
    (
        "tap that trembles",
        "",
        ["pad 50,30", "pad 50.3,30.2", "pad 50.6,30.4", "pad 50.8,30.5", "pad"],
        lambda t, at, ws, on: pressed(t) == CLICK and at == (0, 0),
    ),
    (
        "double tap",
        "",
        tap((50, 30)) + wait(0.08) + tap((50, 30)) + wait(0.4),
        lambda t, at, ws, on: pressed(t) == CLICK * 2 and at == (0, 0),
    ),
    ("no tap: too long", "", line((50, 30, 50, 30), ms=400) + UP, none),
    ("tap switched off", "touch_tap=0\n", tap((50, 30)), none),
    ("tap with two fingers", "", tap((45, 30), (62, 28)), lambda t, at, ws, on: pressed(t) == RIGHT and at == (0, 0)),
    (
        "tap with two fingers, one after the other",
        "",
        ["pad 45,30"] * 3 + ["pad 45,30 62,28"] * 5 + ["pad 45,30"] * 3 + UP,
        lambda t, at, ws, on: pressed(t) == RIGHT and at == (0, 0),
    ),
    (
        "tap with three fingers",
        "",
        tap((35, 30), (52, 27), (70, 30)),
        lambda t, at, ws, on: pressed(t) == MIDDLE and at == (0, 0),
    ),
    (
        "tap and drag",
        "",
        tap((40, 30)) + wait(0.06) + line((40, 30, 60, 30), ms=300, hold=60) + UP,
        lambda t, at, ws, on: pressed(t) == CLICK * 2 and at[0] > 120,
    ),
    ("left-handed", "left_handed=1\n", tap((50, 30)), lambda t, at, ws, on: pressed(t) == RIGHT),
    (
        "press the pad",
        "",
        line((50, 30, 50, 30), ms=40)
        + line((50, 30, 50.4, 30.3), ms=80, press=True)
        + line((50.4, 30.3, 50, 30), ms=40)
        + UP,
        lambda t, at, ws, on: pressed(t) == CLICK and at == (0, 0),
    ),
    (
        "press the lower right corner",
        "",
        line((95, 55, 95, 55), ms=80, press=True) + UP,
        lambda t, at, ws, on: pressed(t) == RIGHT and at == (0, 0),
    ),
    (
        "press the lower left corner",
        "",
        line((20, 55, 20, 55), ms=80, press=True) + UP,
        lambda t, at, ws, on: pressed(t) == CLICK and at == (0, 0),
    ),
    (
        "corner switched off",
        "touch_corner=0\n",
        line((95, 55, 95, 55), ms=80, press=True) + UP,
        lambda t, at, ws, on: pressed(t) == CLICK,
    ),
    (
        "press with two fingers",
        "",
        line((45, 30, 45, 30), (62, 28, 62, 28), ms=80, press=True) + UP,
        lambda t, at, ws, on: pressed(t) == RIGHT and at == (0, 0),
    ),
    (
        "press with three fingers",
        "",
        line((35, 30, 35, 30), (52, 28, 52, 28), (70, 30, 70, 30), ms=80, press=True) + UP,
        lambda t, at, ws, on: pressed(t) == MIDDLE and at == (0, 0),
    ),
    (
        "press and drag",
        "",
        line((40, 30, 40, 30), ms=40) + line((40, 30, 65, 30), ms=300, press=True) + line((65, 30, 65, 30), ms=40) + UP,
        lambda t, at, ws, on: pressed(t) == CLICK and at[0] > 150,
    ),
    (
        "the thumb presses, another finger drags",
        "",
        line((20, 55, 20, 55), ms=80, press=True) + line((20, 55, 20, 55), (60, 20, 85, 20), ms=300, press=True) + UP,
        lambda t, at, ws, on: pressed(t) == CLICK and at[0] > 150,
    ),
    (
        "scroll down",
        "",
        line((45, 40, 45, 20), (62, 40, 62, 20), ms=300, hold=120) + UP + wait(0.3),
        lambda t, at, ws, on: (
            not pressed(t) and 2.5 < scrolled(t)[0] < 3.6 and abs(scrolled(t)[1]) < 0.05 and at == (0, 0)
        ),
    ),
    (
        "scroll up",
        "",
        line((45, 20, 45, 40), (62, 20, 62, 40), ms=300, hold=120) + UP + wait(0.3),
        lambda t, at, ws, on: not pressed(t) and -3.6 < scrolled(t)[0] < -2.5 and at == (0, 0),
    ),
    (
        "scroll the other way",
        "touch_natural=0\n",
        line((45, 20, 45, 40), (62, 20, 62, 40), ms=300, hold=120) + UP,
        lambda t, at, ws, on: 2.5 < scrolled(t)[0] < 3.6,
    ),
    (
        "scroll sideways",
        "",
        line((65, 30, 45, 30), (82, 30, 62, 30), ms=300, hold=120) + UP + wait(0.3),
        lambda t, at, ws, on: 2.5 < scrolled(t)[1] < 3.6 and abs(scrolled(t)[0]) < 0.05,
    ),
    (
        "scroll slowly",
        "",
        line((45, 40, 45, 35), (62, 40, 62, 35), ms=1000) + UP,
        lambda t, at, ws, on: 0.5 < scrolled(t)[0] < 0.9 and scrolled(t)[2] > 30,
    ),
    (
        "rolling on",
        "",
        line((45, 45, 45, 15), (62, 45, 62, 15), ms=120) + UP + wait(1.5),
        lambda t, at, ws, on: 9 < scrolled(t)[0] < 25,
    ),
    (
        "rolling on stops under a finger",
        "",
        line((45, 45, 45, 15), (62, 45, 62, 15), ms=120) + UP + wait(0.05) + ["pad 50,30"] * 3 + UP + wait(0.4),
        lambda t, at, ws, on: scrolled(t)[0] < 9 and not [x for x in pressed(t) if x.endswith("2")],
    ),
    (
        "one finger leaves first",
        "",
        line((45, 40, 45, 20), (62, 40, 62, 20), ms=300, hold=120) + ["pad 45,20", "pad 45,20.4", "pad"],
        lambda t, at, ws, on: not pressed(t) and at == (0, 0),
    ),
    (
        "zoom in",
        "",
        line((50, 30, 35, 30), (60, 30, 80, 30), ms=300) + UP,
        lambda t, at, ws, on: scrolled(t, CTRL)[0] <= -3 and scrolled(t)[2] == 0 and at == (0, 0),
    ),
    (
        "zoom out",
        "",
        line((30, 30, 50, 30), (85, 30, 62, 30), ms=300) + UP,
        lambda t, at, ws, on: scrolled(t, CTRL)[0] >= 3 and scrolled(t)[2] == 0,
    ),
    (
        "zoom switched off",
        "touch_zoom=0\n",
        line((50, 30, 35, 30), (60, 30, 80, 30), ms=300) + UP,
        lambda t, at, ws, on: scrolled(t, CTRL)[2] == 0,
    ),
    (
        "swipe to the next workspace",
        "",
        line((60, 30, 30, 30), (75, 28, 45, 28), (90, 30, 60, 30), ms=200) + UP,
        lambda t, at, ws, on: ws == 2 and not pressed(t) and at == (0, 0),
    ),
    (
        "swipe there and back",
        "",
        (line((60, 30, 30, 30), (75, 28, 45, 28), (90, 30, 60, 30), ms=200) + UP + wait(0.3)) * 2
        + line((30, 30, 60, 30), (45, 28, 75, 28), (60, 30, 90, 30), ms=200)
        + UP,
        lambda t, at, ws, on: ws == 2,
    ),
    (
        "swipe up shows all windows",
        "",
        line((40, 45, 40, 15), (55, 43, 55, 13), (70, 45, 70, 15), ms=200) + UP + wait(0.3),
        lambda t, at, ws, on: ws == 1 and "overview" in on,
    ),
    (
        "swipe down closes them",
        "",
        line((40, 45, 40, 15), (55, 43, 55, 13), (70, 45, 70, 15), ms=200)
        + UP
        + wait(0.3)
        + line((40, 15, 40, 45), (55, 13, 55, 43), (70, 15, 70, 45), ms=200)
        + UP
        + wait(0.3),
        lambda t, at, ws, on: "overview" not in on,
    ),
    (
        "swipe switched off",
        "touch_swipe=0\n",
        line((60, 30, 30, 30), (75, 28, 45, 28), (90, 30, 60, 30), ms=200) + UP,
        lambda t, at, ws, on: ws == 1 and not t,
    ),
    ("typing", "", ["key a"] + line((50, 30, 80, 30), ms=200) + UP + ["key b"] + tap((50, 30)), none),
    (
        "typing, switched off",
        "touch_typing=0\n",
        ["key a"] + line((50, 30, 80, 30), ms=200) + UP,
        lambda t, at, ws, on: at[0] > 100,
    ),
    (
        "after typing",
        "",
        ["key a", "wait 0.6"] + line((50, 30, 70, 30), ms=200) + UP,
        lambda t, at, ws, on: at[0] > 100,
    ),
    ("a hand at the side", "", line((2, 40, 3, 42), ms=600) + UP + tap((108, 30)), none),
    ("from the side on purpose", "", line((2, 30, 40, 30), ms=300) + UP, lambda t, at, ws, on: at[0] > 150),
    (
        "a hand at the side, another finger points",
        "",
        line((2, 40, 2, 40), (50, 30, 70, 30), ms=200) + UP,
        lambda t, at, ws, on: not t and at[0] > 100,
    ),
    (
        "many fingers",
        "",
        line(*[(10 + 9 * i, 30, 12 + 9 * i, 32) for i in range(10)], ms=100)
        + UP
        + line(*[(10 + 9 * i, 30, 12 + 9 * i, 32) for i in range(12)], ms=100, press=True)
        + UP,
        lambda t, at, ws, on: len(pressed(t)) % 2 == 0,
    ),
]
CASES = [c for c in CASES if not sys.argv[1:] or any(w in c[0] for w in sys.argv[1:])]
bad = 0
with ThreadPoolExecutor(int(os.environ.get("JOBS", "6"))) as ex:
    for (name, _, _, ok), (t, at, ws, on) in zip(CASES, ex.map(lambda c: run(c[1], c[2]), CASES)):
        if ok(t, at, ws, on):
            continue
        bad += 1
        few = [x for x in t if x[0] != "s"]
        print(
            f"WRONG  {name}: pointer {at}, workspace {ws}, {few}, scrolled {scrolled(t)}, zoomed {scrolled(t, CTRL)}, {sorted(on)}"
        )
print(f"touch: {len(CASES)} cases, {bad} wrong")
sys.exit(bad > 0)
