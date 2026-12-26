#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes a small music library out of plain tones, with tags, covers and a playlist: songs.py FOLDER"""

import colorsys, concurrent.futures as cf, pathlib, subprocess, sys
from PIL import Image, ImageDraw

out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
ALBUMS = [
    ("Paper Boats", "Lina Holm", 2019, "mp3", ["Harbour Lights", "Slow Tide", "Paper Boats", "Letters Home"]),
    ("Night Trains", "The Quiet Signals", 2022, "flac", ["Platform Nine", "Sleeper Car", "Rails"]),
    ("Ålesund", "Lina Holm", 2024, "mp3", ["Fjord", "Winter Sun", "Rope and Salt"]),
    ("Kitchen Sessions", "Ana Duarte", 2016, "mp3", ["Café da Manhã", "Salt", "Rain on Tin"]),
]
jobs = []
for a, (album, artist, year, ext, songs) in enumerate(ALBUMS):
    d = out / artist / album
    d.mkdir(parents=True, exist_ok=True)
    cover = d / "cover.png"
    im = Image.new("RGB", (400, 400))
    dr = ImageDraw.Draw(im)
    for i in range(400):
        dr.line(
            [(0, i), (400, i)],
            fill=tuple(int(255 * x) for x in colorsys.hsv_to_rgb((a * 0.23 + i / 1600) % 1, 0.55, 0.85 - i / 900)),
        )
    for i in range(5):
        dr.ellipse([60 + i * 30, 90 + i * 34, 260 + i * 22, 260 + i * 20], outline="white", width=3)
    im.save(cover)
    for n, s in enumerate(songs, 1):
        f = d / f"{n:02} {s}.{ext}"
        hz = 220 * 2 ** ((a * 3 + n * 2) / 12)
        jobs.append(
            [
                "ffmpeg",
                "-v",
                "error",
                "-y",
                "-f",
                "lavfi",
                "-i",
                f"sine=f={hz}:d={8 + n * 3 + a}",
                "-f",
                "lavfi",
                "-i",
                f"sine=f={hz * 1.5}:d={8 + n * 3 + a}",
                *(["-i", str(cover)] if ext == "mp3" and a else []),
                "-filter_complex",
                "[0][1]amix=2,tremolo=3:0.6[a]",
                "-map",
                "[a]",
                *(["-map", "2", "-c:v", "copy", "-disposition:v", "attached_pic"] if ext == "mp3" and a else []),
                "-ac",
                "2",
                *(["-b:a", "96k"] if ext == "mp3" else []),
                "-metadata",
                f"title={s}",
                "-metadata",
                f"artist={artist}",
                "-metadata",
                f"album={album}",
                "-metadata",
                f"track={n}",
                "-metadata",
                f"date={year}",
                "-metadata",
                "genre=Folk",
                str(f),
            ]
        )
jobs.append(
    ["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=f=330:d=6", str(out / "07 Sam Reed - Untagged Demo.wav")]
)
with cf.ThreadPoolExecutor(4) as ex:
    list(ex.map(lambda j: subprocess.run(j, check=True), jobs))
p = out / "Playlists"
p.mkdir(exist_ok=True)
(p / "Evening.m3u").write_text(
    "#EXTM3U\n../Lina Holm/Paper Boats/02 Slow Tide.mp3\n../The Quiet Signals/Night Trains/02 Sleeper Car.flac\n../Ana Duarte/Kitchen Sessions/03 Rain on Tin.mp3\n../missing.mp3\n"
)
