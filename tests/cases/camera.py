# SPDX-License-Identifier: GPL-3.0-or-later
"""Camera, with the make-believe camera of tests/camera_host.c: a red, a green and a blue third, 440 Hz in the microphone."""

import io, json, pathlib, subprocess
import numpy as np
from PIL import Image

RED, GREEN, BLUE = (200, 30, 30), (30, 170, 40), (40, 60, 210)


def near(got, want):
    return all(abs(a - b) < 16 for a, b in zip(got, want))


def thirds(im, size, order=(RED, GREEN, BLUE)):
    if im.size != size:
        return f"size {im.size}"
    got = [im.getpixel((size[0] * k // 6, size[1] // 3)) for k in (1, 3, 5)]
    return None if all(near(g, w) for g, w in zip(got, order)) else f"colours {got}"


def one(home, out, folder, n=1):
    l = sorted((home / folder).glob("*"))
    return (l, None) if len(l) == n else (l, f"{len(l)} files in {folder}, not {n}\n{out[-900:]}")


def photo(size, n=1, seen=(BLUE, GREEN, RED)):
    """n photos that are the right way round; in the window everything is mirrored"""

    def f(home, out):
        l, bad = one(home, out, "Pictures", n)
        if bad:
            return bad
        for p in l:
            b = p.read_bytes()
            bad = thirds(Image.open(io.BytesIO(b)).convert("RGB"), size)
            if bad or not p.name.startswith("Photo 20") or b"\xff\xc4" not in b:
                return bad or f"{p.name}, or it has no Huffman tables"
        w = Image.open(home / "out.png").convert("RGB")
        got = [w.getpixel((w.width * k // 6, 200)) for k in (1, 3, 5)]
        return None if not seen or all(near(g, s) for g, s in zip(got, seen)) else f"the window shows {got}"

    return f


def filmed(size, secs, fps=30, sound=True):
    def f(home, out):
        l, bad = one(home, out, "Videos")
        if bad:
            return bad
        r = subprocess.run(
            [
                "ffprobe",
                "-v",
                "error",
                "-count_frames",
                "-show_entries",
                "stream=codec_type,width,height,nb_read_frames,r_frame_rate",
                "-of",
                "json",
                str(l[0]),
            ],
            capture_output=True,
            text=True,
        )
        s = {x["codec_type"]: x for x in json.loads(r.stdout)["streams"]}
        n = int(s["video"]["nb_read_frames"])
        if (
            r.stderr
            or (s["video"]["width"], s["video"]["height"]) != size
            or s["video"]["r_frame_rate"] != f"{fps}/1"
            or not secs[0] * fps <= n <= secs[1] * fps
            or ("audio" in s) != sound
        ):
            return f"{r.stdout} {r.stderr}"
        for at in (0, n - 1):
            png = subprocess.run(
                [
                    "ffmpeg",
                    "-v",
                    "error",
                    "-i",
                    str(l[0]),
                    "-vf",
                    f"select=eq(n\\,{at})",
                    "-frames:v",
                    "1",
                    "-f",
                    "image2pipe",
                    "-c:v",
                    "png",
                    "-",
                ],
                capture_output=True,
            ).stdout
            bad = thirds(Image.open(io.BytesIO(png)).convert("RGB"), size)
            if bad:
                return f"picture {at}: {bad}"
        if sound:
            a = np.frombuffer(
                subprocess.run(
                    ["ffmpeg", "-v", "error", "-i", str(l[0]), "-f", "s16le", "-ac", "1", "-ar", "48000", "-"],
                    capture_output=True,
                ).stdout,
                "<i2",
            ).astype(float)
            hz = np.argmax(np.abs(np.fft.rfft(a * np.hanning(len(a))))) * 48000 / len(a)
            quiet = np.mean([np.abs(a[i : i + 480]).max() < 3000 for i in range(0, len(a) - 480, 480)])
            if abs(hz - 440) > 4 or abs(len(a) / 48000 - n / fps) > 0.05 or quiet > 0.12:
                return (
                    f"{hz:.0f} Hz, {len(a) / 48000:.2f} s of sound for {n / fps:.2f} s of pictures, {quiet:.0%} silent"
                )

    return f


def camera(name, kind, script, check=None, **k):
    case("camera: " + name, "camera", [], script, env={"AURA_CAMERA": kind} if kind else {}, check=check, **k)


CONF = ".config/aura/camera"
camera("a photo", "jpeg", "wait 1.3\nkey space\nwait 0.7", photo((1280, 720)), said=["camera 0: 1280 x 720"])
camera(
    "three photos within a second have names of their own",
    "jpeg",
    "wait 1.3\nkey space\nwait 0.4\nkey space\nwait 0.4\nclick 500 596\nwait 0.6",
    photo((1280, 720), 3),
)
camera("a photo in YUYV", "yuyv", "wait 0.8\nkey space\nwait 0.5", photo((320, 240)))
camera("a photo in NV12", "nv12", "wait 0.8\nkey space\nwait 0.5", photo((320, 240)))
camera(
    "the timer",
    "jpeg",
    "wait 1.2\nkey t\nkey space\nwait 2.4\nshot ~/before.png\nwait 1.4",
    photo((1280, 720)),
    want={CONF: lambda b: None if b"timer 1\n" in b else b.decode()},
)
camera(
    "the timer, given up",
    "jpeg",
    "wait 1.2\nkey t\nkey space\nwait 1\nkey esc\nwait 2.8",
    lambda home, out: one(home, out, "Pictures", 0)[1],
)
camera("a film", "jpeg", "wait 1.3\nkey v\nkey space\nwait 2.5\nkey space\nwait 0.8", filmed((1280, 720), (2, 3.2)))
camera(
    "a film in YUYV", "yuyv", "wait 1\nkey v\nkey space\nwait 2.5\nkey space\nwait 0.6", filmed((320, 240), (2, 3.2))
)
camera(
    "a film of a slow size stays as long as it was",
    "jpeg",
    "wait 1.6\nkey v\nkey space\nwait 2.5\nkey space\nwait 0.8",
    filmed((1920, 1080), (2, 3.4), 15),
    files={CONF: "size 1920 1080\n"},
)
camera(
    "a film without a microphone",
    "jpeg mute",
    "wait 1.2\nkey v\nkey space\nwait 1.5\nkey space\nwait 0.6",
    filmed((1280, 720), (1, 2.2), sound=False),
)
camera(
    "a film without sound, because it is switched off",
    "jpeg",
    "wait 1.2\nkey v\nkey space\nwait 1.5\nkey space\nwait 0.6",
    filmed((1280, 720), (1, 2.2), sound=False),
    files={CONF: "sound 0\n"},
)
camera(
    "the window is closed while it films", "jpeg", "wait 1.2\nkey v\nkey space\nwait 1.5", filmed((1280, 720), (1, 2.2))
)
camera(
    "the camera is pulled out while it films",
    "jpeg pulled",
    "wait 0.8\nkey v\nkey space\nwait 2.4",
    filmed((1280, 720), (0.3, 1.3)),
)
camera("another program has it at first", "jpeg busy", "wait 3.4\nkey space\nwait 0.8", photo((1280, 720)))
camera("plugged in later", "jpeg late", "wait 3.4\nkey space\nwait 0.8", photo((1280, 720)))
camera("a slow USB port", "jpeg slow", "wait 1.2\nkey space\nwait 0.6", photo((640, 360)), said=["camera 0: 640 x 360"])
camera(
    "no camera",
    "",
    "wait 0.4\nkey space\nkey t\nkey v\nkey space\nwait 0.4",
    lambda home, out: one(home, out, "Pictures", 0)[1],
)
camera(
    "another size",
    "jpeg",
    "wait 1.2\nkey a\nclick 864 121\nwait 0.1\nkey down\nkey enter\nwait 0.8\nkey a\nkey space\nwait 0.6",
    photo((640, 360)),
    said=["camera 0: 1280 x 720", "camera 0: 640 x 360"],
    want={CONF: lambda b: None if b"size 640 360\n" in b else b.decode()},
)
camera(
    "as it was left",
    "jpeg",
    "wait 1\nkey space\nwait 0.6",
    photo((640, 360), seen=(RED, GREEN, BLUE)),
    files={CONF: "mirror 0\nsize 640 360\nname Test Camera\n"},
    said=["camera 0: 640 x 360"],
)
camera("brightness", "jpeg", "wait 1.2\nkey a\nwait 0.1\nclick 930 360\nwait 0.4", said=["camera 0: control 0 is 38"])
camera(
    "exposure by hand",
    "jpeg",
    "wait 1.2\nkey a\nwait 0.1\nclick 963 305\nwait 0.3\nclick 930 336\nwait 0.4",
    said=["camera 0: control 11 is 0", "camera 0: control 12 is 16"],
)
camera(
    "two cameras",
    "jpeg two",
    "wait 1.2\nclick 500 20\nwait 0.1\nkey down\nkey down\nkey enter\nwait 1.2\nkey space\nwait 0.6",
    photo((1280, 720)),
    said=["camera 0: 1280 x 720", "camera 1: 1280 x 720"],
    want={CONF: lambda b: None if b"name Second Camera\n" in b else b.decode()},
)
camera(
    "the second one again", "jpeg two", "wait 1.2", files={CONF: "name Second Camera\n"}, said=["camera 1: 1280 x 720"]
)
camera(
    "opens the last photo of earlier days",
    "",
    "wait 0.6\nclick 44 596\nwait 0.2",
    files={
        "Pictures/Photo 2026-01-01 10.00.00.jpg": (
            lambda o: (Image.new("RGB", (64, 48), "#1080f0").save(o, "JPEG"), o.getvalue())[1]
        )(io.BytesIO())
    },
    said=["launch: images", "Photo 2026-01-01 10.00.00.jpg"],
)
camera(
    "photos cannot be written",
    "jpeg",
    "wait 1.2\nkey space\nwait 0.5",
    lambda home, out: None if (home / "Pictures").read_text() == "x" else "?",
    files={"Pictures": "x"},
)
