#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Who may do what? The program tests/rights.c lets several users work on the same files at random, and tries every way to change users and
to touch processes of other people. It runs on this Linux, in a user namespace of its own, and in VectraOS, in RAM and on VecFS. The
reports have to be the same, line by line.

usage: tests/rights.py [SEED [RUNS [STEPS]]]      needs "newuidmap" and a range in /etc/subuid (most systems have both)"""

import pathlib, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
seed, runs, steps = (list(map(int, sys.argv[1:])) + [1, 40, 1500][len(sys.argv) - 1 :])[:3]
OWN = "unshare --user --map-root-user --map-auto --mount --pid --fork --kill-child --mount-proc".split()

LINUX = """
mount -t tmpfs none "$1/mnt" && cd "$1/mnt" || exit 1
for i in $(seq {seed} {last}); do mkdir $i; cd $i; "$1/rights" files $i {steps} > "$1/files.$i" & cd ..; [ $((i % 8)) = 0 ] && wait; done
wait
"$1/rights" users > "$1/users"
"""
GUEST = """
cp /system/test/rights /tmp/rights; chmod 755 /tmp/rights
mkdir -p /tmp/ram /tmp/disk; mount -t vecfs /dev/vda /tmp/disk || exit 1
try() {{ if cmp -s /system/test/$1 /tmp/out; then echo "same $1 $2"; else echo "DIFFERENT $1 $2"; diff /system/test/$1 /tmp/out | head -n 12; fi; }}
for i in $(seq {seed} {last}); do
    for t in ram disk; do mkdir /tmp/$t/$i; cd /tmp/$t/$i; /tmp/rights files $i {steps} > /tmp/out; try files.$i $t; cd /; rm -rf /tmp/$t/$i; done
done
/tmp/rights users > /tmp/out; try users
dmesg | grep -iE 'bug|panic|corrupt|leak' | head
umount /tmp/disk
"""

with tempfile.TemporaryDirectory(prefix="vectra-rights-", dir=R / "build") as t:
    t = pathlib.Path(t)
    build = [
        "gcc",
        f"-specs={R}/build/musl-gcc.specs",
        "-static",
        "-O1",
        "-Wall",
        "-Wextra",
        "-o",
        t / "rights",
        R / "tests/rights.c",
    ]
    subprocess.run(build, check=True)
    (t / "mnt").mkdir()
    k = {"seed": seed, "last": seed + runs - 1, "steps": steps}
    subprocess.run([*OWN, "sh", "-c", LINUX.format(**k), "sh", t], check=True)
    (t / "go.sh").write_text(GUEST.format(**k))
    subprocess.run(["truncate", "-s", "256M", t / "disk.img"], check=True)
    subprocess.run([R / "build/host/vecfs", "mkfs", t / "disk.img"], check=True, stdout=subprocess.DEVNULL)
    vm = [
        sys.executable,
        R / "tools/guest.py",
        "--root",
        "--time",
        "300",
        "--vm",
        f"--disk {t}/disk.img,virtio",
        t / "go.sh",
    ]
    g = subprocess.run(
        [*vm, t / "rights", t / "users", *sorted(t.glob("files.*"))], capture_output=True, text=True, errors="replace"
    )
    lines = g.stdout.splitlines()
    same = sum(x.startswith("same ") for x in lines)
    print("\n".join(x for x in lines if not x.startswith("same ")) + (g.stderr[-800:] if g.returncode else ""))
    print(
        subprocess.run([R / "build/host/vecfs", "check", t / "disk.img"], capture_output=True, text=True)
        .stdout[-300:]
        .strip()
    )
    print(f"rights: {same} of {2 * runs + 1} reports are the same")
    sys.exit(same != 2 * runs + 1)
