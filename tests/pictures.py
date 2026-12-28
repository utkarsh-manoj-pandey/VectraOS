#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The picture reader of the desktop (user/aura/pixin.c) against Pillow: kinds of JPEG and PNG, made smaller, damaged files.
Needs Pillow and numpy on the build machine; without them nothing is checked."""

import io, pathlib, random, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

try:
    import numpy as np
    from PIL import Image, ImageDraw, ImageFilter
except ImportError:
    print("pictures: Pillow or numpy is missing, nothing was checked")
    sys.exit(0)

ROOT = pathlib.Path(__file__).resolve().parent.parent
APP = ROOT / "build/host/pixels"
good, bad = 0, []


def photo(w, h, mode="RGB"):
    """soft colours, edges, a little noise"""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    a = np.stack([128 + 100 * np.sin(x / 37 + y / 91), 128 + 90 * np.cos(y / 53), 128 + 80 * np.sin((x + y) / 71)], -1)
    im = Image.fromarray(a.clip(0, 255).astype(np.uint8))
    d = ImageDraw.Draw(im)
    rnd = random.Random(7)
    for _ in range(12):
        cx, cy, r = rnd.randrange(w), rnd.randrange(h), rnd.randrange(4, max(5, min(w, h) // 4))
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=tuple(rnd.randrange(256) for _ in range(3)))
    im = im.filter(ImageFilter.GaussianBlur(1.2))
    a = np.asarray(im).astype(np.int16) + np.random.default_rng(3).integers(-4, 5, (h, w, 3))
    return Image.fromarray(a.clip(0, 255).astype(np.uint8)).convert(mode)


def ours(data, *how):
    with tempfile.NamedTemporaryFile() as f:
        f.write(data)
        f.flush()
        p = subprocess.run([APP, f.name, *map(str, how)], capture_output=True, timeout=60)
    if p.returncode or p.stderr:
        return None if p.returncode in (2, 3) and not p.stderr else p.stderr.decode()[:600]
    w, h = np.frombuffer(p.stdout[:8], np.int32)
    a = np.frombuffer(p.stdout[8:], np.uint8).reshape(h, w, 4)
    return a[..., [2, 1, 0, 3]].astype(np.int16)


def check(name, data, want, most, mean, *how):
    a = ours(data, *how)
    if want is None:
        return bad.append(f"{name}: {a}") if isinstance(a, str) else True
    if a is None or isinstance(a, str):
        return bad.append(f"{name}: not read: {a}")
    want = np.asarray(want).astype(np.int16)
    if a.shape[:2] != want.shape[:2]:
        return bad.append(f"{name}: size {a.shape} instead of {want.shape}")
    if want.shape[2] == 4:  # ours are multiplied by how opaque they are
        want = np.concatenate([(want[..., :3] * want[..., 3:].astype(np.int32) + 127) // 255, want[..., 3:]], -1)
    else:
        a = a[..., :3]
    d = np.abs(a - want)
    if d.max() > most or d.mean() > mean:
        y, x = np.unravel_index(d.max(-1).argmax(), d.shape[:2])
        return bad.append(f"{name}: differs by up to {d.max()} at {x},{y}, {d.mean():.3f} on average")
    return True


def save(im, kind="JPEG", **kw):
    b = io.BytesIO()
    im.save(b, kind, **kw)
    return b.getvalue()


jobs = []
A, B = photo(333, 217), photo(1200, 800)
for q in (30, 75, 95, 100):
    for name, sub in (("4:4:4", 0), ("4:2:2", 1), ("4:2:0", 2)):
        for prog in (False, True):
            d = save(A, quality=q, subsampling=sub, progressive=prog)
            jobs.append(
                (
                    f"JPEG {name} quality {q}{' progressive' if prog else ''}",
                    d,
                    Image.open(io.BytesIO(d)).convert("RGB"),
                    6 if sub else 4,
                    0.8,
                    "whole",
                )
            )
for w, h in ((1, 1), (7, 9), (8, 8), (16, 16), (17, 33), (640, 1), (1, 300)):
    for sub in (0, 2):
        d = save(photo(max(w, 8), max(h, 8)).crop((0, 0, w, h)), quality=90, subsampling=sub)
        soft = w < 5 and sub  # libjpeg does not smooth the colours of such narrow pictures
        jobs.append(
            (
                f"JPEG {w}x{h} {sub}",
                d,
                Image.open(io.BytesIO(d)).convert("RGB"),
                40 if soft else 6,
                3 if soft else 1,
                "whole",
            )
        )
d = save(A.convert("L"), quality=80)
jobs.append(("JPEG grey", d, Image.open(io.BytesIO(d)).convert("RGB"), 3, 0.6, "whole"))
d = save(A.convert("L"), quality=80, progressive=True)
jobs.append(("JPEG grey progressive", d, Image.open(io.BytesIO(d)).convert("RGB"), 3, 0.6, "whole"))
d = save(A, quality=85, restart_marker_blocks=5)
jobs.append(("JPEG with restart markers", d, Image.open(io.BytesIO(d)).convert("RGB"), 6, 0.8, "whole"))
d = save(A, quality=85, restart_marker_rows=1, progressive=True)
jobs.append(("JPEG with restart markers, progressive", d, Image.open(io.BytesIO(d)).convert("RGB"), 6, 0.8, "whole"))
c = A.convert("CMYK")
d = save(c, quality=92)
g = 255 - np.asarray(Image.open(io.BytesIO(d))).astype(np.int32)  # Pillow gives ink
jobs.append(("JPEG CMYK", d, ((g[..., :3] * g[..., 3:] + 127) // 255).astype(np.uint8), 5, 1, "whole"))
d = save(A, quality=90, keep_rgb=True)
jobs.append(("JPEG RGB", d, Image.open(io.BytesIO(d)).convert("RGB"), 4, 0.8, "whole"))
for turn in range(2, 9):
    ex = Image.Exif()
    ex[0x112] = turn
    d = save(A, quality=95, subsampling=0, exif=ex)
    from PIL import ImageOps

    jobs.append(
        (f"JPEG held as {turn}", d, ImageOps.exif_transpose(Image.open(io.BytesIO(d))).convert("RGB"), 4, 0.8, "whole")
    )


def cjpeg(*args):
    p = subprocess.run(["cjpeg", *args], input=save(A, "PPM"), capture_output=True)
    return p.stdout if p.returncode == 0 else None


try:
    for s in ("1x2", "4x1", "2x2,1x1,1x1", "2x1,1x1,1x1", "1x1,1x1,1x1", "4x2,1x1,1x1", "2x2,2x1,1x2"):
        d = cjpeg("-quality", "90", "-sample", s if "," in s else s + ",1x1,1x1")
        if d:
            jobs.append(
                (
                    f"JPEG sampled {s}",
                    d,
                    Image.open(io.BytesIO(d)).convert("RGB"),
                    60 if s[0] == "4" or s == "2x2,2x1,1x2" else 8,
                    1.5,
                    "whole",
                )
            )
    with tempfile.NamedTemporaryFile("w", suffix=".txt") as f:
        f.write("0;\n1;\n2;\n")
        f.flush()
        d = cjpeg("-quality", "90", "-scans", f.name)
        jobs.append(("JPEG, one colour after the other", d, Image.open(io.BytesIO(d)).convert("RGB"), 6, 0.8, "whole"))
except FileNotFoundError:
    pass
for small in (2, 4, 8):
    for sub in (0, 2):
        for prog in (False, True):
            d = save(B, quality=90, subsampling=sub, progressive=prog)
            want = np.asarray(Image.open(io.BytesIO(d)).convert("RGB")).astype(np.float32)
            want = want.reshape(800 // small, small, 1200 // small, small, 3).mean((1, 3)).round()
            jobs.append(
                (
                    f"JPEG at 1/{small} {sub} {prog}",
                    d,
                    want,
                    110 if small == 8 and prog and sub else 40,
                    2.0,
                    "small",
                    small,
                )
            )
for w, h in ((300, 300), (1000, 90), (57, 57), (1199, 799), (5000, 5000)):
    d = save(B, quality=92)
    k = min(1, w / 1200, h / 800)
    size = (max(1, round(1200 * k)), max(1, round(800 * k)))
    jobs.append(
        (
            f"JPEG fits into {w}x{h}",
            d,
            Image.open(io.BytesIO(d)).convert("RGB").resize(size, Image.BOX),
            40,
            1.8,
            "fit",
            w,
            h,
        )
    )
    d = save(B, "PNG")
    jobs.append((f"PNG fits into {w}x{h}", d, B.resize(size, Image.BOX), 40, 1.2, "fit", w, h))
alpha = A.convert("RGBA")
alpha.putalpha(A.convert("L").filter(ImageFilter.GaussianBlur(9)))
grey = Image.merge("LA", (A.convert("L"), alpha.getchannel("A")))
pal = A.quantize(200)
for name, im in (
    ("RGB", A),
    ("RGBA", alpha),
    ("L", A.convert("L")),
    ("LA", grey),
    ("P", pal),
    ("P 16", A.quantize(16)),
    ("P 4", A.quantize(4)),
    ("1", A.convert("1")),
    ("I;16", Image.fromarray(np.asarray(A.convert("L")).astype(np.uint16) * 257)),
):
    kw = {"bits": {"P 16": 4, "P 4": 2}[name]} if name in ("P 16", "P 4") else {}
    for lvl in (0, 1, 9):
        d = save(im, "PNG", compress_level=lvl, **kw)
        want = Image.open(io.BytesIO(d))
        want = Image.fromarray((np.asarray(want) >> 8).astype(np.uint8)) if name == "I;16" else want
        jobs.append((f"PNG {name} {lvl}", d, want.convert("RGBA" if "A" in name else "RGB"), 1, 0.5, "whole"))
d = save(pal, "PNG", transparency=bytes(range(200)))
jobs.append(("PNG palette, partly transparent", d, Image.open(io.BytesIO(d)).convert("RGBA"), 1, 0.5, "whole"))
d = save(A, "PNG", transparency=A.getpixel((5, 5)))
jobs.append(("PNG, one colour transparent", d, Image.open(io.BytesIO(d)).convert("RGBA"), 1, 0.5, "whole"))

ok = subprocess.run(["make", "-s", "-j4", "build/host/pixels"], cwd=ROOT)
if ok.returncode:
    sys.exit(1)
with ThreadPoolExecutor(6) as pool:
    good = sum(1 for r in pool.map(lambda j: check(*j), jobs) if r)
    # damaged files: no crash, no reading outside of the memory
    rnd = random.Random(1)
    broken = []
    for d in (save(A, quality=80), save(A, quality=80, progressive=True), save(alpha, "PNG"), save(pal, "PNG")):
        for i in range(30):
            b = bytearray(d)
            if i % 3 == 0:
                b = b[: rnd.randrange(len(b))]
            for _ in range(rnd.randrange(1, 12)):
                if b:
                    b[rnd.randrange(len(b) if i % 2 else min(len(b), 700))] = rnd.randrange(256)
            broken.append((f"damaged file {i}", bytes(b), None, 0, 0, *(("whole",) if i % 4 else ("fit", 60, 60))))
    good += sum(1 for r in pool.map(lambda j: check(*j), broken) if r)
for b in bad[:30]:
    print("FAIL", b)
print(f"{good} of {good + len(bad)} pictures read correctly")
sys.exit(bool(bad))
