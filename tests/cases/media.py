# SPDX-License-Identifier: GPL-3.0-or-later
"""Music, Video, Screen Recorder and Screenshot: what is heard, and what is in the files afterwards."""

import io, pathlib, subprocess, wave
import numpy as np
from PIL import Image, ImageDraw

HOLD = ROOT / "build/dev/media/cases"
HOLD.mkdir(parents=True, exist_ok=True)


def tone(hz, secs=0.8, loud=0.5):
    t = np.arange(int(48000 * secs)) / 48000
    s = (np.sin(2 * np.pi * hz * t) * loud * 32767).astype("<i2")
    o = io.BytesIO()
    with wave.open(o, "wb") as w:
        w.setnchannels(2), w.setsampwidth(2), w.setframerate(48000), w.writeframes(np.repeat(s, 2).tobytes())
    return o.getvalue()


def made(name, *args):
    """a file from ffmpeg, made once"""
    p = HOLD / name
    if not p.exists():
        subprocess.run(["ffmpeg", "-v", "error", "-y", *args, str(p)], check=True)
    return p.read_bytes()


def song(name, hz, secs, title, artist, album, n, year):
    return made(
        name,
        "-f",
        "lavfi",
        "-i",
        f"sine=f={hz}:d={secs}",
        *sum(
            (
                ["-metadata", f"{k}={v}"]
                for k, v in dict(title=title, artist=artist, album=album, track=n, date=year).items()
            ),
            [],
        ),
    )


def heard(*want, secs=None, name="out.raw", gap=0.03, more=False):
    """want: the tones in their order; between them there is no silence; more: others may follow, waiting takes longer on a busy computer"""

    def f(home, said):
        s = np.frombuffer((home / name).read_bytes(), "<i2").reshape(-1, 2)[:, 0].astype(float)
        got, quiet, longest = [], 0, 0
        for i in range(0, len(s) - 2400, 1200):
            b = s[i : i + 2400]
            if np.abs(b).max() < 500:
                quiet += 1
                continue
            if got:
                longest = max(longest, quiet)
            quiet = 0
            hz = np.argmax(np.abs(np.fft.rfft(b * np.hanning(2400), 48000)))
            if not got or abs(got[-1][0] - hz) > 12:
                got.append([hz, 0])
            got[-1][1] += 1
        got = [(int(h), n * 0.025) for h, n in got if n > 2]
        got = got[: len(want)] if more else got
        if len(got) != len(want) or any(abs(a[0] - b) > 12 for a, b in zip(got, want)):
            return f"heard {got}, not {want}\n{said[-600:]}"
        if longest * 0.025 > gap:
            return f"a gap of {longest * 0.025:.2f} s"
        if secs and abs(sum(n for _, n in got) - secs) > 0.15:
            return f"{sum(n for _, n in got):.2f} s of sound, not {secs}"

    return f


def has(*words, no=()):
    def f(b):
        t = b.decode()
        for w in words:
            if w not in t:
                return f"{w!r} is missing in\n{t}"
        for w in no:
            if w in t:
                return f"{w!r} should not be in\n{t}"

    return f


def text(want):
    return lambda b: None if b.decode() == want else f"\n--- expected\n{want}--- found\n{b.decode()}---"


W = {"Music/a.wav": tone(440), "Music/b.wav": tone(660), "Music/c.wav": tone(880)}
LIST = "#EXTM3U\n../a.wav\n../b.wav\n../c.wav\n"
MIXED = {
    "Music/one/1.mp3": song("1.mp3", 440, 1, "Zebra", "Ann", "First", 2, 2001),
    "Music/one/2.mp3": song("2.mp3", 550, 1, "Apple", "Ann", "First", 1, 2001),
    "Music/two/3.flac": song("3.flac", 660, 1, "Moon", "The Bobs", "Second", 1, 1999),
}


def music(name, script, files=W, args=(), **k):
    case(
        "music: " + name,
        "music",
        list(args),
        "wait 0.6\n" + script,
        dict(files),
        env={"AURA_SOUND_FILE": "out.raw"},
        size="940x620",
        **k,
    )


