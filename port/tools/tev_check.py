#!/usr/bin/env python3
"""Compares the last step of drawing, from the chip's settings to the colour
of a pixel, with the console's calculation in whole numbers
(docs/port/tev_check.md).

    tev_check.py                          the list of prepared pipelines, with made-up constants
    tev_check.py --seen build/gx_play     the draws of recorded frames (gx_play.py), with their
                                          own constants and fog

For every different state the pixel shader that Aurora writes (its own
function, from the drawing build's object files) is compiled as C++ and run
beside port/tests/gekko/tev_ref.cpp on the same textures, vertex colours,
depths and colours behind. Needs Linux and the drawing port's build
(build/pc-gfx/cmake). No disc image and nothing of the game's for the first
form.
"""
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

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "port", "tools"))
import gx_fifo  # noqa: E402
from gx_state_census import DEFAULT, SIZE, VERSION, Reader  # noqa: E402

OUT = os.path.join(ROOT, "build", "tev_check")
GFX = os.path.join(ROOT, "build", "pc-gfx", "cmake")
ANY = -9999  # a constant the recorded frame does not show
# what registers hold that a frame does not set: the swap tables of GXInit
INIT = {0xF6: 4, 0xF7: 14, 0xF8: 0, 0xF9: 12, 0xFA: 5, 0xFB: 13, 0xFC: 10, 0xFD: 14}
CHANNEL = {0: 0, 1: 1, 5: 7, 6: 8, 7: 6}  # of the register, as GXChannelID

DUMP = r"""
#include <cstdint>
#include <cstdio>
#include <string>
enum AuroraLogLevel : int {};
namespace aurora {
void log_internal(AuroraLogLevel, char const* m, char const* s, unsigned l) { fprintf(stderr, "%s %.*s\n", m, (int)l, s); }
namespace gfx { unsigned align_uniform(unsigned v) { return v; } }
namespace gx {
struct ShaderConfig;
enum class DstAlphaMode : uint8_t { None };
std::string build_shader_source(const ShaderConfig&, DstAlphaMode, uint32_t);
}
}
int main(int, char** v) {
  FILE* f = fopen(v[1], "rb");
  alignas(8) static uint8_t b[SIZE];
  while (fread(b, sizeof b, 1, f) == 1) {
    auto s = aurora::gx::build_shader_source(*(aurora::gx::ShaderConfig*)(b + 8), aurora::gx::DstAlphaMode::None, UINT32_MAX);
    printf("@@@\n%s\n", s.c_str());
  }
}
"""


def shader_texts(blobs):
    """the shader of each state, as Aurora writes it"""
    with open(os.path.join(OUT, "states.bin"), "wb") as f:
        f.write(b"".join(blobs))
    src, exe = os.path.join(OUT, "dump.cpp"), os.path.join(OUT, "dump")
    with open(src, "w") as f:
        f.write(DUMP)
    gx = os.path.join(GFX, "aurora", "CMakeFiles", "aurora_gx.dir", "lib", "gx")
    subprocess.run(["clang++", "-m32", "-std=gnu++20", "-DSIZE=%d" % SIZE, "-no-pie", "-Wl,--unresolved-symbols=ignore-all", "-Wl,-z,notext", src] +
                   [os.path.join(gx, n) for n in ("shader.cpp.o", "shader_info.cpp.o", "attr_fmt.cpp.o")] +
                   [os.path.join(GFX, "_deps", "fmt-build", "libfmt.a"), "-o", exe], check=True)
    text = subprocess.run([exe, os.path.join(OUT, "states.bin")], capture_output=True, text=True, check=True).stdout
    return text.split("@@@\n")[1:]


def shaders(blobs):
    """only the pixel shader of each"""
    return [s[s.index("@fragment"):].strip() for s in shader_texts(blobs)]


