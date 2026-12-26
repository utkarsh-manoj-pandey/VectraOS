#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Network tests: one VM per network card, talking to a small transfer server on this machine, with and without packet loss."""

import concurrent.futures as cf, os, pathlib, re, socket, struct, subprocess, sys, tempfile, threading

R = pathlib.Path(__file__).resolve().parent.parent


def fnv(b, h):
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


C = R / "build/host/fnv.so"  # hashing tens of MiB in pure Python would dominate the test
subprocess.run(
    ["gcc", "-O2", "-shared", "-fPIC", "-x", "c", "-", "-o", C],
    input=b"unsigned f(const unsigned char*p,unsigned long n,unsigned h){while(n--)h=(h^*p++)*16777619u;return h;}",
    check=True,
)
import ctypes

lib = ctypes.CDLL(str(C))
lib.f.argtypes = [ctypes.c_char_p, ctypes.c_ulong, ctypes.c_uint]
lib.f.restype = ctypes.c_uint
DATA = os.urandom(32 << 20)
DH = lib.f(DATA, len(DATA), 2166136261)


def serve(c):
    try:
        m = c.recv(1)
        if m == b"D":
            c.sendall(struct.pack("<I", len(DATA)) + DATA + struct.pack("<I", DH))
        elif m == b"U":
            n = struct.unpack("<I", c.recv(4, socket.MSG_WAITALL))[0]
            h = 2166136261
            while n:
                b = c.recv(min(n, 1 << 20))
                h = lib.f(b, len(b), h)
                n -= len(b) or sys.exit()
            c.sendall(struct.pack("<I", h))
    except OSError:
        pass
    finally:
        c.close()


s = socket.create_server(("127.0.0.1", 0), backlog=64)
port = s.getsockname()[1]


def loop():
    while True:
        try:
            c, _ = s.accept()
        except OSError:
            return
        threading.Thread(target=serve, args=(c,), daemon=True).start()


threading.Thread(target=loop, daemon=True).start()
T = tempfile.TemporaryDirectory(prefix="vectra-net")


def one(name, card, extra="", *opts):
    iso, log = f"{T.name}/{name}.iso", f"{T.name}/{name}.log"
    subprocess.run(
        [
            sys.executable,
            R / "tools/mkiso.py",
            "-o",
            iso,
            "--system",
            R / "build/ktest.img",
            "--cmdline",
            f"verbose panic=exit nettest={port} {extra}",
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    r = subprocess.run(
        [
            sys.executable,
            R / "tools/vm.py",
            "--iso",
            iso,
            "--net",
            card,
            "--serial",
            log,
            *opts,
            "--",
            "wait ktest: \\d+ passed 100; sleep 0.2",
        ],
        capture_output=True,
        text=True,
    )
    t = pathlib.Path(log).read_text(errors="replace").replace("\r", "")
    if os.environ.get("KEEP"):
        pathlib.Path(os.environ["KEEP"], name + ".log").write_text(t)
    g = lambda rx: (re.search(rx, t) or [None, "-"])[1]
    out = f"{name:12} {g(r'ktest: (.*passed.*)')} | address {g(r'address after (.*)')}, ping {g(r'ping (.*)')}, down {g(r'download: (.*)')}, up {g(r'upload: (.*)')}, loopback {g(r'loopback: (.*)')}, DNS {g(r'DNS lookup: (.*)')}"
    bad = [l for l in t.splitlines() if "FAIL" in l or "PANIC" in l or "backtrace" in l]
    return out + "".join("\n   " + b for b in bad[:6]), not bad and " 0 failed" in out


jobs = [
    ("virtio", "virtio-net-pci"),
    ("e1000", "e1000"),
    ("e1000e", "e1000e", "", "--machine", "q35"),
    ("rtl8139", "rtl8139"),
    ("nomsi", "virtio-net-pci", "nomsi", "--smp", "4"),
    ("loss-1-in-50", "virtio-net-pci", "netloss=50"),
]
if len(sys.argv) > 1:
    jobs = [j for j in jobs if j[0] in sys.argv[1:]]
ok = True
with cf.ThreadPoolExecutor(6) as ex:
    for f in cf.as_completed([ex.submit(one, *j) for j in jobs]):
        o, good = f.result()
        print(o, flush=True)
        ok &= good
sys.exit(not ok)
