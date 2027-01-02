#!/usr/bin/env python3
"""Builds mkgp2-gfx.exe (32-bit Windows, with rendering and sound), the
settings program and the texture maker, from the repository root.

One sequence for every host: the container of port/docker/Dockerfile (or a
Linux machine with the same packages), where port/docker/build-win32.sh
starts it, and a Windows PC, where port/windows/build.ps1 fetches the
toolchain and starts it. Steps and settings are those of docs/port/build.md
("32-bit Windows, with rendering"); this file only strings them together.

    python3 port/tools/build_win32.py [output directory]
    python3 port/tools/build_win32.py --only launcher [output directory]
    python3 port/tools/build_win32.py --only hires [output directory]

The executables and the DLLs they need end up in the output directory
(default build/pc-gfx-win/dist).
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import win_toolchain as tc  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
WINDOWS_HOST = os.name == "nt"
DIRS = ["game", "sound", "ui", "util", "resource", "triforce", "sysdolphin"]
# MKGP2PC_DAWN_URL: another place for the same archive (a file:// URL where
# release downloads are refused)
DAWN_URL = os.environ.get("MKGP2PC_DAWN_URL") or (
    "https://github.com/naari3/mkgp2-pc/releases/download/"
    "dawn32-1155e0ed531126f33a1279afa029349651ca1c93-r2/dawn-windows-x86.tar.gz")
TARGET = "i686-w64-windows-gnu"
# Windows 10, said explicitly: the default of MinGW-w64's headers depends on
# who packaged them (see WIN_VERSION in link_census.py).
WIN_VERSION = "-D_WIN32_WINNT=0x0A00"
DLLS = ("webgpu_dawn.dll", "dxcompiler.dll", "dxil.dll", "SDL3.dll", "libpng16.dll", "libzlib1.dll")
SEED = "initial_pipeline_cache.db"
# The list of the game's files and their sizes that the settings program
# compares before each start (docs/port/dist_files.md): a file that is
# missing or of another build is named there instead of the game failing.
FILES = "mkgp2-files.txt"
# What port/gfx/CMakeLists.txt links of Aurora; link_census.py reads these
# libraries (and zlib's import library, which they bring along).
AURORA_LIBS = ("aurora_core", "aurora_gx", "aurora_vi")


def path(*parts):
    """A path below the repository root, with forward slashes: CMake and the
    compilers take those on Windows too, and no quoting question arises."""
    return tc.slashes(os.path.join(ROOT, *parts))


_step = None


def step(text=None):
    """Announce the next step; says how long the one before took."""
    global _step
    now = time.monotonic()
    if _step:
        print(f"({_step[0]}: {now - _step[1]:.0f} s)", flush=True)
    _step = (text, now) if text else None
    if text:
        print(f"\n== {text}", flush=True)


def run(cmd, check=True, **kw):
    sys.stdout.flush()
    r = subprocess.run(cmd, **kw)
    if check and r.returncode != 0:
        raise SystemExit(f"failed ({r.returncode}): {' '.join(cmd[:6])} ...")
    return r.returncode


def digest(parts, files=()):
    """SHA-256 of some strings and of the contents of some files."""
    h = hashlib.sha256()
    for part in parts:
        h.update(str(part).encode() + b"\0")
    for f in files:
        with open(f, "rb") as fh:
            h.update(hashlib.sha256(fh.read()).digest())
    return h.hexdigest()


def stamp_is(stamp, value):
    try:
        with open(stamp) as f:
            return f.read() == value
    except OSError:
        return False


def configure(source, tree, args):
    """`cmake -S source -B tree args`, left out when the tree was last
    configured with the same arguments: the build step runs CMake again by
    itself whenever one of the project's CMake files changed, so a second
    explicit run only costs time (most of a minute on Windows)."""
    stamp = os.path.join(ROOT, tree, "mkgp2pc-configured.txt")
    value = digest([source, shutil.which("cmake")] + args)
    if os.path.exists(os.path.join(ROOT, tree, "build.ninja")) and stamp_is(stamp, value) and not os.environ.get("MKGP2PC_CONFIGURE"):
        print(f"{tree}: configured with these settings already (MKGP2PC_CONFIGURE=1 runs CMake anyway)", flush=True)
        return
    if os.path.exists(stamp):
        os.remove(stamp)
    run(["cmake", "-S", source, "-B", tree] + args)
    with open(stamp, "w") as f:
        f.write(value)


def unchanged(out, stamp_name, cmd, sources):
    """True when `out` was made by `cmd` from files with these contents; if
    not, the caller builds it and calls made()."""
    value = digest([out] + cmd + [subprocess.run([cmd[0], "--version"], capture_output=True, text=True).stdout], sources)
    stamp = os.path.join(ROOT, "build", "pc-gfx-win", stamp_name)
    if os.path.exists(out) and stamp_is(stamp, value):
        print(f"{os.path.basename(out)}: sources unchanged, kept", flush=True)
        return True, (stamp, value)
    try:  # (another check building the same part at once may have taken it away)
        os.remove(stamp)
    except FileNotFoundError:
        pass
    return False, (stamp, value)


def made(mark):
    os.makedirs(os.path.dirname(mark[0]), exist_ok=True)
    with open(mark[0], "w") as f:
        f.write(mark[1])


def folder_files(*parts):
    top = os.path.join(ROOT, *parts)
    return [os.path.join(top, n) for n in sorted(os.listdir(top)) if os.path.isfile(os.path.join(top, n))]


def lib_shim():
    """Library names Aurora links that MinGW-w64 spells differently or lacks."""
    extra = path("build", "mingw-libshim")
    os.makedirs(extra, exist_ok=True)
    dxgi = os.path.join(extra, "libDXGI.a")
    if not WINDOWS_HOST:      # (a file system that ignores case finds libdxgi.a by itself)
        if os.path.lexists(dxgi):
            os.remove(dxgi)
        os.symlink(tc.mingw_lib("libdxgi.a"), dxgi)
    if not os.path.exists(os.path.join(extra, "libcomsuppw.a")):
        with open(os.path.join(extra, "comsuppw.c"), "w") as f:
            f.write("void mkgp2pc_comsuppw_empty(void) {}\n")
        run(["clang", "-target", TARGET, "-c", extra + "/comsuppw.c", "-o", extra + "/comsuppw.o"])
        run([tc.tool("ar"), "rcs", extra + "/libcomsuppw.a", extra + "/comsuppw.o"])
    return extra


def aurora_args(extra):
    # -fuse-ld=bfd (Windows host): the link uses linker scripts, which only
    # GNU ld reads; a clang packaged for Windows may prefer lld.
    # -static (Windows host): GCC's runtime libraries (libgcc, winpthreads)
    # go into the DLLs built here, as with Ubuntu's toolchain; a GCC
    # packaged for Windows links its own DLLs by default, which are not
    # beside the executable (check_imports below).
    ld = " -fuse-ld=bfd -static" if WINDOWS_HOST else ""
    args = [
        "-G", "Ninja",
        "-DCMAKE_TOOLCHAIN_FILE=" + path("port", "gfx", "cmake", "mingw-i686.cmake"),
        "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
        f"-DCMAKE_C_FLAGS=-msse2 {WIN_VERSION}",
        f"-DCMAKE_CXX_FLAGS=-msse2 {WIN_VERSION} -Wno-c++11-narrowing -femulated-tls -I" + path("port", "gfx", "cmake", "mingw-case"),
        f"-DCMAKE_EXE_LINKER_FLAGS=-L{extra}{ld}", f"-DCMAKE_SHARED_LINKER_FLAGS=-L{extra}{ld}",
        "-DAURORA_ENABLE_DVD=OFF", "-DAURORA_ENABLE_CARD=OFF", "-DAURORA_ENABLE_THP=OFF",
        "-DAURORA_CACHE_USE_ZSTD=OFF", "-DFT_DISABLE_ZLIB=ON",
        "-DAURORA_SDL3_PROVIDER=vendor",
        "-DAURORA_DAWN_PROVIDER=package", "-DAURORA_DAWN_PACKAGE_URL=" + DAWN_URL,
    ]
    # Ubuntu's libz-mingw-w64-dev, which the build without graphics may need,
    # must not be found here: Aurora builds its own zlib, and libpng stops at
    # finding the other one. (Set but empty: not searched, and not found.)
    if not WINDOWS_HOST:
        args.append("-DZLIB_INCLUDE_DIR=")
    # MKGP2PC_CCACHE=1 (or the path of the program): compile through ccache.
    # For builds that start from an empty build directory every time (CI);
    # a build directory that is kept is as fast without it.
    ccache = os.environ.get("MKGP2PC_CCACHE")
    if ccache:
        ccache = shutil.which("ccache" if ccache == "1" else ccache)
        if not ccache:
            raise SystemExit("MKGP2PC_CCACHE is set, but ccache was not found")
        # (precompiled headers, which SDL uses, are files ccache cannot vouch for)
        args += ["-DCMAKE_C_COMPILER_LAUNCHER=" + tc.slashes(ccache), "-DCMAKE_CXX_COMPILER_LAUNCHER=" + tc.slashes(ccache),
                 "-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON"]
    # Where release archives cannot be downloaded (git clones still can):
    # MKGP2PC_DEPS=<dir> with clones fmt, imgui, sdl, tracy, xxhash, as in
    # build-linux32.sh; also taken from there when present (docs/port/build.md,
    # "the exact environment"): zlib (zlib-ng), png, abseil, freetype, sqlite3
    deps = os.environ.get("MKGP2PC_DEPS")
    if deps:
        for name, sub in (("FMT", "fmt"), ("IMGUI", "imgui"), ("SDL", "sdl"), ("TRACY", "tracy"), ("XXHASH", "xxhash")):
            args.append(f"-DFETCHCONTENT_SOURCE_DIR_{name}={tc.slashes(os.path.join(deps, sub))}")
        for name, sub in (("ZLIB", "zlib"), ("PNG", "png"), ("ABSEIL-CPP", "abseil"), ("FREETYPE", "freetype"), ("SQLITE3", "sqlite3")):
            if os.path.isdir(os.path.join(deps, sub)):
                args.append(f"-DFETCHCONTENT_SOURCE_DIR_{name}={tc.slashes(os.path.join(deps, sub))}")
    return args


def find_file(top, name):
    for base, _, names in os.walk(top):
        if name in names:
            return os.path.join(base, name)
    return None


def build_launcher(dist):
    """mkgp2-launcher.exe (docs/port/launcher.md): no game code and no
    library of the port goes into it, so it builds on its own in a few
    seconds."""
    src = os.path.join(ROOT, "port", "launcher")
    os.makedirs(dist, exist_ok=True)
    res = os.path.join(dist, "launcher.res")
    out = os.path.join(dist, "mkgp2-launcher.exe")
    cmd = [tc.tool("gcc"), WIN_VERSION, "-O2", "-Wall", "-Wextra", "-municode", "-mwindows", "-static",
           "-finput-charset=UTF-8", "-fexec-charset=UTF-8",
           "-o", out, os.path.join(src, "launcher.c"), res,
           "-lcomctl32", "-lcomdlg32", "-lshell32"]
    same, mark = unchanged(out, "launcher.stamp", cmd, folder_files("port", "launcher"))
    if same:
        return
    run([tc.tool("windres"), "launcher.rc", "-O", "coff", "-o", res], cwd=src)
    run(cmd)
    os.remove(res)
    made(mark)


def build_hires(dist):
    """mkgp2-hires.exe (docs/port/hires_textures.md): one source file and
    two public domain headers. Large-address-aware: 4 GB instead of 2 on
    64-bit Windows; the program also limits how many texels it works on at
    a time."""
    os.makedirs(dist, exist_ok=True)
    out = os.path.join(dist, "mkgp2-hires.exe")
    cmd = [tc.tool("g++"), WIN_VERSION, "-std=c++17", "-O2", "-msse2", "-mfpmath=sse", "-municode", "-static",
           "-Wl,--large-address-aware", "-o", out,
           os.path.join(ROOT, "port", "hires", "mkgp2_hires.cpp"), "-lurlmon"]
    same, mark = unchanged(out, "hires.stamp", cmd, folder_files("port", "hires"))
    if same:
        return
    run(cmd)
    made(mark)


# DLLs of Windows itself that the files of the output directory may import
# (what the container-built set imports); anything else has to be in the
# output directory, or the program does not start ("DLL not found").
SYSTEM_DLLS = {n.lower() for n in (
    "ADVAPI32.dll", "COMCTL32.dll", "COMDLG32.DLL", "GDI32.dll", "IMM32.DLL", "KERNEL32.dll", "OLEAUT32.dll",
    "SETUPAPI.dll", "SHELL32.dll", "USER32.dll", "VERSION.dll", "WINHTTP.dll", "WINMM.DLL", "WS2_32.dll",
    "dxgi.dll", "msvcrt.dll", "ntdll.dll", "ole32.dll", "urlmon.dll",
    # the Visual C++ runtime of the Dawn package (an MSVC build)
    "MSVCP140.dll", "MSVCP140_ATOMIC_WAIT.dll", "VCRUNTIME140.dll")}


def check_imports(dist):
    here = {n.lower() for n in os.listdir(dist)}
    bad = []
    for name in sorted(os.listdir(dist)):
        if not name.lower().endswith((".exe", ".dll")):
            continue
        out = subprocess.run([tc.tool("objdump"), "-p", os.path.join(dist, name)], capture_output=True, text=True).stdout
        imports = sorted({line.split()[-1] for line in out.splitlines() if "DLL Name:" in line}, key=str.lower)
        missing = [d for d in imports if d.lower() not in here and d.lower() not in SYSTEM_DLLS
                   and not d.lower().startswith("api-ms-win-")]
        print(f"{name}: imports {len(imports)} DLLs" + (", NOT AVAILABLE: " + " ".join(missing) if missing else ""))
        bad += [f"{name} -> {d}" for d in missing]
    if bad:
        raise SystemExit("imports of DLLs that are neither part of Windows nor in the output directory:\n  " + "\n  ".join(bad))


def merge_seed(dist):
    """The shader (pipeline) list Aurora merges at every start, so that no
    shader is compiled in the middle of play (docs/port/census.md section
    36). A list already in the output directory is merged in, not replaced:
    it may hold pipelines this one lacks."""
    have, ours = os.path.join(dist, SEED), os.path.join(ROOT, "port", "gfx", "package", SEED)
    if not os.path.exists(have):
        shutil.copy(ours, have)
    elif run([sys.executable, "-I", os.path.join(HERE, "pipeline_list.py"), "-o", have + ".new", have, ours], check=False) == 0:
        os.replace(have + ".new", have)


def write_files(dist):
    """The settings program and the texture maker are left out: the first
    reads the list, and both are built alone too (--only). So is the shader
    list, which is merged with the one already there when a build is copied
    (port/docker/wsl-build.sh) and so changes its size as it should."""
    names = ["mkgp2-gfx.exe", *DLLS]
    with open(os.path.join(dist, FILES), "w", newline="\r\n") as f:
        f.write("# mkgp2-pc files 1: size and name of each file the game needs (docs/port/dist_files.md)\n")
        for name in names:
            f.write(f"{os.path.getsize(os.path.join(dist, name))} {name}\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dist", nargs="?", default=os.path.join(ROOT, "build", "pc-gfx-win", "dist"))
    ap.add_argument("--only", choices=("launcher", "hires"), help="build just this program")
    args = ap.parse_args()
    dist = os.path.abspath(args.dist)
    os.chdir(ROOT)
    if args.only:
        {"launcher": build_launcher, "hires": build_hires}[args.only](dist)
        return 0

    extra = lib_shim()
    # Keep the host's own packages out of the build.
    os.makedirs(path("build", "win32-empty-pkgconfig"), exist_ok=True)
    os.environ["PKG_CONFIG_LIBDIR"] = path("build", "win32-empty-pkgconfig")
    # The scripts read and write sources as UTF-8 whatever the system's code page is.
    os.environ["PYTHONUTF8"] = "1"
    cmake_args = aurora_args(extra)

    # One CMake tree (port/gfx, with Aurora as a subdirectory) is built in
    # two goes: Aurora's libraries first, because link_census.py reads their
    # symbol lists, and the executable once the link inputs exist.
    step("Aurora")
    configure("port/gfx", "build/pc-gfx-win/cmake", cmake_args)
    run(["cmake", "--build", "build/pc-gfx-win/cmake", "--target"] + list(AURORA_LIBS))

    step("MusyX")
    configure("port/extern/musyx", "build/musyx-win32", [
        "-G", "Ninja", "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
        "-DCMAKE_TOOLCHAIN_FILE=" + path("port", "gfx", "cmake", "mingw-i686.cmake"),
        f'-DCMAKE_C_FLAGS=-D_Bool="unsigned long" {WIN_VERSION}',
        "-DMUSYX_ENABLE_SDL=OFF", "-DMUSYX_VERSION_PATCH=2"])
    run(["cmake", "--build", "build/musyx-win32"])

    step("Game objects")
    run([sys.executable, os.path.join(HERE, "link_census.py")] + DIRS + ["--gfx", "--os", "windows", "--link"])

    step("mkgp2-gfx.exe")
    run(["cmake", "--build", "build/pc-gfx-win/cmake", "--target", "mkgp2-gfx"])

    step("Collect")
    exe = os.path.join(ROOT, "build", "pc-gfx-win", "cmake", "mkgp2-gfx.exe")
    run([sys.executable, os.path.join(HERE, "pe_check.py"), exe])
    os.makedirs(dist, exist_ok=True)
    shutil.copy(exe, dist)
    for dll in DLLS:
        found = find_file(os.path.join(ROOT, "build", "pc-gfx-win", "cmake"), dll)
        if not found:
            raise SystemExit(f"missing: {dll}")
        shutil.copy(found, dist)
    for name in ("run-gfx.cmd", "KEYS.txt", "README.txt"):
        shutil.copy(os.path.join(ROOT, "port", "gfx", "package", name), dist)
    merge_seed(dist)
    write_files(dist)

    step("Settings program (mkgp2-launcher.exe, docs/port/launcher.md)")
    build_launcher(dist)

    step("Texture maker (mkgp2-hires.exe, docs/port/hires_textures.md)")
    build_hires(dist)
    step("Imported DLLs")
    check_imports(dist)
    step()
    for name in sorted(os.listdir(dist)):
        full = os.path.join(dist, name)
        if os.path.isfile(full):
            print(f"{os.path.getsize(full):>11}  {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
