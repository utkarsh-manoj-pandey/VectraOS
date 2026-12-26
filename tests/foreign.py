#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""FAT and ISO 9660 against other implementations: volumes made by mkfs.fat/mtools/xorriso are read in VectraOS, files
written by VectraOS are checked with fsck.fat and read back with mtools."""

import concurrent.futures as cf, os, pathlib, random, re, subprocess, sys, tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import host

R = pathlib.Path(__file__).resolve().parent.parent
T = pathlib.Path(tempfile.mkdtemp(prefix="vectra-foreign"))
PY = sys.executable


def fnv(b):
    import ctypes

    global L
    if "L" not in globals():
        so = T / "fnv.so"
        subprocess.run(
            ["gcc", "-O2", "-shared", "-fPIC", "-x", "c", "-", "-o", so],
            input=b"unsigned f(const unsigned char*p,unsigned long n){unsigned h=2166136261u;while(n--)h=(h^*p++)*16777619u;return h;}",
            check=True,
        )
        L = ctypes.CDLL(str(so))
        L.f.argtypes = [ctypes.c_char_p, ctypes.c_ulong]
        L.f.restype = ctypes.c_uint
    return "%08x" % L.f(b, len(b))


fnv(b"")


def tree(rng):
    out = {}
    for i in range(60):
        out[f"File number {i} with a long name.data"] = rng.randbytes(
            rng.choice([0, 1, 511, 512, 513, 4095, 4096, 4097, 30000, 65536, 200001])
        )
    for i in range(25):
        out[f"deep/er/dir{i % 5}/SHORT{i}.TXT"] = rng.randbytes(rng.randrange(20000))
    out["unicode-äöü-名前.txt"] = b"hello"
    out["big.bin"] = rng.randbytes(9 << 20)
    return out


def fat(bits, mb, spc):
    n = f"fat{bits}-{spc}"
    img = T / f"{n}.img"
    rng = random.Random(bits * 100 + spc)
    files = tree(rng)
    src = T / n
    img.write_bytes(b"")
    os.truncate(img, mb << 20)
    subprocess.run(
        ["mkfs.fat", "-F", str(bits), "-s", str(spc), "-n", "TEST", img], check=True, stdout=subprocess.DEVNULL
    )
    for f, d in files.items():
        p = src / f
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(d)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8")
    subprocess.run(["mcopy", "-s", "-Q", "-i", img, *sorted(src.iterdir()), "::"], check=True, env=env)
    log = boot(n, f"fat=/dev/vda", "--disk", f"{img},virtio")
    bad = compare(log, files) + fails(log)
    c = subprocess.run(["fsck.fat", "-n", "-v", img], capture_output=True, text=True)
    again = log.split("hash: again")[-1] if "hash: again" in log else ""
    if c.returncode:
        bad.append("fsck.fat: " + " / ".join(c.stdout.splitlines()[-6:]))
    back = T / (n + "-back")
    back.mkdir()
    subprocess.run(["mcopy", "-s", "-n", "-i", img, "::*", back], env=env, capture_output=True)
    now = {str(p.relative_to(back)): p.read_bytes() for p in back.rglob("*") if p.is_file()}
    bad += compare(again, now)
    return n, bad, len(now)


def compare(log, files):
    got = {
        re.sub("/+", "/", m[3]).strip("/"): (m[1], int(m[2]))
        for m in re.finditer(r"hash: ([0-9a-f]{8}) (\d+) (.*)", log.split("hash: again")[0])
    }
    want = {f: (fnv(d), len(d)) for f, d in files.items()}
    return [
        f"{f!r}: got {got.get(f)}, want {want.get(f)}"
        for f in sorted(set(got) | set(want))
        if got.get(f) != want.get(f)
    ][:4]


def fails(log):
    return [l for l in log.splitlines() if "FAIL" in l or "PANIC" in l or "cannot" in l][:5] or (
        [] if "ktest: done" in log or re.search(r"ktest: \d+ passed, 0 failed", log) else ["did not finish"]
    )


def boot(n, arg, *opts, iso=None):
    out = T / f"{n}.iso"
    if not iso:
        subprocess.run(
            [
                PY,
                R / "tools/mkiso.py",
                "-o",
                out,
                "--system",
                R / "build/ktest.img",
                "--cmdline",
                f"verbose panic=exit {arg}",
            ],
            check=True,
            stdout=subprocess.DEVNULL,
        )
    subprocess.run(
        [
            PY,
            R / "tools/vm.py",
            "--iso",
            iso or out,
            "--serial",
            T / f"{n}.log",
            *opts,
            "--",
            "wait ktest: \\d+ passed 50; sleep 0.2",
        ],
        capture_output=True,
    )
    t = (T / f"{n}.log").read_text(errors="replace").replace("\r", "")
    if os.environ.get("KEEP"):
        pathlib.Path(os.environ["KEEP"], n + ".log").write_text(t)
    return t


def iso(kind):
    n = "iso-" + kind
    src = T / n
    files = tree(random.Random(5))
    if kind == "joliet":
        files = {f.replace("ü-名前", "ue"): d for f, d in files.items()}
    for f, d in files.items():
        p = src / f
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(d)
    img = T / f"{n}-data.iso"
    env = dict(host.env(), LC_ALL="C.UTF-8")
    subprocess.run(
        [
            host.tool("xorriso"),
            "-as",
            "mkisofs",
            "-quiet",
            *({"rock": ["-R"], "joliet": ["-J", "-joliet-long"]}[kind]),
            "-o",
            img,
            src,
        ],
        check=True,
        env=env,
        capture_output=True,
    )
    log = boot(n, "iso=/dev/vda", "--disk", f"{img},virtio")
    return n, compare(log, files) + fails(log), len(files)


jobs = [
    (fat, 32, 100, 1),
    (fat, 32, 300, 8),
    (fat, 32, 2200, 64),
    (fat, 16, 100, 4),
    (fat, 12, 100, 64),
    (iso, "rock"),
    (iso, "joliet"),
]
ok = True
with cf.ThreadPoolExecutor(5) as ex:
    for f in cf.as_completed([ex.submit(*j) for j in jobs]):
        n, bad, count = f.result()
        ok &= not bad
        print(
            f"{n:10} {count} files: {'all identical' if not bad else 'PROBLEMS'}" + "".join("\n    " + b for b in bad),
            flush=True,
        )
subprocess.run(["rm", "-rf", T])
sys.exit(not ok)
