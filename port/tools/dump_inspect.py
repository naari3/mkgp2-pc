#!/usr/bin/env python3
"""Reads a dump folder of the PC port (docs/port/dumps.md) on any machine.

A dump folder (F9, or crash_<time> when the program died) carries the game's
memory and the names of everything in the executable that wrote it, so no
executable and no debugger are needed:

    dump_inspect.py <folder>                      what is in it
    dump_inspect.py <folder> stacks [--all]       the threads (frame chain; --all: every line)
    dump_inspect.py <folder> sym <regex>          symbols by name
    dump_inspect.py <folder> addr <address>...    what an address is
    dump_inspect.py <folder> read <where> [n]     bytes, as a hex dump
    dump_inspect.py <folder> words <where> [n]    32-bit words; pointers are named
    dump_inspect.py <folder> floats <where> [n]   32-bit floats
    dump_inspect.py <folder> str <where>          a zero-terminated string
    dump_inspect.py <folder> find <hex|text>      search the memory (--text for a string)
    dump_inspect.py <folder> save <region> <file> one region, unpacked
    dump_inspect.py <folder> heaps                the game's OS heaps: use, free space, damage
    dump_inspect.py <folder> heap <n> [--min N]   the blocks of one heap and the class each holds
    dump_inspect.py <folder> view <symbol>        a global variable, field by field, by its type
    dump_inspect.py <folder> view <where> <type>  memory read as a structure (`view 806ecfa0 HeapDesc[2]`)
    dump_inspect.py <folder> type <name>          a structure's layout

`view` and `type` need the layouts of the build (port/tools/type_layouts.py
<executable> writes types.json.gz): put the file in the dump folder or give
--types. A pointer field shows what it points at; `view <address> <type>`
follows it.

<where> is a hexadecimal address, a symbol, or symbol+offset (hexadecimal).
Values are read in the host's byte order (little-endian); --be reads
big-endian ones, as in data that came from the disc unconverted.
"""
import argparse
import bisect
import gzip
import json
import os
import re
import signal
import struct
import sys


class Dump:
    def __init__(self, folder):
        self.folder = folder
        self.regions = []   # (name, addr, size, file, offset)
        self.code = []      # (name, addr, size)
        self.modules = []   # (addr, size, name)
        self.exe = "?"
        self._files = {}
        self._syms = None
        path = os.path.join(folder, "memory.txt")
        if os.path.exists(path):
            for line in open(path, encoding="utf-8", errors="replace"):
                p = line.split()
                if not p or p[0].startswith("#"):
                    continue
                if p[0] == "exe":
                    self.exe = " ".join(p[1:])
                elif p[0] == "region":
                    self.regions.append((p[1], int(p[2], 16), int(p[3], 16), p[4], int(p[5])))
                elif p[0] == "code":
                    self.code.append((p[1], int(p[2], 16), int(p[3], 16)))
                elif p[0] == "module":
                    self.modules.append((int(p[1], 16), int(p[2], 16), " ".join(p[3:])))

    def _open(self, name):
        path = os.path.join(self.folder, name)
        return gzip.open(path, "rb") if name.endswith(".gz") else open(path, "rb")

    def file(self, name):
        if name not in self._files:
            with self._open(name) as f:
                self._files[name] = f.read()
        return self._files[name]

    @property
    def syms(self):
        if self._syms is None:
            self._syms = []
            for name in ("symbols.txt.gz", "symbols.txt"):
                if os.path.exists(os.path.join(self.folder, name)):
                    with self._open(name) as f:
                        for line in f.read().decode("utf-8", "replace").splitlines():
                            p = line.split(" ", 2)
                            if len(p) == 3:
                                self._syms.append((int(p[0], 16), p[1], p[2]))
                    break
            self._addrs = [s[0] for s in self._syms]
        return self._syms

    def region_of(self, addr):
        for r in self.regions:
            if r[1] <= addr < r[1] + r[2]:
                return r
        return None

    def read(self, addr, size):
        """Bytes at an address; None where the dump has none."""
        out = b""
        while size > 0:
            r = self.region_of(addr)
            if r is None:
                return out if out else None
            n = min(size, r[1] + r[2] - addr)
            at = r[4] + addr - r[1]
            out += self.file(r[3])[at:at + n]
            addr += n
            size -= n
        return out

    def name(self, addr):
        """symbol+offset, or the region, or the module; '' when unknown."""
        syms = self.syms
        inside = self.region_of(addr)
        code = next((c for c in self.code if c[1] <= addr < c[1] + c[2]), None)
        if (inside is not None and inside[0] != "mem1") or code is not None:
            i = bisect.bisect_right(self._addrs, addr) - 1
            if i >= 0:
                s = syms[i]
                return s[2] if s[0] == addr else "%s+0x%x" % (s[2], addr - s[0])
        if inside is not None:
            return "%s+0x%x" % (inside[0], addr - inside[1])
        for m in self.modules:
            if m[0] <= addr < m[0] + m[1]:
                return "%s+0x%x" % (m[2], addr - m[0])
        return ""

    def where(self, text):
        m = re.fullmatch(r"(0x)?([0-9a-fA-F]{5,16})", text)
        if m:
            return int(m.group(2), 16)
        base, _, off = text.partition("+")
        for s in self.syms:
            if s[2] == base:
                return s[0] + (int(off, 16) if off else 0)
        sys.exit("no symbol named %s (try: sym %s)" % (base, base))


