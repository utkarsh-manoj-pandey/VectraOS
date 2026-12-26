#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Download the third-party sources VectraOS builds from (parallel, pinned by SHA-256).

Every archive is unpacked into its own directory under third_party/. Pins live in
tools/sources.lock; run with --relock after deliberately changing a version.
"""

import concurrent.futures as cf
import hashlib, json, shutil, sys, tarfile, time, urllib.request, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TP = ROOT / "third_party"
CACHE = ROOT / ".toolchain" / "downloads"
LOCK = ROOT / "tools" / "sources.lock"
GH = "https://github.com"
RAW = "https://raw.githubusercontent.com"

# name -> (url, kind)   kind: "tar" strips one leading directory, "zip" keeps paths, "file" copies
SOURCES = {
    "limine": (f"{GH}/limine-bootloader/limine/releases/download/v12.12.0/limine-binary.tar.xz", "tar"),
    "limine-protocol/limine.h": (
        f"{RAW}/limine-bootloader/limine-protocol/877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157/include/limine.h",
        "file",
    ),
    "stb/stb_truetype.h": (f"{RAW}/nothings/stb/9f755b604db3492df2cbeb39bf84b81e3e3932e3/stb_truetype.h", "file"),
    "stb/stb_image.h": (f"{RAW}/nothings/stb/1da9ade1e66195252114f5da497f244704a6c58d/stb_image.h", "file"),
    "stb/stb_image_write.h": (f"{RAW}/nothings/stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_image_write.h", "file"),
    "pl_mpeg/pl_mpeg.h": (f"{RAW}/phoboslab/pl_mpeg/c871f2be022ece7ef4f64230b4fb8e1fb9eb6023/pl_mpeg.h", "file"),
    "dr_libs/dr_mp3.h": (f"{RAW}/mackron/dr_libs/7f032b984ae5dd3ab8a58721375aca9200f91965/dr_mp3.h", "file"),
    "dr_libs/dr_flac.h": (f"{RAW}/mackron/dr_libs/09e1d68709127b32e74c0029e04198df6ee0b4b2/dr_flac.h", "file"),
    "dr_libs/dr_wav.h": (f"{RAW}/mackron/dr_libs/dfbebc36e7a17a0f9511798c1bd77d96f0e74413/dr_wav.h", "file"),
    "miniz": (f"{GH}/richgel999/miniz/releases/download/3.1.0/miniz-3.1.0.zip", "zip"),
    "micropython": (f"{GH}/micropython/micropython/releases/download/v1.29.0/micropython-1.29.0.tar.xz", "tar"),
    "quickjs": (f"{GH}/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz", "tar"),
    "lua": (f"{GH}/lua/lua/archive/refs/tags/v5.5.1.tar.gz", "tar"),
    "tinycc": (f"{GH}/TinyCC/tinycc/archive/812efdd02eca37ff7602602550f1752f367ef38e.tar.gz", "tar"),
    "bearssl": ("https://bearssl.org/bearssl-0.6.tar.gz", "tar"),
    "inter": (f"{GH}/rsms/inter/releases/download/v4.1/Inter-4.1.zip", "zip"),
    "jetbrains-mono": (f"{GH}/JetBrains/JetBrainsMono/releases/download/v2.304/JetBrainsMono-2.304.zip", "zip"),
    "liberation-fonts": (
        f"{GH}/liberationfonts/liberation-fonts/files/7261482/liberation-fonts-ttf-2.1.5.tar.gz",
        "tar",
    ),
}


def unpack(archive, dst, kind):
    """Python's own unpackers, so that nothing has to be installed; both refuse paths that lead outside."""
    if kind == "zip":
        with zipfile.ZipFile(archive) as z:
            z.extractall(dst)
        return
    with tarfile.open(archive) as t:
        for m in t:
            m.name = m.name.partition("/")[2]  # without the leading directory
            if m.islnk():
                m.linkname = m.linkname.partition("/")[2]
            if m.name:
                t.extract(m, dst, filter="data")


def get(name):
    url, kind = SOURCES[name]
    CACHE.mkdir(parents=True, exist_ok=True)
    c = CACHE / (name.replace("/", "__") + "." + kind)
    want = lock.get(name, {}).get("sha256") if lock.get(name, {}).get("url") == url else None
    if not (c.exists() and want and hashlib.sha256(c.read_bytes()).hexdigest() == want):
        req = urllib.request.Request(url, headers={"User-Agent": "python-urllib"})
        with urllib.request.urlopen(req, timeout=60) as r:
            data = r.read()
        got = hashlib.sha256(data).hexdigest()
        if want and got != want and "--relock" not in sys.argv:
            return name, None, f"SHA-256 mismatch: expected {want[:16]}.. got {got[:16]}.."
        c.write_bytes(data)
    sha = hashlib.sha256(c.read_bytes()).hexdigest()
    dst = TP / name
    if kind == "file":
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(c, dst)
    elif not (dst / ".stamp").exists() or (dst / ".stamp").read_text() != sha:
        if dst.exists():
            shutil.rmtree(dst)
        dst.mkdir(parents=True)
        unpack(c, dst, kind)
        (dst / ".stamp").write_text(sha)
    return name, {"url": url, "sha256": sha}, f"{c.stat().st_size / 1e6:.1f} MB"


if __name__ == "__main__":
    t0 = time.time()
    lock = json.loads(LOCK.read_text()) if LOCK.exists() else {}
    names = [a for a in sys.argv[1:] if not a.startswith("-")] or list(SOURCES)
    bad = 0
    with cf.ThreadPoolExecutor(12) as ex:
        futs = {ex.submit(get, n): n for n in names}
        for f in cf.as_completed(futs):
            try:
                n, entry, msg = f.result()
            except Exception as e:
                n, entry, msg = futs[f], None, f"{type(e).__name__}: {e}"
            if entry:
                lock[n] = entry
            else:
                bad += 1
            print(f"  {'ok  ' if entry else 'FAIL'} {n:26s} {msg}", flush=True)
    LOCK.write_text(json.dumps(dict(sorted(lock.items())), indent=1) + "\n")
    print(f"{len(names) - bad}/{len(names)} sources ready ({time.time() - t0:.1f}s)")
    sys.exit(1 if bad else 0)
