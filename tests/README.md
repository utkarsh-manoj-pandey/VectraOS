# Tests

`make check` runs the quick ones, one after the other, in a few minutes. All others are started by hand; each is a script without surprises: it works on throw-away files, prints what failed, and ends with 0 when everything is right.

The scripts need Python 3.12 or later with `cryptography`, `numpy` and `Pillow`, and some use tools of the build machine to compare with: bubblewrap, dosfstools, mtools, parted, ffmpeg. Tests with virtual machines are fast with KVM and very slow without it. Run only one of those at a time: each starts several machines.

## In a virtual machine

| Script | What it checks |
|---|---|
| `make build/ktest.iso`, then `python3 tools/vm.py --iso build/ktest.iso --tail 60 -- 'wait ktest: \d+ passed 60'` | the kernel from inside: 571 checks of system calls, memory, files, processes, signals, network, sandbox |
| `../tools/dev/kt.sh [KIND:CPUS:MB]…` | the same with a VecFS disk on `virtio`, `nvme`, `ahci`, `ide`, `usb` or `hub` (a stick behind a hub): 850 checks, also mounting twice, images in images, unmounting while others write, and a file larger than the memory allows to wait. `TIMES=20` in front repeats each until it fails |
| `rights.py [SEED [RUNS [STEPS]]]` | who may do what: the same random file operations, signals and priorities by several users on the Linux of the build machine and on VectraOS. The reports have to be identical |
| `calls.py [SEED [MACHINES [SECONDS]]]` | random system calls with random arguments. The kernel must survive, no process and no memory may be left, and the disk must be clean |
| `../tools/dev/goheap.sh NAME short\|long [SECONDS]` | a Go program that checks its whole heap while the collector runs; needs the language pack. Finds faults of memory and threads that nothing else shows |
| `disks.sh` | the same checks on VecFS behind virtio, NVMe, AHCI and IDE, on BIOS and UEFI, with 1 to 4 processors |
| `crash.sh [ROUNDS]` | kills the machine at a random moment while three programs write, then examines the disk |
| `net.py` | transfers, name lookup and ping over every emulated network card, with and without lost packets |
| `usb.py [WORD…]` | sticks, hubs, keyboard, mouse, network adapters, and a stick that is pulled out while files are written |
| `audio.py` | tones through every emulated sound card, recorded and measured |
| `camera.py [plain] [lossy] [bulk]` | a make-believe USB camera (`fake_camera.py`) whose pictures carry checksums: all formats and sizes, lost packets, and pulling it out while it films |
| `fat.py [SEED]`, `foreign.py` | FAT12/16/32 and ISO 9660 against mkfs.fat, fsck.fat, mtools and xorriso |
| `install.py` | installs on five kinds of machines, starts from the disk, logs in, updates |
| `installed.py` | two installed machines, one of them encrypted: people and passwords, automatic login, name of the computer, time zone, boot screens, firewall, a new passphrase, a login by keyboard |
| `smoke.py [WORD…]` | opens every app and every page of Settings on a computer with 512 MB, takes a picture of each and closes it again |
| `langs.py [WORD…]` | the full languages: a real program in each (threads, files, network, standard library), and pip, venv, npm, gem, cargo and go adding programs from a make-believe package server |
| `drives.py` | USB sticks and disk images through the system service: format, encrypt, eject, and what has to be refused |
| `sandbox.py` | a hostile program (`boxed.c`) that is locked in like the browser and tries to get out |

## On the build machine

| Script | What it checks |
|---|---|
| `apps.py [WORD…]` | all apps, with keys and clicks and memory checkers; the cases are in `cases/`. The Camera app never touches a real camera here, it gets the one of `camera_host.c` |
| `monkey.py [SEED] [RUNS] [WORD]` | random keys, clicks and drags for every app, starting from the documents and states of the cases above |
| `desktop.py [SEED] [RUNS]` | the whole desktop in memory with random settings, a random screen, all apps and hundreds of random actions |
| `settings.py [PAGE…]`, `panel.py [STATE…]` | uses every control of Settings, and of the desktop itself, once and writes down what happens. The lists `settings.txt` and `panel.txt` say what is right; `--write` makes them anew: read the difference before you keep it |
| `radix.py [SEED [RUNS]]` | the page tree of the kernel against a simple table, also when memory runs out |
| `tools.py [TEXT…]` | about 1200 command lines, own tools against GNU tools; inside bubblewrap, so that a mistake cannot delete anything |
| `shell.py` | 165 snippets, `vsh` against Bash |
| `guide.py` | every entry of the System Guide: is there an explanation for each command, and does every example do what it says |
| `aml.py` | the interpreter for ACPI code against small programs with known results |
| `pictures.py`, `strips.py` | the reader of pictures against Pillow, and packed windows against windows that are drawn whole |
| `touch.py` | fingers on a touchpad: 46 recorded and invented movements |
| `sqlite.py` | the command `sqlite3` against the original |
| `mapserver.py PORT` | not a test: a make-believe map server for the cases of `cases/maps.py` |
| `micro.py [WORD…]` | Micro Java, Micro C++ and Micro Rust: 113 programs in `micro/` against what the real tools printed (`--update` asks them again) |
| `crypto.py` | the encryption code of the kernel against hashlib, OpenSSL and the test vectors of RFC 9106 |
| `vdisk.py [SEED]` | partitions and FAT repair against sfdisk, parted, fsck.fat and mtools |
| `media.py` | sound and film decoders against ffmpeg |
| `push.py` | `push_to_github.py` with a stand-in for GitHub |

The programs `*_host.c` make random changes, or read damaged files, and look for crashes and differences. `tools/dev/ctest.sh tests/NAME_host.c [ARGUMENTS]` builds and starts one; the first lines of each file say what it can do.

## Environment

| Variable | Meaning |
|---|---|
| `KEEP=DIR` | keep the logs of the virtual machines |
| `V=1` | print every single check (`drives.py`, `installed.py`, `langs.py`) |
| `BIN=DIR` | take `vapps` and `aura` from there instead of `build/host`: with a copy you can go on building during a long test (`apps.py`, `monkey.py`, `desktop.py`, `settings.py`, `panel.py`) |
| `TMPDIR=DIR` | another place for temporary files; a disk image can take 512 MB |
