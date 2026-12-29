#!/usr/bin/env python3
"""Which functions of the game the plays reached, from the coverage build.

    python3 port/tools/coverage_report.py DIR[@EXE]... [--exe build/pc-census-cov/mkgp2-nogfx] [--out FILE]

The coverage build (`link_census.py ... --sanitize LIST --coverage`) gives
every function compiled from the game's sources (src/, and the decomp
headers' inline functions) a SanitizerCoverage guard. A copy run with
ASAN_OPTIONS=coverage=1:coverage_dir=DIR writes the functions it reached to
DIR/mkgp2-nogfx.PID.sancov when it exits normally (the control port's
`quit`; a copy that is killed writes nothing). This script merges every
.sancov file under the folders given and lists, by source file, the
functions no copy reached.

The first lines of the report give the counts by folder; then each source
file with functions left, and those functions (their source line, and the
name as the object file has it).
"""
import argparse
import bisect
import collections
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SANCOV = "/usr/lib/llvm-18/bin/sancov"
MAGIC32 = 0xC0BFFFFFFFFFFF32


def read_sancov(path):
    data = open(path, "rb").read()
    if len(data) < 8 or struct.unpack("<Q", data[:8])[0] != MAGIC32:
        raise SystemExit("%s: not a 32-bit .sancov file" % path)
    return struct.unpack("<%dI" % ((len(data) - 8) // 4), data[8:8 + (len(data) - 8) // 4 * 4])


def functions(exe):
    """(sorted starts, names) of the executable's text symbols"""
    out = subprocess.run(["nm", "--defined-only", "-n", exe], capture_output=True, text=True, check=True).stdout
    starts, names = [], []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "Tt":
            starts.append(int(parts[0], 16))
            names.append(parts[2])
    return starts, names


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dirs", nargs="+", help="folders holding .sancov files (searched recursively); "
                    "DIR@EXE for files written by another build than --exe (matched by function name)")
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-cov", "mkgp2-nogfx"))
    ap.add_argument("--out", help="write the report here as well")
    args = ap.parse_args()

    starts, names = functions(args.exe)

    def owner(pc):
        i = bisect.bisect_right(starts, pc) - 1
        return i if i >= 0 else None

    guards = subprocess.run([SANCOV, "-print-coverage-pcs", args.exe], capture_output=True, text=True, check=True).stdout
    every = {}
    for line in guards.split():
        pc = int(line, 16)
        i = owner(pc)
        if i is not None:
            every.setdefault(i, pc)
    # plays of another build of the same sources (DIR@EXE) count by name
    index = {n: i for i, n in enumerate(names)}
    reached, files = set(), 0
    for d in args.dirs:
        d, _, other = d.partition("@")
        find = owner
        if other:
            o_starts, o_names = functions(other)

            def find(pc, o_starts=o_starts, o_names=o_names):
                j = bisect.bisect_right(o_starts, pc) - 1
                return index.get(o_names[j]) if j >= 0 else None
        for top, _, fs in os.walk(d):
            for f in fs:
                if f.endswith(".sancov"):
                    files += 1
                    for pc in read_sancov(os.path.join(top, f)):
                        i = find(pc)
                        if i is not None:
                            reached.add(i)
    if not files:
        raise SystemExit("no .sancov files under " + " ".join(args.dirs))

    # the source line of each function's guard
    order = sorted(every)
    r = subprocess.run(["llvm-symbolizer", "--obj=" + args.exe, "--functions=none", "--inlining=false"],
                       input="".join("0x%x\n" % every[i] for i in order), capture_output=True, text=True, check=True)
    lines = [l for l in r.stdout.split("\n\n") if l.strip()]
    where = {}
    for i, l in zip(order, lines):
        loc = l.strip().splitlines()[-1]
        if loc.startswith(ROOT + "/"):
            loc = loc[len(ROOT) + 1:]
        where[i] = loc

    def folder(loc):
        p = loc.split(":")[0].split("/")
        return "/".join(p[:2]) if p[0] in ("src", "include") else p[0]

    # A function is its place in the source: an inline function of a header
    # has one copy in every unit that uses it, and one reached copy counts.
    by_place = collections.defaultdict(list)
    for i in order:
        by_place[where[i]].append(i)
    total, hit = collections.Counter(), collections.Counter()
    left = collections.defaultdict(list)
    for place, copies in by_place.items():
        f = folder(place)
        total[f] += 1
        if any(i in reached for i in copies):
            hit[f] += 1
        else:
            left[place.split(":")[0]].append((place, names[copies[0]]))

    def line_of(place):
        p = place.split(":")
        return int(p[1]) if len(p) > 1 and p[1].isdigit() else 0

    out = ["%d .sancov files; %d of %d functions reached (by place in the source; %d of %d copies)" % (
        files, sum(hit.values()), sum(total.values()), len(reached & set(order)), len(order)), ""]
    for f in sorted(total, key=lambda f: -total[f]):
        out.append("%-28s %6d of %6d reached, %6d left" % (f, hit[f], total[f], total[f] - hit[f]))
    out.append("")
    for src in sorted(left):
        out.append("%s: %d left" % (src, len(left[src])))
        for place, name in sorted(left[src], key=lambda x: line_of(x[0])):
            out.append("    %d %s" % (line_of(place), name))
    text = "\n".join(out) + "\n"
    if args.out:
        open(args.out, "w").write(text)
    sys.stdout.write(text)


if __name__ == "__main__":
    main()
