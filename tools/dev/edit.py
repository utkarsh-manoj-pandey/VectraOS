#!/usr/bin/env python3
"""Replaces exact pieces of source files: edit.py FILE < pairs, where a pair is  <<<<  old  ====  new  >>>>  on lines of their own."""

import re, sys

p = sys.argv[1]
s = open(p).read()
bad = 0
for old, new in re.findall(r"^<<<<\n(.*?)\n?^====\n(.*?)\n?^>>>>$", sys.stdin.read(), re.S | re.M):
    n = s.count(old)
    if n != 1:
        print(f"{p}: found {n} times: {old[:110]!r}")
        bad = 1
        continue
    s = s.replace(old, new)
open(p, "w").write(s)
sys.exit(bad)
