#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Slides next to LibreOffice: decks.py OUT.png PDFDIR FILES.pptx...   (left: the PDF that LibreOffice made, right: Slides; needs pdftoppm and Pillow)
A row is one file; at most MAX slides of each. Prints how far the pictures are apart (0 to 255)."""

import os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageChops, ImageStat

MAX, W = int(os.environ.get("MAX", 3)), int(os.environ.get("W", 300))
out, pdfs, files = sys.argv[1], sys.argv[2], sys.argv[3:]


def one(f):
    n = os.path.splitext(os.path.basename(f))[0]
    with tempfile.TemporaryDirectory() as t:
        subprocess.run(
            [
                "pdftoppm",
                "-l",
                str(MAX),
                "-scale-to-x",
                str(W),
                "-scale-to-y",
                "-1",
                "-png",
                f"{pdfs}/{n}.pdf",
                t + "/a",
            ],
            check=False,
            timeout=60,
        )
        a = [Image.open(t + "/" + p).convert("RGB") for p in sorted(os.listdir(t))]
        r = subprocess.run(
            ["build/dev/deck_host", "each", t + "/b", str(W), str(MAX), f], capture_output=True, text=True, timeout=60
        )
        b = [Image.open(t + "/" + p).convert("RGB") for p in sorted(os.listdir(t)) if p.startswith("b")]
        d = [ImageStat.Stat(ImageChops.difference(x, y.resize(x.size))).mean for x, y in zip(a, b)]
        return n, r.returncode, (r.stdout + r.stderr).strip()[:300], a, b, [sum(v) / 3 for v in d]


with ThreadPoolExecutor(3) as ex:
    rows = list(ex.map(one, files))
h = [max([i.size[1] for i in r[3] + r[4]] or [10]) + 6 for r in rows]
sheet = Image.new("RGB", (MAX * (2 * W + 12), sum(h)), (128, 128, 128))
y = 0
for r, k in zip(rows, h):
    print(r[0], "code", r[1], r[2], "slides", len(r[3]), len(r[4]), "apart", " ".join(f"{v:.1f}" for v in r[5]))
    for i in range(MAX):
        if i < len(r[3]):
            sheet.paste(r[3][i], (i * (2 * W + 12), y))
        if i < len(r[4]):
            sheet.paste(r[4][i], (i * (2 * W + 12) + W + 2, y))
    y += k
sheet.save(out)
