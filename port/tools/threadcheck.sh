#!/bin/sh
# The game under valgrind's helgrind, which watches what the threads share
# (docs/port/threads.md): the --exe of sync_smoke.py, esc_versus.py and the
# other plays without graphics. Build first with
#   python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --valgrind
# Leaves hg.PID.txt in the current directory (threadcheck_report.py).
# HELGRIND_OPTIONS: more options, for example --history-level=approx (faster, the
# other side of a race is then only roughly right).
root=$(cd "$(dirname "$0")/../.." && pwd)
exec valgrind --tool=helgrind --aspace-minaddr=0x08048000 --max-stackframe=4000000 --num-callers=16 \
  --error-limit=no --log-file=hg.%p.txt $HELGRIND_OPTIONS \
  "${MKGP2PC_THREADCHECK_EXE:-$root/build/pc-census-vg/mkgp2-nogfx}" "$@"
