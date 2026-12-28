# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Maps, with the servers of tests/mapserver.py: nothing here touches the network."""

import io
import os
import re
import sys
from PIL import Image

sys.path.insert(0, f"{ROOT}/tests")
import mapserver


def lines(*want, no=()):
    def f(b):
        t = b.decode()
        for w in want:
            if w not in t:
                return f"“{w}” is not on the screen"
        for w in no:
            if w in t:
                return f"“{w}” is on the screen"

    return f


def maps(
    name, args, script, seen=None, asked=None, size="1160x760", fail={}, files={}, want={}, check=None, env={}, **k
):
    srv, url = mapserver.start(fail=fail)

    def checks(home, out):
        if asked:
            e = asked(srv.log)
            if e:
                return f"{e}\n  asked: " + "\n  ".join(x for x in srv.log if "/tile/" not in x)
        return check(home, srv) if check else None

    w = dict(want)
    if seen:
        script += "; wait .3; list list.txt"
        w["list.txt"] = seen
    case(
        "maps: " + name,
        "maps",
        list(args),
        script,
        files=files,
        want=w,
        check=checks,
        size=size,
        env={"MAPS_SERVER": url, **env},
        limit=60,
        **k,
    )


def asks(*want, no=(), n=None):
    def f(log):
        t = "\n".join(log)
        for w in want:
            if not re.search(w, t):
                return f"nobody asked for {w}"
        for w in no:
            if re.search(w, t):
                return f"somebody asked for {w}"

    return f


GPX = """<?xml version="1.0"?><gpx version="1.1"><wpt lat="27.17" lon="78.04"><name>Tea &lt;stall&gt;</name><desc>Good tea</desc></wpt>
<trk><name>Walk</name><trkseg><trkpt lat="27.1700" lon="78.0400"><ele>160</ele></trkpt><trkpt lat="27.1790" lon="78.0400"><ele>200.5</ele></trkpt>
<trkpt lat="27.1790" lon="78.0500"><ele>170</ele></trkpt></trkseg></trk></gpx>"""

