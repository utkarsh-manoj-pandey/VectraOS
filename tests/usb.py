#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""USB tests: storage, keyboards, pointers, hubs, network adapters and pulling devices out while they are in use."""

import concurrent.futures as cf, os, pathlib, re, subprocess, sys, tempfile

sys.argv, want = sys.argv[:1] + ["none"], sys.argv[1:]  # tests/net.py provides the transfer server
import importlib.util

R = pathlib.Path(__file__).resolve().parent.parent
sp = importlib.util.spec_from_file_location("net", R / "tests/net.py")
net = importlib.util.module_from_spec(sp)
try:
    sp.loader.exec_module(net)
except SystemExit:
    pass
T = tempfile.TemporaryDirectory(prefix="vectra-usb")


def vm(name, cmdline, script, *opts, disk=None):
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
            "verbose panic=exit " + cmdline,
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    r = subprocess.run(
        [sys.executable, R / "tools/vm.py", "--iso", iso, "--serial", log, *opts, "--", script],
        capture_output=True,
        text=True,
    )
    t = pathlib.Path(log).read_text(errors="replace").replace("\r", "")
    if os.environ.get("KEEP"):
        pathlib.Path(os.environ["KEEP"], name + ".log").write_text(t + "\n----\n" + r.stdout)
    return t


def img(name):
    p = f"{T.name}/{name}.img"
    pathlib.Path(p).touch()
    os.truncate(p, 512 << 20)
    subprocess.run([R / "build/host/vecfs", "mkfs", "-L", name, p], check=True, stdout=subprocess.DEVNULL)
    return p


def verdict(name, t, extra="", ok=True):
    m = re.search(r"ktest: (\d+ passed, (\d+) failed)", t)
    bad = [
        l for l in t.splitlines() if re.search("FAIL|PANIC|timed out|I/O error|stopped answering|does not respond", l)
    ]
    return f"{name:10} {m[1] if m else 'no result'} {extra}" + "".join("\n   " + b for b in bad[:8]), bool(m) and m[
        2
    ] == "0" and ok


def disk(name, cmdline, *opts):
    p = img(name)
    t = vm(
        name,
        "testdisk=/dev/sda " + cmdline,
        "wait ktest: \\d+ passed 80; sleep 0.3",
        *[o.replace("IMG", p) for o in opts],
    )
    c = subprocess.run([R / "build/host/vecfs", "check", "-q", p], capture_output=True, text=True)
    s = re.search(r"64 MiB: (.*)", t)
    return verdict(
        name, t, f"| {s[1] if s else '-'} | {(c.stdout + c.stderr).strip().splitlines()[-1]}", c.returncode == 0
    )


def nic(name, cmdline, *opts):
    t = vm(
        name,
        f"nettest={net.port} " + cmdline,
        "wait ktest: \\d+ passed 110; sleep 0.2",
        "--device",
        "qemu-xhci",
        "--qemu=-netdev",
        "--qemu=user,id=u0",
        "--qemu=-device",
        "--qemu=usb-net,netdev=u0",
        *opts,
    )
    g = lambda rx: (re.search(rx, t) or [None, "-"])[1]
    return verdict(
        name,
        t,
        f"| {g(r'net: (usb0.*)')} | address {g(r'address after (.*)')}, down {g(r'download: (.*)')}, up {g(r'upload: (.*)')}",
    )


KEYS = "a z 1 0 ret esc backspace tab spc f1 f12 left right up down home end pgup pgdn insert delete shift ctrl alt meta_l caps_lock minus slash kp_5 kp_enter 102nd".split()
CODES = [
    30,
    44,
    2,
    11,
    28,
    1,
    14,
    15,
    57,
    59,
    88,
    105,
    106,
    103,
    108,
    102,
    107,
    104,
    109,
    110,
    111,
    42,
    29,
    56,
    125,
    58,
    12,
    53,
    76,
    96,
    86,
]


