# SPDX-License-Identifier: GPL-3.0-or-later
"""The small apps: System Guide, Antivirus, Passwords, Dictionary, Notepad, Sound Recorder, Cleaner."""

import base64, hashlib, hmac, struct, subprocess, time

EXTRA = {"AURA_EXTRA": f"{ROOT}/build/extra"}


def shows(*words, absent=(), file="l"):
    def look(home, out):
        t = (home / file).read_text(errors="replace")
        for w in words:
            if w not in t:
                return f"“{w}” is not there:\n{t[:1500]}"
        for w in absent:
            if w in t:
                return f"“{w}” should not be there:\n{t[:1500]}"

    return look


# System Guide
case(
    "guide: a search in own words",
    "guide",
    [],
    "wait 0.3\ntype copy a file\nwait 0.4\nlist ~/l",
    check=shows("\tcp\n", "Copy files and directories"),
)
case(
    "guide: what each part of a command does",
    "guide",
    [],
    "wait 0.3\ntype tar czf a.tgz b\nkey enter\nwait 0.4\nlist ~/l",
    check=shows("What this command does", "Pack and unpack archives", "a.tgz"),
)
case("guide: try an example", "guide", ["df"], "wait 0.4\nclick @Try", said=["launch: terminal --type"])
case(
    "guide: in the terminal",
    "guide",
    ["--explain", "tar czf a.tgz b"],
    "",
    check=lambda home, out: None if "tar" in out and "a.tgz" in out else out,
)

# Antivirus. The text is the harmless one that every scanner knows for tests
EICAR = "X5O!P%@AP[4\\PZX54(P^)7CC)7}$" + "EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*"
case(
    "antivirus: a folder",
    "antivirus",
    ["--scan", "~/Downloads"],
    "",
    {"Downloads/a.com": EICAR, "Downloads/b.txt": "nothing"},
    ends=1,
    check=lambda home, out: None if "Test.EICAR" in out and "a.com" in out and "b.txt" not in out else out,
)
case(
    "antivirus: nothing found",
    "antivirus",
    ["--scan", "~/Documents"],
    "",
    {"Documents/b.txt": "nothing"},
    check=lambda home, out: None if "EICAR" not in out else out,
)

# Passwords
VAULT = "wait 0.3\ntype long secret words\nkey tab\ntype long secret words\nclick 500 443\nwait 2\n"


