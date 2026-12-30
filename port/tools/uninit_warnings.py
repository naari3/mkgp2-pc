#!/usr/bin/env python3
"""clang's uninitialised-variable warnings for the game's sources.

    python3 port/tools/uninit_warnings.py [DIR ...]

Every unit is checked as the port compiles it: with the patches of
port/patches in and the literals in Shift-JIS. Most lines are conditions that
go together (set and read under the same test) and harmless; how to read them
and what the console holds instead: docs/port/sanitize.md, "Uninitialised
reads". About a minute for all units.
"""
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import compile_census as cc
import link_census as lc
import sjis_literals
import source_patches

ROOT = lc.ROOT
OUT = os.path.join(ROOT, "build", "uninit")
DIRS = "game sound ui util resource triforce sysdolphin".split()
WARN = ["-Wno-everything", "-Wuninitialized", "-Wsometimes-uninitialized", "-Wconditional-uninitialized",
        "-Wuninitialized-const-reference", "-Wreturn-type", "-ferror-limit=5", "-fno-caret-diagnostics"]


def check(path):
    base = os.path.join(OUT, path.replace("/", "__"))
    ext = os.path.splitext(path)[1]
    src = os.path.join(ROOT, path)
    for convert, suffix in ((lambda out: source_patches.patched_source(path, out), ".patched"),
                            (lambda out: sjis_literals.converted_source(path, src, out), ".sjis")):
        if convert(base + suffix + ext):
            src = base + suffix + ext
    cmd = ["clang", "-target", cc.TARGET, "-fsyntax-only", "-fshort-wchar", "-malign-double"] + [
        f for f in cc.base_flags(path)[1:] if f != "-w"] + ["-I", os.path.dirname(os.path.join(ROOT, path))]
    if lc.SJIS_OVERLAY:  # headers with Japanese literals
        cmd += ["-ivfsoverlay", lc.SJIS_OVERLAY]
    cmd += ["-include", cc.COMPAT]
    if cc.is_cxx(path, cc.TARGET):
        cmd += ["-x", "c++", "-std=gnu++98", "-fexceptions", "-frtti"]
    else:
        cmd += ["-x", "c", "-std=gnu99", "-Dinline=", "-Wno-error=implicit-function-declaration",
                "-Wno-error=implicit-int", "-Wno-error=int-conversion", "-Wno-error=incompatible-pointer-types"]
    r = subprocess.run(cmd + WARN + [src], cwd=ROOT, capture_output=True, text=True, errors="replace")
    return path, r.stderr.replace(src, path).replace(ROOT + "/", "")


def main():
    os.makedirs(OUT, exist_ok=True)
    lc.SJIS_OVERLAY = sjis_literals.included_overlay(OUT)
    units = []
    for d in sys.argv[1:] or ["src/" + d for d in DIRS]:
        for base, _, names in os.walk(os.path.join(ROOT, d)):
            units += [os.path.relpath(os.path.join(base, n), ROOT) for n in names if n.endswith((".c", ".cpp"))]
    units = [u for u in units if u not in lc.REPLACED]
    lines, failed = set(), []
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for path, err in pool.map(check, sorted(units)):
            lines |= {l for l in err.splitlines() if " warning: " in l}
            failed += [f"{path}: {e}" for e in re.findall(r"error: .*", err)[:1]]
    print("\n".join(sorted(lines)))
    print(f"{len(units)} units, {len(lines)} warnings, {len(failed)} units not checked", file=sys.stderr)
    print("\n".join(failed), file=sys.stderr)


if __name__ == "__main__":
    main()
