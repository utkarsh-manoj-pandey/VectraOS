#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Collects the licences of everything in VectraOS that other people wrote.

usage: gen_licenses.py -o build/share/licenses        one text file for each part, copied word for word from its sources
       gen_licenses.py --list docs/THIRD-PARTY.md     the same list for people who read the repository

The texts end up in /system/share/licenses. The full programming languages have their own list inside of their image
(/usr/share/vectra/licenses), written by tools/build_langs.py.
"""

import argparse, json, pathlib, re, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TP = ROOT / "third_party"
LOCK = json.loads((ROOT / "tools/sources.lock").read_text())


def whole(*names):
    """A licence that is a file of its own."""
    return lambda: "\n\n".join((TP / n).read_text(errors="replace").strip() for n in names)


def inside(name, first, last=None):
    """A licence at the end or the beginning of a source file: from the line with `first` up to the line before `last`."""

    def cut():
        text = (TP / name).read_text(errors="replace")
        a = text.index(first)
        a = text.rfind("\n", 0, a) + 1
        b = text.index(last, a) if last else len(text)
        return re.sub(r"^/?[ ]?\*+/?[ ]?|[ ]?\*+/[ ]*$", "", text[a:b], flags=re.M).strip()

    return cut


def mit(holder, note):
    return lambda: f"{note}\n\nMIT License\n\nCopyright (c) {holder}\n\n" + MIT


MIT = """Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE."""


WORDNET = """Open English WordNet, 2026 edition, by the Open English WordNet team (https://en-word.net)
Licensed under the Creative Commons Attribution 4.0 International licence (CC BY 4.0): https://creativecommons.org/licenses/by/4.0/

What VectraOS changed: the files are packed into one compressed file (extra.img: dictionary), which the Dictionary reads
piece by piece. Words, meanings, examples and their relations are the original ones.

Open English WordNet is derived from Princeton WordNet, whose licence follows.

WordNet Release 3.0

This software and database is being provided to you, the LICENSEE, by Princeton University under the following license. By
obtaining, using and/or copying this software and database, you agree that you have read, understood, and will comply with
these terms and conditions.:

Permission to use, copy, modify and distribute this software and database and its documentation for any purpose and without
fee or royalty is hereby granted, provided that you agree to comply with the following copyright notice and statements,
including the disclaimer, and that the same appear on ALL copies of the software, database and documentation, including
modifications that you make for internal use or for distribution.

WordNet 3.0 Copyright 2006 by Princeton University. All rights reserved.

THIS SOFTWARE AND DATABASE IS PROVIDED "AS IS" AND PRINCETON UNIVERSITY MAKES NO REPRESENTATIONS OR WARRANTIES, EXPRESS OR
IMPLIED. BY WAY OF EXAMPLE, BUT NOT LIMITATION, PRINCETON UNIVERSITY MAKES NO REPRESENTATIONS OR WARRANTIES OF MERCHANT-
ABILITY OR FITNESS FOR ANY PARTICULAR PURPOSE OR THAT THE USE OF THE LICENSED SOFTWARE, DATABASE OR DOCUMENTATION WILL NOT
INFRINGE ANY THIRD PARTY PATENTS, COPYRIGHTS, TRADEMARKS OR OTHER RIGHTS.

The name of Princeton University or Princeton may not be used in advertising or publicity pertaining to distribution of the
software and/or database. Title to copyright in this software, database and any associated documentation shall at all times
remain with Princeton University and LICENSEE agrees to preserve same."""

SQLITE = """The author disclaims copyright to this source code. In place of a legal notice, here is a blessing:

   May you do good and not evil.
   May you find forgiveness for yourself and forgive others.
   May you share freely, never taking more than you give.

All of the code and documentation in SQLite has been dedicated to the public domain by the authors.
See https://sqlite.org/copyright.html"""


def musl():
    for p in (
        ROOT / ".toolchain/root/usr/share/licenses/musl/COPYRIGHT",
        pathlib.Path("/usr/share/licenses/musl/COPYRIGHT"),
        pathlib.Path("/usr/share/doc/musl/copyright"),
        pathlib.Path("/usr/share/doc/musl-dev/copyright"),
    ):
        if p.exists():
            return p.read_text(errors="replace").strip()
    sys.exit("gen_licenses.py: the COPYRIGHT file of musl was not found, run tools/setup_toolchain.py")


def version(key):
    m = re.search(r"(?:/|-|v)(\d+\.\d+(?:\.\d+)?)(?:/|\.tar|\.zip|-)", LOCK[key]["url"])
    return m[1] if m else "of " + LOCK[key].get("date", "the commit in sources.lock")


# file name, name, version, home page, licence, what it does in VectraOS, where the text is
PARTS = [
    (
        "limine",
        "Limine",
        version("limine"),
        "https://github.com/limine-bootloader/limine",
        "BSD-2-Clause",
        "The boot loader on the ISO and on installed disks",
        whole("limine/LICENSE"),
    ),
    (
        "limine-parts",
        "Parts inside of Limine",
        version("limine"),
        "https://github.com/limine-bootloader/limine",
        "various, see the text",
        "Code that the boot loader uses itself",
        whole("limine/3RDPARTY.md"),
    ),
    (
        "limine-protocol",
        "limine.h",
        "of the boot protocol",
        "https://github.com/limine-bootloader/limine-protocol",
        "0BSD",
        "The header with which the kernel reads what the boot loader prepared",
        inside("limine-protocol/limine.h", "SPDX-License-Identifier", "#ifndef LIMINE_H"),
    ),
    (
        "musl",
        "musl",
        "1.2",
        "https://musl.libc.org",
        "MIT",
        "The C library, linked into every program of VectraOS; also the library for Tiny C",
        musl,
    ),
    (
        "bearssl",
        "BearSSL",
        version("bearssl"),
        "https://bearssl.org",
        "MIT",
        "TLS for the browser, curl and wget",
        whole("bearssl/LICENSE.txt"),
    ),
    (
        "miniz",
        "miniz",
        version("miniz"),
        "https://github.com/richgel999/miniz",
        "MIT",
        "Compression for ZIP, gzip, PNG and office files",
        whole("miniz/LICENSE"),
    ),
    (
        "sqlite",
        "SQLite",
        "3.55.0",
        "https://sqlite.org",
        "public domain",
        "The databases of Vectra DB Studio and the command sqlite3",
        lambda: SQLITE,
    ),
    (
        "wordnet",
        "Open English WordNet",
        "2026",
        "https://en-word.net",
        "CC BY 4.0 and the WordNet licence",
        "The words of Vectra Dictionary",
        lambda: WORDNET,
    ),
    (
        "stb",
        "stb_image, stb_image_write, stb_truetype",
        "",
        "https://github.com/nothings/stb",
        "MIT or public domain",
        "Reading and writing pictures, drawing letters from fonts",
        inside("stb/stb_image.h", "This software is available under 2 licenses", "*/"),
    ),
    (
        "dr_libs",
        "dr_wav, dr_mp3, dr_flac",
        "",
        "https://github.com/mackron/dr_libs",
        "public domain or MIT No Attribution",
        "Playing WAV, MP3 and FLAC",
        inside("dr_libs/dr_mp3.h", "This software is available as a choice of the following licenses", "*/"),
    ),
    (
        "pl_mpeg",
        "pl_mpeg",
        "",
        "https://github.com/phoboslab/pl_mpeg",
        "MIT",
        "Playing MPEG-1 films",
        mit(
            "Dominic Szablewski - https://phoboslab.org",
            'The source file names the licence as "SPDX-License-Identifier: MIT"; this is its text.',
        ),
    ),
    (
        "micropython",
        "MicroPython",
        version("micropython"),
        "https://micropython.org",
        "MIT",
        "The light Python",
        whole("micropython/LICENSE"),
    ),
    (
        "lua",
        "Lua",
        version("lua"),
        "https://www.lua.org",
        "MIT",
        "The programming language Lua",
        inside("lua/lua.h", "* Copyright (C) 1994", "\n*****"),
    ),
    (
        "quickjs",
        "QuickJS-ng",
        version("quickjs"),
        "https://github.com/quickjs-ng/quickjs",
        "MIT",
        "The light JavaScript",
        whole("quickjs/LICENSE"),
    ),
    (
        "tinycc",
        "Tiny C Compiler",
        (TP / "tinycc/VERSION").read_text().strip() if (TP / "tinycc/VERSION").exists() else "",
        "https://github.com/TinyCC/tinycc",
        "LGPL-2.1-or-later",
        "The light C",
        whole("tinycc/COPYING", "tinycc/RELICENSING"),
    ),
    (
        "inter",
        "Inter",
        version("inter"),
        "https://rsms.me/inter/",
        "OFL-1.1",
        "The letters of the desktop",
        whole("inter/LICENSE.txt"),
    ),
    (
        "jetbrains-mono",
        "JetBrains Mono",
        version("jetbrains-mono"),
        "https://www.jetbrains.com/lp/mono/",
        "OFL-1.1",
        "The letters of the editor, the terminal and the text console",
        whole("jetbrains-mono/OFL.txt"),
    ),
    (
        "liberation-fonts",
        "Liberation Serif, Sans and Mono",
        "2.1.5",
        "https://github.com/liberationfonts/liberation-fonts",
        "OFL-1.1",
        "The letters of documents, and what stands in for Times New Roman, Arial and Courier New",
        whole("liberation-fonts/LICENSE"),
    ),
    (
        "libwebp",
        "libwebp",
        version("libwebp"),
        "https://chromium.googlesource.com/webm/libwebp",
        "BSD-3-Clause",
        "Reading and writing WebP pictures",
        whole("libwebp/COPYING"),
    ),
    (
        "ffmpeg",
        "FFmpeg",
        version("ffmpeg"),
        "https://ffmpeg.org",
        "GPL-2.0-or-later in this form, parts LGPL-2.1-or-later",
        "The helper program film: reading and writing modern films (extra.img, tools/build_film.sh builds it from the unchanged sources)",
        whole("ffmpeg/LICENSE.md", "ffmpeg/COPYING.GPLv2", "ffmpeg/COPYING.LGPLv2.1"),
    ),
    (
        "x264",
        "x264",
        "of 2025",
        "https://www.videolan.org/developers/x264.html",
        "GPL-2.0-or-later",
        "Writing H.264 films, inside the helper program film",
        whole("x264/COPYING"),
    ),
    (
        "dejavu",
        "DejaVu Sans",
        version("dejavu"),
        "https://dejavu-fonts.github.io",
        "Bitstream Vera licence and public domain",
        "Signs and letters that the other fonts lack",
        whole("dejavu/LICENSE"),
    ),
    (
        "carlito",
        "Carlito",
        "1.103",
        "https://github.com/googlefonts/carlito",
        "OFL-1.1",
        "Stands in for Calibri in documents",
        whole("carlito/OFL.txt"),
    ),
    (
        "caladea",
        "Caladea",
        "1.001",
        "https://github.com/huertatipografica/Caladea",
        "OFL-1.1",
        "Stands in for Cambria in documents",
        whole("caladea/OFL.txt"),
    ),
    (
        "gelasio",
        "Gelasio",
        "",
        "https://github.com/SorkinType/Gelasio",
        "OFL-1.1",
        "Stands in for Georgia in documents",
        whole("gelasio/OFL.txt"),
    ),
    (
        "comic-neue",
        "Comic Neue",
        "2.51",
        "https://comicneue.com",
        "OFL-1.1",
        "Stands in for Comic Sans MS in documents",
        whole("comic-neue/OFL.txt"),
    ),
    (
        "agl",
        "Adobe Glyph List",
        "",
        "https://github.com/adobe-type-tools/agl-aglfn",
        "BSD-3-Clause",
        "Which letter a name in the font of a PDF means",
        lambda: "Copyright 2002-2019 Adobe (http://www.adobe.com/)\n\n" + whole("agl/LICENSE.md")(),
    ),
]
MAPS = """The Maps app shows data of OpenStreetMap, (c) OpenStreetMap contributors, under the Open Database License (ODbL),
https://www.openstreetmap.org/copyright. Nothing of it is part of VectraOS: the app fetches what it shows from public servers when
it is used, and names them on the map and in its page "About the data"."""
CA = """The file /system/share/ca.pem lists the certificate authorities that the browser trusts. It is the list of Mozilla
(https://wiki.mozilla.org/CA), as packaged by Alpine Linux in "ca-certificates-bundle", unchanged, under the Mozilla Public
License 2.0 (https://www.mozilla.org/MPL/2.0/)."""


def texts(out):
    out.mkdir(parents=True, exist_ok=True)
    index = [
        "VectraOS is free software under the GNU General Public License, version 3 or later: see vectraos.txt in this folder.",
        "These parts were written by others. Their licences are in the files of this folder.",
        "",
    ]
    for name, title, ver, web, lic, use, text in PARTS:
        t = text()
        if len(t) < 300:
            sys.exit(f"gen_licenses.py: the licence of {title} looks wrong: {t!r}")
        (out / f"{name}.txt").write_text(
            f"{title} {ver}".strip() + f"\n{web}\n{use}.\nLicence: {lic}\n{'-' * 78}\n\n{t}\n"
        )
        index += [f"{title} {ver}".strip(), f"    {use}. {lic}. {name}.txt", ""]
    (out / "ca-certificates.txt").write_text(CA + "\n")
    (out / "openstreetmap.txt").write_text(MAPS + "\n")
    (out / "vectraos.txt").write_text((ROOT / "LICENSE").read_text())
    index += [
        "Certificate authorities of Mozilla",
        "    The authorities the browser trusts. MPL-2.0. ca-certificates.txt",
        "",
        "Maps of OpenStreetMap",
        "    Fetched from public servers while the Maps app is open. ODbL. openstreetmap.txt",
        "",
        "The full programming languages (Python, GCC, OpenJDK, Node.js, Go, Rust, Ruby, Perl, PHP and what they need) are",
        "packages of Alpine Linux, unchanged. Where the language pack is present, the file /usr/share/vectra/licenses names",
        "the licence, the home page and the source of each one.",
    ]
    (out / "README.txt").write_text("\n".join(index) + "\n")


def table(out):
    rows = "\n".join(f"| [{title}]({web}) | {ver} | {lic} | {use} |" for _, title, ver, web, lic, use, _ in PARTS)
    out.write_text(f"""<!-- written by tools/gen_licenses.py --list, do not edit by hand -->
# Parts made by others

VectraOS itself (everything in `kernel/`, `user/`, `boot/`, `tools/`, `tests/` and `assets/`) is written for this project and licensed under the [GPL, version 3 or later](../LICENSE). The parts below come from other projects. They are not stored in this repository: `tools/fetch_sources.py` downloads them and compares each one with the SHA-256 in [tools/sources.lock](../tools/sources.lock).

| Part | Version | Licence | What it does in VectraOS |
|---|---|---|---|
{rows}
| [Certificate authorities of Mozilla](https://wiki.mozilla.org/CA) | in `langs.lock` | MPL-2.0 | The authorities the browser trusts |

The Maps app shows data of [OpenStreetMap](https://www.openstreetmap.org/copyright) (© OpenStreetMap contributors, ODbL). None of it is in this repository or on the ISO; the app fetches it while it is used.

The complete texts are in `/system/share/licenses` of a running VectraOS. [tools/gen_licenses.py](../tools/gen_licenses.py) copies them from the sources during the build.

## The language pack

The ISO also contains `packs/langs.img` with the full programming languages: CPython, GCC, OpenJDK, Node.js, TypeScript, Go, Rust, Ruby, Perl, PHP, Lua, SQLite, Bash, Git and the libraries they need. These are {len([l for l in (ROOT / "tools/langs.lock").read_text().splitlines() if l and l[0] != "#"])} binary packages of [Alpine Linux](https://alpinelinux.org) (edge), without any change to the programs. [tools/langs.lock](../tools/langs.lock) records the exact version and hash of each package. Inside of the image, `/usr/share/vectra/licenses` lists for each package its licence, its home page and the commit of the recipe it was built from.

**Sources.** Several of these programs are under the GPL or LGPL (GCC, Bash, Git, OpenJDK, readline and others). If you pass on an ISO with the language pack, you have to say where its sources are:

- The recipes and patches: <https://gitlab.alpinelinux.org/alpine/aports>, at the commit in the list
- The original archives: <https://distfiles.alpinelinux.org/distfiles/edge/>, and the home page of each project

An ISO without the language pack (`make iso-small`) contains only the parts of the table above.

## What the build machine uses

Nothing of these ends up in VectraOS except small pieces of `libgcc`, which the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) allows for every program: GCC, GNU binutils, GNU make, Python, xorriso, QEMU, libarchive.
""")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--out", type=pathlib.Path)
    ap.add_argument("--list", type=pathlib.Path)
    a = ap.parse_args()
    if a.out:
        texts(a.out)
    if a.list:
        table(a.list)
    if not a.out and not a.list:
        ap.error("nothing to do")


main()
