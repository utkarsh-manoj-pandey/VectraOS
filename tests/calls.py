#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Random system calls with random arguments, from several processes with several threads at once: calls.py [SEED [MACHINES [SECONDS]]]

tests/calls.c makes the calls as a user without rights, in memory and on a VecFS disk. The kernel must survive this, no process
may stay behind or refuse to end, the memory it needs must not grow from round to round, and the disk has to be in order afterwards."""

import concurrent.futures, pathlib, re, subprocess, sys, tempfile

R = pathlib.Path(__file__).resolve().parent.parent
first, machines, seconds = (list(map(int, sys.argv[1:])) + [1, 6, 80][len(sys.argv) - 1 :])[:3]
SIZES = [(1024, 4, 5), (512, 2, 5), (512, 1, 3), (2048, 4, 8), (256, 2, 4), (768, 3, 12)]  # memory, processors, workers
ROUND = 13
SCRIPT = """
cp /system/test/calls /tmp/calls; chmod 755 /tmp/calls
vecfs mkfs /dev/vda > /dev/null; mkdir /tmp/disk /tmp/w; mount /dev/vda /tmp/disk && mkdir /tmp/disk/w || echo "FAILED: no disk"
for k in $(seq 1 {rounds}); do
    cd /tmp/disk/w; [ $((k % 2)) = 0 ] && cd /tmp/w
    /tmp/calls $(({seed} + k * 1000)) {round} {workers}; echo "code $?"
    cd /; find /tmp/w /tmp/disk/w -mindepth 1 -delete; sync; sleep 0.3
    grep Slab /proc/meminfo
done
umount /tmp/disk; echo "umount $?"
vecfs check /dev/vda | tail -n 1
mount /dev/vda /tmp/disk && umount /tmp/disk && vecfs check /dev/vda | tail -n 1
"""
BAD = re.compile(r"PANIC|BUG|STUCK|LEFT:|INIT:|FAILED|I/O error|corrupt|could not be written|backtrace")


def machine(t, n):
    mem, cpus, workers = SIZES[n % len(SIZES)]
    seed, rounds = first * 100000 + n * 10000, max(2, seconds // (ROUND + 2))
    (t / f"{n}.sh").write_text(SCRIPT.format(seed=seed, rounds=rounds, round=ROUND, workers=workers))
    disk = t / f"{n}.img"
    subprocess.run(["truncate", "-s", "300M", disk], check=True)
    log = t / f"{n}.log"
    guest = [
        sys.executable,
        R / "tools/guest.py",
        "--root",
        "--mem",
        str(mem),
        "--time",
        str(seconds + 40),
        "--log",
        log,
    ]
    subprocess.run(
        [*guest, "--vm", f"--smp {cpus} --disk {disk},virtio", t / f"{n}.sh", t / "calls"], capture_output=True
    )
    disk.unlink()
    text = log.read_text(errors="replace") if log.exists() else ""
    calls = sum(int(x) for x in re.findall(r"(\d+) calls, ", text))
    slab = [int(x) for x in re.findall(r"Slab: +(\d+) kB", text)]
    bad = [x.strip()[:300] for x in text.splitlines() if BAD.search(x)]
    if text.count("code 0") != rounds:
        bad.append(f"{text.count('code 0')} of {rounds} rounds are right")
    if "umount 0" not in text:
        bad.append("the disk can't be unmounted")
    if text.count(": clean") != 2:
        bad.append("the disk is not in order")
    if len(slab) > 2 and slab[-1] - slab[1] > 500 * (len(slab) - 2):
        bad.append(f"the memory of the kernel grows: {slab} kB")
    print(f"{seed}: {mem} MB, {cpus} processors, {workers} workers: {calls} calls, " + ("fine" if not bad else "WRONG"))
    for x in bad[:12]:
        print("   ", x)
    if bad:
        (R / "build/dev").mkdir(exist_ok=True)
        (R / f"build/dev/calls-{seed}.log").write_text(text)
        print(f"    the whole log: build/dev/calls-{seed}.log")
    sys.stdout.flush()
    return not bad


with tempfile.TemporaryDirectory(prefix="calls-", dir=R / "build") as t:
    t = pathlib.Path(t)
    build = ["gcc", f"-specs={R}/build/musl-gcc.specs", "-static", "-O1", "-w", "-o", t / "calls", R / "tests/calls.c"]
    subprocess.run(build, check=True)
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        good = sum(pool.map(lambda n: machine(t, n), range(machines)))
print(f"calls: {good} of {machines} machines are fine")
sys.exit(good != machines)
