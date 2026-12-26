#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fetches the tools needed to build and test VectraOS, without root. Nothing is installed in the system.

The C library musl is built from its release plus the security fixes in tools/musl. The other tools: on Arch and Manjaro
the script asks pacman for the packages, downloads them, compares each one with the SHA-256 in pacman's database, and
unpacks them into .toolchain/root. On other distributions it says which packages are missing, and the build uses the
installed programs.

usage: setup_toolchain.py [--musl]      --musl: only the C library
"""

import concurrent.futures as cf
import hashlib, os, re, shutil, subprocess, sys, tarfile, tempfile, time, urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TC = ROOT / ".toolchain"
PK = TC / "pkgs"
DST = TC / "root"

PACKAGES = """qemu-system-x86 qemu-img qemu-hw-display-virtio-gpu qemu-hw-usb-redirect qemu-ui-sdl qemu-ui-opengl qemu-ui-gtk qemu-audio-sdl
edk2-ovmf libisoburn""".split()
MUSL = "musl-1.2.6.tar.gz"
MUSL_SHA256 = "d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a"
MUSL_FROM = ["https://distfiles.alpinelinux.org/distfiles/edge/", "https://musl.libc.org/releases/"]
# program, what for, packages on Debian/Ubuntu and on Fedora
NEEDED = [
    ("gcc", "building", "gcc", "gcc"),
    ("make", "building", "make", "make"),
    ("patch", "building", "patch", "patch"),
    ("xorriso", "writing the ISO", "xorriso", "xorriso"),
    ("qemu-system-x86_64", "trying and testing", "qemu-system-x86 ovmf", "qemu-system-x86 edk2-ovmf"),
]

FAST_MIRRORS = ["https://mirror.bakertelekom.fr/manjaro/stable", "https://ftp.linux.org.tr/manjaro/stable"]


def download(url, timeout=60):
    with urllib.request.urlopen(
        urllib.request.Request(url, headers={"User-Agent": "python-urllib"}), timeout=timeout
    ) as r:
        return r.read()


def sync_hashes(names):
    """filename -> sha256, from pacman's sync databases."""
    want, out = set(names), {}
    for db in Path("/var/lib/pacman/sync").glob("*.db"):
        with tarfile.open(db) as t:
            for m in t:
                if not m.name.endswith("/desc"):
                    continue
                txt = t.extractfile(m).read().decode()
                f = re.search(r"%FILENAME%\n(.+)", txt)
                s = re.search(r"%SHA256SUM%\n(.+)", txt)
                if f and s and f.group(1) in want:
                    out[f.group(1)] = s.group(1)
    return out


def fetch(job):
    url, fname, sha = job
    dst = PK / fname
    if dst.exists() and hashlib.sha256(dst.read_bytes()).hexdigest() == sha:
        return fname, "cached"
    m = re.match(r"(.*)/(core|extra|multilib)/x86_64/", url)
    tail = url[len(m.group(1)) :]
    start = hash(fname) % len(FAST_MIRRORS)
    bases = ([] if "arch" in m.group(1).lower() else FAST_MIRRORS[start:] + FAST_MIRRORS[:start]) + [m.group(1)]
    err = None
    for b in bases:
        try:
            data = download(b + tail, 40)
            got = hashlib.sha256(data).hexdigest()
            if got != sha:
                err = f"sha256 mismatch from {b}"
                continue
            dst.write_bytes(data)
            return fname, f"{len(data) / 1e6:.1f} MB"
        except Exception as e:
            err = e
    raise SystemExit(f"could not fetch {fname}: {err}")


def arch():
    """All tools as packages, unpacked next to each other."""
    PK.mkdir(parents=True, exist_ok=True)
    out = subprocess.run(["pacman", "-Sp", *PACKAGES], capture_output=True, text=True)
    urls = [u.strip() for u in out.stdout.splitlines() if u.startswith("http")]
    if not urls:
        sys.exit("pacman does not know the packages: " + out.stderr.strip())
    names = [u.rsplit("/", 1)[1] for u in urls]
    sums = sync_hashes(names)
    missing = [n for n in names if n not in sums]
    if missing:
        sys.exit(f"no checksum for: {missing}")
    with cf.ThreadPoolExecutor(10) as ex:
        for name, st in ex.map(fetch, [(u, n, sums[n]) for u, n in zip(urls, names)]):
            print(f"  ok {name}  ({st})")
    DST.mkdir(parents=True, exist_ok=True)
    with cf.ThreadPoolExecutor(6) as ex:
        list(
            ex.map(
                lambda n: subprocess.run(["bsdtar", "-xf", str(PK / n), "-C", str(DST), "--exclude", ".*"], check=True),
                names,
            )
        )


def musl():
    """The C library from its release and our patches, into .toolchain/root/usr/lib/musl."""
    patches = sorted((ROOT / "tools/musl").glob("*.patch"))
    want = hashlib.sha256(MUSL_SHA256.encode() + b"".join(p.read_bytes() for p in patches)).hexdigest()
    stamp = DST / "usr/lib/musl/.stamp"
    if stamp.exists() and stamp.read_text() == want:
        print(f"  ok {MUSL} with {len(patches)} fixes  (already built)")
        return
    cache = TC / "downloads" / MUSL
    cache.parent.mkdir(parents=True, exist_ok=True)
    good = lambda: cache.exists() and hashlib.sha256(cache.read_bytes()).hexdigest() == MUSL_SHA256
    for base in MUSL_FROM:
        if good():
            break
        try:
            cache.write_bytes(download(base + MUSL, 30))
        except Exception as e:
            print(f"  {base}{MUSL}: {e}")
    if not good():
        sys.exit(f"{MUSL} could not be downloaded with the expected SHA-256")
    with tempfile.TemporaryDirectory(dir=TC) as t:
        with tarfile.open(cache) as tar:
            tar.extractall(t, filter="data")
        src = next(Path(t).glob("musl-*/"))
        run = lambda *c, **k: subprocess.run(c, cwd=src, check=True, stdout=subprocess.DEVNULL, **k)
        for p in patches:
            run("patch", "-p1", "--batch", "--fuzz=0", input=p.read_bytes())
        run("./configure", "--prefix=/usr/lib/musl", "--exec-prefix=/usr", "--disable-shared", "--enable-wrapper=gcc")
        run("make", f"-j{max(1, (os.cpu_count() or 2) // 2)}")
        run("make", f"DESTDIR={DST}", "install")
        to = DST / "usr/share/licenses/musl"
        to.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src / "COPYRIGHT", to / "COPYRIGHT")
    stamp.write_text(want)
    print(f"  ok {MUSL} with {len(patches)} fixes")


def main():
    t0 = time.time()
    musl()
    if "--musl" in sys.argv:
        pass
    elif shutil.which("pacman"):
        arch()
    else:
        missing = [n for n in NEEDED if not shutil.which(n[0]) and not (DST / "usr/bin" / n[0]).exists()]
        for name, why, deb, fed in missing:
            print(f"  missing: {name}, needed for {why}")
        if missing:
            print(
                "Install them with one of these:\n  sudo apt install "
                + " ".join(m[2] for m in missing)
                + "\n  sudo dnf install "
                + " ".join(m[3] for m in missing)
            )
    print(f"tools ready in {DST} ({time.time() - t0:.1f}s)")


if __name__ == "__main__":
    main()
