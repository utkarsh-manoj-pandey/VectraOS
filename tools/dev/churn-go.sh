#!/bin/bash
# The checking program of churn.sh next to a real compiler run.
# churn-go.sh NAME KINDS1 KINDS2 KINDS3      build/dev/churn/NAME.out; environment: KERNEL, VM (options)
R=$(cd "$(dirname "$0")/../.." && pwd)
cd "$R" || exit 1
O=build/dev/churn
{ echo "K1=$2 K2=$3 K3=$4"; cat "$O/both.guest"; } > "$O/$1.sh"
timeout 260 python3 tools/guest.py --langs --mem 3072 --time 230 --kernel "${KERNEL:-build/vectra.elf}" --vm "$VM" "$O/$1.sh" "$O/churn" > "$O/$1.out" 2>&1
echo "== $1"
grep -a 'WRONG\|churn \|FAILED\|rounds:\|fatal\|tmpfs' "$O/$1.out" | cut -c1-220
