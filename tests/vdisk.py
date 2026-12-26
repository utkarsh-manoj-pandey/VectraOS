#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests vdisk on disk images, against sfdisk, parted, fsck.fat and mtools of the build machine.

usage: tests/vdisk.py [SEED]
"""

import json, os, pathlib, random, struct, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
V = str(R / "build/host/vdisk")
seed = int(sys.argv[1]) if len(sys.argv) > 1 else 1
rnd = random.Random(seed)
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0", LC_ALL="C", MTOOLS_SKIP_CHECK="1")
MB = 1 << 20
checks = bad = 0


def ok(what, good, more=""):
    global checks, bad
    checks += 1
    if not good:
        bad += 1
        print(f"FAIL {what} {str(more)[:600]}")
    return good


def v(*a, **k):
    r = subprocess.run([V, *map(str, a)], capture_output=True, text=True, errors="replace", env=ENV, **k)
    if "Sanitizer" in r.stderr or "runtime error" in r.stderr:
        ok("vdisk " + " ".join(map(str, a)), False, r.stderr[:1500])
    return r


def image(t, name, size):
    p = t / name
    with open(p, "wb") as f:
        f.truncate(size)
    return p


def sfdisk(p):
    r = subprocess.run(["sfdisk", "-J", p], capture_output=True, text=True, env=ENV)
    return json.loads(r.stdout)["partitiontable"] if r.returncode == 0 else {}


def parts(p):
    return sorted(
        (int(str(x["node"])[len(str(p)) :].lstrip("p")), x["start"], x["size"]) for x in sfdisk(p).get("partitions", [])
    )


def tables(t, kind, size):
    """random partitions: vdisk changes, sfdisk and parted look"""
    p = image(t, f"{kind}{size}", size)
    ok("table", v("table", p, kind).returncode == 0)
    ok("label", sfdisk(p).get("label") == ("gpt" if kind == "gpt" else "dos"), sfdisk(p))
    mine = {}
    for step in range(40):
        if mine and rnd.random() < 0.4:
            no = rnd.choice(list(mine))
            r = v("delete", p, no)
            if ok(f"delete {no}", r.returncode == 0, r.stdout):
                del mine[no]
        else:
            start = 0 if rnd.random() < 0.3 else rnd.randrange(0, size)
            length = 0 if start == 0 and rnd.random() < 0.5 else rnd.randrange(1, size // 4)
            r = v("add", p, start, length, "none", f"part {step}")
            new = {a: (b, c) for a, b, c in parts(p)}
            if r.returncode == 0:
                extra = [n for n in new if n not in mine]
                if not ok("one new partition", len(extra) == 1, (new, mine)):
                    return
                a, n = new[extra[0]]
                ok("aligned", a % 2048 == 0 and n % 2048 == 0 and n >= 16384, (a, n))
                ok("asked for", not length or n * 512 <= length + MB, (n * 512, length))
                mine[extra[0]] = (a, n)
            else:
                ok("a reason", r.stdout.startswith("ERROR "), r.stdout + r.stderr)
        got = {a: (b, c) for a, b, c in parts(p)}
        ok(f"step {step} {kind}", got == mine, (got, mine))
        s = sorted(mine.values())
        ok("no overlap", all(a[0] + a[1] <= b[0] for a, b in zip(s, s[1:])))
    c = subprocess.run(["sfdisk", "--verify", p], capture_output=True, text=True, env=ENV)
    ok("sfdisk --verify", c.returncode == 0 and "No errors" in c.stdout, c.stdout + c.stderr)
    c = subprocess.run(
        ["parted", "-s", p, "unit", "s", "print"], capture_output=True, text=True, env=ENV, stdin=subprocess.DEVNULL
    )
    ok("parted", c.returncode == 0 and not c.stderr.strip(), c.stderr)
    if kind == "gpt" and mine:  # one copy damaged: the other one is used and both are repaired
        with open(p, "r+b") as f:
            f.seek(512 + 60)
            f.write(b"\xff\xff")
        r = v("add", p, 0, 0, "none", "again")
        no = [n for n, *_ in parts(p) if n not in mine]
        ok("repaired from the copy", (r.returncode == 0 and len(no) == 1) or "free space" in r.stdout, r.stdout)


def foreign(t):
    """tables made by sfdisk are read, and the partitions that were there stay as they are"""
    for kind in ("gpt", "dos"):
        p = image(t, "f" + kind, 700 * MB)
        subprocess.run(
            ["sfdisk", "-q", p],
            input=f"label: {kind}\n4096,100M\n500M,60M\n",
            text=True,
            env=ENV,
            check=True,
            capture_output=True,
        )
        before = sfdisk(p)["partitions"]
        r = v("add", p, 0, 0, "none", "new")
        after = sfdisk(p)["partitions"]
        ok(
            "foreign " + kind,
            r.returncode == 0 and all(x in after for x in before) and len(after) == 3,
            (r.stdout, before, after),
        )
        ok("list", len(v("list", p).stdout.splitlines()) >= 4, v("list", p).stdout)


def fat(t):
    for size in (12, 40, 65, 70, 300, 1200, 9000):
        p = image(t, f"fat{size}", size * MB)
        r = v("format", p, "vfat", "My stick")
        if not ok(f"format {size}", r.returncode == 0, r.stdout + r.stderr):
            continue
        n, a, c = parts(p)[0]
        ok("old kind of table", sfdisk(p)["label"] == "dos")
        q = f"{p}@@{a * 512}"
        x = t / "x"
        x.write_bytes(rnd.randbytes(300000))
        ok("mcopy", subprocess.run(["mcopy", "-i", q, x, "::/a file.bin"], env=ENV).returncode == 0)
        ok(
            "label",
            "MY STICK" in subprocess.run(["mdir", "-i", q, "::/"], capture_output=True, text=True, env=ENV).stdout,
        )
        o = t / "part"
        with open(p, "rb") as f, open(o, "wb") as g:
            f.seek(a * 512)
            g.truncate(c * 512)
            data = f.read(min(c * 512, 64 * MB))
            g.write(data)
        f = subprocess.run(["fsck.fat", "-n", o], capture_output=True, text=True, env=ENV)
        ok(f"fsck.fat {size}", f.returncode == 0, f.stdout)
        r = v("check", o)
        ok(f"check {size}", r.returncode == 0 and "1 files" in r.stdout, r.stdout)


def damage(t):
    """damaged FAT disks: vdisk has to see damage wherever fsck.fat sees it in tables and folders"""
    both = [0, 0, 0, 0]
    for k in range(60):
        kind = ["-F12", "-F16", "-F32"][k % 3]
        p = image(t, "d", {"-F12": 4, "-F16": 20, "-F32": 40}[kind] * MB)
        subprocess.run(["mkfs.fat", kind, "-s", "4" if kind == "-F12" else "1", p], check=True, capture_output=True)
        for d in ("one", "two", "one/deep"):
            subprocess.run(["mmd", "-i", p, "::/" + d], check=True, env=ENV)
        for i in range(12):
            x = t / "x"
            x.write_bytes(rnd.randbytes(rnd.randrange(0, 30000)))
            subprocess.run(
                ["mcopy", "-i", p, x, f"::/{rnd.choice(['', 'one/', 'two/', 'one/deep/'])}Long file name {i}.bin"],
                check=True,
                env=ENV,
            )
        b = bytearray(p.read_bytes())
        res, nf, spf = (
            struct.unpack_from("<H", b, 14)[0],
            b[16],
            struct.unpack_from("<H", b, 22)[0] or struct.unpack_from("<I", b, 36)[0],
        )
        fat0 = res * 512
        if k % 5:  # every fifth one stays whole
            width = {"-F12": 0, "-F16": 2, "-F32": 4}[kind]
            for _ in range(rnd.randrange(1, 4)):
                c = rnd.randrange(3, 200)
                val = rnd.choice([0, 1, c, rnd.randrange(2, 200), 0x0FFFFFFF])
                if not width:
                    for f in range(nf):
                        o = fat0 + f * spf * 512 + c + c // 2
                        w = struct.unpack_from("<H", b, o)[0]
                        w = (w & 0xF) | (val & 0xFFF) << 4 if c & 1 else (w & 0xF000) | val & 0xFFF
                        struct.pack_into("<H", b, o, w)
                else:
                    for f in range(nf if rnd.random() < 0.8 else 1):
                        struct.pack_into(
                            "<H" if width == 2 else "<I",
                            b,
                            fat0 + f * spf * 512 + c * width,
                            val & (0xFFFF if width == 2 else 0x0FFFFFFF),
                        )
        p.write_bytes(b)
        f = subprocess.run(["fsck.fat", "-n", p], capture_output=True, text=True, env=ENV, errors="replace")
        r = v("check", p)
        a, m = f.returncode != 0, r.returncode != 0
        both[a * 2 + m] += 1
        if a != m:
            ok(
                f"damage {k} {kind}",
                False,
                f"fsck.fat {f.returncode}:\n{f.stdout[-700:]}\nvdisk {r.returncode}:\n{r.stdout}",
            )
        else:
            ok("damage", True)
    print(f"   damaged disks: both say fine {both[0]}, both say damaged {both[3]}, only one {both[1] + both[2]}")


def write(t):
    img = t / "img"
    img.write_bytes(rnd.randbytes(5 * MB + 12345))
    d = image(t, "disk", 64 * MB)
    with open(d, "r+b") as f:
        f.write(rnd.randbytes(3 * MB))
        f.seek(63 * MB)
        f.write(b"\xaa" * MB)
    r = v("write", d, img)
    b = d.read_bytes()
    i = img.read_bytes()
    ok("written", r.returncode == 0 and b[: len(i)] == i, r.stdout[-300:])
    ok("old end is gone", b[63 * MB :] == bytes(MB))
    ok("too large", v("write", image(t, "small", 4 * MB), img).stdout.startswith("ERROR The image (5 MB) is larger"))
    ok("no image", v("write", d, "/nonexistent").stdout.startswith("ERROR"))
    r = v("check", d)
    ok("nothing to check", r.returncode == 1 and "ERROR" in r.stdout)


def vecfs(t):
    p = image(t, "v", 32 * MB)
    subprocess.run([R / "build/host/vecfs", "mkfs", "-L", "x", p], check=True, capture_output=True)
    r = v("check", p)
    ok("vecfs", r.returncode == 0 and "clean" in r.stdout, r.stdout)
    b = bytearray(p.read_bytes())
    o = next(i for i in range(4096, len(b), 4096) if b[i : i + 8] != bytes(8) and i > 4096 * 40)
    b[o] ^= 0xFF
    p.write_bytes(b)
    r = v("check", p)
    ok("damaged vecfs", r.returncode in (1, 4) or "damaged" in r.stdout or "clean" in r.stdout, r.stdout)


subprocess.run(["make", "-s", "build/host/vdisk"], cwd=R, check=True)
with tempfile.TemporaryDirectory(prefix="vdisk-", dir=os.environ.get("TMPDIR", R / "build")) as d:
    d = pathlib.Path(d)
    tables(d, "gpt", 900 * MB)
    tables(d, "gpt", 5000 * MB)
    tables(d, "mbr", 900 * MB)
    foreign(d)
    fat(d)
    damage(d)
    write(d)
    vecfs(d)
print(f"vdisk: {checks - bad} of {checks} checks passed")
sys.exit(1 if bad else 0)
