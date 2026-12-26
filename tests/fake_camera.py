#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A USB camera that exists only in this program. QEMU plugs it into a virtual machine with the usbredir protocol.

    python3 tests/fake_camera.py SOCKET [bulk] [lossy]
    qemu … -device qemu-xhci -chardev socket,id=cam,path=SOCKET -device usb-redir,chardev=cam

It shows coloured bars, a clock and a moving ball in five formats. Every picture carries its number and a checksum, so a program can see whether it arrived whole."""

import io, random, select, socket, struct, sys, threading, time, zlib

SIZES = [(320, 240), (640, 480), (1280, 720)]
MODES = [("jpeg", w, h) for w, h in SIZES] + [
    ("yuyv", w, h) for w, h in SIZES[:2]
]  # bFormatIndex 1 has three sizes, 2 has two
PACKET = {0: 0, 1: 512, 2: 1024, 3: 3072}  # bytes per microframe of the alternate settings
CONTROLS = {
    (2, 2): [0, -64, 64, 1, 2],
    (2, 3): [50, 0, 100, 1, 2],
    (2, 7): [60, 0, 128, 1, 2],
    (2, 5): [1, 0, 2, 1, 1],
    (2, 11): [1, 0, 1, 1, 1],
    (2, 10): [4600, 2800, 6500, 10, 2],
    (1, 2): [8, 0, 0, 9, 1],
    (1, 4): [156, 3, 2047, 1, 4],
    (1, 8): [1, 0, 1, 1, 1],
    (1, 11): [100, 100, 400, 1, 2],
}  # (unit, selector): default, min, max, step, bytes


def scene(w, h, n):
    from PIL import Image, ImageDraw

    im = Image.new("RGB", (w, h))
    d = ImageDraw.Draw(im)
    bars = ["#c0c0c0", "#c0c000", "#00c0c0", "#00c000", "#c000c0", "#c00000", "#0000c0"]
    for i, c in enumerate(bars):
        d.rectangle([i * w // 7, 0, (i + 1) * w // 7, h * 2 // 3], fill=c)
    for x in range(w):
        d.line([x, h * 2 // 3, x, h], fill=(x * 255 // w,) * 3)
    r = h // 10
    x = r + (w - 2 * r) * (n if n < 12 else 24 - n) // 12
    d.ellipse([x - r, h // 2 - r, x + r, h // 2 + r], fill="#ffffff", outline="#202020", width=max(2, h // 120))
    d.rectangle([w // 40, h // 30, w // 40 + w // 4, h // 30 + h // 9], fill="#101018")
    d.text((w // 30, h // 26), f"{n:02d}", fill="#ffffff", font_size=h // 12)
    return im


def picture(kind, w, h, n):
    im = scene(w, h, n)
    if kind == "jpeg":
        b = io.BytesIO()
        im.save(b, "JPEG", quality=85)
        d = b.getvalue()[2:]
        while (i := d.find(b"\xff\xc4")) >= 0:
            d = (
                d[:i] + d[i + 2 + struct.unpack(">H", d[i + 2 : i + 4])[0] :]
            )  # cameras leave the usual Huffman tables out
        note = f"{n:03d} {zlib.crc32(d):08x}".encode()
        return b"\xff\xd8\xff\xfe" + struct.pack(">H", len(note) + 2) + note + d
    tv = [(219, 16)] + [(224, 128 - 128 * 224 / 255)] * 2  # uncompressed video: black is 16 and white is 235
    y, cb, cr = (
        c.point([round(v * k / 255 + o) for v in range(256)]).tobytes()
        for c, (k, o) in zip(im.convert("YCbCr").split(), tv)
    )
    o = bytearray(w * h * 2)
    o[0::2] = y
    o[1::4] = cb[0::2]
    o[3::4] = cr[0::2]
    o[:8] = struct.pack("<II", n, zlib.crc32(o[8:]))
    return bytes(o)


def descriptors(bulk, version=0x0110):
    def d(t, *b):
        body = b"".join(x if isinstance(x, bytes) else bytes([x]) for x in b)
        return bytes([len(body) + 2, t]) + body

    le16, le32 = lambda v: struct.pack("<H", v), lambda v: struct.pack("<I", v)
    vc = (
        d(0x24, 2, 1, le16(0x0201), 0, 0, le16(0), le16(0), le16(0), 3, b"\x0a\x02\x02")
        + d(0x24, 5, 2, 1, le16(0), 2, b"\x4b\x14", 0)
        + d(0x24, 3, 3, le16(0x0101), 0, 2, 0)
    )
    vc = d(0x24, 1, le16(version), le16(13 + len(vc)), le32(48000000), 1, 1) + vc

    def frames(sub, sizes, size):
        return b"".join(
            d(
                0x24,
                sub,
                i + 1,
                0,
                le16(w),
                le16(h),
                le32(w * h * 80),
                le32(w * h * 480),
                le32(size(w, h)),
                le32(333333),
                2,
                le32(333333),
                le32(666666),
            )
            for i, (w, h) in enumerate(sizes)
        )

    ep = 0x82 if bulk else 0x81
    vs = (
        d(0x24, 6, 1, 3, 1, 2, 0, 0, 0, 0)
        + frames(7, SIZES, lambda w, h: w * h * 2)
        + d(0x24, 4, 2, 2, b"YUY2\0\0\x10\0\x80\0\0\xaa\0\x38\x9b\x71", 16, 1, 0, 0, 0, 0)
        + frames(5, SIZES[:2], lambda w, h: w * h * 2)
        + d(0x24, 13, 1, 1, 4)
    )
    vs = d(0x24, 1, 2, le16(15 + len(vs)), ep, 0, 3, 0, 0, 0, 1, 0, 0) + vs
    c = d(11, 0, 2, 14, 3, 0, 0) + d(4, 0, 0, 0, 14, 1, 0, 0) + vc + d(4, 1, 0, 1 if bulk else 0, 14, 2, 0, 0) + vs
    if bulk:
        c += d(5, ep, 2, le16(512), 0)
    else:
        for alt in (1, 2, 3):
            c += d(4, 1, alt, 1, 14, 2, 0, 0) + d(5, ep, 5, le16(PACKET[alt] if alt < 3 else 1024 | 2 << 11), 1)
    return d(2, le16(9 + len(c)), 2, 1, 0, 0x80, 250) + c


class Camera:
    def __init__(s, path, bulk=False, loss=0.0):
        s.bulk, s.loss, s.rnd = bulk, loss, random.Random(5)
        s.cfg = descriptors(bulk)
        s.alt = 0
        s.probe = bytearray(34)
        s.values = {k: v[0] for k, v in CONTROLS.items()}
        s.log, s.asked, s.cache, s.stop, s.stream, s.id64 = [], [], {}, False, None, False
        s.listen = socket.socket(socket.AF_UNIX)
        s.listen.bind(path)
        s.listen.listen(1)
        s.thread = threading.Thread(target=s.run, daemon=True)
        s.thread.start()

    # ---- the protocol -------------------------------------------------------------------------------------------------------------------
    def send(s, t, body, n=0):
        s.c.sendall((struct.pack("<IIQ", t, len(body), n) if s.id64 else struct.pack("<III", t, len(body), n)) + body)

    def run(s):
        s.c, _ = s.listen.accept()
        s.c.sendall(
            struct.pack("<III", 0, 68, 0)
            + b"fake camera".ljust(64, b"\0")
            + struct.pack("<I", 1 << 1 | 1 << 4 | 1 << 5 | 1 << 6)
        )
        buf = b""
        while not s.stop:
            r, _, _ = select.select([s.c], [], [], 0.004 if s.stream else 0.05)
            if r:
                try:
                    d = s.c.recv(1 << 16)
                except OSError:
                    return
                if not d:
                    return
                buf += d
                while True:
                    h = 16 if s.id64 else 12
                    if len(buf) < h:
                        break
                    t, n, i = struct.unpack("<IIQ" if s.id64 else "<III", buf[:h])
                    if len(buf) < h + n:
                        break
                    body, buf = buf[h : h + n], buf[h + n :]
                    s.packet(t, body, i)
            if s.stream:
                s.feed()

    def packet(s, t, b, i):
        if t == 0:
            caps = struct.unpack("<I", b[64:68])[0] if len(b) >= 68 else 0
            s.id64 = bool(caps & 1 << 5)
            s.big = bool(caps & 1 << 6)
            s.sizes = bool(caps & 1 << 4)
            s.version = bool(caps & 1 << 1)
            s.plug()
        elif t == 3:
            s.alt = 0
            s.quiet()  # reset
        elif t == 6:
            s.endpoints()
            s.send(8, bytes([0, b[0]]), i)
        elif t == 7:
            s.send(8, bytes([0, 1]), i)
        elif t == 9:
            s.alt = b[1] if b[0] == 1 else s.alt
            s.quiet()
            s.endpoints()
            s.log.append(f"alt {b[0]} {b[1]}")
            s.send(11, bytes([0, b[0], b[1]]), i)
        elif t == 10:
            s.send(11, bytes([0, b[0], s.alt if b[0] else 0]), i)
        elif t == 12:
            s.log.append("stream")
            s.play()
            s.send(14, bytes([0, b[0]]), i)
        elif t == 13:
            s.quiet()
            s.send(14, bytes([0, b[0]]), i)
        elif t == 21:
            s.asked = [a for a in s.asked if a[0] != i]
            s.send(101, struct.pack("<BBHIH", 0x82, 1, 0, 0, 0)[: 10 if s.big else 8], i)  # a transfer is given up
        elif t == 100:
            s.control(b, i)
        elif t == 101:
            n = struct.unpack("<H", b[2:4])[0] | (struct.unpack("<H", b[8:10])[0] << 16 if s.big else 0)
            s.asked.append((i, n))
            if not s.stream:
                s.play()

    def endpoints(s):
        ty, iv, fi, mp = [255] * 32, [0] * 32, [0] * 32, [0] * 32
        ty[0] = ty[16] = 0
        mp[0] = mp[16] = 64
        if s.bulk:
            ty[18], fi[18], mp[18] = 2, 1, 512
        elif s.alt:
            ty[17], iv[17], fi[17], mp[17] = 1, 1, 1, PACKET[s.alt] if s.alt < 3 else 1024 | 2 << 11
        s.send(5, bytes(ty + iv + fi) + (struct.pack("<32H", *mp) if s.sizes else b""))

    def plug(s):
        s.send(
            4,
            struct.pack("<I", 2)
            + bytes([0, 1] + [0] * 30)
            + bytes([14, 14] + [0] * 30)
            + bytes([1, 2] + [0] * 30)
            + bytes(32),
        )
        s.endpoints()
        s.send(
            1, struct.pack("<BBBBHH", 2, 0xEF, 2, 1, 0x1209, 0x0001) + (struct.pack("<H", 0x0100) if s.version else b"")
        )

    def unplug(s):
        s.quiet()
        s.send(2, b"")

    # ---- requests to the camera -----------------------------------------------------------------------------------------------------------
    def control(s, b, i):
        ep, req, typ, _, val, idx, n = struct.unpack("<BBBBHHH", b[:10])
        data = b[10:]
        out = None
        if typ == 0x80 and req == 6:
            k = val >> 8
            if k == 1:
                out = struct.pack("<BBHBBBBHHHBBBB", 18, 1, 0x0200, 0xEF, 2, 1, 64, 0x1209, 0x0001, 0x0100, 1, 2, 0, 1)
            elif k == 2:
                out = s.cfg
            elif k == 3:
                t = {0: "\u0409", 1: "Vectra", 2: "Test Camera"}.get(val & 255, "?").encode("utf-16-le")
                out = bytes([len(t) + 2, 3]) + t
        elif typ == 0x80 and req == 0:
            out = b"\0\0"
        elif typ in (0x02, 0x00):
            out = b""
            if typ == 2 and req == 1:
                s.quiet()  # clear halt: this is how a bulk camera is told to stop
        elif typ == 0x21 and idx == 1:
            s.probe[: len(data)] = data
            s.answer()
            s.log.append(f"{'probe' if val == 0x100 else 'commit'} {data[2]} {data[3]}")
            out = b""
            if val == 0x200:
                s.quiet()
        elif typ == 0xA1 and idx == 1:
            out = bytes(s.probe) if req != 0x85 else b"\x22\0"
        elif typ in (0x21, 0xA1) and (idx >> 8, val >> 8) in CONTROLS:
            k = (idx >> 8, val >> 8)
            c = CONTROLS[k]
            if typ == 0x21:
                s.values[k] = int.from_bytes(data, "little", signed=c[1] < 0)
                s.log.append(f"set {k[0]} {k[1]} {s.values[k]}")
                out = b""
            else:
                out = (
                    {0x81: s.values[k], 0x82: c[1], 0x83: c[2], 0x84: c[3], 0x87: c[0]}.get(req, 0)
                    & (1 << c[4] * 8) - 1
                ).to_bytes(c[4], "little")
        st, body = (0, out[:n] if typ & 0x80 else b"") if out is not None else (4, b"")  # 4: stall
        s.send(
            100,
            struct.pack(
                "<BBBBHHH", ep, req, typ, st, val, idx, len(body) if typ & 0x80 else (len(data) if not st else 0)
            )
            + body,
            i,
        )

    def mode(s):
        return MODES[(s.probe[2] - 1) * 3 + s.probe[3] - 1] if s.probe[2] in (1, 2) else MODES[0]

    def answer(s):
        kind, w, h = s.mode()
        need = (
            60000
            if s.bulk
            else 3072
            if (kind, w) in (("jpeg", 1280), ("yuyv", 640))
            else 1024
            if w > 320 or kind == "yuyv"
            else 400
        )
        s.probe[18:26] = struct.pack("<II", w * h * 2, need)

    # ---- pictures ---------------------------------------------------------------------------------------------------------------------------
    def play(s):
        m = s.mode()
        if m not in s.cache:
            s.cache[m] = [picture(*m, n) for n in range(24)]
        s.stream = {
            "pics": s.cache[m],
            "n": 0,
            "at": 0,
            "fid": 0,
            "t0": time.monotonic(),
            "sent": 0,
            "slot": 0,
            "per": struct.unpack("<I", s.probe[4:8])[0] / 1250,
        }

    def quiet(s):
        s.stream = None

    def feed(s):
        q = s.stream
        due = int((time.monotonic() - q["t0"]) * 8000)
        if s.bulk:
            while s.asked and (q["n"] - 0.0) * q["per"] <= due:
                i, n = s.asked.pop(0)
                p = q["pics"][q["n"] % 24]
                k = min(n, 60000) - 12
                part = p[q["at"] : q["at"] + k]
                end = q["at"] + k >= len(p)
                body = bytes([12, 0x8C | q["fid"] | end << 1]) + bytes(10) + part
                q["at"] = 0 if end else q["at"] + k
                if end:
                    q["n"] += 1
                    q["fid"] ^= 1
                s.send(
                    101,
                    struct.pack("<BBHI", 0x82, 0, len(body) & 65535, 0)
                    + (struct.pack("<H", len(body) >> 16) if s.big else b"")
                    + body,
                    i,
                )
            return
        if due - q["sent"] > 800:
            q["t0"] += (due - q["sent"] - 800) / 8000
            due = q["sent"] + 800  # this machine was busy
        room, out = PACKET[s.alt] - 12, []
        while q["sent"] < due and room > 0:
            body = b""
            status = 0
            if q["slot"] >= 0 and q["sent"] >= q["n"] * q["per"]:
                p = q["pics"][q["n"] % 24]
                part = p[q["at"] : q["at"] + room]
                end = q["at"] + room >= len(p)
                body = bytes([12, 0x8C | q["fid"] | end << 1]) + bytes(10) + part
                q["at"] += room
                if end:
                    q["at"] = 0
                    q["n"] += 1
                    q["fid"] ^= 1
                if s.loss and s.rnd.random() < s.loss:
                    status, body = 2, b""
            h = struct.pack("<BBH", 0x81, status, len(body))
            out.append(
                (struct.pack("<IIQ", 102, 4 + len(body), 0) if s.id64 else struct.pack("<III", 102, 4 + len(body), 0))
                + h
                + body
            )
            q["sent"] += 1
        if out:
            s.c.sendall(b"".join(out))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    cam = Camera(sys.argv[1], "bulk" in sys.argv, 0.01 if "lossy" in sys.argv else 0.0)
    try:
        cam.thread.join()
    except KeyboardInterrupt:
        pass
