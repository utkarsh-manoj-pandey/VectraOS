#!/usr/bin/env python3
# Time and memory of a command: rss.py COMMAND [ARGS…]
import os, resource, subprocess, sys, time

t = time.time()
r = subprocess.run(sys.argv[1:]).returncode
t = time.time() - t
u = resource.getrusage(resource.RUSAGE_CHILDREN)
print(
    f"[{t:.3f} s, user {u.ru_utime:.3f}, system {u.ru_stime:.3f}, {u.ru_maxrss / 1024:.1f} MB, exit {r}]",
    file=sys.stderr,
)
