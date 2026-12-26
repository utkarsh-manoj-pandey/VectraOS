#!/bin/bash
# The desktop itself in memory on the build machine, no QEMU: desk.sh "SCRIPT" [WxH] ["SETTINGS LINES"]     pictures (shot FILE.png) go to $OUT
R=$(cd "$(dirname "$0")/../.." && pwd); OUT=${OUT:-$R/build/dev/shots}; mkdir -p "$OUT"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/apps"; for a in $("$R/build/host/vapps" --list); do ln -sf "$R/build/host/vapps" "$T/apps/$a"; done; printf '%b' "$3" > "$T/conf"; DEMO=${DEMO:-$R/build/dev/home}; mkdir -p "$DEMO"
cd "$OUT" && AURA_SHARE=$R/build/share AURA_SCREEN=${2:-1280x800} AURA_SOCKET=$T/sock AURA_CONF=$T/conf HOME=$DEMO USER=demo SHELL=/bin/sh AURA_APPS=$T/apps AURA_SCRIPT="$1; quit" ASAN_OPTIONS=detect_leaks=0 \
    timeout "${LIMIT:-40}" "$R/build/host/aura"; r=$?; [ $r = 0 ] || echo "exit $r"
