#!/usr/bin/env python3
"""Where the tools of the 32-bit Windows build are on this host.

The Windows executable is built with clang and the i686 MinGW-w64 runtime
(GCC's libstdc++, GNU ld) on Linux and on Windows alike. What differs is
how the tools are called and where the runtime's libraries are:

  Linux (Ubuntu packages)      Windows (WinLibs archive, port/windows/build.ps1)
  i686-w64-mingw32-objdump     objdump
  /usr/i686-w64-mingw32/lib    <toolchain>/i686-w64-mingw32/lib

    python3 port/tools/win_toolchain.py                 # what was found
    python3 port/tools/win_toolchain.py --glibc-names   # text of glibc_names.txt
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PREFIX = "i686-w64-mingw32-"
# Longest command line Windows starts is 32767 characters; batches of file
# names given to one tool stay well below it.
MAX_COMMAND = 24000
GLIBC_LIBS = ("/usr/lib32/libc.so.6", "/usr/lib32/libm.so.6", "/usr/lib32/libz.so.1")
GLIBC_LIST = os.path.join(HERE, "glibc_names.txt")


def tool(name):
    """`objdump` -> the i686 MinGW-w64 one: with the cross prefix where that
    exists (Linux), under its plain name otherwise (a native toolchain)."""
    return PREFIX + name if shutil.which(PREFIX + name) else name


def mingw_root():
    """The directory that holds the runtime's `lib` and `include`."""
    env = os.environ.get("MKGP2PC_MINGW_ROOT")
    if env:
        return env
    if os.path.isdir("/usr/i686-w64-mingw32/lib"):
        return "/usr/i686-w64-mingw32"
    gcc = shutil.which(PREFIX + "gcc")
    if gcc:
        root = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(gcc))), "i686-w64-mingw32")
        if os.path.isdir(os.path.join(root, "lib")):
            return root
    raise SystemExit("the i686 MinGW-w64 runtime was not found: neither /usr/i686-w64-mingw32 nor "
                     "i686-w64-mingw32-gcc on PATH (docs/port/build.md)")


def mingw_lib(name=""):
    return os.path.join(mingw_root(), "lib", name)


def slashes(path):
    """Forward slashes, for a path that goes into generated text (a response
    file, a #line directive): a backslash is an escape character there."""
    return path.replace("\\", "/") if os.sep == "\\" else path


def batches(files, n=200):
    """`files` in runs of at most `n` names and MAX_COMMAND characters."""
    run, size = [], 0
    for f in files:
        if run and (len(run) >= n or size + len(f) + 1 > MAX_COMMAND):
            yield run
            run, size = [], 0
        run.append(f)
        size += len(f) + 1
    if run:
        yield run


def run_batched(cmd, files, n=200):
    """Standard output of `cmd + files`, run batch by batch."""
    return "".join(subprocess.run(cmd + b, capture_output=True, text=True).stdout for b in batches(files, n))


def glibc_names():
    """Names the 32-bit glibc, libm and zlib export: read from the libraries
    where they are installed (a Linux build machine), from the list kept
    beside this file otherwise."""
    if all(os.path.exists(lib) for lib in GLIBC_LIBS):
        names = set()
        for lib in GLIBC_LIBS:
            r = subprocess.run(["llvm-nm", "-D", "--defined-only", "--format=posix", lib], capture_output=True, text=True)
            names |= {line.split()[0].split("@")[0] for line in r.stdout.splitlines() if line.split()}
        return names
    with open(GLIBC_LIST, encoding="utf-8") as f:
        return {line.strip() for line in f if line.strip() and not line.startswith("#")}


def main():
    if "--glibc-names" in sys.argv:
        if not all(os.path.exists(lib) for lib in GLIBC_LIBS):
            raise SystemExit("needs " + ", ".join(GLIBC_LIBS))
        head = [line for line in open(GLIBC_LIST, encoding="utf-8") if line.startswith("#")]
        sys.stdout.write("".join(head) + "\n".join(sorted(glibc_names())) + "\n")
        return 0
    print("runtime:", mingw_root())
    for name in ("gcc", "g++", "objdump", "objcopy", "windres", "ar"):
        print(f"{name}: {shutil.which(tool(name)) or 'NOT FOUND'}")
    for name in ("clang", "clang++", "llvm-nm", "llvm-objcopy", "c++filt", "cmake", "ninja"):
        print(f"{name}: {shutil.which(name) or 'NOT FOUND'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
