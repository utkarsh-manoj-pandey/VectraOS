#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prints names and versions of the light programming languages, which the Languages app shows: from the locked sources, and from our own programs."""

import json, pathlib, re

ROOT = pathlib.Path(__file__).resolve().parent.parent
lock = json.loads((ROOT / "tools/sources.lock").read_text())
for tool, source in (("micropython", "micropython"), ("lua", "lua"), ("qjs", "quickjs")):
    print(tool, re.search(r"[-/v](\d+\.\d+(?:\.\d+)?)\.tar", lock[source]["url"])[1])
print("tcc", (ROOT / "third_party/tinycc/VERSION").read_text().strip())
own = re.search(r'#define VERSION "([^"]+)"', (ROOT / "user/micro/main.c").read_text())[1]
for name in ("microjava", "microcpp", "microrust"):
    print(name, own)
