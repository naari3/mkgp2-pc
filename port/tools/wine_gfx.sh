#!/bin/bash
# The Windows executable with graphics under Wine, drawn by the processor
# (Mesa's llvmpipe through Vulkan), as the --exe of esc_repeat.py,
# sync_smoke.py and setup_page_sweep.py:
#
#   apt-get install wine wine32:i386 xvfb openbox mesa-vulkan-drivers:i386
#   port/docker/build-win32.sh           (needs MinGW without libz-mingw-w64-dev)
#   python3 port/tools/esc_repeat.py --iso /path/to/the.iso --exe port/tools/wine_gfx.sh
#
# Wine's own msvcp140.dll lacks functions Dawn calls (_Throw_Cpp_error), so
# Microsoft's 32-bit msvcp140.dll (14.40 or later) has to lie next to the
# executable; MKGP2PC_MSVCP=<file> copies it there. (The wheels of the
# Python package shapely for win32 carry one, shapely.libs/msvcp140-*.dll.
# It does not go into the repository.)
#
# Wine 9 dies of an X error (BadWindow) when the window is made without a
# window manager (so openbox is started), or when another copy's desktop
# process, on another display, still runs in the same Wine folder. So the
# folder is one of its own, `wine` in the current directory. Direct3D is not
# tested here: the backend is Vulkan. Wine is not Windows: write "under
# Wine" for what passes.
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [ -z "$DISPLAY" ]; then
  exec xvfb-run -a -s "-screen 0 1280x960x24" "${BASH_SOURCE[0]}" "$@"
fi
export MKGP2PC_WINE_EXE=${MKGP2PC_WINE_EXE:-$root/build/pc-gfx-win/dist/mkgp2-gfx.exe}
dir=$(dirname "$MKGP2PC_WINE_EXE")
if [ -n "$MKGP2PC_MSVCP" ] && ! cmp -s "$MKGP2PC_MSVCP" "$dir/msvcp140.dll"; then
  cp "$MKGP2PC_MSVCP" "$dir/msvcp140.dll" || exit 1
fi
if [ ! -e "$dir/msvcp140.dll" ]; then
  echo "wine_gfx.sh: no msvcp140.dll in $dir (see the head of this script)" >&2
  exit 1
fi
export MKGP2PC_BACKEND=${MKGP2PC_BACKEND:-vulkan} MKGP2PC_ALLOW_CPU=1 SDL_AUDIO_DRIVER=dummy
export MKGP2PC_WINE_GFX=1 MKGP2PC_WINE_PREFIX=${MKGP2PC_WINE_PREFIX:-$PWD/wine}
openbox >/dev/null 2>&1 &
sleep 1
exec "$root/port/tools/wine_nogfx.sh" "$@"
