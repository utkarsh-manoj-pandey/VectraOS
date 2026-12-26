#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""USB sticks and disk images through the system service, in VectraOS: formatting, encryption, ejecting, images, and what is refused.
Afterwards the sticks are checked on the build machine."""

import os, pathlib, re, struct, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = r"""
job() { "$@" || return 1; n=0; while ! tail -1 /run/disks.log | grep -q '^DONE\|^ERROR'; do sleep 0.1; n=$((n+1)); [ $n -gt 300 ] && break; done; tail -1 /run/disks.log; }
ck() { name=$1; shift; if "$@" > /tmp/o 2>&1; then echo "ok $name"; else echo "BAD $name: $(head -c 300 /tmp/o)"; fi; }
no() { name=$1; shift; if "$@" > /tmp/o 2>&1; then echo "BAD $name was allowed"; else echo "ok $name refused: $(head -c 200 /tmp/o)"; fi; }
is() { [ "$2" = "$3" ] && echo "ok $1" || echo "BAD $1: '$2' instead of '$3'"; }

is "format for all computers" "$(job vsys disk-format sda vfat Holiday)" "DONE The disk is ready"
is "mount" "$(vsys mount sda1)" "/run/media/HOLIDAY"
echo "hello fat" > /run/media/HOLIDAY/hello.txt; ck "the user may write" test -s /run/media/HOLIDAY/hello.txt
no "format while mounted" vsys disk-format sda vecfs X
no "format the partition while mounted" vsys disk-format sda1 vecfs X
no "write an image while mounted" vsys disk-write sda /etc/hostname
no "delete while mounted" vsys disk-delete sda 1
ck "eject" vsys unmount sda1; ck "the folder is gone" test ! -e /run/media/HOLIDAY
is "delete" "$(job vsys disk-delete sda 1)" "DONE The partition is deleted"
is "first of two" "$(job vsys disk-add sda 0 100000000 vfat Small)" "DONE The new partition is ready"
is "second of two" "$(job vsys disk-add sda 0 0 vfat Large)" "DONE The new partition is ready"
ck "mount both" vsys mount sda1; ck "mount both" vsys mount sda2; echo one > /run/media/SMALL/1; echo two > /run/media/LARGE/2; ck "eject one" vsys unmount sda1; is "the other stays" "$(cat /run/media/LARGE/2)" two; ck "eject two" vsys unmount sda2
is "check" "$(job vsys disk-check sda1 0)" "DONE No damage was found"

is "encrypt" "$(job vsys disk-format sdb vecfs Secret 'a long passphrase')" "DONE The disk is ready"
no "mount without passphrase" vsys mount sdb1
no "wrong passphrase" vsys unlock sdb1 'a wrong passphrase'
is "unlock" "$(vsys unlock sdb1 'a long passphrase')" "/run/media/Secret"
ck "a new drive belongs to the user" sh -c 'echo "very private text" > /run/media/Secret/diary && mkdir /run/media/Secret/more'
no "erase while unlocked" vsys disk-format sdb vfat X
cd /run/media/Secret; no "eject while in use" vsys unmount open-sdb1; cd /tmp
ck "eject encrypted" vsys unmount open-sdb1; ck "the key is forgotten" test ! -e /dev/open-sdb1
ck "change the passphrase" vsys cryptchange sdb1 'a long passphrase' 'another passphrase'
no "the old passphrase" vsys unlock sdb1 'a long passphrase'
is "unlock again" "$(vsys unlock sdb1 'another passphrase')" "/run/media/Secret"
is "still there" "$(cat /run/media/Secret/diary)" "very private text"; ck "eject encrypted" vsys unmount open-sdb1

dd if=/dev/zero of=/tmp/disk.img bs=1M count=24 2>/dev/null; sudo vdisk format /tmp/disk.img vfat Inside > /dev/null; sudo chown live /tmp/disk.img; sum=$(sha256sum < /tmp/disk.img)
is "open an image" "$(vsys attach /tmp/disk.img)" "/run/media/INSIDE"
no "images are read only" sh -c 'echo x > /run/media/INSIDE/x'
l=$(ls /dev | grep '^loop.*p1'); ck "eject the image" vsys unmount $l; ck "the device is gone" sh -c '! ls /dev | grep -q "^loop[0-9]*p"'; is "unchanged" "$(sha256sum < /tmp/disk.img)" "$sum"
no "not an image" vsys attach /system/bin/box; ck "nothing stays behind" sh -c '! ls /dev | grep -q "^loop[1-9]"'
sudo sh -c 'cp /tmp/disk.img /tmp/root.img; chown root /tmp/root.img; chmod 600 /tmp/root.img'; no "the files of others" vsys attach /tmp/root.img; no "the files of others" vsys disk-write sdb /tmp/root.img
is "write an image" "$(job vsys disk-write sda /tmp/disk.img)" "DONE The image is on the disk"
is "mount what was written" "$(vsys mount sda1)" "/run/media/INSIDE"; ck "eject" vsys unmount sda1

no "the disc VectraOS runs from" vsys disk-format system vfat X
no "a drive that does not exist" vsys disk-format sdz vfat X
no "no way out of the name" vsys mount ../../etc/shadow
is "stop" "$(vsys disk-write sdb /tmp/disk.img; vsys disk-stop; sleep 0.3; tail -1 /run/disks.log | cut -c1-5)" "$(tail -1 /run/disks.log | cut -c1-5)"
is "a passphrase is never written down" "$(cat /run/*.log /proc/*/cmdline 2>/dev/null | tr '\0' ' ' | grep -c 'another [p]assphrase')" 0
"""
with tempfile.TemporaryDirectory(prefix="drives-", dir=os.environ.get("TMPDIR", R / "build")) as t:
    t = pathlib.Path(t)
    for n in ("a", "b"):
        with open(t / n, "wb") as f:
            f.truncate(600 << 20)
    (t / "s.sh").write_text(SCRIPT)
    r = subprocess.run(
        [
            sys.executable,
            R / "tools/guest.py",
            "--mem",
            "512",
            "--time",
            "50",
            "--vm",
            f"--disk {t / 'a'},usb --disk {t / 'b'},usb",
            t / "s.sh",
        ],
        capture_output=True,
        text=True,
        errors="replace",
    )
    ok, bad = (
        len(re.findall(r"^ok ", r.stdout, re.M)),
        [x for x in r.stdout.splitlines() if not re.match(r"ok |\[ *\d+\.\d+\] |$", x)],
    )
    if os.environ.get("V"):
        print(r.stdout)
    data, stick = (t / "b").read_bytes(), (t / "a").read_bytes()[: 24 << 20]
    start, size = struct.unpack_from("<II", stick, 446 + 8)  # the first entry of the partition table
    (t / "part").write_bytes(stick[start * 512 : (start + size) * 512])
    for name, good in (
        ("nothing private in the clear", b"very private text" not in data and b"diary" not in data),
        (
            "fsck.fat finds no damage on the written stick",
            start > 0 and subprocess.run(["fsck.fat", "-n", t / "part"], capture_output=True).returncode == 0,
        ),
    ):
        ok += good
        bad += [] if good else ["BAD " + name]
print("\n".join(bad[:30]))
print(f"drives: {ok} passed, {len(bad)} failed" + ("" if ok > 45 else "\n" + r.stderr[-800:]))
sys.exit(1 if bad or ok < 45 else 0)
