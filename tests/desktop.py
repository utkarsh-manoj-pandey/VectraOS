#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The whole desktop in memory on the build machine, with memory checkers: random settings, a random screen, all apps, and hundreds of
random clicks, keys, drags and turns of the wheel. Any fault in the desktop or an app is an error. Everything runs locked in with
bubblewrap: a click in Files cannot reach real files.

usage: tests/desktop.py [SEED] [RUNS]          a seed that failed can be repeated: the number after "seed" with RUNS 1.
KEEP=DIR keeps the complete reports"""

import os, pathlib, random, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

R = pathlib.Path(__file__).resolve().parent.parent
B = R / "build"
BIN = pathlib.Path(os.environ.get("BIN", B / "host")).resolve()  # a copy of build/host lets you go on building
ACTIONS = int(os.environ.get("ACTIONS", 400))
KEYS = """super super+enter super+e super+b super+l super+d super+q super+tab super+1 super+2 super+3 super+left super+right super+up super+down super+s
super+space super+shift+2 super+shift+left alt+tab alt+shift+tab alt+f4 f11 esc enter tab shift+tab space backspace delete left right up down
home end pgup pgdn ctrl+a ctrl+c ctrl+v ctrl+x ctrl+z ctrl+y ctrl+s ctrl+f ctrl+n ctrl+t ctrl+w ctrl+o ctrl+p ctrl+= ctrl+- ctrl+0
ctrl+tab ctrl+home ctrl+end shift+right shift+down ctrl+shift+right f1 f2 f3 f5 print super+print super+f super+m super+a super+n super+, mute quieter louder shift+a""".split()
WORDS = [
    "hello",
    "3 + 4 * 2",
    "ls -la",
    "=SUM(A1:B3)",
    "a",
    "/",
    "about:start",
    "int main",
    "(",
    "{",
    "12:30",
    "-1",
    "x" * 80,
    "    ",
]


def settings(r):
    v = {
        "theme": r.choice(["Aurora", "Daylight", "Ocean", "Forest", "Mono"]),
        "dark": r.randrange(2),
        "accent": f"{r.randrange(1 << 24):06X}",
        "style": r.randrange(5),
        "deco": r.randrange(6),
        "deco_left": r.randrange(2),
        "cursor_size": r.choice([16, 24, 32, 48, 64]),
        "panel": r.randrange(5),
        "panel_side": r.randrange(4),
        "panel_hide": r.randrange(2),
        "dock_size": r.choice([32, 48, 72, 96]),
        "dock_zoom": r.randrange(2),
        "glass": r.randrange(2),
        "anim": r.randrange(2),
        "radius": r.choice([0, 4, 12, 24]),
        "scale": r.choice([0, 1, 1, 1.25, 1.5, 2]),
        "font_size": r.choice([11, 13, 16, 20]),
        "widgets": r.randrange(64),
        "clock24": r.randrange(2),
        "clock_sec": r.randrange(2),
        "date_fmt": r.randrange(4),
        "night": r.randrange(2),
        "natural_scroll": r.randrange(2),
        "left_handed": r.randrange(2),
        "desktop_icons": r.randrange(2),
        "workspaces": r.randrange(1, 9),
        "focus_mode": r.randrange(2),
        "tile_gap": r.choice([0, 8, 30]),
        "hot_corner": r.randrange(2),
        "battery": r.randrange(2),
        "keymap": r.choice(["us", "de", "fr", "gb"]),
        "ui_sounds": 0,
    }
    return "".join(f"{k}={x}\n" for k, x in v.items() if r.randrange(3))


def actions(r, w, h, apps):
    xy = lambda: f"{r.randrange(w)} {r.randrange(h)}"
    out = ["wait 0.5"]
    for i in range(ACTIONS):
        k = r.randrange(100)
        if i % 25 == 0:
            out += [f"run {r.choice(apps)}", "wait 0.4"]
        elif k < 34:
            out.append("click " + xy())
        elif k < 42:
            out.append("right " + xy())
        elif k < 47:
            out.append("double " + xy())
        elif k < 60:
            out.append(f"drag {xy()} {xy()}")
        elif k < 68:
            out.append(f"scroll {r.randrange(-12, 13)}")
        elif k < 88:
            out.append("key " + r.choice(KEYS))
        elif k < 93:
            out.append("type " + r.choice(WORDS))
        elif k < 97:
            out.append("move " + xy())
        else:
            out.append(f"wait {r.random() / 2:.2f}")
    return ";".join([*out, "quit"])


def one(seed):
    r = random.Random(seed)
    w, h = r.choice([(1280, 800), (1024, 768), (1920, 1080), (1366, 768), (640, 480), (2560, 1440)])
    start = r.choice(["session", "session", "login", "passphrase"])  # nobody is logged in at first in the last two
    first = (
        ""
        if start == "session"
        else f"{actions(r, w, h, ['files'])};key esc;wait 0.5;type vectra;key enter;wait 2;".replace(
            "run files", "key louder"
        ).replace("quit;", "")
    )
    apps = subprocess.run([BIN / "vapps", "--list"], capture_output=True, text=True, check=True).stdout.split()
    with tempfile.TemporaryDirectory(prefix="vectra-desktop-") as t:
        t = pathlib.Path(t)
        for d in ("apps", "home/Documents", "home/Pictures", "log"):
            (t / d).mkdir(parents=True)
        for a in apps:
            (t / "apps" / a).symlink_to(BIN / "vapps")
        (t / "home/Documents/letter.txt").write_text("Dear reader,\n" * 40)
        (t / "home/Documents/table.csv").write_text("a,b\n1,2\n3,4\n")
        (t / "conf").write_text(settings(r))
        flags = f"detect_leaks=0:fast_unwind_on_fatal=1:log_path={t}/log/asan"
        env = {
            "PATH": "/usr/bin:/bin",
            "HOME": f"{t}/home",
            "USER": "demo",
            "SHELL": "/bin/sh",
            "AURA_SHARE": f"{B}/share",
            "AURA_SCREEN": f"{w}x{h}",
            "AURA_SOCKET": f"{t}/sock",
            "AURA_CONF": f"{t}/conf",
            "AURA_APPS": f"{t}/apps",
            "AURA_SCRIPT": first + actions(r, w, h, [a for a in apps if a not in ("open", "installer")]),
            "ASAN_OPTIONS": flags,
            "UBSAN_OPTIONS": f"print_stacktrace=1:fast_unwind_on_fatal=1:log_path={t}/log/ubsan",
        }
        args = []
        if start == "login":
            env["AURA_LOGIN"] = "1"
        elif start == "passphrase":
            args = ["--unlock", "/dev/sda3"]
        lock = f"bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /home --tmpfs /root --tmpfs /run --tmpfs /tmp --ro-bind {R} {R} --bind {t} {t} --chdir {t}/home"
        try:
            p = subprocess.run(
                [*lock.split(), BIN / "aura", *args],
                env=env,
                capture_output=True,
                text=True,
                errors="replace",
                timeout=150 + w * h // 10000,  # large screens take longer to draw
            )
            end = "" if p.returncode == 0 else f"the desktop ended with {p.returncode}: {p.stderr[-600:]}"
        except subprocess.TimeoutExpired:
            end = "the desktop did not come to the end"
        for f in sorted((t / "log").iterdir()):
            s = f.read_text(errors="replace")
            if os.environ.get("KEEP"):
                (pathlib.Path(os.environ["KEEP"]) / f"desktop-{seed}-{f.name}").write_text(s)
            what = re.search(r"(ERROR: .*|.*runtime error: .*)", s)
            stack = re.findall(r"#\d+ \S+ in (\S+) (\S+)", s)[:9]
            end += f"\n   {what[1] if what else s[:300]}\n" + "".join(
                f"      {a} {b.split('/vectra/')[-1]}\n" for a, b in stack
            )
        return seed, f"{start}, {w}x{h}", end


first, runs = int((sys.argv[1:] or ["1"])[0]), int((sys.argv[2:] or ["8"])[0])
bad = 0
with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as ex:
    for seed, size, end in ex.map(one, range(first, first + runs)):
        bad += bool(end)
        if end:
            print(f"seed {seed} ({size}): {end}")
print(f"desktop: {runs} runs with {ACTIONS} actions each, {bad} with faults")
sys.exit(bad > 0)
