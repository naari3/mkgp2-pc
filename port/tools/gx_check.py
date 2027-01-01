#!/usr/bin/env python3
"""Compares the graphics processor's commands of whole frames: what main.dol's
own GX library makes of the game's calls, and what the port's (gx_shim.cpp and
Aurora's GX functions) makes of the same calls (docs/port/gx_check.md).

    gx_check.py recorded.bin.* ...               needs the drawing port's build
                                                 (link_census.py --gfx --link
                                                 and cmake) for its object files
    MKGP2PC_GX_RECORD=recorded.bin MKGP2PC_GX_EVERY=120 mkgp2-nogfx ...
                                                 (the lockstep build) records them

At every draw and every copy out of the frame buffer all registers and
matrices either side has set must be equal, and every vertex byte. Written
out: each register that differs, how often, and the first place.
"""
import argparse
import collections
import glob
import multiprocessing
import os
import re
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "port", "tools"))
import gx_fifo  # noqa: E402
import gx_regs  # noqa: E402

OUT = os.path.join(ROOT, "build", "gx_check")
GFX = os.path.join(ROOT, "build", "pc-gfx", "cmake")
# what the port replaces for the renderer: found in its extra commands instead
AURORA_SIZE = {0x01: 24, 0x02: 16, 0x35: 16, 0x3B: 16, 0x03: 64, 0x21: 0, 0x3A: 0, 0x38: 9, 0x32: 4, 0x33: 4, 0x34: 8,
               0x37: 8, 0x36: 13, 0x39: 8, 0x42: 1, 0x52: 25}


def names():
    text = open(os.path.join(ROOT, "port", "lockstep", "gx_calls.h"), encoding="utf-8").read()
    text = text[text.index("#define GX_CALLS"):text.index("#define GX_UNSET")]
    return re.findall(r"\b[XG]\((\w+), \"", text)


def build():
    """The program that runs both libraries (port/tests/gekko/gx_bytes.cpp)."""
    os.makedirs(OUT, exist_ok=True)
    tests = os.path.join(ROOT, "port", "tests", "gekko")
    objs = [os.path.join(OUT, n) for n in ("gekko.o", "gx_bytes.o")]
    subprocess.run(["clang", "-m32", "-O2", "-msse2", "-mfpmath=sse", "-ffp-contract=off", "-c", tests + "/gekko.c", "-o", objs[0]], check=True)
    subprocess.run(["clang++", "-m32", "-O1", "-std=gnu++20", "-c", tests + "/gx_bytes.cpp", "-o", objs[1]], check=True)
    shim = os.path.join(GFX, "CMakeFiles", "mkgp2-gfx.dir", "gx_shim.cpp.o")
    port = [shim] + glob.glob(os.path.join(GFX, "aurora", "CMakeFiles", "aurora_gx.dir", "lib", "dolphin", "gx", "*.o"))
    defined, wanted = set(), set()
    for line in subprocess.run(["nm"] + objs + port, capture_output=True, text=True, check=True).stdout.splitlines():
        p = line.split()
        if len(p) == 2 and p[0] == "U":
            wanted.add(p[1])
        elif len(p) == 3:
            defined.add(p[2])
    wraps = ["-Wl,--wrap=" + n[7:] for n in sorted(defined) if n.startswith("__wrap_GX")]
    # the renderer and the rest of the port: functions that do nothing, variables that are 0
    data = re.compile(r"8g_config|10g_gxStateE|camera_texture|data_generation|mkgp2pc_space$|space_lowest$|wide_sprite|_hook$|peek_z_result|mkgp2pc_usage$")
    stubs = ["-Wl,--defsym=%s=%s" % (n, "gx_zero" if data.search(n) else "gx_nothing") for n in sorted(wanted - defined)
             if ("aurora" in n or "mkgp2pc" in n or n.startswith(("SDL_", "__real_"))) and not n.startswith("__real_GX")]
    exe = os.path.join(OUT, "gx_bytes")
    subprocess.run(["clang++", "-m32", "-no-pie"] + wraps + stubs + ["-Wl,--unresolved-symbols=ignore-all", "-Wl,-z,notext"] + objs +
                   port + ["-o", exe, "-lm"], check=True)
    return exe


