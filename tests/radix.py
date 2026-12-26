#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares the page tree of the kernel with a plain table, on random changes: radix.py [SEED [RUNS]]."""

import pathlib, subprocess, sys

R = pathlib.Path(__file__).resolve().parent.parent
exe = R / "build/host/radix_host"
exe.parent.mkdir(parents=True, exist_ok=True)
flags = [
    "-O1",
    "-g",
    "-w",
    "-fsanitize=address,undefined",
    "-fno-sanitize-recover=undefined",
    "-I",
    R / "kernel/include",
]
subprocess.run(["gcc", *flags, "-o", exe, R / "tests/radix_host.c"], check=True)
first, runs = (int(x) for x in (sys.argv[1:] + ["1", "8"][len(sys.argv) - 1 :])[:2])
bad = 0
for seed in range(first, first + runs):
    p = subprocess.run([exe, str(seed)], capture_output=True, text=True)
    if p.returncode:
        bad += 1
        print(f"seed {seed}: {p.stdout}{p.stderr[-2000:]}")
print(f"radix: {runs - bad} of {runs} runs are right")
sys.exit(bad > 0)
