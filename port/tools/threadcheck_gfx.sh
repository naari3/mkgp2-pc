#!/bin/sh
# The executable with graphics and sound under valgrind's helgrind, without
# drawing (MKGP2PC_BACKEND=null: all of Aurora's threads work, the driver
# has nothing to do; drawing by the processor is far too slow here). The
# --exe of sync_smoke.py; see docs/port/threads.md.
#
#   port/docker/build-linux32.sh
#   port/tools/threadcheck_gfx.sh build
#
# `build` makes build/pc-gfx-vg from the same link inputs, with
# -mlong-double-64: valgrind computes with 64-bit doubles where the
# processor has 80 bits, so a union that is copied as a `long double` (fmt's
# arguments) loses its bits, and the ordinary executable stops at its first
# line of log.
root=$(cd "$(dirname "$0")/../.." && pwd)
tree=$root/build/pc-gfx-vg/cmake
if [ "$1" = build ]; then
  cd "$root" || exit 1
  export PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig
  main=$root/build/pc-gfx/cmake
  deps=
  for d in dawn_prebuilt fmt imgui sdl tracy xxhash; do   # what the first build fetched
    up=FETCHCONTENT_SOURCE_DIR_$(echo $d | tr a-z A-Z)
    from=$(sed -n "s/^$up:[^=]*=//p" "$main/CMakeCache.txt")
    deps="$deps -D$up=${from:-$main/_deps/$d-src}"
  done
  # shellcheck disable=SC2086
  cmake -S port/gfx -B "$tree" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ "-DCMAKE_C_FLAGS=-m32 -msse2" \
    "-DCMAKE_CXX_FLAGS=-m32 -msse2 -Wno-c++11-narrowing -mlong-double-64" \
    -DCMAKE_SYSTEM_PROCESSOR=i686 -DCMAKE_LIBRARY_ARCHITECTURE=i386-linux-gnu \
    -DAURORA_ENABLE_DVD=OFF -DAURORA_ENABLE_CARD=OFF -DAURORA_ENABLE_THP=OFF \
    -DAURORA_ENABLE_TESTS=OFF -DAURORA_CACHE_USE_ZSTD=OFF -DAURORA_SDL3_PROVIDER=vendor \
    -DAURORA_DAWN_PROVIDER=package "-DAURORA_DAWN_PACKAGE_URL=$(sed -n 's/^AURORA_DAWN_PACKAGE_URL:[^=]*=//p' "$main/CMakeCache.txt")" \
    $deps && cmake --build "$tree" --target mkgp2-gfx
  exit
fi
export MKGP2PC_BACKEND=null MKGP2PC_ALLOW_CPU=1 MKGP2PC_STALL_MS="${MKGP2PC_STALL_MS:-0}" SDL_AUDIO_DRIVER=dummy
export HOME="$PWD" XDG_DATA_HOME="$PWD"   # its own pipeline cache
MKGP2PC_THREADCHECK_EXE=$tree/mkgp2-gfx exec "$root/port/tools/threadcheck.sh" "$@"
