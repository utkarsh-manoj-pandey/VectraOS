#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds langs.img, the language pack: full toolchains from Alpine Linux packages, unmodified, in a read-only VecFS image.

VectraOS implements the system calls these programs expect, so they run as they are. Every package is checked against the
hash chain index -> control block -> data block before it is unpacked. Versions and hashes land in tools/langs.lock.
"""

import argparse, base64, concurrent.futures as cf, gzip, hashlib, io, os, pathlib, re, shutil, struct, subprocess, sys, tarfile, time, urllib.request, zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
BASE = "https://dl-cdn.alpinelinux.org/alpine/edge"
WANT = """python3 python3-pyc py3-pip gcc g++ musl-dev binutils make go rust cargo openjdk25-jdk nodejs npm typescript ruby ruby-irb
perl php85 php85-mbstring php85-curl php85-openssl lua5.5 ca-certificates-bundle
bash git patch openssh-client-default sqlite""".split()
SKIP = re.compile(
    r"^(usr/share/(man|doc|info|locale|gtk-doc|bash-completion|zsh|fish|applications|icons|licenses/spdx|vim)/|usr/lib/go/(test|api|doc|misc)/|usr/lib/rustlib/.*/(share|etc)/|"
    r"usr/lib/jvm/[^/]+/(demo|man|jmods|legal|lib/src\.zip)|usr/lib/python3[^/]*/(test|idlelib|turtledemo)/|usr/lib/python3[^/]*/config-|usr/lib/node_modules/npm/(docs|man)/|"
    r"(var|run|proc|sys|dev|tmp|home|root|media|mnt|srv|opt)(/|$)|\.|etc/(init\.d|conf\.d|apk|crontabs|alsa|network|udhcpc|logrotate\.d|profile\.d|pkcs11|securetty|ssl1\.1|ca-certificates|busybox-paths\.d)|"
    r"etc/.*(\.dist|\.example)$)"
)
GO_TESTS = re.compile(r"^usr/lib/go/src/.*(_test\.go|/testdata/)")

SOURCES = """The programs in this folder tree are packages of Alpine Linux (edge), unchanged. For each package: its licence, its home
page, and the recipe it was built from, with the commit of https://gitlab.alpinelinux.org/alpine/aports that holds the
recipe and its patches. The original archives are at https://distfiles.alpinelinux.org/distfiles/edge/ and at the home
pages. The text of the GNU licences is in /system/share/licenses.
"""


def fetch(url, tries=4):
    for t in range(tries):
        try:
            with urllib.request.urlopen(
                urllib.request.Request(url, headers={"User-Agent": "python-urllib"}), timeout=60
            ) as r:
                return r.read()
        except Exception as e:
            if t == tries - 1:
                raise SystemExit(f"cannot download {url}: {e}")
            time.sleep(2 * (t + 1))


def split3(blob):
    """Splits an apk into its gzip members: signature, control, data."""
    parts, pos = [], 0
    for _ in range(3):
        d = zlib.decompressobj(31)
        at = pos
        while not d.eof:
            chunk = blob[at : at + 65536]
            if not chunk:
                raise ValueError("truncated package")
            d.decompress(chunk)
            at += len(chunk)
        end = at - len(d.unused_data)
        parts.append(blob[pos:end])
        pos = end
    return parts


def load_index():
    pk, prov = {}, {}
    for repo in ("main", "community"):
        t = tarfile.open(
            fileobj=io.BytesIO(fetch(f"{BASE}/{repo}/x86_64/APKINDEX.tar.gz")), mode="r:gz", ignore_zeros=True
        )
        for block in t.extractfile("APKINDEX").read().decode().split("\n\n"):
            f = {l[0]: l[2:] for l in block.split("\n") if len(l) > 2 and l[1] == ":"}
            if "P" not in f or f["P"] in pk:
                continue
            f["repo"] = repo
            pk[f["P"]] = f
            for p in f.get("p", "").split():
                prov.setdefault(re.split(r"[<>=~]", p)[0], []).append(f["P"])
    return pk, prov


def resolve(pk, prov, want):
    done, todo = {}, list(want)
    while todo:
        n = re.split(r"[<>=~]", todo.pop())[0]
        if n.startswith("!"):
            continue
        if n not in pk:
            c = prov.get(n)
            if not c:
                raise SystemExit(f"no package provides {n}")
            if any(x in done for x in c):
                continue
            n = max(c, key=lambda x: int(pk[x].get("k", 0)))
        if n in done:
            continue
        done[n] = pk[n]
        todo += pk[n].get("D", "").split()
    return done


def locked():
    """The packages of the last build, from langs.lock."""
    return {
        n: {"P": n, "V": v, "C": c}
        for n, v, c in (l.split() for l in (ROOT / "tools/langs.lock").read_text().splitlines() if l and l[0] != "#")
    }


def get(f, cache):
    name = f"{f['P']}-{f['V']}.apk"
    p = cache / name
    if p.exists():
        blob = p.read_bytes()
    elif "repo" in f:
        blob = fetch(f"{BASE}/{f['repo']}/x86_64/{name}")
    else:
        raise SystemExit(f"{name} is not in {cache}; build without --locked to get the versions of today")
    sig, ctl, data = split3(blob)
    if "Q1" + base64.b64encode(hashlib.sha1(ctl).digest()).decode() != f["C"]:
        p.unlink(missing_ok=True)
        raise SystemExit(f"{name}: control block does not match the index")
    info = (
        tarfile.open(fileobj=io.BytesIO(gzip.decompress(ctl) + bytes(1024)), mode="r:", ignore_zeros=True)
        .extractfile(".PKGINFO")
        .read()
        .decode()
    )
    if hashlib.sha256(data).hexdigest() != re.search(r"^datahash = (\w+)", info, re.M)[1]:
        raise SystemExit(f"{name}: data does not match its hash")
    if not p.exists():
        p.write_bytes(blob)
    f["info"] = dict(l.split(" = ", 1) for l in info.splitlines() if " = " in l and l[0] != "#")
    return f, data


def unpack(data, root):
    t = tarfile.open(fileobj=io.BytesIO(gzip.decompress(data)), mode="r:", ignore_zeros=True)
    for m in t:
        n = m.name.removeprefix("./")
        if SKIP.search(n) or GO_TESTS.search(n) or not (m.isreg() or m.isdir() or m.issym() or m.islnk()):
            continue
        dst = root / n
        if not dst.parent.resolve().is_relative_to(root):
            raise SystemExit(f"unsafe path in package: {n}")
        if m.isdir():
            dst.mkdir(parents=True, exist_ok=True)
            continue
        dst.parent.mkdir(parents=True, exist_ok=True)
        if dst.is_symlink() or dst.exists():
            dst.unlink()
        if m.issym():
            dst.symlink_to(m.linkname)
        elif m.islnk():
            dst.hardlink_to(root / m.linkname)
        else:
            dst.write_bytes(t.extractfile(m).read())
            dst.chmod(m.mode & 0o755 | 0o644)


def java_cacerts(root):
    """Java wants the certificate authorities in a file of its own kind (a "JKS"), which Alpine makes at the installation."""
    pem = root / "etc/ssl/certs/ca-certificates.crt"
    if not pem.exists():
        return
    text = lambda s: struct.pack(">H", len(s)) + s.encode()
    blob = lambda b: struct.pack(">I", len(b)) + b
    certs = re.findall("-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", pem.read_text(), re.S)
    out = struct.pack(">III", 0xFEEDFEED, 2, len(certs))
    for i, c in enumerate(certs):
        out += struct.pack(">I", 2) + text(f"ca{i:03}") + bytes(8) + text("X.509") + blob(base64.b64decode(c))
    out += hashlib.sha1("changeit".encode("utf-16-be") + b"Mighty Aphrodite" + out).digest()
    for p in root.glob("usr/lib/jvm/java-*/lib/security/cacerts"):
        p.unlink()
        p.write_bytes(out)


def finish(root, sel):
    """The links that Alpine creates in install scripts, which are not run here, and a list of what is inside for the Languages app."""
    (root / "usr/share/vectra").mkdir(parents=True, exist_ok=True)
    (root / "usr/share/vectra/packages").write_text(
        "".join(f"{n} {re.sub(r'-r[0-9]+$', '', f['V'])}\n" for n, f in sorted(sel.items()))
    )
    if all("info" in f for f in sel.values()):
        (root / "usr/share/vectra/licenses").write_text(
            SOURCES
            + "".join(
                f"\n{n} {f['V']}\n    licence {i.get('license', '?')}\n    home    {i.get('url', '?')}\n    recipe  {i.get('origin', n)} {i.get('commit', '?')}\n"
                for n, f in sorted(sel.items())
                for i in [f["info"]]
            )
        )
    for p in root.glob("usr/lib/python3*/EXTERNALLY-MANAGED"):
        p.replace(
            root / "usr/share/vectra" / p.name
        )  # pip may install into the home folder: there is no package manager it could get in the way of
    java_cacerts(root)
    jvm = root / "usr/lib/jvm"
    jdk = sorted(jvm.glob("java-*-openjdk"))
    if jdk:
        for n in ("default-jvm", "default"):
            if not (jvm / n).is_symlink():
                (jvm / n).symlink_to(jdk[-1].name)
    for p in list((root / "bin").glob("*")):  # /bin belongs to VectraOS; of Alpine's, only bash is wanted
        if p.name in ("busybox", "sh"):
            p.unlink()
        else:
            p.rename(root / "usr/bin" / p.name)
    if not (root / "usr/bin/env").is_symlink():
        (root / "usr/bin/env").symlink_to("/system/bin/env")  # "#!/usr/bin/env node" and the like
    dangling = [
        p
        for p in (root / "usr/bin").iterdir()
        if p.is_symlink()
        and not (root / os.readlink(p)[1:] if os.readlink(p).startswith("/usr/") else p).exists()
        and not os.readlink(p).startswith("/system/")
    ]
    for p in dangling:
        print(f"note: {p.relative_to(root)} points to nothing ({os.readlink(p)})")


def image(root, out):
    tmp = out.with_suffix(".new")
    subprocess.run([ROOT / "build/host/vecfs", "mkfs", "-r", "-L", "langs", "-d", root, tmp], check=True)
    os.replace(tmp, out)
    print(f"{out}: {out.stat().st_size >> 20} MiB")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("-o", default=ROOT / "build/langs.img", type=pathlib.Path)
    ap.add_argument("--add", nargs="*", default=[], help="more packages")
    ap.add_argument("--stage", action="store_true", help="stop before building the image")
    ap.add_argument("--repack", action="store_true", help="only build the image again from build/langs-root")
    ap.add_argument(
        "--locked",
        action="store_true",
        help="exactly the versions in tools/langs.lock, from the packages downloaded before",
    )
    a = ap.parse_args()
    cache = ROOT / ".toolchain/langs"
    stage = ROOT / "build/langs-root"
    if a.repack:
        finish(stage.resolve(), locked())
        return image(stage, a.o)
    shutil.rmtree(stage, ignore_errors=True)  # nothing of an older version may stay behind
    stage.mkdir(parents=True)
    if a.locked:
        sel = locked()
        root = stage.resolve()
        with cf.ThreadPoolExecutor(6) as ex:
            for f, data in ex.map(lambda f: get(f, cache), sel.values()):
                unpack(data, root)
        finish(root, sel)
        return None if a.stage else image(root, a.o)
    cache.mkdir(parents=True, exist_ok=True)
    root = stage.resolve()
    pk, prov = load_index()
    want = [w for w in WANT if w in pk or w in prov]
    missing = set(WANT) - set(want)
    if missing:
        print("not in the index:", *sorted(missing))
    sel = resolve(pk, prov, want + a.add)
    print(
        f"{len(sel)} packages, {sum(int(f['S']) for f in sel.values()) >> 20} MiB to download, {sum(int(f['I']) for f in sel.values()) >> 20} MiB unpacked",
        flush=True,
    )
    with cf.ThreadPoolExecutor(6) as ex:
        got = list(ex.map(lambda f: get(f, cache), sel.values()))
    for f, data in sorted(got, key=lambda x: x[0]["P"]):
        unpack(data, root)
    finish(root, sel)
    (ROOT / "tools/langs.lock").write_text(
        "# package version hash, written by tools/build_langs.py\n"
        + "".join(f"{n} {f['V']} {f['C']}\n" for n, f in sorted(sel.items()))
    )
    size = sum(p.lstat().st_size for p in root.rglob("*") if p.is_file() and not p.is_symlink())
    print(f"unpacked: {size >> 20} MiB")
    if a.stage:
        return
    image(root, a.o)


if __name__ == "__main__":
    main()
