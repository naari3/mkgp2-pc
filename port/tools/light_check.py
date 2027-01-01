#!/usr/bin/env python3
"""The lighting of recorded frames: Aurora's shader lines beside the chip's whole numbers.

    python3 port/tools/gx_play.py gp ch attract --menus --iso THE.iso --jobs 3 --at 60,1200,2400
    python3 port/tools/light_check.py build/gx_play

Takes every set of lights, ambient and material colour that a recorded draw
was lit with, compiles the lines Aurora writes into the vertex shader of the
prepared pipelines as C++ and compares them with port/tests/gekko/light_ref.cpp.
The vertex normals are in the disc's arrays, which the recordings leave out:
every set gets normals of all directions, 0.1 to 1,000 around the model's
place. docs/port/tev_check.md "Lighting". Linux, needs the drawing build."""
import argparse
import collections
import concurrent.futures
import gzip
import os
import re
import sqlite3
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import gx_fifo  # noqa: E402
import tev_check  # noqa: E402

BLOCK = re.compile(r"\n    \{\n      var lighting = ubuf\.cc(\d)_amb;.*?\n      out\.cc\d(\S*) = [^\n]*\n    \}", re.S)


def formulas():
    """{(channel, highlight): [the lines]} of every prepared pipeline"""
    db = sqlite3.connect("file:%s?mode=ro" % os.path.abspath(tev_check.DEFAULT), uri=True)
    blobs = [b for b, in db.execute("SELECT config FROM pipeline_cache WHERE type = 1 AND config_version = ?", (tev_check.VERSION,))
             if len(b) == tev_check.SIZE]
    out = {}
    for text in tev_check.shader_texts(blobs):
        vertex = text[text.index("fn vs_main"):text.index("@fragment")]
        if vertex.count("var lighting") != len(BLOCK.findall(vertex)):
            raise SystemExit("a kind of lighting this check does not know:\n" + vertex)
        for m in BLOCK.finditer(vertex):
            if "var diff = max(0.0, dot(ldir, mv_nrm))" not in m.group(0) and "var diff = 1.0" not in m.group(0):
                raise SystemExit("a diffuse setting this check does not know:\n" + m.group(0))
            kinds = out.setdefault((int(m.group(1)), "var diff = 1.0" in m.group(0)), [])
            if m.group(0) not in kinds:
                kinds.append(m.group(0))
    return out


def as_cpp(s):
    s = re.sub(r"(?<![\w.])(\d+\.\d+)", r"\1f", s)
    s = re.sub(r"var (\w+): f32;", r"float \1;", s)
    return re.sub(r"\bvar ", "auto ", s).replace("for (auto i", "for (u32 i").replace("vec3f(", "mk3(").replace(";;", ";")


class Frame(gx_fifo.Listing):
    def __init__(self):
        super().__init__(argparse.Namespace(summary=True, at=None, raw=False, draw=0, verts=False, picture=None), None)
        self.sets, self.other = collections.Counter(), collections.Counter()

    def emit(self, *a, **k):
        pass

    def decoded(self, *a):
        return ""

    def draw(self, off, cmd, count, data, how=""):
        x = self.xf
        for c in range(x.get(0x1009, 0)):
            v = x.get(0x100E + c)
            if v is None or not v >> 1 & 1:
                continue
            diffuse, attenuated, spot = v >> 7 & 3, v >> 9 & 1, v >> 10 & 1
            lights = [0x600 + 16 * i for i in range(8) if (v >> 2 & 15 | (v >> 11 & 15) << 4) >> i & 1]
            if not attenuated or (diffuse, spot) not in ((2, 1), (0, 0)) or any(a + i not in x for a in lights for i in range(3, 16)):
                self.other["diffuse %d, attenuation %s" % (diffuse, ("spot" if spot else "highlight") if attenuated else "none")] += count
                continue
            colour = lambda w: tuple(w >> s & 255 for s in (24, 16, 8, 0))  # noqa: E731
            m = (self.mtx & 63) * 4
            # the places to 10 units: what a set of lights does changes slowly with them
            place = tuple(round(self.xff(m + 4 * r + 3), -1) + 0.0 for r in range(3))
            row = [c, int(not spot), len(lights), *colour(x.get(0x100A + c, 0)), *(colour(x.get(0x100C + c, 0)) if not v & 1 else (255,) * 4), *place]
            for a in lights:
                row += [self.xff(a + i) for i in (*range(10, 16), *range(4, 10))] + list(colour(x[a + 3]))
            self.sets[tuple(row)] += count


