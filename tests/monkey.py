#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Random keys, clicks, drags and wheel turns for every app, under memory checkers. Each run takes a case of tests/apps.py with its
documents, follows its script to a random line, and goes on by itself from there. A crash, a memory fault or an app that hangs is an
error; whatever the app then shows or writes is not. Everything runs locked in with bubblewrap.

usage: tests/monkey.py [SEED] [RUNS] [WORD]        only cases with WORD in their names. A seed that failed can be repeated with RUNS 1.
                                                  KEEP=DIR keeps the reports, SHOW=1 prints what the runs do"""

import os, pathlib, random, re, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

import apps

R = pathlib.Path(__file__).resolve().parent.parent
BIN = pathlib.Path(os.environ.get("BIN", R / "build/host")).resolve()  # a copy of build/host lets you go on building
ACTIONS = int(os.environ.get("ACTIONS", 300))
LIMIT = int(os.environ.get("LIMIT", 100))  # seconds
KEYS = """esc enter tab shift+tab space backspace delete left right up down home end pgup pgdn f1 f2 f3 f4 f5 f6 f7 f8 f9 f10 f11 ctrl+a ctrl+c
ctrl+v ctrl+x ctrl+z ctrl+y ctrl+shift+z ctrl+s ctrl+f ctrl+h ctrl+n ctrl+t ctrl+w ctrl+o ctrl+p ctrl+b ctrl+i ctrl+u ctrl+k ctrl+l ctrl+d ctrl+g ctrl+e
ctrl+r ctrl+j ctrl+m ctrl+1 ctrl+2 ctrl+= ctrl+- ctrl+0 ctrl+tab ctrl+shift+tab ctrl+home ctrl+end ctrl+left ctrl+right ctrl+backspace ctrl+delete
ctrl+enter shift+left shift+right shift+up shift+down shift+home shift+end shift+pgdn shift+enter shift+delete ctrl+shift+left ctrl+shift+right ctrl+shift+end
ctrl+shift+s ctrl+shift+f ctrl+shift+t ctrl+shift+n ctrl+shift+c ctrl+shift+v alt+left alt+right alt+up alt+down alt+enter alt+up insert""".split()
WORDS = (
    """hello x 42 -1 0 1e309 =SUM(A1:B9) =A1 =1/0 12:30 31.12.2026 / .. ~ a/b *?[ ( ) { } "quote" äöü€ 😀 日本 <b>bold</b> // #include // http://x/ ls; exit""".split(
        " "
    )
    + ["   ", "a b c", "w" * 300, "\u0301", "\u202eabc"]
)


def actions(r, w, h, count):
    xy = lambda: f"{r.randrange(-3, w + 3)} {r.randrange(-3, h + 3)}"
    out, at = [], xy()
    for _ in range(count):
        k = r.randrange(100)
        if r.randrange(3):
            at = xy()  # otherwise once more at the same place
        if k < 30:
            out.append("click " + at)
        elif k < 37:
            out.append("right " + at)
        elif k < 42:
            out.append("double " + at)
        elif k < 52:
            out.append(f"drag {at} {xy()}")
        elif k < 58:
            out.append(f"scroll {r.randrange(-9, 10)}")
        elif k < 86:
            out += ["key " + r.choice(KEYS)] * r.choice([1, 1, 1, 2, 12])
        elif k < 95:
            out.append("type " + r.choice(WORDS).replace(";", "\\;"))
        elif k < 98:
            out.append("move " + at)
        else:
            out.append(f"wait {r.random() / 8:.3f}")
    return out