maps(
    "the map and its makers",
    [],
    "wait 1.5",
    lines("© OpenStreetMap contributors", "Restaurants", "Saved places"),
    lambda log: (
        None if 6 <= len([x for x in log if "/tile/" in x]) <= 24 else f"{len(log)} pieces of the map for one window"
    ),
)
maps(
    "a place",
    [],
    "wait .5; type Taj; key enter; wait 1.5",
    lines("Taj Mahal", "Dharmapuri, Agra", "Route to it"),
    asks(r"GET /search\?format=jsonv2.*q=Taj&"),
    check=lambda h, s: (
        None
        if re.search(r"view 27\.17\d* 78\.04\d* 1[4-7] ", open(f"{h}/.config/aura/maps").read())
        else "the map is not there"
    ),
)
maps("nothing is asked while typing", [], "wait .5; type Taj; wait 1", None, asks(no=["/search"]))
maps(
    "coordinates need no server",
    [],
    "wait .5; type 28°36'50\"N 77°12'32\"E; key enter; wait .6",
    lines("28.61389, 77.20889"),
    asks(no=["/search"]),
)
maps(
    "a link with a place",
    ["https://www.openstreetmap.org/#map=15/48.85660/2.35220"],
    "wait .6",
    lines("48.85660, 2.35220"),
    asks(no=["/search"]),
)
maps("no such place", ["Atlantis"], "wait 1", lines("Nothing was found"))
maps(
    "what is here",
    ["27.1751,78.0421"],
    "wait .5; click @What is here?; wait 1",
    lines("Taj Mahal", "27.17510, 78.04210"),
    asks(r"/reverse\?.*lat=27\.175100&lon=78\.042100"),
)
maps(
    "places nearby",
    ["27.1751,78.0421"],
    "wait 1; click @Close; click @Restaurants; wait 1",
    lines("Joney's Place", "Restaurant · Taj East Gate Road", "Restaurants · 3"),
    asks(r'POST /near data=\[out:json\].*amenity~"\^\(restaurant'),
)
maps(
    "a route from the command line",
    ["--from", "Agra", "--to", "Delhi", "--by", "bicycle"],
    "wait 2.5",
    lines("178 km", "over NH 19", "Turn left onto Mahatma Gandhi", "exit onto Ring Road", "You are there, on the left"),
    asks(r"/routed-bike/route/v1/driving/78\.0098\d*,27\.175\d*;77\.209\d*,28\.6139"),
)
maps(
    "a route by hand",
    [],
    "wait .5; click @Route; click @From: a place or an address; type Agra Fort; key enter; wait .8; click 150 275; wait .3; click @To: a place or an address; type Delhi; key enter; wait .8; click 150 275; wait 1",
    lines("Station Road", "over NH 19"),
    asks(r"/routed-car/.*78\.0211\d*,27\.1795\d*;77\.209"),
)
maps(
    "a stop on the way",
    ["--from", "Agra", "--to", "Delhi"],
    "wait 2.5; right 800 420; wait .2; click @Stop here on the way; wait 1",
    lines("Save GPX"),
    asks(r"driving/[\d.,]+;[\d.,]+;[\d.,]+\?"),
)
maps(
    "a route becomes a file",
    ["--from", "Agra", "--to", "Delhi"],
    "wait 2.5; click @Save GPX; wait .5; type way.gpx; key enter; wait .6",
    None,
    check=lambda h, s: next(
        (
            f"{len(re.findall('<trkpt', t))} points"
            if len(re.findall("<trkpt", t)) != 41 or "Agra – Delhi" not in t
            else None
            for r, d, f in os.walk(h)
            for n in f
            if n == "way.gpx"
            for t in [open(f"{r}/{n}").read()]
        ),
        "no file",
    ),
)
maps(
    "a recorded way",
    ["walk.gpx"],
    "wait 1; click @Close the list",
    lines("walk.gpx", "2.0 km · 40 m upwards"),
    files={"walk.gpx": GPX},
)
maps("the places of a file", ["walk.gpx"], "wait 1", lines("Tea &lt;stall&gt;", "Good tea"), files={"walk.gpx": GPX})
maps(
    "a broken file",
    ["walk.gpx"],
    "wait .6",
    lines("There is no way and no place in this file."),
    files={"walk.gpx": b"<gpx><trkpt lat='x' lon=>\0\xff" * 50},
)
maps(
    "places are kept",
    ["Taj"],
    "wait 1; click @Save; wait .3",
    lines("Saved", "Rename"),
    check=lambda h, s: (
        None
        if "saved\t27.1751000\t78.0421000\tstar\tTaj Mahal\t" in open(f"{h}/.config/aura/maps").read()
        else open(f"{h}/.config/aura/maps").read()
    ),
)
maps(
    "measuring",
    ["27.1751,78.0421"],
    "wait .6; click @ruler|; click 600 200; click 800 200; click 800 400; wait .2",
    lines("area", "m²"),
)
maps(
    "other maps and the dark one",
    ["27.1751,78.0421"],
    "wait .8; click 800 420; key s; key d; wait 1",
    lines("© OpenTopoMap", "layers|Mountains"),
    check=lambda h, s: (
        None
        if re.search(r"^view \S+ \S+ \d+ 1 1 ", open(f"{h}/.config/aura/maps").read())
        else "the choice is not kept"
    ),
)
maps(
    "the picture of a map",
    ["27.1751,78.0421"],
    "wait 1.2; key ctrl+s; wait .5; type city.png; key enter; wait .8",
    None,
    check=lambda h, s: next(
        (
            None
            if Image.open(f"{r}/{n}").convert("RGB").getpixel((30, 30))
            in ((242, 239, 233), (255, 255, 255), (252, 214, 164), (208, 200, 192), (170, 211, 223))
            else "other colours"
            for r, d, f in os.walk(h)
            for n in f
            if n == "city.png"
        ),
        "no file",
    ),
)
maps("no connection", ["27.1751,78.0421"], "wait 1.5", lines("The map cannot be loaded now"), fail={"/tile": 503})
maps("the server says no", ["Taj"], "wait 1", lines("too much to do"), fail={"/search": 429})
maps(
    "pieces are kept on the disk",
    ["27.1751,78.0421"],
    "wait 1.5",
    None,
    check=lambda h, s: (
        None
        if len([1 for r, d, f in os.walk(f"{h}/.cache/maps/std") for n in f if n.endswith(".png")]) >= 9
        else "nothing is kept"
    ),
)
maps(
    "nobody learns who asks",
    ["Taj"],
    "wait 1",
    None,
    check=lambda h, s: next(
        (
            f"{k}: {v}"
            for x in s.heads
            for k, v in x.items()
            if k not in ("host", "accept", "accept-encoding", "accept-language", "connection")
            and (k, v) != ("user-agent", "VectraMaps/1.1 (VectraOS)")
        ),
        None,
    ),
)
