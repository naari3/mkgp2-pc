# Building the PC port

The PC build is a CMake project under [`port/`](../../port). It is separate
from the matching build (`configure.py` + `ninja` at the repository root) and
needs none of its inputs: no disc image, no `main.dol`, no CodeWarrior.

This first CMake project only produces `mkgp2-pc`, an executable that
starts Aurora, opens a 640x480 window and presents a cleared frame. The game
itself is built by `port/tools/link_census.py` and the `port/gfx` project:
"The game code" sections below, and for Windows "Building the Windows executable on a Windows PC".

## Requirements

- CMake 3.25 or later, Ninja (or Visual Studio 2022), a C++20 compiler
  (MSVC, Clang or GCC)
- Git, with the Aurora submodule checked out (and MusyX for the game with
  sound, "The game code with rendering" below):

  ```sh
  git submodule update --init port/extern/aurora port/extern/musyx
  ```

- Internet access on the first configure. Aurora downloads its dependencies
  (prebuilt Dawn and nod, sources of SDL3, fmt, Dear ImGui and others) with
  CMake `FetchContent`. Libraries already installed on the system are used
  instead where Aurora supports that.
- Linux only: the development packages SDL3 needs to build. On Ubuntu 24.04:

  ```sh
  sudo apt-get install build-essential pkg-config cmake ninja-build \
    libasound2-dev libpulse-dev libx11-dev libxext-dev libxrandr-dev \
    libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev \
    libxkbcommon-dev libdrm-dev libgbm-dev libgl1-mesa-dev libegl1-mesa-dev \
    libdbus-1-dev libibus-1.0-dev libudev-dev libpipewire-0.3-dev \
    libwayland-dev libdecor-0-dev liburing-dev
  ```

## Build and run

```sh
cmake -S port -B build/pc -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/pc
build/pc/mkgp2-pc
```

`build/` is already git-ignored, and `build/pc` does not collide with the
matching build's `build/GNLJ82`.

### Windows

Checked 2026-11-10 on Windows with Visual Studio Community 2022 17.14
(MSVC 19.44), CMake 3.31.6 and Ninja 1.12.1 as shipped with Visual Studio:
configure about 95 s including downloads, build about 55 s, no source changes
needed.

Run the same commands from an "x64 Native Tools Command Prompt for VS 2022"
(that is, after `vcvars64.bat`):

```bat
cmake -S port -B build/pc -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/pc
ctest --test-dir build/pc --output-on-failure
build\pc\mkgp2-pc.exe
```

Pitfall: `vcvars64.bat` appends Visual Studio's own CMake and Ninja to the
END of `PATH`. If an older CMake (below 3.25) is installed elsewhere it wins
and configure stops with "CMake 3.25 or higher is required". Check with
`where cmake`, and if needed put Visual Studio's copies first:

```bat
set "VSCMAKE=%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake"
set "PATH=%VSCMAKE%\CMake\bin;%VSCMAKE%\Ninja;%PATH%"
```

Dawn, SDL3 and nod come as prebuilt packages. Their DLLs (`webgpu_dawn.dll`,
`SDL3.dll`, `nod.dll`, `dxcompiler.dll`, `dxil.dll`, `libpng16.dll`,
`zlib1.dll`) are copied next to `mkgp2-pc.exe`, which then starts from any
shell. Aurora picks D3D12. The user directory is `%APPDATA%\mkgp2-pc`.

Not tried: the Visual Studio generator, clang-cl, the VS 2026 toolset.
Dependencies print a few warnings (C4819 on Japanese-locale systems, C4244,
C4834); the port's own code prints none.

Options of the executable:

| Option | Effect |
|---|---|
| `--headless` | no window; render offscreen with the null GPU back end |
| `--frames N` | exit after N presented frames |

## The game code (bring-up build, no graphics)

The decompiled game does not go through CMake yet. `port/tools/link_census.py`
compiles every unit of the listed `src/` directories as a 32-bit program,
applies the MWCC conventions (docs/port/census.md) and links it with the
stand-ins under `port/nogfx/` and `port/platform/`:

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
MKGP2_ISO=/path/to/the.iso build/pc-census/mkgp2-nogfx
```

Linux needs clang, `gcc-multilib` and `lib32z1-dev`. No window and no sound;
the log goes to stderr. `MKGP2PC_SCRIPT` feeds inputs
(docs/port/census.md section 16).

With `--sanitize <list>` the same build goes to `build/pc-census-san` with
AddressSanitizer and UndefinedBehaviorSanitizer: [sanitize.md](sanitize.md).

### 32-bit Windows

```sh
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --os windows --link
```

cross-builds `build/pc-census-win/mkgp2-nogfx.exe` on Linux (clang with the
i686 MinGW-w64 runtime: `gcc-mingw-w64-i686-win32 g++-mingw-w64-i686-win32`).
The executable is static and large-address-aware; on Windows run it with
`MKGP2_ISO` set. What the mode does differently is described in
docs/port/census.md section 20. With `libz-mingw-w64-dev` it unpacks the
game's files too, and it runs under Wine: all 32 time attack ghosts pass
([float_math.md](float_math.md), "The Windows build").

## The game code with rendering

```sh
cmake -S port/gfx -B build/pc-gfx/cmake -G Ninja <32-bit settings> -DAURORA_DAWN_PROVIDER=package -DAURORA_DAWN_PACKAGE_URL=<url>
cmake --build build/pc-gfx/cmake --target aurora_core aurora_gx aurora_vi
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --gfx --link
cmake --build build/pc-gfx/cmake --target mkgp2-gfx
MKGP2_ISO=/path/to/the.iso build/pc-gfx/cmake/mkgp2-gfx
```

`<url>` is the 32-bit Dawn package of "32-bit Dawn packages" below
(`dawn-linux-i686.tar.gz`). One CMake tree, the project `port/gfx` with Aurora as a subdirectory, built
in two goes: Aurora's libraries first, because `link_census.py --gfx` reads
their symbol lists; then the script compiles the game objects and writes
`build/pc-gfx/gfx_link.rsp`, and the last command links. (Until 2026-12 the
scripts built Aurora a second time, standalone, in `build/aurora32` or
`build/aurora-win32`, only for those lists. Such a tree is still read when
the `port/gfx` tree has no libraries; otherwise it can be deleted.) The
32-bit settings used on 64-bit Linux:
`-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_FLAGS="-m32 -msse2" -DCMAKE_CXX_FLAGS="-m32 -msse2 -Wno-c++11-narrowing" -DCMAKE_SYSTEM_PROCESSOR=i686 -DCMAKE_LIBRARY_ARCHITECTURE=i386-linux-gnu`
with `PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig`
and the i386 development packages of X11, Wayland, GL/EGL, udev, abseil,
freetype, sqlite3, png and zlib. Without a display it runs under Xvfb with
Mesa's software GL. `MKGP2PC_FRAMES=N` exits after N frames:

```sh
MKGP2_ISO=/path/to/the.iso MKGP2PC_FRAMES=300 SDL_AUDIO_DRIVER=dummy \
  xvfb-run -a -s "-screen 0 1280x1024x24" build/pc-gfx/cmake/mkgp2-gfx