def as_cpp(shader):
    """the body of a pixel shader in C++ (clang's vector types have WGSL's .rgb)"""
    b = shader[shader.index("{") + 1:shader.rindex("}")]
    b = re.sub(r"//[^\n]*", "", b)
    b = re.sub(r"\n *var tex\d_uv[^\n]*", "", b)
    b = re.sub(r"textureSampleBias\(tex(\d),[^;]*\);", r"in.tex[\1];", b)
    b = re.sub(r"(?<![\w.])(\d+\.\d+)", r"\1f", b)
    b = re.sub(r"var (\w+): (\w+);", r"\2 \1{};", b)
    b = re.sub(r"\b(var|let) ", "auto ", b)
    return b.replace("vec4f(", "mk4(").replace("round(", "round_(").replace("discard;", "gone = true; return prev;")


def state_words(blob, fn):
    """what tev_ref.cpp reads of a state: PipelineConfig of lib/gx/pipeline.hpp"""
    r = Reader(blob)
    r.u32(2)
    fog = r.u8(4)[0]
    r.u8(26 * 8)
    swap = [r.u32(4) for _ in range(4)]
    raw = [(r.u32(4), r.u32(4), r.u32(4), r.u8(4)[0], r.u32(4), r.u8(4)[0], r.u32(14), r.u8(4)) for _ in range(16)]
    n = r.u32()[0]
    for _ in range(4 + 8):
        r.u32(4), r.u8(4)
    alpha = r.u32(5)
    r.u32(4 * 4 + 1)
    zfunc, _, blend, bs, bd = r.u32(5)
    r.u32(5)
    zcmp, zupd, _, cupd = r.u8(4)
    out = [fn, fog] + [x for s in swap for x in s] + [n]
    for cargs, aargs, cop, cclamp, aop, aclamp, x, y in raw[:n]:
        if x[11] or y[1]:
            raise SystemExit("a state with indirect textures: tev_ref.cpp does not have them")
        out += [*cargs, *aargs, *cop, cclamp, *aop, aclamp, *x[:7]]
    return out + [*alpha, zfunc, blend, bs, bd, zcmp, zupd, cupd]


def key(fog, stages, alpha):
    """a state by what it does, to find a recorded draw's shader"""
    out = []
    for ca, aa, cop, ccl, aop, acl, ks, ka, tmap, chan, sras, stex in stages:
        tex, ras = 8 in ca or 9 in ca or 4 in aa, 10 in ca or 11 in ca or 5 in aa
        out.append((ca, aa, cop, bool(ccl), aop, bool(acl), ks if 14 in ca else 0, ka if 6 in aa else 0, (tmap if tmap < 8 else 255) if tex else 0,
                    chan if ras else 0, sras if ras and chan < 6 else 0, stex if tex and tmap < 8 else 0))
    c0, r0, op, c1, r1 = alpha
    return fog, tuple(out), (c0, 0 if c0 == 7 else r0, 0 if c0 == c1 == 7 else op, c1, 0 if c1 == 7 else r1)


def key_of_words(s):
    swap, n, at, stages = [tuple(s[2 + 4 * i:6 + 4 * i]) for i in range(4)], s[18], 19, []
    for _ in range(n):
        x = s[at:at + 25]
        at += 25
        chan = {4: 0, 5: 1, 2: 0, 3: 1, 255: 6}.get(x[22], x[22])
        stages.append((tuple(x[:4]), tuple(x[4:8]), tuple(x[8:12]), x[12], tuple(x[13:17]), x[17], x[18], x[19], x[21], chan, swap[x[23]], swap[x[24]]))
    return key(s[1], stages, s[at:at + 5])


