#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Songs and films made with ffmpeg, decoded with the code of VectraOS (tests/media_host.c) and compared: pitch, length, jumps, pictures.

python3 tests/media.py          needs ffmpeg, numpy and Pillow; the files stay in build/dev/media
"""

import concurrent.futures as cf, os, pathlib, subprocess, sys
import numpy as np
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parent.parent
D = ROOT / "build/dev/media"
D.mkdir(parents=True, exist_ok=True)
HOST = str(ROOT / "build/dev/media_host")
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0", AURA_SHARE=str(ROOT / "build/share"))
CHIRP = "aevalsrc='0.5*sin(2*PI*(300+50*floor(t))*t)|0.3*sin(2*PI*1000*t)':s={r}:d=6"  # left: 300 Hz, 350 Hz ... a step every second; right: 1000 Hz
bad = []


def ff(out, *a):
    if not (D / out).exists():
        subprocess.run(["ffmpeg", "-v", "error", "-y", *a, str(D / out)], check=True)


def run(*a):
    r = subprocess.run(
        [HOST, *map(str, a)], env=ENV, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    if "ERROR" in r.stderr or "runtime error" in r.stderr:
        bad.append(f"{a}: {r.stderr[-1500:]}")
    return r.stdout.strip()


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        bad.append(what)


def pitch(x):
    w = np.abs(np.fft.rfft(x * np.hanning(len(x)), 1 << 18))
    return np.argmax(w) * 48000 / (1 << 18)


def song(name, r, args, ch=2, tol=0.03):
    src = CHIRP.format(r=r) if ch == 2 else "aevalsrc='0.5*sin(2*PI*(300+50*floor(t))*t)':s=%d:d=6" % r
    ff(name, "-f", "lavfi", "-i", src, *args)
    raw = D / (name + ".raw")
    info = run("sound", D / name, raw)
    x = np.fromfile(raw, "<i2").reshape(-1, 2) / 32768
    e = []
    secs = float(info.split("|")[1])
    if abs(len(x) / 48000 - 6) > 0.06 or abs(secs - 6) > 0.06:
        e.append(f"length {len(x) / 48000:.3f}, says {secs}")
    for t in range(6):
        s = x[int((t + 0.2) * 48000) : int((t + 0.8) * 48000)]
        if abs(pitch(s[:, 0]) - (300 + 50 * t)) > 1:
            e.append(f"pitch in second {t}: {pitch(s[:, 0]):.1f}")
        if abs(np.sqrt(np.mean(s[:, 0] ** 2)) - 0.3536) > tol:
            e.append(f"loudness {np.sqrt(np.mean(s[:, 0] ** 2)):.3f}")
        if ch == 2 and abs(pitch(s[:, 1]) - 1000) > 1:
            e.append("right side")
    s = x[24000:28800, 0] - np.mean(x[24000:28800, 0])
    n = np.arange(len(s))
    A = np.stack([np.sin(2 * np.pi * 300 * n / 48000), np.cos(2 * np.pi * 300 * n / 48000)], 1)
    rest = s - A @ np.linalg.lstsq(A, s, rcond=None)[0]
    snr = 10 * np.log10(np.mean(s**2) / max(np.mean(rest**2), 1e-12))
    if snr < (30 if r >= 16000 else 25):
        e.append(f"noise {snr:.0f} dB")
    run("sound", D / name, raw, 3.25)  # a jump lands in the right place
    y = np.fromfile(raw, "<i2").reshape(-1, 2) / 32768
    if abs(len(y) / 48000 - 2.75) > 0.06 or abs(pitch(y[4800:33600, 0]) - 450) > 1.5:
        e.append(f"jump: {len(y) / 48000:.3f} s, {pitch(y[4800:33600, 0]):.1f} Hz")
    raw.unlink()
    check(not e, f"{name}: {info}, {snr:.0f} dB {'; '.join(e)}")


def film(name, args, fps, secs=4, sound=True, size=(320, 240), tol=14):
    ff(
        name,
        "-f",
        "lavfi",
        "-i",
        f"color=c=black:s={size[0]}x{size[1]}:r={fps}:d={secs},format=yuv420p,geq=lum='16+50*floor(T)':cb='128+60*eq(floor(T)\\,1)':cr='128+60*eq(floor(T)\\,2)'",
        *(["-f", "lavfi", "-i", CHIRP.format(r=44100).replace("d=6", f"d={secs}")] if sound else []),
        *args,
    )
    out = run("film", D / name)
    n = int(out.split("\n")[1].split()[0]) if "\n" in out else 0
    e = [] if abs(n - fps * secs) <= 2 else [f"{n} pictures"]
    first = None
    for t in (0.5, 1.5, 2.5, 3.5, 0.2):
        run("frame", D / name, t, D / (name + ".png"))
        im = np.asarray(Image.open(D / (name + ".png")).convert("YCbCr"), float).mean((0, 1))
        k = int(t)
        want = np.array([(16 + 50 * k - 16) * 255 / 219, 128 + 60 * (k == 1), 128 + 60 * (k == 2)])
        got = np.array([im[0], im[1], im[2]])
        if abs(got[0] - want[0]) > tol or abs(got[1] - want[1]) > 12 or abs(got[2] - want[2]) > 12:
            e.append(f"at {t}: {got.round()} not {want.round()}")
    if sound:
        raw = D / (name + ".raw")
        for at in (0, 2.25):
            s = run("filmsound", D / name, raw, at)
            first = float(s.split("|")[0])
            x = np.fromfile(raw, "<i2").reshape(-1, 2) / 32768
            o = int((2.4 - first) * 48000)
            if len(x) < o + 24000 or abs(pitch(x[o : o + 24000, 0]) - 400) > 2:
                e.append(
                    f"sound from {at}: starts at {first}, {len(x)} long"
                    + (f", {pitch(x[o : o + 24000, 0]):.1f} Hz" if len(x) > o + 24000 else "")
                )
        raw.unlink()
    (D / (name + ".png")).unlink(missing_ok=True)
    check(not e, f"{name}: {out.splitlines()[0] if out else ''} {'; '.join(e)}")


def tags():
    Image.new("RGB", (64, 48), (200, 30, 30)).save(D / "cover.png")
    m = [
        x
        for k, v in dict(
            title="Für Élise ♫",
            artist="Ludwig van B.",
            album="Bagatelles",
            genre="Classical",
            track="3",
            disc="2",
            date="1810",
        ).items()
        for x in ("-metadata", f"{k}={v}")
    ]
    want = "Für Élise ♫ | Ludwig van B. | Bagatelles | Classical | 3 2 1810 | 6"
    for f, a in {"t3.mp3": ["-id3v2_version", "3"], "t4.mp3": ["-id3v2_version", "4"], "t.flac": []}.items():
        ff(
            f,
            "-f",
            "lavfi",
            "-i",
            CHIRP.format(r=44100),
            "-i",
            str(D / "cover.png"),
            "-map",
            "0",
            "-map",
            "1",
            "-c:v",
            "png",
            "-disposition:v",
            "attached_pic",
            *m,
            *a,
        )
        s = run("tags", D / f)
        check(s.startswith(want) and s.endswith("64x48"), f"tags of {f}: {s}")
    ff("t0.mp3", "-f", "lavfi", "-i", CHIRP.format(r=44100), "-b:a", "128k", "-id3v2_version", "0", "-write_xing", "0")
    (D / "t1.mp3").write_bytes(
        (D / "t0.mp3").read_bytes()
        + b"TAG"
        + b"Old".ljust(30, b"\0")
        + b"Tag".ljust(30)
        + bytes(30)
        + b"1999"
        + bytes(28)
        + b"\0\7"
        + b"\x11"
    )
    s = run("tags", D / "t1.mp3")
    check(s.startswith("Old | Tag |  | Rock | 7 0 1999") and abs(float(s.split("|")[5]) - 6) < 0.2, f"old tags: {s}")


def written():
    f = D / "written.avi"
    f.unlink(missing_ok=True)
    run("write", f)
    r = subprocess.run(["ffmpeg", "-v", "warning", "-i", str(f), "-f", "framemd5", "-"], capture_output=True, text=True)
    p = subprocess.run(
        [
            "ffprobe",
            "-v",
            "error",
            "-show_entries",
            "stream=codec_name,width,height,nb_frames,duration,sample_rate,channels",
            "-of",
            "csv=p=0",
            str(f),
        ],
        capture_output=True,
        text=True,
    ).stdout.split()
    check(
        p == ["mjpeg,321,201,5.000000,50", "pcm_s16le,48000,1,5.000000,240000"]
        or ("mjpeg,321,201" in p[0] and "pcm_s16le,48000,1" in p[1]),
        f"our AVI file in ffmpeg: {p} {r.stderr[:300]}",
    )
    s = run("film", f)
    check("50 pictures, 40 different, 10 repeated" in s, f"our AVI file here: {s.splitlines()[-1]}")


def stretched():
    ff("steady.wav", "-f", "lavfi", "-i", "sine=f=440:r=48000:d=6", "-ac", "2")
    for v in (0.5, 0.75, 1.25, 1.5, 2):
        raw = D / f"stretch{v}.raw"
        run("stretch", v, D / "steady.wav", raw)
        x = np.fromfile(raw, "<i2").reshape(-1, 2) / 32768
        raw.unlink()
        y = x[4800:-4800, 0]
        env = np.sqrt(np.convolve(y**2, np.ones(480) / 480, "valid"))
        check(
            abs(len(x) / 48000 - 6 / v) < 0.15 and abs(pitch(y) - 440) < 1 and env.min() > env.max() * 0.7,
            f"speed {v}: {len(x) / 48000:.2f} s, {pitch(y):.1f} Hz, loudness {env.min():.3f} to {env.max():.3f}",
        )


J = ["-c:v", "mjpeg", "-q:v", "3", "-pix_fmt", "yuvj420p"]
JOBS = [
    (song, "a.wav", 44100, ["-c:a", "pcm_s16le"]),
    (song, "b.wav", 48000, ["-c:a", "pcm_s24le"]),
    (song, "c.wav", 22050, ["-c:a", "pcm_u8"]),
    (song, "d.wav", 96000, ["-c:a", "pcm_f32le"]),
    (song, "e.wav", 8000, ["-c:a", "pcm_mulaw"], 1),
    (song, "f.wav", 44100, ["-c:a", "adpcm_ima_wav"]),
    (song, "a.flac", 44100, []),
    (song, "b.flac", 96000, ["-sample_fmt", "s32"]),
    (song, "c.flac", 16000, [], 1),
    (song, "a.mp3", 44100, ["-b:a", "192k"]),
    (song, "b.mp3", 48000, ["-q:a", "4"]),
    (song, "c.mp3", 22050, ["-b:a", "64k"]),
    (song, "d.mp3", 44100, ["-b:a", "96k"], 1),
    (song, "e.mp3", 32000, ["-b:a", "320k"]),
    (song, "f.mp3", 44100, ["-b:a", "128k", "-write_xing", "0", "-id3v2_version", "0"]),
    (film, "a.avi", [*J, "-c:a", "pcm_s16le"], 25),
    (film, "b.avi", [*J, "-c:a", "libmp3lame", "-b:a", "128k"], 30),
    (film, "c.avi", ["-c:v", "rawvideo", "-pix_fmt", "bgr24", "-c:a", "pcm_u8", "-ar", "22050"], 10),
    (film, "d.avi", ["-c:v", "mpeg1video", "-q:v", "3", "-c:a", "pcm_s16le"], 25),
    (film, "e.avi", ["-c:v", "mjpeg", "-q:v", "3", "-pix_fmt", "yuvj422p"], 15, 4, False),
    (film, "a.mpg", ["-c:v", "mpeg1video", "-q:v", "3", "-c:a", "mp2", "-b:a", "192k"], 25),
    (film, "b.mpg", ["-c:v", "mpeg1video", "-q:v", "3", "-c:a", "mp2", "-ar", "48000"], 30, 4, True, (352, 288)),
    (film, "a.m1v", ["-c:v", "mpeg1video", "-q:v", "3"], 25, 4, False),
    (tags,),
    (written,),
    (stretched,),
]
if __name__ == "__main__":
    with cf.ThreadPoolExecutor(4) as ex:
        for f in [ex.submit(j[0], *j[1:]) for j in JOBS]:
            f.result()
    print("all songs and films are right" if not bad else "\n".join(["", *bad]))
    sys.exit(bool(bad))
