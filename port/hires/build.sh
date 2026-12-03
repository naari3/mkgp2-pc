#!/bin/bash
# Builds mkgp2-hires.exe (the maker of the high-resolution texture folder,
# 32-bit Windows, docs/port/hires_textures.md) with the i686 MinGW-w64
# compiler. One source file and two public domain headers; no game code and
# no library of the port.
#
#   port/hires/build.sh [output directory]     (default build/hires-tool)
#
# For Linux: g++ -std=c++17 -O2 -pthread -o mkgp2-hires port/hires/mkgp2_hires.cpp
# (The commands are in port/tools/build_win32.py, shared with the build on
# a Windows PC: port\windows\build.ps1 -Only hires.)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/../../build/hires-tool}
exec python3 "$HERE/../tools/build_win32.py" --only hires "$OUT"
