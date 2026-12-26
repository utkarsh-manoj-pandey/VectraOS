#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs the self test with a VecFS disk behind every storage controller, several at once, then checks each disk from the host.
cd "$(dirname "$0")/.." || exit 1
T=${TMPDIR:-/tmp}/vectra-disks.$$; mkdir -p "$T"; trap 'rm -rf "$T"' EXIT
one() { # name, qemu disk kind, device in VectraOS, extra vm.py options
    n=$1; kind=$2; dev=$3; shift 3
    truncate -s 512M "$T/$n.img"; build/host/vecfs mkfs -L "$n" "$T/$n.img" > /dev/null || { echo "$n: mkfs failed"; return; }
    python3 tools/mkiso.py -o "$T/$n.iso" --system build/ktest.img --cmdline "verbose panic=exit testdisk=$dev" > /dev/null
    timeout 200 python3 tools/vm.py --iso "$T/$n.iso" --disk "$T/$n.img,$kind" --serial "$T/$n.log" "$@" -- 'wait ktest: \d+ passed 150; sleep 0.3' > "$T/$n.out" 2>&1
    echo "$n: $(grep -a 'ktest: .*passed' "$T/$n.log" | tr -d '\r') | $(grep -a '64 MiB: ' "$T/$n.log" | head -1 | tr -d '\r') | $(build/host/vecfs check -q "$T/$n.img" 2>&1 | tail -1)"
    grep -a 'FAIL\|PANIC\|timed out\|I/O error' "$T/$n.log" | head -5; [ -n "$KEEP" ] && cp "$T/$n.log" "$KEEP/"; true
}
{
    one virtio virtio /dev/vda & one nvme nvme /dev/nvme0n1 & one ahci ahci /dev/sda & one ide ide /dev/sda & wait
    one nvme-nomsi nvme /dev/nvme0n1 --smp 4 & one ahci-1cpu ahci /dev/sda --smp 1 --mem 256 & one ahci-uefi ahci /dev/sda --uefi --machine q35 & one ide-tcg ide /dev/sda --tcg --cpu qemu64 & wait
} > "$T/result"
cat "$T/result"
good=$(grep -c ' passed, 0 failed .*clean$' "$T/result"); echo "disks: $good of 8 configurations pass"; [ "$good" = 8 ]
