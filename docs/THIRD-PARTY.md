<!-- written by tools/gen_licenses.py --list, do not edit by hand -->
# Parts made by others

VectraOS itself (everything in `kernel/`, `user/`, `boot/`, `tools/`, `tests/` and `assets/`) is written for this project and licensed under the [GPL, version 3 or later](../LICENSE). The parts below come from other projects. They are not stored in this repository: `tools/fetch_sources.py` downloads them and compares each one with the SHA-256 in [tools/sources.lock](../tools/sources.lock).

| Part | Version | Licence | What it does in VectraOS |
|---|---|---|---|
| [Limine](https://github.com/limine-bootloader/limine) | 12.12.0 | BSD-2-Clause | The boot loader on the ISO and on installed disks |
| [Parts inside of Limine](https://github.com/limine-bootloader/limine) | 12.12.0 | various, see the text | Code that the boot loader uses itself |
| [limine.h](https://github.com/limine-bootloader/limine-protocol) | of the boot protocol | 0BSD | The header with which the kernel reads what the boot loader prepared |
| [musl](https://musl.libc.org) | 1.2 | MIT | The C library, linked into every program of VectraOS; also the library for Tiny C |
| [BearSSL](https://bearssl.org) | 0.6 | MIT | TLS for the browser, curl and wget |
| [miniz](https://github.com/richgel999/miniz) | 3.1.0 | MIT | Compression for ZIP, gzip, PNG and office files |
| [stb_image, stb_image_write, stb_truetype](https://github.com/nothings/stb) |  | MIT or public domain | Reading and writing pictures, drawing letters from fonts |
| [dr_wav, dr_mp3, dr_flac](https://github.com/mackron/dr_libs) |  | public domain or MIT No Attribution | Playing WAV, MP3 and FLAC |
| [pl_mpeg](https://github.com/phoboslab/pl_mpeg) |  | MIT | Playing MPEG-1 films |
| [MicroPython](https://micropython.org) | 1.29.0 | MIT | The light Python |
| [Lua](https://www.lua.org) | 5.5.1 | MIT | The programming language Lua |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) | 0.18.0 | MIT | The light JavaScript |
| [Tiny C Compiler](https://github.com/TinyCC/tinycc) | 0.9.28rc | LGPL-2.1-or-later | The light C |
| [Inter](https://rsms.me/inter/) | 4.1 | OFL-1.1 | The letters of the desktop |
| [JetBrains Mono](https://www.jetbrains.com/lp/mono/) | 2.304 | OFL-1.1 | The letters of the editor, the terminal and the text console |
| [Liberation Serif](https://github.com/liberationfonts/liberation-fonts) | 2.1.5 | OFL-1.1 | The letters of documents |
| [Certificate authorities of Mozilla](https://wiki.mozilla.org/CA) | in `langs.lock` | MPL-2.0 | The authorities the browser trusts |

The complete texts are in `/system/share/licenses` of a running VectraOS. [tools/gen_licenses.py](../tools/gen_licenses.py) copies them from the sources during the build.

## The language pack

The ISO also contains `packs/langs.img` with the full programming languages: CPython, GCC, OpenJDK, Node.js, TypeScript, Go, Rust, Ruby, Perl, PHP, Lua, SQLite, Bash, Git and the libraries they need. These are 115 binary packages of [Alpine Linux](https://alpinelinux.org) (edge), without any change to the programs. [tools/langs.lock](../tools/langs.lock) records the exact version and hash of each package. Inside of the image, `/usr/share/vectra/licenses` lists for each package its licence, its home page and the commit of the recipe it was built from.

**Sources.** Several of these programs are under the GPL or LGPL (GCC, Bash, Git, OpenJDK, readline and others). If you pass on an ISO with the language pack, you have to say where its sources are:

- The recipes and patches: <https://gitlab.alpinelinux.org/alpine/aports>, at the commit in the list
- The original archives: <https://distfiles.alpinelinux.org/distfiles/edge/>, and the home page of each project

An ISO without the language pack (`make iso-small`) contains only the parts of the table above.

## What the build machine uses

Nothing of these ends up in VectraOS except small pieces of `libgcc`, which the [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) allows for every program: GCC, GNU binutils, GNU make, Python, xorriso, QEMU, libarchive.
