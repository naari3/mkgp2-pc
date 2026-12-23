#!/usr/bin/env python3
"""Readers that reach past a data object into objects the host build lacks.

The decompiled code often reads data the way the original instructions do:
one object's address plus a constant ("the string 0x1298 bytes after
PlayerData's first table"). That works here because link_census.py puts
every data object symbols.txt names at its original distance from the
others (mwcc_data_layout.py) - as long as the object that sits there in the
image has a definition under its name in the sources. A string or number
the sources write as a plain literal has none: the matching build names it
afterwards, the host compiler keeps it anonymous, and the reader finds
whatever the linker put there.

This lists such readers from the LLVM IR of a finished link:

    python3 port/tools/anchor_census.py [build/pc-census]

For every constant offset from a named data object that leaves the object
it says where the address lands in the image and whether the object there
is defined in this build. Lines marked MISSING are faults: give the target
a named definition (a port patch that names the literal, or a line in
port/platform/runtime/exported_literals.c) or patch the reader.

It follows the shapes unoptimised code has: a constant offset or index
applied to the object itself, and a local pointer that is set from an object
once and offset by constants afterwards (bytes, or elements of a scalar
type). An index computed at run time is not seen.
"""
import collections
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = ("rodata", "data", "sdata", "sdata2")
SIZE = {"i8": 1, "i16": 2, "i32": 4, "i64": 8, "float": 4, "double": 8, "ptr": 4}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "pc-census")
    objects = []   # (address, size, name, section)
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = \.(\w+):0x([0-9A-Fa-f]+);.*type:object(?: size:0x([0-9A-Fa-f]+))?", line)
        if m and m.group(2) in DATA:
            objects.append((int(m.group(3), 16), int(m.group(4) or "0", 16), m.group(1), m.group(2)))
    objects.sort()
    by_name = collections.defaultdict(list)
    for o in objects:
        by_name[o[2]].append(o)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import mwcc_data_layout
    ranges = mwcc_data_layout.unit_ranges(ROOT)
    starts = [o[0] for o in objects]
    import bisect

    def at(addr):
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0 and objects[i][0] <= addr < objects[i][0] + max(objects[i][1], 1):
            return objects[i]
        return None

    # names with a section of their own in some object file = placed
    placed = set()
    objs = sorted(glob.glob(os.path.join(out, "*.o")))
    for i in range(0, len(objs), 200):
        rr = subprocess.run(["readelf", "-SW"] + objs[i:i + 200], capture_output=True, text=True)
        placed |= set(re.findall(r"\] mw\.\w+\.(\w+)", rr.stdout))

    def is_placed(o):
        return o[2] in placed or "%s__at_%08X" % (o[2], o[0]) in placed

    hits = collections.defaultdict(set)
    for ll in sorted(glob.glob(os.path.join(out, "src__*.ll"))):
        unit = os.path.basename(ll)[:-3].replace("__", "/")
        text = open(ll, encoding="utf-8", errors="replace").read()
        found = []
        for m in re.finditer(r"getelementptr (?:inbounds )?\(?(i8|i16|i32|i64|float|double|ptr), ptr @([\w.$]+), i32 (-?\d+)\)?", text):
            found.append((mwcc_data_layout.plain_name(m.group(2)), int(m.group(3)) * SIZE[m.group(1)]))
        for m in re.finditer(r"getelementptr (?:inbounds )?\(?\[\d+ x (i8|i16|i32|i64|float|double|ptr)\], ptr @([\w.$]+), i32 0, i32 (-?\d+)\)?", text):
            found.append((mwcc_data_layout.plain_name(m.group(2)), int(m.group(3)) * SIZE[m.group(1)]))
        # local pointers set from one object: %p = alloca ptr ... store ptr @obj, ptr %p
        for fn in re.split(r"^define ", text, flags=re.M)[1:]:
            src = collections.defaultdict(set)
            for m in re.finditer(r"store ptr (@([\w.$]+)|[^,]+), ptr (%[\w.]+)", fn):
                src[m.group(3)].add(mwcc_data_layout.plain_name(m.group(2)) if m.group(2) else None)
            loads = {}
            for m in re.finditer(r"(%[\w.]+) = load ptr, ptr (%[\w.]+)", fn):
                s = src.get(m.group(2))
                if s and len(s) == 1 and None not in s:
                    loads[m.group(1)] = next(iter(s))
            for m in re.finditer(r"getelementptr (?:inbounds )?(i8|i16|i32|i64|float|double|ptr), ptr (%[\w.]+), i32 (-?\d+)\b", fn):
                if m.group(2) in loads:
                    found.append((loads[m.group(2)], int(m.group(3)) * SIZE[m.group(1)]))
        mine = ranges.get(unit, ())
        renames = mwcc_data_layout.unit_renames(ROOT, unit)
        for name, off in found:
            name = renames.get(name, name)
            # a name symbols.txt has more than once: the unit's own object
            os_ = by_name.get(name, [])
            if len(os_) > 1:
                os_ = [o for o in os_ if any(a <= o[0] < b for a, b in mine)]
            if len(os_) != 1:
                continue
            o = os_[0]
            if 0 <= off < max(o[1], 1):
                continue
            t = at(o[0] + off)
            if t is None:
                hits[(unit, name)].add((off, "no object at 0x%X" % (o[0] + off), "MISSING"))
            else:
                hits[(unit, name)].add((off, "%s+0x%X" % (t[2], o[0] + off - t[0]), "ok" if is_placed(t) and is_placed(o) else "MISSING"))
    bad = 0
    for (unit, name), hs in sorted(hits.items()):
        miss = sorted(h for h in hs if h[2] == "MISSING")
        print(f"{unit}: {name}: {len(hs)} offsets past the object, {len(miss)} MISSING")
        for off, where, _ in miss:
            print(f"    +0x{off:X} -> {where}")
        bad += len(miss)
    print(f"{bad} offsets land in objects this build does not define")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
