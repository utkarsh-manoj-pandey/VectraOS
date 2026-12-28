# SPDX-License-Identifier: GPL-3.0-or-later
"""PCI functions that exist only in this program: QEMU connects to them over a socket (vfio-user), and the virtual machine
sees an I2C controller (DesignWare), the pins of an AMD chipset and a touchpad that speaks HID over I2C."""

import array, collections, os, select, socket, struct, threading, time


class Function:
    """one PCI function with a memory region; read(reg, size) and write(reg, size, value) are its hardware"""

    def __init__(s, path, vendor, device, klass, size):
        s.cfg = bytearray(256)
        struct.pack_into("<HHHHI", s.cfg, 0, vendor, device, 0, 0, klass << 8)
        struct.pack_into("<HH", s.cfg, 0x2C, vendor, device)
        s.cfg[0x3D] = 1
        s.size, s.trigger, s.masked, s.level, s.unmask = size, None, False, False, None
        s.l = socket.socket(socket.AF_UNIX)
        s.l.bind(path)
        s.l.listen(1)
        threading.Thread(target=s.run, daemon=True).start()

    def irq(s, on):
        s.level = on
        if on and s.trigger is not None and not s.masked:
            s.masked = True  # until the machine says that it has seen it
            os.write(s.trigger, struct.pack("<Q", 1))

    def run(s):
        c, _ = s.l.accept()
        try:
            while True:
                r = select.select([c] + ([s.unmask] if s.unmask else []), [], [])[0]
                if s.unmask in r:
                    os.read(s.unmask, 8)
                    s.masked = False
                    s.irq(s.level)
                if c not in r:
                    continue
                head, anc, _, _ = c.recvmsg(16, socket.CMSG_SPACE(64))
                if len(head) < 16:
                    return
                fds = array.array("i")
                for a in anc:
                    fds.frombytes(a[2][: len(a[2]) // 4 * 4])
                i, cmd, size, flags, _ = struct.unpack("<HHIII", head)
                b = b""
                while len(b) < size - 16:
                    b += c.recv(size - 16 - len(b))
                try:
                    out, err = s.command(cmd, b, list(fds)), 0
                except Exception as e:
                    print("fake_pci:", type(e).__name__, e, "command", cmd, flush=True)
                    out, err = b"", 22
                if not flags & 0x10:
                    c.sendall(struct.pack("<HHIII", i, cmd, 16 + len(out), 1 | (0x20 if err else 0), err) + out)
        except (OSError, ValueError):
            pass

    def command(s, cmd, b, fds):
        if cmd == 1:
            return b[:4] + b'{"capabilities":{"max_msg_fds":8,"max_data_xfer_size":4096}}\0'
        if cmd == 4:
            return struct.pack("<IIII", 16, 3, 9, 5)
        if cmd == 5:
            i = struct.unpack_from("<I", b, 8)[0]
            size = {0: s.size, 7: 256}.get(i, 0)
            return struct.pack("<IIIIQQ", 32, 3 if size else 0, i, 0, size, 0)
        if cmd == 7:
            i = struct.unpack_from("<I", b, 8)[0]
            return struct.pack("<IIII", 16, 7 if i == 0 else 0, i, 1 if i == 0 else 0)
        if cmd == 8:
            _, flags, i, start, count = struct.unpack_from("<IIIII", b)
            if i == 0:
                if flags & 32:
                    s.trigger = fds[0] if fds else None
                    s.masked = False
                elif flags & 16 and flags & 4:
                    s.unmask = fds[0] if fds else None
                elif flags & 24:
                    s.masked = bool(flags & 8)
                s.irq(s.level)
            return b""
        if cmd in (9, 10):
            at, region, n = struct.unpack_from("<QII", b)
            if region == 7:
                if cmd == 9:
                    return b[:16] + bytes(s.cfg[at : at + n]).ljust(n, b"\0")
                if at >= 0x40 or at == 0x3C:
                    s.cfg[at : at + n] = b[16 : 16 + n]
                return b[:16]
            if cmd == 9:
                return b[:16] + (s.read(at, n) & (1 << n * 8) - 1).to_bytes(n, "little")
            s.write(at, n, int.from_bytes(b[16 : 16 + n], "little"))
            return b[:16]
        return b""  # memory of the machine and resets do not matter here


class Pad:
    """a touchpad: descriptor (30 bytes) at `reg`, its reports; oddities: see the arguments"""

    def __init__(s, desc, reg, address, silent=False, sleepy=0, empty=b"\0\0", glitch=0):
        s.desc, s.reg, s.address, s.silent, s.sleepy, s.empty, s.glitch = (
            desc,
            reg,
            address,
            silent,
            sleepy,
            empty,
            glitch,
        )
        s.head = struct.pack("<13HI", 30, 0x100, len(desc), 0x21, 0x24, 64, 0x25, 0, 0x22, 0x23, 0x04F3, 0x30FD, 1, 0)
        s.power, s.on, s.queue, s.log, s.w, s.out = False, False, collections.deque(), [], b"", b""
        s.changed = lambda: None

    def start(s, address):
        """the first byte of a transfer; False: nobody answers"""
        if not s.power or address != s.address:
            return False
        if s.sleepy:
            s.sleepy -= 1
            return False
        s.w, s.out = b"", b""
        return True

    def turn(s):
        """from now on the host reads"""
        if len(s.w) == 2 and s.w == struct.pack("<H", s.reg):
            s.out = s.head
        elif s.w == b"\x21\0":
            s.out = s.desc
        elif len(s.w) >= 6 and s.w[:2] == b"\x22\0" and s.w[3] & 15 == 2:
            s.log.append(("get", s.w[2]))
            s.out = b"\5\0" + bytes([s.w[2] & 15, 5, 0])
        elif not s.w:
            if s.queue:
                r = s.queue.popleft()
                s.out = struct.pack("<H", len(r) + 2) + r if r else b"\0\0"
                s.changed()
            else:
                s.out = s.empty
        s.w = b""

    def byte(s):
        v = s.out[0] if s.out else 0
        s.out = s.out[1:]
        return v

    def stop(s):
        w, s.w = s.w, b""
        if w[:2] != b"\x22\0" or len(w) < 4:
            return
        op = w[3] & 15
        if op == 8:
            s.on = not w[2] & 1
        elif op == 1:
            s.queue.clear()
            if not s.silent:
                s.queue.append(b"")  # the answer to a reset is an empty report
                s.changed()
        elif op == 3 and w[4:6] == b"\x23\0":
            n = struct.unpack("<H", w[6:8])[0]
            s.log.append(("set", w[2], w[8 : 8 + n - 2]))

    def report(s, b):
        s.queue.append(b)
        s.changed()


class Bus:
    """the registers of a DesignWare I2C controller"""

    def __init__(s, pad, irq=lambda on: None, latency=0.0004):
        s.pad, s.irq, s.latency = pad, irq, latency
        s.r = collections.defaultdict(int)
        s.rx, s.raw, s.why, s.busy, s.reading, s.due, s.timer = collections.deque(), 0, 0, False, False, 0, False
        s.transfers = 0

    def seen(s):
        return time.monotonic() >= s.due

    def bits(s):
        v = s.raw if s.seen() else 0
        return v | (4 if s.seen() and len(s.rx) > s.r[0x38] else 0) | 16

    def update(s):
        s.irq(bool(s.bits() & s.r[0x30]))

    def later(s):
        time.sleep(max(s.due - time.monotonic(), 0) + 0.00005)
        s.timer = False
        s.update()

    def read(s, at):
        if at == 0x10:
            v = s.rx.popleft() if s.rx else 0
            s.update()
            return v
        if at in (0x2C, 0x34):
            return s.bits() & (s.r[0x30] if at == 0x2C else ~0)
        if at == 0x40:
            s.raw = s.why = 0
        elif at == 0x54:
            s.raw &= ~64
            s.why = 0
        elif at == 0x74:
            return 0
        elif at == 0x78:
            return len(s.rx) if s.seen() else 0
        elif at == 0x80:
            return s.why
        elif at == 0x9C:
            return s.r[0x6C] & 1
        elif at == 0xF4:
            return 0x3F3FEE
        elif at == 0xFC:
            return 0x44570140
        return s.r[at]

    def write(s, at, v):
        if at == 0x10:
            return s.data(v)
        if at == 0x6C and not v & 1:
            s.rx.clear()
            s.raw, s.busy = 0, False
        if at in (0, 4, 0x1C, 0x20) and s.r[0x6C] & 1:
            print("fake_pci: register", hex(at), "written while the controller is on", flush=True)
        s.r[at] = v
        if at == 0x30:
            if not s.seen() and not s.timer:
                s.timer = True
                threading.Thread(target=s.later, daemon=True).start()
            s.update()

    def data(s, v):
        if not s.r[0x6C] & 1 or s.raw & 64:
            return
        if not s.busy:
            s.transfers += 1
            s.due = time.monotonic() + s.latency
            if not s.pad.start(s.r[4]):
                s.raw |= 64 | 512
                s.why = 1
                return s.update()
            s.busy, s.reading = True, False
        if v & 0x100:
            if not s.reading:
                s.reading = True
                s.pad.turn()
            s.rx.append(s.pad.byte())
            if len(s.rx) > 64:
                print("fake_pci: more was read than the controller can hold", flush=True)
        else:
            s.pad.w += bytes([v & 255])
        if v & 0x200:
            s.busy = False
            s.raw |= 512
            if not s.reading:
                s.pad.stop()
        s.update()


class Pins:
    """the pins of an AMD chipset; the touchpad pulls number 11 down when it has news"""

    def __init__(s, pad, irq):
        s.pad, s.irq = pad, irq
        s.r = [0] * 256

    def update(s):
        low = bool(s.pad.queue)
        v = s.r[11]
        if low and v & 0x800 and v >> 9 & 3 == 1 and v & 0x100:
            v |= 1 << 28
        s.r[11] = v & ~(1 << 16) | (0 if low else 1 << 16)
        s.irq(bool(v & 1 << 28 and v & 1 << 12))

    def read(s, at):
        if at == 0x2F8:
            return 4 if s.r[11] >> 28 & 1 else 0
        return s.r[at // 4]

    def write(s, at, v):
        if at == 44:
            was = s.r[11]
            v = v & 0x0FFEFFFF | (0 if v >> 28 & 1 else was & 1 << 28)
        s.r[at // 4] = v
        s.update()
