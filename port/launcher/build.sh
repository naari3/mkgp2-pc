#!/bin/bash
# Builds mkgp2-launcher.exe (the settings program, 32-bit Windows) with the
# i686 MinGW-w64 compiler. No game code and no library of the port goes into
# it, so it builds on its own in a few seconds.
#
#   port/launcher/build.sh [output directory]     (default build/launcher)
# (The commands are in port/tools/build_win32.py, shared with the build on
# a Windows PC: port\windows\build.ps1 -Only launcher.)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/../../build/launcher}
exec python3 "$HERE/../tools/build_win32.py" --only launcher "$OUT"
