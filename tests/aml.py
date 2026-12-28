#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The interpreter for firmware code against Intel's own (acpiexec), with the ACPI tables of real computers.

usage: aml.py FOLDER [WORD…]      FOLDER/COMPUTER/all.bin, DSDT.dat, SSDT1.dat …
Every name without arguments is evaluated by both, in the same order, on hardware whose memory is empty.
environment: ACPIEXEC (path of the program), AML_HOST (built from aml_host.c), FILL (value of all memory), V=1"""

import concurrent.futures as cf, os, pathlib, re, subprocess, sys

R = pathlib.Path(__file__).resolve().parent.parent
EXEC = os.environ.get("ACPIEXEC", "acpiexec")
HOST = os.environ.get("AML_HOST", R / "build/dev/s27/aml_host")
FILL = os.environ.get("FILL", "0")
ENV = dict(os.environ, FILL=FILL, ASAN_OPTIONS="detect_leaks=0")
if os.environ.get("PRELOAD"):
    XENV = dict(os.environ, LD_PRELOAD=os.environ["PRELOAD"])
else:
    XENV = dict(os.environ)


def parse(lines, i, depth=0):
    """one object as acpiexec prints it, in the notation of aml_host; returns text and the next line"""
    l = lines[i].strip()
    i += 1
    if m := re.match(r"\[Integer\] = ([0-9A-F]+)", l):
        return f"{int(m[1], 16):x}", i
    if m := re.match(r'\[String\] Length ([0-9A-F]+) = "(.*)"', l):
        return '"' + m[2].replace("\\\\", "\\") + '"', i
    if m := re.match(r"\[Buffer\] Length ([0-9A-F]+)", l):
        n, b = int(m[1], 16), ""
        first = l.split("=", 1)[1] if "=" in l else ""
        if first.strip():
            b += "".join(re.findall(r"\b[0-9A-F]{2}\b", first.split("//")[0]))
        while i < len(lines) and re.match(r"\s*[0-9A-F]{4}: ", lines[i]):
            b += "".join(re.findall(r"\b[0-9A-F]{2}\b", lines[i].split("//")[0].split(":", 1)[1]))
            i += 1
        return "<" + b[: n * 2].lower() + ">", i
    if m := re.match(r"\[Package\] Contains ([0-9]+) Elements", l):
        out = []
        for _ in range(int(m[1])):
            t, i = parse(lines, i, depth + 1)
            out.append(t)
        return "[" + ",".join(out) + "]", i
    if m := re.match(r"\[Object Reference\] = (\S+)", l):
        return "@" + m[1], i
    if "Uninitialized" in l or "NULL" in l or "[Untyped]" in l or "Null Object" in l:
        return "-", i
    return "?" + l, i


def reference(folder, names):
    tables = [folder / "DSDT.dat"] + sorted(folder.glob("SSDT*.dat"), key=lambda p: int(re.sub(r"\D", "", p.stem) or 0))
    cmds = "".join(f"evaluate {n}\n" for n in names) + "quit\n"
    r = subprocess.run(
        [EXEC, "-di", "-dr", "-es", "-dt", "-to", "1", "-fv", FILL, *map(str, tables)],
        input=cmds,
        capture_output=True,
        text=True,
        errors="replace",
        env=XENV,
        timeout=25,
        cwd="/tmp",
    )
    out, lines = {}, r.stdout.splitlines()
    i = 0
    while i < len(lines):
        if m := re.match(r"Evaluation of (\S+) returned object", lines[i]):
            try:
                out[m[1]], i = parse(lines, i + 1)
                continue
            except IndexError:
                pass
        elif m := re.match(r"Evaluation of (\S+) failed with status (\S+)", lines[i]):
            out[m[1]] = "failed"
        elif m := re.match(r"No object was returned from evaluation of (\S+)", lines[i]):
            out[m[1]] = "-"
        i += 1
    return out


def normal(p):
    return re.sub(r"_+(?=\.|$)", "", p)


def check(folder):
    b = str(folder / "all.bin")
    names = subprocess.run([HOST, b, "list"], capture_output=True, text=True, env=ENV).stdout.splitlines()
    quiet = {n.split()[0] for n in names if n.endswith(" quiet")}
    names = [n.split()[0] for n in names]
    try:
        ours = subprocess.run(
            [HOST, b, "eval"], input="\n".join(names) + "\n", capture_output=True, text=True, env=ENV, timeout=40
        )
    except subprocess.TimeoutExpired:
        return folder.name, 0, 1, ["ours takes too long"], []
    mine = dict(l.split(" ", 1) for l in ours.stdout.splitlines() if " " in l)
    crash = ours.stderr.strip().splitlines()[:3] if ours.returncode else []
    try:
        ref = {normal(k): v for k, v in reference(folder, names).items()}
    except subprocess.TimeoutExpired:
        return folder.name, 0, 0, ["acpiexec takes too long"], crash
    same, diff = 0, []
    for n in names:
        a, r = mine.get(n), ref.get(normal(n))
        if r is None:
            continue
        # it prints addresses for devices
        a, r = (re.sub(r"@[^,\]]+", "@", x) for x in (a or "nothing", r))
        if a == r or (n in quiet and (a == "failed") == (r == "failed")):
            same += 1
        else:
            diff.append(f"{n}\n      ours {a[:150]}\n      ref  {r[:150]}")
    return folder.name, same, len(diff), diff, crash


if __name__ == "__main__":
    base, words = pathlib.Path(sys.argv[1]).resolve(), sys.argv[2:]
    dirs = [d for d in sorted(base.iterdir()) if (d / "all.bin").exists() and all(w in d.name for w in words)]
    total = wrong = 0
    with cf.ThreadPoolExecutor(6) as ex:
        for name, same, n, diff, crash in ex.map(check, dirs):
            total += same
            wrong += n
            if n or crash or os.environ.get("V"):
                print(f"{name}: {same} equal, {n} different", *crash, flush=True)
                for d in diff[: int(os.environ.get("SHOW", 5))]:
                    print("   ", d)
    print(f"{len(dirs)} computers: {total} equal, {wrong} different")
    sys.exit(bool(wrong))