def one(seed):
    r = random.Random(seed)
    c = r.choice(CASES)
    with tempfile.TemporaryDirectory(prefix="vectra-monkey-") as t:
        home, log = pathlib.Path(t, "home"), pathlib.Path(t, "log")
        log.mkdir()
        conf = c["conf"] + f"style={r.randrange(5)}\nfont_size={r.choice([10, 13, 13, 20])}\ndark={r.randrange(2)}\n"
        for name, text in {".config/aura/settings.conf": conf, **c["files"]}.items():
            p = home / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(text if isinstance(text, bytes) else text.replace("~/", f"{home}/").encode())
        lines = [s.strip() for s in c["script"].strip().split("\n")]
        w, h = map(int, c["size"].split("x")) if r.randrange(4) else r.choice([(420, 300), (700, 900), (1600, 1000)])
        scale = r.choice([1, 1, 1.5, 2])
        if w * h * scale**2 > 2e6:
            scale = 1  # large pictures are slow with memory checkers
        script = "\n".join(
            lines[: r.randrange(len(lines) + 1)] + actions(r, w, h, ACTIONS // (4 if c["app"] == "video" else 1))
        ).replace("~", str(home))
        env = {
            "PATH": f"{BIN}/tools:/usr/bin:/bin",
            "HOME": str(home),
            "USER": "demo",
            "SHELL": "/bin/sh",
            "LANG": "C.UTF-8",
            "TZ": "UTC",
            "AURA_SHARE": f"{R}/build/share",
            "AURA_HEADLESS": str(home / "out.png"),
            "AURA_SIZE": f"{w}x{h}@{scale}",
            "AURA_SCRIPT": script,
            "ASAN_OPTIONS": f"detect_leaks=0:fast_unwind_on_fatal=1:log_path={log}/asan",
            "UBSAN_OPTIONS": f"print_stacktrace=1:fast_unwind_on_fatal=1:log_path={log}/ubsan",
            **c["env"],
        }
        lock = f"bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /home --tmpfs /root --tmpfs /run --tmpfs /tmp --ro-bind {R} {R} --bind {t} {t} --chdir {home}"
        args = [a.replace("~", str(home)) for a in c["args"]]
        end, start = "", time.time()
        try:
            p = subprocess.run(
                [*lock.split(), BIN / "vapps", c["app"], *args],
                env=env,
                capture_output=True,
                text=True,
                errors="replace",
                timeout=LIMIT,
            )
            if p.returncode < 0 or p.returncode > 128 or "headless:" in p.stderr:
                end = f"ended with {p.returncode}: {p.stderr[-300:]}"
        except subprocess.TimeoutExpired:
            end = "does not finish"
        for f in sorted(log.iterdir()):
            s = f.read_text(errors="replace")
            if os.environ.get("KEEP"):
                (pathlib.Path(os.environ["KEEP"]) / f"monkey-{seed}-{f.name}").write_text(s)
            what = re.search(r"(ERROR: .*|.*runtime error: .*)", s)
            stack = re.findall(r"#\d+ \S+ in (\S+) (\S+)", s)[:8]
            end += f"\n   {what[1] if what else s[:300]}\n" + "".join(
                f"      {a} {b.split('/vectra/')[-1]}\n" for a, b in stack
            )
        return seed, c["name"], time.time() - start, end


apps.load()
first, runs, word = int((sys.argv[1:] or ["1"])[0]), int((sys.argv[2:] or ["200"])[0]), (sys.argv[3:] or [""])[0]
CASES = [c for c in apps.CASES if word in c["name"]]
bad, seen = 0, set()
with ThreadPoolExecutor(int(os.environ.get("JOBS", "5"))) as ex:
    for seed, name, took, end in ex.map(one, range(first, first + runs)):
        bad += bool(end)
        if end or os.environ.get("SHOW"):
            where = "".join(end.split("\n")[2:5])
            print(
                f"seed {seed}, {name}: "
                + (end if where not in seen or not where else "the same fault again")
                + ("" if end else "fine")
                + (f" ({took:.0f} s)" if took > 5 else "")
            )
            seen.add(where)
print(f"monkey: {runs} runs with {ACTIONS} actions each, {bad} with faults")
sys.exit(bad > 0)
