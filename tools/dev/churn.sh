#!/bin/bash
# Threads, signals and memory under load inside VectraOS (build/dev/churn/churn.c).
# churn.sh NAME "VM OPTIONS" KINDS [KINDS ...]      build/dev/churn/NAME.out; environment: KERNEL, SECS per run, FILE (for f and w; with the language pack)
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; O=build/dev/churn; n=$1 vm=$2; shift 2
{ echo "cp /system/test/churn /tmp/churn; chmod +x /tmp/churn"; for k in "$@"; do echo "${FILE:+FILE=$FILE }/tmp/churn ${SECS:-20} $k"; done; } > "$O/$n.sh"
t=$(( ${SECS:-20} * $# + 40 ))
timeout $((t + 20)) python3 tools/guest.py ${FILE:+--langs} --mem "${MEM:-1024}" --time $t --kernel "${KERNEL:-build/vectra.elf}" --vm "$vm" "$O/$n.sh" "$O/churn" > "$O/$n.out" 2>&1
echo "== $n"; grep -a 'churn \|WRONG\|panic\|SIG' "$O/$n.out" | head -30
