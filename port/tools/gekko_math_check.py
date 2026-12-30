#!/usr/bin/env python3
"""Compare the port's math functions with the console's, bit for bit.

    python3 port/tools/gekko_math_check.py --iso /path/to/the.iso [--count N] [NAME ...]

Runs each function of port/tests/gekko/cases.h on random arguments twice: the
port's own (the objects link_census.py --link left in build/pc-census) and
the console's, whose code is taken from the disc's main.dol and carried out
by the small interpreter in port/tests/gekko/gekko.c. Prints how many results
differ and exits with 1 when any does. 20000 calls each take a few seconds.
docs/port/float_math.md.
"""
import argparse
import glob
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK = os.path.join(ROOT, "build", "gekko_math")
TESTS = os.path.join(ROOT, "port", "tests", "gekko")


def read_dol(iso, out):
    with open(iso, "rb") as f:
        f.seek(0x420)
        at = struct.unpack(">I", f.read(4))[0]
        f.seek(at)
        head = struct.unpack(">64I", f.read(0x100))
        size = max(head[i] + head[36 + i] for i in range(18))
        f.seek(at)
        data = f.read(size)
    with open(out, "wb") as f:
        f.write(data)


def link(target, build, obj, exe):
    objs = [os.path.join(build, "port__port__compat__%s.c.o" % n) for n in ("gekko_math", "ppc_math")]
    objs += sorted(glob.glob(os.path.join(build, "msl_math__*.o")))
    cc = ["clang"] + target + ["-O1", "-msse2", "-mfpmath=sse", "-mstackrealign", "-ffp-contract=off", "-fno-builtin", "-w"]
    subprocess.check_call(cc + ["-frounding-math", "-c", os.path.join(TESTS, "gekko.c"), "-o", obj])
    subprocess.check_call(cc + ["-c", os.path.join(TESTS, "math_check.c"), "-o", exe + ".o"])
    subprocess.check_call(["clang"] + target + [exe + ".o", obj] + objs + ["-lm", "-o", exe])


def windows(args):
    """The checksums of the Linux and of the Windows objects."""
    out = []
    for name, target, build in (("linux", ["-m32"], args.build),
                                ("windows", ["-target", "i686-w64-windows-gnu", "-static"], os.path.join(ROOT, "build", "pc-census-win"))):
        exe = os.path.join(WORK, "math_sums_" + name + ".exe" * (name == "windows"))
        link(target, build, os.path.join(WORK, "gekko_%s.o" % name), exe)
        cmd = [exe, "-", os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), str(args.count)] + args.names
        r = subprocess.run((["wine"] if name == "windows" else []) + cmd, stdout=subprocess.PIPE, text=True)
        out.append(dict(l.split() for l in r.stdout.splitlines() if len(l.split()) == 2))
    bad = [n for n in out[0] if out[0][n] != out[1].get(n)]
    print("%d functions, %d calls each: %d differ between the Linux and the Windows objects %s"
          % (len(out[0]), args.count, len(bad), " ".join(bad)))
    return 1 if bad or not out[0] else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*")
    ap.add_argument("--iso")
    ap.add_argument("--windows", action="store_true",
                    help="no disc needed: the objects of the Windows build (link_census.py --os windows --link) under "
                         "Wine, or on Windows itself, against those of the Linux build, on the same arguments")
    ap.add_argument("--count", type=int, default=20000)
    ap.add_argument("--build", default=os.path.join(ROOT, "build", "pc-census"))
    args = ap.parse_args()
    os.makedirs(WORK, exist_ok=True)
    if args.windows:
        sys.exit(windows(args))
    if not args.iso:
        ap.error("--iso is needed")
    dol, exe, obj = (os.path.join(WORK, n) for n in ("main.dol", "math_check", "gekko.o"))
    read_dol(args.iso, dol)
    link(["-m32"], args.build, obj, exe)
    symbols = os.path.join(ROOT, "config", "GNLJ82", "symbols.txt")
    sys.exit(subprocess.call([exe, dol, symbols, str(args.count)] + args.names))


if __name__ == "__main__":
    main()
