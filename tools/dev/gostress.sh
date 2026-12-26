#!/bin/bash
# Compiles, checks and tests a Go program with an empty cache, again and again: the hardest test for threads, memory and signals that there is.
# gostress.sh NAME [SECONDS [VM OPTIONS [GODEBUG [KERNEL]]]]      build/dev/go/NAME.out; environment: MEM
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; O=build/dev/go; mkdir -p "$O"; n=$1 s=${2:-100}
{ echo "export CGO_ENABLED=0"; [ -n "$4" ] && echo "export GODEBUG=$4"; [ -n "$GC" ] && echo "export GOGC=$GC"; sed "s/ + [0-9]* ))/ + $s ))/" tools/dev/gostress.guest; } > "$O/$n.sh"
timeout $((s + 60)) python3 tools/guest.py --langs --mem "${MEM:-3072}" --time $((s + 50)) --kernel "${5:-build/vectra.elf}" --vm "$3" "$O/$n.sh" > "$O/$n.out" 2>&1
echo "$n: $(grep -a 'rounds:\|FAILED\|fatal error\|^panic\|unexpected fault\|SIG' "$O/$n.out" | head -5 | tr '\n' ' ' | cut -c1-300)"
