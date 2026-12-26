# VectraOS: specification and development log

Read this file first when resuming work, in a new chat or as a new contributor. It holds the full specification, every
design decision that later code depends on, what is finished, what is missing, and the exact place to continue.

**Pick-up point:** see [Where to continue](#where-to-continue) at the end.

---

## 1. What VectraOS is

A complete x86-64 desktop operating system written from scratch: own kernel, own file system, own desktop, own apps.
It is a side project by one developer, meant to show that building an operating system is possible. It is not a
production system. Licence: GPL-3.0-or-later (copyleft).

### The original requirements

| # | Requirement | Status |
|---|---|---|
| 1 | Runs on all x86-64 CPUs (Intel and AMD); ARM64 later | kernel boots on BIOS and UEFI |
| 2 | Own kernel | done for version 1, with drivers for storage, network, USB, sound and display |
| 3 | Own modern desktop environment | Aura: runs on the VectraOS kernel; window server, panel, dock, launcher, quick settings, widgets, login and lock screen |
| 4 | Own file system | VecFS: read and write, crash tested |
| 5 | Own light, privacy focused browser | done: Veil, own page engine, sandboxed, see [Veil](#veil-the-browser) |
| 6 | Own office apps | done: Writer, Sheets, Slides |
| 7 | Own utilities: calculator, system monitor, screenshot tool, screen recorder, image viewer, video player, terminal, camera | done; also an own shell and about 150 own commands |
| 8 | Own logo and GUI installer | done: `user/apps/installer.c` asks, `user/base/vinstall.c` writes |
| 9 | Comfortable in 512 MB RAM, and able to use all the RAM a machine has | kernel tested with 256 MB to 6 GB; the live desktop uses about 30 MB, kernel and system image included |
| 10 | ISO of 1 GB or less | 730 MB with all languages |
| 11 | Installs on 4 GB of storage (also a USB stick), and able to use all storage | done: with all languages 0.7 GB of a 4 GB stick are used |
| 12 | Own code editor supporting major languages and micro languages | done: Forge (`user/apps/editor.c`), 53 languages highlighted, 16 with a Run button |
| 13 | With 4 GB RAM or less: micro languages by default; full languages allowed, with an out-of-memory warning | done: command line (`user/base/lang.c`) and Forge |
| 14 | With more than 4 GB RAM: both micro and full languages | done: the menu next to Run in Forge, and the command line |
| 15 | All major languages and micro languages preinstalled in their latest versions | language pack built: Python, C, C++, Java, JavaScript, TypeScript, Go, Rust, Ruby, Perl, PHP, Lua. Micro: MicroPython, TinyCC, QuickJS, Lua, and own ones for Java, C++ and Rust (`user/micro/`) |
| 16 | Fully customisable: wallpapers, global themes, application style, icons, widgets, panel styles, window decorations, pointers, system sounds, splash, boot splash and login screens, all from Settings | done: 14 global themes, 26 wallpapers, 5 widget styles, 8 icon themes, and the rest in Settings |
| 17 | Settings app with every control an OS needs | done: `user/apps/settings.c`, 19 pages |
| 18 | Wi-Fi and Bluetooth LE on any system | see [Honest limits](#6-honest-limits) |
| 19 | Modern security, and disk encryption chosen in the installer | done |
| 20 | Any integrated or dedicated GPU (up to 4 GB RAM: integrated only; above: both) | see [Honest limits](#6-honest-limits) |
| + | GitHub push script in Python, detailed README, this file, copyleft licence | done: `push_to_github.py` (tested by `tests/push.py` without GitHub), `README.md`, `LICENSE`, `docs/THIRD-PARTY.md` |

## 2. Layout of the repository

| Path | Contents |
|---|---|
| `kernel/` | the kernel (C and a little assembly): `arch` CPU, `mm` memory, `proc` processes, `fs` file systems, `drivers`, `net`, `crypto` |
| `user/` | everything that runs in user space |
| `user/base/` | `init`, the privileged daemon `vsysd`, the installer engine `vinstall`, the shell `vsh`, `sudo`/`su`, `login-shell`, the language launcher `lang` |
| `user/box/` | the core tools (ls, cp, grep, sed, awk, tar, vi, ps, ip, wget, ...) in one program with many names |
| `user/lib/` | shared code: calculator engine, HTTP(S) client |
| `user/ktest/` | kernel self test, runs as pid 1 |
| `user/vecfs/` | portable `vecfs` tool: mkfs, check, info, ls, cat, extract (also runs on the host) |
| `user/micro.mk` | build rules for the micro languages (Lua, QuickJS, MicroPython, TinyCC) and the small C SDK in `/system/sdk` |
| `user/aura/` | the desktop and its toolkit, see [Desktop](#desktop-aura) |
| `user/apps/` | the graphical apps, one program `vapps` with many names |
| `user/desktop.mk` | build rules for the desktop and the apps |
| `user/user.mk` | build rules for all programs; included by the `Makefile` |
| `boot/limine.conf` | bootloader configuration |
| `tools/setup_toolchain.py` | builds musl from its release and the security fixes in `tools/musl/`; downloads QEMU, xorriso and OVMF into `.toolchain/` on Arch and Manjaro, names the packages elsewhere (no root needed) |
| `tools/host.py` | finds QEMU, xorriso and the UEFI firmware: `.toolchain` first, then the installed ones |
| `tools/run.py` | `make run`: VectraOS in a window |
| `tools/gen_licenses.py` | licences of the third-party parts: `/system/share/licenses` and `docs/THIRD-PARTY.md` |
| `tools/fetch_sources.py`, `tools/sources.lock` | pinned third-party sources into `third_party/` |
| `tools/mkiso.py` | builds the hybrid BIOS/UEFI ISO |
| `tools/mksystem.py` | collects programs and data into `build/system.img`, the read-only `/system`; stops when a program is missing |
| `tools/build_langs.py`, `tools/langs.lock` | downloads and checks the Alpine packages of the language pack and builds `build/langs.img` |
| `tools/vm.py` | runs QEMU without a window and drives it from a script (wait for text, type, click, screenshot) |
| `tools/format.py`, `.clang-format` | formats all C and Python sources; fetches one fixed version of clang-format and ruff into `.toolchain/` |
| `tools/guest.py` | runs a shell script inside VectraOS and prints its output; `--langs` adds the language pack |
| `tests/` | all tests; `tests/README.md` lists them. `make check` runs the quick ones |
| `assets/help/` | the pages of the Help app |
| `docs/pictures/` | pictures of the README, made by `tools/dev/pictures.sh` from the samples of `tools/dev/demo.py` |
| `tools/dev/` | helpers for development: `pool.py` runs test suites without overloading the computer and logs the temperature, `shot.sh` and `desk.sh` draw apps and the desktop without a machine, `live.sh` drives live systems in QEMU, `fuzz.sh` |

### Code style

C with GNU extensions, 4 spaces, at most 120 columns (only long texts are longer), short things on one line; Python in the style of black.
Run `python3 tools/format.py` after every change; `--check` only lists the files that would change. Rules that the formatter cannot know:

* A macro that is used like a statement is written `do { ... } while (0)` and gets a semicolon, so that the formatter understands it.
* Lists of macros (`X(...) X(...)`) stand between `// clang-format off` and `// clang-format on`, filled up to 118 columns.
* A comment says why, not what. Section headings are `// ---- name ----` up to column 100.

### Build and test

Run heavy suites one at a time through `tools/dev/pool.py`: every suite starts several virtual machines itself. A computer that is too busy
looks like a fault: machines do not start in time, sounds get gaps. Repeat a failed suite alone before you look for the reason.

```sh
make setup                            # once: host tools, third-party sources, language packages (about 900 MB)
make -j$(nproc) kernel                # kernel
make build/ktest.iso                  # self-test image
python3 tools/vm.py --iso build/ktest.iso --tail 60 -- 'wait ktest: \d+ passed 60'
python3 tests/crypto.py               # kernel crypto against OpenSSL and hashlib
make build/host/box && python3 tests/tools.py    # core tools against the GNU tools of the build machine
python3 tools/build_langs.py --locked # language pack again, exactly the versions of tools/langs.lock; without --locked the newest ones
make iso                              # build/vectra.iso; make iso-small: without the full languages
make check                            # quick tests
echo 'uname -a; df' | python3 tools/guest.py -   # run commands inside VectraOS
```

## 3. Kernel design

* **Binary interface.** The kernel implements the Linux x86-64 system call ABI with its own code. Programs built against
  static musl run directly, and so do unmodified toolchains (CPython, GCC, Go, Rust, OpenJDK, Node). Calls specific to
  VectraOS start at 1000. `uname` reports `VectraOS` to native programs and a Linux personality to foreign ones
  (interpreter present, or path under `/usr/` or `/packs/`).
* **Image.** Higher half, position independent, loaded by Limine at a random address. The linker marks the file `EXEC`
  because of its non-zero base; the Makefile patches it to `DYN`.
* **SMP.** One big kernel lock (ticket lock). CPUs spinning on it still answer TLB shootdowns. The kernel is not
  preemptive but interruptible. Data shared with interrupt handlers uses `irq_save`/`irq_restore`.
* **Scheduler.** Fair, by virtual runtime, one global run queue, tickless when idle.
* **Memory.** Buddy allocator, slab, vmalloc; copy-on-write fork, demand paging, page cache, ASLR; cold anonymous pages
  are compressed in RAM with LZ4, so 512 MB goes further.
* **Unwritten data** (`dirty_page_count`, `Dirty` in `/proc/meminfo`; mark pages with `page_dirty()` and `page_clean()` only). Only clean pages can make room,
  so `writeback_balance()` wakes the flusher when an eighth of the cache waits to be written, and from a quarter on the program that writes does the work for
  its own file. Pages that do not get smaller are marked `PG_HARD` and left alone until somebody writes to them. Without these two rules, copying a large
  file to an encrypted disk with 512 MB of memory was thirteen times slower, and the desktop stuttered.
* **User access.** Only instructions listed in `__ex_table` (32-bit relative entries) may fault on user addresses.
  `current->kernel_io++` lets the same helpers accept kernel buffers.
* **Block devices** (`struct blkdev`) count who uses them: `users` keeps the memory, `opens` and mounts keep the device busy (`blkdev_busy()`), `autoclear`
  removes a loop device with its last user. Drivers call `blkdev_put()`; `drop_device()` in `vfs.c` detaches a file system whose stick was pulled out.
* **Own system calls** start at 1000 and are listed in `kernel/include/abi.h` and `user/include/vx.h`: process list, system numbers, disks, `pledge`, `unveil`,
  kernel log, unlock and format of encrypted disks, rescan, key derivation, network settings, change of a passphrase, `vx_loop` (1013: attach an image, optionally
  read only) and `vx_cryptlock` (1014: forget the key of a mapped disk).
* **Security.** NX, SMEP, SMAP, UMIP, W^X kernel mappings, KASLR, ASLR, guard pages, ChaCha20 random generator,
  `pledge` and `unveil` style sandboxing. The rules between users are in [Rights](#rights).
* **Command line options.** `verbose`, `splash=aurora|orbit|daylight|neon|ember|forest|minimal|text`, `init=PATH`, `nosmp`,
  `nomsi`, `strace` (logs unimplemented calls), `panic=exit` (for QEMU's isa-debug-exit device).

### Rules for kernel code

Every one of these was broken once, and the tests with random calls found it.

* **What may sleep:** `copy_to_user`, `copy_from_user` (the page may have to be read from the disk), `iput`, `file_put`, `dput`, mutexes. While one thread
  sleeps, others change everything that is not protected. Readers of pipes, terminals and sockets therefore take turns (`struct mutex turn`), and data are
  taken out of the queue only after they were copied, or are put back.
* **`kmalloc` does not sleep, but it may reclaim memory:** any page of any program can be compressed or unmapped, and page trees lose pages and nodes. After an
  allocation read page tables and tree paths again (`kernel/lib/radix.c` makes its nodes first and looks for the place afterwards).
* **No unbounded recursion:** a kernel stack has 32 KB. Chains that a program can make as long as it likes are taken apart in loops: `d_drop()` for names,
  `skb_free()` for sockets that were sent through sockets (`unix_collect()` finds those that only hold each other), `EP_NEST` for epoll in epoll (`-ELOOP`),
  `loop_level()` for images inside images (four).
* **Long loops** call `breathe()`: it lets others run and answers false when the program is being ended.
* **Sleep states:** `T_SLEEP` wakes up for signals, `T_SLEEP_KILL` only when the program is ended, the others never. `sched_hurry()` gives a program that is
  being ended normal priority, so that its memory comes back soon.
* **Numbers from programs** are cut to their real width before they are used as an index (`fd` has 32 bits).
* **Write-back and unmounting:** `writes()`/`writeback_wait()` count writes on their way, `sync` waits for all of them. Unmounting closes the file system for
  newcomers (`sb->closing`), writes, and looks at who still holds something (`idle_refs()`; names in a tmpfs hold their files, `INO_NAMED`). `drop_super()` is the end.
* **Block devices:** `users` are file systems and mappings, `opens` open descriptors, `pins` short uses inside the kernel. `blkdev_taken()` refuses a second file
  system on the same data (partition and whole disk, two loop devices with one image), and a mounted device cannot be opened for writing.
* **Whoever waits must hear of the end:** a condition for `wait_event` has to include every way in which the other side can go away (closed, shut down, device
  gone), not only the good case. A sender of datagrams once slept for ever because `shutdown()` was missing there.
* **Changing which page an address leads to:** first clear the entry, then flush all processors, then write the new entry (copy-on-write in `mm_fault()`). The other
  way round one processor uses the new page while another still reads the old one, for some millionths of a second. That made the Go compiler crash about once in
  5000 runs: its collector missed marks that another thread had just set. `tools/dev/goheap.sh` showed it in every second run, once the heap was growing fast.
* **Finding what hangs or is slow:** `/proc/PID/stack` and `/proc/stacks` (root; all threads, also those of the kernel) show where everybody sleeps; decode the
  addresses with `addr2line -f -i -e build/vectra.elf.debug`. The self test prints them by itself after 48 seconds (`ktest: WATCHDOG`). `tools/dev/kt.sh` runs it
  with a disk on several kinds of machines, `TIMES=20 tools/dev/kt.sh usb:2:512` until it fails, `tools/dev/again.sh` does the same with any other test, and
  `tools/dev/profile.py` samples a running machine and says in which functions of the kernel the time goes.

### Rights

As on Linux; `tests/rights.py` compares the two with the same random operations by several users.

* A descriptor opened with `O_PATH` names a file and gives no right to its contents: `fd_get()` refuses it, only calls that use nothing but the name take
  `fd_get_any()`. Links in `/proc/PID` (`exe`, `cwd`, `root`, `fd/N`) lead to the file itself, not to its name.
* In folders with the sticky bit links of others are not followed, and nobody makes hard links to files that he may not change.
* `nosuid`, `nodev`, `noexec` are kept; sticks are always mounted with the first two. Set-user-ID has no effect in the sandbox, for a program that is being
  watched, or when its working folder is shared with another program. A running program cannot be changed (`ETXTBSY`).
* `may_inspect()` decides who may look into another program, `has_power_over()` who may send it signals or change its priority.
* **Init** cannot be stopped or ended, by nobody. The signal that a parent gets when a child ends is chosen by the child only as long as the parent is still the
  same program (`end_signal()`).
* Every user may have half of all threads; the last 64 are for root (`too_many_threads()`), so that a program that starts itself over and over can be ended.
* Seals of memory files (`F_SEAL_*`) are what the window server relies on: a buffer cannot shrink under it. Ordinary files cannot be sealed.

### VecFS

Format: `kernel/include/vecfs_format.h`. 4 KB blocks, 64 KB clusters, optional LZ4 per cluster, CRC-32C on metadata and
compressed data, inline data up to 408 bytes, a journal that makes metadata changes atomic. Layout:
superblock, journal, bitmap, data, backup superblock. Read-only packed images have no journal.

Writing goes into the page cache first; the place on the disk is chosen when the pages are written back. So that a full disk is reported by `write()` and not
lost later, `v_write_begin()` reserves space for every page that becomes dirty, and `flush_pages()` gives the reservation back. Before it answers `ENOSPC` it
writes everything back that waits (`writeback_all(sb)`), because reservations are larger than what compressed data needs in the end.

### VecCrypt

`crypt_hdr` at offset 0, payload at 1 MB. AES-256-XTS over 4096-byte sectors, passphrase stretched with Argon2id (32 MiB,
4 passes), random volume key, keyed BLAKE2b tag to detect a wrong passphrase.

### Drivers

| Area | Files | Notes |
|---|---|---|
| Storage | `virtio.c`, `ahci.c`, `nvme.c`, `ata.c`, `usb_storage.c` | disks are `vdX`, `sdX`, `nvmeXn1`; optical drives `srX`, `cdX`; slow devices appear asynchronously |
| USB | `xhci.c`, `usb.c`, `usb_hid.c`, `usb_storage.c`, `usb_net.c`, `uvc.c` | xHCI only (computers since about 2012). One kernel thread does all enumeration and removal; switching a camera on or off changes the bandwidth under the lock `usb_dev.conf` |
| Network | `nic.c`, `usb_net.c`, `kernel/net/*` | Ethernet, USB tethering; ARP, IPv4, ICMP, UDP, TCP, DHCP; inbound firewall on by default |
| Sound | `audio.c` | software mixer; HDA with generic codec setup, AC'97; `/dev/audio` is 48 kHz stereo |
| Display | `fb.c`, `display.c` | firmware framebuffer everywhere; mode switching on QEMU, VirtualBox and VMware |
| Input | `input.c`, `usb_hid.c` | PS/2 and USB merged into `/dev/input/events` |

`kernel/fs/watch.c` is `inotify`: the desktop and Files see changes in their folders at once (`folder_eye()` in `util.c`).

`/dev/hotplug` tells the desktop when disks, network, input, sound devices or cameras change, and how many cameras and microphones are switched on
(the green symbols in the panel). FAT12/16/32 and ISO 9660 are in
`kernel/fs/fat.c` and `iso9660.c`. All VectraOS-specific structures and ioctls are at the end of `kernel/include/abi.h`.

### System layout

* `/system`: read-only compressed VecFS image, loaded into RAM by the bootloader as module `system`. `/system/bin/init` starts first.
* Live session: root is a tmpfs. Installed system: root is a VecFS partition, mounted at `/newroot` and then moved to `/`.
* `/bin` points to `/system/bin`. `/usr` and `/lib` come from the language pack image `langs.img`, loop mounted at `/packs/lang` by `vsysd`
  (`find_packs()`): on an installed system from `/packs/langs.img`, in a live session from the start medium. `link_etc()` then links what the pack has in its
  `etc` and `/etc` has not (settings of PHP, terminal descriptions, `inputrc`, `openssl.cnf`), and takes the links away when the pack is removed.
* **Building the pack.** `tools/build_langs.py --locked` unpacks the packages of `tools/langs.lock` into `build/langs-root` (1.4 GB, kept) and packs that into
  `build/langs.img`; `--stage` only unpacks, `--repack` only packs. Certificates: `/system/share/ca.pem` is made from the list of the pack, so even
  `make iso-small` needs the unpacked folder; Java's own certificate store is written by `java_cacerts()`.

### Desktop "Aura"

One process, `/system/bin/aura`, is window server, window manager, panel, dock, launcher, notifications, quick settings, widgets, icons, login, lock and
splash screen. `init` keeps it running. It starts as root for the login screen and gives up its rights (`drop_root` in `server.c`) once somebody is logged in;
logging out writes `logout` into `/run/aura.state` and exits, and `init` starts a new one.

| File | Contents |
|---|---|
| `aura.h` | the toolkit API that apps include: drawing, text, icons, themes, widgets, windows. **Read this first** |
| `draw.c`, `text.c`, `icons.c`, `wall.c` | vector raster, text (stb_truetype), line and app icons, built-in wallpapers, all drawn in code |
| `theme.c` | preferences (`PREFS` in `aura.h`, stored in `~/.config/aura/settings.conf`), global themes, the table of apps |
| `ui.c` | immediate-mode widgets: a frame function draws everything and handles the input of one event. An element is recognised by the address of its value; values on the stack by their order on the page |
| `client.c` | app windows; double buffered shared memory, sends only the changed box; `AURA_HEADLESS` mode for tests |
| `proto.h`, `proto.c` | messages on `/run/aura.sock` (`SOCK_SEQPACKET`, memfd buffers) |
| `keymap.c` | 27 keyboard layouts |
| `server.c`, `server.h` | screen, damage, windows, input, animation, main loop |
| `shell.c` | panel, dock, launcher, quick settings, calendar, widgets, overview, shortcuts |
| `greet.c`, `sound.c`, `cursor.c`, `looks.c` | login, lock, disk passphrase and splash; synthesised sounds; pointer themes; window buttons and splash drawings shared with Settings |

Apps draw their own 42 pixel title bar; the desktop puts the window buttons on top of it and adds corners and shadow. Commands the desktop starts, which the
apps have to support: `files [DIR | trash: | --mount DEV | --trash PATH | --copy-to DIR FILES…]`, `open PATH`, `terminal [DIR | -e COMMAND]`, `browser [ADDRESS | ?QUERY]`,
`settings [wallpaper|themes|look|icons|panel|widgets|sound|splash|terminal|display|network|input|time|apps|users|security|storage|languages|about]`,
`screenshot`, `recorder`, `monitor`, `calculator`, `welcome`, `installer`, `calendar`, `notes`.

Files dragged out of a window travel as `C_DROP` (a path on every line) to the window under the pointer, one `S_DROP` for each, or to the desktop.
`replace_file()` in `common.c` puts one file or folder in the place of another: folders are merged, and what is replaced goes only after the new one is complete. Shared app helpers are in `user/apps/common.c`
(background tasks, copying, trash, administrator question `admin_do`, messages `say`), time zones as POSIX rules in `user/apps/zones.c` and `user/lib/tzif.h`.

**Testing without a machine.** `AURA_SCREEN=1280x800 AURA_SOCKET=… AURA_CONF=file AURA_SHARE=build/share AURA_APPS=dir AURA_SCRIPT="…" build/host/aura`
runs the desktop in memory; the script knows `move X Y; click [X Y]; right; double; down; up; drag X Y X Y; scroll N; key a+b; hold K; release K; type TEXT;
run COMMAND; wait S; shot FILE.png; list FILE; quit`. `list` writes down what stands on the screen and what can be clicked (`NOTE()` in the code names things
that are only drawn). `run !APP` starts an app even when `VX_LAUNCH=log` only reports what would be started; `VSYS_LOG=FILE` answers requests to the system service and notes
them, `VX_NET=1`, `VX_SOUND=1` invent a network and a sound card, `VX_PLAIN=1` leaves out times. These exist only in the programs for the build machine. `AURA_HEADLESS=out.png AURA_SIZE=WxH@SCALE AURA_SCRIPT="…" build/host/vapps APP` draws one app window.
Both programs are built with memory checkers.

### Text engine, Forge and Notes

* `user/apps/edit.h`/`edit.c` is the text engine: an array of lines, several cursors, undo in groups, wrapping, search with
  regular expressions, suggestions from the text and the language, marks for errors, and `ed_view()`, which draws the text and
  handles keys and mouse. `user/apps/syntax.c` has the table of languages (look, words, full and light command, first program)
  and one tokenizer that is steered by flags; the state of a line fits into one byte.
* `user/apps/editor.c` is Forge: tabs, project tree, search in all files, command palette (Ctrl+Shift+P), Run with the full or
  the light language (menu next to Run; with 4 GB or less the light one is the default and the full one asks first), an output
  panel and a shell, both real terminals (`term_open()`/`term_view()` in `terminal.c`), and marks at the lines of errors.
  Options in `~/.config/aura/forge.conf`. `editor FILE:LINE`, `editor DIR`, `editor --new=python` work from the command line.
* `user/apps/notes.c`: every note is a text file in `~/Documents/Notes` and saves itself.
* Tests: `python3 tests/apps.py [WORD]` drives the apps on the build machine with memory checkers (cases in `tests/cases/`);
  `tools/dev/ctest.sh tests/edit_host.c 1 400` sends random keys to the text engine and checks undo,
  redo, cursors and colours (9 000 sessions without a difference).

### Veil, the browser

* Own engine, no foreign code: `web_html.c` (parser, Markdown), `web_css.c` (cascade, variables, media queries), `web_box.c` (block, inline, table, flex and
  grid layout), `web_svg.c`, `web_view.c` (drawing, input, forms), all declared in `web.h`. `browser.c` is the window: tabs, network jobs, downloads, options.
  The engine is separate, so that Help can use it as well.
* Privacy: about 230 tracker domains are never contacted, 1×1 pictures are never loaded, `utm_*` and similar parts of addresses are removed, links that
  count clicks are unwrapped, `Referer` only inside a site, cookies only first-party and in memory, history in memory, HTTPS first with a question before
  plain HTTP, public pages cannot reach the local network, a common agent string.
* `lock_in()` ends all rights to files and programs before the first page is loaded: only the configuration of Veil and `~/Downloads` stay visible.
* Deliberate limits: no JavaScript, no uploads, TLS 1.2, IPv4, no right-to-left text, no WebP yet (the alternative text is shown).
* `user/lib/http.c`: options `choose`, `trust` (certificate accepted by the user), `no_local`. Built with `VX_TEST`, `VX_SERVERS=PORT,TLSPORT` leads every
  name to the test servers of `tests/cases/veil.py`.
* `tools/dev/fuzz.sh SEED SECONDS` feeds invented and damaged pages to the engine.

### Office

* `user/apps/office.c` is everything around a document that the three apps share: start page with templates and recent files, open, save, export, recovery
  copies (written while typing, offered after a crash), questions before something is lost, the find bar. An app fills in `struct office` with callbacks.
* `rich.c` is the text engine of Writer and of the text boxes in Slides: paragraphs with styled runs, lists, tables, pictures, pages. Paragraphs are replaced,
  never changed in place, so undo keeps pointers. `rbar.c` is the toolbar for it. The unit is the point (1/72 inch).
* `docfmt.c` reads and writes docx, odt, rtf, HTML, Markdown and text, `oxml.c` has the XML and ZIP helpers for all Office formats.
* Sheets: `book.c` (workbook with shared rows, undo, dependencies), `formula.c` and `functions.h` (197 functions, sorted), `numfmt.c` (number formats),
  `chart.c` (seven kinds of charts), `sheetview.c` (drawing cells), `sheetfmt.c` (xlsx, ods, csv, tsv, PDF), `sheets.c` (the window).
* Slides: `deck.c` (presentation, designs, layouts, undo, drawing), `shapes.c` (39 shapes and connectors), `pptx.c` (reading and writing), `slides.c`
  (the window; `change()` starts an undo step), `show.c` (the slide show).
* `pdf.c`: a canvas with a `sink` writes its drawing commands into a PDF with embedded, reduced fonts. The same code draws screen and paper.
* Tests: `tools/dev/ctest.sh tests/rich_host.c` (random editing with undo and redo), `tests/files_host.c` (documents there and back, damaged files),
  `tests/sheet_host.c` (357 known results, random changes against a full recalculation), `tests/sheetfiles_host.c round|fuzz`, `tests/deck_host.c random|undo|round|fuzz`, and the
  cases `writer.py`, `sheets.py` and `slides.py` of `tests/apps.py`. LibreOffice on the build machine opened the files and gave the same values.

### Media, pictures and daily apps

* `media.h`/`media.c`: sound output `aout_*` (`AURA_SOUND_FILE` writes PCM into a file at real speed), `track_*` (mp3, flac, wav), `tags_read`, `stretch_run` (speed
  without pitch change), `movie_*` (AVI with MJPEG, MPEG-1), `avi_*` (writing). `video.c`, `music.c` (library cache `~/.cache/aura/music`, one instance through a
  socket), `recorder.c` (screen, area or window; sound from the computer, the microphone or both).
* `pix.h`/`pix.c` read and write pictures; `images.c`, `paint.c`, `grab.c` (capture) and `screenshot.c` use them.
* `games.c` (2048, Mines, Snake; `AURA_SEED` makes them repeatable), `clock.c`, `calendar.c` (ICS file `~/.config/aura/calendar.ics`; `calendar --agenda`),
  `archiver.c` (zip in the process, tar and gzip through the core tools; entries such as `../evil` stay inside the target folder).
* Alarms and reminders: `dues()` in `shell.c` watches `~/.config/aura/alarms` (`a HH MM DAYS ON label`, `t EPOCH SECONDS label`, `p LEFT SECONDS label`,
  `s EPOCH label`; bit 0 of DAYS is Sunday) and starts `clock --ring EPOCH`; `~/.config/aura/reminders` (`EPOCH<TAB>Title<TAB>Text`) becomes notifications.
* `/dev/audiomix` (read only) gives everything that is being played, before the loudspeaker volume. The recorder uses it.

### Sandbox

`vx_unveil(path, "rwxc")` adds a visible path; `vx_unveil(NULL, NULL)` locks the list, and from then on it can only shrink. Everything else looks as if it did
not exist. `vx_pledge("stdio rpath wpath inet unix proc exec tty device admin audio camera")` gives up all rights that are not named, for good; without
`exec` there is no new executable memory either. Playing sound needs `audio`, the microphone needs `camera`, `/dev/audiomix` needs `device`. `/proc/PID/status` shows `Sandbox: 1`. The desktop refuses screenshots, session requests and most
program starts of locked-in programs (`boxed()` and `harmless()` in `server.c`). Tests: the section `sandbox` of the kernel self test and `tests/sandbox.py`.

### Camera (done)

* `kernel/drivers/uvc.c`: USB Video Class 1.0 to 1.5, isochronous and bulk cameras, JPEG, YUYV and NV12. `/dev/video0` and so on with an own small interface
  (`VXCAM_*` in `abi.h`): list of modes and controls, start with the number of a mode, then every `read()` gives the newest whole picture. One program at a time
  (`EBUSY`), needs the right `camera`. Damaged pictures are thrown away; only when nothing better comes for five pictures they are delivered with a mark.
* `user/apps/camera.c`: one thread owns the camera (reading, unpacking, photos, films, sliders), the window draws the newest picture. It lists the sizes, takes
  up to 1280 × 720 by itself, falls back to smaller ones on slow ports, waits for a camera that is plugged in or set free, and saves a film that is interrupted.
  Films are AVI with Motion JPEG and mono sound; the pictures of the camera go into the file as they are. Settings in `~/.config/aura/camera`.
* Tested with emulated cameras only: `tests/fake_camera.py` speaks usbredir to QEMU (`-device usb-redir`), `tests/camera_host.c` stands in for the device in the
  host tests. By hand: `python3 tests/fake_camera.py SOCKET [bulk] [lossy]`, then start QEMU with a socket chardev.

## 4. Decisions

* **Privileged work** goes through the root daemon `vsysd` on `/run/sys.sock`, which checks the caller with `SO_PEERCRED`.

### Disks, Languages, Help, Welcome (done)

* `user/apps/disks.c` shows disks, partitions, images and the health of file systems. The work is done by `vdisk` (`user/base/vdisk.c`: GPT and MBR tables,
  FAT12/16/32 with check and repair, VecFS, VecCrypt, writing images), started by `vsysd` for administrators, one job at a time, progress in `/run/disks.log`
  (`P 0.42 text`, `T line`, `DONE text`, `ERROR text`).
* `user/apps/languages.c` shows what is installed (`/system/share/light` for the light ones, `/usr/share/vectra/packages` for the full ones), sets which kind
  starts (`P.micro`), and installs or removes the language pack (`vsys packs`, `packs-install`, `packs-remove`). `/usr/share/vectra/licenses` names licence and
  source of every package.
* `user/apps/help.c` shows `assets/help/NN-name.md` with the engine of Veil. The first line of a page is `<!-- group | icon | title | words for the search -->`;
  links lead to other pages (`internet.md#anchor`), start apps (`run:settings%20network`) or open the browser. A test follows every link.
* `user/apps/welcome.c` greets at the first login and in every live session.
* **Programs that users add** (`pip`, `npm -g`, `go install`, `cargo install`, `gem`) go below `~/.local`; `user/include/userenv.h` sets the variables and the
  `PATH`, in which the folders of the user come last.
* **Requests to `vsysd`** can be typed: `vsys REQUEST [WORD…]` prints the answer. All of them: whoami, login, verify, authorize, authorized, password, fullname,
  poweroff, reboot, mount, unlock, attach, unmount, network, dns, firewall, time, timezone, hostname, adduser, deluser, autologin, greeter, disk-format,
  disk-add, disk-delete, disk-check, disk-write, disk-stop, cryptchange, bootconf, install, packs, packs-install, packs-remove, remount-packs.
* **Clipboard.** `clipboard_text()` is what text fields paste (paths when files were copied); `rd_paste_pic` lets Writer and Slides take pictures.
* **Boot menu** (`boot/limine.conf`): hidden for one second, any key shows it: normal, with messages, careful (`nosmp nomsi`), text mode for repairs.

### Micro Java, Micro C++, Micro Rust (done)

One program, `micro`, with the names `microjava`, `microcpp` and `microrust`; sources in `user/micro/`. A program is read, parsed into a tree, every name is looked up
once, and the tree is walked. Nothing is compiled, and a small program needs about 15 MB.

* Shared: `micro.h` (read it first), `core.c` (values, collector, strings, arrays, maps), `lex.c` (tokens, preprocessor), `run.c` (statements, numbers), `iter.c`,
  `thread.c` (threads of the program take turns), `regex.c`. A value is 16 bytes with a run-time tag; arrays of numbers are packed.
* Java: `java.c` (parser), `javalib.c`, `javacoll.c`, `javatext.c`. Rust: `rust.c`, `rustlink.c` (names, traits, methods), `rustrun.c`, `rustfmt.c`, `rustlib.c`, `rustcoll.c`.
* C++: `cpp.h` (read first), `cpp.c` (declarations and statements), `cppexpr.c` (expressions), `cpprun.c` (types, overloads, templates, objects, where fields lie in
  memory), `cpplib.c` (strings, streams, functions of C, type traits), `cppcoll.c` (containers, views), `cppalgo.c`, `cppmore.c` (smart pointers, optional, variant,
  function, threads, 128-bit numbers), `cpptext.c` (format, chrono, random, file system).
* `prelude.java`, `prelude.rs` and `prelude.cpp` are parts of the libraries written in the languages themselves.
* `build/micro/names.h` is made from all `N_name` uses, so a new library function needs only its `case N_name`.
* Tests: `tests/micro/` holds programs and what the real tools printed for them. The programs run in the build with memory checkers.
* What they do not know (the message says so, and names the full tool). Java: programs of several files, reflection, Swing. Rust: the borrow checker (it expects programs
  that `rustc` accepts), `async`, other crates. C++: coroutines, modules, programs of several files, `wchar_t` strings, inheriting from library containers; `long double`
  is a `double`.

### Installation (done)

* `vinstall --run FILE` reads `key=value` lines (`struct conf`), writes `P 0.42 text` lines, then `DONE` or `ERROR text`. `vsysd` starts it for the
  interface (request `install`), which reads `/run/install.log`. Everything it needs is in RAM: `/system/boot` holds kernel and boot loaders, the block
  device `/dev/system` is the system image itself; the languages come from the start medium.
* Whole disks only. GPT: 1 BIOS boot partition with Limine's second stage, 2 EFI system partition (FAT32, 128 MB: `EFI/BOOT`, `boot/vectra.elf`,
  `boot/system.img`, `boot/limine.conf`), 3 root (type GUID = the bytes `VectraOS root 1`), VecFS or VecCrypt with VecFS inside.
* `update=1` replaces the system files of an installed VectraOS and keeps everything else. New files are written next to the old ones and then renamed, so a
  failed update leaves the old system working; without room for the new languages it stops before it changes anything. `vinstall --bootconf splash|resolution|keymap VALUE` changes
  `limine.conf`; the keyboard layout is there because the passphrase is asked before any settings can be read.
* Disk sizes and positions from `vx_blklist` are counted in units of `sector_size` (4096 for the RAM disk): use `vx_bytes()`.

### Command line system (done)

* `init` finds the root file system, prepares the directory tree and keeps `vsysd`, the desktop and an optional console shell
  running. Kernel options it reads: `root=DEV|PARTUUID=…|LABEL=…`, `crypt=DEV`, `shell` (console instead of desktop), `console`.
* `vsysd` answers requests on `/run/sys.sock`: accounts and passwords, mounting, network, firewall, time, power, formatting,
  installation. `sudo` and `su` are the only setuid programs.
* The live user is `live` (uid 1000), without a password.
* Full languages start through `lang`, which warns once per terminal when the computer has 4 GB of memory or less and names the light alternative.

## 5. Test status

Every row is a script in `tests/` that anyone can run again. `KEEP=dir` keeps the logs.

| Check | Result |
|---|---|
| `tests/sandbox.py`: a hostile app locked in like Veil, in the live system: 26 requests to the desktop, files, programs, system service | all refused |
| `tests/camera.py`: a USB camera with checksums in its pictures: isochronous, bulk, lost packets, unplugging; 5 modes each | all pass, 30 whole pictures per second |
| `tests/drives.py`: sticks and images through the system service: format, encrypt, eject, images, refusals | 51 checks pass |
| `tests/vdisk.py`: partitions and FAT repair against sfdisk, parted, fsck.fat, mtools | about 580 checks for each of 3 seeds pass |
| `tests/push.py`: the push script with a stand-in for GitHub | 25 checks pass, the last one with the whole project |
| `tests/micro.py`: 17 Java, 67 C++ and 29 Rust programs against OpenJDK 25, G++ and rustc | all print the same |
| `tests/apps.py`: 465 cases for all apps with memory checkers (dates against python-dateutil, songs and films against ffmpeg) | all pass |
| `tests/settings.py`: uses every control of all pages of Settings once and compares what happens with `settings.txt` | 362 controls, all have an effect |
| `tests/panel.py`: the same for panel, dock, launcher, menus, quick settings, calendar, session, overview and switcher | 178 controls, all have an effect |
| `tests/rights.py`: the same random file operations, signals and priorities by several users on Linux and on VectraOS | 5 seeds, 121 reports each, all the same |
| `tests/calls.py`: random system calls with random arguments by a user without rights, on machines with 256 MB to 2 GB and 1 to 4 processors; afterwards nothing may be left, the disk is checked | 6 machines, about 5 million calls in a minute: all fine |
| `tests/radix.py`: the page tree of the kernel against a simple table | identical |
| `tests/sheet_host.c`: 357 known results of formulas and formats | all match |
| `tests/sheetfiles_host.c`: xlsx, ods, csv there and back; 2 700 damaged files | identical; no crash |
| `tests/deck_host.c`: 2 154 random presentations and 24 foreign ones saved and opened again; 13 000 changes undone; 4 700 damaged files | identical; no crash |
| Kernel self test (`make build/ktest.iso`, 571 checks, 850 with a disk; `rules.c` also runs on Linux, as the yardstick) on BIOS, UEFI, USB stick, 256 MB to 6 GB, 1 to 6 CPUs, KVM and emulated `qemu64` | all pass |
| `tests/crypto.py`: kernel crypto against hashlib, OpenSSL and RFC 9106 (2807 comparisons) | all match |
| `tests/disks.sh`: VecFS on virtio, NVMe, AHCI, IDE, with and without MSI, BIOS and UEFI, 1 to 4 CPUs | 8 configurations, 850 checks each, all pass; host-side `vecfs check` clean |
| `tests/crash.sh`: the machine is killed at random moments while writing, then the disk is checked | 18 kills, always consistent |
| `tests/net.py`: transfers, DNS, ping on virtio-net, e1000, e1000e, RTL8139, without MSI, with 2 % packet loss | all pass |
| `tests/foreign.py`: FAT12/16/32 and ISO 9660 against mkfs.fat, fsck.fat, mtools and xorriso | all identical |
| `tests/usb.py`: storage, hubs, keyboard, mouse, tablet, CDC-ECM and RNDIS network, a stick pulled out while files are written | all pass; every synced file survives |
| `tests/audio.py`: tones through HDA and AC'97, recorded and analysed for pitch and gaps; microphone path | all pass |
| `tests/shell.py`: 159 snippets, `vsh` against bash | all agree |
| `tests/tools.py`: 1194 command lines, own core tools against GNU tools | all agree |
| `tests/langs.py`: the full languages inside VectraOS: Python, Perl, Ruby, PHP, Lua, GCC, G++, Node, TypeScript, Go, Rust, Java, SQLite, Bash, Git, Make with threads, files and network; pip, venv, npm, gem, cargo and go adding programs | 66 checks pass |
| `tests/installed.py`: installed systems, one encrypted, one encrypted with the languages: accounts, passwords, automatic login, name, time zone, boot screens, firewall, passphrase; languages removed, added again, updated, and an update that is refused because the disk is full | 87 checks pass |
| `tests/smoke.py`: all 28 apps and 19 pages of Settings on 512 MB, opened, photographed and closed | 47 of 47 |
| Micro languages (Lua, QuickJS, MicroPython, TinyCC) with 512 MB | run |
| `tests/desktop.py`: the desktop in memory with random settings and screens, 33 configurations with 400 random actions each, address and undefined-behaviour checkers | clean |
| `tests/monkey.py`: single apps, random actions from the states of the cases of `apps.py`, the same checkers | 195 runs with 300 actions each: one fault found and corrected, clean since |
| `tests/install.py`: install, start, log in, `sudo`, update; BIOS and UEFI, virtio, AHCI, IDE, NVMe, USB, with and without encryption, 512 MB, 4 GB disks | 5 machines, all pass |
| `tests/fat.py`: 7 FAT volumes (FAT12/16/32, clusters from 512 bytes, shifted data areas), folders and files written interleaved, compared with memory, fsck.fat and mtools | all identical |
| Graphical installer by hand (mouse and keyboard in QEMU): all pages, encrypted and not, full ISO with languages onto a 4 GB USB stick with 512 MB | works |
| Desktop on the VectraOS kernel, 512 MB, PS/2 mouse and USB tablet: launcher, terminal, snapping, lock, quick settings | works |

`make KDEBUG=1 kernel` builds a kernel that panics on double frees and on writes to freed memory. Run the suites with it
after changing drivers.

**Never tested, because no emulation exists here:** RTL8168/8111 network cards, real sound codecs, real USB hubs and phones.
The drivers follow the data sheets, but expect surprises on real machines.

## 6. Honest limits

Written down so that nobody claims otherwise, in the README or in the interface:

* **Wi-Fi and Bluetooth LE.** Every chip family needs its own large driver and vendor firmware. Linux has millions of lines
  for this. A from-scratch kernel cannot support "any" adapter. What VectraOS offers instead is wired Ethernet and USB
  tethering from a phone.
* **GPU.** The desktop runs on every GPU through the firmware framebuffer (UEFI GOP or VBE) and is drawn by the CPU. There is
  no 3D acceleration.
* **Battery level** needs an AML interpreter, which does not exist yet.

The rule for the interface: never show a control that does nothing.

## Where to continue

Everything in this document that is not listed under [Honest limits](#6-honest-limits) is finished and tested: kernel, command line system, languages, desktop,
installer, sandbox, all apps, help, licences, push script, README. The last round of all suites ran on 26 December 2026 with the final image.

To resume: read this file, then `build/dev/handover-26dec.txt` if it still exists (the notes of the last session, not part of the repository).
Build with `make iso`, change something, run `python3 tools/format.py`, the suites it touches, and `make check`.

Not tried yet, because it cannot be done here: real hardware, VirtualBox and VMware. A list of what to look at first on a real computer: does the picture
appear (firmware framebuffer), keyboard and touchpad (PS/2 or USB), the disk in Disks, a wired network, sound.

Ideas for later, roughly in the order of their use:

1. EHCI, for the USB sockets of computers older than about 2012; CDC-NCM, which newer phones use for tethering.
2. A PDF viewer, an own WebP decoder, a font for Chinese, Japanese and Korean.
3. More network cards; then Wi-Fi for one single, well documented family of chips.
4. Battery level (needs an interpreter for AML), sleep.
5. `ptrace` and gdb, so that Forge can debug.
6. ARM64: `kernel/arch` holds what depends on the processor; page tables, interrupts, start of the other cores, and drivers for the platform would be new.

Small things that are known: every `editor FILE` opens a new window of Forge; programs that are already open keep the old time zone; Sheets ignores the colours
of the series in charts of xlsx files; names of files with a line break cannot be copied and pasted; reading a file does not change its access time (on purpose).
