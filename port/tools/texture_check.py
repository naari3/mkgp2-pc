#!/usr/bin/env python3
"""How textures are read, compared with the console (docs/port/texture_check.md).

    texture_check.py                 Aurora's decoding of every format beside one written from the
                                     formats' description (port/tests/gekko/tex_ref.cpp), made-up data
    texture_check.py --iso THE.iso   the disc's model textures with mip levels: their settings, and
                                     those whose smaller levels were painted by hand

The first form needs Linux and the drawing port's build (build/pc-gfx/cmake).
"""
import argparse
import collections
import os
import re
import shlex
import struct
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
GFX = os.path.join(ROOT, "build", "pc-gfx", "cmake")
OBJ = "aurora/CMakeFiles/aurora_gx.dir/lib/gfx/texture_convert.cpp.o"
FORMATS = {0: "I4", 1: "I8", 2: "IA4", 3: "IA8", 4: "RGB565", 5: "RGB5A3", 6: "RGBA8", 14: "CMPR"}


def decoding():
    out = os.path.join(ROOT, "build", "texture_check")
    os.makedirs(out, exist_ok=True)
    cmd = subprocess.run(["ninja", "-t", "commands", OBJ], cwd=GFX, capture_output=True, text=True, check=True).stdout.splitlines()[-1]
    flags = [x for x in shlex.split(cmd) if re.match(r"-[DI]|-std|-m|/|-isystem", x) and not x.endswith((".cpp", "clang++"))]
    exe = os.path.join(out, "tex_ref")
    subprocess.run(["clang++", *flags, "-O1", "-no-pie", "-Wl,--unresolved-symbols=ignore-all", "-Wl,-z,notext", "-I" + os.path.join(ROOT, "port/extern/aurora/lib"),
                    os.path.join(ROOT, "port/tests/gekko/tex_ref.cpp"), os.path.join(GFX, OBJ), os.path.join(GFX, "_deps/fmt-build/libfmt.a"), "-o", exe], check=True, cwd=GFX)
    return subprocess.run([exe]).returncode


def painted(levels, np):
    """how far the levels are from averages of the first (as Aurora's arb_mip_check; above 15 it takes them for painted)"""
    a, diff = levels[0], []
    for b in levels[1:]:
        h, w = a.shape[:2]
        y, x = np.minimum(np.arange(max(h // 2, 1)) * 2, h - 1), np.minimum(np.arange(max(w // 2, 1)) * 2, w - 1)
        y1, x1 = np.minimum(y + 1, h - 1), np.minimum(x + 1, w - 1)
        a = (a[y][:, x] + a[y1][:, x] + a[y][:, x1] + a[y1][:, x1] + 2) // 4
        diff.append(float(np.sqrt(((a - b) ** 2).mean()) / 2.56))
    return sum(diff) / len(diff) if diff else 0


def on_disc(iso):
    sys.path.insert(0, os.path.join(ROOT, "port", "hires"))
    import make_hires as M
    np, disc, found = M.np, M.Disc(iso), {}
    for name in sorted(n for n in disc.files if n.lower().endswith(".dat")):
        b = disc.read(name)
        if len(b) < 32 or struct.unpack_from(">I", b)[0] != len(b):
            try:
                b = zlib.decompress(b[8:])
            except zlib.error:
                continue
            if len(b) < 32 or struct.unpack_from(">I", b)[0] != len(b):
                continue
        size, n = struct.unpack_from(">II", b, 4)
        body, pointers = b[32:32 + size], set(struct.unpack_from(">%dI" % n, b, 32 + size))
        word = lambda at: struct.unpack_from(">I", body, at)[0]
        for p in pointers:  # a texture object's word at 0x4C points at an image record, the one at 0x54 at its level settings
            if p < 0x4C or p + 4 > len(body) or word(p) not in pointers or word(p) + 24 > len(body):
                continue
            at, w, h, fmt, mip, low, high = struct.unpack_from(">IHHIIff", body, word(p))
            if mip != 1 or fmt not in FORMATS or not (4 <= w <= 1024 and 4 <= h <= 1024 and 0 <= low <= high <= 10):
                continue
            levels = []
            key = (bytes(body[at:at + M.tex_size(w, h, fmt)]), w, h, fmt, high)
            if key not in found:
                for k in range(int(high) + 1):
                    lw, lh = max(w >> k, 1), max(h >> k, 1)
                    if at + M.tex_size(lw, lh, fmt) > len(body):
                        break
                    levels.append(M.tex_decode(body, dict(w=lw, h=lh, fmt=fmt, off=at))[0].astype(float))
                    at += M.tex_size(lw, lh, fmt)
                found[key] = [name, painted(levels, np), collections.Counter()]
            lod = word(p + 8) if p + 8 in pointers else None
            filt, bias, _, edge, aniso = struct.unpack_from(">IfBBxxI", body, lod) if lod is not None else (5, 0.0, 0, 0, 0)
            found[key][2][(filt, round(bias, 2), edge, 1 << aniso)] += 1
    uses = collections.Counter()
    for _, _, u in found.values():
        uses.update(u)
    by_hand = sorted((v for v in found.items() if v[1][1] > 15), key=lambda v: -v[1][1])
    print("%d textures with levels, %d of them painted by hand" % (len(found), len(by_hand)))
    print("settings of the %d uses:" % sum(uses.values()))
    for (filt, bias, edge, aniso), n in uses.most_common():
        print("%6d  filter %d, bias %g, %s, %d samples" % (n, filt, bias, "edge" if edge else "diagonal", aniso))
    print("painted by hand (distance from averages, samples):")
    for (_, w, h, fmt, high), (name, far, u) in by_hand:
        print("  %-28s %4dx%-4d %-6s levels 0..%d  %4.1f  %s" % (name, w, h, FORMATS[fmt], high, far, "/".join(str(x) for x in sorted({k[3] for k in u}))))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", help="list the disc's model textures with levels instead")
    a = ap.parse_args()
    return on_disc(a.iso) if a.iso else decoding()


if __name__ == "__main__":
    sys.exit(main())