class Side:
    """The processor's registers as one stream has left them."""

    def __init__(self):
        self.reg = {}
        self.xf, self.touched = {}, set()  # matrices, lights, colours; what changed since the last look
        self.changed = True  # anything else
        self.mask = 0xFFFFFF
        self.extra = collections.Counter()
        self.last = {}  # Aurora's own commands: their latest data
        self.tlut, self.map_tlut, self.map_format, self.tlut_format = {}, {}, {}, {}  # palettes: place -> address
        self.odd, self.fmts = [], set()
        self.lister = gx_fifo.Listing(argparse.Namespace(summary=True, draw=0, raw=True), None)

    def feed(self, d, at, end, port):
        reg = self.reg
        out = []  # what is not a register: draws, lists, cache
        while at < end:
            c = d[at]
            if c in (0x61, 0x08, 0x50):
                self.changed = True
            if c == 0x61:
                r, v = d[at + 1], int.from_bytes(d[at + 2:at + 5], "big")
                if r == 0xFE:
                    self.mask = v
                else:
                    key = ("BP", r | (0x100 if 0xE0 <= r < 0xE8 and v >> 23 else 0))  # TEV registers and constants share numbers
                    reg[key] = reg.get(key, 0) & ~self.mask | v & self.mask
                    self.mask = 0xFFFFFF
                    if r == 0x65 and not port:
                        self.tlut[v & 0x3FF] = reg["BP", 0x64]
                at += 5
            elif c == 0x08:
                v = int.from_bytes(d[at + 2:at + 6], "big")
                reg["CP", d[at + 1]] = v
                self.lister.cp(d[at + 1], v)
                if 0x70 <= d[at + 1] < 0x78:
                    self.fmts.add(d[at + 1] & 7)
                at += 6
            elif c == 0x10:
                n, a = int.from_bytes(d[at + 1:at + 3], "big") + 1, int.from_bytes(d[at + 3:at + 5], "big")
                for i, v in enumerate(struct.unpack_from(">%dI" % n, d, at + 5)):
                    self.xf[a + i] = v
                self.touched.update(range(a, a + n))
                at += 5 + 4 * n
            elif c == 0:
                at += 1
            elif c == 0x40:
                out.append((c, int.from_bytes(d[at + 1:at + 5], "big") & 0x3FFFFFFF, int.from_bytes(d[at + 5:at + 9], "big")))
                at += 9
            elif c == 0x48:
                out.append("invalidate")
                at += 1
            elif c == 0x50:
                sub = int.from_bytes(d[at + 1:at + 3], "big")
                at += 3
                if 0x10 <= sub < 0x20:
                    reg["CP", 0xA0 + sub - 0x10] = int.from_bytes(d[at + 4:at + 8], "big") & 0x3FFFFFFF
                    at += 13
                elif sub == 0x30:
                    m = d[at]
                    reg["BP", (0x94 if m < 4 else 0xB4) + (m & 3)] = (int.from_bytes(d[at + 5:at + 9], "big") & 0x3FFFFFFF) >> 5
                    self.map_tlut[m] = int.from_bytes(d[at + 21:at + 25], "big")
                    self.map_format[m] = self.tlut_format.get(self.map_tlut[m])
                    at += 34
                elif sub == 0x31:
                    self.tlut[d[at]] = (int.from_bytes(d[at + 5:at + 9], "big") & 0x3FFFFFFF) >> 5
                    self.tlut_format[d[at]] = int.from_bytes(d[at + 9:at + 13], "big")
                    at += 23
                elif sub in AURORA_SIZE:
                    self.extra[gx_fifo.AURORA[sub]] += 1
                    self.last[sub] = d[at:at + AURORA_SIZE[sub]]
                    at += AURORA_SIZE[sub]
                else:
                    raise SystemExit("Aurora command %04x" % sub)
            elif c >= 0x80:
                out.append((c, d[at + 1], d[at + 2]))
                at += 3
            else:
                raise SystemExit("command %02x at %d" % (c, at))
        return out


# Written by GXInit or for the hardware alone (sample places, caches, bounding
# box, copy settings, offset of the scissor box): not something a draw shows
NOT_DRAWN = {0x01, 0x02, 0x03, 0x04, 0x0F, 0x23, 0x24, 0x45, 0x46, 0x47, 0x48, 0x68, 0xF4, 0xF5} | set(range(0x25, 0x27)) | set(range(0x28, 0x40)) | set(range(0x49, 0xC0))
VIEWPORT = {0x101C, 0x101D, 0x101E, 0x101F}


