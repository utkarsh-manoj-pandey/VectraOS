#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the FAT driver: VectraOS works on FAT12, FAT16 and FAT32 disks with many cluster sizes, then fsck.fat and mtools check the result.

usage: tests/fat.py [SEED]      needs dosfstools and mtools on the build machine
"""

import hashlib, os, pathlib, random, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
seed = int(sys.argv[1]) if len(sys.argv) > 1 else 1
rnd = random.Random(seed)
KINDS = [
    ("f12", "2M", ["-F12", "-s1"]),
    ("f16a", "20M", ["-F16", "-s2"]),
    ("f16b", "64M", ["-F16", "-s8", "-R", "3"]),
    ("f32a", "40M", ["-F32", "-s1"]),
    ("f32b", "140M", ["-F32", "-s2", "-R", "33"]),
    ("f32c", "300M", ["-F32", "-s8", "-R", "37"]),
    ("own", "128M", None),
]
SCRIPT = r"""
cd /tmp; mkdir m; i=0
for d in DEVS; do
  [ $d = OWN ] && /system/bin/vinstall --mkfat /dev/OWN TESTDISK
  mkdir m/$d; mount -t vfat /dev/$d m/$d || echo "MOUNT FAILED $d"
done
work() {   # interleaves new folders with new, growing, shrinking, renamed and deleted files, so that folders and data share pieces of the disk
  cd /tmp/m/$1; max=$2; n=0
  while [ $n -lt ROUNDS ]; do
    mkdir "dir $n"; dd if=/system/bin/box of="dir $n/a.bin" bs=700 count=$((n * 7 % max + 1)) 2>/dev/null
    dd if=/system/bin/vsh of="dir $n/A long name with ümlauts, number $n.data" bs=1000 count=$((n * 13 % max + 1)) 2>/dev/null
    mkdir "dir $n/sub"; echo "round $n" > "dir $n/sub/text.txt"; [ $((n % 3)) = 0 ] && sync
    dd if=/system/bin/lua bs=511 count=$((n % max + 1)) 2>/dev/null >> "dir $n/a.bin"
    [ $n -gt 2 ] && { mv "dir $((n - 1))/a.bin" "dir $((n - 2))/moved $n.bin"; [ -d "dir $((n - 3))/sub" ] && { rm "dir $((n - 3))/sub/text.txt"; rmdir "dir $((n - 3))/sub"; }; }
    [ $((n % 4)) = 1 ] && truncate -s $((n * 333)) "dir $n/A long name with ümlauts, number $n.data"
    [ $((n % 5)) = 4 ] && rm -r "dir $((n - 2))"
    n=$((n + 1))
  done
}
for d in DEVS; do case $d in SMALL) work $d 40 ;; *) work $d 200 ;; esac; done
cd /tmp/m; find . -type f | while read f; do echo "written $(sha256sum "$f")"; done      # from memory; below the same files are read from the disk
cd /tmp/m; sync; for d in DEVS; do umount /tmp/m/$d || echo "UMOUNT FAILED $d"; done
for d in DEVS; do mount -t vfat /dev/$d /tmp/m/$d; done; find . -type f | while read f; do sha256sum "$f"; done; for d in DEVS; do umount /tmp/m/$d; done
"""
bad = 0
with tempfile.TemporaryDirectory(prefix="vectra-fat-") as t:
    t = pathlib.Path(t)
    devs = ["vd" + "abcdefgh"[i] for i in range(len(KINDS))]
    want = {}
    for d, (n, size, opt) in zip(devs, KINDS):
        subprocess.run(["truncate", "-s", size, t / d], check=True)
        if opt is None:
            continue
        subprocess.run(
            ["mkfs.fat", *opt, "-n", n.upper(), t / d], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        for k in range(12):  # files from another system: read and compared by VectraOS
            b = rnd.randbytes(rnd.randrange(1, 40000))
            (t / "x").write_bytes(b)
            subprocess.run(["mcopy", "-i", t / d, t / "x", f"::/From outside {k}.bin"], check=True)
            want[f"{d}/From outside {k}.bin"] = hashlib.sha256(b).hexdigest()
    s = (
        SCRIPT.replace("DEVS", " ".join(devs))
        .replace("OWN", devs[-1])
        .replace("SMALL", devs[0])
        .replace("ROUNDS", "40")
    )
    (t / "s.sh").write_text(s)
    r = subprocess.run(
        [
            sys.executable,
            R / "tools/guest.py",
            "--root",
            "--mem",
            "512",
            "--time",
            "60",
            "--vm",
            " ".join(f"--disk {t / d},virtio" for d in devs),
            t / "s.sh",
        ],
        capture_output=True,
        text=True,
    )
    got = {}
    written = {}
    for l in r.stdout.splitlines():
        p = l.split("  ", 1)
        if l.startswith("written "):
            written[p[1].removeprefix("./")] = p[0][8:]
            continue
        if len(p) == 2 and len(p[0]) == 64:
            got[p[1].removeprefix("./")] = p[0]
        elif l.strip():
            print("guest:", l)
            bad += 1
    if r.returncode:
        print(r.stderr[-1500:])
        bad += 1
    for n, h in want.items():
        if got.get(n) != h:
            print("VectraOS reads a file wrongly:", n)
            bad += 1
    for n in sorted(set(written) | set(got)):
        if written.get(n) != got.get(n):
            bad += 1
            print("not what was written:", n) if bad < 12 else None
    for d, (n, size, opt) in zip(devs, KINDS):
        c = subprocess.run(["fsck.fat", "-n", t / d], capture_output=True, text=True, errors="replace")
        mine = {k[len(d) + 1 :]: v for k, v in got.items() if k.startswith(d + "/")}
        wrong = 0
        o = t / ("o" + d)
        o.mkdir()
        e = subprocess.run(
            ["mcopy", "-s", "-n", "-Q", "-i", t / d, "::/", o],
            capture_output=True,
            text=True,
            errors="replace",
            env=dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8"),
        )
        have = {str(p.relative_to(o)): hashlib.sha256(p.read_bytes()).hexdigest() for p in o.rglob("*") if p.is_file()}
        for k in set(mine) | set(have):
            if mine.get(k) != have.get(k):
                wrong += 1
                print(
                    f"  {n}: {k}: "
                    + (
                        "differs"
                        if k in mine and k in have
                        else "missing outside"
                        if k in mine
                        else "missing in VectraOS"
                    )
                ) if wrong < 4 else None
        ok = c.returncode == 0 and not wrong and mine
        bad += not ok
        print(f"{n:5} {size:>5}: {len(mine)} files, {wrong} wrong, fsck {'clean' if c.returncode == 0 else 'ERRORS'}")
        print(
            "\n".join("  " + x for x in (c.stdout + c.stderr).splitlines()[1:12]) if c.returncode else "",
            end="" if not c.returncode else "\n",
        )
print("fat:", "ok" if not bad else f"{bad} problems")
sys.exit(bad > 0)
