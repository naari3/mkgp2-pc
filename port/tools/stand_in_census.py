#!/usr/bin/env python3
"""Lists what the game's units call that does not come from the game's own
sources (docs/port/stand_ins.md): which part of the port, the glue, Aurora or
the C library answers, and how many game units use it.

    python3 port/tools/stand_in_census.py [--build build/pc-gfx]

Reads the objects of the last rendering build; no ISO needed. Names under
"generated stubs" print `stub:` in the log when they are called.
"""
import argparse
import collections
import glob
import os
import subprocess


def nm(files, flag):
    if not files:
        return []
    out = subprocess.run(["nm", "-A", flag] + files, capture_output=True, text=True).stdout
    return [line.split() for line in out.splitlines()]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default="build/pc-gfx")
    b = ap.parse_args().build
    game = glob.glob(f"{b}/src__*.o")
    if not game:
        raise SystemExit(f"{b}: no game objects; build the rendering executable first (docs/port/build.md)")
    users = collections.defaultdict(set)
    for p in nm(game, "-u"):
        users[p[-1]].add(p[0])
    own = {p[-1] for p in nm(game, "--defined-only")}
    glue = glob.glob(f"{b}/cmake/CMakeFiles/mkgp2-gfx.dir/*.o")
    parts = [("generated stubs", glob.glob(f"{b}/stubs.o")),
             ("port", glob.glob(f"{b}/port__*.o") + glob.glob(f"{b}/cxx_thunks.o")),
             ("port/gfx", glue),
             ("aurora", glob.glob(f"{b}/cmake/aurora/**/*.a", recursive=True))]
    where, wrapped = {}, set()
    for kind, files in parts:
        for p in nm(files, "--defined-only"):
            if len(p) < 3 or p[-2] not in "TWDBRV":
                continue
            name = p[-1]
            if name.startswith("__wrap_"):
                name = name[7:]
                wrapped.add(name)
            at = p[0].rstrip(":").split(":")
            where.setdefault(name, (kind, os.path.basename(at[1] if len(at) > 2 else at[0])))
    groups = collections.defaultdict(list)
    for name, units in users.items():
        if (name in own and name not in wrapped) or name.startswith("."):
            continue
        groups[where.get(name, ("C library or none", ""))].append((name, len(units)))
    for (kind, unit), names in sorted(groups.items()):
        print(f"{kind} {unit}: " + " ".join(f"{n}({k})" for n, k in sorted(names)))
    print(f"{sum(map(len, groups.values()))} names in {len(groups)} units")


if __name__ == "__main__":
    main()