def f32(v):
    return struct.unpack(">f", struct.pack(">I", v))[0]


def matrix_word(side, port, a):
    """A word of the transform unit's memory, the same way for both sides."""
    v = side.xf.get(a)
    if a in VIEWPORT and v is not None:
        # The offset into the processor's 2048x2048 plane: 342 in the console's
        # library, 340 in Aurora's (its renderer takes 340 off again); and the
        # largest depth: 2^24 there, 2^24-1 here
        v = f32(v)
        return v - (340 if port else 342) if a in (0x101D, 0x101E) else 16777215.0 if v == 16777216.0 else v
    return v


def drawn(side, port, fmts):
    """What a draw depends on, written the same way for both sides."""
    r = side.reg
    get = lambda n: r.get(("BP", n), 0)  # noqa: E731
    out = {k: v for k, v in r.items() if k[0] == "BP" and k[1] not in NOT_DRAWN}
    st = side.lister.st
    for a in range(21):
        out["attribute " + gx_fifo.ATTRS[a]] = gx_fifo.TYPES[st.vcd[a]] if st.vcd[a] else None
        if not st.vcd[a] or a < gx_fifo.POS:
            continue
        for f in fmts:
            v = st.vat[f][a]
            out["format %d of %s" % (f, gx_fifo.ATTRS[a])] = v
        if st.vcd[a] > 1:
            out["array of " + gx_fifo.ATTRS[a]] = (r.get(("CP", 0xA0 + a - gx_fifo.POS)), r.get(("CP", 0xB0 + a - gx_fifo.POS)))
    gen = get(0)
    maps, coords = [], set()
    for i in range((gen >> 10 & 15) + 1):
        t = get(0x28 + i // 2) >> (12 * (i & 1))
        out["stage %d colour, texture on" % i] = (t >> 7 & 7, t >> 6 & 1)
        if t >> 6 & 1:
            maps.append((t & 7, t >> 3 & 7))
            out["stage %d map, coordinate" % i] = maps[-1]
    for i in range(gen >> 16 & 7):
        t = get(0x27) >> (6 * i)
        maps.append((t & 7, t >> 3 & 7))
        out["indirect stage %d map, coordinate" % i] = maps[-1]
        coords.add(t >> 3 & 7)
        out["BP", 0x25 + i // 2] = get(0x25 + i // 2)
        out["BP", 0x0F] = get(0x0F)
    for m, coord in maps:
        base = (0x80 if m < 4 else 0xA0) + (m & 3)
        name = "map %d " % m
        out[name + "sampling"] = gx_regs.tex_mode0(get(base)), gx_regs.tex_mode1(get(base + 4))
        out[name + "size, format"] = gx_regs.tex_image0(get(base + 8))
        out[name + "address"] = get(base + 0x14) & 0x1FFFFF
        if get(base + 8) >> 20 & 15 in (8, 9, 10):
            # its address; the console always fetches 256 colours or more, the port as many as the game's object
            # says: gx_log.c looks at the image and prints TOO MANY when it uses more
            out[name + "palette"] = side.tlut.get(side.map_tlut.get(m) if port else get(base + 0x18) & 0x3FF)
            out[name + "palette format"] = side.map_format.get(m) if port else get(base + 0x18) >> 10 & 3
        if not port:
            size = get(base + 8)
            su = get(0x30 + 2 * coord), get(0x31 + 2 * coord)
            if (su[0] & 0xFFFF, su[1] & 0xFFFF) != (size & 1023, size >> 10 & 1023):
                side.odd.append((m, coord, "%dx%d" % ((size & 1023) + 1, (size >> 10 & 1023) + 1), "%dx%d" % ((su[0] & 0xFFFF) + 1, (su[1] & 0xFFFF) + 1)))
    for c in coords:
        out["size of coordinate %d (indirect)" % c] = get(0x30 + 2 * c), get(0x31 + 2 * c)
    return out


def copied(side, port, display):
    """What a copy out of the frame buffer depends on."""
    r = side.reg
    get = lambda n: r.get(("BP", n), 0)  # noqa: E731
    out = {"clear": (get(0x4F), get(0x50), get(0x51)) if get(0x52) >> 11 & 1 else None, "write masks": (get(0x41) >> 3 & 3, get(0x40) >> 4 & 1)}
    if port:
        src = struct.unpack(">4i", side.last[0x3B if display else 0x35])
        out["source"] = src
        if not display:
            w, h, fmt, mip = struct.unpack(">IIIB", side.last[0x36])
            out["target"] = w, h, fmt & 15, mip
    else:
        tl, size, trigger = get(0x49), get(0x4A), get(0x52)
        out["source"] = tl & 1023, tl >> 10 & 1023, (size & 1023) + 1, (size >> 10 & 1023) + 1
        if not display:
            half = trigger >> 9 & 1
            fmt = trigger >> 4 & 7 | trigger & 8
            out["target"] = out["source"][2] >> half, out["source"][3] >> half, fmt, half
    out["gamma, field"] = (get(0x52) >> 7 & 3, get(0x52) >> 12 & 3)
    return out


def reg_name(key):
    kind, r = key
    if kind == "BP":
        return "%s%s" % (gx_fifo.BP.get(r & 0xFF, "bp%02x" % (r & 0xFF)), " (constant)" if r & 0x100 else "")
    return gx_fifo.xf_place(r) if kind == "XF" else "cp%02x" % r


def shown(key, v):
    if v is None:
        return "not set"
    kind, r = key
    if isinstance(v, float):
        return "%g" % v
    if kind == "XF" and (r < 0x1000 or r in gx_fifo.XF_FLOAT):
        return "%08x (%g)" % (v, struct.unpack(">f", struct.pack(">I", v))[0])
    text = ""
    try:
        text = gx_regs.bp(r & 0xFF, v) if kind == "BP" else gx_regs.xf(r, v) if kind == "XF" else gx_regs.cp(r, v)
    except (IndexError, KeyError):
        pass
    return "%06x%s" % (v, " (%s)" % text if text else "")


def compare(path, diffs, total, odd):
    d = open(path, "rb").read()
    call = names()
    points = {call.index(n) for n in ("GXBegin", "GXCallDisplayList", "GXCopyTex", "GXCopyDisp")}
    points_begin = call.index("GXBegin")
    data = {i for i, n in enumerate(call) if n.startswith("GXParam")}
    sides = Side(), Side()
    unequal, state = set(), (None,)
    at = 0
    while at < len(d):
        magic, frame, n, con, port = struct.unpack_from("<5I", d, at)
        assert magic == 0x47584259
        marks = struct.unpack_from("<%dI" % n, d, at + 20)
        c0 = at + 20 + 4 * n
        p0 = c0 + con
        at = p0 + port
        ca, pa, started, due = c0, p0, False, 0
        for i in range(0, n, 4):
            k, cb, pb = marks[i], c0 + marks[i + 2], p0 + marks[i + 3]
            if k == 0xFFFF:
                started = True
                total["frames"] += 1
            if k in data:
                if started:
                    total["vertex bytes"] += cb - ca
                    due -= cb - ca
                    if d[ca:cb] != d[pa:pb]:
                        diffs["vertex data"].append((path, frame, i // 4, d[ca:cb].hex(), d[pa:pb].hex()))
            else:
                if due:  # the recording must hold every vertex of the draw before
                    diffs["vertex bytes missing"].append((path, frame, i // 4, due, 0))
                    due = 0
                a, b = sides[0].feed(d, ca, cb, False), sides[1].feed(d, pa, pb, True)
                if started and a != b:
                    diffs[call[k] + ": commands"].append((path, frame, i // 4, str(a), str(b)))
                if started and k in points:
                    total[call[k]] += 1
                    if call[k].startswith("GXCopy"):
                        x, y = (copied(sides[t], t, call[k] == "GXCopyDisp") for t in (0, 1))
                    else:
                        for w in sides[0].touched | sides[1].touched:
                            if not 0x1000 <= w < 0x1007 and matrix_word(sides[0], 0, w) != matrix_word(sides[1], 1, w):
                                unequal.add(w)
                            else:
                                unequal.discard(w)
                        sides[0].touched.clear(), sides[1].touched.clear()
                        for w in unequal:
                            diffs["XF", w].append((path, frame, i // 4, matrix_word(sides[0], 0, w), matrix_word(sides[1], 1, w)))
                        fmts = [a[-1][0] & 7] if k == points_begin else sorted(sides[1].fmts)
                        if sides[0].changed or sides[1].changed or fmts != state[0]:
                            sides[0].odd.clear()
                            state = fmts, drawn(sides[0], 0, fmts), drawn(sides[1], 1, fmts)
                            sides[0].changed = sides[1].changed = False
                        x, y = state[1:]
                        if k == points_begin:
                            due = (a[-1][1] << 8 | a[-1][2]) * sum(z[2] for z in sides[0].lister.st.layout(fmts[0]))
                        for o in sides[0].odd:
                            odd[o] += 1
                    if x != y:
                        for key in x.keys() | y.keys():
                            if x.get(key) != y.get(key):
                                diffs[key if isinstance(key, tuple) else ("copy: " if call[k][:6] == "GXCopy" else "draw: ") + key].append((path, frame, i // 4, x.get(key), y.get(key)))
            ca, pa = cb, pb
        total["bytes"] += con
        total["registers"] = max(total["registers"], len(sides[0].reg) + len(sides[0].xf))
    for k, v in sides[1].extra.items():
        total["port's own " + k] += v


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("recorded", nargs="+")
    ap.add_argument("--dol", default=os.path.join(ROOT, "build", "lockstep", "main.dol"), help="main.dol (lockstep_check.py table takes it out of the disc)")
    ap.add_argument("--no-build", action="store_true")
    a = ap.parse_args()
    exe = os.path.join(OUT, "gx_bytes") if a.no_build else build()
    where = os.path.join(OUT, "addresses.txt")
    with open(where, "w", encoding="utf-8") as f:
        for name, addr in re.findall(r"^((?:__)?GX[A-Z]\w*|__cvt_fp2unsigned) = \.text:0x(802\w+);", open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8").read(), re.M):
            f.write("%s %s\n" % (name, addr))
    diffs, total, odd = collections.defaultdict(list), collections.Counter(), collections.Counter()
    jobs = []  # pieces of about 20 MB
    for path in a.recorded:
        parts = os.path.getsize(path) // 20000000 + 1
        jobs += [(exe, a.dol, where, path, k, parts) for k in range(parts)]
    with multiprocessing.Pool() as pool:
        for d, t, o in pool.imap(one, jobs):
            for k, v in d.items():
                diffs[k] += v
            most = max(total["registers"], t["registers"])
            total.update(t)
            total["registers"] = most
            odd.update(o)
    print(", ".join("%s %d" % kv for kv in total.items()))
    for key, rows in sorted(diffs.items(), key=str):
        path, frame, entry, x, y = min(rows, key=lambda r: r[:3])
        if isinstance(key, tuple):
            x, y, name = shown(key, x), shown(key, y), "%s %02x %s" % (key[0], key[1], reg_name(key))
        else:
            name, x, y = key, str(x), str(y)
        kinds = len({str(r[3:]) for r in rows})
        print("%s: %d times, %d pairs; first %s frame %d entry %d: main.dol %s, port %s" % (name, len(rows), kinds, os.path.basename(path), frame, entry, x[:160], y[:160]))
    for (m, coord, size, su), n in sorted(odd.items()):
        print("note: map %d of %s is sampled with coordinate %d scaled for %s, %d draws (both sides)" % (m, size, coord, su, n))
    return 1 if diffs else 0


def one(job):
    exe, dol, where, path, part, parts = job
    diffs, total, odd = collections.defaultdict(list), collections.Counter(), collections.Counter()
    # the port shows the karts' shadows smoothly on purpose (gx_shim.cpp): not here
    env = dict(os.environ, MKGP2PC_SHADOW_NEAREST="1", MKGP2PC_DUMP_GX="0")
    fd, out = tempfile.mkstemp(dir=OUT)
    os.close(fd)
    try:
        subprocess.run([exe, dol, where, path, out, str(part), str(parts)], check=True, env=env)
        compare(out, diffs, total, odd)
    finally:
        os.unlink(out)
    return {k: [(path,) + r[1:] for r in v] for k, v in diffs.items()}, total, odd


if __name__ == "__main__":
    sys.exit(main())