class Frame(gx_fifo.Listing):
    """the state and the constants at every draw of a recorded frame"""

    def __init__(self):
        super().__init__(argparse.Namespace(summary=True, at=None, raw=False, draw=0, verts=False, picture=None), None)
        self.bp, self.tev, self.konst = dict(INIT), {}, {}
        self.found, self.unknown = collections.Counter(), 0

    def emit(self, *a, **k):
        pass

    def decoded(self, text, fn, reg, v):
        if text.startswith("BP"):
            v &= 0xFFFFFF
            self.bp[reg] = v
            if 0xE0 <= reg < 0xE8:
                i, lo, hi = (reg - 0xE0) // 2, v & 0x7FF, v >> 12 & 0x7FF
                if v >> 23:
                    into, lo, hi = self.konst, lo & 255, hi & 255
                else:
                    into, lo, hi = self.tev, (lo & 1023) - (lo & 1024), (hi & 1023) - (hi & 1024)
                into[i, 2 if reg & 1 else 0], into[i, 1 if reg & 1 else 3] = lo, hi
        return ""

    def draw(self, off, cmd, count, data, how=""):
        b = self.bp
        try:
            ksel = [b[0xF6 + i] for i in range(8)]
            swap = [(ksel[2 * i] & 3, ksel[2 * i] >> 2 & 3, ksel[2 * i + 1] & 3, ksel[2 * i + 1] >> 2 & 3) for i in range(4)]
            stages = []
            for i in range((b[0] >> 10 & 15) + 1):
                c, a, t, k = b[0xC0 + 2 * i], b[0xC1 + 2 * i], b[0x28 + i // 2] >> 12 * (i & 1), ksel[i // 2] >> (4 + 10 * (i & 1))
                ops = [(8 + (v >> 20 & 3) * 2 + (v >> 18 & 1), 0, 0, v >> 22 & 3) if v >> 16 & 3 == 3 else
                       (v >> 18 & 1, v >> 16 & 3, v >> 20 & 3, v >> 22 & 3) for v in (c, a)]
                stages.append(((c >> 12 & 15, c >> 8 & 15, c >> 4 & 15, c & 15), (a >> 13 & 7, a >> 10 & 7, a >> 7 & 7, a >> 4 & 7),
                               ops[0], c >> 19 & 1, ops[1], a >> 19 & 1, k & 31, k >> 5 & 31, t & 7 if t >> 6 & 1 else 255,
                               CHANNEL[t >> 7 & 7], swap[a & 3], swap[a >> 2 & 3]))
            f3, ac, bm, z = b.get(0xF1, 0), b[0xF3], b[0x41], b[0x40]
        except KeyError:
            self.unknown += count
            return
        fog = (f3 >> 21 & 7) | (f3 >> 20 & 1) << 3
        mode = (3 if bm >> 11 & 1 else bm & 1, bm >> 8 & 7, bm >> 5 & 7, z & 1, z >> 4 & 1, bm >> 3 & 1)
        vals = [t.get((i, k), ANY) for t in (self.konst, self.tev) for i in range(4) for k in range(4)]
        col = b.get(0xF2, 0)
        vals += [b[0xEE], b[0xEF], b[0xF0] & 31, f3, col >> 16 & 255, col >> 8 & 255, col & 255] if fog and 0xEE in b else [ANY] + [0] * 6
        self.found[key(fog, stages, (ac >> 16 & 7, ac & 255, ac >> 22 & 3, ac >> 19 & 7, ac >> 8 & 255)), mode, tuple(vals)] += count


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
    return path, f.found, f.unknown


def seen(folders, states):
    """the states of recorded frames with the constants they had, and a name for each"""
    known = {}
    for s in states:
        known.setdefault(key_of_words(s), s)
    files = [os.path.join(d, n) for top in folders for d, _, names in os.walk(top) for n in names if n == "gx_fifo.bin.gz"]
    total, unknown, missing = {}, 0, collections.Counter()
    with concurrent.futures.ProcessPoolExecutor() as ex:
        for path, found, u in ex.map(read_frame, sorted(files), chunksize=2):
            unknown += u
            for (k, mode, vals), n in found.items():
                e = total.setdefault((k, mode), {}).setdefault(vals, [0, path])
                e[0] += n
    rows, names = [], []
    for (k, mode), vals in total.items():
        if k not in known:
            missing[k] += 1
            continue
        s = list(known[k])
        s[len(s) - 6:] = mode
        rows.append(s + [len(vals)] + [x for v in vals for x in v])
        places = sorted({p.split(os.sep)[-4] for _, p in vals.values()})
        names.append("%d vertices, %s" % (sum(n for n, _ in vals.values()), " ".join(places[:3]) + (" ..." if len(places) > 3 else "")))
    print("%d frames, %d states in them (%d not in the list), %d vertices with registers the frame does not show" % (len(files), len(total), len(missing), unknown))
    return rows, names


def fog_divisor():
    """what the built Aurora divides the constant B's register by"""
    path = os.path.join(GFX, "aurora_changed", "regs.cpp")
    if not os.path.exists(path):
        path = os.path.join(ROOT, "port", "extern", "aurora", "lib", "gx", "regs.cpp")
    with open(path) as f:
        return re.search(r"static_cast<float>\(b_m\) / (\d+)", f.read()).group(1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--seen", action="append", default=[], help="a folder of recorded frames (gx_play.py)")
    ap.add_argument("--samples", type=int, default=20000, help="pixels for each state")
    ap.add_argument("--worst", type=int, default=5, help="how many states to write out")
    ap.add_argument("--fog-b", default="", help="divide fog constant B by this instead (8388638: Aurora's own)")
    a = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    db = sqlite3.connect("file:%s?mode=ro" % os.path.abspath(DEFAULT), uri=True)
    blobs = [b for b, in db.execute("SELECT config FROM pipeline_cache WHERE type = 1 AND config_version = ? ORDER BY hash", (VERSION,)) if len(b) == SIZE]
    if not blobs:
        raise SystemExit("no state of version %d in the list" % VERSION)
    number = {}
    states = list(dict.fromkeys(tuple(state_words(b, number.setdefault(s, len(number)))) for b, s in zip(blobs, shaders(blobs))))
    print("%d prepared pipelines: %d different ways to a pixel's colour, %d shaders" % (len(blobs), len(states), len(number)))
    with open(os.path.join(OUT, "shaders.inc"), "w") as f:
        f.write("typedef vec4f (*Fn)(const Ubuf&, const In&, bool&);\n")
        for s, i in number.items():
            f.write("static vec4f fs%d(const Ubuf& ubuf, const In& in, bool& gone) {%s}\n" % (i, as_cpp(s)))
        f.write("static const Fn g_fn[] = {%s};\n" % ",".join("fs%d" % i for i in range(len(number))))
    exe = os.path.join(OUT, "tev_ref")
    subprocess.run(["clang++", "-O1", "-msse2", "-ffp-contract=off", "-I" + OUT, "-o", exe, os.path.join(ROOT, "port", "tests", "gekko", "tev_ref.cpp")], check=True)
    rows, names = seen(a.seen, states) if a.seen else ([list(s) + [0] for s in states], [""] * len(states))
    path = os.path.join(OUT, "input.txt")
    with open(path, "w") as f:
        f.write("%d\n" % len(rows) + "".join(" ".join(str(int(x)) for x in r) + "\n" for r in rows))
    runs = [(smooth, lerp) for smooth in "01" for lerp in "01"]

    def run(how):
        return subprocess.run([exe, path, str(a.samples), *how, a.fog_b or fog_divisor()], capture_output=True, text=True, check=True).stdout.splitlines()
    with concurrent.futures.ThreadPoolExecutor() as ex:
        results = list(ex.map(run, runs))
    worst, count, edge = {}, collections.Counter(), 0
    for lines in results:
        for line in lines:
            n, step, *c = line.split(" ", 9)
            count.update({i: int(x) for i, x in enumerate(c[:6])})
            edge += int(c[6])
            if int(step) > worst.get(int(n), (-1, ""))[0]:
                worst[int(n)] = int(step), c[7]
    all_ = sum(count.values()) + edge
    print("%d pixels: " % all_ + ", ".join("%s: %.3f %%" % (t, 100 * count[i] / all_) for i, t in enumerate(("equal", "1 of 255", "2", "3 or 4", "5 to 8", "more"))) +
          ", at the alpha test's limit (one shows the pixel, the other does not): %.3f %%" % (100 * edge / all_))
    print("states by their greatest difference: " + ", ".join("%d: %d" % x for x in sorted(collections.Counter(w for w, _ in worst.values()).items())))
    for n, (step, text) in sorted(worst.items(), key=lambda x: -x[1][0])[:a.worst]:
        if step > 2:
            print("%3d of 255  %s %s" % (step, names[n], text))


if __name__ == "__main__":
    main()
