#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Starts VectraOS in a window (QEMU). Nothing on this computer is touched: the only disk is a file.

usage: run.py [options]
  python3 tools/run.py                          try it from the ISO with 512 MB of memory
  python3 tools/run.py --disk my.img            the same with an empty 8 GB disk to install on (the file is created)
  python3 tools/run.py --disk my.img --no-iso   start what was installed there
"""

import argparse, os, pathlib, subprocess, sys, tempfile
import host


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=host.ROOT / "build/vectra.iso", type=pathlib.Path)
    ap.add_argument("--no-iso", action="store_true", help="start from the disk")
    ap.add_argument("--disk", type=pathlib.Path, help="a file that is the disk of the machine")
    ap.add_argument("--size", default=8, type=int, help="size of a new disk in GB (8)")
    ap.add_argument("--mem", default=512, type=int, help="memory in MB (512)")
    ap.add_argument("--cpus", default=2, type=int)
    ap.add_argument("--uefi", action="store_true", help="UEFI firmware instead of a BIOS")
    ap.add_argument("--usb", action="store_true", help="the ISO as a USB stick instead of a disc")
    ap.add_argument("--display", help="sdl, gtk or vnc=:1; chosen by itself")
    ap.add_argument("--full", action="store_true", help="fill the screen")
    ap.add_argument("--show", action="store_true", help="only print the command")
    a = ap.parse_args()
    if not a.no_iso and not a.iso.exists():
        sys.exit(f"{a.iso} does not exist. Build it with: make iso")
    if a.no_iso and not (a.disk and a.disk.exists()):
        sys.exit("--no-iso needs --disk with a file on which VectraOS is installed")
    if a.disk and not a.disk.exists():
        with open(a.disk, "xb") as f:
            f.truncate(a.size << 30)  # takes no room until something is written
        print(f"{a.disk}: new empty disk of {a.size} GB")
    q = host.qemu()
    env = host.env()
    has = lambda what: subprocess.run([*q, what, "help"], env=env, capture_output=True, text=True).stdout.split()
    show = a.display or next((d for d in ("sdl", "gtk") if d in has("-display")), None)
    if not show:
        sys.exit(
            "This QEMU cannot open a window. Install qemu-system-gui (Debian, Ubuntu), or use --display vnc=:1 and a VNC viewer."
        )
    if a.full:
        show += ",full-screen=on"
    sound = next((s for s in ("pipewire", "pa", "sdl", "alsa") if s in has("-audiodev")), "none")
    c = [
        *q,
        "-name",
        "VectraOS",
        "-m",
        str(a.mem),
        "-smp",
        str(a.cpus),
        "-vga",
        "std",
        "-display",
        show,
        "-audiodev",
        f"{sound},id=snd",
        "-device",
        "ich9-intel-hda",
        "-device",
        "hda-duplex,audiodev=snd",
        "-device",
        "qemu-xhci,id=usb",
        "-device",
        "usb-tablet,bus=usb.0",
        "-netdev",
        "user,id=net",
        "-device",
        "virtio-net-pci,netdev=net",
    ]
    if os.access("/dev/kvm", os.R_OK | os.W_OK):
        c += ["-accel", "kvm", "-cpu", "host"]
    else:
        print(
            "Without /dev/kvm the machine is emulated, which is many times slower. Switch on virtualisation in the firmware, or add yourself to the group kvm."
        )
        c += ["-accel", "tcg,thread=multi", "-cpu", "max"]
    if not a.no_iso:
        c += ["-drive", f"if=none,id=iso,format=raw,readonly=on,file={a.iso}"]
        c += (
            ["-device", "usb-storage,bus=usb.0,drive=iso,bootindex=1"]
            if a.usb
            else ["-device", "ide-cd,drive=iso,bootindex=1"]
        )
    if a.disk:
        c += [
            "-drive",
            f"if=none,id=disk,format=raw,discard=unmap,file={a.disk}",
            "-device",
            "virtio-blk-pci,drive=disk,bootindex=" + ("2" if not a.no_iso else "1"),
        ]
    with tempfile.TemporaryDirectory() as t:
        if a.uefi:
            own = pathlib.Path(t) / "firmware.fd"
            own.write_bytes(host.firmware().read_bytes())  # the machine stores its settings in there
            c += ["-drive", f"if=pflash,format=raw,file={own}"]
        if a.show:
            print(" ".join(c))
            return 0
        return subprocess.run(c, env=env).returncode


if __name__ == "__main__":
    sys.exit(main())