CELL = 12           # struct Cell { Cell *prev, *next; long size; } (src/game/OSAlloc_Game.cpp)
HEADER = 32         # ROUND_UP(sizeof(Cell)): the payload starts this far into a cell


def u32(d, addr):
    b = d.read(addr, 4)
    return struct.unpack("<I", b)[0] if b and len(b) == 4 else None


def s32(d, addr):
    v = u32(d, addr)
    return v - (1 << 32) if v is not None and v >= 1 << 31 else v


def vtable_class(name):
    """_ZTVN8nsWakeup11clInterfaceE -> nsWakeup::clInterface; '' if not a vtable."""
    if not name.startswith("_ZTV"):
        return ""
    t = name[4:]
    parts = []
    nested = t.startswith("N")
    if nested:
        t = t[1:]
    while t and t[0].isdigit():
        m = re.match(r"(\d+)", t)
        n = int(m.group(1))
        t = t[len(m.group(1)):]
        parts.append(t[:n])
        t = t[n:]
        if not nested:
            break
    return "::".join(parts)


def walk(d, head, lo, hi, problems, what):
    """The cells of one list: [(cell, size)]; damage goes to `problems`."""
    out, prev, cell, seen = [], 0, head, set()
    while cell:
        if cell in seen:
            problems.append("%s list loops at %08x" % (what, cell))
            break
        seen.add(cell)
        if not lo <= cell < hi or cell % 32:
            problems.append("%s list: cell %08x outside the heap or not 32-byte aligned (after %08x)" % (what, cell, prev))
            break
        p, n, size = u32(d, cell), u32(d, cell + 4), s32(d, cell + 8)
        if p is None:
            problems.append("%s list: cell %08x is not in the dump" % (what, cell))
            break
        if p != prev:
            problems.append("%s list: cell %08x says its previous is %08x, it is %08x" % (what, cell, p, prev))
        if size is None or size < 64 or size % 32 or cell + size > hi:
            problems.append("%s list: cell %08x has size %s" % (what, cell, size))
            break
        out.append((cell, size))
        prev, cell = cell, n
    return out


def heaps(d):
    """[(index, size, start, end, allocated cells, free cells, problems)]"""
    base, count = d.where("HeapArray"), d.where("NumHeaps")
    arr, n = u32(d, base), s32(d, count)
    lo, hi = u32(d, d.where("ArenaStart")), u32(d, d.where("ArenaEnd"))
    out = []
    for i in range(n or 0):
        hd = arr + i * 12
        size, free, alloc = s32(d, hd), u32(d, hd + 4), u32(d, hd + 8)
        if size is None or size < 0:
            out.append((i, size, 0, 0, [], [], []))
            continue
        problems = []
        a = walk(d, alloc, 0x80000000, 0x83000000, problems, "allocated")
        f = walk(d, free, 0x80000000, 0x83000000, problems, "free")
        cells = sorted(a + f)
        start = cells[0][0] if cells else 0
        end = cells[-1][0] + cells[-1][1] if cells else 0
        for (c0, s0), (c1, _) in zip(cells, cells[1:]):
            if c0 + s0 > c1:
                problems.append("cells %08x (size %d) and %08x overlap" % (c0, s0, c1))
        for (c0, s0), (c1, _) in zip(sorted(f), sorted(f)[1:]):
            if c0 + s0 == c1:
                problems.append("free cells %08x and %08x touch but were not joined" % (c0, c1))
        out.append((i, size, start, end, a, f, problems))
    return out, (lo, hi)