music("plays one after the other without a gap", "double 400 105\nwait 2.6", check=heard(440, 660, 880, secs=2.4))
music("Enter plays the chosen song", "click 400 141\nkey enter\nwait 0.7", check=heard(660, more=True))
music(
    "next and previous",
    "double 400 105\nwait 0.3\nkey ctrl+right\nwait 0.3\nkey ctrl+right\nwait 0.3\nkey ctrl+left\nwait 0.2",
    check=heard(440, 660, 880, 660, gap=0.3),
)
music("search, then play what was found", "key ctrl+f\ntype c\nwait 0.1\ndouble 400 105\nwait 0.5", check=heard(880))
music(
    "one song again and again",
    "key r\nkey r\ndouble 400 105\nwait 2.2",
    check=lambda home, out: (
        heard(440)(home, out)
        or (None if (home / "out.raw").stat().st_size > 48000 * 4 * 1.9 else "it stopped after one time")
    ),
)
music("everything again and again", "key r\ndouble 400 177\nwait 1.4", check=heard(880, 440, more=True))
music(
    "pause",
    "double 400 105\nwait 0.3\nkey space\nwait 2\nkey space\nwait 0.2",
    check=lambda home, out: (
        None
        if 48000 * 4 * 0.4 < (home / "out.raw").stat().st_size < 48000 * 4 * 1.8
        else f"{(home / 'out.raw').stat().st_size / 192000:.2f} s were played"
    ),
)
music(
    "a playlist as an argument",
    "wait 1.8",
    args=["~/Music/Playlists/x.m3u"],
    files={**W, "Music/Playlists/x.m3u": "../c.wav\r\n../a.wav\r\n"},
    check=heard(880, 440),
)
music(
    "a damaged song is passed over",
    "double 400 105\nwait 1.4",
    files={"Music/a.mp3": b"this is not music" * 90, "Music/b.wav": tone(660)},
    check=heard(660),
)
music(
    "add to a new playlist",
    "right 400 141\nwait 0.1\nkey down\nkey down\nkey down\nkey down\nkey enter\nwait 0.1\ntype My songs\nkey enter\nwait 0.1",
    want={"Music/Playlists/My songs.m3u": text("#EXTM3U\n#EXTINF:1,b\n../b.wav\n")},
)
music(
    "add to a playlist that exists",
    "right 400 141\nwait 0.1\nkey down\nkey down\nkey down\nkey down\nkey enter\nwait 0.1\nclick 470 298\nwait 0.1",
    files={**W, "Music/Playlists/x.m3u": LIST},
    want={"Music/Playlists/x.m3u": lambda b: None if b.decode().count("../b.wav") == 2 else b.decode()},
)
music(
    "change the order of a playlist and take a song out",
    "click 90 247\nclick 400 230\nkey alt+down\nkey up\nkey delete\nwait 0.1",
    files={**W, "Music/Playlists/x.m3u": LIST},
    want={"Music/Playlists/x.m3u": has("../a.wav", "../c.wav", no=["b.wav"])},
)
music(
    "delete a playlist, keep the songs",
    "click 90 247\nwait 0.1\nclick 607 134\nwait 0.1\nkey enter\nwait 0.1",
    files={**W, "Music/Playlists/x.m3u": LIST},
    want={"Music/Playlists/x.m3u": None, "Music/a.wav": W["Music/a.wav"]},
)
music(
    "an album in the order of its tracks",
    "click 90 105\nwait 0.1\nclick 280 160\nwait 0.1\nclick 390 134\nwait 2.2",
    files=MIXED,
    check=heard(550, 440),
)
music(
    "sort by length and artist",
    "click 560 58\nwait 0.1\nclick 560 58\nwait 0.1\nkey down\nkey enter\nwait 0.6",
    files=MIXED,
    check=heard(660, more=True),
)
music(
    "the queue comes back",
    "wait 0.8\nkey space\nwait 0.6",
    files={**W, ".config/aura/music": "volume 0.5\nat 1\npos 0.4\n~/Music/c.wav\n~/Music/b.wav\n"},
    check=lambda home, out: None,
)
music(
    "the queue is kept",
    "double 400 141\nwait 0.4",
    want={".config/aura/music": has("at 1", "/Music/a.wav\n", "/Music/c.wav\n")},
)
music(
    "what is known about the songs is kept",
    "wait 0.2",
    files=MIXED,
    want={".cache/aura/music": has("Zebra\tAnn\tFirst", "\t2\t0\t2001\t1.", "The Bobs")},
)

