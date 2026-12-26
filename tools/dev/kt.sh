#!/bin/bash
# The kernel self test with a VecFS disk, one machine per word: kt.sh [virtio|nvme|ahci|ide|usb|hub[:CPUS[:MB[:vm.py options]]]] …
# Results and logs: build/dev/kt/NAME.log. At most three at the same time. environment: B (build folder), TIMES (each machine again and again until one fails)
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; O=$R/build/dev/kt; B=${B:-build}; mkdir -p "$O"
one() { IFS=: read -r kind cpus mem opts <<< "$1"; n=$kind-${cpus:-4}-${mem:-1024}; i=$O/$n.img; disk=(--disk "$i,$kind")
    case $kind in virtio) d=/dev/vda ;; nvme) d=/dev/nvme0n1 ;; *) d=/dev/sda ;; esac
    [ "$kind" = hub ] && disk=(--qemu=-drive "--qemu=if=none,id=u0,format=raw,cache=unsafe,file=$i" --device qemu-xhci,id=x --device usb-hub,bus=x.0,port=1 --qemu=-device --qemu=usb-storage,bus=x.0,port=1.2,drive=u0)
    python3 tools/mkiso.py -o "$O/$n.iso" --kernel "$B/vectra.elf" --system "$B/ktest.img" --cmdline "verbose panic=exit testdisk=$d" > /dev/null
    for t in $(seq "${TIMES:-1}"); do
        truncate -s 0 "$i"; truncate -s 600M "$i"; build/host/vecfs mkfs -L "$kind" "$i" > /dev/null
        # shellcheck disable=SC2086
        timeout "${LIMIT:-100}" python3 tools/vm.py --iso "$O/$n.iso" "${disk[@]}" --serial "$O/$n.log" --smp "${cpus:-4}" --mem "${mem:-1024}" $opts -- 'wait ktest: \d+ passed 90; sleep 0.3' > "$O/$n.out" 2>&1
        r="$(grep -a 'ktest: .*passed' "$O/$n.log" | tr -d '\r') | $(build/host/vecfs check -q "$i" 2>&1 | sed 's/.*: //' | tail -1)"
        bad=$(grep -a 'FAIL\|PANIC\|BUG\|WATCHDOG\|timed out\|I/O error' "$O/$n.log" | head -12)
        case $bad$r in " | "*|*FAIL*|*PANIC*|*BUG*|*WATCHDOG*|*error*) echo "$n: run $t: $r"; echo "$bad"; return ;; esac
    done; echo "$n: $r${TIMES:+ ($TIMES times)}"; }
for a in "${@:-virtio}"; do while [ "$(jobs -rp | wc -l)" -ge 3 ]; do wait -n; done; one "$a" & done; wait
