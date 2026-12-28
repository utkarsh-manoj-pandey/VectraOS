<!-- System | info | About VectraOS | version licence license open source gpl author kernel -->
# About VectraOS

VectraOS is a complete operating system written from scratch, with its own kernel, file system, desktop, browser, office apps, code editor and installer. It is a side project to show that this is possible, not a replacement for the system you depend on.

It is **free software** under the GNU General Public License, version 3 or later. You may use it, study it, change it and pass it on under the same licence. There is no warranty.

## Made by others

A few parts come from other projects, with thanks: the boot loader Limine, the C library musl, BearSSL for encrypted connections, the languages MicroPython, Lua, QuickJS and Tiny C, the database SQLite, decoders for pictures, sound and films from the stb, dr_libs, pl_mpeg, miniz, libwebp, FFmpeg and x264 projects, the words of Open English WordNet in the Dictionary, and the fonts Inter, JetBrains Mono, Liberation, DejaVu, Carlito, Caladea, Gelasio and Comic Neue. [Maps](run:maps) shows data of OpenStreetMap contributors. The full programming languages are packages of Alpine Linux, unchanged. Their licences are in the folder [/system/share/licenses](run:files%20/system/share/licenses).

## Under the hood

- The kernel understands the system calls of Linux, with code of its own. That is why GCC, Python or Java run without changes.
- The file system VecFS keeps a journal, so a power cut does not damage it, and it compresses files.
- The system itself is less than 20 MB, the dictionary, fonts and film formats another 20 MB, without the full languages.
