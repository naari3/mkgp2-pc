#!/bin/bash
# Start a solo Grand Prix through the menus once per cup and round, and
# report the runs that crash while the course loads or in the first seconds
# of the race (docs/port/census.md section 47).
#   MKGP2_ISO=/path/to.iso port/tools/round_sweep.sh [jobs] [executable] [cups] [rounds]
# The inputs are a coin and the item button every 43 frames, which takes the
# default choice on every selection screen; force_round.gdb then replaces
# the cup and the round where the game looks the round up. 8 cups x 8 rounds
# (4 forward, 4 reverse), each run to retrace 5200: the race starts around
# 3600, and the accelerator is held from 3700.
# Executable: build/pc-gfx/cmake/mkgp2-gfx by default, each run in its own
# Xvfb display. It has to be a graphics build: only port/gfx/video_aurora.c
# reads MKGP2PC_FRAMES, so a no-graphics one never ends and fills the disk
# with its log.
# Logs: build/round_sweep/cup<cup>_round<round>.log
cd "$(dirname "$0")/../.." || exit 1
jobs=${1:-3}; exe=${2:-build/pc-gfx/cmake/mkgp2-gfx}; cups=${3:-1 2 3 4 5 6 7 8}; rounds=${4:-0 1 2 3 4 5 6 7}
out=$PWD/build/round_sweep
rm -rf "$out"; mkdir -p "$out"
line=$(grep -n 'CupCourseEntry \*p = CupCourse_GetRoundEntry(round);' src/game/clFlowRound.cpp | head -1 | cut -d: -f1)
[ -n "$line" ] || { echo "the round lookup was not found in clFlowRound.cpp"; exit 2; }
{
  echo "1941 coin"
  for ((f = 1985; f < 3600; f += 43)); do echo "$f sw=00,00,20"; echo "$((f + 4)) sw=00,00,00"; done
  echo "3700 an1=ffff"
} > "$out/input.txt"
run="gdb"
case "$exe" in
  *nogfx*) echo "needs a graphics build: $exe ignores MKGP2PC_FRAMES"; exit 2;;
  *gfx*) run="xvfb-run -a gdb"; export SDL_AUDIODRIVER=dummy MKGP2PC_FAST=1 LP_NUM_THREADS=1;;
esac
export MKGP2PC_SCRIPT_FILE=$out/input.txt MKGP2PC_FRAMES=5200 MKGP2PC_CARD=0 MKGP2PC_LINK=0
for cup in $cups; do for round in $rounds; do echo "$cup $round"; done; done | xargs -P "$jobs" -L 1 bash -c '
  dir='"$out"'/run_$0_$1; mkdir -p $dir; cd $dir
  timeout 600 '"$run"' -q -batch -ex "set \$cup=$0" -ex "set \$round=$1" -ex "set \$line='"$line"'" \
    -x '"$PWD"'/port/tools/force_round.gdb '"$PWD/$exe"' > '"$out"'/cup$0_round$1.log 2>&1'
bad=0
for f in "$out"/cup*.log; do
  if grep -q "received signal" "$f"; then
    bad=1
    echo "CRASH $(basename "$f" .log): $(grep -m4 '^#[0-3] ' "$f" | cut -c1-120 | tr '\n' ' ')"
  elif ! grep -q "force_round: cup" "$f"; then
    bad=1
    echo "NOT LOADED $(basename "$f" .log): the round selection was not reached"
  elif grep -q "exited normally" "$f"; then
    echo "ok    $(basename "$f" .log)"
  else
    bad=1
    echo "STUCK $(basename "$f" .log): not at retrace 5200 after 600 s"
  fi
done
exit $bad
