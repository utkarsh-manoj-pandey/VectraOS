#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Uses every control on every page of Settings once and writes down what changes: settings, requests to the system service, programs
that start, sounds, dialogs. The result has to be the list in tests/settings.txt. A control that changes nothing is always a mistake.

usage: tests/settings.py [PAGE ...]      --write makes the list anew: read the differences before you keep it"""

import os, pathlib, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from controls import BIN, R, report, title, use

PAGES = re.findall(r'^    \{ "(\w+)", "[^"]+", "[\w-]+", p_\w+,', (R / "user/apps/settings.c").read_text(), re.M)
W, H = 1000, 3400  # high enough for the longest page
# name of the state, page, settings, script that leads to it, environment
STATES = [(p, p, "", "", {}) for p in PAGES] + [
    ("panel at the bottom", "panel", "panel=1\n", "", {}),
    ("panel at the side", "panel", "panel=3\n", "", {}),
    ("night light", "display", "night=1\n", "", {}),
    ("two keyboards", "input", "keymaps=us de\n", "", {}),
    ("touchpad", "input", "", "", {"AURA_TOUCHPAD": "1"}),
    ("moved widgets", "widgets", "widget_pos=0:40,50\n", "", {}),
    ("live", "users", "", "", {"AURA_LIVE": "1"}),
    ("live boot", "splash", "", "", {"AURA_LIVE": "1"}),
    ("network open", "network", "", "click 805 143", {}),
    ("network by hand", "network", "", "click 805 143\nclick 860 198", {}),
]


def run(page, conf, script, env, files=None):
    """→ settings, lines of the log, what is on the page afterwards"""
    with tempfile.TemporaryDirectory(prefix="vx-set-") as t:
        home = pathlib.Path(t, "home")
        for name, text in {
            ".config/aura/settings.conf": "anim=0\n" + conf,
            "Pictures/own.bmp": BMP,
            **(files or {}),
        }.items():
            p = home / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(text if isinstance(text, bytes) else text.encode())
        env = {
            "PATH": "/usr/bin:/bin",
            "HOME": str(home),
            "USER": "demo",
            "LANG": "C.UTF-8",
            "TZ": "UTC",
            "AURA_SHARE": f"{R}/build/share",
            "AURA_HEADLESS": str(home / "out.png"),
            "AURA_SIZE": f"{W}x{H}@1",
            "AURA_SCRIPT": f"wait 0.05\n{script}\nlist {home}/list\nclip {home}/clip",
            "VSYS_LOG": f"{home}/log",
            "VX_NET": "1",
            "VX_PLAIN": "1",
            "VX_SOUND": "1",
            "ASAN_OPTIONS": "detect_leaks=0",
            "UBSAN_OPTIONS": "print_stacktrace=1",
            **env,
        }
        lock = f"bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /home --tmpfs /run --tmpfs /tmp --ro-bind {R} {R} --bind {t} {t}"
        for name, text in ETC.items():
            q = pathlib.Path(t, name.replace("/", "_"))
            q.write_text(text)
            lock += f" --ro-bind {q} {name}"
        p = subprocess.run(
            [*lock.split(), BIN / "vapps", "settings", page], env=env, capture_output=True, text=True, timeout=60
        )
        if p.returncode:
            return None, [f"ended with {p.returncode}: {p.stderr[-600:]}"], []
        read = lambda n: (home / n).read_text(errors="replace") if (home / n).exists() else ""
        conf = dict(x.split("=", 1) for x in read(".config/aura/settings.conf").replace(t, "").splitlines() if "=" in x)
        log = [x.replace(t, "") for x in read("log").splitlines()] + [
            x.replace(t, "") for x in p.stderr.splitlines() if x.startswith(("launch: ", "sound: "))
        ]
        log += (
            ["autostart: " + " ".join(read(".config/aura/autostart").split())] if read(".config/aura/autostart") else []
        )
        log += [f"copied: {len(read('clip').splitlines())} lines"] if read("clip") else []
        return conf, log, [x.split("\t") for x in read("list").splitlines()]


ETC = {
    "/etc/hostname": "vectra\n",
    "/etc/timezone": "UTC0\n",
    "/etc/passwd": "root:x:0:0:root:/root:/bin/sh\ndemo:x:{0}:{0}:Demo Person:/home/demo:/bin/sh\nbob:x:1501:1501:Bob:/home/bob:/bin/sh\n".format(
        os.getuid()
    ),
    "/etc/group": f"root:x:0:\nadmin:x:50:demo\ndemo:x:{os.getuid()}:\nbob:x:1501:\n",
    "/proc/cmdline": "splash=orbit crypt=PARTUUID=0 root=x\n",
}
BMP = b"BM" + bytes(
    [58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0]
    + [0] * 24
    + [200, 90, 30, 0]
)


def effects(before, after, conf):
    """what is different after a run"""
    (_, log0, items), (new, log, now) = before, after
    full = {**DEFAULT, **dict(x.split("=", 1) for x in conf.splitlines())}
    did = [f"{a}={b}" for a, b in new.items() if full.get(a) != b] if len(new) > 5 else []
    did += [x for x in log if x not in log0]
    did += [f"asks “{i[5]}”" for i in now if i[4] == "dialog"]
    if did and did[-1].startswith("asks") and any(i[4] == "dialog" for i in items):  # what is wrong with the answers
        did += [f"“{i[5]}”" for i in now if i[4] == "written" and i[5].endswith(".") and i not in items]
    did += [f"says “{i[5]}”" for i in now if i[4] == "written" and float(i[1]) > H - 70]
    if not did and not any(i[4] == "dialog" for i in items):  # something else on the page?
        old, fresh = ([(i[4], i[5]) for i in x if i[4] != "written"] for x in (items, now))
        did = [f"shows “{x[1]}”" for x in fresh if x not in old][:3]
        did = did or (["the page has other controls"] if len(old) != len(fresh) else [])
    return "; ".join(did) if did else "NOTHING"


def try_state(state):
    name, page, conf, script, env = state
    before = run(page, conf, script, env)
    if before[0] is None:
        return [f"{name}: {before[1][0]}"]
    items, out = before[2], []
    for k in items:
        chosen = k[4] in ("card", "tab", "row") and k[5].startswith("1")
        if float(k[0]) < 226 or k[4] in ("written", "scrollbar") or chosen or (name, k[5]) == ("widgets", "Reset"):
            continue
        after = run(page, conf, script + "\n" + use(k), env)
        out.append(
            f"{name} | {k[4]} {title(items, k)} | "
            + (after[1][0] if after[0] is None else effects(before, after, conf))
        )
    return out


def try_dialog(d):
    """steps: words on buttons, ">text" is typed into the field that has the keyboard, "=key" pressed, "?" compared with the start"""
    name, page, conf, *steps = d
    script, before = "", run(page, conf, "", {})
    for s in steps:
        if s[0] == ">":
            script += f"\ntype {s[1:]}"
        elif s[0] == "=":
            script += f"\nkey {s[1:]}"
        else:
            items = run(page, conf, script, {})[2]
            k = [
                i
                for i in items
                if i[4] not in ("written", "dialog")
                and (s in f"{i[4]} {title(items, i)}" or s in f"{i[4]} {i[5]}")
                and (s != "row" or float(i[0]) > 226)
            ]
            if not k:
                return [f"{name} | no “{s}” on the page | {[i[5] for i in items if i[4] == 'written'][-12:]}"]
            script += "\n" + (use(k[-1]).split("\n")[0] if k[-1][4] == "text" else use(k[-1]))
            if s.startswith("button"):
                before = run(page, conf, script.rsplit("\n", 1)[0], {})
    after = run(page, conf, script, {})
    return [f"{name} | {' → '.join(steps)} | {effects(before, after, conf)}"]


PERSON = ["Add a person", ">Asha Rao", "=tab", ">asha", "=tab", ">pass word"]
WORDS = ["Your password", ">old one", "=tab", ">new one", "=tab"]
PHRASE = ["Passphrase of", ">old one", "=tab", ">new one 2", "=tab"]
DIALOGS = [
    ("a person", "users", "", *PERSON, "button Add"),
    ("a person as administrator", "users", "", *PERSON, "checkbox", "button Add"),
    ("a person after all not", "users", "", *PERSON, "Cancel"),
    ("a person without a name", "users", "", "Add a person", ">Asha Rao", "button Add"),
    ("a person with a short password", "users", "", *PERSON[:-1], ">abc", "button Add"),
    ("a password", "users", "", *WORDS, ">new one", "button Change"),
    ("a password typed wrong", "users", "", *WORDS, ">new onee", "button Change"),
    ("a password too short", "users", "", *WORDS[:3], ">abc", "=tab", ">abc", "button Change"),
    ("a name", "users", "", "Your name", "=ctrl+a", ">Demo the Second", "=enter"),
    ("a name after all not", "users", "", "Your name", ">x", "=esc"),
    ("remove a person", "users", "", "Bob", "button Remove"),
    ("keep a person", "users", "", "Bob", "button Keep"),
    ("a passphrase", "security", "keymap=de\n", *PHRASE, ">new one 2", "button Change"),
    ("a passphrase typed wrong", "security", "", *PHRASE, ">new one 3", "button Change"),
    ("a short passphrase", "security", "", *PHRASE[:3], ">short", "=tab", ">short", "button Change"),
    (
        "start over",
        "about",
        "theme=Retro\nstyle=4\nkeymap=de\nkeymaps=de us\nblank_min=60\n",
        "Start over",
        "button Reset",
    ),
    ("start over after all not", "about", "theme=Retro\nstyle=4\n", "Start over", "button Keep"),
    ("a time zone", "time", "", "Search for", ">kolk", "row"),
    ("a clock without sense", "time", "", "text Set the clock", "=ctrl+a", ">tomorrow", "button Set"),
    ("an own accent", "look", "", "text 7C5CFF", "=ctrl+a", ">00aa55"),
    ("an accent that is none", "look", "", "text 7C5CFF", "=ctrl+a", ">00aa5"),
    ("open ports", "security", "", "text Open ports", "=ctrl+a", ">80, 443 99999 abc", "button Open ports"),
    ("a computer name", "network", "", "text Name of", "=ctrl+a", ">lab-pc", "button Name of"),
    ("own name servers", "network", "", "text Own name", ">9.9.9.9, 1.1.1.1", "button Own name"),
    (
        "find a page",
        "wallpaper",
        "",
        "text Search",
        ">firewall",
        "=enter",
        "text Open ports",
        ">1",
        "button Open ports",
    ),
]


# a run that changes one setting to and fro writes all of them
DEFAULT, _, first = run("apps", "", "", {})
one = next(k for k in first if k[4] == "toggle")
DEFAULT, _, _ = run("apps", "", use(one) + "\n" + use(one), {})
want = [a for a in sys.argv[1:] if not a.startswith("-")]
todo = [s for s in STATES if not want or s[1] in want]
todo2 = [d for d in DIALOGS if not want or d[1] in want]
with ThreadPoolExecutor(int(os.environ.get("JOBS", "8"))) as ex:
    a, b = ex.map(try_state, todo), ex.map(try_dialog, todo2)
    now = re.compile(r"\d{4}-\d\d-\d\d \d\d:\d\d|(?<=\btime\t)\d+")
    # when a minute ends meanwhile, the clock on the page is another one
    got = [now.sub("(now)", x).replace("shows “(now)”; ", "") for lines in [*a, *b] for x in lines]
report("settings", got, {s[0] for s in todo + todo2})
