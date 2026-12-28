#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds extra.img: large data that apps read in small pieces, for example the words of Vectra Dictionary. The system image lies in
memory as long as the computer runs, this one stays on the medium or the disk and is mounted at /packs/extra.

usage: mkextra.py -o build/extra.img --id build/share/extra.id FOLDER

The id is a part of the system image: after an update the system sees by it that the copy on the disk is an old one."""

import argparse, hashlib, os, pathlib, subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--id", required=True)
    ap.add_argument("folder", type=pathlib.Path)
    a = ap.parse_args()
    for p in [a.folder, *a.folder.rglob("*")]:
        p.chmod(0o755 if p.is_dir() or p.parent.name == "bin" else 0o644)
    new = a.out + ".new"
    subprocess.run(
        [ROOT / "build/host/vecfs", "mkfs", "-r", "-L", "extra", "-d", a.folder, new],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    h = hashlib.sha256()
    for p in sorted(a.folder.rglob("*")):  # of the contents: the image itself is different every time
        if p.is_file():
            h.update(str(p.relative_to(a.folder)).encode() + b"\0" + hashlib.sha256(p.read_bytes()).digest())
    os.replace(new, a.out)
    pathlib.Path(a.id).parent.mkdir(parents=True, exist_ok=True)
    pathlib.Path(a.id).write_text(h.hexdigest()[:32] + "\n")
    pathlib.Path(a.out + ".id").write_text(h.hexdigest()[:32] + "\n")
    print(f"{a.out}: {os.path.getsize(a.out) / 2**20:.1f} MiB")


main()
