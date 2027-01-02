#!/bin/bash
# Builds mkgp2-gfx (32-bit Linux, with rendering and sound) from the
# repository root on a 64-bit Ubuntu 24.04 machine. Steps and settings are
# those of docs/port/build.md ("The game code with rendering", "Sound");
# this file only strings them together, like build-win32.sh does for
# Windows.
#
#   port/docker/build-linux32.sh
#
# Packages (i386 architecture enabled with `dpkg --add-architecture i386`):
#   clang clang-tools lld llvm cmake ninja-build pkg-config gcc-multilib
#   g++-multilib lib32z1-dev, and the :i386 packages libx11-dev libxext-dev
#   libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev
#   libxtst-dev libxkbcommon-dev libgl1-mesa-dev libegl1-mesa-dev
#   libgl1-mesa-dri libudev-dev libwayland-dev libabsl-dev libfreetype-dev
#   libsqlite3-dev libpng-dev zlib1g-dev libasound2-dev libvulkan-dev
#   mesa-vulkan-drivers; xvfb to run without a display.
#
# The executable is build/pc-gfx/cmake/mkgp2-gfx.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
DIRS="game sound ui util resource triforce sysdolphin"
# MKGP2PC_DAWN_URL: another place for the same archive (a file:// URL where
# release downloads are refused), as in port/tools/build_win32.py.
DAWN_URL=${MKGP2PC_DAWN_URL:-https://github.com/naari3/mkgp2-pc/releases/download/dawn32-1155e0ed531126f33a1279afa029349651ca1c93/dawn-linux-i686.tar.gz}

step() { printf '\n== %s\n' "$*"; }

# configure <tree> <cmake arguments>: left out when the tree was last
# configured with the same arguments (the build step runs CMake again by
# itself when one of the project's CMake files changed).
configure() {
  local tree=$1 sum; shift
  sum=$(printf '%s\n' "$(command -v cmake)" "$@" | sha256sum)
  if [ -f "$tree/build.ninja" ] && [ "$(cat "$tree/mkgp2pc-configured.txt" 2>/dev/null)" = "$sum" ] && [ -z "${MKGP2PC_CONFIGURE:-}" ]; then
    echo "$tree: configured with these settings already (MKGP2PC_CONFIGURE=1 runs CMake anyway)"
    return
  fi
  rm -f "$tree/mkgp2pc-configured.txt"
  cmake -B "$tree" "$@"
  echo "$sum" > "$tree/mkgp2pc-configured.txt"
}

export PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig

AURORA_ARGS=(
  -G Ninja
  -DCMAKE_BUILD_TYPE=RelWithDebInfo
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
  "-DCMAKE_C_FLAGS=-m32 -msse2"
  "-DCMAKE_CXX_FLAGS=-m32 -msse2 -Wno-c++11-narrowing"
  -DCMAKE_SYSTEM_PROCESSOR=i686 -DCMAKE_LIBRARY_ARCHITECTURE=i386-linux-gnu
  -DAURORA_ENABLE_DVD=OFF -DAURORA_ENABLE_CARD=OFF -DAURORA_ENABLE_THP=OFF
  -DAURORA_ENABLE_TESTS=OFF -DAURORA_CACHE_USE_ZSTD=OFF
  -DAURORA_SDL3_PROVIDER=vendor
  -DAURORA_DAWN_PROVIDER=package "-DAURORA_DAWN_PACKAGE_URL=$DAWN_URL"
)
# Where release archives cannot be downloaded (git clones still can):
# MKGP2PC_DEPS=<dir> with clones fmt, imgui, sdl, tracy, xxhash at the tags
# listed in docs/port/build.md; nlohmann-json3-dev from the system.
if [ -n "${MKGP2PC_DEPS:-}" ]; then
  AURORA_ARGS+=(
    "-DFETCHCONTENT_SOURCE_DIR_FMT=$MKGP2PC_DEPS/fmt"
    "-DFETCHCONTENT_SOURCE_DIR_IMGUI=$MKGP2PC_DEPS/imgui"
    "-DFETCHCONTENT_SOURCE_DIR_SDL=$MKGP2PC_DEPS/sdl"
    "-DFETCHCONTENT_SOURCE_DIR_TRACY=$MKGP2PC_DEPS/tracy"
    "-DFETCHCONTENT_SOURCE_DIR_XXHASH=$MKGP2PC_DEPS/xxhash"
  )
fi

# One CMake tree (port/gfx, with Aurora as a subdirectory) is built in two
# goes: Aurora's libraries first, because link_census.py reads their symbol
# lists, and the executable once the link inputs exist.
step "Aurora"
configure build/pc-gfx/cmake -S port/gfx "${AURORA_ARGS[@]}"
cmake --build build/pc-gfx/cmake --target aurora_core aurora_gx aurora_vi

step "MusyX"
configure build/musyx32 -S port/extern/musyx -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang "-DCMAKE_C_FLAGS=-m32 -malign-double -D_Bool='unsigned long'" \
  -DMUSYX_ENABLE_SDL=OFF -DMUSYX_VERSION_PATCH=2
cmake --build build/musyx32

step "Game objects"
# shellcheck disable=SC2086
python3 port/tools/link_census.py $DIRS --gfx --link

step "mkgp2-gfx"
cmake --build build/pc-gfx/cmake --target mkgp2-gfx
# the shader list: the shipped one, merged into one already there (which a
# build used to keep as it was, older than the shipped list)
SEED=build/pc-gfx/cmake/initial_pipeline_cache.db
if [ -f "$SEED" ]; then
  python3 -I port/tools/pipeline_list.py -o "$SEED.new" "$SEED" port/gfx/package/initial_pipeline_cache.db >/dev/null \
    && mv -f "$SEED.new" "$SEED"
else
  cp port/gfx/package/initial_pipeline_cache.db "$SEED"
fi
ls -l build/pc-gfx/cmake/mkgp2-gfx