def inp(name, *dev):
    k = [x for x in KEYS if x != "102nd"]
    codes = CODES[:-1]
    tablet = any("tablet" in d for d in dev)
    s = (
        "wait input ready; "
        + "; ".join("key " + x for x in k)
        + "; key ctrl+shift+a; "
        + ("move 0 0; move 640 400; move 1279 799" if tablet else "move 100 50; move 400 300")
        + "; click left; click right; click middle; scroll -2; scroll 3; wait ktest: \\d+ passed 30; sleep 0.1"
    )
    t = vm(name, "input=12", s, *sum((["--device", d] for d in dev), []))
    ev = [tuple(map(int, x)) for x in re.findall(r"^ev (\d+) (\d+) (-?\d+)$", t, re.M)]
    exp = (
        [(1, c, v) for c in codes for v in (1, 0)]
        + [(1, 29, 1), (1, 42, 1), (1, 30, 1), (1, 30, 0), (1, 42, 0), (1, 29, 0)]
        + [(1, b, v) for b in (0x110, 0x111, 0x112) for v in (1, 0)]
    )
    got = [e for e in ev if e[0] == 1]
    wheel = sum(e[2] for e in ev if e[:2] == (2, 8))
    if tablet:
        pos = [e[2] for e in ev if e[0] == 3 and e[1] == 0]
        okp = pos[:1] == [0] or 0 in pos
        okp = okp and max(pos, default=0) >= 65500 and any(abs(p - 32793) < 60 for p in pos)
    else:
        x = sum(e[2] for e in ev if e[:2] == (2, 0))
        okp = x == -30 * 120 + 400
    return verdict(
        name,
        t,
        f"| keys {'match' if got == exp else 'DIFFER'}, pointer {'exact' if okp else 'WRONG'}, wheel {wheel}",
        got == exp and okp and wheel == -1,
    )


def hot(name):
    p = img(name)
    add = "hmp device_add usb-storage,id=stick,bus=x.0,drive=u0"
    t = vm(
        name,
        "hotplug",
        "wait ktest: writing; sleep 1.0; hmp device_del stick; wait ktest: unplugged; sleep 0.3; hmp drive_add 0 if=none,id=u1,format=raw,cache=unsafe,file=%s; hmp device_add usb-storage,id=stick2,bus=x.0,drive=u1; wait ktest: \\d+ passed 40; sleep 0.2"
        % p,
        "--device",
        "qemu-xhci,id=x",
        "--qemu=-drive",
        f"--qemu=if=none,id=u0,format=raw,cache=unsafe,file={p}",
        "--qemu=-device",
        "--qemu=usb-storage,id=stick,bus=x.0,drive=u0",
    )
    c = subprocess.run([R / "build/host/vecfs", "check", "-q", p], capture_output=True, text=True)
    return verdict(
        name,
        t,
        "| " + "; ".join(re.findall(r"^  (\d+ .*)$", t, re.M)) + " | " + (c.stdout + c.stderr).strip().splitlines()[-1],
        c.returncode == 0,
    )


H = [
    "--qemu=-drive",
    "--qemu=if=none,id=u0,format=raw,cache=unsafe,file=IMG",
    "--device",
    "qemu-xhci,id=x",
    "--device",
    "usb-hub,bus=x.0,port=1",
    "--qemu=-device",
    "--qemu=usb-storage,bus=x.0,port=1.2,drive=u0",
]
jobs = {
    "disk": lambda: disk("disk", "", "--disk", "IMG,usb"),
    "nomsi": lambda: disk("nomsi", "nomsi", "--disk", "IMG,usb", "--smp", "4"),
    "hub": lambda: disk("hub", "", *H),
    "nec": lambda: disk(
        "nec",
        "",
        "--qemu=-drive",
        "--qemu=if=none,id=u0,format=raw,cache=unsafe,file=IMG",
        "--device",
        "nec-usb-xhci,id=x",
        "--qemu=-device",
        "--qemu=usb-storage,bus=x.0,drive=u0",
        "--smp",
        "1",
    ),
    "ecm": lambda: nic("ecm", ""),
    "rndis": lambda: nic("rndis", "rndis"),
    "keys": lambda: inp("keys", "qemu-xhci", "usb-kbd", "usb-tablet"),
    "keys-hub": lambda: inp(
        "keys-hub",
        "qemu-xhci,id=x",
        "usb-hub,bus=x.0,port=1",
        "usb-hub,bus=x.0,port=1.1",
        "usb-kbd,bus=x.0,port=1.1.1",
        "usb-mouse,bus=x.0,port=1.1.2",
    ),
    "unplug": lambda: hot("unplug"),
}
ok = True
with cf.ThreadPoolExecutor(5) as ex:
    for f in cf.as_completed([ex.submit(j) for n, j in jobs.items() if not want or n in want]):
        o, good = f.result()
        print(o, flush=True)
        ok &= good
sys.exit(not ok)
