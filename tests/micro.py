#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Micro Java, Micro C++ and Micro Rust against the real languages: every program in tests/micro/ has to print the same.

    python3 tests/micro.py [WORD…]             runs the programs whose path contains one of the words (default: all)
    python3 tests/micro.py --show WORD…        shows both outputs side by side where they differ
    python3 tests/micro.py --update [WORD…]    asks the real tools for the expected output: Java and Rust of the language pack
                                               (tools/dev/full.sh, needs build/langs-root), g++ of the build machine

NAME.out holds what the real program printed; after a line "=== exit N" follows what it wrote to the error output.
NAME.in is its input. A first line "// args: a b" gives arguments. Programs run on the build machine, in the sanitizer build."""

import os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / "tests/micro"
MICRO = Path(os.environ.get("MICRO", ROOT / "build/host/micro"))
KINDS = {".java": "java", ".cpp": "cpp", ".rs": "rust"}


def clean(err: str) -> str:
    """Leaves out what cannot be the same: frames inside the library, numbers of threads, hints about tools."""
    out = []
    for line in err.splitlines():
        if re.match(r"\s+at (java\.base/|jdk\.|java\.)", line) or re.match(r"\s+\.\.\. \d+ more", line):
            continue
        if "ASan is ignoring" in line or line.startswith(
            ("False positive error reports", "For details see https://github.com/google/sanitizers")
        ):
            continue
        if line.startswith("note: run with `RUST_BACKTRACE") or "Aborted" in line or line.startswith("Note: "):
            continue
        out.append(re.sub(r"thread '([^']*)' \(\d+\)", r"thread '\1'", line).rstrip())
    return "\n".join(out).strip("\n")


def pack(p) -> str:
    text = p.stdout.decode("utf-8", "replace")
    code = p.returncode if p.returncode >= 0 else 128 - p.returncode
    err = clean(p.stderr.decode("utf-8", "replace"))
    if code or err:
        text += f"{'' if text.endswith(chr(10)) or not text else chr(10)}=== exit {code}\n{err}\n"
    return text


def arguments(f: Path):
    first = f.read_text().split("\n", 1)[0]
    return first.split(":", 1)[1].split() if first.startswith("// args:") else []


def given(f: Path):
    i = f.with_suffix(".in")
    return i.read_bytes() if i.exists() else b""


def real(f: Path) -> str:
    args, opts = " ".join(arguments(f)), dict(input=given(f), capture_output=True, timeout=300)
    if f.suffix == ".cpp":
        with tempfile.TemporaryDirectory() as d:
            c = subprocess.run(
                ["g++", "-std=c++23", "-O1", "-w", "-o", f"{d}/a", f.name], cwd=f.parent, capture_output=True
            )
            if c.returncode:
                return pack(c)
            return pack(
                subprocess.run(["stdbuf", "-o0", f"{d}/a"] + arguments(f), cwd=d, **opts)
            )  # abort() loses what waits in a buffer
    if f.suffix == ".java":
        run = f"javac -g -nowarn -proc:none -d /tmp/o {f.name} && java -XX:+UseSerialGC -XX:TieredStopAtLevel=1 -cp /tmp/o {main_class(f)} {args}"
    else:
        run = f"rustc --edition 2024 -A warnings -C debuginfo=0 -o /tmp/a {f.name} && /tmp/a {args}"
    return pack(subprocess.run([str(ROOT / "tools/dev/full.sh"), str(f.parent), "bash", "-c", run], **opts))


def main_class(f: Path) -> str:
    return f.stem


def micro(f: Path) -> str:
    env = dict(
        os.environ, ASAN_OPTIONS="detect_stack_use_after_return=0:detect_leaks=0", UBSAN_OPTIONS="print_stacktrace=1"
    )
    try:
        p = subprocess.run(
            [str(MICRO), KINDS[f.suffix], f.name] + arguments(f),
            cwd=f.parent,
            input=given(f),
            capture_output=True,
            timeout=90,
            env=env,
        )
    except subprocess.TimeoutExpired:
        return "=== took too long\n"
    return pack(p)


def main():
    args = sys.argv[1:]
    update, show = "--update" in args, "--show" in args
    words = [a for a in args if not a.startswith("--")]
    files = [
        f
        for f in sorted(HERE.rglob("*"))
        if f.suffix in KINDS and (not words or any(w in str(f.relative_to(HERE)) for w in words))
    ]
    if update:

        def one(f):
            f.with_suffix(".out").write_text(real(f))
            return f

        with ThreadPoolExecutor(3) as ex:
            for f in ex.map(one, files):
                print("asked", f.relative_to(HERE))
        return 0
    good, bad = 0, []
    with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as ex:
        for f, got in zip(files, ex.map(micro, files)):
            want = f.with_suffix(".out")
            want = want.read_text() if want.exists() else "(no expected output: run --update)\n"
            if got == want:
                good += 1
                continue
            bad.append(f)
            a, b = want.splitlines(), got.splitlines()
            print(f"FAILED {f.relative_to(HERE)}")
            shown = 0
            for i in range(max(len(a), len(b))):
                x, y = a[i] if i < len(a) else "(nothing)", b[i] if i < len(b) else "(nothing)"
                if x == y:
                    continue
                print(f"  line {i + 1}\n    real:  {x[:400]}\n    micro: {y[:400]}")
                shown += 1
                if shown >= (40 if show else 4):
                    break
    print(f"micro languages: {good} programs right, {len(bad)} wrong")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
