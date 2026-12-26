#!/bin/bash
# Runs a program of the language pack (real Alpine binaries) on the build machine, in bubblewrap: full.sh DIR COMMAND [ARGS…]   (DIR becomes /work, writable)
R=$(cd "$(dirname "$0")/../.." && pwd); L=$R/build/langs-root; W=$(cd "$1" && pwd); shift
exec bwrap --unshare-all --die-with-parent --ro-bind "$L/usr" /usr --ro-bind "$L/lib" /lib --ro-bind "$L/etc" /etc --symlink usr/bin /bin --tmpfs /tmp --proc /proc --dev /dev --bind "$W" /work --chdir /work \
    --setenv HOME /tmp --setenv LANG C.UTF-8 --setenv LC_ALL C.UTF-8 --setenv PATH /usr/lib/jvm/default/bin:/usr/bin "$@"
