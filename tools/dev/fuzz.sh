#!/bin/bash
# The page fuzzer with several seeds at the same time: fuzz.sh FROM SECONDS [JOBS]; shows how many runs were clean and the different faults with their stacks.
# Pages to damage are taken from build/dev/pages/*.html, when there are any.
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; L=build/dev/log; mkdir -p $L build/dev/home; make -s -j6 build/host/web || exit 1; J=${3:-6}
export AURA_SHARE=$R/build/share HOME=$R/build/dev/home ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1; shopt -s nullglob
for i in $(seq "$J"); do (nice -n 10 timeout $(($2 + 30)) build/host/web $(($1 + i * 1000000)) 1000000 "$2" build/dev/pages/*.html > $L/fuzz$i.log 2>&1) & done; wait
echo "$(grep -la 'are fine' $L/fuzz*.log | wc -l) of $J clean, $(grep -aoh '[0-9]* pages from' $L/fuzz*.log | awk '{s += $1} END {print s}') pages"
for i in $(seq "$J"); do f=$L/fuzz$i.log; grep -aq "are fine" "$f" && continue; echo "-- $(grep -aE 'this was seed|takes too|runtime error|ERROR' "$f" | cut -c1-200 | tr '\n' ' ')"; grep -aE '^    #[0-9]+ ' "$f" | grep -vE 'libasan|ubsan' | head -7 | sed 's/0x[0-9a-f]* in//' | cut -c1-120; done
