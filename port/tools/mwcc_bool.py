#!/usr/bin/env python3
"""A `bool` read from memory the way MWCC reads it, on LLVM IR text.

clang takes a bool to be 0 or 1 and tests bit 0 only (`trunc i8 %x to i1`):
a bool that holds 2 is false. MWCC (GC/2.6) treats it as a byte: a test asks
for "not zero", a copy or a conversion to int passes the byte on, `== true`
compares it with 1. The two part where a bool was never written, or lies on
memory that was written as another type.

The load stays a byte here as well.
"""
import os
import re
import subprocess
import sys
import tempfile

_LOAD = re.compile(r"^(\s*)(%[\w.]+) = trunc i8 (%[\w.]+) to i1((?:, !\w+ !\d+)*)$", re.M)
_DEFINE = re.compile(r"^define .*?^}$", re.M | re.S)


def rewrite(text):
    count = 0

    def function(m):
        nonlocal count
        body = m.group(0)
        byte = {x.group(2): x.group(3) for x in _LOAD.finditer(body)}
        if not byte:
            return body
        count += len(byte)
        body = _LOAD.sub(r"\1\2 = icmp ne i8 \3, 0\4", body)

        def widen(z):
            head, value, size = z.groups()
            if value not in byte:
                return z.group(0)
            if size == "8":
                return "%sor i8 %s, 0" % (head, byte[value])
            return "%szext i8 %s to i%s" % (head, byte[value], size)

        return re.sub(r"(= )zext i1 (%[\w.]+) to i(8|16|32|64)\b", widen, body)

    return _DEFINE.sub(function, text), count


TEST = r"""
#include <stdio.h>
struct S { bool b; };
static S s, t;
/* the values MWCC GC/2.6 gives (-O4,p, read from its code) for a byte of 6 */
static int test(S *p) { return p->b ? 1 : 0; }
static int not_(S *p) { return !p->b; }
static int value(S *p) { return p->b; }
static int equal(S *p) { return p->b == true; }
static int copy(S *p) { t.b = p->b; return *(unsigned char *)&t; }
static int both(S *p) { return p->b && value(p); }
int main() {
    *(unsigned char *)&s = 6;
    int got[] = { test(&s), not_(&s), value(&s), equal(&s), copy(&s), both(&s) };
    static const int want[] = { 1, 0, 6, 0, 6, 1 };
    int bad = 0;
    for (int i = 0; i < 6; i++)
        if (got[i] != want[i]) { bad++; printf("case %d: %d, MWCC %d\n", i, got[i], want[i]); }
    printf("6 uses of a bool, %d wrong\n", bad);
    return bad != 0;
}
"""


def main():
    """a bool that holds 6, compiled through the rewriter and run"""
    with tempfile.TemporaryDirectory() as d:
        src, ll, exe = (os.path.join(d, n) for n in ("t.cpp", "t.ll", "t"))
        open(src, "w").write(TEST)
        subprocess.run(["clang++", "-m32", "-O0", "-S", "-emit-llvm", src, "-o", ll], check=True)
        text, count = rewrite(open(ll).read())
        open(ll, "w").write(text)
        subprocess.run(["clang", "-m32", "-O2", "-Wno-override-module", ll, "-o", exe], check=True)
        return subprocess.run([exe]).returncode or count == 0


if __name__ == "__main__":
    sys.exit(main())
