#!/bin/bash
# Four threads of the game die at the same moment, while the stall watch
# writes its reports: the crash folder has to be complete all the same
# (docs/port/threads.md). Linux.
#
#   port/tests/diag/crash_together.sh <mkgp2-gfx> <iso> [rounds]
set -u
here=$(cd "$(dirname "$0")" && pwd)
exe=$(realpath "$1"); iso=$(realpath "$2"); rounds=${3:-4}
if [ -z "${DISPLAY:-}" ]; then exec xvfb-run -a "${BASH_SOURCE[0]}" "$@"; fi
work=$(mktemp -d)
gcc -m32 -shared -fPIC -O1 -o "$work/die.so" "$here/crash_together.c" -lpthread || exit 1
failed=0
for i in $(seq "$rounds"); do
  d=$work/$i; mkdir -p "$d/home"; cd "$d" || exit 1
  env HOME="$d/home" XDG_DATA_HOME="$d/home" LD_PRELOAD="$work/die.so" CRASH_TOGETHER="$(basename "$exe")" \
    MKGP2PC_BACKEND=null MKGP2PC_ALLOW_CPU=1 MKGP2PC_FAST=1 MKGP2PC_STALL_MS=20 SDL_AUDIO_DRIVER=dummy \
    MKGP2_ISO="$iso" timeout 90 "$exe" > log.txt 2>&1 &
  sleep $((2 + i)); touch die_now; wait $! 2>/dev/null
  if [ "$(grep -c '^crash: .* complete' log.txt)" = 1 ] && [ -s dumps/crash_*/stacks.txt ] && [ -s dumps/crash_*/mem1.bin.gz ]; then
    echo "round $i: complete"
  else
    echo "round $i: FAIL, see $d"; failed=1
  fi
done
[ $failed = 0 ] && rm -r "$work"
exit $failed
