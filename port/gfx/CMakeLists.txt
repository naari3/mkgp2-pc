# mkgp2-gfx: the game with Aurora as its GX and VI (32-bit Linux, and 32-bit
# Windows cross-built with MinGW-w64).
#
# The game's objects do not come from CMake. port/tools/link_census.py --gfx
# compiles them (MWCC conventions applied in LLVM IR) and writes the link
# inputs to build/pc-gfx/gfx_link.rsp; this project adds Aurora and the glue
# in this directory and links. See docs/port/build.md.
cmake_minimum_required(VERSION 3.25)
project(mkgp2-gfx LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(MKGP2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if (MINGW)
  set(_mkgp2_out pc-gfx-win)
else ()
  set(_mkgp2_out pc-gfx)
endif ()
set(MKGP2_LINK_RSP "${MKGP2_ROOT}/build/${_mkgp2_out}/gfx_link.rsp" CACHE FILEPATH "link inputs from link_census.py --gfx")
# The file is written after Aurora's libraries of this tree are built
# (link_census.py reads their symbol lists), so it may be missing when this
# is configured; only the link of mkgp2-gfx needs it.
if (NOT EXISTS "${MKGP2_LINK_RSP}")
  message(STATUS "${MKGP2_LINK_RSP} is not there yet. Build aurora_core aurora_gx aurora_vi, run: python3 port/tools/link_census.py <dirs> --gfx --link, then build mkgp2-gfx")
endif ()

# The game has its own DVD, CARD and THP layers.
set(AURORA_ENABLE_DVD OFF CACHE BOOL "")
set(AURORA_ENABLE_CARD OFF CACHE BOOL "")
set(AURORA_ENABLE_THP OFF CACHE BOOL "")
set(AURORA_ENABLE_TESTS OFF CACHE BOOL "")
add_subdirectory(../extern/aurora aurora EXCLUDE_FROM_ALL)

# With MSAA Aurora makes every listed pipeline twice at the start: for the
# frame buffer and, with one sample, for off-screen buffers
# (GXCreateFrameBuffer), which neither the game nor the port uses. In a
# 32-bit process the second 1,267 cost up to a gigabyte of address space with
# the software driver, and on every system the time to compile them
# (docs/port/antialiasing.md). One of them would still be made when first
# drawn with. The submodule stays as it is: a copy without the second list is
# compiled in its place.
function (mkgp2_scene_pipelines_only target)
  get_target_property(_dir ${target} SOURCE_DIR)
  set(_from "${_dir}/lib/gfx/pipeline_cache.cpp")
  set(_to "${CMAKE_CURRENT_BINARY_DIR}/aurora_changed/pipeline_cache.cpp")
  file(READ "${_from}" _text)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_from}")
  set(_old "if (offscreen.key != scene.key) {")
  string(FIND "${_text}" "${_old}" _at)
  if (_at EQUAL -1)
    message(FATAL_ERROR "${_from} has changed: look at mkgp2_scene_pipelines_only in port/gfx/CMakeLists.txt")
  endif ()
  string(REPLACE "${_old}" "if (false) {" _text "${_text}")
  string(REPLACE "#include \"../" "#include \"${_dir}/lib/" _text "${_text}")
  file(CONFIGURE OUTPUT "${_to}" CONTENT "${_text}" @ONLY)
  get_target_property(_sources ${target} SOURCES)
  list(FILTER _sources EXCLUDE REGEX "(^|/)lib/gfx/pipeline_cache\\.cpp$")
  set_target_properties(${target} PROPERTIES SOURCES "${_sources}")
  target_sources(${target} PRIVATE "${_to}")
  target_include_directories(${target} PRIVATE "${_dir}/lib/gfx")
endfunction ()
mkgp2_scene_pipelines_only(aurora_gx)

if (MINGW)
  # link_census.py --gfx --os windows compiles the glue itself (it has to
  # match names with and without the COFF underscore); see dawn_mingw.cpp
  # and dawn_peek_z.cpp for the files left here.
  add_executable(mkgp2-gfx dawn_mingw.cpp dawn_peek_z.cpp)
  # gdi32 / user32: the dump's window picture (shot_win32.c)
  target_link_libraries(mkgp2-gfx PRIVATE dawn::webgpu_dawn gdi32 user32)
  target_compile_options(mkgp2-gfx PRIVATE -femulated-tls)
else ()
  add_executable(mkgp2-gfx dawn_peek_z.cpp video_aurora.c input_pad.c gx_shim.cpp audio_musyx.c shot_win32.c port_ui.cpp port_menu.cpp port_settings.cpp port_settings_menu.cpp debug_overlay.cpp diag.c gfxtest.c jpeg_min.c)
  target_include_directories(mkgp2-gfx PRIVATE "${MKGP2_ROOT}/port/platform/include")
  # frame pointers: the stack lines of a dump follow them (diag.c)
  target_compile_options(mkgp2-gfx PRIVATE -fno-omit-frame-pointer)
endif ()
target_link_libraries(mkgp2-gfx PRIVATE aurora::core aurora::gx aurora::vi)
target_link_options(mkgp2-gfx PRIVATE "@${MKGP2_LINK_RSP}")
set_property(TARGET mkgp2-gfx PROPERTY LINK_DEPENDS "${MKGP2_LINK_RSP}")

# The same executable with sanitizers (docs/port/sanitize.md):
# -DMKGP2_SANITIZE=<clang's -fsanitize list> adds the target mkgp2-gfx-san,
# whose game objects and link inputs come from
# `link_census.py <dirs> --gfx --link --sanitize <list>` (build/pc-gfx-san).
# Aurora's libraries are the same as mkgp2-gfx's, without sanitizers.
set(MKGP2_SANITIZE "" CACHE STRING "sanitizers of mkgp2-gfx-san (empty: no such target)")
if (MKGP2_SANITIZE AND NOT MINGW)
  set(MKGP2_SAN_LINK_RSP "${MKGP2_ROOT}/build/pc-gfx-san/gfx_link.rsp" CACHE FILEPATH "link inputs from link_census.py --gfx --sanitize")
  get_target_property(_mkgp2_srcs mkgp2-gfx SOURCES)
  add_executable(mkgp2-gfx-san ${_mkgp2_srcs})
  target_include_directories(mkgp2-gfx-san PRIVATE "${MKGP2_ROOT}/port/platform/include")
  target_compile_options(mkgp2-gfx-san PRIVATE -fno-omit-frame-pointer -fsanitize=${MKGP2_SANITIZE} -fsanitize-recover=all -O1)
  target_link_libraries(mkgp2-gfx-san PRIVATE aurora::core aurora::gx aurora::vi)
  target_link_options(mkgp2-gfx-san PRIVATE "@${MKGP2_SAN_LINK_RSP}")
  set_property(TARGET mkgp2-gfx-san PROPERTY LINK_DEPENDS "${MKGP2_SAN_LINK_RSP}")
endif ()
