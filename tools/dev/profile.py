#!/usr/bin/env python3
"""Where the kernel spends its time: samples the instruction pointer of all processors of a running machine through its QMP socket.

profile.py SOCKET [SECONDS] [ELF]   (tools/vm.py --qemu=-qmp --qemu=unix:SOCKET,server=on,wait=off …)
"""

import bisect
import collections
import json
import pathlib
import re
import socket
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
elf = sys.argv[3] if len(sys.argv) > 3 else ROOT / "build/vectra.elf.debug"
syms, every = [], []
for line in subprocess.run(["nm", "-n", elf], capture_output=True, text=True, check=True).stdout.splitlines():
    a, kind, name = line.split()
    every.append((int(a, 16), name))
    if kind in "tTwW":
        syms.append((int(a, 16), name))
at = [a for a, _ in syms]
idt = next(a for a, name in every if name == "idt")
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile("rw")
f.readline()


def ask(name, **args):
    f.write(json.dumps({"execute": name, "arguments": args}) + "\n")
    f.flush()
    while True:
        r = json.loads(f.readline())
        if "event" not in r:
            return r.get("return")


ask("qmp_capabilities")
hits, end, n = collections.Counter(), time.time() + float(sys.argv[2] if len(sys.argv) > 2 else 10), 0
while time.time() < end:
    n += 1
    text = ask("human-monitor-command", **{"command-line": "info registers -a"})
    slide = int(re.search(r"IDT= *([0-9a-f]+)", text)[1], 16) - idt  # the kernel starts at a random address
    for m in re.finditer(r"RIP=([0-9a-f]+) .*?HLT=(\d)", text, re.S):
        a = int(m[1], 16)
        if a < 1 << 63:
            hits["(program)"] += 1
        elif (a := a - slide) < at[0]:
            hits["(before the start)"] += 1
        else:
            hits[syms[bisect.bisect_right(at, a) - 1][1]] += 1
    time.sleep(0.01)
for name, k in hits.most_common(25):
    print(f"{100 * k / sum(hits.values()):5.1f} % {name}")
