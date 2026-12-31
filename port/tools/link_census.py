#!/usr/bin/env python3
"""Compile the decompiled sources to host objects and count what a link needs.

Second measurement after compile_census.py. Every file the host compiler
accepts is compiled to an object (32-bit little-endian, -O0, nothing is
linked or run). From the objects' symbol tables it reports

  * symbols defined more than once (per-TU copies that the matching build
    keeps apart with local scope or section tricks),
  * symbols the chosen directories use but do not define, grouped by the
    part of the original program that owns them (config/GNLJ82/symbols.txt
    and splits.txt), which is the list of SDK entry points the PC build has
    to get from Aurora, port/sdk or port/platform.

    python3 port/tools/link_census.py                 # game, sound, ui, util, resource
    python3 port/tools/link_census.py --list dolphin/gx   # undefined symbols owned by src/dolphin/gx
"""
import argparse
import glob
import collections
import concurrent.futures
import hashlib
import inspect
import json
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compile_census as cc  # noqa: E402
import source_patches  # noqa: E402
import sjis_literals  # noqa: E402
import mwcc_cxx_abi
import mwcc_byvalue
import mwcc_data_layout  # noqa: E402
import mwcc_bool  # noqa: E402
import mwcc_int_div  # noqa: E402
import mwcc_fmadd  # noqa: E402
import mwcc_fp_conv  # noqa: E402
import mwcc_memcpy  # noqa: E402
import mwcc_shift  # noqa: E402
import mwcc_struct_return  # noqa: E402
import mwcc_fifo  # noqa: E402
import win_toolchain as tc  # noqa: E402

ROOT = cc.ROOT
OUT = os.path.join(ROOT, "build", "pc-census")
DEFAULT_DIRS = ["game", "sound", "ui", "util", "resource"]
# Decompiled files the PC build does not compile because port/ replaces them
# function for function.
REPLACED = {
    "src/triforce/amexi.c",  # port/platform/triforce/baseboard.c
    # __assert and HSD_Panic, and a context saver written in PowerPC
    # assembly: port/nogfx/os_min.c
    "src/sysdolphin/baselib/debug.c",
}


DATA_OBJECTS = mwcc_data_layout.original_objects(ROOT)
# --os windows: 32-bit Windows objects (COFF, MinGW runtime). Set in main().
WIN = False
WIN_TARGET = "i686-w64-windows-gnu"
# The Windows version the port's own files are compiled for (Windows 10).
# MinGW-w64 headers hide newer functions below their default, and that
# default is a choice of whoever packaged them (Windows 10 in Ubuntu's, XP
# in the WinLibs archive of port/windows/build.ps1).
WIN_VERSION = "-D_WIN32_WINNT=0x0A00"


def aurora_tree():
    """(CMake build directory, directory of libaurora_*.a) of the Aurora
    this build links. Aurora is a subdirectory of port/gfx's CMake project,
    whose libraries are built before this script runs (build_win32.py,
    build-linux32.sh). A standalone build of port/extern/aurora in
    build/aurora-win32 or build/aurora32, as the scripts made until
    2026-12, is used when that tree has no libraries."""
    top = os.path.join(ROOT, "build", "pc-gfx-win" if WIN else "pc-gfx", "cmake")
    if os.path.exists(os.path.join(top, "aurora", "libaurora_core.a")):
        return top, os.path.join(top, "aurora")
    old = os.path.join(ROOT, "build", "aurora-win32" if WIN else "aurora32")
    return old, old


def win_zlib():
    """zlib for the Windows links (the game's own zlib calls go there). The
    rendering executable takes the import library built with Aurora (its
    libzlib1.dll goes into dist). The one without graphics takes MinGW's
    static zlib when it is there (package libz-mingw-w64-dev), so that what
    it links does not depend on whether the rendering build ran first; else
    Aurora's, and win_zlib_dll() is then copied next to it."""
    aurora = os.path.join(aurora_tree()[0], "_deps", "zlib-build", "libzlib.dll.a")
    ubuntu = "/usr/i686-w64-mingw32/lib/libz.a"
    return ubuntu if not GFX and os.path.exists(ubuntu) else aurora


def win_zlib_dll():
    """The DLL behind Aurora's zlib import library, or None."""
    dll = os.path.join(aurora_tree()[0], "_deps", "zlib-build", "libzlib1.dll")
    return dll if os.path.exists(dll) else None


# --gfx: objects for the rendering executable, which CMake links with Aurora
# (port/gfx/CMakeLists.txt). Set in main().
GFX = False
# --sanitize: the sanitizers given (clang's -fsanitize list), docs/port/sanitize.md
SAN = ""
# compiled without them: the heap allocator, whose headers and free lists sit
# in memory port/sanitize/heap_redzones.c keeps poisoned
SAN_SKIP = ("src/game/OSAlloc_Game.cpp",)
# --coverage (with --sanitize): every game function also gets a coverage guard
# (SanitizerCoverage func,trace-pc-guard); ASAN_OPTIONS=coverage=1 writes the
# functions reached to a .sancov file at exit (port/tools/coverage_report.py)
COV = False
# --valgrind: a build to run under Memcheck (port/valgrind/heap_undefined.c)
VALGRIND = False
# --lockstep: a build that runs main.dol's code beside the game's functions
# (port/lockstep/lockstep.c)
LOCKSTEP = False
SAN_WRAPPED = ("OSAllocFromHeap", "OSFreeToHeap", "OSCreateHeap", "OSDestroyHeap", "OSInitAlloc", "AcLib_Shutdown__Fv")


def san_flags(path, backend):
    """Flags of a game unit's two compiler steps in the sanitizer build: the
    front end puts in UndefinedBehaviorSanitizer's checks and marks the
    functions for AddressSanitizer (no LLVM passes yet, so that the IR the
    rewriters read has no instrumentation in it); the step from the
    rewritten IR to the object adds AddressSanitizer's. Global variables get
    no red zones: the data of the game is laid out as on the console
    (mwcc_data_layout.py), which red zones would move."""
    if not SAN or path in SAN_SKIP:
        return []
    f = ["-fsanitize=" + SAN, "-fsanitize-recover=all"]
    if not backend:
        return f + ["-Xclang", "-disable-llvm-passes"]
    return f + (["-mllvm", "-asan-globals=0"] if "address" in SAN else []) + (
        ["-fsanitize-coverage=func,trace-pc-guard"] if COV else [])
# port/nogfx files that port/gfx replaces
GFX_REPLACED = ("video_min.c", "gx_min.c")
# GX functions whose objects the game sizes differently from Aurora; the
# link sends the game's calls to port/gfx/gx_shim.cpp (ld --wrap).
GFX_WRAPPED = ("GXInitTexObj", "GXInitTexObjCI", "GXInitTexObjLOD", "GXLoadTexObj",
               "GXInitTlutObj", "GXLoadTlut", "GXSetArray", "GXInvalidateTexAll",
               "GXSetChanAmbColor", "GXSetChanMatColor",
               "GXSetProjection", "GXLoadPosMtxImm",
               # wide picture (MKGP2PC_ASPECT, gx_shim.cpp)
               "GXSetViewport", "GXSetViewportJitter", "GXSetCurrentMtx", "GXSetScissor", "GXGetScissor", "GXGetProjectionv", "GXSetProjectionv", "GXCallDisplayList", "GXSetTevKColor",
               # dropped on frames that are not shown (full speed, gx_shim.cpp)
               "GXBegin", "GXCopyTex", "GXCopyDisp",
               # copies at frame buffer sizes that are not whole multiples (gx_shim.cpp)
               "GXSetTexCopySrc",
               # the draw commands of a frame, copied for dumps (gx_shim.cpp)
               "GXDrawDone",
               "GXPosition3f32", "GXPosition3u16", "GXPosition3s16", "GXPosition3u8", "GXPosition3s8", "GXPosition2f32", "GXPosition2u16", "GXPosition2s16", "GXPosition2u8", "GXPosition2s8", "GXPosition1x16", "GXPosition1x8",
               "GXNormal3f32", "GXNormal3s16", "GXNormal3s8", "GXNormal1x16", "GXNormal1x8", "GXColor4u8", "GXColor3u8", "GXColor1u32", "GXColor1u16", "GXColor1x16", "GXColor1x8",
               "GXTexCoord2f32", "GXTexCoord2u16", "GXTexCoord2s16", "GXTexCoord2u8", "GXTexCoord2s8", "GXTexCoord1f32", "GXTexCoord1u16", "GXTexCoord1s16", "GXTexCoord1u8", "GXTexCoord1s8", "GXTexCoord1x16", "GXTexCoord1x8", "GXEnd",
               "GXCmd1u8", "GXCmd1u16", "GXCmd1u32", "GXCmd1u64", "GXParam1u8", "GXParam1u16", "GXParam1u32", "GXParam1s8", "GXParam1s16", "GXParam1s32", "GXParam1f32", "GXParam3f32", "GXParam4f32",
               "sndInit")  # port/gfx/audio_musyx.c
# Functions of the game itself that the glue wraps the same way (the
# original stays reachable as __real_<name>).
# port/gfx/gx_shim.cpp. OSAllocFromHeap is the game's own (src/game/OSAlloc_Game.c):
# vertex buffer extents are forgotten when the heap hands memory out again.
GAME_WRAPPED = ("HSD_ShadowSetSize", "Build__13CameraFrustumFffff", "OSAllocFromHeap",
                # the race HUD's draws, for its place in a wide picture (gx_shim.cpp)
                "DrawMasked__10HudManagerFUi", "DrawHud__10ItemSelectFv")


def asm_name(name):
    """A name that begins with L is an assembler-local label in COFF
    assembly text. Generated assembly defines such a symbol under a longer
    name, which win_plain_names turns back in the object."""
    return "mkgp2pc_asmL_" + name if WIN and name.startswith("L") else name


def win_plain_names(obj, asm_only=False):
    """COFF on x86 puts an underscore before every C name. Take it off again
    in the object, so that everything after this point (rename tables, linker
    scripts, generated assembly) works on the same names as the ELF build.
    Names the Windows libraries own keep theirs; the link step bridges the
    few the game uses (see win_host_bridges)."""
    out = subprocess.run(["llvm-nm", "--format=posix", obj], capture_output=True, text=True).stdout
    names = sorted({l.split()[0] for l in out.splitlines() if l.startswith("_") and len(l.split()) >= 2})
    names = [n for n in names if not n.startswith(("__imp_", "___chkstk", "__alloca", "___main"))]
    if asm_only:
        names = []
    asm = sorted({l.split()[0] for l in out.splitlines() if l.startswith("mkgp2pc_asmL_")})
    if not names and not asm:
        return
    with open(obj + ".plain", "w") as f:
        f.writelines(f"{n} {n[1:]}\n" for n in names)
        f.writelines(f"{n} {n[len('mkgp2pc_asmL_'):]}\n" for n in asm)
    subprocess.run(["llvm-objcopy", "--redefine-syms=" + obj + ".plain", obj], check=True)


def write_link_inputs(link, text):
    """Write the response file CMake links mkgp2-gfx with. The file is the
    one thing of this script the CMake project knows about (LINK_DEPENDS),
    so its time decides whether the executable is linked again: it is left
    alone when neither its text nor the contents of any file it names
    (objects, linker scripts, libraries) changed since it was written."""
    h = hashlib.sha256(text.encode())
    for tok in text.split("\n"):
        for name in (tok, tok.split(",")[-1], tok.split("=")[-1]):
            if name and not name.startswith("-") and os.path.isfile(name):
                h.update((file_hash(name) or "").encode())
                break
    stamp, digest = link + ".sha256", h.hexdigest()
    same = False
    if os.path.exists(link) and os.path.exists(stamp):
        with open(stamp) as f:
            same = f.read() == digest
    if not same:
        with open(link, "w") as f:
            f.write(text)
        with open(stamp, "w") as f:
            f.write(digest)
    print(f"link inputs for CMake: {os.path.relpath(link, ROOT)}" + (" (unchanged: nothing to link again)" if same else ""))


def win_manifest():
    """The object with port/windows/game.manifest: the program's text of the
    `A` functions, fopen and getenv is UTF-8 whatever the system's code page
    is, so a disc image or a folder may have any name (docs/port/launcher.md,
    "Names of files and folders")."""
    src, out = os.path.join(ROOT, "port", "windows"), os.path.join(OUT, "game_manifest.o")
    subprocess.run([tc.tool("windres"), "game.rc", "-O", "coff", "-o", os.path.abspath(out)], cwd=src, check=True)
    return out


