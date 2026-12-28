#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Touchpads behind an I2C controller, in a virtual machine whose firmware describes them the way laptops do (pad.asl). The
hardware is fake_pci.py. The whole way is tested: firmware code, service, controller, pins, HID and events.

usage: touchpads.py [WORD…]"""

import concurrent.futures as cf, json, os, pathlib, re, shlex, struct, subprocess, sys, tempfile, threading, time
from fake_hid import ELAN
from fake_pci import Bus, Function, Pad, Pins
from keyboards import pad_ev, touch

R = pathlib.Path(__file__).resolve().parent.parent
T = tempfile.TemporaryDirectory(prefix="vectra-pad")
GUEST = """
cat /dev/input/events > /tmp/ev &
sleep 0.5; echo "pad: go"; sleep 5; kill %1
od -A n -v -t x1 /tmp/ev | sed 's/^/ev /'; vacpi show
"""


class Both(Function):
    """the controllers in one region: Intel's at 0, AMD's at 0x1000"""

    def read(s, at, n):
        return s.bus.read(at & 0xFFF) if at >> 12 == s.half else 0

    def write(s, at, n, v):
        if at >> 12 == s.half:
            s.bus.write(at & 0xFFF, v)


class PinFunction(Function):
    def read(s, at, n):
        return s.pins.read(at) if s.pins else 0

    def write(s, at, n, v):
        if s.pins:
            s.pins.write(at, v)


def run(name, kind, pad, *, dead=False, reg=None, says=()):
    a, b = f"{T.name}/{name}a", f"{T.name}/{name}b"
    f, g = Both(a, 0x8086, 0x9D60, 0x118000, 0x4000), PinFunction(b, 0x1022, 0x790B, 0x0C0500, 0x4000)
    f.cfg[0x40], f.cfg[0x41], f.half, g.pins = kind, pad.reg if reg is None else reg, kind != 1, None
    f.bus = Bus(pad, (lambda on: None) if kind == 1 or dead else f.irq)
    if kind == 2:
        g.pins = Pins(pad, (lambda on: None) if dead else g.irq)
        pad.changed = g.pins.update
    elif kind == 3:
        pad.changed = lambda: None if dead else g.irq(bool(pad.queue))

    def power():  # the firmware's code sets this bit
        while not f.cfg[0x42]:
            time.sleep(0.005)
        pad.power = True

    threading.Thread(target=power, daemon=True).start()
    # only what the finger tells is compared; the guest is ready when it says so
    log = pathlib.Path(f"{T.name}/{name}.log")
    dev = lambda p, at: [
        "--qemu=-device",
        "--qemu=" + json.dumps(dict(driver="vfio-user-pci", socket=dict(type="unix", path=p), addr=at)),
    ]
    vm = [f"--qemu=-acpitable", f"--qemu=file={R}/tests/pad.aml", *dev(a, "10.0"), *dev(b, "12.0")]
    p = subprocess.Popen(
        [sys.executable, R / "tools/guest.py", "--root", "--time", "40", "--log", log, "--vm", shlex.join(vm), "-"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    p.stdin.write(GUEST)
    p.stdin.close()
    for _ in range(400):
        if (log.exists() and "pad: go" in log.read_text(errors="replace")) or p.poll() is not None:
            break
        time.sleep(0.05)
    for _ in range(80):  # and the pad when it has been told to report fingers
        if any(x[:2] == ("set", 0x35) for x in pad.log):
            break
        time.sleep(0.05)
    time.sleep(0.3)
    path = [(0, 100 + i * 40, 200 + i * 10, 1) for i in range(60)]
    play = [touch(x) for x in path]
    play += [touch((0, 2460, 790, 1), (1, 3000, 1700, 1)), touch((0, 2460, 790, 0), (1, 3000, 1700, 1))]
    play += [touch((1, 3000, 1700, 1), button=1), touch((1, 3000, 1700, 0))]
    late = []
    for reports in play:
        for _, r in reports:
            pad.report(r)
        t = time.monotonic()
        while pad.queue and time.monotonic() - t < 0.5:
            time.sleep(0.0005)
        late.append(time.monotonic() - t)
        time.sleep(max(0.007 - (time.monotonic() - t), 0))
    out = p.stdout.read()
    p.wait()
    t = log.read_text(errors="replace").replace("\r", "")
    if os.environ.get("KEEP"):
        pathlib.Path(os.environ["KEEP"], name + ".log").write_text(t + "\n----\n" + out + f"\n{pad.log}\n{late}")
    ev = [struct.unpack("<QHHi", bytes.fromhex(x)) for x in re.findall(r"^ev ((?: ?[0-9a-f]{2}){16})", out, re.M)]
    got = [e[1:] for e in ev]
    want = (
        sum((pad_ev(x) for x in path), []) + pad_ev((0, 2460, 790, 1), (1, 3000, 1700, 1)) + pad_ev((1, 3000, 1700, 1))
    )
    want += pad_ev((1, 3000, 1700, 1), button=1) + pad_ev()
    line = re.search(r"i2c: \S+ \(.*", t)
    late.sort()
    wrong = []
    if got != want:
        k = next((i for i, (x, y) in enumerate(zip(got, want)) if x != y), min(len(got), len(want)))
        wrong += [
            f"{len(got)} events, {len(want)} expected; from {k} on: {got[k : k + 4]} instead of {want[k : k + 4]}"
        ]
    if {("set", 0x33, b"\3\3\0"), ("set", 0x35, b"\5\3\0")} - set(pad.log):
        wrong += [f"not switched to fingers: {pad.log}"]
    wrong += [f"not said: {w}" for w in says if w not in t]
    wrong += [l for l in (t + out).splitlines() if re.search("PANIC|fake_pci|error|Traceback|does not answer", l)]
    text = f"{name:9} {'WRONG' if wrong else 'ok   '} | {line[0] if line else 'nothing found'}"
    text += f" | report read after {late[len(late) // 2] * 1000:.1f} ms, at worst {late[-1] * 1000:.0f} ms, {f.bus.transfers} transfers"
    return text + "".join("\n   " + w for w in wrong), not wrong


jobs = {
    "intel": lambda: run("intel", 1, Pad(ELAN, 0x20, 0x15), says=["asked for news"]),
    "amd": lambda: run("amd", 2, Pad(ELAN, 1, 0x2C), says=["pin"]),
    "interrupt": lambda: run("interrupt", 3, Pad(ELAN, 0x20, 0x2C), says=["interrupt"]),
    # no interrupt of the pins or of the controller ever arrives
    "dead": lambda: run("dead", 2, Pad(ELAN, 1, 0x2C), dead=True),
    "deaf": lambda: run("deaf", 3, Pad(ELAN, 1, 0x2C), dead=True, says=["interrupts do not arrive"]),
    # asleep at first, never answers a reset, wrong place of the description, 0xFFFF for "nothing"
    "odd": lambda: run("odd", 1, Pad(ELAN, 0x20, 0x15, silent=True, sleepy=2, empty=b"\xff\xff"), reg=0x30),
}
if __name__ == "__main__":
    want, ok = sys.argv[1:], True
    with cf.ThreadPoolExecutor(3) as ex:
        for f in cf.as_completed([ex.submit(j) for n, j in jobs.items() if not want or n in want]):
            text, good = f.result()
            print(text, flush=True)
            ok &= good
    sys.exit(not ok)
