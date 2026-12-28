#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Collects the programs and data of VectraOS and writes the compressed read-only system image (/system).

usage: mksystem.py -o build/system.img [--extra DIR]     DIR is copied over the finished tree (used by tests)
"""

import argparse, os, pathlib, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
B = pathlib.Path(os.environ.get("B", ROOT / "build")).resolve()  # make B=DIR
SELF = [
    "init",
    "vsysd",
    "vacpi",
    "login-shell",
    "vecfs",
    "vapps",
    "aura",
    "vinstall",
    "vdisk",
    "micropython",
    "tcc",
    "lua",
    "qjs",
    "micro",
    "box",
    "sudo",
    "vsh",
]  # programs with their own file
LINKS = {"sh": "vsh", "su": "sudo", "microjava": "micro", "microcpp": "micro", "microrust": "micro"}
LANGS = "python python3 pip pip3 gcc cc g++ c++ make java javac jshell jar rustc cargo go gofmt node npm npx tsc ruby irb gem perl php".split()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--extra", action="append", default=[])
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(dir=B, prefix="system-") as t:
        t = pathlib.Path(t)
        root = t / "root"
        bin_ = root / "bin"
        share = root / "share"
        bin_.mkdir(parents=True)
        share.mkdir()
        missing = []

        def link(name, target):
            if not os.path.lexists(bin_ / name):
                (bin_ / name).symlink_to(target)

        for n in SELF:
            src = B / "user" / n
            if not src.exists():
                missing.append(n)
                continue
            subprocess.run(["strip", "-s", "-R", ".comment", "-o", bin_ / n, src], check=True)
            (bin_ / n).chmod(0o755)
        if missing:
            raise SystemExit(f"not built: {' '.join(missing)}")
        for n, to in LINKS.items():
            if (bin_ / to).exists():
                link(n, to)
        if (B / "user/lang").exists():
            subprocess.run(["strip", "-s", "-R", ".comment", "-o", bin_ / "lang", B / "user/lang"], check=True)
            (bin_ / "lang").chmod(0o755)
            for n in LANGS:
                link(n, "lang")
            link("bash", "/usr/bin/bash")  # from the language pack, for scripts that start with #!/bin/bash
        # both programs know best what they contain; static programs of VectraOS run on Linux as well
        for program, one in (("vapps", "terminal"), ("box", "ls")):
            names = subprocess.run(
                [B / "user" / program, "--list"], capture_output=True, text=True, check=True
            ).stdout.split()
            if one not in names:
                raise SystemExit(f"{program} --list does not name {one}: {' '.join(names)[:200]}")
            for n in names:
                link(n, program)
        link("box-list", "box")
        ca = B / "langs-root/etc/ssl/certs/ca-certificates.crt"
        if ca.exists():
            shutil.copyfile(ca, share / "ca.pem")
        else:
            raise SystemExit(f"{ca} is missing, HTTPS would not work without it: run tools/build_langs.py")
        data = B / "share"
        if data.exists():
            shutil.copytree(data, share, dirs_exist_ok=True, ignore=lambda d, n: ["ok"])
        if (B / "sdk/ok").exists():
            shutil.copytree(
                B / "sdk", root, dirs_exist_ok=True, ignore=lambda d, n: ["ok"]
            )  # headers and C library for tcc
        (root / "boot").mkdir()  # what the installer puts on the new disk
        for f in (
            B / "vectra.elf",
            *(ROOT / "third_party/limine" / n for n in ("BOOTX64.EFI", "BOOTIA32.EFI", "limine-bios.sys")),
        ):
            shutil.copyfile(f, root / "boot" / f.name)
        for x in a.extra:
            shutil.copytree(x, root, dirs_exist_ok=True, symlinks=True)
        for p in root.rglob("*"):
            if not p.is_symlink():
                p.chmod(0o755 if p.is_dir() or p.parent == bin_ else 0o644)
        (t / "perms").write_text("/bin/sudo 4755 0 0\n" if (bin_ / "sudo").exists() else "")
        tmp = pathlib.Path(str(a.out) + ".new")
        subprocess.run(
            [B / "host/vecfs", "mkfs", "-r", "-L", "system", "-p", t / "perms", "-d", root, tmp],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        os.replace(tmp, a.out)
        size = sum(p.stat().st_size for p in root.rglob("*") if p.is_file() and not p.is_symlink())
        print(f"{a.out}: {size / 2**20:.1f} MiB of files in {os.path.getsize(a.out) / 2**20:.1f} MiB")


main()
