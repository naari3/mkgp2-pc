#!/bin/bash
# The Windows executable without graphics under Wine, as the --exe of
# sync_smoke.py, extra_plays.py, sanitize_play.py, versus_repeat.py and
# ghost_check.py:
#
#   apt-get install wine wine32:i386 g++-mingw-w64-i686-posix libz-mingw-w64-dev
#   python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --os windows --link
#   python3 port/tools/sync_smoke.py --iso /path/to/the.iso --exe port/tools/wine_nogfx.sh solo
#
# Wine 9 dies at its start ("free(): invalid pointer") with a large
# environment, so it only gets what it needs. MKGP2PC_WINE_EXE names another
# executable, MKGP2PC_WINE_PREFIX another Wine folder (build/wine; made on
# the first start, which must not be two at once). A crash's backtrace
# goes to the log. Wine is not Windows: write "under Wine" for what passes.
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
exe=${MKGP2PC_WINE_EXE:-$root/build/pc-census-win/mkgp2-nogfx.exe}
prefix=${MKGP2PC_WINE_PREFIX:-$root/build/wine}
pass=(PATH=/usr/local/bin:/usr/bin:/bin "HOME=${HOME:-/tmp}" "WINEPREFIX=$prefix" WINEARCH=win32 LC_ALL=C.UTF-8 WINEDEBUG=fixme-all WINEDLLOVERRIDES=mscoree,mshtml=)
if [ -n "$MKGP2PC_WINE_GFX" ]; then # wine_gfx.sh
  pass+=("DISPLAY=$DISPLAY" "XAUTHORITY=$XAUTHORITY" "LP_NUM_THREADS=${LP_NUM_THREADS:-2}"
         "WINEDLLOVERRIDES=mscoree,mshtml=;msvcp140=n,b")
fi
# Once the Windows build with graphics is there, link_census.py links this
# one with its zlib, a DLL (libzlib1.dll) that does not lie next to it
zdir=$root/build/pc-gfx-win/cmake/_deps/zlib-build
if [ -e "$zdir/libzlib1.dll" ] && [ ! -e "$(dirname "$exe")/libzlib1.dll" ]; then
  pass+=("WINEPATH=Z:${zdir//\//\\}")
fi
while IFS= read -r -d '' v; do
  case $v in MKGP2*|SDL_*|PULSE_*) pass+=("$v");; esac
done < <(env -0)
wine=/usr/lib/wine/wine
[ -x "$wine" ] || wine=wine
if [ ! -e "$prefix/system.reg" ]; then
  env -i "${pass[@]}" "$wine" wineboot -i >/dev/null 2>&1
  env -i "${pass[@]}" wineserver -w >/dev/null 2>&1   # until its desktop has ended again
fi
[ $# = 0 ] && set -- "$exe"
exec env -i "${pass[@]}" "$wine" "$@"