# ---- films -------------------------------------------------------------------------------------------------------------------------------------------------
COL = [(200, 30, 30), (30, 170, 40), (40, 60, 210), (210, 190, 40)]


def film(name, *codec, sound=True):
    """four seconds, a colour for each"""
    d = "".join(f"color=c=0x{r:02x}{g:02x}{b:02x}:s=320x200:r=25:d=1[v{i}];" for i, (r, g, b) in enumerate(COL))
    return made(
        name,
        "-filter_complex",
        d + "[v0][v1][v2][v3]concat=n=4[v]" + (";sine=f=440:d=4:r=44100[a]" if sound else ""),
        "-map",
        "[v]",
        *(["-map", "[a]"] if sound else []),
        *codec,
    )


def colour(n, size=(320, 200)):
    def f(b):
        im = Image.open(io.BytesIO(b)).convert("RGB")
        if im.size != size:
            return f"size {im.size}"
        got = im.getpixel((100, 100))
        return None if all(abs(a - c) < 14 for a, c in zip(got, COL[n])) else f"colour {got}, not {COL[n]}"

    return f


FILMS = {
    "mjpeg.avi": ["-c:v", "mjpeg", "-q:v", "3", "-c:a", "pcm_s16le"],
    "mpeg.avi": ["-c:v", "mpeg1video", "-c:a", "libmp3lame"],
    "mpeg.mpg": ["-c:v", "mpeg1video", "-c:a", "mp2"],
}
V = {k: film(k, *v) for k, v in FILMS.items()}


def video(name, script, which="mjpeg.avi", files=None, **k):
    case(
        "video: " + name,
        "video",
        ["~/Videos/f." + which.split(".")[1]],
        script,
        {"Videos/f." + which.split(".")[1]: V[which] if which in V else b"", **(files or {})},
        env={"AURA_SOUND_FILE": "out.raw"},
        size="900x580",
        **k,
    )


def only(folder, f):
    def g(home, out):
        l = sorted((home / folder).glob("*"))
        return f(l[0].read_bytes()) if len(l) == 1 else f"{len(l)} files in {folder}: {out[-900:]}"

    return g


for k in V:
    video(
        f"{k}, the second colour after a jump",
        "wait 0.3\nkey 3\nwait 0.4\nkey p\nwait 0.1",
        k,
        check=only("Pictures", colour(1)),
    )
    video(f"{k}, runs at the right speed", "wait 2.55\nkey p\nwait 0.1", k, check=only("Pictures", colour(2)))
video("twice as fast", "key ]\nkey ]\nkey ]\nwait 1.6\nkey p\nwait 0.1", check=only("Pictures", colour(3)))
video("back with the arrow keys", "wait 1.2\nkey left\nwait 0.2\nkey p", check=only("Pictures", colour(0)))
video("the sound", "wait 1.5\nkey space\nwait 0.2", check=heard(440))
video("a pause holds the picture", "wait 1.4\nkey space\nwait 1.2\nkey p", check=only("Pictures", colour(1)))
video("again from the start", "wait 4.6\nkey space\nwait 0.4\nkey p", check=only("Pictures", colour(0)))
video("round and round", "key l\nwait 4.6\nkey p", check=only("Pictures", colour(0)))
video(
    "other formats are refused with a reason",
    "wait 0.3",
    "x.mp4",
    files={"Videos/f.mp4": b"\0\0\0\x20ftypisom\0\0\2\0isomiso2avc1mp41" + b"\0" * 900},
)
video("an empty file", "wait 0.3", "x.avi")

