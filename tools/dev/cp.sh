#!/bin/bash
# Micro C++ against g++, three programs at a time: cp.sh FILE.cpp…   the answer of the real tool is asked for only once per text of a program
R=$(cd "$(dirname "$0")/../.." && pwd); C=$R/build/dev/real/cpp; mkdir -p "$C"
export ASAN_OPTIONS=detect_stack_use_after_return=0:detect_leaks=0
norm() { grep -Ev "ASan is ignoring|core dumped|^Aborted$|dumped core"; }
one() {
    f=$(realpath "$1"); b=$(basename "$f"); h=$(sha1sum < "$f" | cut -c1-16); o=$C/$h; in=${f%.cpp}.in; [ -f "$in" ] || in=/dev/null
    if [ ! -f "$o/real.txt" ]; then
        mkdir -p "$o"; cp -f "$f" "$o/$b"
        if (cd "$o" && timeout 120 g++ -std=c++23 -O1 -w -pthread -fdiagnostics-color=never -o prog "$b" > real.txt 2>&1); then
            (cd "$o" && ulimit -c 0 && timeout "${LIMIT:-8}" stdbuf -o0 ./prog < "$in" 2> "$o/err.txt" > "$o/out.txt"; echo "exit $?" > "$o/code.txt") 2> /dev/null
            cat "$o/out.txt" "$o/err.txt" "$o/code.txt" > "$o/real.txt"
        fi
    fi
    (cd "$o" && ulimit -c 0 && timeout "${LIMIT:-8}" "$R/build/host/micro" cpp "$b" < "$in" 2> "$o/merr.txt" > "$o/mout.txt"; echo "exit $?" > "$o/mcode.txt") 2> /dev/null
    cat "$o/mout.txt" "$o/merr.txt" "$o/mcode.txt" | norm > "$o/micro.txt"
    if norm < "$o/real.txt" | diff -q - "$o/micro.txt" > /dev/null; then echo "same: $b ($(wc -l < "$o/real.txt") lines)"
    else
        norm < "$o/real.txt" | diff - "$o/micro.txt" > "$o/diff.txt"
        { echo "DIFFERENT: $b"; grep '^<' "$o/diff.txt" | cut -c1-"${WIDTH:-260}" | head -"${LINES_MAX:-14}"; echo "   --- micro:"; grep '^>' "$o/diff.txt" | cut -c1-"${WIDTH:-260}" | head -"${LINES_MAX:-14}"; } > "$o/show.txt"
        cat "$o/show.txt"
    fi
}
if [ "$1" = --one ]; then one "$2"; exit; fi
e=$(make -s -k -j6 -C "$R" build/host/micro 2>&1 | grep -E "error|warning|undefined" | sort -u | cut -c1-230)
if [ -n "$e" ]; then echo "$e"; case "$e" in *error*|*undefined*) exit 1;; esac; fi
printf '%s\0' "$@" | xargs -0 -P 3 -n 1 "$0" --one
