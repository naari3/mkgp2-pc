#!/usr/bin/env python3
"""Counts the GX features in the drawing states the game has been seen with.

    python3 port/tools/gx_state_census.py [pipeline_cache.db ...] [--find FEATURE]

Aurora records the GX state of every kind of draw it meets (port/tools/
pipeline_list.py). Without an argument the list that ships with the port is
read. Each line is a feature, how many of the recorded states have it, and one
state's number; --find lists the states that have it. What each feature needs from
Aurora stands in docs/port/gx_features.md.
"""
import argparse
import collections
import os
import re
import sys
import sqlite3
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT = os.path.join(HERE, "..", "gfx", "package", "initial_pipeline_cache.db")
VERSION, SIZE = 13, 2772  # PipelineConfig of lib/gx/pipeline.hpp
CMP = "never less equal lequal greater nequal gequal always".split()
CC = "CPREV APREV C0 A0 C1 A1 C2 A2 TEXC TEXA RASC RASA ONE HALF KONST ZERO".split()
CA = "APREV A0 A1 A2 TEXA RASA KONST ZERO".split()
OPS = {0: "add", 1: "sub", 8: "r8>", 9: "r8==", 10: "gr16>", 11: "gr16==", 12: "bgr24>", 13: "bgr24==", 14: "rgb8>",
       15: "rgb8=="}
BLEND = ["none", "blend", "logic", "subtract"]
SRC = ["zero", "one", "dstclr", "1-dstclr", "srcalpha", "1-srcalpha", "dstalpha", "1-dstalpha"]
DST = ["zero", "one", "srcclr", "1-srcclr", "srcalpha", "1-srcalpha", "dstalpha", "1-dstalpha"]
FOG = {0: "none", 2: "persp lin", 4: "persp exp", 5: "persp exp2", 6: "persp revexp", 7: "persp revexp2", 10: "ortho lin",
       12: "ortho exp", 13: "ortho exp2", 14: "ortho revexp", 15: "ortho revexp2"}
ATTR = ["PNMTXIDX"] + ["TEX%dMTXIDX" % i for i in range(8)] + ["POS", "NRM", "CLR0", "CLR1"] + ["TEX%d" % i for i in range(8)]
TG = ["3x4", "2x4"] + ["bump%d" % i for i in range(8)] + ["srtg"]


class Reader:
    def __init__(self, blob):
        self.b, self.p = blob, 0

    def u32(self, n=1):
        v = struct.unpack_from("<%dI" % n, self.b, self.p)
        self.p += 4 * n
        return v

    def u8(self, n):
        v = self.b[self.p:self.p + n]
        self.p += n
        return v


