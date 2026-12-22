#!/usr/bin/env python3
"""List constructors whose callers see the object smaller than others do.

Many units carry their own cut-down copy of a class and call the real
constructor through a renamed symbol. Where such a copy is shorter than what
the constructor fills, a local object of it is too small and the constructor
writes over whatever follows it on the stack (docs/port/census.md section
46). On the console that word was unused; on a PC it can be the saved frame
pointer.

Run after a build (link_census.py keeps what this reads):

    python3 port/tools/ctor_size_census.py [build/pc-gfx]

For each unit it pairs the symbols of the object before the renames
(X.o.unit) with those after (X.o), takes the classes' sizes from the debug
description in X.ll, and groups the constructors by their final name. A
group with more than one size is printed, smallest first. Smaller callers
than the unit that defines the constructor are the dangerous ones; a caller
with a larger copy is harmless. Constructors called as plain C functions on
a member (`X_Init(&obj->part)`) are not seen.
"""
import collections
import glob
import os
import re
import subprocess
import sys


def symbols(obj):
    out = subprocess.run(["llvm-nm", "--no-sort", obj], capture_output=True, text=True, check=True).stdout
    return [(p[-1], p[-2]) for p in (l.split() for l in out.splitlines()) if len(p) >= 2]


def main():
    build = sys.argv[1] if len(sys.argv) > 1 else os.path.join("build", "pc-gfx")
    groups = collections.defaultdict(list)  # final name -> (unit, class, size, defined here)
    for ll in sorted(glob.glob(os.path.join(build, "src__*.ll"))):
        obj = ll[:-3] + ".o"
        if not (os.path.exists(obj) and os.path.exists(obj + ".unit")):
            continue
        before, after = symbols(obj + ".unit"), symbols(obj)
        if len(before) != len(after):
            print(f"{obj}: symbol lists differ in length, left out", file=sys.stderr)
            continue
        if not any(re.match(r"_ZN.+C[12]E", n) for n, _ in before):
            continue
        with open(ll, errors="replace") as f:
            text = f.read()
        sizes = {}
        for m in re.finditer(r"!DICompositeType\(([^\n]*)\)", text):
            body = m.group(1)
            ident = re.search(r'identifier: "_ZTS([^"]+)"', body)
            size = re.search(r"\bsize: (\d+)", body)
            if ident and size and "DIFlagFwdDecl" not in body:
                sizes[ident.group(1)] = int(size.group(1)) // 8
        unit = os.path.basename(ll)[:-3].replace("__", "/")
        for (name, kind), (final, _) in zip(before, after):
            m = re.match(r"_ZN(.+)C[12]E", name)
            if not m:
                continue
            cls = m.group(1)
            size = sizes.get(cls, sizes.get("N" + cls + "E"))
            groups[final].append((unit, cls, size, kind in "TtWw"))
    found = 0
    for final, users in sorted(groups.items()):
        if len({s for _, _, s, _ in users if s is not None}) < 2:
            continue
        found += 1
        definer = sorted({s for _, _, s, d in users if d and s is not None})
        print(f"{final}: defined with size {definer[0] if definer else 'unknown (not a C++ constructor in its unit)'}")
        by = collections.defaultdict(list)
        for unit, cls, size, _ in users:
            by[(size or 0, cls)].append(unit)
        for (size, cls), units in sorted(by.items()):
            more = f" and {len(units) - 3} more" if len(units) > 3 else ""
            print(f"  {size:5d}  {cls}: {', '.join(units[:3])}{more}")
    print(f"{found} constructors with more than one object size")


if __name__ == "__main__":
    main()
