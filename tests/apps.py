#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Drives the VectraOS apps on the build machine, without a desktop: every case starts an app (built with memory checkers) in its own
home folder, sends keys and clicks, and looks at the files that come out.

    python3 tests/apps.py [NAME ...]        only the cases whose name contains one of the words
"""

import concurrent.futures as cf, os, pathlib, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = pathlib.Path(os.environ.get("BIN", ROOT / "build/host")).resolve() / "vapps"
TOOLS = ROOT / "build/host/tools"  # programs of VectraOS that the apps start
CASES = []


def case(
    name,
    app,
    args,
    script,
    files=None,
    want=None,
    size="1000x640",
    conf="anim=0\nui_sounds=0\n",
    said=None,
    limit=60,
    check=None,
    env=None,
    ends=0,
):
    """files: created first; want: file -> text, or a function that gets the text; said: words that have to appear on standard error;
    ends: the exit code"""
    CASES.append(
        dict(
            name=name,
            app=app,
            args=args,
            script=script,
            files=files or {},
            want=want or {},
            size=size,
            conf=conf,
            said=said or [],
            limit=limit,
            check=check,
            env=env or {},
            ends=ends,
        )
    )


def run(c):
    memory = (
        "/dev/shm" if os.path.isdir("/dev/shm") else None
    )  # a busy disk takes a second to save a file, scripts do not wait
    with tempfile.TemporaryDirectory(prefix="vx-app-", dir=memory) as t:
        home = pathlib.Path(t)
        for name, text in {".config/aura/settings.conf": c["conf"], **c["files"]}.items():
            p = home / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(
                text
                if isinstance(text, bytes)
                else text.replace("~/", t + "/").encode()
                if text.startswith("vectra-files") or name.startswith(".config")
                else text.encode()
            )
        script = "\n".join(s.strip() for s in c["script"].strip().split("\n")).replace("~", t)
        env = dict(
            PATH=f"{TOOLS}:" + os.environ["PATH"],
            HOME=t,
            USER="demo",
            SHELL="/bin/sh",
            LANG="C.UTF-8",
            AURA_SHARE=str(ROOT / "build/share"),
            AURA_HEADLESS=str(home / "out.png"),
            AURA_SIZE=c["size"] + "@1",
            AURA_SCRIPT=script,
            ASAN_OPTIONS="detect_leaks=0:abort_on_error=0",
            UBSAN_OPTIONS="print_stacktrace=1",
            TZ="UTC",
        )
        env.update(c["env"])
        try:
            r = subprocess.run(
                [str(BIN), c["app"], *[a.replace("~", t) for a in c["args"]]],
                env=env,
                cwd=t,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=c["limit"],
                text=True,
                errors="replace",
            )
        except subprocess.TimeoutExpired as e:
            return c["name"], "does not finish\n" + str(e.stdout or "")[-1500:]
        out = r.stdout.replace(t, "~")
        if r.returncode != c["ends"]:
            return c["name"], f"ended with {r.returncode}\n{out[-2500:]}"
        for w in c["said"]:
            if w not in out:
                return c["name"], f"did not say {w!r}:\n{out[-1500:]}"
        for name, want in c["want"].items():
            p = home / name
            got = p.read_bytes() if p.exists() else None
            if want is None:
                if got is not None:
                    return c["name"], f"{name} should not exist"
                continue
            if got is None:
                return c["name"], f"{name} was not written\n{out[-1500:]}"
            if callable(want):
                e = want(got)
                if e:
                    return c["name"], f"{name}: {e}"
            elif got != (want if isinstance(want, bytes) else want.encode()):
                return c["name"], f"{name}:\n--- expected\n{want}\n--- found\n{got.decode(errors='replace')}\n---"
        if c["check"]:
            try:
                e = c["check"](home, out)
            except Exception as x:
                e = f"{type(x).__name__}: {x}\n{out[-1500:]}"
            if e:
                return c["name"], e
    return c["name"], None


def load():
    d = pathlib.Path(__file__).resolve().parent / "cases"
    for f in sorted(d.glob("*.py")):
        exec(compile(f.read_text(), str(f), "exec"), {"case": case, "ROOT": ROOT})


def main():
    load()
    words = sys.argv[1:]
    todo = [c for c in CASES if not words or any(w in c["name"] for w in words)]
    if subprocess.run(
        ["make", "-s", f"-j{os.cpu_count()}", "build/host/vapps", "build/host/box", "build/share/fonts/ok"], cwd=ROOT
    ).returncode:
        sys.exit("the build failed")
    TOOLS.mkdir(exist_ok=True)
    for t in ("tar", "zip", "unzip", "gzip"):
        if not (TOOLS / t).exists():
            (TOOLS / t).symlink_to("../box")
    bad = 0
    with cf.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as ex:
        for name, err in ex.map(run, todo):
            if err:
                bad += 1
                print(f"FAIL {name}: {err}")
    print(f"{len(todo) - bad} of {len(todo)} app tests passed")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