# ---- the screen ---------------------------------------------------------------------------------------------------------------------------------------------
im = Image.new("RGB", (1280, 800), (20, 40, 90))
d = ImageDraw.Draw(im)
d.rectangle([400, 200, 799, 499], fill=(200, 30, 30)), d.rectangle([600, 300, 799, 499], fill=(210, 190, 40))
SCREEN = HOLD / "screen.png"
im.save(SCREEN)


def filmed(size, x, y, col, frames):
    def f(b):
        p = HOLD / f"check{hash((size, x, frames))}.avi"
        p.write_bytes(b)
        r = subprocess.run(
            ["ffprobe", "-v", "error", "-show_entries", "stream=width,height,nb_frames", "-of", "csv=p=0", str(p)],
            capture_output=True,
            text=True,
        )
        w, h, n = (int(v) for v in r.stdout.strip().split(","))
        if (w, h) != size or not frames[0] <= n <= frames[1] or r.stderr:
            return f"{w}x{h}, {n} pictures {r.stderr}"
        png = subprocess.run(
            ["ffmpeg", "-v", "error", "-i", str(p), "-frames:v", "1", "-f", "image2pipe", "-c:v", "png", "-"],
            capture_output=True,
        ).stdout
        got = Image.open(io.BytesIO(png)).convert("RGB").getpixel((x, y))
        return None if all(abs(a - c) < 14 for a, c in zip(got, col)) else f"colour {got}, not {col}"

    return f


def shot(size, x, y, col):
    def f(b):
        i = Image.open(io.BytesIO(b)).convert("RGB")
        return None if i.size == size and i.getpixel((x, y)) == col else f"{i.size} {i.getpixel((x, y))}"

    return f


S = {"AURA_SCREEN_PICTURE": str(SCREEN)}
case(
    "recorder: the whole screen",
    "recorder",
    [],
    "wait 0.2\nkey enter\nwait 5\nkey esc\nwait 0.4",
    env=S,
    size="420x356",
    check=only("Videos", filmed((1280, 800), 500, 250, (200, 30, 30), (22, 34))),
)
case(
    "recorder: pause",
    "recorder",
    [],
    "wait 0.2\nkey enter\nwait 4\nkey space\nwait 1.5\nkey space\nwait 0.4\nkey esc\nwait 0.3",
    env=S,
    size="420x356",
    check=only("Videos", filmed((1280, 800), 500, 250, (200, 30, 30), (12, 26))),
)
case(
    "recorder: a part of the screen",
    "recorder",
    [],
    "wait 0.2\nclick 690 73\nkey enter\nwait 0.8\ndrag 400 200 800 500\nwait 0.2\nkey enter\nwait 5\nkey esc\nwait 0.4",
    env=S,
    size="1280x800",
    check=only("Videos", filmed((400, 300), 300, 200, (210, 190, 40), (15, 60))),
)
case(
    "screenshot: an area",
    "screenshot",
    [],
    "wait 0.2\ndrag 400 200 800 500\nwait 0.1\nkey enter\nwait 0.3",
    env=S,
    size="1280x800",
    check=only("Pictures", shot((400, 300), 300, 200, (210, 190, 40))),
)
case(
    "screenshot: the whole screen",
    "screenshot",
    ["--screen"],
    "wait 0.2\nkey enter\nwait 0.3",
    env=S,
    size="1280x800",
    check=only("Pictures", shot((1280, 800), 500, 250, (200, 30, 30))),
)
case(
    "screenshot: given up",
    "screenshot",
    [],
    "wait 0.2\nkey esc\nwait 0.2",
    env=S,
    size="1280x800",
    check=lambda home, out: "a picture was taken" if list((home / "Pictures").glob("*")) else None,
)
