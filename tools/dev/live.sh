#!/bin/bash
# Live systems in QEMU, at most three at the same time: live.sh "MEM [vm.py options]" "SCRIPT" ["MEM …" "SCRIPT"] …
# A terminal is open and has the keyboard when a script starts. environment: ISO, OUT (pictures), LIMIT, TAIL, PRE (script before the terminal opens)
R=$(cd "$(dirname "$0")/../.." && pwd); OUT=${OUT:-$R/build/dev/shots}; mkdir -p "$OUT"; cd "$OUT" || exit 1
while [ $# -ge 2 ]; do read -r mem opts <<< "$1"
    while [ "$(jobs -rp | wc -l)" -ge 3 ]; do wait -n; done
    (nice -n 5 timeout "${LIMIT:-70}" python3 "$R/tools/vm.py" --iso "$R/build/${ISO:-vectra-small.iso}" --mem "$mem" --device qemu-xhci --device usb-tablet $opts -- "sleep 5; ${PRE-key super+enter; sleep 1.2;} $2" 2>&1 | grep -v "vm: screenshot" | tail -"${TAIL:-12}" | sed "s/^/[$mem] /") & shift 2; done; wait
