#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plays tones through every emulated sound card, records what the card put out and checks pitch, channels and gaps."""

import concurrent.futures as cf, os, pathlib, re, subprocess, sys, tempfile
import numpy as np

R = pathlib.Path(__file__).resolve().parent.parent
T = tempfile.TemporaryDirectory(prefix="vectra-audio")


def one(name, *dev):
    iso, log, wav = (f"{T.name}/{name}.{e}" for e in ("iso", "log", "wav"))
    subprocess.run(
        [
            sys.executable,
            R / "tools/mkiso.py",
            "-o",
            iso,
            "--system",
            R / "build/ktest.img",
            "--cmdline",
            "verbose panic=exit audiotest",
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    r = subprocess.run(
        [
            sys.executable,
            R / "tools/vm.py",
            "--iso",
            iso,
            "--serial",
            log,
            "--qemu=-audiodev",
            "--qemu=none,id=a" if name == "record" else f"--qemu=wav,id=a,path={wav},out.frequency=48000",
            *sum((["--device", d] for d in dev), []),
            "--",
            "wait ktest: \\d+ passed 25; sleep 0.3",
        ],
        capture_output=True,
        text=True,
    )
    t = pathlib.Path(log).read_text(errors="replace").replace("\r", "")
    if os.environ.get("KEEP"):
        pathlib.Path(os.environ["KEEP"], name + ".log").write_text(t + r.stdout)
    if name == "record":
        m = re.search(r"ktest: (\d+ passed, \d+ failed)", t)
        return f"{name:6} {m[1] if m else 'no result'} | " + "; ".join(
            x.strip() for x in re.findall(r"^  (.*)$", t, re.M)
        ), bool(m) and " 0 failed" in m[1] and "recorded" in t
    raw = pathlib.Path(wav).read_bytes()[44:]
    s = np.frombuffer(raw[: len(raw) // 4 * 4], "<i2").reshape(-1, 2).astype(float)
    loud = np.abs(s).max(1) > 60
    idx = np.flatnonzero(loud)
    out = f"{name:6} " + (re.search(r"ktest: (\d+ passed, \d+ failed)", t) or ["", "no result"])[1]
    ok = " 0 failed" in out
    if len(idx) < 48000:
        return out + " | silence", False
    s = s[idx[0] : idx[-1]]
    mid = s[24000 : 24000 + 65536]
    f = [np.argmax(np.abs(np.fft.rfft(mid[:, c] * np.hanning(65536)))) * 48000 / 65536 for c in (0, 1)]
    quiet = np.convolve(~(np.abs(s[4800:-4800]).max(1) > 60), np.ones(40), "valid").max()
    jump = np.abs(np.diff(s[4800:-4800, 0])).max()
    good = (
        abs(f[0] - 440) < 1.5 and abs(f[1] - 880) < 1.5 and quiet < 40 and jump < 700 and abs(len(s) / 48000 - 3) < 0.1
    )
    extra = "; ".join(x.strip() for x in re.findall(r"^  (.*)$", t, re.M))
    return (
        f"{out} | left {f[0]:.1f} Hz, right {f[1]:.1f} Hz, {len(s) / 48000:.2f} s, largest step {jump:.0f}, {'no gaps' if quiet < 40 else 'GAPS'} | {extra}",
        ok and good,
    )


jobs = [
    ("ich6", "intel-hda", "hda-output,audiodev=a"),
    ("ich9", "ich9-intel-hda", "hda-output,audiodev=a"),
    ("record", "ich9-intel-hda", "hda-duplex,audiodev=a"),
    ("ac97", "AC97,audiodev=a"),
]
ok = True
with cf.ThreadPoolExecutor(3) as ex:
    for f in cf.as_completed([ex.submit(one, *j) for j in jobs]):
        o, g = f.result()
        print(o, flush=True)
        ok &= g
sys.exit(not ok)