def features(blob):
    """the features of one recorded state, a set of texts"""
    r, f = Reader(blob), set()
    r.u32(2)
    fog, _, line, _ = r.u8(4)
    f.add("fog " + FOG.get(fog, str(fog)))
    if fog and line & 4:
        f.add("fog range adjustment")
    f.add("primitive " + ["triangles", "lines", "line strip", "points"][line & 3])
    vtx = {}
    for i in range(26):
        kind, cnt, comp, _, _, frac, le, nbt3 = r.u8(8)
        if kind and i < len(ATTR):
            vtx[ATTR[i]] = (kind, cnt, comp)
            f.add("vertex %s: %d x type %d" % (ATTR[i] if i < 9 or i > 12 else ATTR[i], cnt, comp))
    swap = [r.u32(4) for _ in range(4)]
    raw = [(r.u32(4), r.u32(4), r.u32(4), r.u8(4)[0], r.u32(4), r.u8(4)[0], r.u32(14), r.u8(4)) for _ in range(16)]
    stages = r.u32()[0]
    f.add("tev stages %d" % stages)
    chans = [(r.u32(4), r.u8(4)[0]) for _ in range(4)]
    tcg = [(r.u32(4), r.u8(4)) for _ in range(8)]
    c0, r0, op, c1, r1 = r.u32(5)
    ind = [r.u32(4) for _ in range(4)]
    n_ind = r.u32()[0]
    zfunc, cull, blend, bs, bd, logic, dst_alpha, off, scale, clamp = r.u32(10)
    zcmp, zupd, aupd, cupd = r.u8(4)
    coords, ras = set(), set()
    reg = {(k, i): (0.0, 1.0) for k in "ca" for i in range(4)}   # what each TEV register can hold
    for ca, aa, cop, cclamp, aop, aclamp, x, y in raw[:stages]:
        ks, ka, coord, tmap, chan, sras, stex, istage, ifmt, ibias, ialpha, imtx, iws, iwt = x
        for kind, o, cl in (("colour", cop, cclamp), ("alpha", aop, aclamp)):
            f.add("tev %s op %s" % (kind, OPS.get(o[0], o[0])))
            f.add("tev %s bias %s" % (kind, ["0", "+0.5", "-0.5"][o[1]]))
            f.add("tev %s scale %s" % (kind, ["1", "2", "4", "1/2"][o[2]]))
            if not cl:
                f.add("tev %s not clamped" % kind)
        crange = lambda a: reg["ca"[a & 1], a >> 1] if a < 8 else (0.0, 1.0) if a < 12 or a == 14 else (1.0, 1.0) if a == 12 else \
            (0.5, 0.5) if a == 13 else (0.0, 0.0)
        arange = lambda a: reg["a", a] if a < 4 else (0.0, 1.0) if a < 7 else (0.0, 0.0)
        out = {}
        for kind, args, get, o, cl in (("c", ca, crange, cop, cclamp), ("a", aa, arange, aop, aclamp)):
            r4 = [get(a) for a in args]
            for a in r4[:3]:
                if a[0] < 0 or a[1] > 1:
                    f.add("tev reads a register that can be outside 0..255 as a, b or c")
            low, high = min(r4[0][0], r4[1][0]), max(r4[0][1], r4[1][1])
            if o[0] == 1:
                low, high = -high, -low
            low, high = low + r4[3][0], high + r4[3][1]
            out[kind, o[3]] = (max(low, 0.0), min(high, 1.0)) if cl else (low, high)
        reg.update(out)
        last = cop[3], aop[3]
        for a in ca:
            f.add("tev colour input " + CC[a])
        for a in aa:
            f.add("tev alpha input " + CA[a])
        if 14 in ca:
            f.add("tev konst colour sel %s" % ("K%d" % (ks - 12) if 12 <= ks < 16 else "%d/8" % (8 - ks) if ks < 8 else ks))
        if 6 in aa:
            f.add("tev konst alpha sel %s" % ("%d/8" % (8 - ka) if ka < 8 else ka))
        tex = tmap < 8 and (8 in ca or 9 in ca or 4 in aa)
        if (8 in ca or 9 in ca or 4 in aa) and tmap >= 8:
            f.add("tev reads a texture that is off")
        if tex:
            coords.add(coord)
            if swap[stex] != (0, 1, 2, 3):
                f.add("tev texture swap %s" % "".join("rgba"[c] for c in swap[stex]))
        if 10 in ca or 11 in ca or 5 in aa:
            ras.add(chan)
            f.add("tev raster channel %d" % chan if chan != 0xFF else "tev raster channel null")
            if swap[sras] != (0, 1, 2, 3) and chan < 6:
                f.add("tev raster swap %s" % "".join("rgba"[c] for c in swap[sras]))
        if imtx or y[1] or iws or iwt:
            f.add("tev indirect: matrix %d, format %d, bias %d, wrap %d %d, add previous %d" % (imtx, ifmt, ibias, iws, iwt, y[1]))
    used = {i for c in ras for i in ((0, 1) if c > 8 else (c % 2,))}
    for i in range(4):
        (mat, amb, diff, attn), lit = chans[i]
        if i % 2 not in used:
            continue
        name = "alpha" if i > 1 else "colour"
        if lit:
            f.add("light %s: diffuse %s, attenuation %s" % (name, ["none", "sign", "clamp"][diff], ["spec", "spot", "none"][attn]))
            f.add("light %s ambient from %s" % (name, "vertex" if amb else "register"))
        f.add("%s material from %s" % (name, "vertex" if mat else "register"))
        if mat and "CLR%d" % (i % 2) not in vtx:
            f.add("%s material from a vertex colour the vertices do not have" % name)
        if lit and "NRM" not in vtx and diff:
            f.add("lit without normals")
    for kind, i, what in (("c", last[0], "colour"), ("a", last[1], "alpha")):
        if reg[kind, i][0] < 0 or reg[kind, i][1] > 1:
            f.add("the final %s can be outside 0..255 (%g..%g)" % (what, reg[kind, i][0] * 255, reg[kind, i][1] * 255))
    for c in sorted(coords):
        if c > 7:
            f.add("tev reads a texture without a coordinate")
            continue
        (kind, src, mtx, post), y = tcg[c]
        f.add("texgen %s from %s, matrix %s, post matrix %s%s" % (
            TG[kind] if kind < len(TG) else kind, ["pos", "nrm", "binrm", "tangent"][src] if src < 4 else "tex" if src < 12 else "coord"
            if src < 19 else "colour", "identity" if mtx == 60 else "set", "none" if post == 125 else "set", ", normalised" if y[0] else ""))
    if n_ind:
        f.add("indirect stages %d" % n_ind)
    if c0 != 7 or c1 != 7:
        f.add("alpha test %s %s %s" % (CMP[c0], ["and", "or", "xor", "xnor"][op], CMP[c1]))
        if zcmp and zupd:
            f.add("alpha test with z write")
    f.add("z test %s, write %s" % (CMP[zfunc] if zcmp else "off", "on" if zcmp and zupd else "off"))
    f.add("cull %d" % cull)
    if blend == 1:
        f.add("blend %s, %s" % (SRC[bs], DST[bd]))
    else:
        f.add("blend mode %s%s" % (BLEND[blend], " op %d" % logic if blend == 2 else ""))
    f.add("alpha write %s" % ("on" if aupd else "off"))
    if not cupd:
        f.add("colour write off")
    if dst_alpha != 0xFFFFFFFF:
        f.add("constant destination alpha")
    if r.p != len(blob):
        raise SystemExit("the layout of PipelineConfig has changed: read %d of %d bytes" % (r.p, len(blob)))
    return f


