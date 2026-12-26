#!/bin/bash
# builds the host tests without running them
cd "$(dirname "$0")/../.." || exit 1; O=$(ls build/h/user/apps/*.c.o | grep -v main.c; for f in draw text icons theme wall util ui proto keymap looks cursor client; do echo build/h/user/aura/$f.c.o; done; echo build/h/user/lib/calc.c.o build/h/user/lib/http.c.o build/h/third_party/miniz/miniz.c.o build/h/libbearssl.a)
gcc -fsanitize=address,undefined -fno-sanitize-recover=undefined -O1 -g -w -Iuser/include -Iuser/aura -Iuser/apps -Iuser/lib -Ithird_party -Ithird_party/miniz tests/$1.c $O -lm -o build/dev/$1