def read_frame(path):
    f = Frame()
    with gzip.open(path) as g:
        d = g.read()
    at = 8
    while at + 8 <= len(d):
        kind, size = struct.unpack("<II", d[at:at + 8])
        piece = d[at + 8:at + 8 + size]
        at += 8 + size
        if kind == 2:
            f.state(piece)
        elif kind == 0:
            try:
                f.stream(piece)
            except gx_fifo.Stop:
                pass
    return f.sets, f.other


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("recorded", nargs="+", help="folders of gx_play.py")
    ap.add_argument("--every", type=int, default=1, help="only each N-th frame")
    ap.add_argument("--samples", type=int, default=200, help="vertices for each set")
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    a = ap.parse_args()
    os.makedirs(tev_check.OUT, exist_ok=True)
    known, fns = {}, []
    for k, texts in sorted(formulas().items()):
        known[k] = range(len(fns), len(fns) + len(texts))
        fns += texts
    with open(os.path.join(tev_check.OUT, "lighting.inc"), "w") as f:
        for i, s in enumerate(fns):
            f.write("static void light%d(const Ubuf& ubuf, vec3f mv_pos, vec3f mv_nrm, vec4f in_clr0, Out& out) {%s}\n" % (i, as_cpp(s)))
        f.write("static void (*const g_fn[])(const Ubuf&, vec3f, vec3f, vec4f, Out&) = {%s};\n" % ",".join("light%d" % i for i in range(len(fns))))
    exe = os.path.join(tev_check.OUT, "light_ref")
    subprocess.run(["clang++", "-O1", "-msse2", "-ffp-contract=off", "-I" + tev_check.OUT, "-o", exe,
                    os.path.join(ROOT, "port", "tests", "gekko", "light_ref.cpp")], check=True)

    files = sorted(os.path.join(d, n) for top in a.recorded for d, _, names in os.walk(top) for n in names if n == "gx_fifo.bin.gz")[::a.every]
    sets, other = {}, collections.Counter()
    with concurrent.futures.ProcessPoolExecutor(a.jobs) as ex:
        for path, (s, o) in zip(files, ex.map(read_frame, files, chunksize=2)):
            other += o
            for k, n in s.items():
                sets.setdefault(k, path)
    rows = [(f, *k) for k in sets for f in known[k[0], bool(k[1])]]
    places = [sets[k] for k in sets for f in known[k[0], bool(k[1])]]
    path = os.path.join(tev_check.OUT, "lights.txt")
    parts = [range(i, len(rows), a.jobs) for i in range(a.jobs)]

    def run(part):
        with open(path + str(part.start), "w") as f:
            f.writelines(" ".join("%.9g" % x for x in rows[i]) + "\n" for i in part)
        r = subprocess.run([exe, path + str(part.start), str(a.samples)], capture_output=True, text=True, check=True).stdout.splitlines()
        return [(part[i], *map(int, line.split()[1:])) for i, line in enumerate(r)]
    with concurrent.futures.ThreadPoolExecutor() as ex:
        results = sorted(r for part in ex.map(run, parts) for r in part)
    if len(results) != len(rows):
        raise SystemExit("light_ref stopped early")
    print("%d frames, %d sets of lights and colours, %d formulas" % (len(files), len(sets), len(fns)))
    for spec, name in enumerate(("angle and distance", "highlight")):
        mine = [r for r in results if rows[r[0]][2] == spec]
        total = sum(sum(r[1:7]) for r in mine) or 1
        print("%-18s %d sets, lights %s: " % (name, len(mine), sorted({rows[r[0]][3] for r in mine})) +
              ", ".join("%s: %.3f %%" % (n, 100 * sum(r[1 + i] for r in mine) / total) for i, n in enumerate(("equal", "1", "2", "3", "4", "5 or more"))) +
              ", not a number: %d" % sum(r[7] for r in mine))
    for r in sorted(results, key=lambda r: -r[8])[:3]:
        print("  at most %d: %s, %s" % (r[8], os.path.relpath(places[r[0]], ROOT), " ".join("%.6g" % x for x in rows[r[0]])[:400]))
    for k, n in other.most_common():
        print("  not compared: %s, %d vertices" % (k, n))


if __name__ == "__main__":
    main()