def link_gfx_windows(stubs, thunks, cxxrt, replaced, aurora_fns, aurora_data, port_objs, objs, defsyms, script, bss_ld, game_defined):
    """Objects and link inputs of the rendering executable for 32-bit
    Windows. The game's and the port's objects have plain names; Aurora's
    libraries and everything CMake compiles have the COFF underscore. The
    linker's --wrap is not used: the game reaches a wrapped function through
    a jump to the glue's __wrap_ function, and __real_ is a jump to Aurora's."""
    wrapped = set(GFX_WRAPPED)
    data = sorted(n for n in replaced if n in aurora_data)
    # the glue, compiled here so that its names can be matched to both sides
    out = tc.run_batched(["llvm-nm", "-g", "--defined-only", "--format=posix"], port_objs)
    plain = game_defined | {l.split()[0] for l in out.splitlines() if len(l.split()) >= 2}
    glue_objs, glue_def = [], set()
    # SDL's headers (Aurora's event API shows them): where the Aurora build has them
    sdl_inc = []
    atop = aurora_tree()[0]
    cache = os.path.join(atop, "CMakeCache.txt")
    for line in open(cache) if os.path.exists(cache) else []:
        m = re.match(r"(SDL_SOURCE_DIR|sdl_SOURCE_DIR|FETCHCONTENT_SOURCE_DIR_SDL)\w*:\w+=(.+)", line)
        if m and os.path.isdir(os.path.join(m.group(2), "include")):
            sdl_inc = [os.path.join(m.group(2), "include")]
    if not sdl_inc:
        # FetchContent downloaded SDL itself (no FETCHCONTENT_SOURCE_DIR_SDL given)
        fetched = os.path.join(atop, "_deps", "sdl-src", "include")
        if os.path.isdir(fetched):
            sdl_inc = [fetched]
    # Dear ImGui's headers (port_ui.cpp and debug_overlay.cpp draw with it):
    # found the same way; the settings are those Aurora builds ImGui with
    imgui_inc = []
    for line in open(cache) if os.path.exists(cache) else []:
        m = re.match(r"(imgui_SOURCE_DIR|FETCHCONTENT_SOURCE_DIR_IMGUI)\w*:\w+=(.+)", line)
        if m and os.path.exists(os.path.join(m.group(2), "imgui.h")):
            imgui_inc = [m.group(2)]
    if not imgui_inc:
        fetched = os.path.join(atop, "_deps", "imgui-src")
        if os.path.exists(os.path.join(fetched, "imgui.h")):
            imgui_inc = [fetched]
    aurora = os.path.join(ROOT, "port", "extern", "aurora")
    # (needs Dawn's headers: CMake compiles it)
    glue_srcs = [s for s in sorted(glob.glob(os.path.join(ROOT, "port", "gfx", "*.c*"))) if not os.path.basename(s).startswith("dawn_")]

    def glue_compile(src):
        o = os.path.join(OUT, "gfx__" + os.path.basename(src) + ".o")
        cxx = src.endswith(".cpp")
        return cached_cc(["clang++" if cxx else "clang", "-target", WIN_TARGET, WIN_VERSION, "-femulated-tls", "-O2", "-g", "-fno-omit-frame-pointer", "-msse2", "-c", src, "-o", o,
                            "-DAURORA", "-DAURORA_ENABLE_GX", "-DTARGET_PC=1", "-I" + os.path.join(aurora, "include"),
                            "-I" + os.path.join(ROOT, "port", "platform", "include"),
                            '-DIMGUI_USER_CONFIG="aurora/imgui_config.h"']
                           + ["-I" + d for d in sdl_inc + imgui_inc]
                           + (["-std=gnu++20", "-femulated-tls"] if cxx else []), src, o)
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
        glue_runs = list(ex.map(glue_compile, glue_srcs))
    for src, r in zip(glue_srcs, glue_runs):
        o = os.path.join(OUT, "gfx__" + os.path.basename(src) + ".o")
        if r.returncode != 0:
            print(r.stderr[:3000])
            return 1
        out = subprocess.run(["llvm-nm", "-g", "--format=posix", o], capture_output=True, text=True).stdout
        with open(o + ".plain", "w") as f:
            for line in out.splitlines():
                q = line.split()
                if len(q) < 2 or not q[0].startswith("_"):
                    continue
                n = q[0][1:]
                if n.startswith(("__wrap_", "__real_")) or n.startswith("_Z"):
                    continue
                if q[1] != "U":
                    glue_def.add(n)
                if q[1] != "U" or n in plain:
                    f.write(f"{q[0]} {n}\n")
        subprocess.run(["llvm-objcopy", "--redefine-syms=" + o + ".plain", o], check=True)
        glue_objs.append(o)
    # references between the glue files themselves (one file's function
    # called from another) follow the definitions to the plain names
    for o in glue_objs:
        out = subprocess.run(["llvm-nm", "-g", "-u", "--format=posix", o], capture_output=True, text=True).stdout
        cross = [l.split()[0] for l in out.splitlines() if l.split() and l.split()[0].startswith("_") and l.split()[0][1:] in glue_def]
        if cross:
            with open(o + ".plain2", "w") as f:
                f.writelines(f"{n} {n[1:]}\n" for n in cross)
            subprocess.run(["llvm-objcopy", "--redefine-syms=" + o + ".plain2", o], check=True)
    with open(stubs, "a") as f:
        def jump(name, to):
            f.write(f'__asm__(".text\\n.globl {name}\\n{name}: jmp {to}\\n");\n')
        for n in cxxrt:
            jump(n, "_" + n)
        for n in sorted(n for n in replaced if n in aurora_fns and n not in wrapped and n not in glue_def):
            jump(n, "_" + n)
        for n in sorted(wrapped):
            jump(n, "___wrap_" + n)
            jump("___real_" + n, "_" + n)
        # a wrapped function of the game: its own object gets the definition
        # renamed, callers elsewhere reach the wrapper under the old name
        # (one listing for all of them: each rename touches its own name only)
        listing = [l.split() for l in tc.run_batched(["llvm-nm", "-g", "--defined-only", "--format=posix", "-A"], objs, 400).splitlines()]
        for n in GAME_WRAPPED:
            real = "mkgp2pc_real_" + n
            for q in listing:
                if len(q) >= 2 and q[1] == n:
                    subprocess.run(["llvm-objcopy", f"--redefine-sym={n}={real}", q[0].rstrip(":")], check=True)
            jump(n, "___wrap_" + n)
            jump("___real_" + n, real)
        jump("_main", "___wrap_main")
        jump("___real_main", "main")
    gen = list(glue_objs) + [win_manifest()]
    for src in (stubs, thunks):
        o = src[:-2] + ".o"
        r = cached_cc(["clang", "-target", WIN_TARGET, "-femulated-tls", "-O0", "-g", "-fcommon", "-c", src, "-o", o], src, o)
        if r.returncode != 0:
            print(r.stderr[:2000])
            return 1
        win_plain_names(o, asm_only=True)
        gen.append(o)
    link = os.path.join(OUT, "gfx_link.rsp")
    write_link_inputs(link, tc.slashes("\n".join(["-static", "-fcommon", "-Wl,--large-address-aware", "-Wl,--disable-dynamicbase", "-Wl,-T," + script, "-Wl,-T," + bss_ld]
                          + gen + port_objs + objs + defsyms + [f"-Wl,--defsym,{n}=_{n}" for n in data]
                          + [os.path.join(ROOT, "build", "musyx-win32", "libmusyxRD.a")] + ([win_zlib()] if os.path.exists(win_zlib()) else []) + ["-lwinpthread", "-lws2_32", "-lwinhttp", "-Wl,--allow-multiple-definition"]) + "\n"))
    return 0


def win_bss_sizes(objs):
    """COFF symbols carry no size. A common symbol's value is its size; an
    object in .bss reaches up to the next symbol of that section."""
    sizes = {}

    # Kept in one file for all objects, for as long as an object's contents
    # stay the same.
    memo_file = os.path.join(OUT, "bss_sizes.json")
    memo = {}
    if UNIT_CACHE:
        try:
            with open(memo_file, encoding="utf-8") as f:
                m = json.load(f)
            if m.get("format") == CACHE_FORMAT:
                memo = m["objects"]
        except (OSError, ValueError, KeyError):
            pass
    fresh = {}

    def kept(obj):
        got = memo.get(os.path.basename(obj))
        if got and got[0] == file_hash(obj):
            fresh[os.path.basename(obj)] = got
            return got[1]
        return None

    def one(obj):
        local = sizes_of(obj)
        fresh[os.path.basename(obj)] = [file_hash(obj), local]
        return local

    def sizes_of(obj):
        out = subprocess.run([tc.tool("objdump"), "-h", "-t", obj], capture_output=True, text=True).stdout
        bss, bss_size, syms, local = None, 0, [], {}
        for line in out.splitlines():
            m = re.match(r"\s*(\d+) \.bss\s+([0-9a-f]+) ", line)
            if m:
                bss, bss_size = int(m.group(1)) + 1, int(m.group(2), 16)
                continue
            m = re.match(r"\[\s*\d+\]\(sec\s*(-?\d+)\)\(fl 0x\w+\)\(ty\s+\w+\)\(scl\s+(\d+)\) \(nx \d+\) 0x([0-9a-f]+) (\S+)", line)
            if not m:
                continue
            sec, scl, val, name = int(m.group(1)), int(m.group(2)), int(m.group(3), 16), m.group(4)
            if sec == 0 and scl == 2 and val:
                local[name] = val
            elif bss is not None and sec == bss and name != ".bss":
                syms.append((val, name, scl))
        syms.sort()
        for i, (val, name, scl) in enumerate(syms):
            end = next((v for v, _, _ in syms[i + 1:] if v > val), bss_size)
            if scl == 2:
                local[name] = end - val
        return local
    for local in fast_or_pool(kept, one, objs):
        for n, z in local.items():
            sizes[n] = max(sizes.get(n, 0), z)
    with open(memo_file + ".tmp", "w", encoding="utf-8") as f:
        json.dump({"format": CACHE_FORMAT, "objects": fresh}, f)
    os.replace(memo_file + ".tmp", memo_file)
    return sizes


_WIN_LINKAGE = re.compile(r"^((?:define|@[\w.$\"]+ =) [^\n]*?)\b(?:linkonce_odr|weak_odr|linkonce|weak) ", re.M)
_WIN_COMDAT = re.compile(r"^\$[^\n]* = comdat [a-z]+\n|,? comdat(?:\(\$[^)\n]*\))?(?=[ ,\n{])", re.M)


_WIN_PRINTF = re.compile(r"@(v?sn?printf)\(")


def win_ir(text):
    """Three differences of 32-bit Windows objects taken out again:

    Member functions take `this` in ecx there; the decompiled code calls many
    of them through plain C declarations, so every function uses the C
    convention.

    An inline function is a COMDAT section, and the linker keeps one such
    section per section name, whatever its symbol is called by then. The
    rename tables are per unit (the same inline destructor is `dtor_X` in
    one unit and keeps its C++ name in the next), so one copy would survive
    under one of the names only. They become ordinary definitions; the link
    takes the first of each name (--allow-multiple-definition), which is how
    the weak symbols of the ELF build behave.

    sprintf and its family come from msvcrt.dll, which rounds a number that
    ends in an exact 5 away from zero ("%05.1f" of 6.25: 006.3). MSL and the
    Linux C library round it to even (006.2), and so do MinGW's own."""
    text = text.replace(" x86_thiscallcc ", " ")
    text = _WIN_PRINTF.sub(r"@__mingw_\1(", text)
    text = _WIN_COMDAT.sub("", text)
    return _WIN_LINKAGE.sub(r"\1", text)


# The unit cache. Compiling the game's units is most of what this script
# does, and between two builds almost none of them change. Next to each
# object `X.o` are kept
#
#   X.o.unit       the object as compile_unit() left it (the steps after the
#                  compile rename symbols in X.o itself, so X.o cannot be
#                  compiled "on top of")
#   X.o.unit.json  what it was made from: a key (compiler, target, flags, the
#                  scripts that rewrite the IR, the unit's patch) and the
#                  SHA-256 of every file the compiler read, headers included
#                  (its own list, -MD)
#
# A unit is compiled again when the key or any of those files differs;
# contents are compared, not times, so a fresh checkout or a restored copy of
# the directory is as good as the one that was built. MKGP2PC_NO_UNIT_CACHE=1
# (or --no-cache) compiles everything once more. docs/port/build.md, "What is
# rebuilt".
CACHE_FORMAT = "1"
UNIT_CACHE = not os.environ.get("MKGP2PC_NO_UNIT_CACHE")
_hashes = {}
_tools_key = {}
SYMBOLS = os.path.join(ROOT, "config", "GNLJ82", "symbols.txt")


def file_hash(path):
    """SHA-256 of a file's contents, None when it cannot be read."""
    try:
        st = os.stat(path)
        k = (path, st.st_mtime_ns, st.st_size)
        if k not in _hashes:
            with open(path, "rb") as f:
                _hashes[k] = hashlib.sha256(f.read()).hexdigest()
        return _hashes[k]
    except OSError:
        return None


SJIS_OVERLAY = None


def tools_key(target):
    """Everything that decides a unit's object besides the unit: the
    compiler, the target, the modules that prepare the source and rewrite
    the IR, and the functions of this file that do the compiling. (The rest
    of this file works on the objects afterwards and is not part of it.)"""
    k = (target, WIN, GFX)
    if k not in _tools_key:
        h = hashlib.sha256()
        version = subprocess.run(["clang", "--version"], capture_output=True, text=True).stdout
        tools = ""
        if WIN:   # win_plain_names
            tools = "".join(subprocess.run([t, "--version"], capture_output=True, text=True).stdout for t in ("llvm-nm", "llvm-objcopy"))
        for part in (CACHE_FORMAT, version, tools, repr(k), cc.COMPAT, OUT, file_hash(SYMBOLS) or "",
                     file_hash(os.path.join(ROOT, "config", "GNLJ82", "splits.txt")) or "",
                     file_hash(os.path.join(ROOT, "tools", "extab_user_renames.json")) or "",
                     _WIN_LINKAGE.pattern, _WIN_COMDAT.pattern, _WIN_PRINTF.pattern):
            h.update(part.encode() + b"\0")
        for mod in (cc, source_patches, sjis_literals, mwcc_cxx_abi, mwcc_byvalue, mwcc_data_layout,
                    mwcc_int_div, mwcc_shift, mwcc_bool, mwcc_fmadd, mwcc_fp_conv, mwcc_struct_return, mwcc_fifo, mwcc_memcpy, tc):
            h.update((file_hash(mod.__file__) or "").encode() + b"\0")
        for fn in (compile_unit, win_ir, win_plain_names, asm_name):
            h.update(inspect.getsource(fn).encode() + b"\0")
        _tools_key[k] = h.hexdigest()
    return _tools_key[k]


def unit_key(path, target):
    patch = source_patches.patch_for(path)
    parts = [tools_key(target), path, json.dumps(cc.base_flags(path) + san_flags(path, False)),
             str(path in cc.configure_lang_cxx()), (file_hash(patch) or "") if patch else "no patch",
             source_patches.replaced_key(path)]
    return hashlib.sha256("\0".join(parts).encode()).hexdigest()


def depfile_inputs(dep):
    """The files named after the colon of a Make dependency file."""
    text = open(dep, encoding="utf-8", errors="surrogateescape").read()
    text = text.replace("\\\r\n", " ").replace("\\\n", " ")
    text = text.split(": ", 1)[1] if ": " in text else ""
    out, cur, i = [], "", 0
    while i < len(text):
        c = text[i]
        if c == "\\" and text[i + 1:i + 2] in (" ", "#"):
            cur += text[i + 1]
            i += 2
            continue
        if c == "$" and text[i + 1:i + 2] == "$":
            cur += "$"
            i += 2
            continue
        if c.isspace():
            if cur:
                out.append(cur)
            cur = ""
        else:
            cur += c
        i += 1
    if cur:
        out.append(cur)
    return out


def _same_file(a):
    return os.path.normcase(os.path.normpath(os.path.join(ROOT, a)))


def cache_restore(obj, key, with_ir=True):
    """Put the kept object of an unchanged unit back; False when the unit
    has to be compiled. `with_ir`: the unit's .ll (read again by
    cxx_renames) has to be there too."""
    try:
        with open(obj + ".unit.json", encoding="utf-8") as f:
            m = json.load(f)
    except (OSError, ValueError):
        return False
    if m.get("key") != key or not os.path.exists(obj + ".unit") or (with_ir and not os.path.exists(obj[:-2] + ".ll")):
        return False
    for name, h in m.get("inputs", []):
        if file_hash(os.path.join(ROOT, name)) != h:
            return False
    shutil.copyfile(obj + ".unit", obj)
    return True


def cache_forget(obj):
    for f in (obj + ".unit.json", obj + ".unit"):
        if os.path.exists(f):
            os.remove(f)


def cache_keep(obj, key, path, dep, generated):
    """Remember a freshly compiled object and what it was made from."""
    made = {_same_file(g) for g in generated}
    names = [path] + [n for n in depfile_inputs(dep) if _same_file(n) not in made and _same_file(n) != _same_file(path)]
    inputs = []
    for name in names:
        h = file_hash(os.path.join(ROOT, name))
        if h is None:
            return   # something the compiler read is gone already: nothing to compare with next time
        inputs.append([name, h])
    shutil.copyfile(obj, obj + ".unit")
    with open(obj + ".unit.json.tmp", "w", encoding="utf-8") as f:
        json.dump({"key": key, "inputs": inputs}, f)
    os.replace(obj + ".unit.json.tmp", obj + ".unit.json")


def fast_or_pool(fast, slow, items):
    """One result per item, in order: `fast(item)` in this thread, and for
    the items where that answers None, `slow(item)` in a thread pool. The
    fast case is reading what an earlier run kept, which is short Python
    work that threads only slow down; the slow case starts programs."""
    results = [fast(i) for i in items]
    rest = [n for n, r in enumerate(results) if r is None]
    if rest:
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
            for n, r in zip(rest, ex.map(lambda n: slow(items[n]), rest)):
                results[n] = r
    return results


class _Kept:
    """What cached_cc() answers for a compile that was not needed."""
    returncode, stdout, stderr = 0, "", ""


_versions = {}


def tool_version(name):
    if name not in _versions:
        _versions[name] = subprocess.run([name, "--version"], capture_output=True, text=True).stdout
    return _versions[name]


