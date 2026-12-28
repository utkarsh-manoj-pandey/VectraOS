#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A tiny stand-in for the servers that Vectra Maps asks (tiles, Nominatim, OSRM, Overpass), so that the tests never touch
the network. By hand:  python3 tests/mapserver.py 8123 &  MAPS_SERVER=http://127.0.0.1:8123 build/host/vapps maps"""

import http.server, json, math, socketserver, struct, sys, threading, urllib.parse, zlib

PLACES = [
    ("Taj Mahal", "Dharmapuri, Agra, Uttar Pradesh, 282001, India", 27.1751, 78.0421, "tourism", "attraction"),
    ("Agra", "Agra District, Uttar Pradesh, India", 27.1753, 78.0098, "place", "city"),
    ("Agra Fort", "Rakabganj, Agra, Uttar Pradesh, India", 27.1795, 78.0211, "tourism", "castle"),
    ("Delhi", "National Capital Territory, India", 28.6139, 77.2090, "place", "city"),
    ("Paris", "Île-de-France, France", 48.8566, 2.3522, "place", "city"),
]
NEAR = [
    ("Joney's Place", "restaurant", 27.1712, 78.0405),
    ("Café Coffee", "cafe", 27.1733, 78.0444),
    ("", "atm", 27.1699, 78.0390),
]


def png(w, h, row):  # row(y) -> bytes of RGB
    raw = b"".join(b"\0" + row(y) for y in range(h))
    part = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    return (
        b"\x89PNG\r\n\x1a\n"
        + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + part(b"IDAT", zlib.compress(raw, 1))
        + part(b"IEND", b"")
    )


def tile(z, x, y):  # land with roads, water in every third one
    land, road, big, water = b"\xf2\xef\xe9", b"\xff\xff\xff", b"\xfc\xd6\xa4", b"\xaa\xd3\xdf"
    wet = (x * 7 + y * 13) % 5 == 0

    def row(j):
        if j in (0, 1):
            return b"\xd0\xc8\xc0" * 256
        if 120 <= j < 132:
            return big * 256
        if j % 64 in (30, 31, 32):
            return road * 256
        line = bytearray(land * 256)
        for i in range(0, 256, 64):
            line[(i + 20) * 3 : (i + 23) * 3] = road * 3
        if wet and 150 < j < 230:
            line[80 * 3 : 200 * 3] = water * 120
        line[0:6] = b"\xd0\xc8\xc0" * 2
        return bytes(line)

    return png(256, 256, row)


def pack(points):  # a line as OSRM writes it
    out, was = [], (0, 0)
    for p in points:
        now = tuple(round(v * 1e5) for v in p)
        for a, b in zip(now, was):
            v = (a - b) << 1
            v = ~v if a < b else v
            while v >= 32:
                out.append(chr((32 | v & 31) + 63))
                v >>= 5
            out.append(chr(v + 63))
        was = now
    return "".join(out)


def metres(a, b):
    f = math.radians
    h = math.sin(f(b[0] - a[0]) / 2) ** 2 + math.cos(f(a[0])) * math.cos(f(b[0])) * math.sin(f(b[1] - a[1]) / 2) ** 2
    return 2 * 6371008.8 * math.asin(math.sqrt(h))


def route(how, stops):
    def one(bend, name, speed):
        legs, line = [], []
        for a, b in zip(stops, stops[1:]):
            pts = [
                (a[0] + (b[0] - a[0]) * i / 40 + bend * math.sin(math.pi * i / 40), a[1] + (b[1] - a[1]) * i / 40)
                for i in range(41)
            ]
            m = sum(metres(p, q) for p, q in zip(pts, pts[1:]))
            at = lambda i: [pts[i][1], pts[i][0]]
            step = lambda i, t, mod, road, k, **o: {
                "distance": m * k,
                "duration": m * k / speed,
                "name": road,
                "maneuver": {"type": t, "modifier": mod, "location": at(i), **o},
            }
            steps = [
                step(0, "depart", "right", "Station Road", 0.25),
                step(10, "turn", "left", "Mahatma Gandhi Road", 0.25),
                step(20, "roundabout", "right", "Ring Road", 0.25, exit=2),
                step(30, "turn", "slight right", "", 0.25),
                step(40, "arrive", "left", "", 0),
            ]
            legs.append({"summary": name, "distance": m, "duration": m / speed, "steps": steps})
            line += pts
        return {
            "geometry": pack(line),
            "legs": legs,
            "distance": sum(l["distance"] for l in legs),
            "duration": sum(l["duration"] for l in legs),
        }

    speed = {"car": 16.0, "bike": 4.5, "foot": 1.3}[how]
    return {
        "code": "Ok",
        "routes": [one(0.0, "NH 19", speed)] + ([one(0.12, "Yamuna Expressway", speed)] if len(stops) == 2 else []),
    }


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def answer(self, status, kind, body):
        self.send_response_only(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n).decode() if n else ""
        self.server.log.append(f"{self.command} {self.path}" + (" " + urllib.parse.unquote(body) if body else ""))
        self.server.heads.append({k.lower(): v for k, v in self.headers.items()})
        u = urllib.parse.urlsplit(self.path)
        q = {k: v[0] for k, v in urllib.parse.parse_qs(u.query).items()}
        for p, status in self.server.fail.items():
            if u.path.startswith(p):
                return self.answer(status, "text/plain", b"no")
        js = lambda o: self.answer(200, "application/json", json.dumps(o).encode())
        about = lambda p, i: {
            "lat": str(p[2]),
            "lon": str(p[3]),
            "name": p[0],
            "display_name": f"{p[0]}, {p[1]}",
            "category": p[4],
            "type": p[5],
            "boundingbox": [str(p[2] - 0.004), str(p[2] + 0.004), str(p[3] - 0.004), str(p[3] + 0.004)],
            "place_id": i,
        }
        w = u.path.strip("/").split("/")
        if w[0] == "tile":
            return self.answer(200, "image/png", tile(int(w[1]), int(w[2]), int(w[3].split(".")[0])))
        if w[0] == "search":
            return js([about(p, i) for i, p in enumerate(PLACES) if q["q"].lower() in p[0].lower()])
        if w[0] == "reverse":
            p = min(PLACES, key=lambda p: abs(p[2] - float(q["lat"])) + abs(p[3] - float(q["lon"])))
            return js(about(p, 0))
        if w[0] == "near":
            return js(
                {
                    "elements": [
                        {
                            "type": "node",
                            "lat": a,
                            "lon": b,
                            "tags": {"amenity": k, **({"name": n} if n else {}), "addr:street": "Taj East Gate Road"},
                        }
                        for n, k, a, b in NEAR
                    ]
                }
            )
        if w[0].startswith("routed-"):
            stops = [tuple(map(float, p.split(",")))[::-1] for p in w[4].split(";")]
            return js(route(w[0][7:], stops))
        self.answer(404, "text/plain", b"nothing here")

    do_POST = do_GET


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def handle_error(self, request, client):
        pass


def start(port=0, fail={}):
    """fail: beginning of a path -> status. The server remembers every request in .log and its head in .heads"""
    s = Server(("127.0.0.1", port), Handler)
    s.log, s.heads, s.fail = [], [], dict(fail)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s, f"http://127.0.0.1:{s.server_address[1]}"


if __name__ == "__main__":
    s, url = start(int(sys.argv[1]) if len(sys.argv) > 1 else 0)
    print(url, flush=True)
    threading.Event().wait()
