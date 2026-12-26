#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs a shell script inside VectraOS (in QEMU, without the desktop) and prints what it writes.

usage: guest.py [--langs] [--mem MB] [--root] [--time SECONDS] [--cmdline TEXT] [--kernel FILE] [--log FILE] [--vm "extra vm.py options"] SCRIPT.sh|- [FILE ...]

The script runs as the live user in /home/live. FILEs are available in /system/test. Exit status: that of the script.
"""

import argparse, pathlib, re, shlex, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
ap = argparse.ArgumentParser()
ap.add_argument("--langs", action="store_true")
ap.add_argument("--mem", default="1024")
ap.add_argument("--root", action="store_true")
ap.add_argument("--time", default="60")
ap.add_argument("--cmdline", default="")
ap.add_argument("--vm", default="")
ap.add_argument("--log", type=pathlib.Path, help="keeps the serial log, which can be read while the machine runs")
ap.add_argument("--raw", action="store_true", help="show the whole serial log")
ap.add_argument("--kernel", default=ROOT / "build/vectra.elf")
ap.add_argument("script")
ap.add_argument("files", nargs="*")
a = ap.parse_args()


def build(t):
    subprocess.run(
        [sys.executable, ROOT / "tools/mksystem.py", "-o", t / "system.img", "--extra", t / "x"],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    subprocess.run(
        [
            sys.executable,
            ROOT / "tools/mkiso.py",
            "-o",
            t / "g.iso",
            "--system",
            t / "system.img",
            "--cmdline",
            "shell quiet " + a.cmdline,
            "--kernel",
            a.kernel,
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )


with tempfile.TemporaryDirectory(prefix="guest-", dir=ROOT / "build") as t:
    t = pathlib.Path(t)
    d = t / "x/test"
    d.mkdir(parents=True)
    (d / "run.sh").write_text(sys.stdin.read() if a.script == "-" else pathlib.Path(a.script).read_text())
    for f in a.files:
        (shutil.copytree if pathlib.Path(f).is_dir() else shutil.copy)(f, d / pathlib.Path(f).name)
    (d / "go.sh").write_text(
        ("sudo mount -t vecfs -o ro /dev/vda /packs/lang; vsys remount-packs\n" if a.langs else "")
        + "echo GUEST-BEGIN\n"
        + ("sudo " if a.root else "")
        + "sh /system/test/run.sh\necho GUEST-END-$?\n"
    )
    build(t)
    r = subprocess.run(
        [
            sys.executable,
            ROOT / "tools/vm.py",
            "--iso",
            t / "g.iso",
            "--mem",
            a.mem,
            "--serial",
            a.log or t / "log",
            *(["--disk", f"{ROOT / 'build/langs.img'},virtio,ro", "--smp", "4"] if a.langs else []),
            *shlex.split(a.vm),
            "--",
            f"wait ❯ 30; send sh /system/test/go.sh\\n; wait GUEST-END-[0-9] {a.time}; sleep 0.05",
        ],
        capture_output=True,
        text=True,
    )
    log = (a.log or t / "log").read_bytes().decode(errors="replace").replace("\r", "")
    m = re.search(r"GUEST-BEGIN\n(.*?)\n?GUEST-END-(\d+)", log, re.S)
    print(log if a.raw or not m else m[1])
    sys.stdout.flush()
    if not m or r.returncode:
        print(r.stdout[-1500:] + r.stderr[-1500:], file=sys.stderr)
        sys.exit(1)
    sys.exit(int(m[2]))
