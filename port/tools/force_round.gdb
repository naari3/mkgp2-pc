# Make a Grand Prix started through the menus load another cup and round
# than the ones chosen, to reach every course without winning the rounds
# before it (docs/port/census.md section 47).
#
#   MKGP2_ISO=... MKGP2PC_SCRIPT_FILE=<inputs that start a solo Grand Prix> \
#     gdb -q -batch -ex 'set $cup=5' -ex 'set $round=0' \
#       -x port/tools/force_round.gdb build/pc-gfx/cmake/mkgp2-gfx
#
# $cup: g_cupId, 1 to 8 (1 Mario, 5 Bowser, 7 Yoshi). $round: 0 to 3 are
# the four rounds, 4 to 7 the reverse ("ura") ones. Unlike force_cup.gdb
# this goes through the game's own table of rounds (CupCourse_GetRoundEntry)
# and the real race, not the attract demo. The breakpoint is the statement
# in clFlowRound.cpp that looks the round up, just before SetCourseParams;
# round_sweep.sh finds its line and passes it as $line (the number below is
# the one of 2026-12-30).
set debuginfod enabled off
set pagination off
set confirm off
handle all nostop noprint pass
handle SIGSEGV SIGBUS SIGILL SIGFPE SIGABRT stop print nopass
if $_isvoid($line)
  set $line = 623
end
eval "break src/game/clFlowRound.cpp:%d", $line
commands
  silent
  set {int}&g_cupId = $cup
  set var round = $round
  printf "force_round: cup %d round %d\n", $cup, $round
  continue
end
run
bt 16
