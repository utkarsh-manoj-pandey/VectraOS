#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Formats the sources of VectraOS: C with clang-format (.clang-format says how), Python with ruff.

    python3 tools/format.py [--check] [FILE ...]          default: all of them

Both programs are fetched once into .toolchain, always in the same version, so that the result does not depend on the computer."""

import argparse, concurrent.futures, hashlib, os, pathlib, platform, subprocess, sys, urllib.request, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
HOST = "https://files.pythonhosted.org/packages/"
CLANG = (
    "clang-format-23.1.8",
    "1f/59/7b2f54f5ea4a46f6b89d9d514070202b5b75a7f7ca4c3da29376c1545bc3/clang_format-23.1.8-py2.py3-none-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl",
    "c19d177badee30701cdfc7d943102a806bf8455bd5061efda2082f68752ef843",
)
RUFF = (
    "ruff-0.17.8",
    "7e/b2/8c90754ea9ee2adb2b91b2fcf9f38f5e2ca85b8f71c9dbc41f0c01c2fccb/ruff-0.17.8-py3-none-manylinux2014_x86_64.manylinux_2_17_x86_64.whl",
    "c7bd5ecaa7d7546b337e0219be60a935b1bb9ef390fa337c7879b691bc022824",
)


def program(name, url, sha256):
    tool = name.rpartition("-")[0]
    exe = ROOT / ".toolchain" / name / tool
    if not exe.exists():
        if platform.machine() != "x86_64" or platform.system() != "Linux":
            sys.exit(f"install {name} and put it at {exe}")
        exe.parent.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(
            urllib.request.Request(HOST + url, headers={"User-Agent": "Mozilla/5.0"}), timeout=60
        ) as r:
            data = r.read()
        if hashlib.sha256(data).hexdigest() != sha256:
            sys.exit(f"{name}: the download is damaged")
        wheel = exe.parent / "wheel.zip"
        wheel.write_bytes(data)
        with zipfile.ZipFile(wheel) as z:
            exe.write_bytes(next(z.read(n) for n in z.namelist() if n.endswith(f"/{tool}")))
        exe.chmod(0o755)
    return exe


def one(path, check):
    if path.suffix == ".py":
        cmd = [program(*RUFF), "format", "--isolated", "--line-length", "120", "--stdin-filename", path.name, "-"]
    else:
        cmd = [program(*CLANG), f"--style=file:{ROOT / '.clang-format'}", f"--assume-filename={path.name}"]
    old = path.read_bytes()
    r = subprocess.run(cmd, input=old, capture_output=True)
    if r.returncode:
        return path, r.stderr.decode(errors="replace").strip()
    if r.stdout != old and not check:
        path.write_bytes(r.stdout)
    return path, r.stdout != old


def sources():
    yield ROOT / "push_to_github.py"
    for folder, pattern in (
        ("kernel", "*.[ch]"),
        ("user", "*.[ch]"),
        ("tests", "*.[ch]"),
        ("tests", "*.py"),
        ("tools", "*.py"),
    ):
        for p in sorted((ROOT / folder).rglob(pattern)):
            if "micro" not in p.relative_to(ROOT / folder).parts or folder != "tests":
                yield p


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", help="only say which files would change")
    ap.add_argument("files", nargs="*", type=pathlib.Path)
    a = ap.parse_args()
    files = a.files or list(sources())
    program(*CLANG), program(*RUFF)
    changed = failed = 0
    with concurrent.futures.ThreadPoolExecutor(min(6, os.cpu_count() or 1)) as pool:
        for path, what in pool.map(lambda p: one(p, a.check), files):
            if isinstance(what, str):
                failed += 1
                print(f"{path}: {what}")
            elif what:
                changed += 1
                if a.check:
                    print(path)
    print(f"{len(files)} files, {changed} {'would change' if a.check else 'changed'}")
    sys.exit(bool(failed or (a.check and changed)))


if __name__ == "__main__":
    main()
