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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--count", type=int, default=20000)
    ap.add_argument("--build", default=os.path.join(ROOT, "build", "pc-census"))
    args = ap.parse_args()
    os.makedirs(WORK, exist_ok=True)
    dol, exe, obj = (os.path.join(WORK, n) for n in ("main.dol", "math_check", "gekko.o"))
    read_dol(args.iso, dol)
    objs = [os.path.join(args.build, "port__port__compat__%s.c.o" % n) for n in ("gekko_math", "ppc_math")]
    objs += glob.glob(os.path.join(args.build, "msl_math__*.o"))
    cc = ["clang", "-m32", "-O1", "-msse2", "-mfpmath=sse", "-ffp-contract=off", "-fno-builtin", "-w"]
    subprocess.check_call(cc + ["-frounding-math", "-c", os.path.join(TESTS, "gekko.c"), "-o", obj])
    subprocess.check_call(cc + [os.path.join(TESTS, "math_check.c"), obj] + objs + ["-lm", "-o", exe])
    symbols = os.path.join(ROOT, "config", "GNLJ82", "symbols.txt")
    sys.exit(subprocess.call([exe, dol, symbols, str(args.count)] + args.names))


if __name__ == "__main__":
    main()
