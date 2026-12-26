#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs VectraOS in QEMU without a window and drives it from a small script, for automated tests and screenshots.

usage: vm.py [options] [-- script commands separated by ';']
Script commands:  wait REGEX [SECONDS] | sleep S | key a+b+c | type TEXT | move X Y | click [left|right|middle] [X Y] |
                  drag X1 Y1 X2 Y2 | scroll N | shot FILE.png | send TEXT (serial line) | hmp COMMAND | poweroff
A semicolon that belongs to a command is written \\;
Exit status: 0 when every command worked and no panic was seen, 1 otherwise.
"""

import argparse, json, os, pathlib, re, shlex, signal, socket, subprocess, sys, tempfile, time
import host

ROOT = pathlib.Path(__file__).resolve().parent.parent
KEYS = {
    " ": "spc",
    "\n": "ret",
    "-": "minus",
    "=": "equal",
    "[": "bracket_left",
    "]": "bracket_right",
    ";": "semicolon",
    "'": "apostrophe",
    "`": "grave_accent",
    "\\": "backslash",
    ",": "comma",
    ".": "dot",
    "/": "slash",
    "\t": "tab",
}
NAMES = {
    "super": "meta_l",
    "enter": "ret",
    "space": "spc",
    "del": "delete",
    "ins": "insert",
    "print": "print",
    "escape": "esc",
    "=": "equal",
    "-": "minus",
    ",": "comma",
    ".": "dot",
    "/": "slash",
}
SHIFT = dict(zip('~!@#$%^&*()_+{}|:"<>?', "`1234567890-=[]\\;',./"))


class VM:
    def __init__(s, a):
        s.a = a
        s.w = a.width
        s.h = a.height
        s.dir = tempfile.TemporaryDirectory(prefix="vm")
        s.serial = pathlib.Path(a.serial or s.dir.name + "/serial.log")
        s.serial.write_bytes(b"")
        qmp = s.dir.name + "/qmp"
        s.sersock = s.dir.name + "/ser"
        os.mkfifo(s.sersock)
        s.ser = os.open(
            s.sersock, os.O_RDWR | os.O_NONBLOCK
        )  # a socket would repeat characters in the log when it fills up
        env = host.env()
        c = [
            *host.qemu(),
            "-m",
            str(a.mem),
            "-smp",
            str(a.smp),
            "-display",
            "none",
            "-no-reboot" if not a.reboot else "-no-fd-bootchk",
            "-chardev",
            f"file,id=ser,path={s.serial},input-path={s.sersock}",
            "-serial",
            "chardev:ser",
            "-qmp",
            f"unix:{qmp},server=on,wait=off",
            "-device",
            "isa-debug-exit,iobase=0xf4,iosize=4",
        ]
        c += ["-accel", "tcg"] if a.tcg else ["-accel", "kvm"]
        c += ["-cpu", a.cpu or ("max" if a.tcg else "host")]
        if a.machine:
            c += ["-machine", a.machine]
        c += {
            "none": ["-vga", "none"],
            "std": ["-vga", "std"],
            "vmware": ["-vga", "vmware"],
            "virtio": ["-vga", "virtio"],
        }[a.vga]
        if a.uefi:
            fw = host.firmware()
            mine = pathlib.Path(s.dir.name) / "ovmf.fd"
            mine.write_bytes(fw.read_bytes())
            c += ["-drive", f"if=pflash,format=raw,file={mine}"]
        if a.iso:
            if a.usb:
                c += [
                    "-device",
                    "qemu-xhci,id=bootusb",
                    "-drive",
                    f"if=none,id=iso,format=raw,readonly=on,file={a.iso}{a.aio}",
                    "-device",
                    "usb-storage,bus=bootusb.0,drive=iso,bootindex=0",
                ]
            else:
                c += ["-drive", f"if=none,id=cd,media=cdrom,readonly=on,file={a.iso}{a.aio}"] + (
                    ["-device", "ide-cd,drive=cd,bootindex=0"]
                )
        for i, d in enumerate(a.disk):
            path, _, kind = d.partition(",")
            kind, _, ro = kind.partition(",")
            ro = ro == "ro"
            kind = kind or "virtio"
            c += [
                "-drive",
                f"if=none,id=d{i},format=raw,"
                + ("readonly=on," if ro else "cache=unsafe,discard=unmap,")
                + f"file={path}",
            ]
            c += {
                "virtio": ["-device", f"virtio-blk-pci,drive=d{i}"],
                "nvme": ["-device", f"nvme,drive=d{i},serial=vx{i}"],
                "ide": ["-device", f"ide-hd,drive=d{i}"],
                "ahci": ["-device", f"ich9-ahci,id=ah{i}", "-device", f"ide-hd,drive=d{i},bus=ah{i}.0"],
                "usb": ["-device", f"qemu-xhci,id=x{i}", "-device", f"usb-storage,bus=x{i}.0,drive=d{i}"],
            }[kind]
        for n in a.net:
            c += [
                "-netdev",
                "user,id=n" + str(a.net.index(n)) + (f",{a.netopt}" if a.netopt else ""),
                "-device",
                f"{n},netdev=n{a.net.index(n)}",
            ]
        if not a.net:
            c += ["-nic", "none"]
        for d in a.device:
            c += ["-device", d]
        c += a.qemu
        if a.show:
            print(" ".join(shlex.quote(str(x)) for x in c))
        s.err = open(s.dir.name + "/err", "w+")
        s.p = subprocess.Popen([str(x) for x in c], env=env, stdout=s.err, stderr=s.err)
        for _ in range(200):
            if s.p.poll() is not None:
                s.err.seek(0)
                sys.exit("qemu failed: " + s.err.read())
            try:
                s.q = socket.socket(socket.AF_UNIX)
                s.q.connect(qmp)
                break
            except OSError:
                time.sleep(0.02)
        s.f = s.q.makefile("r")
        s.f.readline()
        s.cmd("qmp_capabilities")
        s.pos = 0
        s.tab = any("tablet" in d for d in a.device)

    def cmd(s, name, **args):
        try:
            s.q.sendall(json.dumps({"execute": name, "arguments": args}).encode() + b"\n")
        except OSError:
            return None
        while True:
            l = s.f.readline()
            if not l:
                return None
            r = json.loads(l)
            if "error" in r:
                raise RuntimeError(f"{name}: {r['error']['desc']}")
            if "return" in r:
                return r["return"]

    def log(s):
        return s.serial.read_bytes().decode("utf-8", "replace")

    def wait(s, rx, t):
        end = time.time() + t
        while True:
            l = s.log()
            m = re.search(rx, l[s.pos :])
            if m:
                s.pos += m.end()
                return True
            if "PANIC" in l and not s.a.allow_panic:
                time.sleep(0.3)
                return False
            if s.p.poll() is not None:
                l = s.log()
                m = re.search(rx, l[s.pos :])
                return bool(m)
            if time.time() > end:
                return False
            time.sleep(0.03)

    def keys(s, ks, hold=0.012):
        ev = lambda k, d: {"type": "key", "data": {"down": d, "key": {"type": "qcode", "data": k}}}
        s.cmd("input-send-event", events=[ev(k, True) for k in ks])
        time.sleep(hold)
        s.cmd("input-send-event", events=[ev(k, False) for k in reversed(ks)])
        time.sleep(hold)

    def type(s, text):
        for ch in text:
            sh = ch.isupper() or ch in SHIFT
            b = SHIFT.get(ch, ch.lower())
            k = KEYS.get(b, b)
            s.keys((["shift"] if sh else []) + [k])

    def move(s, x, y):
        if s.tab:
            s.cmd(
                "input-send-event",
                events=[
                    {"type": "abs", "data": {"axis": "x", "value": int(x * 32767 / (s.w - 1))}},
                    {"type": "abs", "data": {"axis": "y", "value": int(y * 32767 / (s.h - 1))}},
                ],
            )
        else:
            cx, cy = getattr(s, "cur", (0, 0))
            if not hasattr(s, "cur"):
                for _ in range(30):
                    s.rel(-120, -120)
            s.cur = (x, y)
            while (cx, cy) != (x, y):
                dx = max(-100, min(100, x - cx))
                dy = max(-100, min(100, y - cy))
                s.rel(dx, dy)
                cx += dx
                cy += dy
        time.sleep(0.03)

    def rel(s, dx, dy):
        s.cmd(
            "input-send-event",
            events=[
                {"type": "rel", "data": {"axis": "x", "value": dx}},
                {"type": "rel", "data": {"axis": "y", "value": dy}},
            ],
        )
        time.sleep(0.004)

    def button(s, b, down):
        s.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": b}}])
        time.sleep(0.03)

    def run(s, line):
        c, _, rest = line.strip().partition(" ")
        rest = rest.strip()
        if c == "wait":
            m = re.match(r"^(.*?)(?:\s+(\d+))?$", rest)
            ok = s.wait(m[1], float(m[2] or 30))
            if not ok:
                print(f"vm: gave up waiting for /{m[1]}/")
                return False
        elif c == "sleep":
            time.sleep(float(rest))
        elif c == "key":
            s.keys([NAMES.get(k, k) for k in rest.split("+")])
            time.sleep(0.03)
        elif c == "type":
            s.type(rest.encode().decode("unicode_escape"))
        elif c == "send":
            os.write(s.ser, rest.encode().decode("unicode_escape").encode())
        elif c == "move":
            s.move(*map(int, rest.split()))
        elif c in ("click", "double"):
            p = rest.split()
            b = "left"
            if p and not p[0].isdigit():
                b = p.pop(0)
            if p:
                s.move(int(p[0]), int(p[1]))
            for _ in range(2 if c == "double" else 1):
                s.button(b, True)
                s.button(b, False)
        elif c == "down":
            s.button(rest or "left", True)
        elif c == "up":
            s.button(rest or "left", False)
        elif c == "drag":
            x1, y1, x2, y2 = map(int, rest.split())
            s.move(x1, y1)
            s.button("left", True)
            for i in range(1, 13):
                s.move(x1 + (x2 - x1) * i // 12, y1 + (y2 - y1) * i // 12)
            s.button("left", False)
        elif c == "scroll":
            n = int(rest)
            for _ in range(abs(n)):
                b = "wheel-up" if n < 0 else "wheel-down"
                s.button(b, True)
                s.button(b, False)
        elif c == "shot":
            pathlib.Path(rest).parent.mkdir(parents=True, exist_ok=True)
            if s.cmd("screendump", filename=os.path.abspath(rest), format="png") is None:
                print("vm: no screenshot, the machine is gone")
                return False
            print("vm: screenshot", rest)
        elif c == "hmp":
            print(s.cmd("human-monitor-command", **{"command-line": rest}))
        elif c == "poweroff":
            s.cmd("system_powerdown")
        elif c:
            print("vm: unknown command", c)
            return False
        return True

    def stop(s):
        if s.p.poll() is None:
            try:
                s.cmd("quit")
            except Exception:
                pass
            try:
                s.p.wait(3)
            except subprocess.TimeoutExpired:
                s.p.kill()
        s.dir.cleanup() if s.a.serial else None


def symbolize(text):
    elf = ROOT / "build/vectra.elf.debug"
    ad = sorted(set(re.findall(r"\bffffffff8[0-9a-f]{7}\b", text)))
    if not ad or not elf.exists():
        return
    r = subprocess.run(
        ["addr2line", "-f", "-p", "-s", "-e", elf] + ad, capture_output=True, text=True
    ).stdout.splitlines()
    print("---- symbols")
    [print(a, x) for a, x in zip(ad, r)]


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso")
    ap.add_argument("--usb", action="store_true", help="attach the ISO as a USB stick")
    ap.add_argument("--uefi", action="store_true")
    ap.add_argument("--mem", default=512)
    ap.add_argument("--smp", default=2)
    ap.add_argument("--disk", action="append", default=[], help="file[,virtio|nvme|ahci|ide|usb[,ro]]")
    ap.add_argument("--net", action="append", default=[])
    ap.add_argument("--netopt")
    ap.add_argument("--device", action="append", default=[])
    ap.add_argument("--vga", default="std")
    ap.add_argument("--tcg", action="store_true")
    ap.add_argument("--cpu")
    ap.add_argument("--machine")
    ap.add_argument("--serial")
    ap.add_argument("--show", action="store_true")
    ap.add_argument("--width", type=int, default=1280)
    ap.add_argument("--height", type=int, default=800)
    ap.add_argument("--tail", type=int, default=0, help="print the last N serial lines at the end")
    ap.add_argument("--reboot", action="store_true")
    ap.add_argument("--allow-panic", action="store_true")
    ap.add_argument("--qemu", action="append", default=[])
    ap.add_argument("--aio", default="", help="extra options for the ISO drive, e.g. ,aio=io_uring")
    ap.add_argument(
        "--on-fail", default="", help="commands to run when the script fails, before the machine is stopped"
    )
    ap.add_argument("script", nargs="*")
    a = ap.parse_args()
    vm = VM(a)
    ok = True
    t0 = time.time()
    # OVMF polls the disk so hard that it can starve QEMU's own I/O thread: reads then take 100 ms each. That happens before
    # the kernel runs, so a machine that has not printed the kernel's first line in time is restarted, visibly.
    for attempt in range(4 if a.uefi else 0):
        if vm.wait("VectraOS", 5 * 2**attempt):  # longer each time, for a busy computer
            vm.pos = 0
            break
        print("vm: firmware stalled before the kernel started, restarting the machine")
        vm.stop()
        vm = VM(a)
    signal.signal(signal.SIGTERM, lambda *_: (vm.stop(), sys.exit(1)))
    try:
        for part in (x.replace("\\;", ";") for x in re.split(r"(?<!\\);", " ".join(a.script))):
            if part.strip() and not vm.run(part):
                ok = False
                for x in a.on_fail.split(";"):
                    vm.run(x)
                break
    except Exception as e:
        print("vm:", e)
        ok = False
    finally:
        log = vm.log()
        vm.stop()
    if "PANIC" in log:
        ok = a.allow_panic
    if a.tail or not ok:
        print("\n".join(log.replace("\r", "").splitlines()[-(a.tail or 60) :]))
    if "PANIC" in log or "Oops" in log:
        symbolize(log)
    print(f"vm: {'ok' if ok else 'FAILED'} after {time.time() - t0:.1f} s")
    sys.exit(0 if ok else 1)
