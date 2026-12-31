#!/usr/bin/env python3
"""Shifts by a variable amount the way the console does them, on LLVM IR text.

A PowerPC shift (slw, srw, sraw) looks at six bits of the amount: 32 to 63
shift everything out, leaving 0 (or 32 copies of the sign for an arithmetic
shift to the right), and 64 starts over. An x86 shift looks at five bits, so
`1 << 32` is 1 instead of 0, and clang may assume that it never happens.

Each 32-bit shift whose amount is not a constant is done in 64 bits with the
amount cut to six bits, which gives exactly the console's result.
"""
import os
import re
import subprocess
import sys
import tempfile

_OP = re.compile(r"^(\s*)(%[\w.]+) = (shl|lshr|ashr)(?: (?:nuw|nsw|exact))* i32 (\S+), (%[\w.]+)((?:, !\w+ !\d+)*)$", re.M)


def rewrite(text):
    count = 0

    def one(m):
        nonlocal count
        pad, res, op, a, b, tail = m.groups()
        t = "%%mwshift%d" % count
        count += 1
        # (the value above bit 31 matters only for a shift to the right)
        ext = "sext" if op == "ashr" else "zext"
        return "\n".join(pad + x + tail for x in (
            "%s.v = %s i32 %s to i64" % (t, ext, a),
            "%s.m = and i32 %s, 63" % (t, b),
            "%s.n = zext i32 %s.m to i64" % (t, t),
            "%s.r = %s i64 %s.v, %s.n" % (t, op, t, t),
            "%s = trunc i64 %s.r to i32" % (res, t)))

    text = _OP.sub(one, text)
    return text, count


TEST = r"""
#include <stdio.h>
static volatile unsigned v = 0x80000001u;
static volatile int amounts[] = { 0, 1, 31, 32, 33, 63, 64, 65, -1, -32 };
/* what slw, srw and sraw leave (PowerPC manual: the amount's low six bits) */
static unsigned want(int op, unsigned a, int n) {
    unsigned r = a;
    for (n &= 63; n > 0; n--) r = op == 0 ? r + r : op == 1 ? r / 2 : r / 2 + (r & 0x80000000u);
    return r;
}
int main(void) {
    int bad = 0;
    for (int i = 0; i < 10; i++) {
        int n = amounts[i];
        unsigned x = v, got[3];
        got[0] = x << n;
        got[1] = x >> n;
        got[2] = (int)x >> n;
        for (int op = 0; op < 3; op++)
            if (got[op] != want(op, v, n)) { bad++; printf("op %d by %d: %08x\n", op, n, got[op]); }
    }
    printf("30 shifts, %d wrong\n", bad);
    return bad != 0;
}
"""


def main():
    """shifts by 0 to 65 and by negative amounts, compiled through the rewriter and run"""
    with tempfile.TemporaryDirectory() as d:
        src, ll, exe = (os.path.join(d, n) for n in ("t.c", "t.ll", "t"))
        open(src, "w").write(TEST)
        subprocess.run(["clang", "-m32", "-O0", "-S", "-emit-llvm", src, "-o", ll], check=True)
        text, count = rewrite(open(ll).read())
        open(ll, "w").write(text)
        subprocess.run(["clang", "-m32", "-O2", "-Wno-override-module", ll, "-o", exe], check=True)
        return subprocess.run([exe]).returncode or count != 3


if __name__ == "__main__":
    sys.exit(main())