def build_id():
    """The commit checked out (12 hex digits), from .git without the git
    program; `unknown` without one. MKGP2PC_BUILD_ID says it instead."""
    if os.environ.get("MKGP2PC_BUILD_ID"):
        return re.sub(r"[^0-9A-Za-z._+-]", "", os.environ["MKGP2PC_BUILD_ID"])[:15] or "unknown"
    try:
        git = os.path.join(ROOT, ".git")
        if os.path.isfile(git):  # a worktree: "gitdir: <path>"
            git = os.path.join(ROOT, open(git).read().split(":", 1)[1].strip())
        common = git
        if os.path.isfile(os.path.join(git, "commondir")):
            common = os.path.join(git, open(os.path.join(git, "commondir")).read().strip())
        head = open(os.path.join(git, "HEAD")).read().strip()
        if head.startswith("ref: "):
            ref = head[5:]
            path = os.path.join(common, ref)
            if os.path.exists(path):
                head = open(path).read().strip()
            else:
                head = ""
                for line in open(os.path.join(common, "packed-refs")):
                    if line.rstrip().endswith(" " + ref):
                        head = line.split()[0]
        if re.fullmatch(r"[0-9a-f]{40}", head):
            return head[:12]
    except (OSError, IndexError):
        pass
    return "unknown"


def cached_cc(cmd, src, obj):
    """Run the compile command `cmd` (source `src`, output `obj`) the way
    subprocess.run does, unless the same command already made `obj` from
    the same files: the port's own sources and the generated stubs get the
    unit cache too. The object is a fresh copy either way, because later
    steps rename symbols in it."""
    key = hashlib.sha256("\0".join([CACHE_FORMAT, tool_version(cmd[0])] + cmd).encode()).hexdigest()
    if UNIT_CACHE and cache_restore(obj, key, with_ir=False):
        return _Kept
    cache_forget(obj)
    dep = obj + ".d"
    if os.path.exists(dep):
        os.remove(dep)
    r = subprocess.run(cmd + ["-MD", "-MF", dep], capture_output=True, text=True)
    if r.returncode == 0 and os.path.exists(dep):
        cache_keep(obj, key, src, dep, [])
    return r


# What unsuffix_objects() and cxx_renames() do to a unit's object is decided
# by the object itself and by the lines of the two rename tables that apply
# to it. `X.o.post` is the object after both, `X.o.post.json` what it was
# made from: the hash of the object and of the `_pN` table (`k1`), the
# symbol listings the steps read (`nm`, `dem`), and the hash of the unit's
# C++ rename lines. With the same `k1` the listings are reused; when the
# lines computed from them are the same too, `X.o.post` is copied and no
# tool runs at all.
POST = {}   # object -> {"k1", "memo" (the json, or None), "pending" (still to be un-suffixed), "keep"}


# The C library's maths, from the repo's own sources (gekko_math.h).
MSL_MATH = ("k_sin k_cos k_tan e_rem_pio2 k_rem_pio2 s_sin s_cos s_tan s_atan e_atan2 w_atan2 e_acos w_acos e_asin w_asin "
            "e_fmod w_fmod e_exp w_exp e_log w_log e_pow w_pow s_floor s_ldexp s_copysign s_frexp").split()
# double operations that round to double, not to the x87's 64 bits
SSE_MATH = ["-msse2", "-mfpmath=sse", "-O2", "-fno-builtin"]


def compile_msl_math(name, hostcc):
    """src/MSL_C/math/NAME.c for the host, with the console's results: clang
    marks a multiplication that MWCC fuses with the addition behind it
    (-ffp-contract=on: within one expression) as llvm.fmuladd, which the i386
    would carry out as two operations; here it becomes a call of the port's
    exact mkgp2pc_fmadd. Returns the object, or the compiler's messages."""
    path = f"src/MSL_C/math/{name}.c"
    base = os.path.join(OUT, "msl_math__" + name)
    src = os.path.join(ROOT, path)
    if source_patches.patched_source(path, base + ".patched.c"):
        src = base + ".patched.c"
    cmd = ["clang"] + hostcc + SSE_MATH + ["-ffp-contract=on", "-w", "-g", "-S", "-emit-llvm", src, "-o", base + ".ll",
           "-I" + os.path.join(ROOT, "include", "MSL_C"), "-I" + os.path.join(ROOT, "src", "MSL_C", "math"),
           "-include", os.path.join(ROOT, "port", "compat", "msl_math.h")]
    r = cached_cc(cmd, src, base + ".ll")
    if r.returncode != 0:
        return None, r.stderr
    text = open(base + ".ll").read().replace("@llvm.fmuladd.f64(", "@mkgp2pc_fmadd(")
    # inline functions of the MSL headers (fabs, sqrt): this file's own
    text = re.sub(r'^define dso_local (?=[^@\n]*@(?!mkgp2pc_))', "define internal ", text, flags=re.M)
    with open(base + ".host.ll", "w") as f:
        f.write(text)
    r = subprocess.run(["clang"] + hostcc + SSE_MATH + ["-w", "-c", base + ".host.ll", "-o", base + ".o"],
                       capture_output=True, text=True)
    return (base + ".o", "") if r.returncode == 0 else (None, r.stderr)


def ensure_unsuffixed(obj):
    st = POST.get(obj)
    if st and st["pending"]:
        subprocess.run(["llvm-objcopy", "--redefine-syms=" + os.path.join(OUT, "unsuffix.syms"), obj], check=True)
        st["pending"] = False


def post_keep(obj, st, counts, ctx):
    """Write down what rename() in cxx_renames() did (st["made"])."""
    made = st.get("made") if st else None
    if not made or not st["keep"]:
        return
    if made.pop("copy"):
        shutil.copyfile(obj, obj + ".post")
    made.update(k1=st["k1"], ctx=ctx, counts=list(counts))
    with open(obj + ".post.json.tmp", "w", encoding="utf-8") as f:
        json.dump(made, f)
    os.replace(obj + ".post.json.tmp", obj + ".post.json")


COMPILED = []   # units compiled in this run (the others came from the cache)


def restore_one(path, target):
    """(path, object) when the unit's kept object could be put back, else None."""
    obj = os.path.join(OUT, path.replace("/", "__") + ".o")
    if UNIT_CACHE and cache_restore(obj, unit_key(path, target)):
        return path, obj
    return None


def compile_one(path, target):
    obj = os.path.join(OUT, path.replace("/", "__") + ".o")
    key = unit_key(path, target)
    cache_forget(obj)
    COMPILED.append(path)
    dep, generated = obj[:-2] + ".d", []
    if os.path.exists(dep):
        os.remove(dep)
    result = compile_unit(path, target, obj, dep, generated)
    if result[1] and os.path.exists(dep):
        cache_keep(obj, key, path, dep, generated)
    return result


