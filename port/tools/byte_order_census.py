#!/usr/bin/env python3
"""Run the port's byte-order converters over every file of the disc and count.

  python3 -I port/tools/byte_order_census.py ISO [--jobs 4]

data_loaded.c and hsd_archive.c are built with a counter in their swap
functions (in a temporary directory; the sources are not changed). For each
file the counts say which bytes were swapped, so three kinds of mistake show:

  twice    bytes swapped more than once (a table that runs into the next)
  outside  swaps past the end of the file
  left     bytes that are not zero and were never swapped

"left" is a list to read, not an error: colours, flags stored as bytes and
the texts of a file belong there. For model files it is given per block as
function / block size: offset x number of places. A multi-byte field in that
list is a leak. Takes about a minute. Exit status 1 for twice or outside.

What a program cannot see: arrays that stay big-endian on purpose (vertices,
display lists, textures) and are then read on the CPU. For those, search
the game's code for the readers (docs/port/census.md section 60).
"""
import argparse
import collections
import ctypes
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from multiprocessing import Pool

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
DATA = os.path.join(PORT, "platform", "data")

HARNESS = r"""
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
static uint8_t* base; static uint32_t size;
uint8_t cnt[1 << 26]; uint32_t blk[3 << 20]; int nblk, outside, crashed;
static sigjmp_buf back;
static void caught(int s) { (void)s; siglongjmp(back, 1); }
void census_note(const void* p, int n) {
  long o = (const uint8_t*)p - base;
  if (o < 0 || o + n > (long)size) { outside++; siglongjmp(back, 1); }
  while (n--) { if (cnt[o + n] < 250) cnt[o + n]++; }
}
void census_block(uint32_t o, uint32_t n, int line) {
  if (nblk < 1 << 20) { blk[nblk * 3] = o; blk[nblk * 3 + 1] = n; blk[nblk++ * 3 + 2] = line; }
}
void mkgp2pc_data_loaded(int, void*, uint32_t);
void mkgp2pc_hsd_archive(void*);
void census_run(int kind, void* b, uint32_t n, uint32_t arg, void* archive) {
  base = b; size = n; memset(cnt, 0, n); nblk = outside = crashed = 0;
  signal(SIGSEGV, caught); signal(SIGABRT, caught);
  if (sigsetjmp(back, 1)) { crashed = 1; return; }
  if (archive) mkgp2pc_hsd_archive(archive); else mkgp2pc_data_loaded(kind, b, arg);
}
"""


