#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs a shell script inside the live desktop (in QEMU, in a terminal window) and prints what it writes. Unlike guest.py the desktop is there,
so the script can start apps and measure them.

usage: inlive.py [--mem MB] [--time SECONDS] [--size WxH] [--vm "extra vm.py options"] [--then "vm.py commands"] SCRIPT.sh|- [FILE ...]

The script runs as the live user; FILEs are in /run/medium/packs. The words SHOT-name on a line of their own take a picture, which is written to
build/dev/shots/name.png; PRESS-KEY-NAME presses a key (NAME: any word, each one once). The system comes from build/vectra-small.iso's parts, so run `make iso-small` first."""

import argparse, pathlib, re, shlex, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
ap = argparse.ArgumentParser()
ap.add_argument("--mem", default="1024")
ap.add_argument("--time", default="60")
ap.add_argument("--size", default="1280x800")
ap.add_argument("--vm", default="")
ap.add_argument("--then", default="")
ap.add_argument("script")
ap.add_argument("files", nargs="*")
a = ap.parse_args()

with tempfile.TemporaryDirectory(prefix="live-", dir=ROOT / "build") as t:
    t = pathlib.Path(t)
    text = sys.stdin.read() if a.script == "-" else pathlib.Path(a.script).read_text()
    shots = re.findall(r"(SHOT|PRESS)-([\w.+-]+)", text)
    (t / "run.sh").write_text(text)
    (t / "go").write_text(
        "{ echo LIVE-BEGIN; sh /run/medium/packs/run.sh; echo LIVE-END-$?; } 2>&1 | sudo tee /dev/console > /dev/null\n"
    )
    pack = [ROOT / "build/extra.img", ROOT / "build/extra.img.id", t / "run.sh", t / "go", *a.files]
    subprocess.run(
        [sys.executable, ROOT / "tools/mkiso.py", "-o", t / "l.iso", "--system", ROOT / "build/system.img", *[x for p in pack for x in ("--pack", p)]],
        check=True, stdout=subprocess.DEVNULL,
    )  # fmt: skip
    out = ROOT / "build/dev/shots"
    out.mkdir(parents=True, exist_ok=True)
    steps = "".join(
        f"wait SHOT-{re.escape(s)} {a.time}; sleep 0.3; shot {out}/{s}.png; "
        if w == "SHOT"
        else f"wait PRESS-{re.escape(s)} {a.time}; key {s.split('-')[0]}; "
        for w, s in shots
    )
    w, h = a.size.split("x")
    r = subprocess.run(
        [sys.executable, ROOT / "tools/vm.py", "--iso", t / "l.iso", "--mem", a.mem, "--width", w, "--height", h, "--serial", t / "log", *shlex.split(a.vm),
         "--device", "qemu-xhci", "--device", "usb-tablet", "--",
         f"wait session.started 40; sleep 2; key super+enter; sleep 1.5; type sh /run/medium/packs/go; key enter; {steps}wait LIVE-END-[0-9] {a.time}; {a.then}; sleep 0.05"],
        capture_output=True, text=True,
    )  # fmt: skip
    log = (t / "log").read_bytes().decode(errors="replace").replace("\r", "")
    m = re.search(r"LIVE-BEGIN\n(.*?)\n?LIVE-END-(\d+)", log, re.S)
    print(m[1] if m else log[-3000:])
    if not m or r.returncode:
        print(r.stdout[-1200:] + r.stderr[-1200:], file=sys.stderr)
        sys.exit(1)
    sys.exit(int(m[2]))
