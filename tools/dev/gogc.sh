#!/bin/bash
# The Go compiler with garbage collection all the time, four at once: finds faults of threads, signals and memory quickly.
# gogc.sh NAME [SECONDS [VM OPTIONS [GODEBUG [KERNEL]]]]      build/dev/go/NAME.out; environment: MEM, GC
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; O=build/dev/go; mkdir -p "$O"; n=$1 s=${2:-60}
{ [ -n "$4" ] && echo "export GODEBUG=$4"; echo "SECS=$s JOBS=${JOBS:-6}; ${GC:+export GOGC=$GC}"; cat tools/dev/gogc.guest; } > "$O/$n.sh"
timeout $((s + 180)) python3 tools/guest.py --langs --mem "${MEM:-3072}" --time $((s + 150)) --kernel "${5:-build/vectra.elf}" --vm "$3" "$O/$n.sh" > "$O/$n.out" 2>&1
echo "== $n"; grep -a 'BAD\|DONE\|START\|kernel panic' "$O/$n.out" | head -24 | cut -c1-200