def build(tmp):
    """The two converters with their swaps counted, as a shared library."""
    note = "void census_note(const void*, int); void census_block(unsigned, unsigned, int);\n"
    text = open(os.path.join(DATA, "data_loaded.c")).read()
    for bits in (16, 32):
        text, n = re.subn(r"(static void swap%d\(void\* p\) \{\n)" % bits,
                          r"\1  census_note(p, %d);\n" % (bits // 8), text)
        assert n == 1, "data_loaded.c: swap%d not found" % bits
    open(os.path.join(tmp, "dl.c"), "w").write(note + "#line 1\n" + text)
    text = open(os.path.join(DATA, "hsd_archive.c")).read()
    for bits in (16, 32):
        text, n = re.subn(r"(static void s%d\(Ctx\* c, uint32_t o\) \{\n)" % bits,
                          r"\1  census_note(c->d + o, %d);\n" % (bits // 8), text)
        assert n == 1, "hsd_archive.c: s%d not found" % bits
    text, n = re.subn(r"static int enter\(Ctx\* c, uint32_t o, uint32_t size\) \{",
                      "static int enter_(Ctx* c, uint32_t o, uint32_t size, int line) {", text)
    assert n == 1, "hsd_archive.c: enter not found"
    text, n = re.subn(r"(  c->map\[o\] \|= 1;\n  return 1;\n\})",
                      r"  census_block(o, size, line);\n\1\n#define enter(c, o, n) enter_(c, o, n, __LINE__)", text)
    assert n == 1, "hsd_archive.c: end of enter not found"
    open(os.path.join(tmp, "ha.c"), "w").write(note + "#line 1\n" + text)
    open(os.path.join(tmp, "h.c"), "w").write(HARNESS)
    subprocess.run(["clang", "-shared", "-fPIC", "-O1", "-w", "-I" + os.path.join(PORT, "platform", "include"),
                    "h.c", "dl.c", "ha.c", "-o", "census.so"], cwd=tmp, check=True)
    # the function each line belongs to, in the numbering __LINE__ gives
    owner, name = [""], ""
    for line in text.split("\n"):
        m = re.match(r"static \w+ (\w+)\(.*\{", line)
        name = m.group(1) if m else name
        owner.append(name)
    return owner


def disc_files(iso):
    with open(iso, "rb") as f:
        f.seek(0x424)
        off, size = struct.unpack(">II", f.read(8))
        f.seek(off)
        t = f.read(size)
    n = struct.unpack(">I", t[8:12])[0]
    names, out, stack = t[n * 12:], [], [(n, "")]
    for i in range(1, n):
        while i >= stack[-1][0]:
            stack.pop()
        a, b, c = struct.unpack(">III", t[i * 12:i * 12 + 12])
        path = stack[-1][1] + names[a & 0xFFFFFF:].split(b"\0", 1)[0].decode("sjis")
        if a >> 24:
            stack.append((c, path + "/"))
        else:
            out.append((path, b, c))
    return out


def converter(name, d, used):
    """(what it is, PORT_DATA_* number) from the name, as the game's loaders
    choose it; animations are told from collision by their header."""
    if name.endswith(".dat"):
        return "model archive", None
    if name.endswith(".tpl"):
        return "texture list", "PORT_DATA_TPL"
    if name.endswith(".dsp"):
        return "sound header", "PORT_DATA_STREAM_HEADER"
    if not name.endswith(".bin") or "_Auto" in name:
        return None, None
    if name.endswith("_line.bin") and not name.startswith(("tab", "JP_")):
        return "path table", "PORT_DATA_PATH_TABLE"
    if name.startswith("ta_"):
        return "ghost", "PORT_DATA_GHOST"
    if name.startswith("playlog"):
        return "demo input", "PORT_DATA_DEMO_INPUT"
    if re.search(r"_(long|short|challenge|test)(_[abc])?\.bin$", name):
        return "collision", "PORT_DATA_COLLISION"
    if name in used and len(d) >= 0x20:
        first, last = struct.unpack(">I", d[:4])[0], struct.unpack(">I", d[0x1C:0x20])[0]
        if first > 2000 and 0x20 <= last < len(d):
            return "sprite animation", "PORT_DATA_SPRITE_ANIM"
    return None, None


class Archive(ctypes.Structure):
    _fields_ = [("header", ctypes.c_uint32 * 8)] + [
        (n, ctypes.c_void_p) for n in ("data", "reloc", "public", "extern_", "symbols")]


STATE = {}


def init(tmp, iso, kinds, used, owner):
    lib = ctypes.CDLL(os.path.join(tmp, "census.so"))
    STATE.update(lib=lib, iso=iso, kinds=kinds, used=used, owner=owner,
                 cnt=(ctypes.c_uint8 * (1 << 26)).in_dll(lib, "cnt"),
                 blk=(ctypes.c_uint32 * (3 << 20)).in_dll(lib, "blk"))


def census(entry):
    name = entry[0].rsplit("/", 1)[-1]
    with open(STATE["iso"], "rb") as f:
        f.seek(entry[1])
        d = f.read(entry[2])
    what, kind = converter(name, d, STATE["used"])
    if what is None:
        return None
    lib, left, archive, arg = STATE["lib"], collections.Counter(), None, None
    if what == "texture list":
        try:
            d = zlib.decompress(d[8:])  # after the unpacked size and a zero word
        except zlib.error:
            return what + " (not packed, skipped)", entry[0], 0, 0, left
    elif what == "sound header":
        d = d[:0x60]
    elif what == "model archive":
        size, dsz, nr, npub, next_ = struct.unpack(">5I", d[:20])
        if size != len(d):
            return what + " (not an archive, skipped)", entry[0], 0, 0, left
        archive, parts, o = Archive(), [], 0x20
        archive.header[0:5] = [size, dsz, nr, npub, next_]
        for field, n in (("data", dsz), ("reloc", nr * 4), ("public", npub * 8), ("extern_", next_ * 8),
                         ("symbols", len(d))):
            parts.append(ctypes.create_string_buffer(d[o:o + n], len(d[o:o + n]) + 64))
            setattr(archive, field, ctypes.addressof(parts[-1]))
            o += n
        d, buf = d[0x20:0x20 + dsz], parts[0]
    else:
        d += b"\0" * (-len(d) % 32)
    if archive is None:
        buf = ctypes.create_string_buffer(d, len(d))
        arg = 0 if what == "sprite animation" else len(d)
    lib.census_run(STATE["kinds"][kind] if kind else 0, buf, len(d), arg or 0,
                   ctypes.byref(archive) if archive is not None else None)
    c = ctypes.string_at(ctypes.addressof(STATE["cnt"]), len(d))
    if archive is not None:
        n = ctypes.c_int.in_dll(lib, "nblk").value
        b = STATE["blk"][:n * 3]
        for i in range(n):
            o, s, line = b[i * 3:i * 3 + 3]
            if s <= 0x100:
                for k in range(s):
                    if not c[o + k] and d[o + k]:
                        left["%s / 0x%X" % (STATE["owner"][line], s), k] += 1
    elif what != "texture list":  # there: the pictures
        left["bytes", 0] = sum(1 for x, y in zip(c, d) if not x and y)
    bad = ctypes.c_int.in_dll(lib, "outside").value or ctypes.c_int.in_dll(lib, "crashed").value
    return what, entry[0], sum(x > 1 for x in c), bad, left


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso")
    ap.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    args = ap.parse_args()
    used = set()
    for top, _, files in os.walk(os.path.join(ROOT, "src", "game")):
        for f in files:
            used.update(re.findall(r"[\w%]+\.bin", open(os.path.join(top, f), errors="replace").read()))
    text = open(os.path.join(PORT, "compat", "include", "game", "types", "port_hooks.h")).read()
    kinds = {k: int(v) for k, v in re.findall(r"#define (PORT_DATA_\w+)\s+(\d+)", text)}
    total = collections.defaultdict(lambda: [0, [], [], collections.Counter()])
    with tempfile.TemporaryDirectory() as tmp:
        owner = build(tmp)
        with Pool(args.jobs, init, (tmp, args.iso, kinds, used, owner)) as pool:
            for r in pool.imap_unordered(census, disc_files(args.iso), chunksize=16):
                if r:
                    t = total[r[0]]
                    t[0] += 1
                    if r[2]:
                        t[1].append(r[1])
                    if r[3]:
                        t[2].append(r[1])
                    t[3].update(r[4])
    bad = 0
    for what, (n, twice, outside, left) in sorted(total.items()):
        bad += len(twice) + len(outside)
        print("%-40s %5d files, twice in %d, outside in %d" % (what, n, len(twice), len(outside)))
        for f in sorted(twice + outside)[:5]:
            print("    " + f)
        by = collections.defaultdict(list)
        for (block, k), v in sorted(left.items()):
            if v:
                by[block].append("%s%d" % ("" if block == "bytes" else "+0x%X x " % k, v))
        for block, v in by.items():
            print("    left: %s: %s" % (block, ", ".join(v)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
