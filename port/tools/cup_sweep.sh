#!/bin/bash
# Load every cup's courses in the attract demo and report the runs that
# crash (docs/port/census.md sections 33 and 47).
#   MKGP2_ISO=/path/to.iso port/tools/cup_sweep.sh [seconds per run] [jobs] [executable] [cups]
# The executable is the no-graphics build by default; with the rendering
# one (build/pc-gfx/cmake/mkgp2-gfx) each run gets its own Xvfb display.
# Each run forces one cup / round length / course / direction with
# force_cup.gdb and ends when the demo has loaded it once and come round
# again, or after the given time (default 240 s).
# The list is what the game can ask for: the rounds of the eight cups
# (g_cupCourseEntries in src/game/clFlow.cpp, rows in the order of
# CupCourse_GetRoundEntry) and the course menu of versus and time attack
# (g_courseSelectEntries).
# Logs: build/cup_sweep/<cup>_<long>_<variant>_r<reverse>.log
cd "$(dirname "$0")/../.." || exit 1
secs=${1:-240}; jobs=${2:-4}; exe=${3:-build/pc-census/mkgp2-nogfx}
export CUPS=${4:-1 2 3 4 5 6 7 8}
out=build/cup_sweep
rm -rf "$out"; mkdir -p "$out"
line=$(grep -n 'g_courseVariantIdx = 0;' src/game/clCSSceneAttract.cpp | head -1 | cut -d: -f1)
[ -n "$line" ] || { echo "the demo's course statements were not found in clCSSceneAttract.cpp"; exit 2; }
run="gdb"
case "$exe" in *gfx*) run="xvfb-run -a gdb"; export SDL_AUDIODRIVER=dummy MKGP2PC_FAST=1 LP_NUM_THREADS=1;; esac
python3 - <<'PY' |
import os, re
cups = [int(c) for c in os.environ["CUPS"].split()]
src = open("src/game/clFlow.cpp").read()
# the tables name cups by enum (include/game/GameIds.h)
names = {n: int(v, 0) for n, v in re.findall(r"\b([A-Za-z_]\w*) = (-?\w+),", open("include/game/GameIds.h").read())}
def table(name):
    body = src[src.index(name):]
    body = body[body.index("{"):body.index("};")]
    return [[names[v] if v in names else int(v, 0) for v in re.findall(r"-?\w+", row)[:3]]
            for row in re.findall(r"\{([^{}]*)\}", body)]
rounds = table("CupCourseEntry g_cupCourseEntries")
seen = []
for row, cup in enumerate([7, 1, 8, 2, 3, 4, 5, 6]):
    for long_, variant, rev in rounds[row * 8:row * 8 + 8]:
        seen.append((cup, long_, variant, rev))
for entry in table("CourseSelectEntry g_courseSelectEntries"):
    seen.append((entry[0], entry[1], entry[2], 0))
for combo in sorted(set(seen)):
    if combo[0] in cups:
        print(*combo)
PY
xargs -P "$jobs" -L 1 bash -c '
  MKGP2PC_NOLIMIT=1 MKGP2PC_CARD=0 MKGP2PC_LINK=0 timeout '"$secs"' '"$run"' -q -batch \
    -ex "set \$cup=$0" -ex "set \$long=$1" -ex "set \$variant=$2" -ex "set \$rev=$3" \
    -ex "set \$line='"$((line + 1))"'" -ex "set \$maxloads=1" \
    -x port/tools/force_cup.gdb '"$exe"' > '"$out"'/$0_$1_$2_r$3.log 2>&1'
bad=0
for f in "$out"/*.log; do
  if grep -q "received signal" "$f"; then
    bad=1
    echo "CRASH $(basename "$f" .log): $(grep -m4 '^#[0-3] ' "$f" | cut -c1-120 | tr '\n' ' ')"
  elif ! grep -q "force_cup: cup" "$f"; then
    bad=1
    echo "NOT LOADED $(basename "$f" .log): the demo was not reached"
  elif grep -q "loads done" "$f"; then
    echo "ok    $(basename "$f" .log): loaded, demo played to its end"
  else
    echo "ok    $(basename "$f" .log): loaded, still running at the time limit"
  fi
done
exit $bad
