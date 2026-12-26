#!/bin/bash
# Builds a small C program against the host build of the apps (without main.c) and runs it: ctest.sh FILE.c [ARGS…]
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; s=$1; shift; O=build/dev/$(basename "$s" .c); make -s -j6 build/host/vapps || exit 1
own=$(sed -n 's|^#include "\.\./user/apps\(/.*\.c\)"|\1|p' "$s")  # a source file that the program includes itself
gcc -fsanitize=address,undefined -fno-sanitize-recover=undefined -O1 -g -w -Iuser/include -Iuser/aura -Iuser/apps -Iuser/lib -Ithird_party -Ithird_party/miniz "$s" $(ls build/h/user/apps/*.c.o | grep -v -e /main.c ${own:+-e "$own"}) \
    $(for f in draw text icons theme wall util ui proto keymap looks cursor client; do echo build/h/user/aura/$f.c.o; done) build/h/user/lib/{calc,http}.c.o build/h/third_party/miniz/miniz.c.o build/h/libbearssl.a -lm -o "$O" || exit 1
AURA_SHARE=$R/build/share ASAN_OPTIONS=detect_leaks=0 "$O" "$@"
