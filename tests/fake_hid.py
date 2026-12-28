# SPDX-License-Identifier: GPL-3.0-or-later
"""Keyboards, mice and touchpads that exist only in this program. QEMU plugs them into a virtual machine with the
usbredir protocol. They have the oddities of real products that the keyboards of QEMU do not have."""

import select, socket, struct, threading


def d(t, *b):
    body = b"".join(x if isinstance(x, bytes) else bytes([x]) for x in b)
    return bytes([len(body) + 2, t]) + body


def hx(s):
    return bytes.fromhex(s.replace(" ", ""))


MODS = "19e0 29e7 1500 2501 7501 9508"
# Usage, minimum and maximum come before their usage page, as in keyboards made by Primax
PRIMAX = hx(
    "0501 0906 a101 " + MODS + " 0507 8102 9501 7508 8101 1901 2905 9505 7501 0508 9102 9501 7503 9101"
    " 1500 26ff00 1900 2aff00 9506 7508 0507 8100 c0"
)
BOOT = hx(
    "0501 0906 a101 0507 " + MODS + " 8102 9501 7508 8101 0508 1901 2905 9505 7501 9102 9501 7503 9101"
    " 0507 1900 29ff 1500 26ff00 9506 7508 8100 c0"
)
MOUSE = hx(
    "0501 0902 a101 8501 0901 a100 0509 1901 2905 1500 2501 9505 7501 8102 9501 7503 8101 0501 0930 0931"
    " 160180 26ff7f 7510 9502 8106 0938 1581 257f 7508 9501 8106 c0 c0"
    " 050c 0901 a101 8502 1500 26ff03 1900 2aff03 7510 9501 8100 c0"
    " 0501 0980 a101 8503 1981 2983 1500 2501 7501 9503 8102 9505 8101 c0"
)
# Every key has its own bit, after a list of keys that stays empty
NKRO = hx("0501 0906 a101 8504 0507 " + MODS + " 8102 1900 2977 1500 2501 7501 9578 8102 c0")
# The touchpad of an HP Pavilion Gaming Laptop 15-ec2xxx: ELAN 04F3:30FD, one finger in each report
ELAN = hx(
    "05010902a10185010901a10005091901290215002501750195028102950681030501093009311581257f7508950281067508"
    "95058103c00600ff0901850e09c5150026ff0075089504b102c00600ff0901a101855c0901950b75088106850d09c5150026"
    "ff0075089504b102850c09c69640037508b102850b09c795427508b102c0050d0905a10185040922a1021500250109470942"
    "95027501810275019502810395017504250f095181020501150026c00d7510550e65130930350046b8019501810246df0026"
    "f80626f80609318102050d150025649503c0550c66011047ffff000027ffff000075109501095681020954257f9501750881"
    "020509090125017501950181029507810309c5750895028103050d85020955095975049502250fb102850709607501950115"
    "002501b102950fb1030600ff0600ff850609c5150026ff007508960001b102c0050d090ea10185030922a10009521500250a"
    "75109501b102c00922a100850509570958750195022501b102950eb103c0c0"
)


