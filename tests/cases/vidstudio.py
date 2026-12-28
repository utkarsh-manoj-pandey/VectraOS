# SPDX-License-Identifier: GPL-3.0-or-later
"""Vectra Video Studio: films are made of a drawn picture and a tone, cut and joined, and read again."""

import io
import math
import os
import shlex
import struct
import subprocess
from PIL import Image, ImageDraw

ENV = {
    **os.environ,
    "AURA_SHARE": f"{ROOT}/build/share",
    "AURA_EXTRA": f"{ROOT}/build/extra",
    "ASAN_OPTIONS": "detect_leaks=0",
}
EXTRA = {"AURA_EXTRA": f"{ROOT}/build/extra"}
V = f"{ROOT}/build/host/vapps"


def pic(a, b, w=160, h=90):
    im = Image.new("RGB", (w, h), a)
    ImageDraw.Draw(im).rectangle([0, 0, w // 2 - 1, h // 2 - 1], fill=b)
    o = io.BytesIO()
    im.save(o, "PNG")
    return o.getvalue()


def tone(hz=500, secs=3, rate=48000):
    d = b"".join(struct.pack("<h", int(9000 * math.sin(2 * math.pi * hz * i / rate))) for i in range(int(rate * secs)))
    return (
        b"RIFF"
        + struct.pack(
            "<I4s4sIHHIIHH4sI", 36 + len(d), b"WAVE", b"fmt ", 16, 1, 1, rate, rate * 2, 2, 16, b"data", len(d)
        )
        + d
    )


FILES = {
    "red.png": pic((200, 40, 40), (250, 230, 60)),
    "blue.png": pic((30, 60, 200), (60, 200, 90)),
    "tone.wav": tone(),
}


def info(home, name):
    return subprocess.run([V, "vidstudio", "--info", f"{home}/{name}"], env=ENV, capture_output=True, text=True).stdout


def looks(home, name, at, size=None, near=22, **px):
    """the picture of a film at a moment: pX_Y=(r, g, b), in parts of 100"""
    out = f"{home}/seen.png"
    r = subprocess.run(
        [V, "vidstudio", "--picture", str(at), "--out", out, f"{home}/{name}"], env=ENV, capture_output=True, text=True
    )
    if r.returncode:
        return r.stderr
    im = Image.open(out).convert("RGB")
    if size and im.size != size:
        return f"{name}: {im.size}, not {size}"
    for k, want in px.items():
        x, y = (int(v) for v in k[1:].split("_"))
        got = im.getpixel((im.width * x // 100, im.height * y // 100))
        if any(abs(a - b) > near for a, b in zip(got, want)):
            return f"{name} at {at} s: {k} is {got}, not {want}"


def every(*checks):
    def f(home, out):
        for c in checks:
            e = c(home)
            if e:
                return e

    return f


RED, YELLOW, BLUE, GREEN = (200, 40, 40), (250, 230, 60), (30, 60, 200), (60, 200, 90)
has = lambda name, *w: (
    lambda h: next((f"{name}: no “{x}” in {info(h, name)}" for x in w if x not in info(h, name)), None)
)
at = lambda *a, **k: lambda h: looks(h, *a, **k)


def words(name, args, *checks, **k):
    case(
        "vidstudio command: " + name,
        "vidstudio",
        shlex.split(args),
        "",
        files=FILES,
        check=every(*checks),
        limit=100,
        env=EXTRA,
        **k,
    )


words(
    "a picture becomes an MP4 film",
    "--to mp4 --out a.mp4 red.png",
    has("a.mp4", "0:05.00", "H.264", "160 × 90"),
    at("a.mp4", 2, (160, 90), p75_75=RED, p25_25=YELLOW),
)
words(
    "two files one after another",
    "--to mkv --out a.mkv red.png blue.png",
    has("a.mkv", "0:10.0"),
    at("a.mkv", 4, p75_75=RED),
    at("a.mkv", 6, p75_75=BLUE, p25_25=GREEN),
)
words(
    "a crossfade makes it shorter",
    "--to mp4 --fade 2 --out a.mp4 red.png blue.png",
    has("a.mp4", "0:08.00"),
    at("a.mp4", 4, p75_75=(115, 50, 120), near=30),
)
words(
    "only a part, and faster",
    "--to mov --from 1 --until 0:03 --speed 2 --out a.mov red.png",
    has("a.mov", "0:01.5"),
    ends=0,
)
words(
    "another size",
    "--to avi --size 320x240 --out a.avi red.png",
    has("a.avi", "320 × 240", "Motion JPEG"),
    at("a.avi", 1, (320, 240), p75_70=RED, p50_3=(0, 0, 0)),
)
words(
    "turned to the right",
    "--to mp4 --turn right --out a.mp4 red.png",
    at("a.mp4", 1, (90, 160), p75_25=YELLOW, p25_75=RED),
)
words("mirrored", "--to mp4 --mirror --out a.mp4 red.png", at("a.mp4", 1, p75_25=YELLOW, p25_25=RED))
words(
    "a look",
    '--to mp4 --look "Black and white" --out a.mp4 blue.png',
    lambda h: (lambda e: e)(
        looks(h, "a.mp4", 1, near=14, p75_75=(62, 62, 62)) and looks(h, "a.mp4", 1, near=26, p75_75=(80, 80, 80))
    ),
)
words("a moving picture", "--to gif --until 1 --out a.gif red.png blue.png", has("a.gif", "GIF", "160 × 90"))
words("with music", "--to mp4 --music tone.wav --out a.mp4 red.png", has("a.mp4", "aac, 48 kHz"))
words("only the sound", "--to flac --out a.flac tone.wav", has("a.flac", "0:03.00", "flac, 48 kHz"))
words("sound at another speed", "--to wav --speed 0.5 --out a.wav tone.wav", has("a.wav", "0:06.0"))
words("sounds cannot become a film", "--to mp4 --out a.mp4 tone.wav", ends=1, said=["only sound"])
words("an unknown kind", "--to webm red.png", ends=1, said=["cannot be written", "mp4 mkv"])
words("no time", "--to mp4 --from x red.png", ends=1, said=["is no time"])
words("not over a file it is made of", "--to mp4 --out red.png red.png", ends=1, said=["cannot take the place"])


def window(name, script, *checks, files=("red.png", "blue.png"), **k):
    case(
        "vidstudio: " + name,
        "vidstudio",
        list(files),
        script,
        files=FILES,
        check=every(*checks),
        size="1240x800",
        limit=100,
        env=EXTRA,
        **k,
    )


WRITE = "; key ctrl+e; wait .2; type out; key enter; wait 24"
OUT = "Videos/out.mp4"
window(
    "films are written from the window", "wait 1" + WRITE, has(OUT, "0:10.00", "1920 × 1080"), at(OUT, 7, p75_75=BLUE)
)
window(
    "a cut and what is behind it goes",
    "wait 1; key home; key shift+right; key shift+right; key s; key delete; wait .2" + WRITE,
    has(OUT, "0:07.00"),
    at(OUT, 1, p75_75=RED),
    at(OUT, 3, p75_75=BLUE),
)
window(
    "undo brings it back",
    "wait 1; key home; key shift+right; key s; key delete; key ctrl+z; key ctrl+z; wait .2" + WRITE,
    has(OUT, "0:10.00"),
)
window(
    "a title over it",
    "wait 1; key home; click @Titles; click @In a box; wait .4" + WRITE,
    at(OUT, 2, p44_50=(255, 197, 61)),
    has(OUT, "0:10"),
)
window(
    "a look for a clip",
    "wait 1; click @Look; wait 1.5; click @Old film; wait .2" + WRITE,
    at(OUT, 1, p75_75=RED),
    lambda h: None if looks(h, OUT, 7, p75_75=BLUE) else "the second clip has no look",
)
window(
    "how one goes over into the next",
    "wait 1; click @Change 1; wait .2; click @Via black; wait .3; key space" + WRITE,
    has(OUT, "0:09.00"),
    at(OUT, 4.5, p75_75=(0, 0, 0)),
)
window(
    "saved as a project and opened again",
    "wait 1; key home; key t; wait .3; key ctrl+s; wait .5; type film; key enter; wait .7",
    lambda h: None if os.path.exists(f"{h}/Videos/film.vvs") else "no project",
    lambda h: None if "text Title" in open(f"{h}/Videos/film.vvs").read() else "no title",
    lambda h: (
        subprocess.run(
            [V, "vidstudio", "--to", "mp4", "--size", "320x180", "--out", f"{h}/b.mp4", f"{h}/Videos/film.vvs"],
            env=ENV,
            capture_output=True,
            text=True,
        ).stderr
        or None
    ),
    has("b.mp4", "0:10.00", "320 × 180"),
)
window(
    "closed while it writes: nothing is left",
    "wait 1; key ctrl+e; wait .2; type out; key enter; wait 1",
    lambda h: "a broken file" if os.path.exists(f"{h}/{OUT}") else None,
)
window(
    "a moment as a picture",
    "wait 1; key home; key p; wait 1",
    lambda h: None if Image.open(f"{h}/Pictures/Film.png").size == (1920, 1080) else "wrong size",
)
window("the sound lies under the film", "wait 1" + WRITE, has(OUT, "aac"), files=("red.png", "tone.wav"))
case(
    "vidstudio: a broken project",
    "vidstudio",
    ["x.vvs"],
    "wait .5; list list.txt",
    files={
        "x.vvs": b"vectra-video 1\nfilm 9999999 -4 0 0 zz 1 1 1\nclip 0 7 nan 1e99 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\nitem 3 -8 1 1 1 1 1 1\nlook 99999 aabb\n"
        + b"clip " * 5000
    },
    size="1000x700",
    want={"list.txt": lambda b: None if b else "no window"},
)
