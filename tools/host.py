# SPDX-License-Identifier: GPL-3.0-or-later
"""Finds the programs of the build machine: first those that tools/setup_toolchain.py unpacked into .toolchain, then the installed ones."""

import os, pathlib, shutil, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TC = ROOT / ".toolchain/root"
FIRMWARE = [
    "usr/share/edk2/x64/OVMF.4m.fd",
    "usr/share/ovmf/OVMF.fd",
    "usr/share/OVMF/OVMF.fd",
    "usr/share/edk2/ovmf/OVMF.fd",
    "usr/share/qemu/OVMF.fd",
    "usr/share/edk2-ovmf/x64/OVMF.fd",
]


def tool(name, package=""):
    """Path of a program, or a message that says what to install."""
    own = TC / "usr/bin" / name
    if own.exists():
        return own
    found = shutil.which(name)
    if not found:
        sys.exit(
            f"{name} was not found. Run python3 tools/setup_toolchain.py"
            + (f", or install the package {package}" if package else "")
            + "."
        )
    return pathlib.Path(found)


def env():
    """Environment for programs of .toolchain, which bring their own libraries."""
    e = dict(os.environ)
    if (TC / "usr/bin/qemu-system-x86_64").exists():
        e.update(LD_LIBRARY_PATH=str(TC / "usr/lib"), QEMU_MODULE_DIR=str(TC / "usr/lib/qemu"))
    return e


def qemu():
    """The command line up to the machine: the program, and where its data files are."""
    p = tool("qemu-system-x86_64", "qemu-system-x86")
    data = TC / "usr/share/qemu"
    return [str(p)] + (["-L", str(data)] if p.is_relative_to(TC) and data.exists() else [])


def firmware():
    """A UEFI firmware image with room for its settings in the same file."""
    for base in (TC, pathlib.Path("/")):
        for f in FIRMWARE:
            if (base / f).exists():
                return base / f
    sys.exit("No UEFI firmware found. Run python3 tools/setup_toolchain.py, or install the package ovmf (edk2-ovmf).")