def totp(secret, t):
    k = hmac.new(base64.b32decode(secret), struct.pack(">Q", t // 30), hashlib.sha1).digest()
    o = k[-1] & 15
    return f"{(struct.unpack('>I', k[o : o + 4])[0] & 0x7FFFFFFF) % 1000000:06d}"


def vault_is_closed(home, out):
    f = [p for p in home.rglob("*") if p.is_file() and p.name not in ("l", "list.csv") and p.suffix != ".png"]
    if not any("vault" in p.name or "passwords" in p.name for p in f):
        return f"no vault among {[p.name for p in f]}"
    for p in f:
        for w in (b"hunter2", b"example.org", b"anna"):
            if w in p.read_bytes():
                return f"{w} can be read in {p.name}"
        if p.stat().st_mode & 0o077 and "vault" in p.name:
            return f"others can read {p.name}"


CSV = "name,url,username,password,note\nMail,https://mail.example.org,anna,hunter2,\nBank,https://bank.example.org,anna,Xk3!f8Zq#p01,call first\n"
case(
    "passwords: a list from a browser, and nothing of it in the open",
    "passwords",
    [],
    VAULT + "click @Import a list…\nwait 0.4\nclick @list.csv\nkey enter\nwait 0.6\nlist ~/l",
    {"list.csv": CSV},
    check=lambda home, out: shows("Mail", "Bank")(home, out) or vault_is_closed(home, out),
)


def code_is_right(home, out):
    t = (home / "l").read_text(errors="replace").replace(" ", "")
    now = int(time.time())
    if not any(totp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", now - d) in t for d in (0, 30)):
        return f"the code should be {totp('GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ', now)}:\n{t[-900:]}"


case(
    "passwords: codes for the second step of a login",
    "passwords",
    [],
    VAULT
    + "key ctrl+n\nwait 0.3\nclick 600 146\ntype Mail\nclick 600 210\ntype anna\nclick 600 274\ntype hunter2\nclick 600 422\ntype GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ\nclick @Save\nwait 0.5\nlist ~/l",
    check=lambda home, out: code_is_right(home, out) or vault_is_closed(home, out),
)
case(
    "passwords: the wrong password does not open it",
    "passwords",
    [],
    VAULT + "click @Lock\nwait 0.4\ntype long secret word\nkey enter\nwait 1.5\nlist ~/l",
    check=shows("password", absent=["Generator", "Check-up"]),
)

# Dictionary
case(
    "dictionary: a word",
    "dictionary",
    ["tram"],
    "wait 0.5\nlist ~/l",
    env=EXTRA,
    check=shows("streetcar", "synonyms", "noun", "verb"),
)
case(
    "dictionary: a pattern",
    "dictionary",
    [],
    "wait 0.4\ntype b?ll\nwait 0.5\nlist ~/l",
    env=EXTRA,
    check=shows("ball", "bell", "bill", "bull"),
)
case("dictionary: a form of a word", "dictionary", ["geese"], "wait 0.5\nlist ~/l", env=EXTRA, check=shows("goose"))
case(
    "dictionary: a word of the page opens",  # it was freed while the rest of the page was still being drawn
    "dictionary",
    ["tram"],
    "wait 0.5\nclick @streetcar\nwait 0.4\nlist ~/l\nclick @tram\nwait 0.4",
    env=EXTRA,
    check=shows("streetcar", "trolley", "tram"),
)
case(
    "dictionary: mistyped",
    "dictionary",
    [],
    "wait 0.4\ntype recieve\nkey enter\nwait 2.5\nlist ~/l",
    env=EXTRA,
    check=shows("receive"),
)

# Notepad
case(
    "notepad: a new file",
    "notepad",
    [],
    "wait 0.2\ntype hello\nkey ctrl+s\nwait 0.3\nkey ctrl+a\ntype new.txt\nkey enter\nwait 0.3",
    want={"new.txt": "hello"},
)
case(
    "notepad: ends of lines from Windows stay",
    "notepad",
    ["~/w.txt"],
    "wait 0.2\nkey ctrl+end\ntype x\nkey ctrl+s\nwait 0.3",
    {"w.txt": b"one\r\ntwo\r\n"},
    {"w.txt": b"one\r\ntwo\r\nx"},
)
case(
    "notepad: UTF-16 stays UTF-16",
    "notepad",
    ["~/u.txt"],
    "wait 0.2\nkey ctrl+end\ntype €\nkey ctrl+s\nwait 0.3",
    {"u.txt": "\ufeffäö".encode("utf-16-le")},
    {"u.txt": "\ufeffäö€".encode("utf-16-le")},
)

case(
    "notepad: letters of an old program stay as they are",
    "notepad",
    ["~/o.txt"],
    "wait 0.2\nkey ctrl+end\ntype ß\nkey ctrl+s\nwait 0.3\nlist ~/l",
    {"o.txt": b"Stra\xdfe \x80 5\n"},
    {"o.txt": b"Stra\xdfe \x80 5\n\xdf"},
    check=shows("Straße € 5", "Windows 1252"),
)
case(
    "notepad: a letter that the old kind does not have",
    "notepad",
    ["~/o.txt"],
    "wait 0.2\nkey ctrl+end\ntype Ω\nkey ctrl+s\nwait 0.3\nlist ~/l",
    {"o.txt": b"\xfc\n"},
    {"o.txt": "ü\nΩ".encode()},
    check=shows("button\tUTF-8", "does not have all of these letters", absent=["button\tWindows"]),
)
case(
    "notepad: a file is saved as UTF-16",
    "notepad",
    ["~/o.txt"],
    "wait 0.2\nclick @UTF-8\nwait 0.2\nclick @UTF-16\nwait 0.2\nkey ctrl+s\nwait 0.3",
    {"o.txt": "a😀\n".encode()},
    {"o.txt": "\ufeffa😀\n".encode("utf-16-le")},
)
case(
    "notepad: no text",
    "notepad",
    ["~/o.txt"],
    "wait 0.2\nlist ~/l",
    {"o.txt": b"\x7fELF\0\0\1"},
    check=shows("not a text file"),
)

case(
    "notepad: a file is chosen with the keys",
    "notepad",
    [],
    "wait 0.2\nkey ctrl+o\nwait 0.4\nkey down\nkey enter\nwait 0.4\nkey down\nkey down\nkey enter\nwait 0.4\nlist ~/l",
    {"T/a.txt": "first", "T/b.txt": "second"},
    check=shows("second", absent=["first"]),
)

# Sound Recorder: on the build machine the microphone gives silence or a tone


def recording(home, out):
    f = list((home / "Music/Recordings").glob("*.flac"))
    if len(f) != 1:
        return f"{len(f)} recordings\n{out[-500:]}"
    r = subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", f[0]],
        capture_output=True,
        text=True,
    )
    if r.stderr or not 0.8 < float(r.stdout) < 3:
        return f"{f[0].name}: {r.stdout} {r.stderr}"


case(
    "soundrec: a recording", "soundrec", [], "wait 0.4\nclick @Record\nwait 1.2\nclick @Stop\nwait 0.8", check=recording
)

# Cleaner: only what does not delete anything of the build machine
case(
    "cleaner: the same file twice",
    "cleaner",
    ["duplicates"],
    "wait 0.3\nclick @Duplicates\nwait 1\nlist ~/l",
    {"Documents/a.bin": b"x" * 9000, "Music/b.bin": b"x" * 9000, "Music/c.bin": b"y" * 9000},
    check=shows("a.bin", "b.bin", absent=["c.bin"]),
)
