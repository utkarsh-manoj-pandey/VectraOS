#!/bin/bash
# The same Go stress test in the same kind of machine, but with the Linux kernel of this computer: tells faults of
# VectraOS from faults of Go or QEMU.
# linuxvm.sh NAME [SECONDS [KERNEL OPTIONS [WORK SCRIPT]]]      build/dev/linuxvm/NAME.out; environment: MEM, SMP
R=$(cd "$(dirname "$0")/../.." && pwd)
cd "$R" || exit 1
D=build/dev/linuxvm n=$1 s=${2:-300}
mkdir -p "$D/$n.add"
{ echo "export CGO_ENABLED=0"; [ -z "$GODEBUG" ] || echo "export GODEBUG=$GODEBUG"; sed "s/ + [0-9]* ))/ + $s ))/" "${4:-tools/dev/gostress.guest}" ; } > "$D/$n.add/work.sh"
cp -f "$D/init" "$D/loup" "$D/$n.add/"
[ -s "$D/base.cpio" ] || (cd "$D/root" && find . | cpio -o -H newc --owner 0:0 --quiet > ../base.cpio)
(cd "$D/$n.add" && find . | cpio -o -H newc --owner 0:0 --quiet) > "$D/$n.cpio"
cat "$D/base.cpio" "$D/$n.cpio" > "$D/$n.initrd"
T=.toolchain/root
timeout $((s + 120)) python3 -c "import sys,subprocess; sys.path.insert(0,'tools'); import host; sys.exit(subprocess.call(host.qemu()+sys.argv[1:], env=host.env()))" -enable-kvm -cpu host \
    -smp "${SMP:-4}" -m "${MEM:-4096}" -nographic -no-reboot -net none -kernel /boot/vmlinuz-6.18-x86_64 -initrd "$D/$n.initrd" \
    -append "console=ttyS0 quiet panic=-1 $3" < /dev/null > "$D/$n.out" 2>&1
echo "$n: $(grep -a 'rounds:\|FAILED\|fatal error\|^panic\|SIG\|DONE\|BAD' "$D/$n.out" | head -9 | tr '\n' ' ' | cut -c1-400)"
