# Toolchain: 32-bit Windows with clang and the MinGW-w64 runtime (the same
# target link_census.py --os windows builds the game for). Used on Linux
# (cross build, Ubuntu's i686-w64-mingw32 packages) and on Windows (the
# WinLibs archive port/windows/build.ps1 unpacks, tools without the prefix).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET i686-w64-windows-gnu)
set(CMAKE_CXX_COMPILER_TARGET i686-w64-windows-gnu)
find_program(MKGP2_WINDRES NAMES i686-w64-mingw32-windres windres REQUIRED)
set(CMAKE_RC_COMPILER "${MKGP2_WINDRES}")
if (EXISTS /usr/i686-w64-mingw32)
  set(CMAKE_FIND_ROOT_PATH /usr/i686-w64-mingw32)
else ()
  # <toolchain>/bin/i686-w64-mingw32-gcc -> <toolchain>/i686-w64-mingw32
  find_program(MKGP2_MINGW_GCC NAMES i686-w64-mingw32-gcc REQUIRED)
  get_filename_component(_mkgp2_bin "${MKGP2_MINGW_GCC}" DIRECTORY)
  get_filename_component(_mkgp2_top "${_mkgp2_bin}" DIRECTORY)
  set(CMAKE_FIND_ROOT_PATH "${_mkgp2_top}/i686-w64-mingw32")
endif ()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
