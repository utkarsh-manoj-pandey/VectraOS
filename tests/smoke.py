#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Opens every app and every page of Settings once, on the real desktop with 512 MB, and closes it again with Alt+F4. Each one has to stay
open, show something, and end without an error.

usage: tests/smoke.py [WORD ...]          only the apps with one of these words
The pictures go to $OUT. Needs build/vectra-small.iso (or ISO=...)."""

import http.server, os, pathlib, re, subprocess, sys, tempfile, threading
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from PIL import Image

R = pathlib.Path(__file__).resolve().parent.parent
ISO = os.environ.get("ISO", str(R / "build/vectra-small.iso"))
APPS = """files browser terminal editor writer sheets slides notes monitor disks installer calculator screenshot recorder images video music
camera paint clock calendar archiver languages g2048 mines snake help welcome office viewer converter imgstudio vidstudio maps wellbeing
ambience soundrec guide gamestudio dbstudio passwords dictionary assistant cleaner antivirus notepad""".split()
PAGES = """wallpaper themes look icons panel widgets sound splash terminal display network input time apps users security storage languages
about""".split()
GUEST = r"""
sudo chmod 666 /dev/console
say() { echo "SMOKE $*" > /dev/console; }
n=0
while read -r cmd; do
    n=$((n+1)); [ "$cmd" = help ] && cmd=/bin/help         # the shell has a help of its own
    $cmd > /tmp/said 2>&1 < /dev/null & p=$!; sleep 1.2
    if kill -0 $p 2>/dev/null; then say "$n open $(grep VmRSS /proc/$p/status | tr -s ' \t' ' ') $(free -m | grep Mem | tr -s ' ')"
    else wait $p; say "$n gone $? $(head -c 200 /tmp/said)"; calculator & p=$!; sleep 1; fi       # something for Alt+F4
    k=0; while kill -0 $p 2>/dev/null && [ $k -lt 60 ]; do sleep 0.1; k=$((k+1)); done
    if kill -0 $p 2>/dev/null; then say "$n stays"; kill $p; else wait $p; say "$n ended $? $(head -c 200 /tmp/said | tr '\n' ' ')"; fi
done < /tmp/list
say all done
"""


class Files(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        b = s.server.files[s.path]
        s.send_response(200)
        s.send_header("Content-Length", str(len(b)))
        s.end_headers()
        s.wfile.write(b)

    def log_message(s, *a):
        pass


def run(job):
    name, commands, out = job
    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Files)
    web.files = {"/s": GUEST.encode(), "/l": ("\n".join(commands) + "\n").encode()}
    threading.Thread(target=web.serve_forever, daemon=True).start()
    at = f"http://10.0.2.2:{web.server_address[1]}"
    start = f"curl -s {at}/s -o /tmp/s && curl -s {at}/l -o /tmp/list && clear && sh /tmp/s"
    script = [
        f"wait session.started 40; sleep 3; key super+enter; sleep 1.5; shot {out}/{name}-empty.png; type {start}\\n"
    ]
    for i, c in enumerate(commands, 1):
        script.append(
            f"wait SMOKE.{i}.(open|gone) 20; sleep 0.2; shot {out}/{c.replace(' ', '-')}.png; key alt+f4; wait SMOKE.{i}.(ended|stays) 12"
        )
    script.append("wait SMOKE.all.done 10")
    log = out / f"{name}.log"
    cmd = [
        sys.executable,
        R / "tools/vm.py",
        "--iso",
        ISO,
        "--mem",
        "512",
        "--net",
        "virtio-net-pci",
        "--device",
        "intel-hda",
    ]
    r = subprocess.run(
        [*cmd, "--device", "hda-duplex", "--serial", log, "--", "; ".join(script)], capture_output=True, text=True
    )
    return name, commands, r, log.read_text(errors="replace")


def look(name, commands, r, log, out):
    bad = []
    empty = np.asarray(Image.open(out / f"{name}-empty.png").convert("RGB")).astype(int)
    for i, c in enumerate(commands, 1):
        said = dict((k, v.strip()) for k, v in re.findall(rf"SMOKE {i} (open|gone|ended|stays)([^\r\n]*)", log))
        picture = out / f"{c.replace(' ', '-')}.png"
        why = []
        if "open" not in said:
            why.append("did not stay open: " + said.get("gone", "no report"))
        if said.get("ended", "0")[:2].strip() != "0":
            why.append("ended with " + said["ended"])
        if "stays" in said:
            why.append("does not close with Alt+F4")
        if picture.exists():
            now = np.asarray(Image.open(picture).convert("RGB")).astype(int)
            changed = (abs(now - empty).max(axis=2) > 12).mean()
            if changed < 0.01:
                why.append(f"shows nothing new ({changed:.1%} of the screen)")
        kb = re.search(r"VmRSS: (\d+)", said.get("open", ""))
        free = re.search(r"Mem: (\d+) (\d+)", said.get("open", ""))
        print(
            f"{'BAD' if why else 'ok '} {c:22} {int(kb[1]) / 1024 if kb else 0:5.1f} MB, {free[2] if free else '?'} MB in use  {'; '.join(why)}"
        )
        bad += [c] * bool(why)
    for line in re.findall(r"[^\r\n]*(?:segfault|killed by|PANIC|BUG:|out of memory|crashed)[^\r\n]*", log):
        print("BAD log:", line)
        bad.append(line)
    if r.returncode:
        print(r.stdout[-600:] + r.stderr[-600:])
        bad.append(name)
    return bad


with tempfile.TemporaryDirectory(prefix="vectra-smoke-") as t:
    out = pathlib.Path(os.environ.get("OUT", t)).resolve()
    out.mkdir(parents=True, exist_ok=True)
    words = sys.argv[1:]
    todo = [c for c in APPS + ["settings " + p for p in PAGES] if not words or any(w in c for w in words)]
    parts = [todo[i::3] for i in range(3)]
    jobs = [(f"part{i}", p, out) for i, p in enumerate(parts) if p]
    with ThreadPoolExecutor(3) as ex:
        bad = [b for res in ex.map(run, jobs) for b in look(*res, out)]
print(f"smoke: {len(todo)} opened and closed, {len(bad)} problems")
sys.exit(bool(bad))
