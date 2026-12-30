#!/bin/sh
# The build of `link_census.py ... --link --valgrind` under Memcheck, to pass
# as --exe to sync_smoke.py, extra_plays.py or sanitize_play.py. Reports go to
# memcheck.PID.txt in the working directory (memcheck_report.py groups them).
# MEMCHECK_ORIGINS=yes also names the variable a value came from, twice as slow.
# docs/port/sanitize.md, "Uninitialised reads".
root=$(cd "$(dirname "$0")/../.." && pwd)
# --aspace-minaddr: keeps valgrind's own mappings away from 0x80000000, where
# the game's memory has to be
exec valgrind --aspace-minaddr=0x08048000 --max-stackframe=4000000 --num-callers=14 \
    --track-origins="${MEMCHECK_ORIGINS:-no}" --error-limit=no --log-file=memcheck.%p.txt \
    "$root/build/pc-census-vg/mkgp2-nogfx" "$@"
