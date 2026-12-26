#!/bin/bash
# Pictures of app windows, made on the build machine without a desktop, up to four at the same time:
#   shot.sh NAME WxH "SCRIPT" APP [ARGS…] [-- NAME2 WxH "SCRIPT" APP …]       → $OUT/NAME.png
# environment: OUT (folder for pictures), CONF (settings lines), SCALE, DEMO (home folder), BIN, LIMIT (seconds)
R=$(cd "$(dirname "$0")/../.." && pwd); OUT=${OUT:-$R/build/dev/shots}; mkdir -p "$OUT"; DEMO=${DEMO:-$R/build/dev/home}; mkdir -p "$DEMO/.config/aura" "$DEMO/Downloads"
[ -n "${CONF+x}" ] && printf '%b' "$CONF" > "$DEMO/.config/aura/settings.conf"
one() { local o=$OUT/$1.png z=$2 s=$3; shift 3; rm -f "$o"
    (cd "$DEMO" && HOME=$DEMO AURA_SHARE=$R/build/share AURA_HEADLESS=$o AURA_SIZE=$z@${SCALE:-1} AURA_SCRIPT="$(printf '%b' "$s")" USER=demo SHELL=/bin/sh SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt \
        ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1 timeout "${LIMIT:-30}" "${BIN:-$R/build/host/vapps}" "$@"); r=$?; [ $r = 0 ] || echo "exit $r: $*"; }
while [ $# -gt 0 ]; do a=(); while [ $# -gt 0 ] && [ "$1" != -- ]; do a+=("$1"); shift; done; [ $# -gt 0 ] && shift
    while [ "$(jobs -rp | wc -l)" -ge 4 ]; do wait -n; done; one "${a[@]}" & done; wait