# register names of gx_fifo.py whose decoded values are worth a table (the
# rest are colours, matrices and addresses)
KINDS = ("zMode", "peControl", "alphaCompare", "dstAlpha", "blendMode", "texMode0", "texMode1", "fogParam3", "fogRange",
         "copyFilter", "copyTrigger", "dispCopyYScale", "clearAR", "clearZ", "scissorOffset", "lineptWidth", "genMode",
         "zTexMode", "zTexBias", "indMask", "fieldMask", "fieldMode", "color0Ctrl", "color1Ctrl", "alpha0Ctrl",
         "alpha1Ctrl", "texGen", "copyDst", "dualTex", "tref", "numTexGens", "numColors")


def fifo_census(paths):
    """The real register values of dumped frames (gx_fifo.bin.gz), and the
    combinations a single register does not show."""
    import subprocess
    values, combos, texfmt = collections.Counter(), collections.Counter(), collections.Counter()
    where = {}
    tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gx_fifo.py")
    for path in paths:
        text = subprocess.run([sys.executable, tool, path], capture_output=True, text=True, check=True).stdout
        now, tex, seen_tex = {}, {}, set()
        for line in text.splitlines():
            m = re.match(r"(?:BP|XF|AUR) +(\S+)\s+(.*)", line)
            if m:
                name, rest = m.groups()
                value = rest.split(" ; ", 1)[-1].strip()
                now[name] = value
                kind = re.sub(r"(?<=[a-z0-9])_\d$", "", name)
                kind = re.sub(r"^(tref|texGen|dualTex|copyFilter)\d$", r"\1", kind)
                if kind in KINDS:
                    values[(kind, value)] += 1
                    where.setdefault((kind, value), path)
                if name == "loadTexObj":
                    w = rest.split()
                    tex[w[0]] = w
                    if (w[1], w[3]) not in seen_tex:
                        seen_tex.add((w[1], w[3]))
                        texfmt[w[3]] += 1
            elif line.startswith("DRAW"):
                pe, alpha, z = now.get("peControl", ""), now.get("alphaCompare", "?"), now.get("zMode", "?")
                early = "z before" in pe
                tests = not re.fullmatch(r"alpha always \d+ and alpha always \d+", alpha) and alpha != "?"
                key = "z %s texturing, alpha test %s, %s" % ("before" if early else "after" if pe else "?",
                                                             "on" if tests else "off" if alpha != "?" else "?", z)
                combos[key] += 1
                where.setdefault(key, path)
    print("%d frames" % len(paths))
    for (kind, value), n in sorted(values.items()):
        print("%7d  %-14s %s   [%s]" % (n, kind, value, short(where[(kind, value)])))
    print("texture formats (textures per frame, summed): " + ", ".join("%s %d" % x for x in texfmt.most_common()))
    for key, n in combos.most_common():
        print("%7d draws  %s   [%s]" % (n, key, short(where[key])))


def short(path):
    return "/".join(p for p in os.path.dirname(path).split("/")[-3:] if p != "dumps")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("db", nargs="*", default=[DEFAULT])
    ap.add_argument("--find", help="list the states with a feature that holds this text, with all their features")
    ap.add_argument("--fifo", action="store_true", help="the arguments are gx_fifo.bin.gz files of dumps, or folders holding some")
    a = ap.parse_args()
    if a.fifo:
        files = []
        for p in a.db:
            files += [p] if os.path.isfile(p) else sorted(
                os.path.join(d, f) for d, _, names in os.walk(p) for f in names if f == "gx_fifo.bin.gz")
        return fifo_census(files)
    count, first, seen = collections.Counter(), {}, set()
    for path in a.db:
        db = sqlite3.connect("file:%s?mode=ro" % os.path.abspath(path), uri=True)
        for (h, blob) in db.execute("SELECT hash, config FROM pipeline_cache WHERE type = 1 AND config_version = ? ORDER BY hash", (VERSION,)):
            if h in seen or len(blob) != SIZE:
                continue
            seen.add(h)
            fs = features(blob)
            for x in fs:
                count[x] += 1
                first.setdefault(x, len(seen))
            if a.find and any(a.find in x for x in fs):
                print("%d:\n    " % len(seen) + "\n    ".join(sorted(fs)))
    if not seen:
        raise SystemExit("no state of version %d in the list (GXPipelineConfigVersion of lib/gx/pipeline.hpp)" % VERSION)
    if not a.find:
        print("%d states" % len(seen))
        for x in sorted(count):
            print("%5d  %s" % (count[x], x))


if __name__ == "__main__":
    main()
