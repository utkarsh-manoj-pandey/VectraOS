#!/bin/bash
# Micro languages while they are being written: builds the host version and runs a program with it. mj.sh LANGUAGE FILE [ARGUMENT…]
cd "$(dirname "$0")/../.." || exit 1
make -s -k -j6 build/host/micro 2>&1 | grep -E "error|warning|undefined" | sort -u | cut -c1-230
export ASAN_OPTIONS=detect_stack_use_after_return=0:detect_leaks=0
exec timeout "${LIMIT:-20}" build/host/micro "$@"