class Device:
    """interfaces: (class, subclass, protocol, report descriptor); stalls: requests that are refused, as (type, request,
    value >> 8); speed: 0 low, 1 full, 2 high"""

    def __init__(s, path, name, interfaces, speed=1, stalls=(), mps0=None, features=None):
        s.name, s.ifs, s.speed, s.stalls = name, interfaces, speed, set(stalls)
        s.mps0 = mps0 or (8 if speed == 0 else 64)
        s.features = features or {}
        s.log, s.id64, s.ready, s.open = [], False, threading.Event(), set()
        c = b""
        for n, (sub, proto, rd) in enumerate(interfaces):
            c += d(4, n, 0, 1, 3, sub, proto, 0) + d(0x21, 0x10, 1, 0, 1, 0x22, struct.pack("<H", len(rd)))
            c += d(5, 0x81 + n, 3, struct.pack("<H", 8 if speed == 0 else 64), 10 if speed < 2 else 4)
        s.cfg = d(2, struct.pack("<H", 9 + len(c)), len(interfaces), 1, 0, 0xA0, 50) + c
        s.listen = socket.socket(socket.AF_UNIX)
        s.listen.bind(path)
        s.listen.listen(1)
        threading.Thread(target=s.run, daemon=True).start()

    def send(s, t, body, n=0):
        s.c.sendall((struct.pack("<IIQ", t, len(body), n) if s.id64 else struct.pack("<III", t, len(body), n)) + body)

    def run(s):
        s.c, _ = s.listen.accept()
        s.c.sendall(struct.pack("<III", 0, 68, 0) + b"fake input device".ljust(64, b"\0") + struct.pack("<I", 0x72))
        buf = b""
        while True:
            try:
                got = s.c.recv(1 << 16)
            except OSError:
                return
            if not got:
                return
            buf += got
            while len(buf) >= (h := 16 if s.id64 else 12):
                t, n, i = struct.unpack("<IIQ" if s.id64 else "<III", buf[:h])
                if len(buf) < h + n:
                    break
                body, buf = buf[h : h + n], buf[h + n :]
                s.packet(t, body, i)

    def packet(s, t, b, i):
        if t == 0:
            caps = struct.unpack("<I", b[64:68])[0] if len(b) >= 68 else 0
            s.id64, s.sizes, s.version = bool(caps & 1 << 5), bool(caps & 1 << 4), bool(caps & 1 << 1)
            n = len(s.ifs)
            pad = lambda v: bytes(v + [0] * (32 - n))
            s.send(
                4,
                struct.pack("<I", n)
                + pad(list(range(n)))
                + pad([3] * n)
                + pad([i[0] for i in s.ifs])
                + pad([i[1] for i in s.ifs]),
            )
            s.endpoints()
            s.send(
                1,
                struct.pack("<BBBBHH", s.speed, 0, 0, 0, 0x1209, 0x0002)
                + (struct.pack("<H", 0x0100) if s.version else b""),
            )
        elif t == 6:
            s.endpoints()
            s.send(8, bytes([0, b[0]]), i)
        elif t == 7:
            s.send(8, bytes([0, 1]), i)
        elif t == 9:
            s.send(11, bytes([0, b[0], b[1]]), i)
        elif t == 10:
            s.send(11, bytes([0, b[0], 0]), i)
        elif t == 15:
            s.send(17, bytes([0, b[0]]), i)
            s.open.add(b[0])
            if len(s.open) == len(s.ifs):
                s.ready.set()
        elif t == 16:
            s.open.discard(b[0])
            s.send(17, bytes([0, b[0]]), i)
        elif t == 100:
            s.control(b, i)

    def endpoints(s):
        ty, iv, fi, mp = [255] * 32, [0] * 32, [0] * 32, [0] * 32
        ty[0] = ty[16] = 0
        mp[0] = mp[16] = s.mps0
        for n in range(len(s.ifs)):
            ty[17 + n], iv[17 + n], fi[17 + n], mp[17 + n] = 3, 10, n, 8 if s.speed == 0 else 64
        s.send(5, bytes(ty + iv + fi) + (struct.pack("<32H", *mp) if s.sizes else b""))

    def control(s, b, i):
        ep, req, typ, _, val, idx, n = struct.unpack("<BBBBHHH", b[:10])
        data, out = b[10:], None
        s.log.append((typ, req, val, idx, n, bytes(data)))
        if (typ, req, val >> 8) in s.stalls or (typ, req, None) in s.stalls:
            pass
        elif typ == 0x80 and req == 6:
            k = val >> 8
            if k == 1:
                out = struct.pack("<BBHBBBBHHHBBBB", 18, 1, 0x0200, 0, 0, 0, s.mps0, 0x1209, 0x0002, 0x0100, 1, 2, 0, 1)
            elif k == 2:
                out = s.cfg
            elif k == 3:
                t = {0: "\u0409", 1: "Vectra", 2: s.name}.get(val & 255, "?").encode("utf-16-le")
                out = bytes([len(t) + 2, 3]) + t
        elif typ == 0x81 and req == 6 and val >> 8 == 0x22 and idx < len(s.ifs):
            out = s.ifs[idx][2]
        elif typ == 0xA1 and req == 1:
            out = s.features.get(val & 255, bytes([val & 255]) + bytes(n - 1))
        elif typ in (0x21, 0x02, 0x00):
            out = b""
        st, body = (0, out[:n] if typ & 0x80 else b"") if out is not None else (4, b"")  # 4: stall
        size = len(body) if typ & 0x80 else (len(data) if not st else 0)
        s.send(100, struct.pack("<BBBBHHH", ep, req, typ, st, val, idx, size) + body, i)

    def report(s, interface, *b):
        body = b"".join(x if isinstance(x, bytes) else bytes([x]) for x in b)
        s.send(103, struct.pack("<BBH", 0x81 + interface, 0, len(body)) + body)
