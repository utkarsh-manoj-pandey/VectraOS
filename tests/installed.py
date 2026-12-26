#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Changes things on installed systems as Settings does, and checks after a restart that they are still there: accounts, passwords, automatic
login, computer name, time zone, boot screen, the passphrase of an encrypted disk, and the language pack.

usage: tests/installed.py [plain] [crypt] [packs]     one machine each, two at the same time, about a minute and a half. "packs" needs
                                                      build/vectra.iso with the languages. KEEP=DIR keeps the logs of the machines"""

import http.server, os, pathlib, shutil, socket, subprocess, sys, tempfile, threading
from concurrent.futures import ThreadPoolExecutor

R = pathlib.Path(__file__).resolve().parent.parent
PY = sys.executable
CONF = """disk={dev}
user=ada
full=Ada Lovelace
password=secret1
host=ada-pc
tz=CET-1CEST,M3.5.0,M10.5.0/3
langs={langs}
pass={pw}
set=theme=Aurora
set=keymap=us
"""
HEAD = r"""
ok() { name=$1; shift; if "$@" > /tmp/o 2>&1; then echo "ok $name"; else echo "BAD $name: $(head -c 300 /tmp/o)"; fi; }
no() { name=$1; shift; if "$@" > /tmp/o 2>&1; then echo "BAD $name was allowed"; else echo "ok $name refused"; fi; }
is() { [ "$2" = "$3" ] && echo "ok $1" || echo "BAD $1: '$2' instead of '$3'"; }
"""
TAIL = "\necho end\n"
CHANGE = r"""
no "computer name without the password" vsys hostname other
no "a wrong password" vsys authorize nonsense
ok "the right password" vsys authorize secret1
ok "computer name" vsys hostname new-name
no "a computer name with a space" vsys hostname "new name"
ok "time zone" vsys timezone JST-9
is "time zone now" "$(env -u TZ date +%Z%z)" "JST+0900"
no "a time zone that is none" vsys timezone "12:34"
ok "a new account" vsys adduser bob "Bob Builder" "bobs word" 0
no "an account twice" vsys adduser bob "Bob Builder" "bobs word" 0
no "an account with a strange name" vsys adduser "../bob" "Bob" "bobs word" 0
ok "a second new account" vsys adduser eve "Eve" "eves word" 1
no "removing oneself" vsys deluser ada
ok "own name" vsys fullname "Augusta Ada King"
no "new password with a wrong old one" vsys password secret9 secret2
ok "new password" vsys password secret1 "secret2 ü"
no "the old password afterwards" vsys verify secret1
ok "the new password" vsys verify "secret2 ü"
ok "boot screen" vsys bootconf splash neon
no "a boot screen with a line break" vsys bootconf splash "neon
cmdline: evil"
ok "firewall with an open port" vsys firewall 1 22
ok "automatic login" vsys autologin 1
echo "kept" > ~/Documents/note.txt; chmod 640 ~/Documents/note.txt; ln -s note.txt ~/Documents/link
"""
KEPT = r"""
is "computer name" "$(hostname)" "new-name"
is "time zone" "$(date +%Z%z)" "JST+0900"
is "own name" "$(grep ^ada: /etc/passwd | cut -d: -f5)" "Augusta Ada King"
is "logged in automatically" "$(id -un)" "ada"
is "boot screen" "$(tr ' ' '\n' < /proc/cmdline | grep splash)" "splash=neon"
is "a file" "$(cat ~/Documents/link) $(stat -c %a ~/Documents/note.txt)" "kept 640"
is "groups of a plain account" "$(id -nG bob | tr ' ' '\n' | grep -c admin)" "0"
is "groups of an administrator" "$(id -nG eve | tr ' ' '\n' | grep -c admin)" "1"
no "the permission to change things" vsys hostname other
no "reading the password file" cat /etc/shadow
no "reading the files of others" ls /home/bob
ok "the new password" vsys authorize "secret2 ü"
ok "removing an account" vsys deluser eve
is "the removed account" "$(grep -c ^eve: /etc/passwd)" "0"
ok "login screen again" vsys autologin 0
ok "boot screen" vsys bootconf splash aurora
"""
BOB = r"""
is "the other person" "$(id -un) $HOME" "bob /home/bob"
no "changing things as a plain account" vsys authorize "bobs word"
no "the files of others" ls /home/ada/Documents
ok "own files" sh -c "echo x > ~/Documents/own && cat ~/Documents/own"
is "boot screen" "$(tr ' ' '\n' < /proc/cmdline | grep splash)" "splash=aurora"
"""
CRYPT = r"""
dev=/dev/nvme0n1p3
no "another passphrase without the password" vsys cryptchange "$dev" "open sesame" "Zyß-1"
ok "the password" vsys authorize secret1
no "another passphrase with a wrong old one" vsys cryptchange "$dev" "open sesam" "Zyß-1"
ok "another passphrase" vsys cryptchange "$dev" "open sesame" "Zyß-1"
ok "keyboard for the passphrase" vsys bootconf keymap de
"""

RUNS = r"""
lang() {
    is "Python$1" "$(python3 -c 'import ssl, sqlite3; print(6 * 7)' 2>&1)" "42"
    is "PHP and its extensions$1" "$(php -r 'echo function_exists("curl_init"), strlen(openssl_random_pseudo_bytes(8));' 2>&1)" "18"
    is "Java$1" "$(cd /tmp; echo 'void main() { IO.println(6 * 7); }' > J.java; java J.java 2>&1)" "42"
    is "where the languages are$1" "$(vsys packs | head -1)" "disk"
}
"""
PACKS = r"""
lang ""
no "removing the languages without the password" vsys packs-remove
ok "the password" vsys authorize secret1
python3 -c 'import time; time.sleep(60)' & sleep 1.5
no "removing the languages while one runs" vsys packs-remove
kill $!; wait $! 2>/dev/null
free0=$(df -k / | awk 'END { print $4 }')
ok "removing the languages" vsys packs-remove
free1=$(df -k / | awk 'END { print $4 }')
is "room on the disk afterwards" "$(( (free1 - free0) / 1024 > 500 ))" "1"
no "Python afterwards" python3 -c 1
is "the light version afterwards" "$(micropython -c 'print(6 * 7)')" "42"
is "settings of the removed programs" "$(ls -d /etc/php* /etc/terminfo /etc/ssl/openssl.cnf 2>/dev/null)" ""
is "where the languages are now" "$(vsys packs | head -1)" "none"
is "the start medium has them" "$(vsys packs | awk 'NR == 4 { print ($1 > 600000000) }')" "1"
ok "getting them from the start medium" vsys packs-install
no "removing them meanwhile" vsys packs-remove
i=0; while [ $i -lt 200 ] && ! grep -qE '^(DONE|ERROR)' /run/disks.log; do sleep 0.3; i=$((i + 1)); done
is "the last message" "$(tail -n 1 /run/disks.log)" "DONE The languages are installed"
ok "using them at once" vsys remount-packs
lang " again"
echo "kept" > ~/Documents/note.txt
"""
UPDATED = r"""
lang " after the update"
is "a file" "$(cat ~/Documents/note.txt)" "kept"
free=$(df -k / | awk 'END { print $4 }')
head -c 64M /dev/urandom > /tmp/piece  # the same piece over and over is quick, and too large to be compressed
n=$(( (free - 400000) / 65536 ))
ok "filling the disk" sh -c "for i in \$(seq $n); do cat /tmp/piece || exit 1; done > ~/big"
is "its size" "$(stat -c %s ~/big)" "$((n * 67108864))"
sha256sum < /tmp/piece > ~/sum
"""
REFUSED = r"""
lang " after the refused update"
is "the languages alone" "$(ls /packs | tr '\n' ' ')" "lang langs.img "
is "the beginning of the large file" "$(head -c 64M ~/big | sha256sum)" "$(cat ~/sum)"
is "the end of the large file" "$(tail -c 64M ~/big | sha256sum)" "$(cat ~/sum)"
"""


def run(cmd, **k):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True, errors="replace", **k)


class Files(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        s.send_response(200)
        s.send_header("Content-Length", str(len(s.server.script)))
        s.end_headers()
        s.wfile.write(s.server.script)

    def log_message(s, *a):
        pass


class Machine:
    def __init__(s, t, name, kind, dev, boot, pw, medium=None):
        s.t, s.name, s.kind, s.dev, s.boot, s.pw, s.medium, s.out, s.n = t, name, kind, dev, boot, pw, medium, [], 0
        s.img = t / f"{name}.img"
        subprocess.run(["truncate", "-s", "4000000000", s.img], check=True)
        s.install(CONF.format(dev=dev, pw=pw, langs=int(bool(medium))))

    def install(s, conf, answer="DONE"):
        f = s.t / f"{s.name}.sh"
        wait = "i=0; while [ $i -lt 100 ] && [ ! -e /run/langs-ready ]; do sleep 0.1; i=$((i + 1)); done\n"
        f.write_text(
            (wait if s.medium else "")
            + f"cat > /tmp/i <<E\n{conf}E\n/system/bin/vinstall --run /tmp/i | grep -v '^P '\n"
        )
        disks = f"--disk {s.img},{s.kind}" + (f" --disk {s.medium},usb,ro" if s.medium else "")
        g = run([PY, R / "tools/guest.py", "--root", "--mem", "512", "--time", "100", "--vm", disks, f])
        if answer not in g.stdout:
            s.out.append("BAD the installation: " + (g.stdout + g.stderr)[-600:])
        elif answer != "DONE":
            s.out.append(f"ok {answer}")

    def start(s, what, before, script, medium=False, more=()):
        """starts from the disk, does what is needed to get a session, and runs a shell script in it"""
        s.n += 1
        web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Files)
        web.script = (HEAD + script + TAIL).encode()
        threading.Thread(target=web.serve_forever, daemon=True).start()
        srv = socket.create_server(("127.0.0.1", 0))
        srv.settimeout(100)
        said = []

        def listen():
            try:
                c, _ = srv.accept()
                with c, c.makefile(errors="replace") as f:
                    said.extend(x.rstrip("\n") for x in f)
            except OSError:
                pass

        ear = threading.Thread(target=listen, daemon=True)
        ear.start()
        a, b = web.server_address[1], srv.getsockname()[1]
        go = f"curl -s http://10.0.2.2:{a}/s -o /tmp/s && sh /tmp/s 2>&1 | nc 10.0.2.2 {b}\\; vsys poweroff"
        log = s.t / f"{s.name}-{s.n}.log"
        steps = f"{before}; wait session.started 40; sleep 2.5; key super+enter; sleep 1.5; type {go}\\n; wait powering.off 100; sleep 0.5"
        cmd = [PY, R / "tools/vm.py", "--mem", "512", *s.boot, "--net", "virtio-net-pci", "--disk", f"{s.img},{s.kind}"]
        cmd += more
        if medium:
            cmd += ["--disk", f"{s.medium},usb,ro"]
        r = run([*cmd, "--serial", log, "--", steps], timeout=170)
        ear.join(3)
        srv.close()
        if os.environ.get("KEEP"):
            shutil.copy(log, os.environ["KEEP"])
        s.out += [f"{x}   ({what})" for x in said if x != "end"]
        if said[-1:] != ["end"]:
            s.out.append(f"BAD {what}: no complete report. {(r.stdout + r.stderr)[-500:]}")
        return log.read_text(errors="replace")


def plain(t):
    m = Machine(t, "plain", "virtio", "vda", [], "")
    login = "wait login.screen 40; sleep 1; type {}\\n"
    m.start("first start", login.format("secret1"), CHANGE)
    m.start("second start", "sleep 1", KEPT)
    # the login screen shows the last person first; Tab goes to the next one
    m.start("as the other person", "wait login.screen 40; sleep 1; key tab; sleep 0.5; type bobs word\\n", BOB)
    return m.out


def crypt(t):
    m = Machine(t, "crypt", "nvme", "nvme0n1", ["--uefi"], "open sesame")
    ask = "wait asking.for.the.passphrase 40; sleep 1; type {}\\n; "
    login = "wait login.screen 40; sleep 1; type secret1\\n"
    m.start("first start", ask.format("open sesame") + login, CRYPT)
    # Everything that can happen while the passphrase is asked must leave the question alone: Shift, Caps Lock, volume keys, clicks, a
    # stick and a keyboard that are plugged in, a network that goes and comes. (Each of these has ended it once.)
    stick = t / "stick.img"
    subprocess.run(["truncate", "-s", "16M", stick], check=True)
    poke = "key shift; key caps_lock; key caps_lock; key volumeup; key audiomute; click 30 30; click right 640 300; hmp set_link n0 off; sleep 0.3; "
    poke += "hmp set_link n0 on; hmp device_add usb-kbd,bus=x1.0; sleep 1.5; "
    # Zyß-1 on a German keyboard are the keys that write Yz-/1 on an American one
    log = m.start(
        "new passphrase",
        ask.format("open sesame") + "sleep 2.5; " + poke + "type Yz-/1\\n; " + login,
        'ok "a session" true',
        more=["--disk", f"{stick},usb"],
    )
    m.out.append(
        "ok the question came once"
        if log.count("asking for the passphrase") == 1 and "signal" not in log
        else "BAD the program that asks has crashed"
    )
    return m.out


def packs(t):
    m = Machine(t, "packs", "virtio", "vda", [], "open sesame", ISO)
    go = "wait asking.for.the.passphrase 40; sleep 1; type open sesame\\n; wait login.screen 40; sleep 1; type secret1\\n"
    m.start("with the languages", go, RUNS + PACKS, medium=True)
    m.install("disk=vda\nupdate=1\nlangs=1\npass=open sesame\n")
    m.start("after an update", go, RUNS + UPDATED)
    m.install("disk=vda\nupdate=1\nlangs=1\npass=open sesame\n", "ERROR The new languages need ")
    m.start("after a refused update", go, RUNS + REFUSED)
    return m.out


ISO = pathlib.Path(os.environ.get("ISO", R / "build/vectra.iso"))
ALL = {"plain": plain, "crypt": crypt, "packs": packs}
todo = [n for n in ALL if n in sys.argv[1:]] or [n for n in ALL if n != "packs" or ISO.exists()]
with tempfile.TemporaryDirectory(prefix="vectra-installed-", dir=R / "build") as t, ThreadPoolExecutor(2) as ex:
    good = bad = 0
    for name, res in [(n, ex.submit(ALL[n], pathlib.Path(t))) for n in todo]:
        for x in res.result():
            good += x.startswith("ok ")
            bad += not x.startswith("ok ")
            if not x.startswith("ok ") or os.environ.get("V"):
                print(f"{name}: {x}")
print(f"installed: {good} passed, {bad} failed")
sys.exit(bad > 0)
