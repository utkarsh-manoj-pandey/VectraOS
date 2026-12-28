#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds a hybrid ISO (BIOS + UEFI, CD or USB stick) from the kernel, the system image and optional extra files.

usage: mkiso.py -o out.iso --system build/system.img [--cmdline "..."] [--conf boot/limine.conf] [--pack langs.img]
"""

import argparse, os, pathlib, shutil, subprocess, sys, tempfile
import host

ROOT = pathlib.Path(__file__).resolve().parent.parent
LIMINE = ROOT / "third_party/limine"


def limine_tool():
    """The bios-install helper ships as one C file; build it for the host on first use."""
    out = ROOT / "build/host/limine"
    if not out.exists():
        out.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["gcc", "-O2", "-w", "-o", out, LIMINE / "limine.c"], check=True)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--kernel", default=ROOT / "build/vectra.elf")
    ap.add_argument("--system", required=True)
    ap.add_argument("--conf", default=ROOT / "boot/limine.conf")
    ap.add_argument("--cmdline", default="")
    ap.add_argument("--pack", action="append", default=[])
    ap.add_argument("--label", default="VECTRAOS")
    a = ap.parse_args()
    new = (
        a.out + ".new"
    )  # never written in place: push_to_github.py gives the image of a release a second name in dist/
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as t:
        t = pathlib.Path(t)
        (t / "boot").mkdir()
        (t / "EFI/BOOT").mkdir(parents=True)
        conf = pathlib.Path(a.conf).read_text()
        if a.cmdline:
            conf = (
                "\n".join(
                    l + "\n    cmdline: " + a.cmdline if l.strip().startswith("protocol:") else l
                    for l in conf.splitlines()
                    if not l.strip().startswith("cmdline:")
                )
                + "\n"
            )
        (t / "boot/limine.conf").write_text(conf)

        def put(src, dst):
            try:
                os.link(src, t / dst)  # same filesystem: no copy needed
            except OSError:
                shutil.copyfile(src, t / dst)

        put(a.kernel, "boot/vectra.elf")
        put(a.system, "boot/system.img")
        for f in ("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin"):
            shutil.copyfile(LIMINE / f, t / "boot" / f)
        for f in ("BOOTX64.EFI", "BOOTIA32.EFI"):
            shutil.copyfile(LIMINE / f, t / "EFI/BOOT" / f)
        if a.pack:
            (t / "packs").mkdir()
            for p in a.pack:
                put(p, "packs/" + os.path.basename(p))
        r = subprocess.run(
            [
                host.tool("xorriso", "xorriso"),
                "-as",
                "mkisofs",
                "-quiet",
                "-V",
                a.label,
                "-R",
                "-r",
                "-J",
                "-iso-level",
                "3",
                "-b",
                "boot/limine-bios-cd.bin",
                "-no-emul-boot",
                "-boot-load-size",
                "4",
                "-boot-info-table",
                "-hfsplus",
                "-apm-block-size",
                "2048",
                "--efi-boot",
                "boot/limine-uefi-cd.bin",
                "-efi-boot-part",
                "--efi-boot-image",
                "--protective-msdos-label",
                str(t),
                "-o",
                new,
            ],
            env=host.env(),
            capture_output=True,
            text=True,
        )
        if r.returncode:
            sys.exit(r.stderr)
    r = subprocess.run([limine_tool(), "bios-install", new], capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    os.replace(new, a.out)
    print(f"{a.out}: {os.path.getsize(a.out) / 2**20:.1f} MiB")


main()
