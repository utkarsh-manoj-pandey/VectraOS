#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs several commands side by side without overloading the computer, and shows how each one ended.

    pool.py [-j JOBS] [-t SECONDS] [-n LINES] 'NAME: COMMAND' ...

A new command starts only while the processor is cooler than 80 °C and 3 GB of memory are free; everything runs at a low priority.
Output goes to build/dev/log/NAME.log. Temperature, load and free memory are written to build/dev/load.log every second and forced to
the disk, so that they survive when the computer switches itself off.
"""

import argparse, datetime, os, pathlib, signal, subprocess, sys, threading, time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
DEV = ROOT / "build/dev"


def sensors():
    out = []
    for h in pathlib.Path("/sys/class/hwmon").glob("*"):
        try:
            if (h / "name").read_text().strip() in ("k10temp", "coretemp", "zenpower"):
                out.append(int((h / "temp1_input").read_text()) // 1000)
        except (OSError, ValueError):
            pass
    return max(out, default=0)


def free_mb():
    for line in open("/proc/meminfo"):
        if line.startswith("MemAvailable"):
            return int(line.split()[1]) // 1024
    return 0


def watch(stop, seen, jobs):
    with open(DEV / "load.log", "a") as f:
        while not stop.wait(1):
            t, m = sensors(), free_mb()
            seen[0] = max(seen[0], t)
            seen[1] = min(seen[1], m)
            f.write(
                f"{datetime.datetime.now():%F %T} {t} C, load {os.getloadavg()[0]:.1f}, {m} MB free, {' '.join(jobs)}\n"
            )
            f.flush()
            os.fsync(f.fileno())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-j", type=int, default=3)
    ap.add_argument("-t", type=float, default=110, help="seconds a command may take")
    ap.add_argument("-n", type=int, default=3, help="lines of output to show for each command")
    ap.add_argument("commands", nargs="+")
    a = ap.parse_args()
    (DEV / "log").mkdir(parents=True, exist_ok=True)
    (DEV / "tmp").mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TMPDIR=str(DEV / "tmp"))
    todo = [c.partition(":")[::2] for c in a.commands]
    running, stop, seen, bad, names = {}, threading.Event(), [0, 1 << 30], 0, []
    threading.Thread(target=watch, args=(stop, seen, names), daemon=True).start()
    began = time.time()
    while todo or running:
        if todo and len(running) < a.j and (not running or (sensors() < 80 and free_mb() > 3000)):
            name, cmd = todo.pop(0)
            log = open(DEV / f"log/{name}.log", "w")
            p = subprocess.Popen(
                ["nice", "-n", "10", "bash", "-c", cmd],
                cwd=ROOT,
                env=env,
                stdout=log,
                stderr=subprocess.STDOUT,
                stdin=subprocess.DEVNULL,
                start_new_session=True,
            )
            running[name] = (p, time.time())
            names.append(name)
            time.sleep(0.2)
            continue
        for name, (p, t0) in list(running.items()):
            late = time.time() - t0 > a.t
            if late and p.poll() is None:
                os.killpg(p.pid, signal.SIGTERM)
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    os.killpg(p.pid, signal.SIGKILL)
                    p.wait()
            if p.poll() is not None:
                del running[name]
                names.remove(name)
                bad += p.returncode != 0
                text = (DEV / f"log/{name}.log").read_text(errors="replace").strip().split("\n")
                print(
                    f"== {name}: {'took too long' if late else 'ok' if not p.returncode else f'exit {p.returncode}'}, {time.time() - t0:.0f} s"
                )
                print(
                    "\n".join("   " + x[:260] for x in text[-(a.n if not p.returncode else max(a.n, 14)) :]), flush=True
                )
        time.sleep(0.1)
    stop.set()
    print(f"-- {time.time() - began:.0f} s, at most {seen[0]} C, at least {seen[1]} MB free")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
