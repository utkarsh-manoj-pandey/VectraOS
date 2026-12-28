#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Uses everything that can be clicked on the desktop itself once: panel, dock, icons, widgets, launcher, quick settings, calendar, menus,
session screen, overview. Writes down what happens: settings, programs that start, windows, parts that open or close. The result has to be
the list in tests/panel.txt. Something that can be clicked and does nothing is always a mistake.

usage: tests/panel.py [WORD ...]      only states with one of the words. --write makes the list anew: read the differences before you keep it"""

import os, pathlib, re, subprocess, sys, tempfile, time, wave
from concurrent.futures import ThreadPoolExecutor
from controls import BIN, R, report, title, use

B = R / "build"
W, H = 1280, 800
OPEN = "run !files ~/Documents\nwait 1.2\nrun !calculator\nwait 1.2\n"
UNSAVED = "run !editor --new=python\nwait 1.5\ntype print(1)\nwait 0.2\n"
COPY = "run !editor --new=python\nwait 1.2\ntype one\nkey ctrl+a\nkey ctrl+c\nwait 0.2\ntype two\nkey ctrl+a\nkey ctrl+c\nwait 0.2\n"
# name of the state, settings, script that leads to it, parts whose controls are used ("" = all)
STATES = [
    ("desktop", "widgets=63\n", "", "icons clock calendar system analog note disk panel dock"),
    ("taskbar", "panel=1\n", "", "panel dock"),
    ("island", "panel=2\n", "", "panel dock"),
    ("side dock", "panel=3\n", "", "panel dock"),
    ("minimal", "panel=4\n", "", "panel dock"),
    ("taskbar with windows", "panel=1\n", OPEN, "panel dock"),
    ("launcher", "", "key super\nwait 0.2", "popup"),
    ("launcher, search for an app", "", "key super\nwait 0.2\ntype calc\nwait 0.3", "popup"),
    ("launcher, search for a file", "", "key super\nwait 0.2\ntype letter\nwait 0.3", "popup"),
    ("launcher, a sum", "", "key super\nwait 0.2\ntype 12*12\nwait 0.3", "popup"),
    ("launcher, a page of the settings", "", "key super\nwait 0.2\ntype firewall\nwait 0.3", "popup"),
    ("quick settings", "", "key super+a\nwait 0.2", "popup"),
    ("menu of a widget", "widgets=63\n", "right 1180 95\nwait 0.2", "menu"),
    ("calendar", "", "wait 2\nkey super+n\nwait 0.2", "popup"),
    ("session", "", "key ctrl+alt+delete\nwait 0.4", "session"),
    ("session with unsaved work", "", UNSAVED + "key ctrl+alt+delete\nwait 0.4\nclick 588 370\nwait 2.2", "session"),
    ("menu of the desktop", "", "right 640 500\nwait 0.2", "menu"),
    ("menu of a file", "", "right 57 270\nwait 0.2", "menu"),
    ("menu of an app in the dock", "", "right 532 760\nwait 0.2", "menu"),
    ("menu of an open app", "", OPEN + "right 498 760\nwait 0.2", "menu"),
    ("menu of a window", "", OPEN + "click 165 15\nwait 0.2", "menu"),
    ("overview", "", OPEN + "key super+w\nwait 0.4", "overview"),
    ("switcher", "", OPEN + "hold alt\nkey tab\nwait 0.2", "switcher"),
    ("more widgets", "widgets=1984\n", COPY + "key super+d\nwait 0.3", "player battery clips speed world"),
    ("widgets for the day", "widgets=129024\n", "key super+d\nwait 0.3", "quote water tasks photo moon passed"),
    (
        "all parts of the panel",
        "parts=2047\nkeymaps=us de\n",
        "run !calculator\nwait 1.2\nkey capslock\nwait 0.2",
        "panel",
    ),
    (
        "all parts in the island",
        "panel=2\nparts=2047\nkeymaps=us de\n",
        "run !calculator\nwait 1.2\nkey capslock\nwait 0.2",
        "panel",
    ),
    (
        "all parts at the side",
        "panel=3\nparts=2047\nkeymaps=us de\n",
        "run !calculator\nwait 1.2\nkey capslock\nwait 0.2",
        "panel",
    ),
    ("clipboard", "", COPY + "run !notepad\nwait 1.2\nkey super+v\nwait 0.2", "popup"),
    ("sound", "", "run !music ~/Music/tone.wav\nwait 1.5\nclick 1125 15\nwait 0.4", "popup panel"),
    ("battery", "", "click 1206 15\nwait 0.2", "popup"),
]


def run(conf, script):
    """→ settings, lines of the log, windows and controls afterwards"""
    with tempfile.TemporaryDirectory(prefix="vx-panel-") as t:
        t = pathlib.Path(t)
        for d in ("apps", "home/Documents", "home/Desktop", "home/Pictures", "home/Music"):
            (t / d).mkdir(parents=True)
        for a in APPS:
            (t / "apps" / a).symlink_to(BIN / "vapps")
        (t / "home/Documents/letter.txt").write_text("Dear reader,\n" * 40)
        (t / "home/Desktop/plan.txt").write_text("one\ntwo\n")
        with wave.open(str(t / "home/Music/tone.wav"), "wb") as w:
            w.setparams((1, 2, 8000, 0, "NONE", ""))
            w.writeframes(b"\0\0" * 8000 * 60)
        (t / "home/.config/aura").mkdir(parents=True)
        (t / "home/.config/aura/clips").write_text("kept since yesterday\n")
        (t / "power").write_text("ac 0\nbattery 63 discharging 134\nhealth 91 212\nmodel HT03XL\nlid 1\n")
        if "wait 2\n" in script:  # the state "calendar"
            (t / "home/.config/aura/reminders").write_text(f"{int(time.time()) + 2}\tDentist\tin the old town\n")
        (t / "conf").write_text("anim=0\nui_sounds=0\nwelcome=0\n" + conf)
        env = {
            "PATH": "/usr/bin:/bin",
            "HOME": f"{t}/home",
            "USER": "demo",
            "SHELL": "/bin/sh",
            "TZ": "UTC",
            "AURA_SHARE": f"{B}/share",
            "AURA_SCREEN": f"{W}x{H}",
            "AURA_SOCKET": f"{t}/sock",
            "AURA_CONF": f"{t}/conf",
            "AURA_APPS": f"{t}/apps",
            "AURA_SCRIPT": f"wait 0.3\n{script}\nwait 0.35\nlist {t}/list\nquit".replace("~", f"{t}/home"),
            "AURA_POWER": f"{t}/power",
            "VSYS_LOG": f"{t}/log",
            "VX_LAUNCH": "log",
            "VX_NET": "1",
            "VX_PLAIN": "1",
            "VX_SOUND": "1",
            "ASAN_OPTIONS": "detect_leaks=0",
            "UBSAN_OPTIONS": "print_stacktrace=1",
        }
        lock = f"bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /home --tmpfs /root --tmpfs /run --tmpfs /tmp --ro-bind {R} {R} --bind {t} {t} --chdir {t}/home"
        p = subprocess.run(
            [*lock.split(), BIN / "aura"], env=env, capture_output=True, text=True, errors="replace", timeout=90
        )
        if p.returncode:
            return None, [f"ended with {p.returncode}: {p.stderr[-900:]}"], []
        plain = lambda s: s.replace(str(t), "")
        read = lambda n: plain((t / n).read_text(errors="replace")) if (t / n).exists() else ""
        settings = dict(x.split("=", 1) for x in read("conf").splitlines() if "=" in x)
        log = read("log").splitlines() + [
            plain(x) for x in p.stderr.splitlines() if x.startswith(("launch: ", "sound: ", "script: "))
        ]
        return settings, log, [x.split("\t") for x in read("list").splitlines()]


def effects(before, after, conf):
    (_, log0, old), (new, log, now) = before, after
    full = {**DEFAULT, **dict(x.split("=", 1) for x in conf.splitlines())}
    did = [f"{a}={b}" for a, b in new.items() if full.get(a) != b] if len(new) > 9 else []
    did += [x for x in log if x not in log0]
    parts = lambda x: list(dict.fromkeys(i[6] for i in x if len(i) > 6))
    did += [f"{p} opens" for p in parts(now) if p not in parts(old)] + [
        f"{p} closes" for p in parts(old) if p not in parts(now)
    ]
    windows = lambda x: [f"{i[5]} at {' '.join(i[:4])}" for i in x if i[4] == "window"]
    a, b = windows(old), windows(now)
    did += [f"+ {x}" for x in b if x not in a] + [f"- {x}" for x in a if x not in b]
    stay = [p for p in parts(now) if p in parts(old) and p not in ("analog", "clock", "system", "speed")]
    words = lambda x: [
        i[5] for i in x if len(i) > 6 and i[5].strip() and i[6] in stay and not re.search(r"\d\d:\d\d|^\d\d$", i[5])
    ]
    did += [f"shows “{x}”" for x in dict.fromkeys(words(now)) if x not in words(old)][:3]
    if not did and [i[:4] for i in old if len(i) > 6] != [i[:4] for i in now if len(i) > 6]:
        did = ["things move"]
    return "; ".join(did) if did else "NOTHING"


def try_state(state):
    name, conf, script, parts = state
    before = run(conf, script)
    if before[0] is None:
        return [f"{name}: {before[1][0]}"]
    items, out = before[2], []
    todo = [
        k for k in items if len(k) > 6 and k[6] in parts.split() and k[4] not in ("written", "scrollbar", "popover")
    ]
    if not todo:
        out.append(f"{name} | nothing to click | NOTHING")
    for k in todo:
        if k[4] == "card" and k[5].startswith("1"):
            continue  # this workspace is on the screen already
        after = run(conf, script + "\n" + use(k))
        here = [i for i in items if len(i) > 6 and i[6] == k[6]]
        out.append(
            f"{name} | {k[6]}: {k[4]} {title(here, k)} | "
            + (after[1][0] if after[0] is None else effects(before, after, conf))
        )
    return out


APPS = subprocess.run([BIN / "vapps", "--list"], capture_output=True, text=True, check=True).stdout.split()
# a run that changes one setting to and fro writes all of them
DEFAULT, *_ = run("", "key super+a\nwait 0.2\nclick 1150 145\nwait 0.1\nclick 1150 145\nwait 0.1")
if __name__ == "__main__":
    want = [a for a in sys.argv[1:] if not a.startswith("-")]
    todo = [s for s in STATES if not want or any(w in s[0] for w in want)]
    with ThreadPoolExecutor(int(os.environ.get("JOBS", "6"))) as ex:
        month = "(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)[a-z]*"
        clock = re.compile(
            rf"(?<=clock / )\d\d / \d\d|\b\d\d:\d\d\b|\b([A-Z][a-z]+,? )?\d+ {month}\b|\b{month} \d{{4}}|\b\d+%"
        )
        got = [clock.sub("…", x) for lines in ex.map(try_state, todo) for x in lines]
    report("panel", got, {s[0] for s in todo})