def cmd_heaps(d, a):
    hs, (lo, hi) = heaps(d)
    cur = s32(d, d.where("__OSCurrHeap"))
    print("arena %08x..%08x, %d heaps, current %s" % (lo or 0, hi or 0, len(hs), cur))
    for i, size, start, end, al, fr, problems in hs:
        if size is None or size < 0:
            print("heap %d: not in use" % i)
            continue
        used = sum(c[1] for c in al)
        free = sum(c[1] for c in fr)
        print("heap %d: %08x..%08x %d KB: %d blocks %d KB, %d free cells %d KB, largest free %d KB" %
              (i, start, end, size // 1024, len(al), used // 1024, len(fr), free // 1024, max([c[1] for c in fr] or [0]) // 1024))
        if used + free != size:
            print("  !! the cells add up to %d bytes, the heap says %d" % (used + free, size))
        for p in problems:
            print("  !! " + p)


def guess(d, payload, size):
    """What a block holds: the class of a vtable pointer near its start, or
    the first named pointer."""
    for off in range(0, min(size, 64), 4):
        v = u32(d, payload + off)
        if v is None:
            break
        if v >= 0x10000:
            name = d.name(v)
            cls = vtable_class(name)
            if cls:
                return "%s (vtable at +%d)" % (cls, off) if off else cls
    v = u32(d, payload)
    if v is not None and v >= 0x10000:
        r = d.region_of(v)
        if (r is not None and r[0] != "mem1") or any(c[1] <= v < c[1] + c[2] for c in d.code):
            return "-> %s" % d.name(v).split("+")[0]
    return ""


def cmd_heap(d, a):
    hs, _ = heaps(d)
    if not 0 <= a.n < len(hs):
        sys.exit("heap %d: there are %d" % (a.n, len(hs)))
    i, size, start, end, al, fr, problems = hs[a.n]
    kinds = {}
    rows = [(c, s, "block") for c, s in al] + [(c, s, "free") for c, s in fr]
    for c, s, what in sorted(rows):
        g = guess(d, c + HEADER, s - HEADER) if what == "block" else ""
        if what == "block":
            k = kinds.setdefault(g or "?", [0, 0])
            k[0] += 1
            k[1] += s
        if s >= a.min:
            print("%08x %8d %-5s %s" % (c + HEADER, s - HEADER, what, g))
    print("\nby class (blocks, KB):")
    for name, (n, total) in sorted(kinds.items(), key=lambda x: -x[1][1])[:40]:
        print("  %6d %8d  %s" % (n, total // 1024, name))
    for p in problems:
        print("!! " + p)


class Types:
    def __init__(self, path):
        with gzip.open(path, "rt", encoding="utf-8") as f:
            t = json.load(f)
        self.types, self.typedefs, self.vars, self.base = t["types"], t["typedefs"], t["vars"], t["base"]

    def resolve(self, name):
        name = re.sub(r"\b(const|volatile)\b", "", name).strip()
        name = re.sub(r"^(struct|class|union|enum) ", "", name)
        for _ in range(20):
            if name in self.typedefs and name not in self.types:
                name = re.sub(r"\b(const|volatile)\b", "", self.typedefs[name]).strip()
            else:
                break
        return name

    def record(self, name, size=None):
        v = self.types.get(name)
        if not v:
            return None
        if size is not None:
            for e in v:
                if e["size"] == size:
                    return e
        return v[0]

    def size(self, name):
        name = self.resolve(name)
        m = re.match(r"^(.*?)((?:\[\d+\])+)$", name)
        if m:
            n = 1
            for k in re.findall(r"\[(\d+)\]", m.group(2)):
                n *= int(k)
            return n * (self.size(m.group(1)) or 0)
        if name.endswith("*") or re.search(r"\(\*+\)", name) or name.endswith("&"):
            return 4
        if name in self.base:
            return self.base[name]
        r = self.record(name)
        return r["size"] if r else None


_blocks = None


def block_of(d, v):
    """'in a heap block of 1234 bytes at +8, clFoo' for an address in an
    allocated block of the game's heaps, else ''."""
    global _blocks
    if _blocks is None:
        try:
            hs, _ = heaps(d)
            _blocks = sorted((c + HEADER, s - HEADER) for h in hs for c, s in h[4])
        except SystemExit:
            _blocks = []
    i = bisect.bisect_right(_blocks, (v, 1 << 40)) - 1
    if i < 0 or not _blocks[i][0] <= v < _blocks[i][0] + _blocks[i][1]:
        return ""
    start, size = _blocks[i]
    g = guess(d, start, size)
    return "block of %d%s%s" % (size, " at +%d" % (v - start) if v != start else "", ", " + g if g else "")


def scalar(d, ty, name, addr, size):
    b = d.read(addr, size)
    if b is None or len(b) < size:
        return "(not in the dump)"
    if name.endswith("*") or re.search(r"\(\*+\)", name) or name.endswith("&"):
        v = struct.unpack("<I", b)[0]
        n = d.name(v) if v >= 0x10000 else ""
        if n.startswith("mem1+"):
            n = block_of(d, v) or n
        cls = vtable_class(n.split("+")[0]) if n else ""
        return "%08x%s" % (v, " (%s)" % (cls and "vtable of " + cls or n) if n else "")
    if "float" in name and size == 4:
        return "%g" % struct.unpack("<f", b)[0]
    if "double" in name and size == 8:
        return "%g" % struct.unpack("<d", b)[0]
    signed = not ("unsigned" in name or name in ("bool", "_Bool", "wchar_t", "char16_t"))
    v = int.from_bytes(b, "little", signed=signed)
    if size == 1 and name in ("char", "signed char", "unsigned char") and 32 <= (v & 255) < 127:
        return "%d '%s'" % (v, chr(v & 255))
    return "%d (0x%x)" % (v, v & ((1 << (8 * size)) - 1)) if abs(v) > 9 else str(v)


def show(d, ty, tname, addr, label, indent, depth, a):
    pad = "  " * indent
    name = ty.resolve(tname)
    m = re.match(r"^(.*?)\[(\d+)\]((?:\[\d+\])*)$", name)
    if m:
        elem = m.group(1) + m.group(3)
        n, es = int(m.group(2)), ty.size(elem) or 0
        if elem.strip() in ("char", "unsigned char", "signed char") and not m.group(3):
            raw = (d.read(addr, n) or b"").split(b"\0")[0]
            print("%s%08x %s: %s[%d] %r" % (pad, addr, label, elem, n, raw.decode("shift_jis", "replace")))
            return
        print("%s%08x %s: %s[%d]" % (pad, addr, label, elem, n))
        shown = n if a.all else min(n, 16)
        for i in range(shown):
            show(d, ty, elem, addr + i * es, "[%d]" % i, indent + 1, depth, a)
        if shown < n:
            print("%s  ... %d more (--all)" % (pad, n - shown))
        return
    rec = None if name.endswith("*") or re.search(r"\(\*+\)", name) else ty.record(name)
    if rec is None or rec["kind"] == "enum":
        size = ty.size(name) or 4
        text = scalar(d, ty, name, addr, size)
        if rec is not None:
            v = int.from_bytes(d.read(addr, size) or b"\0" * size, "little", signed=True)
            names = [k for k, x in rec["values"].items() if x == v]
            text = "%d%s" % (v, " (%s)" % names[0] if names else "")
        print("%s%08x %s: %s = %s" % (pad, addr, label, tname, text))
        return
    print("%s%08x %s: %s %s (%d bytes)" % (pad, addr, label, rec["kind"], name, rec["size"]))
    if depth <= 0:
        print("%s  ... (--depth)" % pad)
        return
    for off, bname in rec.get("bases", []):
        show(d, ty, bname, addr + off, "(base)", indent + 1, depth, a)
    for off, mname, mtype, bits, bitoff in rec["members"]:
        if bits:
            sz = ty.size(mtype) or 4
            word = int.from_bytes(d.read(addr + off, sz) or b"\0" * sz, "little")
            bo = bitoff - off * 8 if bitoff is not None and bitoff >= off * 8 else (bitoff or 0)
            print("%s  %08x %s: %s : %d = %d" % (pad, addr + off, mname, mtype, bits, (word >> bo) & ((1 << bits) - 1)))
            continue
        show(d, ty, mtype, addr + off, mname or "(unnamed)", indent + 1, depth - 1, a)


def load_types(d, a):
    for path in ([a.types] if a.types else []) + [os.path.join(d.folder, "types.json.gz")]:
        if path and os.path.exists(path):
            return Types(path)
    sys.exit("no layouts: run port/tools/type_layouts.py <executable of the same build> -o %s/types.json.gz, or give --types"
             % d.folder)


def cmd_view(d, a):
    ty = load_types(d, a)
    tname = a.type
    if tname is None:
        base = a.where.partition("+")[0]
        tname = ty.vars.get(base)
        if tname is None:
            sys.exit("%s: no variable of that name in the layouts; give a type" % base)
    addr = d.where(a.where)
    if ty.size(tname) is None:
        sys.exit("no type named %s (try: type %s)" % (tname, tname))
    show(d, ty, tname, addr, a.where, 0, a.depth, a)
    target = ty.resolve(tname)
    if target.endswith("*") and ty.record(ty.resolve(target[:-1])):
        ptr = u32(d, addr)
        if ptr and d.read(ptr, 4):
            show(d, ty, target[:-1].strip(), ptr, "*" + a.where, 0, a.depth, a)


def cmd_type(d, a):
    ty = load_types(d, a)
    name = ty.resolve(a.name)
    v = ty.types.get(name)
    if not v:
        rx = re.compile(a.name)
        hits = sorted(k for k in ty.types if rx.search(k))
        sys.exit("no type named %s%s" % (a.name, "; similar: " + " ".join(hits[:30]) if hits else ""))
    for e in v:
        print("%s %s (%d bytes)" % (e["kind"], name, e["size"]))
        for off, bname in e.get("bases", []):
            print("  +%-5d (base) %s" % (off, bname))
        for k, x in sorted(e.get("values", {}).items(), key=lambda x: x[1]):
            print("  %6d %s" % (x, k))
        for off, mname, mtype, bits, bitoff in e.get("members", []):
            print("  +%-5d %-28s %s%s" % (off, mname, mtype, " : %d" % bits if bits else ""))


def cmd_summary(d, a):
    print("executable:", d.exe)
    for r in d.regions:
        print("  region %-22s %08x  %8d bytes  (%s)" % (r[0], r[1], r[2], r[3]))
    for c in d.code:
        print("  code   %-22s %08x  %8d bytes  (not in the dump: it is the executable's)" % c)
    print("  %d symbols, %d modules" % (len(d.syms), len(d.modules)))
    for name in sorted(os.listdir(d.folder)):
        print("  file %-18s %9d bytes" % (name, os.path.getsize(os.path.join(d.folder, name))))
    if os.path.exists(os.path.join(d.folder, "stacks.txt")):
        print()
        cmd_stacks(d, argparse.Namespace(all=False))


def cmd_stacks(d, a):
    for line in open(os.path.join(d.folder, "stacks.txt"), encoding="utf-8", errors="replace"):
        if a.all or not line.startswith("  ? "):
            print(line.rstrip("\n"))


def cmd_sym(d, a):
    rx = re.compile(a.regex)
    for s in d.syms:
        if rx.search(s[2]):
            print("%08x %s %s" % s)


def cmd_addr(d, a):
    for t in a.address:
        v = d.where(t)
        print("%08x  %s" % (v, d.name(v) or "(nothing known there)"))


def cmd_read(d, a):
    addr = d.where(a.where)
    data = d.read(addr, a.count)
    if data is None:
        sys.exit("%08x is not in the dump" % addr)
    print("%08x  %s" % (addr, d.name(addr)))
    for i in range(0, len(data), 16):
        row = data[i:i + 16]
        print("%08x  %-47s  %s" % (addr + i, row.hex(" "), "".join(chr(b) if 32 <= b < 127 else "." for b in row)))


def cmd_words(d, a):
    addr = d.where(a.where)
    data = d.read(addr, a.count * 4)
    if data is None:
        sys.exit("%08x is not in the dump" % addr)
    for i in range(0, len(data) - 3, 4):
        v = struct.unpack(">I" if a.be else "<I", data[i:i + 4])[0]
        label = d.name(addr + i)
        print("%08x  %08x  %-36s %s" % (addr + i, v, d.name(v) if v >= 0x10000 else "", label if "+" not in label or i == 0 else ""))


def cmd_floats(d, a):
    addr = d.where(a.where)
    data = d.read(addr, a.count * 4)
    if data is None:
        sys.exit("%08x is not in the dump" % addr)
    for i in range(0, len(data) - 3, 4):
        print("%08x  %g" % (addr + i, struct.unpack(">f" if a.be else "<f", data[i:i + 4])[0]))


def cmd_str(d, a):
    addr = d.where(a.where)
    data = d.read(addr, 1024) or b""
    print(repr(data.split(b"\0")[0].decode("shift_jis", "replace")))


def cmd_find(d, a):
    needle = a.what.encode("shift_jis") if a.text else bytes.fromhex(a.what)
    shown = 0
    for r in d.regions:
        data = d.file(r[3])[r[4]:r[4] + r[2]]
        at = data.find(needle)
        while at >= 0 and shown < a.limit:
            print("%08x  %s" % (r[1] + at, d.name(r[1] + at)))
            shown += 1
            at = data.find(needle, at + 1)
    if shown == a.limit:
        print("(stopped after %d; --limit for more)" % a.limit)


def cmd_save(d, a):
    for r in d.regions:
        if r[0] == a.region:
            open(a.file, "wb").write(d.file(r[3])[r[4]:r[4] + r[2]])
            print("%s: %d bytes from %08x" % (a.file, r[2], r[1]))
            return
    sys.exit("no region named %s" % a.region)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder")
    sub = ap.add_subparsers(dest="cmd")
    p = sub.add_parser("stacks"); p.add_argument("--all", action="store_true"); p.set_defaults(fn=cmd_stacks)
    p = sub.add_parser("sym"); p.add_argument("regex"); p.set_defaults(fn=cmd_sym)
    p = sub.add_parser("addr"); p.add_argument("address", nargs="+"); p.set_defaults(fn=cmd_addr)
    p = sub.add_parser("read"); p.add_argument("where"); p.add_argument("count", nargs="?", type=lambda x: int(x, 0), default=256); p.set_defaults(fn=cmd_read)
    for name, fn in (("words", cmd_words), ("floats", cmd_floats)):
        p = sub.add_parser(name); p.add_argument("where"); p.add_argument("count", nargs="?", type=lambda x: int(x, 0), default=32)
        p.add_argument("--be", action="store_true"); p.set_defaults(fn=fn)
    p = sub.add_parser("str"); p.add_argument("where"); p.set_defaults(fn=cmd_str)
    p = sub.add_parser("find"); p.add_argument("what"); p.add_argument("--text", action="store_true")
    p.add_argument("--limit", type=int, default=50); p.set_defaults(fn=cmd_find)
    p = sub.add_parser("save"); p.add_argument("region"); p.add_argument("file"); p.set_defaults(fn=cmd_save)
    p = sub.add_parser("heaps"); p.set_defaults(fn=cmd_heaps)
    p = sub.add_parser("heap"); p.add_argument("n", type=int); p.add_argument("--min", type=lambda x: int(x, 0), default=0)
    p.set_defaults(fn=cmd_heap)
    p = sub.add_parser("view"); p.add_argument("where"); p.add_argument("type", nargs="?")
    p.add_argument("--depth", type=int, default=2); p.add_argument("--all", action="store_true")
    p.add_argument("--types"); p.set_defaults(fn=cmd_view)
    p = sub.add_parser("type"); p.add_argument("name"); p.add_argument("--types"); p.set_defaults(fn=cmd_type)
    a = ap.parse_args()
    if hasattr(signal, "SIGPIPE"):
        signal.signal(signal.SIGPIPE, signal.SIG_DFL)   # `| head`
    d = Dump(a.folder)
    (a.fn if a.cmd else cmd_summary)(d, a)


if __name__ == "__main__":
    main()
