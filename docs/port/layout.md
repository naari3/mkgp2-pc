# Layout of the PC port

## Directory map

```
port/
  extern/aurora/        git submodule, encounter/aurora (MIT)
  extern/musyx/         git submodule, AxioDL/musyx (CC0), the sound library
  compat/               headers and C files that make the game's sources build with clang
                        (MWCC conventions, MSL pieces such as rand)
  patches/src/          the port's changes to files under src/, applied at build time
  tools/                build scripts (link_census.py, build_win32.py), censuses, sync_smoke.py,
                        mkgp2ctl.py (control port client)
  nogfx/                the console's OS, threads, disc access and font on the host, for
                        every build; gx_min.c and video_min.c for the one without graphics
  gfx/                  the build with rendering and sound (CMake project port/gfx, GX shim)
  platform/             PC replacements for hardware Aurora does not cover
    triforce/           JVS, coin, backup RAM, card reader, media board, cabinet link
    camera/ nav/ ui/ debug/ data/ runtime/   camera, port menu and screens, debug output, ...
  launcher/             mkgp2-launcher.exe, the settings program
  hires/                mkgp2-hires.exe, the high-resolution texture maker
  sanitize/, valgrind/  pieces of the AddressSanitizer and the Memcheck build
  lockstep/             the build that runs main.dol's code beside the port's and compares
  selftest/, tests/     small checks of single parts
  server/rendezvous/    the Worker that pairs cabinets for internet play
  docker/, windows/     Windows builds: in WSL with docker, or natively
docs/port/              these notes
```

Rule of thumb: everything the port adds goes under `port/` or `docs/port/`.
`src/`, `include/`, `config/`, `tools/` and `configure.py` belong to upstream
and arrive by merge, which keeps those merges free of conflicts. Changes to
upstream files are patches under `port/patches/` (docs/port/upstream_sync.md,
"What the patches are").

## Third-party code

| What | Where | Licence | How it is pinned |
|---|---|---|---|
| Aurora | `port/extern/aurora` (submodule) | MIT | submodule commit |
| MusyX | `port/extern/musyx` (submodule) | CC0 | submodule commit |
| Dawn, SDL3, fmt, Dear ImGui, abseil, xxHash, zlib, libpng, FreeType, SQLite, zstd, Tracy | fetched by Aurora's CMake at configure time, not in this repository | their own (permissive) | versions fixed inside the Aurora commit |

Aurora is a submodule and not a copy so that upstream fixes come by moving one
commit, and so that fixes we need can go to Aurora itself. If we ever need
local Aurora changes, fork it and point the submodule at the fork; do not
patch files inside the submodule in place.

## Who provides which SDK library

"Game side" is the directory in `src/` holding the decompiled original. The
port compiles `game sound ui util resource triforce sysdolphin` of it, and
the C library's mathematics from `src/MSL_C/math`.

| SDK area | Game side | PC build uses |
|---|---|---|
| GX, GD | `src/dolphin/gx` | Aurora on Dawn/WebGPU, through `port/gfx/gx_shim.cpp`; without graphics `port/nogfx/gx_min.c` |
| VI | `src/dolphin/vi` | `port/gfx/video_aurora.c` with Aurora's window; without graphics `port/nogfx/video_min.c` |
| MTX | `src/dolphin/mtx` | `port/compat/gekko_math.c` for the results of the console (float_math.md); Aurora's C for the rest |
| OS | `src/dolphin/os` | `port/nogfx/os_min.c`, `os_thread.c`, `font_min.c` |
| DVD | `src/dolphin/dvd` | `port/nogfx/dvd_min.c`, reads the disc image itself |
| AR, AI | `src/dolphin/ar`, `ai` | only their start-up calls are left, as stubs: MusyX's PC library needs no such hardware |
| MusyX | `src/musyx/runtime` | `port/extern/musyx` with `port/gfx/audio_musyx.c` |
| THP (the camera's JPEG pictures; the game plays no video, census.md 100) | `src/thp` | `port/platform/camera/camera.c` |
| SI, EXI, media board | `src/dolphin/si`, `exi`, `src/triforce/amexi.c`, `dvdcmd.c` | `port/platform/triforce` |
| am*, jvs*, ac* (Triforce) | `src/triforce` | the decompiled C (`amexi.c` and `dvdcmd.c` replaced, line above) |
| HSD (sysdolphin) | `src/sysdolphin/baselib` | the decompiled C |
| MSL C / C++ runtime, TRK, zlib | `src/MSL_C`, `Runtime.PPCEABI.H`, `TRK_MINNOW_DOLPHIN`, `zlib` | the host's C library and zlib; `port/compat` for what must behave as on the console (rand, `wchar_t` of 16 bits, containers) |

What is left, `link_census.py` fills with stubs that return 0 and write a
line to the log at their first call. The lists `port/tools/stubs_nogfx.txt`
and `stubs_win.txt` name them, and CI fails when one is added.
[stand_ins.md](stand_ins.md) says which functions answer with nothing or a
constant and why.

## Names

Port-only C identifiers start with `mkgp2pc_`, macros with `MKGP2PC_`. Game
and SDK names stay exactly as upstream has them.
