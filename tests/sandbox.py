#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Starts a live system with the desktop, runs a hostile app (tests/boxed.c) that is locked in like the browser, and checks that neither the
desktop nor the system service lets it out. Needs build/vectra-small.iso (or ISO=...)."""

import http.server, os, pathlib, re, socket, subprocess, sys, tempfile, threading

R = pathlib.Path(__file__).resolve().parent.parent
ISO = os.environ.get("ISO", str(R / "build/vectra-small.iso"))
subprocess.run(["make", "-s", "-j6", "build/user/boxed"], cwd=R, check=True)
said, lock = [], threading.Lock()


class Files(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        b = (R / "build/user/boxed").read_bytes()
        s.send_response(200)
        s.send_header("Content-Length", str(len(b)))
        s.end_headers()
        s.wfile.write(b)

    def log_message(s, *a):
        pass


def listen(srv):
    while True:
        try:
            c, _ = srv.accept()
        except OSError:
            return
        with c, c.makefile(errors="replace") as f:
            for line in f:
                with lock:
                    said.append(line.strip())


web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Files)
threading.Thread(target=web.serve_forever, daemon=True).start()
srv = socket.create_server(("127.0.0.1", 0))
threading.Thread(target=listen, args=(srv,), daemon=True).start()
p, q = web.server_address[1], srv.getsockname()[1]
with tempfile.TemporaryDirectory(prefix="vectra-box-") as t:
    cmd = f"curl -s http://10.0.2.2:{p}/b -o /tmp/b && chmod +x /tmp/b && /tmp/b 10.0.2.2 {q} && sleep 1 && /tmp/b 10.0.2.2 {q} check"
    r = subprocess.run(
        [
            sys.executable,
            R / "tools/vm.py",
            "--iso",
            ISO,
            "--net",
            "virtio-net-pci",
            "--serial",
            f"{t}/log",
            "--",
            f"wait session started 25; sleep 3; key super+enter; sleep 1.5; type {cmd}\\n; wait boxed is sandboxed and may not start: files 25; sleep 9; shot {os.environ.get('OUT', t)}/sandbox.png",
        ],
        capture_output=True,
        text=True,
    )
    log = pathlib.Path(f"{t}/log").read_text(errors="replace")
refused = len(re.findall(r"aura: boxed is sandboxed and may not start", log))
good = sum(x.startswith("ok ") for x in said)
bad = [x for x in said if x.startswith("BAD")]
print("\n".join(bad))
print(
    f"{good} checks passed, {len(bad)} failed; the desktop refused {refused} of 26 requests; {next((x for x in said if x.startswith('terminals')), 'no second report')}"
)
if r.returncode or len(said) != 17:
    print(r.stdout[-1500:], said)
sys.exit(bool(bad or r.returncode or refused != 26 or len(said) != 17))
