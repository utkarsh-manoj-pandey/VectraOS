<p align="center"><img src="assets/logo/vectra-icon.svg" width="110" alt=""></p>
<h1 align="center">VectraOS</h1>
<p align="center">A desktop operating system written from scratch: own kernel, own file system, own desktop, own apps.<br>It starts in about two seconds and is at home in 512 MB of memory.</p>

![The VectraOS desktop with the file manager](docs/pictures/desktop.jpg)

VectraOS is not a Linux distribution. The kernel, the drivers, the network stack, the file system, the window system, the browser engine, the office apps and the installer in this repository were all written for it. The kernel speaks the same language as Linux at one place only, the system call interface, so that unmodified compilers and interpreters (GCC, CPython, OpenJDK, Go, Rust, Node.js) run on it.

It is a side project to show that a complete operating system can be built like this. It is not meant to replace the system you depend on: please read [what works and what does not](#what-works-and-what-does-not) first.

| | |
|---|---|
| **Processor** | any 64-bit Intel or AMD processor, all cores |
| **Memory** | 512 MB are enough; the desktop itself uses about 35 MB, on a computer with 24 GB as well; all memory you have is used |
| **Storage** | runs from a USB stick without touching the disk; installs on 4 GB, with or without encryption |
| **ISO** | about 750 MB with all programming languages, 42 MB without |
| **Start** | BIOS and UEFI, from a disk, a stick or a disc; about 2 seconds to the desktop in a virtual machine |
| **Licence** | [GPL, version 3 or later](LICENSE) |

## Pictures

| | |
|---|---|
| ![](docs/pictures/forge.jpg) **Forge**, the code editor, runs a Python program | ![](docs/pictures/veil.jpg) **Veil**, the browser, with its own page engine |
| ![](docs/pictures/office.jpg) **Writer** and **Sheets** side by side | ![](docs/pictures/installer.jpg) The **installer** encrypts the disk if you like |
| ![](docs/pictures/vectraoffice.jpg) The start page of **Vectra Office** | ![](docs/pictures/imagestudio.jpg) **Image Studio** |
| ![](docs/pictures/games.jpg) **Game Studio** has 32 games | ![](docs/pictures/ambience.jpg) **Ambience** plays sounds that are computed, not recorded |
| ![](docs/pictures/wellbeing.jpg) **Wellbeing**: diary, plans, water, breathing | ![](docs/pictures/monitor.jpg) **System Monitor**: the whole system uses 38 MB here |
| ![](docs/pictures/launcher.jpg) The **launcher** finds apps, files and settings, and calculates | |

![Four of the 26 themes: Daylight, Neon Night, Sakura and Dunes](docs/pictures/looks.jpg)

Four of 26 themes. A theme changes wallpaper, colours, icons, panel, window buttons, pointer, sounds, start picture and login screen at once, and every part can be changed on its own.

## Try it

**In a window, without changing anything.** Download the ISO from the [releases](../../releases) and start it with QEMU:

```sh
qemu-system-x86_64 -accel kvm -cpu host -m 512 -smp 2 -cdrom vectraos-*.iso \
    -device qemu-xhci -device usb-tablet -nic user,model=virtio-net-pci -audiodev pa,id=a -device ich9-intel-hda -device hda-duplex,audiodev=a
```

VirtualBox and VMware should work too, but were not tested: type “Other/Unknown (64-bit)”, 512 MB of memory or more, network card “Intel PRO/1000”.

**On a real computer.** Write the ISO to a USB stick; this erases the stick. On Linux:

```sh
lsblk                                                                      # find the name of the stick, for example sdb
sudo dd if=vectraos-1.1-x86_64.iso of=/dev/sdX bs=4M status=progress conv=fsync
```

On Windows use [Rufus](https://rufus.ie) in DD mode or [balenaEtcher](https://etcher.balena.io). Switch off Secure Boot, start the computer from the stick, and you are on the desktop. Nothing on the computer is changed until you start **Install VectraOS** and confirm its last page.

**Installing** takes about a minute. The installer uses a whole disk or stick (at least 4 GB) and asks for keyboard, time zone, encryption, account and theme.

## What is inside

**Desktop.** Windows with snapping, workspaces, panel, dock, launcher with search and calculator, notifications, quick settings, widgets, lock screen, clipboard, drag and drop, 27 keyboard layouts, sounds. Everything is drawn in software, animated, and scales to high resolution screens.

| Group | Apps | Memory |
|---|---|---|
| Internet | **Veil**: tabs, downloads, reader for HTML, CSS (flexbox and grid) and SVG. It never contacts about 230 known trackers, removes tracking parts from addresses, forgets cookies and history when it is closed, and runs locked in: even a broken page cannot read your files. It has no JavaScript. **Vectra Maps**: OpenStreetMap with search, routes for car, bike and walking, own places, GPX, and what you have seen stays on the disk for later | Maps below 30 MB |
| Vectra Office | One start page for **Writer** (docx, odt, rtf, epub, HTML, Markdown, PDF; reads doc), **Sheets** (xlsx, ods, csv; 197 functions, charts, conditional formats; reads xls) and **Slides** (pptx, odp, templates, transitions, slide show; reads ppt), all with a ribbon. **Documents**: reads PDF and signs, marks, fills in, sorts and changes it. **Converter**: every usual kind of document into every other, also many at once | a few MB each |
| Studios | **Image Studio**: looks, light and colour, curves, effects, retouching, hiding faces, text and shapes, many pictures at once, all usual formats. **Video Studio**: several tracks, cuts, transitions, titles, looks, sound, export as MP4 and more. **DB Studio**: SQLite with tables to edit, SQL editor, diagram. **Game Studio**: 32 games | below 50, 100, 20 and 10 MB |
| Programming | **Forge**: 53 languages highlighted, 16 with a Run button, projects, outline, problems, two files side by side, search in all files, several cursors, command palette, built-in terminal; **Languages** shows what is installed | |
| Every day | **Wellbeing**: diary, planner, meals, tasks, water, breathing, memory games. **Ambience**: 41 sounds of nature and places, computed, mixed by you. **Clock** (alarms, timer, world clock), **Calendar**, **Notes**, **Notepad**, **Dictionary** with 161 000 words, **Passwords** (encrypted, with codes for the second step) | below 5 MB, Wellbeing and Ambience below 20 |
| Pictures, sound, film | **Images**, **Paint**, **Screenshot**, **Recorder** (screen with sound), **Sound Recorder**, **Camera** (photos and films), **Video**, **Music** | |
| Tools | **Files**, **Terminal**, **Calculator**, **Archives**, **Disks**, **Cleaner**, **Antivirus**, **System Monitor**, **Settings** (19 pages), **Help**, **System Guide** (every command with examples to try), **OS Assistant** (answers questions about the system and does what you ask, without a network) | |

The memory of the apps is what each one uses by itself in a running system; the limits are checked.

**Programming languages.** With 4 GB of memory or less the light version starts by itself, and you are asked before a full one is used, because large programs could run out of memory. With more than 4 GB you simply choose.

| | Full | Light |
|---|---|---|
| Python | CPython 3.14 with pip | MicroPython 1.29 |
| C | GCC 16 | Tiny C |
| C++ | G++ 16 | **Micro C++** |
| Java | OpenJDK 25 | **Micro Java** |
| JavaScript, TypeScript | Node.js 26 with npm, TypeScript 6 | QuickJS |
| Rust | rustc and Cargo 1.100 | **Micro Rust** |
| Go, Ruby, Perl, PHP, Lua, SQL | Go 1.27, Ruby 4.0, Perl 5.44, PHP 8.5, Lua 5.5, SQLite 3.55 | Lua 5.5, SQLite 3.55 |

Micro Java, Micro C++ and Micro Rust are interpreters of our own (`user/micro/`). They start a program at once, without compiling it, need about 15 MB of memory, and know the language that is taught and used every day: classes, generics, closures, exceptions, pattern matching, threads and the usual library.

**Command line.** An own shell (`vsh`) that follows POSIX, with suggestions and coloured input, and about 150 own tools: `ls`, `grep`, `sed`, `awk`, `find`, `tar`, `vi`, `less`, `top`, `ip`, `curl`, and so on.

**Security.** Disk encryption with AES-256-XTS and Argon2id, passwords stored with Argon2id, a firewall that lets nothing in by default, kernel and programs at random addresses, no memory that is writable and executable, SMEP, SMAP and UMIP, and a sandbox (`pledge` and `unveil`, after the idea of OpenBSD) that the browser and the viewers use on themselves. The panel shows when a program uses the camera or the microphone.

## What works and what does not

| Part | State |
|---|---|
| Disks | SATA (AHCI), NVMe, IDE, USB, virtio |
| USB | computers since about 2012 (USB 3 controllers, xHCI), hubs, keyboards, mice, sticks |
| Network | wired: Intel (e1000, e1000e family), Realtek (RTL8139, RTL8168), virtio; phones as a modem through USB (tethering) |
| Sound | Intel HD Audio, AC'97 |
| Keyboard, touchpad | USB, PS/2, and the I²C kind that most laptops since about 2015 have inside (HID over I²C), with gestures of two and three fingers |
| Battery | level, time left and health on computers with the usual ACPI batteries |
| Films | MP4, MKV, WebM, MOV and AVI with H.264, H.265, VP8, VP9, MPEG and many older kinds (not AV1); the processor unpacks them |
| Camera | USB cameras of the usual kind (UVC, with JPEG, YUYV or NV12), which most built-in ones are too |
| Graphics | a picture on every card, in the resolution that the firmware chose; the processor draws |
| **Wi-Fi, Bluetooth** | **no.** Each chip needs its own large driver and firmware of its maker. The way around: connect a phone with a USB cable and switch on USB tethering |
| **3D graphics, video acceleration** | **no** |
| **Sleep** | **no**; closing the lid locks the screen and switches it off |
| **Secure Boot** | **no**, switch it off |
| ARM computers | not yet |

Most drivers were tested in virtual machines only (QEMU). On real hardware, expect surprises; a [report](../../issues) with the details that Settings → About copies for you is welcome.

## Build it yourself

You need Linux on an x86-64 computer, GCC, GNU make, Python 3.12 or later, about 8 GB of free space, and an internet connection for the first step. Nothing is installed on your system and no root rights are needed.

```sh
make setup        # once: tools, sources of the few parts made by others, packages of the languages (about 900 MB)
make iso          # build/vectra.iso
make run          # starts it in a window
```

On Arch and Manjaro, `make setup` fetches QEMU and xorriso into `.toolchain/` by itself. On other systems it says which packages are missing, on Debian and Ubuntu for example `sudo apt install gcc make patch xorriso qemu-system-x86 qemu-system-gui ovmf`.

| Command | What it does |
|---|---|
| `make iso-small` | the ISO without the full programming languages, 42 MB |
| `python3 tools/run.py --disk my.img` | the window with an empty virtual disk, to try the installer |
| `make check` | the quick tests |
| `python3 tools/format.py` | formats the C and Python sources with clang-format and ruff, always the same versions |
| `echo 'uname -a' \| python3 tools/guest.py -` | runs a shell script inside VectraOS and prints the result |

## How it is built

```
  Veil   Writer   Sheets   Forge   Files   Settings   …          user/apps    one program with many names
  ─────────────────────────────────────────────────────
  Aura: window server, panel, dock, launcher, login                user/aura    and the toolkit that all apps share
  vsh, core tools, init, vsysd (accounts, disks, network)          user/base, user/box
  ═════════════════════════ system calls ═══════════════
  processes, scheduler │ memory, compression │ TCP/IP, firewall    kernel/proc, kernel/mm, kernel/net
  VecFS, VecCrypt, FAT, ISO 9660, /proc                            kernel/fs, kernel/crypto
  storage, USB, network, sound, display, input                     kernel/drivers
  ─────────────────────────────────────────────────────
  Limine (boot loader, not ours)                                   boot/
```

- **[SPECS-DEVELOPMENT.md](SPECS-DEVELOPMENT.md)** has the whole design: every subsystem, the decisions behind it, formats, and what is still missing. Start there to work on the code.
- **Kernel**: 64-bit, all cores, fair scheduler, copy-on-write, demand paging, page cache, and compression of memory that is not in use, which is why 512 MB go a long way.
- **VecFS**: journal, checksums on metadata, transparent compression. The machine was killed while writing again and again; the disk was consistent every time.
- **Aura**: windows are drawn by the apps into shared memory, and only what changed is copied to the screen.

What others made, with thanks: the boot loader Limine, the C library musl, BearSSL, MicroPython, Lua, QuickJS, Tiny C, decoders by stb, dr_libs, pl_mpeg and miniz, and the fonts Inter, JetBrains Mono and Liberation. The full languages are unchanged packages of Alpine Linux. [docs/THIRD-PARTY.md](docs/THIRD-PARTY.md) lists all of them with their licences.

## Tests

Every test is a script that you can run again. Some highlights:

| Test | What it checks |
|---|---|
| `build/ktest.iso` | 571 checks of the kernel from inside, 850 with a disk, on BIOS and UEFI, with 256 MB to 6 GB and 1 to 6 processors |
| `tests/tools.py`, `tests/shell.py` | about 1200 command lines and 159 scripts against the GNU tools and Bash |
| `tests/crypto.py` | the encryption of the kernel against OpenSSL, 2800 comparisons |
| `tests/crash.sh` | kills the machine while it writes, then examines the disk |
| `tests/apps.py` | more than 400 cases with keys and clicks in all apps, with memory checkers |
| `tests/micro.py` | 113 programs in Java, C++ and Rust, which have to print the same as with OpenJDK, G++ and rustc |
| `tests/install.py` | installs, starts, logs in and updates on five kinds of machines, with and without encryption |
| `tests/sandbox.py` | a hostile program tries to break out of the sandbox |

## Licence

VectraOS is free software: you can use, study, change and share it under the terms of the [GNU General Public License](LICENSE), version 3 or (at your option) any later version. Whoever passes on a changed version has to publish its source code under the same licence. There is no warranty.
