#!/bin/bash
# Micro Rust against rustc, three programs at a time: rs.sh FILE.rs…   the answer of the real tool is asked for only once per text of a program
R=$(cd "$(dirname "$0")/../.." && pwd); C=$R/build/dev/real/rust; mkdir -p "$C"
export ASAN_OPTIONS=detect_stack_use_after_return=0:detect_leaks=0
norm() { sed -E "s/^(thread '[^']*') \([0-9]+\)/\1/; /^note: run with .RUST_BACKTRACE/d; /ASan is ignoring/d"; }
one() {
    f=$(realpath "$1"); b=$(basename "$f"); h=$(sha1sum < "$f" | cut -c1-16); o=$C/$h; in=${f%.rs}.in; [ -f "$in" ] || in=/dev/null
    if [ ! -f "$o/real.txt" ]; then
        mkdir -p "$o"; cp -f "$f" "$o/$b"
        if timeout 120 "$R/tools/dev/full.sh" "$o" rustc --edition 2024 -A warnings -o prog "$b" > "$o/real.txt" 2>&1; then
            timeout "${LIMIT:-20}" "$R/tools/dev/full.sh" "$o" ./prog < "$in" 2> "$o/err.txt" > "$o/out.txt"; echo "exit $?" > "$o/code.txt"
            cat "$o/out.txt" "$o/err.txt" "$o/code.txt" > "$o/real.txt"
        fi
    fi
    (cd "$(dirname "$f")" && timeout "${LIMIT:-20}" "$R/build/host/micro" rust "$b" < "$in" 2> "$o/merr.txt" > "$o/mout.txt"; echo "exit $?" > "$o/mcode.txt")
    cat "$o/mout.txt" "$o/merr.txt" "$o/mcode.txt" | norm > "$o/micro.txt"
    if norm < "$o/real.txt" | diff -q - "$o/micro.txt" > /dev/null; then echo "same: $b ($(wc -l < "$o/real.txt") lines)"
    else
        norm < "$o/real.txt" | diff - "$o/micro.txt" > "$o/diff.txt"
        { echo "DIFFERENT: $b"; grep '^<' "$o/diff.txt" | cut -c1-"${WIDTH:-260}" | head -"${LINES_MAX:-14}"; echo "   --- micro:"; grep '^>' "$o/diff.txt" | cut -c1-"${WIDTH:-260}" | head -"${LINES_MAX:-14}"; } > "$o/show.txt"
        cat "$o/show.txt"
    fi
}
if [ "$1" = --one ]; then one "$2"; exit; fi
make -s -k -j6 -C "$R" build/host/micro 2>&1 | grep -E "error|warning|undefined" | sort -u | cut -c1-230
printf '%s\0' "$@" | xargs -0 -P 3 -n 1 "$0" --one
