#!/bin/bash
# Micro against the real thing: jv.sh FILE.{java,cpp,rs}…   runs each program with both and shows the difference (real Java and Rust come from the language pack)
R=$(cd "$(dirname "$0")/../.." && pwd)
for f; do
    f=$(realpath "$f"); d=$(dirname "$f"); b=$(basename "$f"); n=${b%.*}; o=$R/build/dev/real/$n; mkdir -p "$o"; cp -f "$f" "$o/"
    case $b in
    *.java) l=java; timeout ${LIMIT:-60} "$R/tools/dev/full.sh" "$o" bash -c "javac -g -Xlint:none -nowarn $b 2>&1 && java $n" > "$o/real.txt" 2>&1 ;;
    *.rs) l=rust; timeout ${LIMIT:-60} "$R/tools/dev/full.sh" "$o" bash -c "rustc --edition 2024 -A warnings -o prog $b 2>&1 && ./prog" > "$o/real.txt" 2>&1 ;;
    *) l=cpp; { g++ -std=c++23 -O1 -w -o "$o/prog" "$f" && timeout "${LIMIT:-20}" "$o/prog"; } > "$o/real.txt" 2>&1 ;;
    esac
    "$R/tools/dev/mj.sh" $l "$f" > "$o/micro.txt" 2>&1
    if diff -q "$o/real.txt" "$o/micro.txt" > /dev/null; then echo "same: $b ($(wc -l < "$o/real.txt") lines)"; else echo "DIFFERENT: $b"; diff "$o/real.txt" "$o/micro.txt" | cut -c1-${WIDTH:-300} | head -${LINES_MAX:-30}; fi
done
