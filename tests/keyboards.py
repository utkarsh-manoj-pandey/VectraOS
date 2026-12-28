#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""USB keyboards, mice and touchpads with the oddities of real products (see fake_hid.py), in virtual machines.

usage: keyboards.py [WORD…]"""

import concurrent.futures as cf, os, pathlib, re, struct, subprocess, sys, tempfile, time
from fake_hid import BOOT, ELAN, MOUSE, NKRO, PRIMAX, Device

R = pathlib.Path(__file__).resolve().parent.parent
T = tempfile.TemporaryDirectory(prefix="vectra-kbd")
KEY = lambda c: [(1, c, 1), (1, c, 0)]


def run(name, dev, play, expect, *opts, check=None):
    """play: reports as (interface, bytes); expect: the events that have to arrive"""
    iso, log = f"{T.name}/{name}.iso", pathlib.Path(f"{T.name}/{name}.log")
    subprocess.run(
        [sys.executable, R / "tools/mkiso.py", "-o", iso, "--system", R / "build/ktest.img"]
        + ["--cmdline", "verbose panic=exit input=5", "--kernel", os.environ.get("KERNEL", R / "build/vectra.elf")],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    redir = ["--qemu=-chardev", f"--qemu=socket,id=r,path={T.name}/{name}.sock"]
    p = subprocess.Popen(
        [sys.executable, R / "tools/vm.py", "--iso", iso, "--serial", log, "--device", "qemu-xhci,id=x", *redir]
        + [*(opts or ["--qemu=-device", "--qemu=usb-redir,chardev=r,bus=x.0"]), "--", "wait ktest: \\d+ passed 60"],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    for _ in range(400):
        if (log.exists() and "ktest: input ready" in log.read_text(errors="replace")) or p.poll() is not None:
            break
        time.sleep(0.1)
    for i, b in play:
        dev.report(i, b)
        time.sleep(0.03)
    out = p.communicate()[0]
    t = log.read_text(errors="replace").replace("\r", "")
    if os.environ.get("KEEP"):
        pathlib.Path(os.environ["KEEP"], name + ".log").write_text(
            t + "\n----\n" + out + "\n" + "\n".join(map(str, dev.log))
        )
    got = [tuple(map(int, x)) for x in re.findall(r"^ev (\d+) (\d+) (-?\d+)$", t, re.M)]
    bad = [l for l in t.splitlines() if re.search("PANIC|does not respond|too many errors", l)]
    more = check(dev) if check else ""
    ok = got == expect and not bad and not more
    line = re.search(r"usb: .*interface.*", t)
    text = f"{name:9} {'ok' if ok else 'WRONG'} | {line[0] if line else 'nothing found'}"
    if not ok:
        text += f"\n   got      {got}\n   expected {expect}\n   {more}" + "".join("\n   " + b for b in bad)
    return text, ok


def dev(name, *a, **k):
    return Device(f"{T.name}/{name}.sock", name, *a, **k)


def lights(d):
    """the lights were set at the start, over the right interface"""
    return "" if any(x[:2] == (0x21, 9) for x in d.log) else "no report for the lights"


kb = lambda *k, mod=0: bytes([mod, 0] + list(k) + [0] * (6 - len(k)))
A = [(0, kb(4)), (0, kb()), (0, kb(5, 6, mod=2)), (0, kb())]
A_EV = KEY(30) + [(1, 42, 1), (1, 46, 1), (1, 48, 1), (1, 42, 0), (1, 46, 0), (1, 48, 0)]
bits = lambda *k: bytes(sum(1 << (u % 8) for u in k if u // 8 == i) for i in range(15))


def ordered(ev):  # within one report, keys come in the order of their codes
    return ev


def touch(*fingers, button=0):
    """one report for each finger, as this touchpad sends them; the first says how many there are"""
    return [
        (0, struct.pack("<BBHHHBBH", 4, 1 | tip << 1 | n << 4, x, y, 7, 0 if k else len(fingers), button, 0))
        for k, (n, x, y, tip) in enumerate(fingers)
    ]


def pad_ev(*fingers, button=0):
    at = lambda x, y: (x * 65535 // 3520) | (y * 65535 // 1784) << 16
    s32 = lambda v: v - (1 << 32) if v >> 31 else v
    on = [f for f in fingers if f[3]]
    return [(4, n, s32(at(x, y))) for n, x, y, _ in on] + [(5, len(on) << 8 | button, 1117 | 566 << 16)]


def pad_mode(d):
    want = {(0x21, 9, 0x303, bytes([3, 3, 0])), (0x21, 9, 0x305, bytes([5, 3, 0]))}
    have = {(x[0], x[1], x[2], x[5]) for x in d.log}
    return "" if want <= have else f"not switched to fingers: {want - have}"


jobs = {
    "primax": lambda: run("primax", dev("primax", [(1, 1, PRIMAX)], speed=0), A, A_EV, check=lights),
    "simple": lambda: run("simple", dev("simple", [(1, 1, BOOT)], speed=0), A, A_EV, check=lights),
    # a receiver for a keyboard and a mouse that refuses to be told about lights, idle time and protocols
    "receiver": lambda: run(
        "receiver",
        dev("receiver", [(1, 1, BOOT), (1, 2, MOUSE)], stalls=[(0x21, 9, None), (0x21, 10, None), (0x21, 11, None)]),
        A
        + [
            (1, bytes([1, 1, 5, 0, 251, 255, 1, 0])),
            (1, bytes([1, 0, 0, 0, 0, 0, 0, 0])),
            (1, b"\2\xe9\0"),
            (1, b"\2\0\0"),
        ],
        A_EV + [(2, 0, 5), (2, 1, -5), (2, 8, 1), (1, 0x110, 1), (1, 0x110, 0)] + KEY(115),
    ),
    # all keys arrive over the second interface
    "nkro": lambda: run(
        "nkro",
        dev("nkro", [(1, 1, BOOT), (0, 0, NKRO)], stalls=[(0x21, 9, None)]),
        [(1, b"\4\0" + bits(4, 5, 6, 7, 8, 9, 10)), (1, b"\4\0" + bits(10)), (1, b"\4\0" + bits())],
        [(1, c, 1) for c in (18, 30, 32, 33, 34, 46, 48)]
        + [(1, c, 0) for c in (18, 30, 32, 33, 46, 48)]
        + [(1, 34, 0)],
    ),
    # its description cannot be read: the simple protocol has to do
    "mute": lambda: run("mute", dev("mute", [(1, 1, BOOT)], stalls=[(0x81, 6, 0x22)]), A, A_EV, check=lights),
    "nonsense": lambda: run("nonsense", dev("nonsense", [(1, 1, b"\5\1\x09\6\xa1\1\xc0")], speed=0), A, A_EV),
    "touchpad": lambda: run(
        "touchpad",
        dev("touchpad", [(0, 0, ELAN)]),
        touch((0, 100, 200, 1))
        + touch((0, 110, 200, 1), (1, 3000, 1700, 1))
        + touch((0, 110, 200, 0), (1, 3000, 1700, 1))
        + touch((1, 3000, 1700, 1), button=1)
        + touch((1, 3000, 1700, 0)),
        pad_ev((0, 100, 200, 1))
        + pad_ev((0, 110, 200, 1), (1, 3000, 1700, 1))
        + pad_ev((1, 3000, 1700, 1))
        + pad_ev((1, 3000, 1700, 1), button=1)
        + pad_ev(),
        check=pad_mode,
    ),
    "hub": lambda: run(
        "hub",
        dev("hub", [(1, 1, PRIMAX)]),
        A,
        A_EV,
        *["--device", "usb-hub,bus=x.0,port=1", "--qemu=-device", "--qemu=usb-redir,chardev=r,bus=x.0,port=1.2"],
    ),
}
if __name__ == "__main__":
    want, ok = sys.argv[1:], True
    with cf.ThreadPoolExecutor(3) as ex:
        for f in cf.as_completed([ex.submit(j) for n, j in jobs.items() if not want or n in want]):
            text, good = f.result()
            print(text, flush=True)
            ok &= good
    sys.exit(not ok)
