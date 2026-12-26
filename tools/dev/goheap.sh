#!/bin/bash
# A Go program (goheap.go) that checks its whole heap all the time while the collector runs: finds faults of memory and threads within a minute.
# goheap.sh NAME long|short [SECONDS [VM OPTIONS [KERNEL]]]      output: build/dev/goheap/NAME.out; needs build/langs-root (make langs)
# environment: MEM, JOBS (programs at a time), MS (length of a short run), ARGS (threads, trees, depth, GOGC), GODEBUG
# The hardest one: MEM=3072 JOBS=3 MS=1200 ARGS="4 1500 6 100" goheap.sh NAME short 45
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; O=build/dev/goheap; n=$1 s=${3:-50}; mkdir -p $O/w; L=build/langs-root
if [ tools/dev/goheap.go -nt $O/w/goheap ]; then
    bwrap --unshare-all --die-with-parent --ro-bind $L/usr /usr --ro-bind $L/etc /etc --ro-bind $L/lib /lib --symlink usr/bin /bin --bind $O/w /w \
        --ro-bind tools/dev/goheap.go /goheap.go --tmpfs /tmp --dev /dev --proc /proc --clearenv --setenv PATH /usr/bin --setenv HOME /tmp \
        --setenv CGO_ENABLED 0 /usr/lib/go/bin/go build -o /w/goheap /goheap.go || exit 1
fi
{ echo "export GODEBUG=$GODEBUG; cp /system/test/goheap /tmp/gh; chmod +x /tmp/gh; now() { cut -d. -f1 /proc/uptime; }; end=\$((\$(now) + $s))"
  if [ "$2" = long ]; then echo "for j in \$(seq ${JOBS:-1}); do /tmp/gh ${s}000 ${ARGS:-8 64 6 50} & done; wait"
  else echo "job() { n=0; bad=0; while [ \$(now) -lt \$end ]; do n=\$((n+1)); /tmp/gh ${MS:-150} ${ARGS:-8 64 6 50} > /tmp/o\$1 2>&1 || { bad=\$((bad+1)); echo \"BAD \$(grep -m1 'WRONG\|fatal\|panic' /tmp/o\$1)\"; }; done; echo \"JOB \$1: \$n runs, \$bad bad\"; }; for j in \$(seq ${JOBS:-4}); do job \$j & done; wait"; fi; } > "$O/$n.sh"
timeout $((s + 60)) python3 tools/guest.py --mem "${MEM:-1536}" --time $((s + 45)) --kernel "${5:-build/vectra.elf}" --vm "${4:---smp 4}" "$O/$n.sh" $O/w/goheap > "$O/$n.out" 2>&1
echo "$n: $(grep -a 'goheap:\|JOB\|BAD\|WRONG\|fatal' "$O/$n.out" | tr -d '\r' | cut -c1-130 | head -12 | tr '\n' ';')"
