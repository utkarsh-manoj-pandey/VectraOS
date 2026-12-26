#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Installs VectraOS on virtual disks behind different controllers, starts from them, logs in, updates one and checks the disks from outside.

usage: tests/install.py            all machines run at the same time, about 30 seconds
"""

import pathlib, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

R = pathlib.Path(__file__).resolve().parent.parent
PY = sys.executable
CASES = [
    ("bios-virtio", "virtio", "vda", "", ""),
    ("uefi-ahci", "ahci", "sda", "--uefi", ""),
    ("bios-crypt", "ide", "sda", "", "open sesame"),
    ("uefi-nvme-crypt", "nvme", "nvme0n1", "--uefi", "pass phrase"),
    ("uefi-usb", "usb", "sda", "--uefi", ""),
]
CONF = """disk={dev}
user=ada
full=Ada Lovelace
password=secret1
host=ada-pc
tz=CET-1CEST,M3.5.0,M10.5.0/3
langs=0
pass={pw}
set=theme=Aurora
set=keymap=us
"""


def run(cmd, **k):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True, errors="replace", **k)


def one(t, case):
    name, kind, dev, boot, pw = case
    img = t / f"{name}.img"
    subprocess.run(["truncate", "-s", "4000000000", img], check=True)
    out = []

    def guest(script, tail=""):
        s = t / f"{name}{tail}.sh"
        s.write_text(script)
        g = run([PY, R / "tools/guest.py", "--root", "--mem", "512", "--time", "40", "--vm", f"--disk {img},{kind}", s])
        return g.stdout + g.stderr

    o = guest(
        "cat > /tmp/i <<E\n" + CONF.format(dev=dev, pw=pw) + "E\n/system/bin/vinstall --run /tmp/i | grep -v '^P '\n"
    )
    if "DONE" not in o:
        return name, ["the installation failed: " + o[-600:]]
    login = (
        (f"wait asking.for.the.passphrase 40; sleep 1; type {pw}\\n; " if pw else "")
        + 'wait login.screen 40; sleep 1; type secret1\\n; wait session.started 20; sleep 2; key super+enter; sleep 1.5; type sudo sh -c "echo WORKS-$(hostname)-$(id -un) > /dev/console"\\n; sleep 1; type secret1\\n; wait WORKS-ada-pc-ada 10; poweroff'
    )
    b = run([PY, R / "tools/vm.py", "--mem", "512", *boot.split(), "--disk", f"{img},{kind}", "--", login], timeout=110)
    if b.returncode:
        out.append("starting from the disk failed: " + (b.stdout + b.stderr)[-900:])
    o = guest(
        f"printf 'disk={dev}\\nupdate=1\\n' > /tmp/i; /system/bin/vinstall --run /tmp/i | grep -v '^P '\n", "-update"
    )
    if "DONE" not in o:
        out.append("the update failed: " + o[-400:])
    with open(img, "rb") as f:
        f.seek(1 << 20)
        (t / f"{name}.esp").write_bytes(f.read(128 << 20))
    if run(["fsck.fat", "-n", t / f"{name}.esp"]).returncode:
        out.append("fsck.fat finds errors in the start partition")
    return name, out


with tempfile.TemporaryDirectory(prefix="vectra-install-", dir=R / "build") as t, ThreadPoolExecutor(len(CASES)) as ex:
    bad = 0
    for name, problems in ex.map(lambda c: one(pathlib.Path(t), c), CASES):
        print(f"{name}: {'ok' if not problems else 'FAILED'}")
        [print("  " + p) for p in problems]
        bad += bool(problems)
print("install:", "ok" if not bad else f"{bad} failed")
sys.exit(bad > 0)
