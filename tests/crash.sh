#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Crash consistency: three processes churn a VecFS disk, the machine is killed at a random moment, and the disk must
# still pass a full check without repairs. usage: crash.sh [ROUNDS]
cd "$(dirname "$0")/.." || exit 1
T=${TMPDIR:-/tmp}/vectra-crash.$$; mkdir -p "$T"; trap 'rm -rf "$T"' EXIT
python3 tools/mkiso.py -o "$T/t.iso" --system build/ktest.img --cmdline "verbose panic=exit churn=/dev/vda" > /dev/null
one() {
    truncate -s 128M "$T/$1.img"; build/host/vecfs mkfs "$T/$1.img" > /dev/null || return
    for k in 1 2 3; do                                         # crash, replay the journal on the next mount, crash again
        d=$(awk -v s="$1$k$$" 'BEGIN { srand(s); printf "%.2f", 1 + rand() * 6 }')
        timeout 120 python3 tools/vm.py --iso "$T/t.iso" --disk "$T/$1.img" --serial "$T/$1.log" -- "wait churning 60; sleep $d" > "$T/$1.out" 2>&1 || { echo "run $1.$k: FAILED to run"; tail -5 "$T/$1.out"; return; }
        r=$(build/host/vecfs check -q "$T/$1.img" 2>&1 | tail -3)
        case "$r" in *clean) echo "run $1.$k (killed after ${d} s): $(echo "$r" | sed 's/.*img: //')";; *) echo "run $1.$k: DAMAGED: $r"; [ -n "$KEEP" ] && cp "$T/$1.img" "$KEEP/"; return;; esac
    done
}
for i in $(seq "${1:-6}"); do one "$i" & done > "$T/result"; wait; cat "$T/result"
good=$(grep -c 'clean' "$T/result"); echo "crash: $good of $((${1:-6} * 3)) disks are clean"; [ "$good" = $((${1:-6} * 3)) ]
