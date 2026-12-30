#!/usr/bin/env python3
"""Do the Linux and the Windows build calculate the same?

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --os windows --link
    python3 port/tools/float_ops_diff.py [BUILD BUILD]

Compares the LLVM IR both builds kept for each C++ unit, after
mwcc_fmadd.py: every function has to hold the same float operations,
comparisons, conversions and calls of the port's float functions in the same
order. Ends with 1 when one differs. docs/port/float_math.md.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OP = re.compile(r"= (?:tail )?(?:(fadd|fsub|fmul|fdiv|frem|fneg|fcmp \w+|fptosi|fptoui|sitofp|uitofp|fpext|fptrunc)\b(?: \w+)*? "
                r"(float|double|i\d+)\b|call [^@]*@(mkgp2pc_f\w+|mkgp2pc_sqrtf|llvm\.f\w+[\w.]*|llvm\.sqrt[\w.]*)\()")


def functions(path):
    out, cur = {}, None
    for line in open(path, errors="replace"):
        if line.startswith("define "):
            cur = out.setdefault(re.search(r'@("[^"]*"|[^\s(]+)\(', line).group(1).strip('"').replace("\\01", ""), [])
        elif line.startswith("}"):
            cur = None
        elif cur is not None:
            m = OP.search(line)
            if m:
                cur.append(" ".join(x for x in m.groups() if x))
    return out


def main():
    a, b = sys.argv[1:3] if len(sys.argv) > 2 else (os.path.join(ROOT, "build", d) for d in ("pc-census", "pc-census-win"))
    count = ops = bad = 0
    for one in sorted(glob.glob(os.path.join(glob.escape(a), "*.ll"))):
        name = os.path.basename(one)
        source = os.path.join(ROOT, re.sub(r"(\.host)?\.ll$", "", name).replace("__", "/"))
        if name.startswith("src__") and not os.path.exists(source):
            continue  # left over from a unit that was renamed
        other = os.path.join(b, name)
        if not os.path.exists(other):
            if name.startswith("msl_math"):
                continue  # made by the link step only
            print(name, "is only in", a)
            bad += 1
            continue
        fa, fb = functions(one), functions(other)
        for f, want in fa.items():
            count += 1
            ops += len(want)
            got = fb.get(f, [])
            if got != want:
                bad += 1
                k = next((i for i, (x, y) in enumerate(zip(want, got)) if x != y), min(len(want), len(got)))
                print("%s %s: %d and %d operations, first difference at %d: %s / %s"
                      % (name, f, len(want), len(got), k, want[k:k + 1], got[k:k + 1]))
    print("%d functions, %d float operations: %d differ" % (count, ops, bad))
    return 1 if bad or not count else 0


if __name__ == "__main__":
    sys.exit(main())