def compile_unit(path, target, obj, dep, generated):
    """Compile one unit to `obj`. `dep` receives the compiler's list of the
    files it read; the copies of the source written here on the way are
    added to `generated`."""
    # -fshort-wchar: the game's wchar_t has 16 bits (card names, panel
    # labels); with the host's 32 the structs that hold such text grow and
    # no longer fit the sizes other units allocate for them.
    # C-linkage inline functions (C++): MWCC emits an inline function whose
    # address the unit's exception tables take, and other units call those
    # by name (ReleaseResource__Fi in SpriteHandle.cpp). A host compiler drops an
    # inline function its own unit does not use (clang has no
    # -fkeep-inline-functions), so the unit is compiled through a wrapper
    # that takes their addresses.
    # -fkeep-persistent-storage-variables: MWCC emits a static object nothing
    # in the unit uses, and the matching build can give it a global name
    # (`sGlyphTable` of include/game/GlyphTable.h was `g_glyphTable` in
    # TextRenderer_Draw.cpp, which other units read, until 2026-12-28); a
    # host compiler drops it without this.
    # -fno-auto-import (Windows): without it every reference to data defined
    # in another unit goes through a `.refptr.<name>` pointer, a COMDAT the
    # linker keeps once per name. The name is the one the compiler saw, so
    # after the per-unit renames two different classes called DemoScene
    # shared one `.refptr.__ZTV9DemoScene` and one of them was constructed
    # with the other's vtable (census section 26).
    cmd = ["clang", "-target", target, "-c", "-O0", "-g", "-fno-exceptions", "-fno-rtti", "-fcommon", "-fshort-wchar", "-fkeep-static-consts", "-fkeep-persistent-storage-variables"] + (["-mno-ms-bitfields", "-fpcc-struct-return", "-fno-auto-import"] if WIN else ["-malign-double"]) + mwcc_fmadd.FLAGS + (["-fpatchable-function-entry=5"] if LOCKSTEP else []) + (["-DMKGP2PC_GFX"] if GFX else []) + cc.base_flags(path)[1:] + san_flags(path, False)
    if SJIS_OVERLAY:
        cmd += ["-ivfsoverlay", SJIS_OVERLAY]
    # port-side corrections (port/tools/source_patches.py): the unit is
    # compiled from a patched copy; its own folder stays on the include path
    src_abs = os.path.join(ROOT, path)
    c_in = path
    patched = obj[:-2] + ".patched" + os.path.splitext(path)[1]
    if source_patches.patched_source(path, patched):
        src_abs = c_in = patched
        generated.append(patched)
        cmd += ["-I", os.path.dirname(os.path.join(ROOT, path)), "-I", ROOT]  # (ROOT: "port/patches/parts/...")
    # Shift-JIS literals (port/tools/sjis_literals.py): the matching build
    # converts each file to Shift-JIS before MWCC sees it; here the text of
    # the literals is converted, after the patches, into one more copy
    sjis = obj[:-2] + ".sjis" + os.path.splitext(path)[1]
    if sjis_literals.converted_source(path, src_abs, sjis):
        if c_in == path:
            cmd += ["-I", os.path.dirname(os.path.join(ROOT, path))]
        src_abs = c_in = sjis
        generated.append(sjis)
    src_in = c_in
    if path.endswith(".cpp"):
        keep = sorted(set(re.findall(r'^extern "C" inline [\w \*]+?\b(\w+)\(', open(os.path.join(ROOT, path), encoding="utf-8", errors="replace").read(), re.M)))
        if keep:
            wrap = obj[:-2] + ".keep.cpp"
            with open(wrap, "w") as f:
                f.write(f'#include "{tc.slashes(src_abs)}"\n')
                for i, n in enumerate(keep):
                    f.write(f"static void *const mkgp2pc_keep_{i} __attribute__((used)) = (void *)&{n};\n")
            src_in = wrap
            generated.append(wrap)
    cmd += ["-include", cc.COMPAT]
    cxx = cc.is_cxx(path, target)
    # -Dinline=: in C, MWCC also emits an `inline` function as an ordinary
    # one where it is called without being inlined. C99 leaves the caller of
    # a plain `inline` function without a definition, GNU89 the caller of an
    # `extern inline` one, and the sources use both spellings.
    cmd += ["-x", "c++", "-std=gnu++98"] if cxx else ["-x", "c", "-std=gnu99", "-Dinline=", "-Wno-error=implicit-function-declaration", "-Wno-error=implicit-int", "-Wno-error=int-conversion", "-Wno-error=incompatible-pointer-types"]
    # -MD -MF: the list of files read, for the unit cache
    cmd += ["-MD", "-MF", dep]
    if cxx:
        # C++: through LLVM IR, rewritten to MWCC's vtable conventions
        # (port/tools/mwcc_cxx_abi.py, docs/port/census.md section 13)
        ll = obj[:-2] + ".ll"
        # -fno-strict-return: a function declared with a result that runs off
        # its end returns whatever is in the register, as on the console; the
        # default in C++ is a trap instruction there (card_pack__FP10PlayerDataPUci does this).
        irflags = ["-S", "-emit-llvm", "-fstandalone-debug", "-fno-discard-value-names", "-flto", "-fwhole-program-vtables",
                   "-fno-strict-return"]
        r = subprocess.run([c for c in cmd if c != "-c"] + irflags + [src_in, "-o", ll], cwd=ROOT, capture_output=True, text=True, errors="replace")
        if r.returncode != 0 and "with exceptions disabled" in r.stderr:
            # the few units that throw or catch (also through headers) are
            # compiled with exceptions on; the host C++ runtime unwinds
            cmd = ["-fexceptions" if c == "-fno-exceptions" else c for c in cmd]
            r = subprocess.run([c for c in cmd if c != "-c"] + irflags + [src_in, "-o", ll], cwd=ROOT, capture_output=True, text=True, errors="replace")
        if r.returncode != 0 and "requires -frtti" in r.stderr:
            # a unit that spells a cast `dynamic_cast<T *>`: compiled with
            # RTTI on; the cast itself goes to the port's runtime
            # (mwcc_cxx_abi.py, mkgp2pc_dynamic_cast)
            cmd = ["-frtti" if c == "-fno-rtti" else c for c in cmd]
            r = subprocess.run([c for c in cmd if c != "-c"] + irflags + [src_in, "-o", ll], cwd=ROOT, capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            with open(obj[:-2] + ".abi-error", "w") as f:
                f.write(r.stderr)
            return path, None
        if os.path.exists(obj[:-2] + ".abi-error"):
            os.remove(obj[:-2] + ".abi-error")
        notes = []
        if os.path.exists(obj[:-2] + ".abi-notes"):
            os.remove(obj[:-2] + ".abi-notes")
        read_ll = lambda: open(ll, encoding="utf-8", errors="surrogateescape").read()
        text, _ = mwcc_cxx_abi.rewrite(read_ll(), notes.append)
        if any(n.startswith("no debug info for") for n in notes):
            # a class the unit only calls through (`GetPlayer(0)->IsPressed(..)`,
            # no variable of the type) has no description, and without one the
            # calls would go to the slot after the right one: ask for the
            # descriptions of unused types as well (slower, so only then)
            del notes[:]
            subprocess.run([c for c in cmd if c != "-c"] + irflags + ["-fno-eliminate-unused-debug-types", src_in, "-o", ll], cwd=ROOT, check=True, capture_output=True)
            text, _ = mwcc_cxx_abi.rewrite(read_ll(), notes.append)
            missing = [n for n in notes if n.startswith("no debug info for")]
            if missing:
                with open(obj[:-2] + ".abi-error", "w") as f:
                    f.write("\n".join(missing) + "\n")
                return path, None
        text, _ = mwcc_data_layout.rewrite(text, DATA_OBJECTS, mwcc_data_layout.unit_ranges(ROOT).get(path.replace(os.sep, "/"), ()),
                                        mwcc_data_layout.unit_renames(ROOT, path.replace(os.sep, "/")))
        text, _ = mwcc_int_div.rewrite(text)
        text, _ = mwcc_shift.rewrite(text)
        text, _ = mwcc_bool.rewrite(text)
        text, _ = mwcc_fp_conv.rewrite(text)
        text, _ = mwcc_fmadd.rewrite(text, path)
        text, _ = mwcc_struct_return.rewrite(text)
        text, _ = mwcc_byvalue.rewrite(text)
        text, _ = mwcc_memcpy.rewrite(text)
        if WIN:
            text = win_ir(text)
        if GFX:
            text, _ = mwcc_fifo.rewrite(text)
        open(ll, "w", encoding="utf-8", errors="surrogateescape").write(text)
        if notes:
            with open(obj[:-2] + ".abi-notes", "w") as f:
                f.write("\n".join(sorted(set(notes))) + "\n")
        r = subprocess.run(["clang", "-target", target, "-c", "-Wno-override-module"] + san_flags(path, True) + [ll, "-o", obj], cwd=ROOT, capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            with open(obj[:-2] + ".abi-error", "w") as f:
                f.write(r.stderr)
            return path, None
        if WIN:
            win_plain_names(obj)
        return path, obj
    # C: through LLVM IR as well, for MWCC's data alignment
    # (port/tools/mwcc_data_layout.py)
    ll = obj[:-2] + ".ll"
    r = subprocess.run([c for c in cmd if c != "-c"] + ["-S", "-emit-llvm", c_in, "-o", ll], cwd=ROOT, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        with open(obj[:-2] + ".abi-error", "w") as f:
            f.write(r.stderr)
        return path, None
    if os.path.exists(obj[:-2] + ".abi-error"):
        os.remove(obj[:-2] + ".abi-error")
    text, n = mwcc_data_layout.rewrite(open(ll, encoding="utf-8", errors="surrogateescape").read(), DATA_OBJECTS,
                                        mwcc_data_layout.unit_ranges(ROOT).get(path.replace(os.sep, "/"), ()),
                                        mwcc_data_layout.unit_renames(ROOT, path.replace(os.sep, "/")))
    text, _ = mwcc_int_div.rewrite(text)
    text, _ = mwcc_shift.rewrite(text)
    text, _ = mwcc_bool.rewrite(text)
    text, _ = mwcc_fp_conv.rewrite(text)
    text, _ = mwcc_fmadd.rewrite(text, path)
    text, _ = mwcc_struct_return.rewrite(text)
    text, _ = mwcc_byvalue.rewrite(text)
    text, _ = mwcc_memcpy.rewrite(text)
    if GFX:
        text, _ = mwcc_fifo.rewrite(text)
    open(ll, "w", encoding="utf-8", errors="surrogateescape").write(text)
    r = subprocess.run(["clang", "-target", target, "-c", "-Wno-override-module"] + san_flags(path, True) + [ll, "-o", obj], cwd=ROOT, capture_output=True, text=True, errors="replace")
    if WIN and r.returncode == 0:
        win_plain_names(obj)
    return path, (obj if r.returncode == 0 else None)


def owners():
    """symbol name -> unit path (as in splits.txt), by address."""
    ranges = []  # (start, end, unit)
    unit = None
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "splits.txt"), encoding="utf-8"):
        if line and not line[0].isspace() and line.rstrip().endswith(":") and line.strip() != "Sections:":
            unit = line.strip()[:-1]
            continue
        m = re.search(r"start:0x([0-9A-Fa-f]+) end:0x([0-9A-Fa-f]+)", line)
        if m and unit:
            ranges.append((int(m.group(1), 16), int(m.group(2), 16), unit))
    ranges.sort()
    starts = [r[0] for r in ranges]
    import bisect
    table = {}
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = \S+:0x([0-9A-Fa-f]+);", line)
        if not m:
            continue
        addr = int(m.group(2), 16)
        i = bisect.bisect_right(starts, addr) - 1
        table[m.group(1)] = ranges[i][2] if i >= 0 and addr < ranges[i][1] else "(no split: auto unit)"
    return table


def symbol_info():
    """symbol name -> (type, size) from symbols.txt."""
    info = {}
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = \S+:0x[0-9A-Fa-f]+;(.*)", line)
        if m:
            t = re.search(r"type:(\w+)", m.group(2))
            z = re.search(r"size:0x([0-9A-Fa-f]+)", m.group(2))
            info[m.group(1)] = (t.group(1) if t else "", int(z.group(1), 16) if z else 0)
    return info


# type_info records that MWCC emits with a class and no source spells out
# (`__dynamic_cast(p, 0, lbl_806D07D8, lbl_806D07D0, 0)` names them by
# label): address -> class name, as the image has it. As zero-filled stubs
# they had no name, every cast to them succeeded, and fn_8023FE74 would
# call clMapAnim::Seek on every task of its bucket. Only the name is
# compared (port/platform/runtime/mwcc_runtime.c), so no base list here.
TYPE_INFO = {
    0x806CFE88: "nsMenuUtil::clMenuNode",
    0x806D02A0: "clMnTaskInterface",
    0x806D02A8: "clMnYesNoWindow",
    0x806D02C0: "clMnSelYes",
    0x806D02C8: "clMnSelNo",
    0x806D07D0: "clMapAnimBase",
    0x806D07D8: "clMapAnim",
}


def write_stubs(missing, groups, path):
    """One C file that defines every missing symbol: functions log their first
    call through MKGP2PC_STUB-style bookkeeping and return 0, objects are
    zero-filled with the size symbols.txt gives."""
    info = symbol_info()
    type_info = {}
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = \S+:0x([0-9A-Fa-f]+);", line)
        if m and int(m.group(2), 16) in TYPE_INFO:
            type_info[m.group(1)] = TYPE_INFO[int(m.group(2), 16)]
    host = set()
    # Anything the 32-bit host C library exports is taken from there (memset,
    # memcpy, ...), except the wide-character functions: wchar_t is 16 bits in
    # the game and 32 bits on Linux, so those need their own implementations.
    # (On a host without that library, a Windows PC, the same names come
    # from port/tools/glibc_names.txt.)
    for lib in ("/usr/lib32/libc.so.6", "/usr/lib32/libm.so.6", "/usr/lib32/libz.so.1"):
        if os.path.exists(lib):
            r = subprocess.run(["llvm-nm", "-D", "--defined-only", "--format=posix", lib],
                               capture_output=True, text=True)
            for line in r.stdout.splitlines():
                n = line.split()[0].split("@")[0]
                if n in missing and not re.match(r"(wcs|wmem|sw|vsw|mb|wc)", n):
                    host.add(n)
    if WIN and not os.path.exists("/usr/lib32/libc.so.6"):
        host |= {n for n in tc.glibc_names() if n in missing and not re.match(r"(wcs|wmem|sw|vsw|mb|wc)", n)}
    out = ["/* Generated by port/tools/link_census.py --link. Do not edit. */",
           # (every name is spelled with __asm__: the object then has it as written
           # here on COFF too, where a C name would get an underscore)
           'void mkgp2pc_stub_hit(int* seen, const char* func, const char* file, int line) __asm__("mkgp2pc_stub_hit");', ""]
    if WIN:
        # The same choice as on Linux (the names the 32-bit glibc has), as
        # far as the MinGW runtime has them too; those carry the COFF
        # underscore, which the game's objects no longer do.
        libdir = tc.mingw_lib()
        # (atexit is in the start-up object; zlib comes with the Aurora build
        # as a DLL, libzlib1.dll, which then has to sit next to the executable)
        if "atexit" in missing:
            host.add("atexit")
        r = subprocess.run(["llvm-nm", "-g", "--defined-only", "--format=posix"] +
                           [os.path.join(libdir, n) for n in ("libmsvcrt.a", "libmingwex.a", "libmingw32.a", "crt2.o")] +
                           ([win_zlib()] if os.path.exists(win_zlib()) else []),
                           capture_output=True, text=True)
        have = {l.split()[0][1:] for l in r.stdout.splitlines()
                if len(l.split()) >= 2 and l.startswith("_") and l.split()[1] == "T"}
        # win_ir's and wchar16.c's printf family: glibc has no such names, and
        # a stub in their place would leave every string unwritten
        own = {n for n in missing if n.startswith("__mingw_")}
        if own - have:
            sys.exit("not in the MinGW runtime: " + " ".join(sorted(own - have)))
        host |= own
        lost = sorted(host - have)
        host &= have
        if lost:
            print("in glibc but not in the MinGW runtime (stubbed): " + " ".join(lost))
        for name in sorted(host):
            out.append(f'__asm__(".text\\n.globl {name}\\n{name}: jmp _{name}\\n");')
    nfun = nobj = 0
    for i, name in enumerate(sorted(missing)):
        if name in host:
            continue
        kind, size = info.get(name, ("function", 0))
        if kind == "object" and name in type_info:
            out.append(f'const char* mkgp2pc_obj_{i}[2] __asm__("{asm_name(name)}") = {{"{type_info[name]}", 0}};')
            nobj += 1
        elif kind == "object":
            out.append(f'char mkgp2pc_obj_{i}[{max(size, 4)}] __asm__("{asm_name(name)}") __attribute__((aligned(8)));')
            nobj += 1
        else:
            out.append(f'int mkgp2pc_fn_{i}(void) __asm__("{asm_name(name)}");')
            out.append(f'int mkgp2pc_fn_{i}(void) {{ static int seen; mkgp2pc_stub_hit(&seen, "{name}", "generated", 0); return 0; }}')
            nfun += 1
    with open(path, "w") as f:
        f.write("\n".join(out) + "\n")
    return nfun, nobj


# A unit's file-local object that other units reach through an address-named
# extern (the matching build only needs the addresses to agree). On PC the
# static is made global under the extern's name. Hand-kept until a tool
# derives the pairs from the MWCC objects; see docs/port/upstream_requests.md.
STATIC_ALIASES = {
    # extern name: (defining file, name of the static there). None left:
    # jvsio.c's tx and cmd are the globals g_jvsTx and g_jvsCmd upstream, so
    # objcopy found no symbol to rename.
}


def expose_statics(built):
    n = 0
    for ext, (src, local) in STATIC_ALIASES.items():
        obj = built.get(src)
        if obj:
            subprocess.run([tc.tool("objcopy") if WIN else "llvm-objcopy", "--globalize-symbol=" + local,
                            "--redefine-sym", f"{local}={ext}", obj], check=True)
            n += 1
    return n


PORT_ALIASES = {
    # the race context's constructor is written under its address name
    # (src/game/SetCourseParams.c); the unit's second view of the class
    # calls it as a constructor
    "_ZN11RaceContextC1Ev": "RaceContext_InitDefaults",
}

# The game's allocator is its global operator new / delete
# (src/game/MemoryManager_Alloc.cpp). Every game unit calls them as the
# operators (upstream, 2026-12-28; before that C code called them as Alloc,
# AllocArray, MemoryManager_TimedFree and MemoryManager_Free), and the
# port's C code calls them by the names below.

GAME_NEW_DELETE = {
    "_Znwj": "mkgp2pc_game_new", "_Znaj": "mkgp2pc_game_new_array",
    "_ZdlPv": "mkgp2pc_game_delete", "_ZdaPv": "mkgp2pc_game_delete_array",
}


def unsuffix(sym):
    """`Foo_p17` -> `Foo`, also inside Itanium names (`_Z7Foo_p17v` -> `_Z3Foov`).

    Merged translation units upstream keep clashing per-file declarations
    apart with a `_pN` suffix (tools/merge_tus.py); the matching build renames
    the symbols back in the object. The PC objects need the same."""
    if not re.search(r"_p\d+", sym):
        return sym
    if not sym.startswith("_Z"):
        return re.sub(r"_p\d+$", "", sym)
    out, i = [], 0
    while i < len(sym):
        m = re.match(r"\d+", sym[i:])
        if m:
            n = int(m.group())
            name = sym[i + len(m.group()):i + len(m.group()) + n]
            mm = re.match(r"^([A-Za-z_]\w*?)_p\d+$", name)
            if len(name) == n and mm:
                out.append(f"{len(mm.group(1))}{mm.group(1)}")
                i += len(m.group()) + n
                continue
            if len(name) == n and re.match(r"^[A-Za-z_]\w*$", name):
                out.append(m.group() + name)
                i += len(m.group()) + n
                continue
        out.append(sym[i])
        i += 1
    return "".join(out)


def unsuffix_objects(objs, changed_between=()):
    """Rename `_pN` symbols in place; returns how many names changed.
    `changed_between`: objects that another step changes before
    cxx_renames() sees them, which the cache of the two steps leaves out."""
    names = set()
    for batch in tc.batches(objs):
        out = subprocess.run(["llvm-nm", "-g", "--format=posix"] + batch, capture_output=True, text=True).stdout
        for line in out.splitlines():
            f = line.split()
            if len(f) >= 2 and "_p" in f[0]:
                names.add(f[0])
    table = {n: unsuffix(n) for n in names}
    table = {a: b for a, b in table.items() if a != b}
    renamed = len(table)
    # The game's global operator new / delete (its own allocator) get names
    # of their own. Under the C++ names they would also serve every C++
    # library in the executable (libstdc++, Aurora), before the game's heap
    # exists and with memory the game then frees behind their back.
    table.update(GAME_NEW_DELETE)
    path = os.path.join(OUT, "unsuffix.syms")
    with open(path, "w") as f:
        for a, b in sorted(table.items()):
            f.write(f"{a} {b}\n")

    th = "\0".join([CACHE_FORMAT, file_hash(path) or "", tool_version("llvm-objcopy"), tool_version("llvm-nm"), tool_version("c++filt")])

    def one(obj):
        st = {"k1": hashlib.sha256((th + "\0" + (file_hash(obj) or "")).encode()).hexdigest(),
              "memo": None, "pending": False, "keep": obj not in changed_between}
        if UNIT_CACHE and st["keep"] and os.path.exists(obj + ".post"):
            try:
                with open(obj + ".post.json", encoding="utf-8") as f:
                    m = json.load(f)
                if m.get("k1") == st["k1"]:
                    st["memo"], st["pending"] = m, True
            except (OSError, ValueError):
                pass
        POST[obj] = st
        return True if st["pending"] else None
    fast_or_pool(one, lambda obj: subprocess.run(["llvm-objcopy", "--redefine-syms=" + path, obj], check=True), objs)
    return renamed


def cxx_renames(built):
    """Apply the matching build's per-unit C++ symbol renames to the host objects.

    tools/extab_user_renames.json says, unit by unit, which C name a C++
    symbol really is (`__ct__11InputObjectFi` -> `InputObj_Ctor_Internal`).
    The host objects carry Itanium names, so both spellings are reduced to one
    comparable form (mwcc_names.py). Constructors and destructors do not map
    one to one (Itanium has C1/C2 and D0/D1/D2, MWCC one function with a hidden
    flag for destructors and a returned `this` for constructors), so they are
    renamed to intermediate names that cxx_thunks() bridges.
    Returns (symbols renamed, MWCC names with no counterpart in the object).
    """
    import json
    import mwcc_names
    path = os.path.join(ROOT, "tools", "extab_user_renames.json")
    if not os.path.exists(path):
        for o in built.values():
            if o:
                ensure_unsuffixed(o)
        return 0, 0
    table = collections.defaultdict(dict)
    plain_table = collections.defaultdict(dict)
    plain_global = collections.defaultdict(set)
    for unit, entries in json.load(open(path), object_pairs_hook=lambda p: p):
        if not isinstance(entries, list):
            continue
        # A unit merged from several parts names its classes `X_p2` in the
        # table where the source says `X`: try the key without the suffix too.
        def unpart(k):
            return re.sub(r"(\d+)([A-Za-z_]\w*?)_p\d+", lambda m: (
                "%d%s" % (len(m.group(2)), m.group(2))
                if int(m.group(1)) == len(m.group(0)) - len(m.group(1)) else m.group(0)), k)
        have = {k for k, v in entries}
        entries = list(entries) + [(unpart(k), v) for k, v in entries
                                   if k.startswith("__") and unpart(k) != k and unpart(k) not in have]
        for k, v in entries:
            c = mwcc_names.canon_mwcc(k)
        for k, v in entries:
            c = mwcc_names.canon_mwcc(k)
            # The storage base of MSL's vector does not exist in the port's
            # <vector> (port/compat/include/vector): there its destructor is
            # the vector's own. Without this nothing defined the name, and
            # the units that model the vector as a plain struct with that
            # destructor (the name entry keyboard of the card screens)
            # called a bridge that called itself.
            m = c and re.fullmatch(r"std::__vector_deleter<(.+),std::allocator<\1>>::~__vector_deleter<.*>\(\)", c)
            if m:
                c = "std::vector<%s>::~vector()" % m.group(1)
            if c and not v.startswith(("@", "extern:", "active:")):
                # ("extern:NAME" and "active:NAME" are instructions to the matching
                # build about a unit-local object, not a name for the host object)
                # ("global:NAME" also asks the matching build for global
                # binding; the name is what follows)
                table[unit][c] = v[len("global:"):] if v.startswith("global:") else v
            elif not c and re.fullmatch(r"[A-Za-z]\w*", k) and "__" not in k and re.fullmatch(r"(global:)?(__)?[A-Za-z]\w*", v):
                # a C-linkage function or object the unit writes under a
                # descriptive name (`SceneListInsert` -> `MnTaskManager_Add`)
                plain_table[unit][k] = v.split(":")[-1]
                # (the objects have lost their part suffixes by the time the
                # lines are applied: a `Name_p26` key is
                # `Name` there)
                if re.search(r"_p\d+$", k):
                    plain_table[unit].setdefault(re.sub(r"_p\d+$", "", k), v.split(":")[-1])
                if v.startswith("global:"):
                    plain_global[unit].add(k)
                table[unit]  # (the unit takes part even with no C++ entry)
    # The same destructor where the table only names it as a target: a unit
    # that models the vector as a plain struct maps its struct's destructor
    # to the MWCC name of the storage base's (`__dt__12PrintKeyDataFv` ->
    # `__dt__Q23std56__vector_deleter<8KeyGroup,...>Fv`), and the unit that
    # holds the real std::vector has no entry, because under MWCC the name
    # is the natural one. Every unit's vector destructor for that element
    # type gets the name.
    vector_dtors = {}
    for unit, t in table.items():
        for v in t.values():
            c = mwcc_names.canon_mwcc(v) if v.startswith("__dt__") else None
            m = c and re.fullmatch(r"std::__vector_deleter<(.+),std::allocator<\1>>::~__vector_deleter<.*>\(\)", c)
            if m:
                vector_dtors["std::vector<%s>::~vector()" % m.group(1)] = v
    for unit, t in table.items():
        for c, v in vector_dtors.items():
            t.setdefault(c, v)
    # Upstream writes a few constructors with ARGS_ORDER (the MWCC order in
    # the table key, the definition's order on the host), so a second lookup
    # ignores the order of the parameters.
    def loose(c):
        m = re.match(r"(.*)\((.*)\)(.*)$", c)
        return c if not m else "%s(%s)%s" % (m.group(1), ",".join(sorted(m.group(2).split(","))), m.group(3))
    table2 = {}
    for unit, t in table.items():
        seen = collections.Counter(loose(c) for c in t)
        table2[unit] = {loose(c): (c, v) for c, v in t.items() if seen[loose(c)] == 1}
    # The C written for a function that does not match yet may declare a
    # constructor's pointer parameters with other pointee types than the
    # matching side the table was made from (`Normal3D(void *, int)` for
    # `__ct__8Normal3DFPCci`). Third lookup: every pointer parameter alike.
    def ptrs(c):
        m = re.match(r"(.*)\((.*)\)(.*)$", c)
        if not m:
            return c
        ps = ["ptr" if x.rstrip("const").endswith(("*", "&")) else x for x in m.group(2).split(",")]
        return "%s(%s)%s" % (m.group(1), ",".join(ps), m.group(3))
    table3 = {}
    for unit, t in table.items():
        seen = collections.Counter(ptrs(c) for c in t)
        table3[unit] = {ptrs(c): (c, v) for c, v in t.items() if seen[ptrs(c)] == 1}
    # Since upstream names its C++ functions as the compiler does
    # (`__ct__11clDKOstrichFv` in symbols.txt, no entry in the renames
    # table), a host symbol with no entry of its own takes the name
    # symbols.txt has for the same function, in whichever unit it appears.
    natural = {}
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        k = line.split(" ", 1)[0]
        if "__" in k and " = ." in line:
            c = mwcc_names.canon_mwcc(k)
            if c:
                natural[c] = None if c in natural else k   # two symbols, one spelling: left alone
    natural = {c: k for c, k in natural.items() if k}
    # A unit that only uses a function (the destructor of a base class it
    # derives from) may have no entry for it although other units do: when
    # every unit that has one gives the same name, that name is the function.
    elsewhere = {}
    for t in table.values():
        for c, v in t.items():
            elsewhere[c] = v if elsewhere.get(c, v) == v else None
    # Only for symbols the unit does not define itself: local stand-in
    # classes share names (`InputManager` is the course environment in the
    # scenes and the real input manager in InputMgr.c, which defines it).
    elsewhere = {c: v for c, v in elsewhere.items() if v and c not in natural}
    # The same for plain names: a shared header's inline function calls
    # `SpriteHandle_DrawOnce_r`, and only some of the units that include it
    # have the entry that says it is `DrawOnce__7ResCtrlFi` (under MWCC the
    # other units' copies of the inline function are dropped at link time
    # with their reference). Used for a name the unit leaves undefined.
    plain_elsewhere = {}
    for pt in plain_table.values():
        for k, v in pt.items():
            plain_elsewhere[k] = v if plain_elsewhere.get(k, v) == v else None
    plain_elsewhere = {k: v for k, v in plain_elsewhere.items() if v and v != k}
    defined_anywhere = set()
    if plain_elsewhere:
        all_objs = [o for o in built.values() if o]
        for batch in tc.batches(all_objs):
            for line in subprocess.run(["llvm-nm", "-g", "--defined-only", "--format=posix"] + batch, capture_output=True, text=True).stdout.splitlines():
                f = line.split()
                if len(f) >= 2 and f[0] in plain_elsewhere:
                    defined_anywhere.add(f[0])
    jobs = [(u, o) for u, o in sorted(built.items()) if o]
    done = [0, 0]

    def one(job):
        unit, obj = job
        st = POST.get(obj)
        memo = st["memo"] if st else None
        # (the listing of the un-suffixed object: kept from the run that made X.o.post)
        out = memo["nm"] if memo else subprocess.run(["llvm-nm", "--format=posix", obj], capture_output=True, text=True).stdout
        dem_text = memo["dem"] if memo else ""

        def rename(lines):
            """Apply this unit's lines, or take the object an earlier run made with the same ones."""
            lh = hashlib.sha256(("".join(lines) + "\0" + " ".join(to_global)).encode()).hexdigest()
            if memo and st["pending"] and memo.get("lines") == lh:
                shutil.copyfile(obj + ".post", obj)
                st["pending"] = False
                st["made"] = {"nm": out, "dem": dem_text, "lines": lh, "copy": False}
                return
            ensure_unsuffixed(obj)
            if lines or to_global:
                f = obj + ".cxxsyms"
                open(f, "w").writelines(lines)
                # (matched against the names before the rename. llvm-objcopy
                # cannot make a COFF symbol global, binutils can, but binutils
                # given both in one call renames first and then finds nothing
                # to make global: `sGlyphTable` of TextRenderer_Draw.cpp stayed
                # local under its new name and the Windows link had no
                # `sGlyphTable`, 2026-12-27. So two calls there.)
                if WIN and to_global:
                    subprocess.run([tc.tool("objcopy")] + ["--globalize-symbol=" + g for g in to_global] + [obj], check=True)
                    subprocess.run(["llvm-objcopy", "--redefine-syms=" + f, obj], check=True)
                else:
                    subprocess.run(["llvm-objcopy", "--redefine-syms=" + f] + ["--globalize-symbol=" + g for g in to_global] + [obj], check=True)
            if st:
                st["made"] = {"nm": out, "dem": dem_text, "lines": lh, "copy": True}
        syms = sorted({l.split()[0] for l in out.splitlines() if l.startswith("_Z")})
        undefined = {l.split()[0] for l in out.splitlines() if l.split()[1:2] == ["U"]}
        plain_lines = [f"{k} {v}\n" for k, v in sorted(plain_table[unit].items())
                       if re.search(r"^%s [A-Za-z] " % re.escape(k), out, re.M) and not re.search(r"^%s [A-TV-Za-z] " % re.escape(v), out, re.M)]
        # a file-scope static of a C++ unit is `_ZL<length><name>` in the object
        to_global = []
        for k, v in sorted(plain_table[unit].items()):
            local = "_ZL%d%s" % (len(k), k)
            # (the unit may also refer to the object under its global name:
            # the reference then meets the renamed definition at link time)
            if re.search(r"^%s [a-z] " % re.escape(local), out, re.M) and not re.search(r"^%s [A-TV-Za-z] " % re.escape(v), out, re.M):
                plain_lines.append(f"{local} {v}\n")
                if k in plain_global[unit]:
                    to_global.append(local)
            elif k in plain_global[unit] and re.search(r"^%s [a-z] " % re.escape(k), out, re.M):
                to_global.append(k)
        plain_lines += [f"{k} {v}\n" for k, v in sorted(plain_elsewhere.items())
                        if k in undefined and k not in plain_table[unit] and k not in defined_anywhere]
        if not syms:
            rename(plain_lines)
            return len(plain_lines), len(table[unit])
        if not memo:
            dem_text = subprocess.run(["c++filt", "-n"], input="\n".join(syms) + "\n", capture_output=True, text=True).stdout
        dem = dem_text.splitlines()
        lines, hit = [], set()
        # table entries that have their exact counterpart in this object
        table_hit = {mwcc_names.canon_itanium(d) for d in dem} & set(table[unit])
        for sym, d in zip(syms, dem):
            c = mwcc_names.canon_itanium(d)
            target = table[unit].get(c)
            if not target and c and loose(c) in table2.get(unit, {}):
                c, target = table2.get(unit, {})[loose(c)]
            if not target and c and ptrs(c) in table3.get(unit, {}) and table3.get(unit, {})[ptrs(c)][0] not in table_hit:
                c, target = table3.get(unit, {})[ptrs(c)]
            if not target and c and not d.startswith(("vtable for", "typeinfo")):
                # (a class's table stays the one this unit's compiler wrote)
                target = natural.get(c) or (elsewhere.get(c) if sym in undefined else None)
            if not target:
                continue
            hit.add(c)
            m = re.search(r"([CD])([0-2])E", sym)
            if "::~" in d and m and m.group(1) == "D":
                target = f"mkgp2pc_dt{m.group(2)}__{target}"
            elif m and m.group(1) == "C" and not d.startswith("vtable"):
                head = d.split("(")[0].split("::")
                if len(head) >= 2 and head[-1] == head[-2]:
                    target = ("mkgp2pc_ct__" if m.group(2) == "1" else "mkgp2pc_ct2__") + target
            lines.append(f"{sym} {target}\n")
        # MWCC folds identical functions, so the table can give two classes'
        # functions one name (a derived class's empty destructor and its
        # base's: `__dt__13WarpInitValueFv` and `__dt__13WarpZoneValueFv`
        # are both dtor_800A9CC8). Here they are two functions, one calling
        # the other; under one name the call would reach itself. Only the
        # one that calls none of the others takes the name.
        groups = collections.defaultdict(lambda: collections.defaultdict(list))
        for line in lines:
            sym, target = line.split()
            groups[re.sub(r"^mkgp2pc_(ct2?|dt[012])__", "", target)][re.sub(r"[CD][0-2]E", "XE", sym)].append(line)
        shared = {t: g for t, g in groups.items() if len(g) > 1}
        if shared and os.path.exists(obj[:-2] + ".ll"):
            text = open(obj[:-2] + ".ll", encoding="utf-8", errors="replace").read()
            calls = {}
            for m in re.finditer(r"^define [^@]*@([\w.$]+)\(.*?^}", text, re.M | re.S):
                calls[m.group(1)] = set(re.findall(r"@([\w.$]+)\(", m.group(0))) - {m.group(1)}
            drop = set()
            for t, g in shared.items():
                # (references to functions defined elsewhere are not part of this)
                members = {k: {l.split()[0] for l in ls} & set(calls) for k, ls in g.items()}
                members = {k: v for k, v in members.items() if v}
                if len(members) < 2:
                    continue
                leaves = [k for k in members
                          if not any(calls.get(sym, set()) & other
                                     for sym in members[k] for k2, other in members.items() if k2 != k)]
                keep = leaves[0] if len(leaves) == 1 else sorted(members)[0]
                for k, ls in g.items():
                    if k != keep and k in members:
                        drop.update(ls)
            lines = [l for l in lines if l not in drop]
        lines += plain_lines
        rename(lines)
        return len(lines), len(set(table[unit]) - hit)
    # A unit's lines follow from its object (k1), its .ll (as old as the
    # object), the two tables read above and the code that combines them.
    # When none of those changed since X.o.post was made, the lines are the
    # same without working them out.
    ctx = hashlib.sha256("\0".join([CACHE_FORMAT, file_hash(path) or "", file_hash(SYMBOLS) or "", file_hash(mwcc_names.__file__) or "",
                                    inspect.getsource(cxx_renames), inspect.getsource(unsuffix)]).encode()).hexdigest()

    def kept(job):
        st = POST.get(job[1])
        memo = st["memo"] if st else None
        if not (memo and st["pending"] and memo.get("ctx") == ctx and "counts" in memo):
            return None
        shutil.copyfile(job[1] + ".post", job[1])
        st["pending"] = False
        return memo["counts"]

    def work(job):
        counts = one(job)
        post_keep(job[1], POST.get(job[1]), counts, ctx)
        return counts
    for a, b in fast_or_pool(kept, work, jobs):
        done[0] += a
        done[1] += b
    return done[0], done[1]


def cxx_thunks(defined, weak, undefined, path):
    """Bridges for the intermediate constructor / destructor names.

    MWCC: `T* ctor(T* this, ...)` returns this; `dtor(T* this, short flag)`
    with flag > 0 = destroy and delete, 0 = base part only, < 0 = destroy.
    Itanium: constructors return nothing, D0 deletes, D1 destroys, D2 is the
    base part. Returns (defsym list, names the thunks define, names they use).
    """
    have = lambda n: n in defined or n in weak
    names = collections.defaultdict(set)
    for n in list(defined) + list(weak) + list(undefined):
        m = re.match(r"mkgp2pc_(ct2?|dt[012])__(.+)$", n)
        if m:
            names[m.group(2)].add(m.group(1))
    out = ["/* generated by port/tools/link_census.py: C++ constructor / destructor bridges */\n"]
    # A name the matching build keeps in its MWCC spelling can hold template
    # brackets (`__dt__Q23std25auto_ptr<13DriveBehavior>Fv`): the C identifier is a spelling
    # without them, the symbol keeps the name through the asm label.
    cid = lambda s: s if re.fullmatch(r"\w+", s) else "mkgp2pc_id_" + re.sub(r"\W", lambda m: "_%02x" % ord(m.group(0)), s)
    # ld reads --defsym as an expression and stops at a bracket: such a name
    # gets a jump instead of an alias.
    def alias(sym, to):
        if re.fullmatch(r"[\w.$]+", sym) and re.fullmatch(r"[\w.$]+", to):
            defsyms.append(f"-Wl,--defsym={sym}={to}")
        else:
            out.append(f'__asm__(".text\\n.globl {q(asm_name(sym))}\\n{q(asm_name(sym))}:\\n jmp {q(asm_name(to))}\\n");\n')
    q = lambda s: s if re.fullmatch(r"[\w.$]+", s) else '\\"%s\\"' % s
    defsyms, defs, uses = [], set(), set()
    for n in sorted(names):
        kinds = names[n]
        ct = [k for k in ("ct", "ct2") if have(f"mkgp2pc_{k}__{n}")]
        if kinds & {"ct", "ct2"}:
            if ct and not have(n):
                # copy 64 bytes of arguments, call, return `this`
                out.append(f'__asm__(".text\\n.globl {q(asm_name(n))}\\n{q(asm_name(n))}:\\n push %ebp\\n mov %esp,%ebp\\n push %esi\\n push %edi\\n'
                           f' sub $72,%esp\\n lea 8(%ebp),%esi\\n mov %esp,%edi\\n mov $16,%ecx\\n rep movsl\\n'
                           f' call {q("mkgp2pc_" + ct[0] + "__" + n)}\\n mov 8(%ebp),%eax\\n add $72,%esp\\n pop %edi\\n pop %esi\\n pop %ebp\\n ret\\n");\n')
                defs.add(n)
            for k in ("ct", "ct2"):
                sym = f"mkgp2pc_{k}__{n}"
                if sym in undefined and not have(sym):
                    alias(sym, 'mkgp2pc_' + ct[0] + '__' + n if ct else n)
                    defs.add(sym)
                    if not ct:
                        uses.add(n)
        dts = [k for k in ("dt0", "dt1", "dt2") if have(f"mkgp2pc_{k}__{n}")]
        if kinds & {"dt0", "dt1", "dt2"}:
            if dts:
                pick = lambda want: next(k for k in want if k in dts)
                for k in dts:
                    out.append(f'extern void {cid("mkgp2pc_" + k + "__" + n)}(void*) __asm__("mkgp2pc_{k}__{n}");\n')
                if not have(n):
                    out.append(f'void* {cid(n)}(void* self, short flag) __asm__("{asm_name(n)}");\n')
                    out.append(f"void* {cid(n)}(void* self, short flag) {{ if (self) {{ if (flag > 0) "
                               f"{cid('mkgp2pc_' + pick(('dt0', 'dt1', 'dt2')) + '__' + n)}(self); else if (flag == 0) "
                               f"{cid('mkgp2pc_' + pick(('dt2', 'dt1', 'dt0')) + '__' + n)}(self); else "
                               f"{cid('mkgp2pc_' + pick(('dt1', 'dt2', 'dt0')) + '__' + n)}(self); }} return self; }}\n")
                    defs.add(n)
                for k in ("dt0", "dt1", "dt2"):
                    sym = f"mkgp2pc_{k}__{n}"
                    if sym in undefined and not have(sym):
                        order = {"dt0": ("dt1", "dt2"), "dt1": ("dt2", "dt0"), "dt2": ("dt1", "dt0")}[k]
                        alias(sym, f"mkgp2pc_{pick(order)}__{n}")
                        defs.add(sym)
            else:
                out.append(f'extern void* {cid(n)}(void*, short) __asm__("{asm_name(n)}");\n')
                uses.add(n)
                for k, flag in (("dt0", 1), ("dt1", -1), ("dt2", 0)):
                    sym = f"mkgp2pc_{k}__{n}"
                    if sym in undefined:
                        out.append(f'void {cid(sym)}(void* self) __asm__("{sym}");\n')
                        out.append(f"void {cid(sym)}(void* self) {{ {cid(n)}(self, {flag}); }}\n")
                        defs.add(sym)
    open(path, "w").writelines(out)
    return defsyms, defs, uses


def group_of(unit):
    parts = unit.split("/")
    if parts[0] in ("dolphin", "sysdolphin", "musyx") and len(parts) > 2:
        return "/".join(parts[:2])
    return parts[0]


def main():
    link_failed = False
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dirs", nargs="*", default=DEFAULT_DIRS)
    ap.add_argument("--list", metavar="GROUP", help="print the undefined symbols owned by this group")
    ap.add_argument("--link", action="store_true",
                    help="generate stubs for everything missing and link build/pc-census/mkgp2-nogfx "
                         "(32-bit Linux host, needs gcc-multilib; no graphics, no SDK)")
    ap.add_argument("--dups", action="store_true", help="print symbols defined more than once")
    ap.add_argument("--os", choices=("linux", "windows"), default="linux",
                    help="windows: 32-bit Windows objects and executable in build/pc-census-win (with --gfx: build/pc-gfx-win) "
                         "(needs the i686 MinGW-w64 toolchain)")
    ap.add_argument("--gfx", action="store_true",
                    help="objects and link inputs for the rendering executable in build/pc-gfx "
                         "(needs Aurora's libraries, built first from port/gfx; see docs/port/build.md)")
    ap.add_argument("--sanitize", metavar="LIST", default="",
                    help="Linux only: build/pc-census-san/mkgp2-nogfx with these sanitizers "
                         "(clang's -fsanitize list, e.g. address or address,bounds; docs/port/sanitize.md); "
                         "with --gfx the link inputs of mkgp2-gfx-san in build/pc-gfx-san")
    ap.add_argument("--coverage", action="store_true",
                    help="with --sanitize: build/pc-census-cov/mkgp2-nogfx, which also records the game functions "
                         "reached (ASAN_OPTIONS=coverage=1; port/tools/coverage_report.py)")
    ap.add_argument("--lockstep", action="store_true",
                    help="room for a hook at the start of every game function, and the checker that uses it "
                         "(port/tools/lockstep_check.py), in build/pc-census-lockstep")
    ap.add_argument("--valgrind", action="store_true",
                    help="Linux, no graphics: build/pc-census-vg/mkgp2-nogfx, to run under Memcheck: new blocks of the "
                         "game's heaps count as undefined (docs/port/sanitize.md)")
    ap.add_argument("--no-cache", action="store_true",
                    help="compile every unit, also those whose inputs did not change (same as MKGP2PC_NO_UNIT_CACHE=1)")
    args = ap.parse_args()
    target = cc.TARGET
    global OUT, WIN, GFX, UNIT_CACHE, SAN, COV, VALGRIND, LOCKSTEP
    if args.no_cache:
        UNIT_CACHE = False
    if args.gfx:
        GFX = True
        OUT = os.path.join(ROOT, "build", "pc-gfx")
    if args.os == "windows":
        WIN, target = True, WIN_TARGET
        OUT = os.path.join(ROOT, "build", "pc-gfx-win" if GFX else "pc-census-win")
    if args.sanitize:
        if WIN:
            raise SystemExit("--sanitize: only the Linux builds")
        SAN = args.sanitize
        COV = args.coverage
        if GFX:
            # the rendering executable: CMake links it as mkgp2-gfx-san
            # (port/gfx/CMakeLists.txt, MKGP2_SANITIZE) with Aurora's
            # libraries of build/pc-gfx/cmake, which have no sanitizers
            OUT = os.path.join(ROOT, "build", "pc-gfx-cov" if COV else "pc-gfx-san")
        else:
            OUT = os.path.join(ROOT, "build", "pc-census-cov" if COV else "pc-census-san")
    elif args.coverage:
        raise SystemExit("--coverage: only with --sanitize")
    if args.valgrind:
        if WIN or GFX or SAN:
            raise SystemExit("--valgrind: only the plain Linux build without graphics")
        VALGRIND = True
        OUT = os.path.join(ROOT, "build", "pc-census-vg")
    if args.lockstep:
        if WIN or GFX or SAN or VALGRIND:
            raise SystemExit("--lockstep: only the plain Linux build without graphics")
        LOCKSTEP = True
        OUT = os.path.join(ROOT, "build", "pc-census-lockstep")
    os.makedirs(OUT, exist_ok=True)

    # literals of included files (headers, .inc files): converted copies
    # take their place through a VFS overlay (sjis_literals.included_overlay)
    global SJIS_OVERLAY
    SJIS_OVERLAY = sjis_literals.included_overlay(OUT)

    files = []
    for d in args.dirs:
        for base, _, names in os.walk(os.path.join(ROOT, "src", d)):
            # (forward slashes on every host: the unit names of splits.txt and
            # of the rename tables are spelled that way)
            files += [os.path.relpath(os.path.join(base, n), ROOT).replace(os.sep, "/") for n in names if n.endswith((".c", ".cpp"))]
    files = sorted(f for f in files if f not in REPLACED)
    if args.link:
        files.append("port/selftest/game_side.cpp")   # compiled as the game's own units are
    built = dict(fast_or_pool(lambda p: restore_one(p, target), lambda p: compile_one(p, target), files))
    print(f"units compiled: {len(COMPILED)} of {len(files)}"
          + (f" (the other {len(files) - len(COMPILED)}: inputs unchanged, object kept from an earlier run)" if len(COMPILED) < len(files) else ""), flush=True)
    objs = [o for o in built.values() if o]

    renamed = unsuffix_objects(objs, {built.get(src) for src, _ in STATIC_ALIASES.values()})
    expose_statics(built)
    cxx_done, cxx_unmatched = cxx_renames(built)

    # A constant defined in a C++ unit inside `namespace unit_x { extern "C"
    # { const float lbl_803BD920[258] = {...}; } }` has internal linkage for
    # the host compiler (MWCC emits it under its plain name), while other
    # parts of the same file, and other units, declare the plain name with
    # another type. The one local definition becomes the object they mean;
    # otherwise the name became a stub full of zeros (-fkeep-static-consts
    # keeps the definition in the object).
    local_def = collections.defaultdict(list)
    seen_def, seen_undef = set(), set()
    for i in range(0, len(objs), 200):
        out = subprocess.run(["llvm-nm", "--format=posix"] + objs[i:i + 200], capture_output=True, text=True).stdout
        cur = None
        for line in out.splitlines():
            if line.endswith(":") and " " not in line:
                cur = line[:-1]
                continue
            f = line.split()
            if len(f) < 2:
                continue
            if f[1] == "U":
                seen_undef.add(f[0])
            elif f[1].isupper():
                seen_def.add(f[0])
            elif f[1] in "rd":
                # (in a namespace, or at file scope: `const float
                # lbl_8032F4C8[12]` in the C part of a unit the host
                # compiles as C++, `_ZL19g_mukadeHeadHeights`)
                m = re.search(r"^_ZN.*L(\d+)([A-Za-z_]\w*)E$", f[0]) or re.search(r"^_ZL(\d+)([A-Za-z_]\w*)$", f[0])
                if m and len(m.group(2)) == int(m.group(1)):
                    local_def[m.group(2)].append((cur, f[0]))
                elif re.fullmatch(r"[A-Za-z_]\w*", f[0]) and not f[0].startswith("_Z"):
                    # (already renamed by an earlier run that stopped half way)
                    local_def[f[0]].append((cur, f[0]))
    internal = 0
    for n, where in sorted(local_def.items()):
        if n in seen_undef and n not in seen_def and len(where) == 1:
            obj, sym = where[0]
            # (llvm-objcopy cannot make a COFF symbol global; binutils can)
            tool = tc.tool("objcopy") if WIN else "llvm-objcopy"
            if sym != n:
                subprocess.run([tool, f"--redefine-sym={sym}={n}", obj], check=True)
            subprocess.run([tool, f"--globalize-symbol={n}", obj], check=True)
            internal += 1
    print(f"internal constants of C++ units given their plain name: {internal}")

    defined = collections.defaultdict(list)
    undefined = collections.defaultdict(set)
    for batch in tc.batches(objs):
        out = subprocess.run(["llvm-nm", "-g", "--format=posix"] + batch, capture_output=True, text=True).stdout
        cur = None
        for line in out.splitlines():
            if line.endswith(":") and " " not in line:
                cur = line[:-1]
                continue
            f = line.split()
            if len(f) < 2:
                continue
            name, kind = f[0], f[1]
            if kind == "U":
                undefined[name].add(cur)
            elif kind in "TDBRSGC":   # strong definitions and commons; weak (W, V) inline copies are fine
                defined[name].append((cur, kind))

    weak = set()
    dups = {n: v for n, v in defined.items() if len(v) > 1 and not all(k == "C" for _, k in v)}
    missing = {n: u for n, u in undefined.items() if n not in defined}
    # weak definitions satisfy references too
    for batch in tc.batches(objs):
        out = subprocess.run(["llvm-nm", "-g", "--format=posix"] + batch, capture_output=True, text=True).stdout
        for line in out.splitlines():
            f = line.split()
            if len(f) >= 2 and f[1] in "WVwv":
                weak.add(f[0])
    thunks = os.path.join(OUT, "cxx_thunks.c")
    thunk_defsyms, thunk_defs, thunk_uses = cxx_thunks(defined, weak, undefined, thunks)
    for n in thunk_defs:
        defined[n].append((thunks, "T"))
    for n in thunk_uses:
        undefined[n].add(thunks)
    # A bridge to a constructor / destructor that no unit defines under
    # either convention would end in a stub (or, before 2026-12-22, in
    # itself): the object would silently not be constructed or destroyed.
    orphans = sorted(n for n in thunk_uses if n not in defined and n not in weak)
    if orphans and args.link:
        raise SystemExit("constructor / destructor bridges with nothing behind them (the renames table gives the name "
                         "to a function the host objects do not have; see cxx_renames):\n  " + "\n  ".join(orphans))
    missing = {n: u for n, u in undefined.items() if n not in defined and n not in weak}

    own = owners()
    groups = collections.defaultdict(list)
    for n in missing:
        if n.startswith("_Z"):
            groups["(C++ mangled, host ABI)"].append(n)
        elif n in own:
            groups[group_of(own[n])].append(n)
        else:
            groups["(not in symbols.txt)"].append(n)

    # A name used with C++ linkage in one file and defined with C linkage in
    # another (or the reverse) can never link: MWCC `#pragma cplusplus on`
    # regions leave the same header declared both ways.
    plain = {}
    for n in list(defined) + list(weak):
        m = re.match(r"_Z(\d+)", n)
        if m:
            k = int(m.group(1))
            plain.setdefault(n[m.end():m.end() + k], n)
    # alias[missing name] = the definition that exists under the other linkage
    alias = {n: plain[n] for n in missing if not n.startswith("_Z") and n in plain}
    for n in missing:
        m = re.match(r"_Z(\d+)", n)
        if m and (n[m.end():m.end() + int(m.group(1))] in defined or n[m.end():m.end() + int(m.group(1))] in weak):
            alias[n] = n[m.end():m.end() + int(m.group(1))]
    # `name_extN`: a unit's private prototype of `name` under a macro name
    # (the per-function files merged into one unit keep them apart that way)
    for n in missing:
        m = re.match(r"(\w+?)_ext\d+$", n)
        if m and n not in alias and (m.group(1) in defined or m.group(1) in weak):
            alias[n] = m.group(1)
    # A member function named the MWCC way in a vtable written as data
    # (`Draw__9clCrsDispFv`): the one member of that class with that name.
    for n in missing:
        m = re.match(r"([A-Za-z]\w*?)__(\d+)(\w+)$", n)
        if not m or n in alias:
            continue
        k = int(m.group(2))
        cls, rest = m.group(3)[:k], m.group(3)[k:]
        if len(cls) == k and rest.startswith(("F", "CF")):
            head = f"_ZN{'K' if rest.startswith('C') else ''}{k}{cls}{len(m.group(1))}{m.group(1)}E"
            cands = [d for d in list(defined) + list(weak) if d.startswith(head)]
            if len(cands) == 1:
                alias[n] = cands[0]
    # Definitions the sources give under another name than the one a second
    # view of the same class asks for (PORT_ALIASES).
    for n, t in PORT_ALIASES.items():
        if n in missing and (t in defined or t in weak):
            alias[n] = t
    linkage = list(alias)
    # Same free function declared with other parameter types in the calling
    # file (per-file prototypes): the mangled names differ only after the
    # function name. Wire it when exactly one definition has that name.
    by_name = collections.defaultdict(set)
    for n in list(defined) + list(weak):
        m = re.match(r"_Z(\d+)", n)
        if m:
            by_name[n[m.end():m.end() + int(m.group(1))]].add(n)
    proto = {}
    for n in missing:
        m = re.match(r"_Z(\d+)", n)
        if m and n not in alias:
            cands = by_name.get(n[m.end():m.end() + int(m.group(1))], ())
            if len(cands) == 1:
                proto[n] = next(iter(cands))
    alias.update(proto)
    print(f"objects built: {len(objs)} / {len(files)}; `_pN` symbol names folded back: {renamed}")
    # a unit that does not compile leaves the link silently: everything it
    # defines becomes a generated stub (the result flow stopped on a black
    # screen that way, 2026-11-11). Name them every time.
    for f in files:
        if not built.get(f):
            print(f"    NOT BUILT: {f}")
            # the compiler's first complaint (the whole text is in the
            # unit's .abi-error file in the build folder)
            err = os.path.join(OUT, f.replace("/", "__") + ".abi-error")
            if os.path.exists(err):
                first = [l for l in open(err, encoding="utf-8", errors="replace") if "error:" in l][:1]
                if first:
                    print("        " + first[0].strip()[:300])
    if args.link and any(not built.get(f) for f in files):
        # (a link without them "works": the unit's functions are stubs, or an
        # object of an earlier run is quietly not replaced)
        raise SystemExit("units that did not compile (NOT BUILT above); no link made")
    print(f"C++ symbols renamed as the matching build does: {cxx_done} "
          f"(table entries with no counterpart in the object: {cxx_unmatched}); bridges: {len(thunk_defs)}")
    print(f"external symbols defined: {len(defined)}; defined more than once: {len(dups)}")
    print(f"used but not defined by these directories: {len(missing)}")
    for g in sorted(groups, key=lambda g: -len(groups[g])):
        print(f"  {len(groups[g]):>5}  {g}")
    print(f"of those, same function under the other language linkage (C vs C++): {len(linkage)}")
    print(f"of those, C++ function defined once under other parameter types: {len(proto)}")
    if args.link:
        # Real implementations written for the port win over generated stubs.
        # -malign-double: `double` and 64-bit integers aligned to 8 bytes inside
        # structures, as on the console and on 32-bit Windows (the i386 Linux
        # default is 4)
        HOSTCC = ["-target", WIN_TARGET, WIN_VERSION, "-femulated-tls"] if WIN else ["-m32", "-malign-double"]
        if GFX:
            HOSTCC.append("-DMKGP2PC_GFX")
        if VALGRIND:
            HOSTCC += ["-DMKGP2PC_VALGRIND"]
        if SAN:
            HOSTCC += ["-fsanitize=" + SAN, "-fsanitize-recover=all", "-DMKGP2PC_SANITIZE"]
        port_objs, port_jobs = [], []
        for sub in ("sdk", "platform", "compat", "nogfx") + (("sanitize",) if "address" in SAN else ()) + (("sanitize", "valgrind") if VALGRIND else ()) + (("sanitize", "lockstep") if LOCKSTEP else ()) + (("sanitize",) if WIN and not GFX else ()):
            for base, _, names in os.walk(os.path.join(ROOT, "port", sub)):
                for n in sorted(names):
                    if (VALGRIND or LOCKSTEP or WIN) and sub == "sanitize" and n != "control_host.c":
                        continue  # the control port's w32 yes, the red zones no
                    if GFX and sub == "nogfx" and n in GFX_REPLACED:
                        continue
                    if n.endswith(".c"):
                        src = os.path.join(base, n)
                        obj = os.path.join(OUT, "port__" + os.path.relpath(src, ROOT).replace(os.sep, "__") + ".o")
                        # (no red zones round the literals placed at the
                        # console's distances from each other)
                        placed = ["-mllvm", "-asan-globals=0"] if "address" in SAN and n == "exported_literals.c" else []
                        if n in ("gekko_math.c", "gx_min.c"):
                            placed = SSE_MATH + ["-ffp-contract=off"]
                        if n == "lockstep.c":
                            placed = SSE_MATH + ["-frounding-math"]
                            src2 = os.path.join(ROOT, "port", "tests", "gekko", "gekko.c")
                            obj2 = os.path.join(OUT, "port__tests__gekko.o")
                            port_jobs.append((["clang"] + HOSTCC + placed + ["-g", "-c", src2, "-o", obj2], src2, obj2))
                        port_jobs.append((["clang"] + HOSTCC + ["-O0"] + placed + ["-g", "-c", src, "-o", obj,
                                           "-I" + os.path.join(ROOT, "port", "sdk", "include"),
                                           "-I" + os.path.join(ROOT, "port", "platform", "include")], src, obj))
        # The commit this was built from, for the cabinet link: copies of
        # other builds say so to each other (port/platform/triforce/netlink.c,
        # census.md 80). Read from .git directly; the build container may
        # have no git program.
        src = os.path.join(OUT, "build_id.c")
        obj = os.path.join(OUT, "port__build_id.o")
        text = 'const char mkgp2pc_build_id[] = "%s";\n' % build_id()
        if not os.path.exists(src) or open(src).read() != text:
            with open(src, "w") as f:
                f.write(text)
        port_jobs.append((["clang"] + HOSTCC + ["-O0", "-c", src, "-o", obj], src, obj))
        # Matrix and vector maths come from Aurora, as in the full build (its
        # GX is not linked here, these files stand alone).
        aurora = os.path.join(ROOT, "port", "extern", "aurora")
        for n in ("mtx.c", "mtx44.c", "mtxvec.c", "quat.c", "vec.c"):
            src = os.path.join(aurora, "lib", "dolphin", "mtx", n)
            obj = os.path.join(OUT, "aurora__mtx__" + n + ".o")
            # NDEBUG: the retail functions do not check their arguments, and
            # the game does normalise zero vectors (the result is not finite).
            port_jobs.append((["clang"] + HOSTCC + ["-O0", "-g", "-DNDEBUG", "-c", src, "-o", obj,
                               "-I" + os.path.join(aurora, "include")], src, obj))
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
            port_runs = list(ex.map(lambda j: cached_cc(*j), port_jobs))
        for (_, _, obj), r in zip(port_jobs, port_runs):
            if r.returncode != 0:
                print(r.stderr[:2000])
                return 1
            port_objs.append(obj)
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
            for obj, err in ex.map(lambda n: compile_msl_math(n, [f for f in HOSTCC if not f.startswith("-fsanitize")]), MSL_MATH):
                if obj is None:
                    print(err[:2000])
                    return 1
                port_objs.append(obj)
        if WIN:
            # plain names for what the port defines and for what it uses of
            # the game; the names of the Windows libraries stay as they are
            pout = tc.run_batched(["llvm-nm", "-g", "--format=posix"], port_objs)
            pdef = {l.split()[0] for l in pout.splitlines() if len(l.split()) >= 2 and l.split()[1] != "U"}
            pall = {l.split()[0] for l in pout.splitlines() if len(l.split()) >= 2}
            table = os.path.join(OUT, "port.plain")
            # data of the game that no source file defines yet (only asm
            # units own it): the generated stubs define it under the plain
            # name, so a port file that reads it must use that name too
            sinfo = symbol_info()
            def stub_data(n):
                return n in undefined and n not in defined and n not in weak and sinfo.get(n, ("", 0))[0] == "object"
            with open(table, "w") as f:
                for n in sorted(pall):
                    if n in defined or n in undefined or n in weak:
                        continue   # spelled with __asm__ in the port source: already the game's name
                    # (PORT_ALIASES: a game name that is wired to another definition at link time)
                    if n.startswith("_") and (n in pdef or n[1:] in defined or n[1:] in weak or stub_data(n[1:])
                                              or n[1:] in PORT_ALIASES):
                        f.write(f"{n} {n[1:]}\n")
            for o in port_objs:
                subprocess.run(["llvm-objcopy", "--redefine-syms=" + table, o], check=True)
        pout = tc.run_batched(["llvm-nm", "-g", "--defined-only", "--format=posix"], port_objs)
        ours = {l.split()[0] for l in pout.splitlines() if len(l.split()) >= 2}
        if GFX:
            # what Aurora's libraries and port/gfx provide is not stubbed
            adir = aurora_tree()[1]
            libs = [f for f in (os.path.join(adir, f"libaurora_{n}.a") for n in ("core", "gx", "vi"))
                    if os.path.exists(f)]   # the ones port/gfx/CMakeLists.txt links
            if not libs:
                print(f"{os.path.relpath(adir, ROOT)} has no Aurora libraries; build them first (docs/port/build.md)")
                return 1
            # the MusyX PC library (port/extern/musyx) answers the game's snd* calls
            musyx_lib = os.path.join(ROOT, "build", "musyx-win32" if WIN else "musyx32", "libmusyxRD.a")
            if not os.path.exists(musyx_lib):
                print(f"{os.path.relpath(musyx_lib, ROOT)} is missing; build it first (docs/port/build.md)")
                return 1
            libs.append(musyx_lib)
            r = subprocess.run(["llvm-nm", "-g", "--defined-only", "--format=posix"] + libs, capture_output=True, text=True)
            anames = {l.split()[0]: l.split()[1] for l in r.stdout.splitlines() if len(l.split()) >= 2 and l.split()[1] in "TDBR"}
            if WIN:   # Aurora's objects keep the COFF underscore
                anames = {n[1:]: k for n, k in anames.items() if n.startswith("_")}
            aurora_fns = {n for n, k in anames.items() if k == "T"} - ours
            aurora_data = set(anames) - aurora_fns - ours
            ours |= set(anames)
            for src in sorted(glob.glob(os.path.join(ROOT, "port", "gfx", "*.c*"))):
                ours |= set(re.findall(r"^[A-Za-z_][\w \*]*?\b(\w+)\([^;{]*\)\s*\{", open(src, encoding="utf-8", errors="replace").read(), re.M))
        # Aurora has the portable C_ functions only; the paired-single PS
        # names (and the names this game gives five of them,
        # src/dolphin/mtx/__mtx_names.h) are the same functions here.
        game_names = {"PSVECSubtract": "C_VECSubtract", "PSVECNormalize": "C_VECNormalize",
                      "PSVECMag": "C_VECMag", "PSVECDotProduct": "C_VECDotProduct",
                      "PSVECDistance": "C_VECDistance"}
        maths = 0
        for n in sorted(missing):
            t = game_names.get(n) or ("C_" + n[2:] if n.startswith("PS") else None)
            if t in ours and n not in ours:
                alias[n] = t
                maths += 1
        print(f"paired-single maths names wired to Aurora's C functions: {maths}")
        # The same names asked for with C++ linkage: a `.c` unit that switches
        # to C++ with `#pragma cplusplus on` for part of the file is compiled
        # as C++ as a whole here, so its C prototypes come out mangled. Wired
        # to the port's (or the C library's) C function of that name.
        LIBC = {"atan2", "sin", "cos", "sqrt", "tan", "acos", "asin", "atan", "fabs", "floor", "ceil", "pow",
                "atan2f", "sinf", "cosf", "sqrtf", "tanf", "acosf", "asinf", "atanf", "fabsf", "floorf", "ceilf", "powf",
                "memcpy", "memset", "strlen", "strcpy", "strcmp", "sprintf", "printf"}
        mangled_c = 0
        for n in sorted(missing):
            m = re.match(r"_Z(\d+)", n)
            if not m or n in alias:
                continue
            base = n[m.end():m.end() + int(m.group(1))]
            if not re.fullmatch(r"\w+", base) or len(base) != int(m.group(1)):
                continue
            t = base if (base in ours or base in LIBC) else alias.get(base) if base in missing else None
            if t:
                alias[n] = t
                mangled_c += 1
        print(f"C functions asked for under a C++ name, wired to the port's or the C library's: {mangled_c}")
        replaced = sorted(n for n in missing if n in ours)
        missing = {n: u for n, u in missing.items() if n not in ours}
        # the host C++ runtime (linked for the units that throw) has these
        cxxrt = sorted(n for n in missing if n.startswith(("__cxa_", "__gxx_personality", "_Unwind_")))
        missing = {n: u for n, u in missing.items()
                   if not n.startswith(("__cxa_", "__gxx_personality", "_Unwind_")) and n != "__dso_handle"}
        # the sanitizers' runtime has these; some of them are weak there
        # (__sanitizer_cov_trace_pc_guard), so a stub would take their place
        if SAN:
            missing = {n: u for n, u in missing.items() if not n.startswith(("__asan_", "__ubsan_", "__sanitizer_"))}
        # Names the Windows compiler runtime owns. `__main` runs the static
        # constructors: a stub in its place and nothing is constructed
        # (the first Windows run died in EnterCriticalSection on a mutex
        # no constructor had initialised).
        missing = {n: u for n, u in missing.items()
                   if not n.startswith(("__imp_", "___chkstk", "__alloca", "___main", "__chkstk", "__main"))}
        print(f"implemented under port/: {len(replaced)} of the missing symbols")
        # A call that only fails to meet its definition because of C vs C++
        # linkage is wired to that definition instead of a stub (same calling
        # convention on this target).
        # A name that ends in an address (`lbl_806D11B8`, left over when a
        # merged unit's `_pN` name is folded back) is the symbols.txt symbol
        # at that address under its current name.
        at = {}
        for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
            m = re.match(r"(\S+) = \S+:0x([0-9A-Fa-f]+);", line)
            if m:
                at.setdefault(int(m.group(2), 16), m.group(1))
        info = symbol_info()
        by_addr = 0
        for n in sorted(missing):
            m = re.search(r"_(8[0-9A-Fa-f]{7})$", n)
            if not m or n in info or n in alias:
                continue
            c = at.get(int(m.group(1), 16))
            if c and c != n:
                alias[n] = c
                by_addr += 1
                if c not in defined and c not in weak and c not in ours:
                    missing.setdefault(c, set())
        print(f"address-named references resolved to the symbol at that address: {by_addr}")
        # And the other way round: the object is defined under its address
        # name (`lbl_803FFDF0`, a folded `_p19`) and used under the name
        # symbols.txt has for that address now (`g_cardFaceDigitGlyphs`).
        addr_of = {v: k for k, v in at.items()}
        old_name = {}
        for d in defined:
            m = re.search(r"_(8[0-9A-Fa-f]{7})$", d)
            # (not a constructor / destructor bridge: `dtor_801C1B78` wired
            # to `mkgp2pc_dt2__dtor_801C1B78`, the bridge that calls it, is a
            # function that calls itself until the stack is gone)
            if m and d not in info and not re.match(r"mkgp2pc_(ct2?|dt[012])__", d):
                old_name.setdefault(int(m.group(1), 16), d)
        by_new = 0
        for n in sorted(missing):
            d = old_name.get(addr_of.get(n))
            if d and n not in alias:
                alias[n] = d
                by_new += 1
        print(f"current names wired to the definition under the address name: {by_new}")
        # A data label declared inside a namespace (`view9::lbl_806D15FC`
        # in src/game/mapobject/fn_8017CE1C.cpp, one namespace per type the
        # unit sees the object as) is that object. Without this every such
        # name became a stub and the unit read code bytes as its data.
        in_ns = 0
        for n in sorted(missing):
            m = re.match(r"_ZN(\d+)", n)
            if not m or n in alias:
                continue
            rest = n[m.end() + int(m.group(1)):]
            m = re.match(r"(\d+)", rest)
            if not m:
                continue
            tail = rest[m.end() + int(m.group(1)):]
            c = rest[m.end():m.end() + int(m.group(1))]
            if tail != "E":
                # A function declared inside such a namespace under the name
                # the compiler gave it (`view1::Clear__4MenuFv(void *)`) is
                # that function; anything else is a deeper name.
                if not (tail.startswith("E") and "__" in c and (c in defined or c in weak or c in ours)):
                    continue
            known = lambda x: x in defined or x in weak or x in ours or x in missing or x in info
            if not known(c):
                m = re.search(r"_(8[0-9A-Fa-f]{7})$", c)
                c = at.get(int(m.group(1), 16)) if m else None
                if c is None or not known(c):
                    continue
            alias[n] = c
            in_ns += 1
            if c not in defined and c not in weak and c not in ours:
                missing.setdefault(c, set())   # placed like any other object the sources only declare
        print(f"data names inside a namespace wired to the plain name: {in_ns}")
        # A class table that one unit names as MWCC does (through the renames
        # table, or in C) and the unit that emits it names as the host does:
        # one table. Without this the first name became an empty stub and
        # the first virtual call through it jumped to address 0.
        vt = 0
        for n in sorted(missing):
            m = re.match(r"__vt__(Q\d)?((?:\d+[A-Za-z_]\w*?)+)$", n)
            if not m or n in alias:
                continue
            host = "_ZTV" + (("N" + m.group(2) + "E") if m.group(1) else m.group(2))
            if host in defined or host in weak:
                alias[n] = host
                vt += 1
        for n in sorted(missing):
            # and the other way round, the table written as data
            m = re.match(r"_ZTV(N?)((?:\d+[A-Za-z_]\w*?)+)(E?)$", n)
            if not m or n in alias:
                continue
            parts = re.findall(r"\d+[A-Za-z_]\w*?(?=\d|$)", m.group(2))
            mw = "__vt__" + (("Q%d" % len(parts)) if m.group(1) else "") + m.group(2)
            if mw in defined or mw in weak or mw in ours:
                alias[n] = mw
                vt += 1
        print(f"class tables wired across the two spellings of their name: {vt}")
        defsyms = [f"-Wl,--defsym={n}={t}" for n, t in sorted(alias.items()) if n in missing] + thunk_defsyms
        missing = {n: u for n, u in missing.items() if n not in alias}
        print(f"wired to an existing definition (linkage or prototype mismatch): {len(defsyms)}")
        # Non-virtual thunks (`this -= N`, then the function): the host
        # compiler emits them only in the unit that defines the function, and
        # that unit often models the class without its second base.
        renamed = {}
        for f in glob.glob(os.path.join(OUT, "*.cxxsyms")):
            for line in open(f):
                a, b = line.split()
                renamed[a] = b
        this_thunks = []
        for n in sorted(missing):
            m = re.match(r"_ZThn(\d+)_(.+)$", n)
            if not m:
                continue
            t = renamed.get("_Z" + m.group(2), "_Z" + m.group(2))
            if t in defined or t in weak or t.startswith("mkgp2pc_"):
                this_thunks.append((n, int(m.group(1)), t))
        # The same thunks under address names: the rename table has them as
        # `@N@member` -> `fn_X` next to `member` -> `fn_Y` (destructors of
        # classes with a second base, referenced from data vtables).
        import json
        for unit, entries in json.load(open(os.path.join(ROOT, "tools", "extab_user_renames.json")),
                                       object_pairs_hook=lambda p: p):
            if not isinstance(entries, list):
                continue
            plain = {k: v for k, v in entries if isinstance(v, str)}
            for k, v in plain.items():
                m = re.match(r"@(\d+)@(.+)$", k)
                if m and v in missing and plain.get(m.group(2)) in defined and v not in {t[0] for t in this_thunks}:
                    this_thunks.append((v, int(m.group(1)), plain[m.group(2)]))
        missing = {n: u for n, u in missing.items() if n not in {t[0] for t in this_thunks}}
        print(f"non-virtual thunks generated: {len(this_thunks)}")
        stubs = os.path.join(OUT, "stubs.c")
        nfun, nobj = write_stubs(missing, groups, stubs)
        # Start-up functions the sources register by hand in `.ctors`
        # (`__declspec(section ".ctors") static void (*const x)() = fn;`, 29
        # of them: tables computed at start-up such as the HUD digit
        # positions). The host compiler drops the unused pointer, so they are
        # called from one generated constructor, in address order.
        ctor_fns = set()
        for base, _, names in os.walk(os.path.join(ROOT, "src")):
            for fn in names:
                if fn.endswith((".c", ".cpp")):
                    text = open(os.path.join(base, fn), encoding="utf-8", errors="replace").read()
                    if '".ctors"' in text:
                        ctor_fns |= set(re.findall(r'section\s*\(?"\.ctors"\)?\)[^=;]*=\s*(?:\([^)]*\)\s*)?&?(\w+)\s*;', text))
        ctor_sym = {n: (n if n in defined else renamed.get(f"_Z{len(n)}{n}v", f"_Z{len(n)}{n}v"))
                    for n in ctor_fns}   # C linkage, or C++ linkage (perhaps renamed to its original name)
        ctor_fns = sorted((n for n in ctor_fns if ctor_sym[n] in defined and n != "__init_cpp_exceptions"),
                          key=lambda n: ({v: k for k, v in at.items()}.get(n, 0), n))
        print(f"start-up functions registered in .ctors by hand: {len(ctor_fns)}")
        with open(stubs, "a") as f:
            for n in ctor_fns:
                f.write(f'void mkgp2pc_ctor_{n}(void) __asm__("{asm_name(ctor_sym[n])}");\n')
            f.write("__attribute__((constructor)) static void mkgp2pc_hand_ctors(void) {\n")
            for n in ctor_fns:
                f.write(f"  mkgp2pc_ctor_{n}();\n")
            f.write("}\n")
            for n, off, t in this_thunks:
                f.write(f'__asm__(".text\\n.globl {n}\\n{n}:\\n subl ${off}, 4(%esp)\\n jmp {t}\\n");\n')
        print(f"stubs generated: {nfun} functions, {nobj} objects")
        exe = os.path.join(OUT, "mkgp2-nogfx.exe" if WIN else "mkgp2-nogfx")
        rsp = os.path.join(OUT, "objects.rsp")
        with open(rsp, "w") as f:
            f.write(tc.slashes("\n".join(objs) + "\n"))
        # original data layout (port/tools/mwcc_data_layout.py)
        inputs = collections.defaultdict(list)
        # (the port's own objects too: port/platform/runtime/exported_literals.c)
        for batch in tc.batches(port_objs + objs):
            if WIN:
                rr = subprocess.run([tc.tool("objdump"), "-h"] + batch, capture_output=True, text=True)
                for line in rr.stdout.splitlines():
                    m = re.match(r"\s*\d+ mw\.\w+\.(\w+)\s+([0-9a-f]+) .* 2\*\*(\d+)$", line)
                    if m:
                        inputs[m.group(1)].append((int(m.group(2), 16), 1 << int(m.group(3))))
                continue
            rr = subprocess.run(["readelf", "-SW"] + batch, capture_output=True, text=True)
            for line in rr.stdout.splitlines():
                m = re.match(r"\s*\[\s*\d+\] mw\.\w+\.(\w+)\s+\w+\s+[0-9a-f]+ [0-9a-f]+ ([0-9a-f]+) .* (\d+)$", line)
                if m:
                    inputs[m.group(1)].append((int(m.group(2), 16), int(m.group(3))))
        lnotes = []
        script = os.path.join(OUT, "data_layout.ld")
        with open(script, "w") as f:
            f.write(mwcc_data_layout.linker_script(DATA_OBJECTS, inputs, lnotes))
        with open(os.path.join(OUT, "data_layout.notes"), "w") as f:
            f.write("\n".join(lnotes) + "\n")
        host_sizes = {}
        if WIN:
            host_sizes = win_bss_sizes(objs)
        for i in range(0, len(objs) if not WIN else 0, 200):
            rr = subprocess.run(["nm", "-S", "--defined-only", "--format=posix"] + objs[i:i + 200] + ([stubs] if False else []), capture_output=True, text=True)
            for line in rr.stdout.splitlines():
                q = line.split()
                if len(q) == 4 and q[1] in "BbCcDdRr":
                    host_sizes[q[0]] = max(host_sizes.get(q[0], 0), int(q[3], 16))
        bnotes = []
        bss_ld = os.path.join(OUT, "bss_layout.ld")
        with open(bss_ld, "w") as f:
            f.write(mwcc_data_layout.bss_script(mwcc_data_layout.original_bss(ROOT), host_sizes, bnotes, noload=not WIN))
        with open(os.path.join(OUT, "bss_layout.notes"), "w") as f:
            f.write("\n".join(bnotes) + "\n")
        print(f"zero-initialised objects kept out of the original layout (larger here): {len(bnotes)} ({os.path.relpath(OUT, ROOT)}/bss_layout.notes)")
        print(f"data objects placed at their original distances: {len(inputs) - len(lnotes)} of {len(inputs)} (rest: {os.path.relpath(OUT, ROOT)}/data_layout.notes)")
        # The game has data objects called `errno` and `time` (its C library's
        # own). Exported from the executable they would replace the host C
        # library's symbols of those names for the shared libraries too (libm
        # then stores an error code through the game's `errno` as if it were
        # a thread-local offset). Keep them out of the dynamic symbol table.
        private = os.path.join(OUT, "private_names.ver")
        host_names = sorted(n for n in ("errno", "time") if n in info) + [
            "wcslen", "wcscpy", "wcsncpy", "wcscmp", "wcschr", "wmemset", "vswprintf",  # port/compat/wchar16.c
            "rand", "srand"]  # port/compat/msl_rand.c
        with open(private, "w") as f:
            f.write("{ local: %s };\n" % " ".join(n + ";" for n in host_names))
        if GFX and WIN:
            return link_gfx_windows(stubs, thunks, cxxrt, replaced, aurora_fns, aurora_data, port_objs, objs, defsyms,
                                    script, bss_ld, set(defined) | set(weak))
        if GFX:
            gen = []
            for src in (stubs, thunks):
                o = src[:-2] + ".o"
                r = cached_cc(["clang", "-m32", "-O0", "-g", "-fcommon", "-c", src, "-o", o], src, o)
                if r.returncode != 0:
                    print(r.stderr[:2000])
                    return 1
                gen.append(o)
            link = os.path.join(OUT, "gfx_link.rsp")
            # (the sanitizer build's heap wrappers, port/sanitize/heap_redzones.c:
            # OSAllocFromHeap is wrapped for gx_shim.cpp already, which hands
            # it on to them)
            wraps = GFX_WRAPPED + GAME_WRAPPED + ("main",) + (
                tuple(n for n in SAN_WRAPPED if n not in GAME_WRAPPED) if "address" in SAN else ())
            write_link_inputs(link, "\n".join(["-no-pie", "-fcommon", "-Wl,--version-script=" + private, "-Wl,-T," + script, "-Wl,-T," + bss_ld]
                                  + (["-fsanitize=" + SAN] if SAN else [])
                                  + gen + port_objs + objs + defsyms + ["-Wl,--wrap=" + n for n in wraps]
                                  + [musyx_lib, "-lz", "-lm", "-lpthread", "-Wl,--allow-multiple-definition", "-Wl,--no-warn-rwx-segments"]) + "\n")
            return 0
        if WIN:
            # the host C++ runtime's names carry the COFF underscore
            with open(stubs, "a") as f:
                for n in cxxrt:
                    f.write(f'__asm__(".text\\n.globl {n}\\n{n}: jmp _{n}\\n");\n')
                # and the C runtime starts the program at its own spelling of main
                f.write('__asm__(".text\\n.globl _main\\n_main: jmp main\\n");\n')
            gen = [win_manifest()]
            for src in (stubs, thunks):
                o = src[:-2] + ".o"
                r = cached_cc(["clang", "-target", WIN_TARGET, "-femulated-tls", "-O0", "-g", "-fcommon", "-c", src, "-o", o], src, o)
                if r.returncode != 0:
                    print(r.stderr[:2000])
                    return 1
                win_plain_names(o, asm_only=True)
                gen.append(o)
            # --large-address-aware: main memory is mapped at 0x80000000
            # (port/nogfx/os_min.c). Static, so that the executable needs no
            # MinGW runtime DLLs next to it.
            cmd = ["clang", "-target", WIN_TARGET] + (["-fuse-ld=bfd"] if os.name == "nt" else []) + ["-g", "-static", "-Wl,--large-address-aware", "-Wl,--disable-dynamicbase", "-Wl,-T," + script, "-Wl,-T," + bss_ld,
                   "-o", exe] + gen + port_objs + ["@" + rsp] + defsyms + ([win_zlib()] if os.path.exists(win_zlib()) else []) + ["-lstdc++", "-lwinpthread", "-lws2_32", "-lwinhttp", "-Wl,--allow-multiple-definition"]
        else:
          cmd = ["clang", "-m32", "-O0", "-g", "-fcommon", "-no-pie"] + (["-fsanitize=" + SAN] if SAN else []) + (
                 ["-Wl,--wrap=" + n for n in SAN_WRAPPED] if "address" in SAN else ["-Wl,--wrap=OSAllocFromHeap"] if VALGRIND else ["-Wl,--wrap=OSFreeToHeap", "-Wl,--wrap=OSAllocFromHeap"] if LOCKSTEP else []) + ["-Wl,--version-script=" + private, "-Wl,-T," + script, "-Wl,-T," + bss_ld, "-o", exe, stubs, thunks] + port_objs + [
                 "@" + rsp] + defsyms + ["-lm", "-lpthread", "-lstdc++"] + (["-lz"] if os.path.exists("/usr/lib32/libz.so") else []) + [ "-Wl,--allow-multiple-definition", "-Wl,--no-warn-rwx-segments"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if WIN and r.returncode == 0 and win_zlib().endswith(".dll.a") and win_zlib_dll():
            shutil.copy2(win_zlib_dll(), os.path.dirname(exe))  # it does not start without it
        errs = [l for l in r.stderr.splitlines() if "error" in l or "undefined" in l]
        print(f"link: {'ok -> ' + os.path.relpath(exe, ROOT) if r.returncode == 0 else 'FAILED'}")
        if r.returncode != 0:
            link_failed = True
        seen_err = set()
        errs = [l for l in errs if not (re.sub(r"^.*(undefined reference to .*)$", r"\1", l) in seen_err or seen_err.add(re.sub(r"^.*(undefined reference to .*)$", r"\1", l)))]
        for l in errs[:60]:
            print("  " + l[:200])
    if args.dups:
        for n in sorted(dups):
            print(f"dup {n}: {len(dups[n])} definitions")
    if args.list:
        for n in sorted(groups.get(args.list, [])):
            print(f"{n}  ({len(missing[n])} users)")
    return 1 if link_failed else 0   # (exit status 0 after a failed link until 12-29)


if __name__ == "__main__":
    import signal
    if hasattr(signal, "SIGPIPE"):   # (not on Windows)
        signal.signal(signal.SIGPIPE, signal.SIG_DFL)
    sys.exit(main())