```
 What the build
does is described in docs/port/census.md section 21.

`port/docker/build-linux32.sh` runs all of this in order (Aurora, MusyX,
game objects, `mkgp2-gfx`) and lists the Ubuntu 24.04 packages in its
header. Where release archives cannot be downloaded but git clones can, set
`MKGP2PC_DEPS=<dir>` holding clones named `fmt` (12.1.0), `imgui`
(v1.91.9b-docking), `sdl` (release-3.4.20), `tracy` (v0.14.1) and `xxhash`
(v0.8.3), and install `nlohmann-json3-dev`.

Followed from a fresh clone on 2026-12-30 (main `53b423bf0`, Ubuntu 24.04
in the cloud). The packages were already on that machine, so the package
lists were not checked from a bare system.

| Step | Time | Result |
|---|---|---|
| the skeleton of "Build and run", after the 64-bit packages of "Requirements" | 4 minutes | builds; under `xvfb-run` it opens its window and keeps presenting |
| the game without graphics | 1 minute | boots to the start-up screens |
| `port/docker/build-linux32.sh` | 8 minutes, downloads included | builds; under Xvfb it runs 300 frames (command above) and ends with 0 |

### 32-bit Windows, with rendering

Cross-built on Linux with clang and the MinGW-w64 runtime, like the
no-graphics Windows build. This is what `port/tools/build_win32.py` runs
(below, "Building the Windows executable on a Windows PC"); the executable
runs on Windows.

```sh
cmake -S port/gfx -B build/pc-gfx-win/cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/port/gfx/cmake/mingw-i686.cmake <settings>
cmake --build build/pc-gfx-win/cmake --target aurora_core aurora_gx aurora_vi
python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --gfx --os windows --link
cmake --build build/pc-gfx-win/cmake --target mkgp2-gfx    # mkgp2-gfx.exe
```

### What is rebuilt

A second build in the same clone redoes only what changed; a build from
nothing is the slow one (measured 2026-12-22 on a 4-core cloud machine,
Windows cross build: 6.5 minutes from nothing before this section existed;
now 4 minutes from nothing and 10 seconds with nothing changed).
`build_win32.py` prints how long each step took.

- Aurora, MusyX and what Aurora fetches: CMake and Ninja, by file times
  and the compiler's own header lists, as usual. `MKGP2PC_CCACHE=1` (ccache
  on `PATH`, or the variable holds its path) makes `build_win32.py` compile
  them through ccache; that is for builds that start from an empty `build/`
  every time, as in CI. The explicit `cmake -S ... -B ...` is left out
  when a tree was last configured with the same arguments
  (`mkgp2pc-configured.txt` in the tree; `MKGP2PC_CONFIGURE=1` runs it
  anyway): the build step runs CMake again by itself when a CMake file
  changed.
- The game's units (`link_census.py`): beside each object `X.o` the script
  keeps `X.o.unit`, the object as the compiler left it, and `X.o.unit.json`,
  the SHA-256 of every file the compiler read for it (the unit, its patch
  under `port/patches`, and every header, from clang's `-MD` list) and a
  key made of the compiler version, the target, the unit's flags, the
  modules that rewrite the IR (`mwcc_*.py`, `source_patches.py`,
  `sjis_literals.py`, `compile_census.py`, `win_toolchain.py`), the
  compiling functions of `link_census.py` and `config/GNLJ82/symbols.txt`.
  A unit is compiled again when any of these differs. Contents are
  compared, not file times: switching branches back and forth, a fresh
  checkout or a restored copy of the directory compile nothing that did
  not change. The first line of the script's output says how many units
  were compiled. The port's own C files, the Windows glue and the
  generated stubs are kept the same way.
- The symbol renames after the compile (`_pN` suffixes, the C++ names of
  `tools/extab_user_renames.json`): `X.o.post` is the object after both,
  `X.o.post.json` the hash of the object and of the `_pN` table it was made
  from, the symbol listings the steps read, and the hash of the unit's
  rename lines. When the object, `tools/extab_user_renames.json`,
  `symbols.txt` and the renaming code are all unchanged, `X.o.post` is
  copied; when one of the tables changed, the lines are computed again
  from the kept listings and `X.o.post` is still used where they come out
  the same. `bss_sizes.json` holds the sizes read from each object, by its
  hash. What an earlier run kept is read in the main thread; only work
  that starts programs goes to the thread pool. The rest (stub and
  linker script generation) runs every time.
- `gfx_link.rsp` is rewritten only when its text or a file it names
  changed, so an unchanged set of objects is not linked again.
- `mkgp2-launcher.exe` and `mkgp2-hires.exe` are rebuilt when a file of
  `port/launcher` or `port/hires`, the command or the compiler changed.
- `--no-cache` (or `MKGP2PC_NO_UNIT_CACHE=1`) compiles every unit once
  more. Not covered: a new header that takes the place of one found later
  on the include path (same name, earlier directory) is not noticed by
  units compiled before it existed; use `--no-cache` then.
- CI (`.github/workflows/port.yml`, job `windows`) carries three things
  from run to run with `actions/cache`: the kept units, ccache's directory,
  and the CMake trees themselves. The trees are restored only under a key
  that names every input they have in this repository (the submodule
  commits, port/gfx's CMake files and `dawn_mingw.cpp`, the build
  scripts); exactly those files then get an old file time so that Ninja
  finds nothing to do. All three hold only what was compiled from this
  repository with the public toolchain.

Settings: `-DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_FLAGS=-msse2
-DCMAKE_CXX_FLAGS="-msse2 -Wno-c++11-narrowing -femulated-tls -I$PWD/port/gfx/cmake/mingw-case"
-DAURORA_ENABLE_DVD=OFF -DAURORA_ENABLE_CARD=OFF -DAURORA_ENABLE_THP=OFF
-DAURORA_CACHE_USE_ZSTD=OFF -DFT_DISABLE_ZLIB=ON -DAURORA_SDL3_PROVIDER=vendor
-DAURORA_DAWN_PROVIDER=package -DAURORA_DAWN_PACKAGE_URL=<windows-x86 url below>`,
with `PKG_CONFIG_LIBDIR` pointing at an empty directory (otherwise the
host's Linux packages are found).

- `-femulated-tls`: the MinGW libstdc++ is built by GCC with emulated
  thread-local storage; clang's default for this target is native.
- `port/gfx/cmake/mingw-case/`: `Windows.h` and `Wbemidl.h` under the names
  Aurora includes them by, and the declaration of `SetThreadDescription`
  that MinGW-w64 11 lacks.
- Two library names Aurora links do not exist in MinGW: put a directory
  with `libDXGI.a` (a link to `libdxgi.a`) and an empty `libcomsuppw.a` on
  the linker path (`-DCMAKE_EXE_LINKER_FLAGS=-L<dir>`).
- The Dawn package is an MSVC-built DLL with a C interface;
  `port/gfx/dawn_mingw.cpp` supplies the one C++ function Aurora uses.
- No abseil, freetype or sqlite packages exist for MinGW. They build from
  source (`-DFETCHCONTENT_SOURCE_DIR_ABSEIL-CPP=...`, `_FREETYPE`,
  `_SQLITE3`; the sqlite directory holds the amalgamation `sqlite3.c`).
- The executable needs `webgpu_dawn.dll`, `dxcompiler.dll`, `dxil.dll` (from
  the Dawn package), `SDL3.dll`, `libpng16.dll` and `libzlib1.dll` (from the
  build tree's `_deps/*-build`) next to it.

In this mode `link_census.py` compiles the glue of `port/gfx` itself and
uses jumps instead of the linker's `--wrap` (the game's objects have plain
names, Aurora's the COFF underscore; see `link_gfx_windows`).

## Building the Windows executable on a Windows PC (WSL and docker)

One way to build on a Windows PC is the Linux cross build in a container
inside WSL (the other, without WSL, is the next section). Nothing is installed on Windows and
nothing in the WSL distribution changes apart from one clone and one docker
image. Needs: WSL 2 with a distribution in which `docker` works for the
default user (any Ubuntu; the build itself runs in Ubuntu 24.04 inside the
container).

```powershell
.\port\docker\wsl-build.ps1                      # builds origin/main
.\port\docker\wsl-build.ps1 -Ref win/my-branch   # a branch of this clone, committed work only
.\port\docker\wsl-build.ps1 -Distro Ubuntu-20.04 # a distribution other than the default
```

The result is `build\pc-gfx-win\dist` of the Windows clone: `mkgp2-gfx.exe`,
the six DLLs, `run-gfx.cmd`, `KEYS.txt`, `mkgp2-launcher.exe` (the settings
window, [launcher.md](launcher.md)) and `mkgp2-hires.exe` (the texture maker,
[hires_textures.md](hires_textures.md)) (the same set as the zip
described below). Start it with `run-gfx.cmd "path to the ISO"`, or set
`MKGP2_ISO` and run the executable.

What the pieces do:

- `port/docker/wsl-build.ps1` (Windows) calls `port/docker/wsl-build.sh` in
  WSL with the ref, the destination and the path of the Windows clone.
- `wsl-build.sh` keeps a clone in `~/src/github.com/naari3/mkgp2-pc` on the
  Linux file system (a build under `/mnt/c` is slow), fetches `origin` and
  the Windows clone (remote `win`), checks the ref out detached, builds the
  image `mkgp2-pc-win32` from `port/docker/Dockerfile` and runs
  `port/docker/build-win32.sh` in it as the WSL user. The log is
  `build/build-win32.log` in the WSL clone.
- `build-win32.sh` starts `port/tools/build_win32.py`, the sequence of
  "32-bit Windows, with rendering" and "Windows cross build: the exact
  environment": Aurora, MusyX, `link_census.py --gfx --os windows --link`,
  `port/gfx`, `pe_check.py`, then the files are collected. It also runs on
  a plain Linux machine with the packages of the Dockerfile.

Measured 2026-11-11 (Ryzen 9 5900X, WSL 2, Ubuntu 20.04 host distribution,
docker 23.0.2): image 1.45 GB, WSL clone with all build trees 1.3 GB; first build from an empty
tree about 8 minutes including downloads; a rebuild with nothing changed
about 2 minutes. The image has clang 18.1.3, cmake 3.28.3,
`i686-w64-mingw32-gcc` 13-win32 and mingw-w64 11.0.1, the versions of the
cloud build machine.

Differences from the cloud build:

- The container lets Aurora's FetchContent download everything. So
  freetype is 2.14.3 (Aurora's pinned archive) instead of Ubuntu's 2.13.2,
  and abseil and sqlite come from Aurora's URLs instead of the Ubuntu
  source packages (abseil is the same release, 20240722.0).
- `clang-tools` is installed: CMake 3.28 scans SDL's C++ sources for
  modules and stops without `clang-scan-deps`.
- `link_census.py` finds SDL's headers in
  `build/pc-gfx-win/cmake/_deps/sdl-src/include` when
  `FETCHCONTENT_SOURCE_DIR_SDL` was not given.

Checked 2026-11-11 on Windows 11 (RTX 3060 Ti, D3D12): the executable built
this way starts with the Japanese image, opens its window and runs until
the frame limit (`MKGP2PC_FRAMES=200` and `900`). Observed: the process
then ends with exit code 0xC0000005 instead of 0, in both runs, after
Aurora's warning "Buffer mapping Aborted: Buffer was destroyed before
mapping was resolved". Assumption, not verified: the fault is in the
shutdown path after the frame limit and not specific to this build; the
cloud-built executable has not been run with `MKGP2PC_FRAMES` on Windows
for comparison.

## Building on Windows without WSL

The same build runs on Windows itself, from an ordinary PowerShell:

```powershell
.\port\windows\build.ps1                  # this clone as it is
.\port\windows\build.ps1 -Dest D:\mkgp2   # another output folder
.\port\windows\build.ps1 -Only launcher   # just mkgp2-launcher.exe (or: hires)
```

(`port\windows\build.cmd` does the same from `cmd` or a double click.) The
result is the same set of files in `build\pc-gfx-win\dist` as the WSL build
gives. Unlike `wsl-build.ps1`, which builds a committed ref in its own
clone, this builds the working tree of the clone it is started in, and its
build trees (`build\musyx-win32`, `build\pc-gfx-win`)
are in that clone.

Needs on the PC: Git and Python 3.8 or later on `PATH`, about 6 GB of disk,
and a path of the clone without spaces. Nothing is installed. The compiler
and everything else come in one archive, which the script downloads (330 MB)
and unpacks into `build\toolchain` on the first run:
[WinLibs](https://winlibs.com) `13.2.0posix-18.1.3-11.0.1-msvcrt-r7`, 32-bit,
with clang / LLVM 18.1.3, GCC 13.2.0 (libstdc++, GNU ld 2.42), mingw-w64
11.0.1 on msvcrt, CMake 3.29 and Ninja. Those are the versions of the
container on purpose: the build rewrites clang's LLVM IR as text
(`port/tools/mwcc_*.py`), so another clang is another build. The SHA-256 of
the archive is checked. `-Toolchain <mingw32 folder>` (or
`MKGP2PC_TOOLCHAIN`) uses a copy unpacked elsewhere; `-KeepArchive` keeps
the zip.

Why not Visual Studio's compiler: the game's objects are made by clang
through LLVM IR (MWCC's vtable, struct return and data layout conventions
are applied there), are laid out by GNU ld linker scripts at the original
distances, and use GCC conventions MSVC has no switch for
(`-fpcc-struct-return`, `-mno-ms-bitfields`, AT&T assembly in the generated
stubs). So the Windows build is the MinGW-w64 one on every host. The
skeleton under `port/CMakeLists.txt` (no game code) does build with MSVC,
see "Windows" above.

What is the same program on both hosts and what differs:

- `port/tools/build_win32.py` is the sequence (Aurora, MusyX,
  `link_census.py --gfx --os windows --link`, `port/gfx`, `pe_check.py`,
  collecting the files, launcher, texture maker). `port/docker/build-win32.sh`,
  `port/launcher/build.sh` and `port/hires/build.sh` start it, and so does
  `port/windows/build.ps1` after putting the toolchain on `PATH`.
- `port/tools/win_toolchain.py` knows the two layouts: tools with the
  `i686-w64-mingw32-` prefix and the runtime in `/usr/i686-w64-mingw32`
  (Ubuntu), or plain names (`objdump`, `windres`, `ar`) and the runtime
  beside the compiler (WinLibs).
- GCC's thread model is `posix` in the archive and `win32` in Ubuntu's
  package, so libstdc++'s threads go through winpthreads (linked
  statically, as before) instead of straight to the Windows API.
- The list of C library names the game takes from the host
  (`write_stubs` in `link_census.py`) is read from the 32-bit glibc on
  Linux. On Windows it comes from `port/tools/glibc_names.txt`, the same
  list written down (`python3 port/tools/win_toolchain.py --glibc-names`
  on Linux prints it again).
- On a Windows host: paths written into generated text (response files,
  `#line`) have forward slashes; file lists given to one tool are cut to
  fit Windows's 32767-character command line; `-fuse-ld=bfd` is passed so
  that clang takes GNU ld; `PYTHONUTF8=1`, because the system's code page
  (932 on a Japanese Windows) is not the encoding of the sources.
- `port/gfx/cmake/mingw-case/Windows.h` and `Wbemidl.h` reach the real
  headers with `#include_next`: on a file system that ignores case the
  plain `#include <windows.h>` in them found the file itself.

CI: the job `windows` of `.github/workflows/port.yml` runs
`port\windows\build.ps1` on a GitHub `windows-2022` machine for every change
under `port/`, `src/` or `include/`. It has no disc image, so it shows that
the build works and that Windows loads the executable, not that the game
runs.

## 32-bit Dawn packages

Aurora takes Dawn as a prebuilt package and upstream publishes 64-bit ones
only. `.github/workflows/dawn32.yml` (manual) builds the same Dawn revision
for 32-bit Windows and Linux and, with `publish`, attaches the packages to a
prerelease of this repository. For `AURORA_DAWN_REF`
`1155e0ed531126f33a1279afa029349651ca1c93`:

- https://github.com/naari3/mkgp2-pc/releases/download/dawn32-1155e0ed531126f33a1279afa029349651ca1c93-r2/dawn-windows-x86.tar.gz
- https://github.com/naari3/mkgp2-pc/releases/download/dawn32-1155e0ed531126f33a1279afa029349651ca1c93/dawn-linux-i686.tar.gz

Pass the one for the target as `-DAURORA_DAWN_PACKAGE_URL=<url>` when
configuring a 32-bit build. Not wired into the presets yet.

### The crash at `webgpu_dawn.dll` + 0xb6b58 (package without `-r2`)

Every crash record that ended at this offset (window size changes, exit
before 01791c5, and during play, the last one 2026-11-12 15:39 JST in build
6f362d2 with exception c0000005 reading address 000055c0) is one fault in
the first Windows package, a miscompilation by 32-bit MSVC:

- 0xb6b50 is `Result<ExecutionSerial, ErrorData>::Result(ExecutionSerial)`
  (`src/dawn/common/Result.h`). It reads its argument through a pointer and
  returns with `ret 4`.
- Its only two callers, at 0x13c2f2 and 0x16468a, are the last lines of
  `d3d::Queue::WaitForQueueSerialImpl` (`src/dawn/native/d3d/QueueD3D.cpp`,
  `return didComplete ? waitSerial : kWaitSerialTimeout;`) and of the D3D11
  queue's function of the same name. Both push the 64-bit serial itself
  (two words). The constructor then takes the low word of the serial as an
  address: the faulting address 0x55c0 was the serial being waited for.
- `ExecutionSerial` is `TypedInteger<..., uint64_t>`, declared
  `alignas(T)` (`src/utils/typed_integer.h`). 32-bit MSVC passes a class
  with an explicit alignment above 4 through a pointer to a copy (the other
  calls in the same function do that), but not when the argument is a
  conditional expression.

So in that package any wait for the GPU that does not return at once
crashes. `WaitForQueueSerialImpl` returns early when the serial is already
complete, which is why it only happened sometimes. Callers under D3D12:
`SwapChainD3D12.cpp` before reusing a back buffer whose last frame the GPU
has not finished (during play, when the GPU falls behind), the same file
when the swap chain is detached (size change), `ResidencyManagerD3D12.cpp`
when video memory is over budget, and queue destruction (exit). The D3D11
backend has the same fault at its own call.

The `-r2` package is built with `alignas(T)` removed from `TypedIntegerImpl`
on Windows (a step of the workflow); size and alignment of the class are
unchanged and it is passed like a plain 64-bit integer. Checked by
disassembling the `-r2` DLL: the D3D12 queue's function (slot 10 of the
`dawn::native::d3d12::Queue` vtable, 0x1013b150) now takes the serial by
value (`ret 0x14`) and stores the result in place, with no call. Not yet
run on Windows. Dawn's other
explicitly aligned classes passed by value (`VkHandle` in the Vulkan
backend, `Vector` in `Algebra.h`) were not examined.

## Test

```sh
ctest --test-dir build/pc --output-on-failure
```

One test, `smoke_headless`: starts the executable headless for three frames.
It needs no display or GPU, so it also runs in CI
(`.github/workflows/port.yml`, which runs only in this repository and only
when `port/` changes).

The same workflow builds the game, without running it (there is no disc
image in CI, and nothing that is not public is put there):

- `windows`: the whole game for 32-bit Windows with rendering, on Windows
  (`port/windows/build.ps1`, "Building on Windows without WSL").
- `linux-game`: the game without graphics on Linux
  (`link_census.py ... --link`, "The game code (bring-up build, no
  graphics)"). It fails when a unit does not compile, a patch does not
  apply, the link fails, or the link fills a game function or an
  initialised object with a stub that `port/tools/stubs_nogfx.txt` (the
  list of the last main) does not have: `port/tools/stub_diff.py` prints
  them under LOST CODE / LOST DATA. When a change stubs something on
  purpose, or no longer stubs it, write the list again in the same change:
  `python3 port/tools/stub_diff.py --list build/pc-census/stubs.c > port/tools/stubs_nogfx.txt`.

Both keep the game objects of the last run in the Actions cache, so a run
recompiles only the units whose source or headers changed.

For the game itself, `port/tools/sync_smoke.py --iso <disc image>` drives the
no-graphics executable through a solo race, a race that runs out of time and
a linked versus race of two copies, and prints PASS or FAIL for each (about
3 minutes; `--exe build/pc-gfx/cmake/mkgp2-gfx` for the one with rendering,
which takes 40 minutes or more under a software renderer).

### The self-test

`MKGP2PC_SELFTEST=1` makes an executable of the game (with or without
graphics, Linux or Windows) check what it needs from the C library, the
system and the port, and leave: `selftest: PASS` and status 0, or a line
`WRONG ...` for each difference and status 1. It needs no disc image, so CI
runs it on Windows and on Linux.

- `port/selftest/game_side.cpp` is compiled exactly as a unit of the game,
  with the same rewrites: texts put together with `sprintf` and its family
  (every format the game uses, rounding of ties, Shift-JIS), variable
  arguments, string functions, shifts by 32 and more, float to int, the sign
  of `char`, structure results, virtual calls, calls into the port.
- `port/platform/debug/selftest.c` checks the port's side: formats, wide
  text, the clock, threads with semaphores, locks, messages and alarms, two
  parallel readers of a small made-up disc image, files saved and replaced.

It writes a few files into the current folder. The expected values are
written in the test, not taken from the other system.

`port/tools/windows_check.py` runs it under Wine together with what does need
the disc image ([`agents.md`](agents.md), "Landing").

### What CI runs on Windows

The job `windows` runs on GitHub's Windows itself (Server 2022): no disc
image, no graphics card, no sound device, no controller. After the build:

| Step | Tool | What it answers |
|---|---|---|
| self-test | `MKGP2PC_SELFTEST=1` | above; also opens a made-up disc image in a folder with a name in several languages |
| pictures | `port/tools/gfxtest.py` | Direct3D 12 in software, the window, a lost device, frame pace ([`gfxtest.md`](gfxtest.md)) |
| saves | `port/tools/save_check.py` | card and backup memory: killed while writing, damaged files, open in another program, a full disk ([`backup_memory.md`](backup_memory.md), "What can go wrong") |
| link | `port/tools/net_check.py` | two processes with the port's link code and, for rooms, the rendezvous server of `port/rendezvous` started on the same machine: they find each other, every byte arrives in order over a delayed line that loses 8 %, one is killed and started again, a room with a Japanese name, no server at all |
| settings program | `port/tools/launcher_check.py --real` | starts, messages, every control, damaged settings files, folders with spaces and Japanese, and the built game started from it and ended |
| devices | `port/tools/device_check.py` | the sound code without a sound device and with one that comes and goes, the controller code with none and with made-up ones |

The last four are one step, `port/tools/windows_ci.py`, which runs them side
by side; it works on a PC too, after `port\windows\build.ps1`. The link
check speaks only to its own server, never to the public one. Nothing of the
game's is needed or used.

What this cannot show: a race, real graphics cards and sound devices, real
controllers, two computers, sleep.

## Offline or restricted networks

Each fetched dependency can be pointed at a local checkout with
`-DFETCHCONTENT_SOURCE_DIR_<NAME>=<dir>` (names: `SDL`, `FMT`, `IMGUI`,
`XXHASH`, `TRACY`, ...), and Dawn / SDL3 / nod each have an
`AURORA_<DEP>_PROVIDER` switch (`vendor`, `system`, `package`). See
`port/extern/aurora/docs/building.md`.

## Updating Aurora

Aurora is pinned by the submodule commit. To move it:

```sh
git -C port/extern/aurora fetch origin
git -C port/extern/aurora checkout <commit>
git add port/extern/aurora
```

Rebuild and run the test before committing. Aurora's dependency versions are
pinned inside Aurora (`cmake/AuroraDependencyVersions.cmake`), so the
submodule commit fixes them too.

## Keyboard (rendering executable)

`port/gfx/video_aurora.c` maps the keyboard to the cabinet's controls while
the window has the focus. The default keys (`s_keyMap`; the settings
program's キー page, the game's Esc menu 設定 → キー入力 or `MKGP2PC_KEYS`
give others, [launcher.md](launcher.md)):

| Key | Action | Does |
| --- | --- | --- |
| Left / Right | `left`, `right` | steering wheel |
| Up or Z | `accel` | accelerator |
| Down or X | `brake` | brake |
| Space or Enter | `item` | item button (also "decide" in the menus) |
| Left Shift | `cancel` | the cancel ("Mario") button |
| 5 or C | `coin` | coin |
| I | `card` | insert the card ("Magnetic card" below) |
| F1 / F2 | `test`, `service` | test / service button |
| Esc | `menu` | the port's menu ([menu.md](menu.md)) |
| Backspace | `back` | one selection screen back (menu.md) |
| P / O | `pause`, `step` | pause, and one frame while paused (below) |
| F9 | `dump` | dump (below, [dumps.md](dumps.md)) |
| F10 / Tab | `fast`, `fasthold` | full speed on / off, full speed while held (below) |
| F8 | `hires` | high-resolution textures off / on ([hires_textures.md](hires_textures.md)) |
| F3 / F4 | `debug`, `debugpage` | the game's debug output and its pages ([debug.md](debug.md)) |
| PageUp, PageDown, End, Home | `devup`, `devdown`, `devstart`, `devsub` | the buttons of the developers' scenes (debug.md) |

Until a key is used, `MKGP2PC_SCRIPT` may drive the inputs.

A game controller or racing wheel gives the wheel and the pedals the
positions in between: [controller.md](controller.md).

## Magnetic card

`port/platform/triforce/card_reader.c` stands in for the cabinet's card unit
(reader/writer, printer and dispenser on the baseboard's second serial
port). The card is one file of 69 bytes, `card.bin` in the directory the
program is started from (`MKGP2PC_CARD_FILE` names another file).

- The game is started with its card service on. A new card is made by the
  game itself: choose to buy a card when it offers one; the file appears
  when the game writes the card.
- To play with the card, press **I** (script command `card`) when the game
  asks for it. The card is taken in the next time the game asks the unit to
  read, and the game hands it back (and the file is up to date) at the end
  of the play.
- A new card bought while `card.bin` exists keeps the old file as
  `card.bin.bak<n>`.
- Killed while it writes, no room on the disk, a read-only or damaged file,
  two copies of the game with one card: [backup_memory.md](backup_memory.md),
  "What can go wrong".
- What is printed on the card's face is not kept. Without a picture source
  for the camera (`MKGP2PC_CAMERA`, [camera.md](camera.md)) the stand-in
  turns the game's camera option off during the power-on checks.
- `MKGP2PC_SCALE=N` opens the window at N times 640x480. On Windows the
  window cannot be resized or maximized (`MKGP2PC_RESIZABLE=1` allows it
  again; taking the resizable frame away is followed by setting the
  window's size once more, because SDL only swaps the style bits and the
  client area otherwise ends 10 pixels wider and higher than the picture,
  a white band on all four sides; `window:` in the log gives the client
  area two seconds in): every size change ended in `webgpu_dawn.dll` + 0xb6b58, on the
  render worker thread, below `Surface::Configure` called from
  `aurora::gfx::present::submit` (crash record of 2026-11-12 04:44 JST,
  build 2502a6b). The cause is a fault in the first 32-bit Dawn package
  (see "32-bit Dawn packages"); the crashes at exit (before 01791c5) and
  during play were the same one. With the `-r2` package a size set by the
  program works with Direct3D 12 in software (CI, [`gfxtest.md`](gfxtest.md));
  dragging the frame on a PC with a graphics card has not been tried, so the
  window stays fixed for now.
  On Windows 10 build 19045 (RTX 5070 Ti, D3D12, i686 build 8f2898e7),
  start at the default 4:3 size and let the attract demo play. Repeat with
  `MKGP2PC_SCALE=2`. The log reported 640x480 and 1280x960 respectively.
  At both sizes the image reached all four client edges, with no white band
  around the road or scenery. The maximize button was disabled.
- `MKGP2PC_BACKEND=d3d12|d3d11|vulkan|opengl` asks Aurora for that backend
  instead of its own order. Not tried on Windows yet; `vulkan` runs under
  Wine (census.md 68).
- `MKGP2PC_ALLOW_CPU=1` accepts an adapter that is the processor (llvmpipe,
  WARP). Without it Aurora passes over those and ends at a back end that
  draws nothing.
- `MKGP2PC_SHADOW_NEAREST=1`: the kart shadow is an image the game draws
  each frame (480x480 here, every kart within 300 units in it, so about
  40x90 texels a kart on the starting grid) and samples with GX_NEAR when
  magnified. Against the cabinet the port's shadow looked clearly more
  jagged (USER 2026-11-12); no hardware filter explaining that was found
  (copy filter 0,0,21,22,21,0,0, progressive output). As a deliberate
  departure the port magnifies images copied out of the frame buffer with
  GX_LINEAR; this variable gives the game's own setting back.
  `MKGP2PC_SHOW_COPY=1` (debugging) leaves the copied image on screen
  instead of the scene.
- `MKGP2PC_PIPELINE_WAIT`: Aurora compiles the pipeline for a draw's state
  on a worker thread the first time it is seen (backends with a pipeline
  thread, D3D12 among them) and can either leave the draw out until it is
  ready or make the draw wait. Leaving out made models appear one after
  another after a scene change; waiting made every pipeline first met in a
  race a stall. The port waits only around loading (the start, and 120
  frames after the game last read 128 KB or more from the disc in one
  frame); in a running race a draw with a new pipeline is left out for the
  few frames its compilation takes. `always` waits every time, `never`
  (or the older `MKGP2PC_ASYNC_PIPELINES=1`) never. census.md section 36.
- `MKGP2PC_NO_SHADER_WAIT=1`: by default the game is held at its start until
  every pipeline of Aurora's list is compiled (title bar: "preparing
  shaders, N left"); this starts it at once. The list is the user's own
  `pipeline_cache.db` plus `initial_pipeline_cache.db` from the executable's
  folder, if there is one (`port/tools/pipeline_list.py`,
  `port/tools/pipeline_sweep.sh`; census.md section 36).
- `MKGP2PC_STALL_MS=N`: when the game's own part of a frame runs longer
  than N milliseconds (150; `0` turns it off), a second thread writes every
  thread's stack to `dumps/stall_f<retrace>/stacks.txt` and a `stall:` line
  to the log, at most 20 times a run. Says where a stall is that the
  `spike:` line cannot explain.
- `MKGP2PC_SPIKE_MS=N`: frames longer than N milliseconds get a `spike:`
  line in the log with where the time went (default 25; 0 turns it off).
  Fields: comment above `spike_log` in port/gfx/video_aurora.c, background
  in census.md section 36.
- `MKGP2PC_HITCH_LOG=1`: one `hitch:` line for every frame of a race in
  which a pipeline was compiled, texture data was uploaded, a texture object
  or a file was made, the disc was read or a heap block of 64 KB or more was
  taken. Without it there is one `race events:` line per race (census.md
  section 67).
- `MKGP2PC_DISC_WARM=0`: no reading ahead of the disc image. By default a
  thread reads the whole image once at start-up so that the system keeps it
  in its file cache, and the game's reads during a race (streamed music and
  commentary) do not wait for the drive (log line `disc: image read ahead`;
  census.md section 67).
- `MKGP2PC_NO_CACHE_CHECK=1` skips the start-up check of Aurora's two cache
  files (`dawn_cache.db`, `pipeline_cache.db` in the user directory). The
  check sets a damaged file aside as `<name>.broken`; without it Aurora runs
  the whole session without its shader cache (census.md section 36).
- `MKGP2PC_NO_SUPERVISOR=1` (Windows): the game runs in the process that
  was started, without the supervising process that restarts it on
  OSResetSystem (the test button); a reset then just ends the game.
  `MKGP2PC_RESET_SCRIPT_FILE=<path>`: the input script of the run after a
  reset (the scripts of the first run are dropped there). Both: census.md
  section 37, port/platform/runtime/reset.c.
- `MKGP2PC_CARD=0` starts the game with the baseboard DIP switch that turns
  the card service off, as all builds before this did. Input recordings
  (dumps) made by those builds need it to play back in step.
- `MKGP2PC_TRACE_CARD=1` logs every command the game sends to the unit.
- The cabinet's backup memory (time attack records, test menu settings,
  credits) is kept in `backup_ram.bin` beside the card file;
  `MKGP2PC_BACKUP_FILE=<path>` names another file, `MKGP2PC_BACKUP=0` starts
  from an empty memory every time and saves nothing, as all builds before
  this did (input recordings made by those builds need it to play back in
  step). [backup_memory.md](backup_memory.md).
- Format of the 69 bytes and a tool to decode or edit them: upstream
  `docs/wip/notes/card/` (`card_feasibility.md`, `mkgp2card.py`).

Two 32-bit MSVC processes exercised the card reader's serial interface on
Windows 10 Home (build 19045) at commit `8f2898e7`. The first process used
an absolute `MKGP2PC_CARD_FILE` pointing to a new file, dispensed a card
(`0xB0`), wrote 69 synthetic bytes (`0x53`) and ejected it (`0x80`). The
second process inserted that file with `mkgp2pc_card_insert` and read it
(`0x33`). All 69 bytes matched.

The game was tested at the same commit on Windows 10 Home 19045 with a
GeForce RTX 5070 Ti and D3D12 driver 32.0.16.1062. To repeat, build with
`port/docker/wsl-build.ps1`, set a fresh absolute card path in the launcher,
buy a card and finish the play. The game wrote a 69-byte version 2 file
after each of two races and ejected the card after the second. In a new
launcher session, insert that file at the card prompt (I, or `card` in an
input script). The game accepted the checksum and restored the name and
10 coins. The saved card's acquired-item list was empty.

To check a nonempty list, use `mkgp2card.py set` on a **copy** of the save
with `GET-ITEM-LIST[0]=1`, `GET-ITEM-LIST[37]=1` and
`GET-ITEM-LIST[104]=1`. Reload that copy in a new game. In local F9 dumps
taken after the card read and again before the race, all 105 bytes of
`g_playerData.getItem` (offset `0x121` in `card_unpack.cpp`) matched the
decoded list. Only the three selected entries were set. This compares the
game's restored inventory with the card contents.


## Cabinet link (LAN play)

Copies of the program on one LAN, or on one PC, link up like cabinets do.
Give each a different cabinet number with `MKGP2PC_PCB_ID=1..4` (on Windows
`set MKGP2PC_PCB_ID=2` before `run-gfx.cmd`); they find each other by
themselves. `MKGP2PC_LINK=0` turns the link off. Ports (UDP 29564-29568), play
between two networks (`MKGP2PC_LINK_PEERS`), the other settings, the protocol and what has been checked
so far: [cabinet_link.md](cabinet_link.md).

- `MKGP2PC_HIRES=1`: high-resolution 2D textures from the folder `hires`
  (`MKGP2PC_HIRES_DIR` names another), `F8` switches while running. The
  folder is made from the user's disc image; see
  [hires_textures.md](hires_textures.md). naari3 plays with it on Windows.

## Pause, frame step and dumps (rendering executable)

For stopping on a frame that looks wrong and handing it over:

| Key | Does |
| --- | --- |
| `P` | pause / resume (the game's frame counter stops; the picture stays) |
| `O` | while paused: advance one frame |
| `F9` | write a dump; works running or paused |
| `F10` | full speed on / off: the game's frames run as fast as the machine can, the window is given about 60 of them a second and the drawing of the others is dropped before it reaches the rendering library (`mkgp2pc_skip_draw`, `port/gfx/gx_shim.cpp`); sound runs ahead. `MKGP2PC_FAST=1` starts that way. `MKGP2PC_FAST_SHOW_HZ=N` shows N frames a second instead of 60, counted from the end of the last frame shown (2026-12-30: for test runs with a software renderer, where drawing a frame takes longer than 1/60 s and full speed then drew every frame). Presenting every frame without a limit ended inside `webgpu_dawn.dll` on Windows within seconds (2026-11-11, cause not established) |
| `Tab` | the same as `F10` while held |

A dump is a folder `dumps/<n>_f<frame>/` under the directory the executable
was started from (`MKGP2PC_DUMP_DIR` names another place; the folder is in
`.gitignore`):

- `frame.png`: the picture. Read back from Aurora's frame buffer where the
  graphics backend can (the log says "Asynchronous readback is unavailable"
  at start-up where it cannot); otherwise, on Windows, the window's own
  picture about 0.4 s later (`port/gfx/shot_win32.c`), which is the same
  frame when paused. When paused, `F9` steps the game one frame so that a
  frame is drawn for the picture. Not written on Linux without readback.
- `input.txt`: every input since the start, from the keyboard and from a
  script alike, as `<frame> <command>` lines in the `MKGP2PC_SCRIPT` syntax.
  The game keeps this record in memory for the whole session on purpose, so
  that a crash can be replayed from the start; it grows by about 1.5 MB an
  hour of driving (about 35 MB a day).
- `state.txt`: frame number, paused or not, the `MKGP2PC_*` settings.
- `frame_small.jpg`, `stacks.txt`, `memory.txt`, `mem1.bin.gz`,
  `image.bin.gz`, `symbols.txt.gz`, `gx_fifo.bin.gz`: a small copy of the
  picture, where every thread was, the game's memory, and the frame's draw
  commands. The same files (and a minidump on
  Windows) are written to `dumps/crash_<time>/` when the program dies. See
  [dumps.md](dumps.md).

Playing a dump back: `MKGP2PC_SCRIPT_FILE=<path to input.txt>` feeds the
recorded inputs at the recorded frames; add a line `<frame> pause` (or
`dump`) to stop where the dump was made. Checked on Linux: the same file
played with and without the frame limiter gives the identical picture at
frame 9000 (menus after a coin; a race has not been compared yet). What
could break it: anything the game takes from the clock rather than the
frame count. Seen so far: the same script reaches the race at different
frames on Linux without the limiter and on Windows with it, so loading
times count; two runs on the same machine with the same settings matched
(frame 9600, course introduction).

One picture is in flight at a time: a dump asked for while the previous
one's picture has not arrived yet is made on the first frame after it.

`state.txt` also lists the item shadow boards of the dumped frame (the small
textured quad the game draws under every item, `ItemObjectManager_RenderImpl`):
where each lies on a 640x480 picture according to the matrices the game
loaded, its scale and the constant alpha the game asked for (K1 is the one
that shadow uses). Comparing these lines with `frame.png` tells whether a
wrong-looking shadow is wrong in place and size or in blending. The record is
kept in `port/gfx/gx_shim.cpp` (wrappers of `GXSetProjection`,
`GXLoadPosMtxImm`, `GXSetTevKColor`, `GXCallDisplayList`).

## Sound (rendering executable)

The game's MusyX calls go to the PC target of the MusyX decompilation,
`port/extern/musyx` (github.com/AxioDL/musyx, CC0, pinned `717404d`; MusyX
2.0.2 like the game). It is built on its own, without its SDL adapter, and
`link_census.py --gfx` adds the library to the link:

    cmake -S port/extern/musyx -B build/musyx32 -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_C_COMPILER=clang -DCMAKE_C_FLAGS="-m32 -malign-double -D_Bool='unsigned long'" \
      -DMUSYX_ENABLE_SDL=OFF -DMUSYX_VERSION_PATCH=2
    cmake --build build/musyx32
    # Windows: -B build/musyx-win32 -DCMAKE_TOOLCHAIN_FILE=$PWD/port/gfx/cmake/mingw-i686.cmake
    #          -DCMAKE_C_FLAGS="-D_Bool='unsigned long'" (same options otherwise)

`-D_Bool='unsigned long'`: MusyX's `bool` is 4 bytes in the game (MWCC, C89)
and `_Bool` in a C11 build; the game tests the whole register of a result.

`port/gfx/audio_musyx.c` is the device layer: the link wraps `sndInit`, and
an SDL audio stream (32 kHz stereo) pulls from `sndPCRender`. MusyX's
critical section is tied to the game's interrupt lock. To check without a
sound device: `SDL_AUDIO_DRIVER=disk SDL_AUDIO_DISK_OUTPUT_FILE=out.raw`
(16-bit stereo, 32 kHz); `SDL_AUDIO_DRIVER=dummy` plays nothing.

State: music, commentary and sound effects play. The music and the
commentary were compared with the disc's files decoded directly, and while
the game stands still (P pause, the port's menu) the sound device stops and
goes on from where it stopped (census.md section 69).

### Check before handing out a Windows executable

`python3 port/tools/pe_check.py file.exe`. The Windows loader refuses an
image whose sections do not start at multiples of SectionAlignment ("This
app can't run on your PC", `Access is denied` from cmd); GNU ld writes such
an image without complaint when a linker script aligns an output section
to less than a page. The data layout scripts (`mwcc_data_layout.py`) align
their sections to 0x1000 for that reason (they used 32 until 2026-11-11, and
no executable built before that could start on Windows).

### Windows cross build: the exact environment (2026-11-11)

Machine: Ubuntu 24.04, clang / lld 18.1.3, cmake 3.28.3, ninja 1.11.1,
`i686-w64-mingw32-gcc` 13-win32 (mingw-w64 11.0.1, binutils 2.41.90).
Packages: `clang lld llvm cmake ninja-build python3 git zip pkg-config
gcc-mingw-w64-i686-win32 g++-mingw-w64-i686-win32 mingw-w64-i686-dev
binutils-mingw-w64-i686` (plus `gcc-multilib lib32z1-dev` for the Linux
builds; `link_census.py` reads `/usr/lib32/libc.so.6`, `libm.so.6`,
`libz.so.1` for the list of host C names on Windows too).

Sources given to Aurora's FetchContent (git clones at these tags):
fmt 12.1.0, imgui v1.91.9b-docking, SDL release-3.4.20, tracy v0.14.1,
xxHash v0.8.3, zlib-ng 2.3.3 (as `ZLIB`), libpng v1.6.58; and from the
Ubuntu 24.04 source packages: abseil 20240722.0, freetype 2.13.2, sqlite
3.45.1 (`./configure && make sqlite3.c`; the directory given holds
`sqlite3.c sqlite3.h sqlite3ext.h`).

`build/mingw-libshim`: `libDXGI.a` is a link to
`/usr/i686-w64-mingw32/lib/libdxgi.a`; `libcomsuppw.a` is
`i686-w64-mingw32-ar rcs` of one object compiled from an empty function.

(2026-11-11: two trees were configured with the same options,
`build/aurora-win32` from `port/extern/aurora` first, then
`build/pc-gfx-win/cmake` from `port/gfx`. Since 2026-12-22 there is only the
second; `link_census.py --gfx --os windows` reads Aurora's libraries, SDL's
include path and `_deps/zlib-build/libzlib.dll.a` from it.) nlohmann_json
is the one dependency still fetched from the network at configure time.

    PKG_CONFIG_LIBDIR=<empty dir> cmake -S port/gfx -B build/pc-gfx-win/cmake -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/port/gfx/cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_C_FLAGS=-msse2 \
      -DCMAKE_CXX_FLAGS="-msse2 -Wno-c++11-narrowing -femulated-tls -I$PWD/port/gfx/cmake/mingw-case" \
      -DCMAKE_EXE_LINKER_FLAGS=-L$PWD/build/mingw-libshim -DCMAKE_SHARED_LINKER_FLAGS=-L$PWD/build/mingw-libshim \
      -DFT_DISABLE_ZLIB=ON -DAURORA_ENABLE_DVD=OFF -DAURORA_ENABLE_CARD=OFF -DAURORA_ENABLE_THP=OFF \
      -DAURORA_CACHE_USE_ZSTD=OFF -DAURORA_DAWN_PROVIDER=package -DAURORA_SDL3_PROVIDER=vendor \
      -DAURORA_DAWN_PACKAGE_URL=https://github.com/naari3/mkgp2-pc/releases/download/dawn32-1155e0ed531126f33a1279afa029349651ca1c93-r2/dawn-windows-x86.tar.gz \
      -DFETCHCONTENT_SOURCE_DIR_FMT=... _IMGUI _SDL _TRACY _XXHASH _ZLIB _PNG _ABSEIL-CPP _FREETYPE _SQLITE3

MusyX for Windows: the cmake line in "Sound" with
`-DCMAKE_TOOLCHAIN_FILE=$PWD/port/gfx/cmake/mingw-i686.cmake` into
`build/musyx-win32`.

Package (no script): a folder `mkgp2-gfx-win32` with `mkgp2-gfx.exe`
(from `build/pc-gfx-win/cmake`), `SDL3.dll`, `libpng16.dll`, `libzlib1.dll`
(from `_deps/*-build` there), `webgpu_dawn.dll`, `dxcompiler.dll`,
`dxil.dll` (from the Dawn package), `run-gfx.cmd`, `KEYS.txt` (both in
`port/gfx/package`); zipped.
Run `port/tools/pe_check.py` on the exe first.
