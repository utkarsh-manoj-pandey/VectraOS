#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts pictures side by side: sheet.py OUT.png COLUMNS PERCENT FILES...   (needs Pillow; only for looking at results)"""

import sys
from PIL import Image

out, cols, pc, files = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4:]
ims = [Image.open(f).convert("RGB") for f in files]
ims = [i.resize((i.width * pc // 100, i.height * pc // 100), Image.LANCZOS) for i in ims] if pc != 100 else ims
w, h = max(i.width for i in ims), max(i.height for i in ims)
s = Image.new("RGB", (cols * (w + 6) - 6, -(-len(ims) // cols) * (h + 6) - 6), (128, 128, 128))
for n, i in enumerate(ims):
    s.paste(i, (n % cols * (w + 6), n // cols * (h + 6)))
s.save(out)
