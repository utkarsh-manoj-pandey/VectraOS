#!/bin/bash
# Repeats a test until it fails, to catch what happens only sometimes: again.sh TIMES NAME COMMAND…      logs: build/dev/again/NAME-N/ (KEEP) and NAME-N.out
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; n=$1 name=$2; shift 2; O=$R/build/dev/again; mkdir -p "$O"
for i in $(seq "$n"); do mkdir -p "$O/$name-$i"; if ! KEEP=$O/$name-$i "$@" > "$O/$name-$i.out" 2>&1; then echo "$name: run $i failed, see build/dev/again/$name-$i"; exit 1; fi; done
echo "$name: $n runs, all fine"
