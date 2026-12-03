#!/bin/bash
# Builds mkgp2-gfx.exe (32-bit Windows, with rendering and sound) from the
# repository root, inside the container of port/docker/Dockerfile or on a
# Linux machine with the same packages. The steps are in
# port/tools/build_win32.py, which a Windows PC runs too
# (port/windows/build.ps1); this file only starts it.
#
#   port/docker/build-win32.sh [output directory]
#
# The executable and the DLLs it needs end up in the output directory
# (default build/pc-gfx-win/dist).
set -euo pipefail
exec python3 "$(dirname "$0")/../tools/build_win32.py" "$@"
