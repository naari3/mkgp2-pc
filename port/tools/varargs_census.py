#!/usr/bin/env python3
"""Calls whose arguments do not go with their format string.

    pip install libclang==18.1.1
    python3 port/tools/varargs_census.py [--all]

On the console a variadic call hands over floats in the floating-point
registers and everything else in the general ones, so

    OverlayText(1, 1, row, "%d: %6.2f line %d-%d", id, path, waypoint, speed);

prints correctly there: `%6.2f` takes the next float wherever it stands. On
the PC all arguments lie on the stack in the order they are written, and the
same call prints nonsense or dies on a `%s`.

Lists the calls of every variadic function with a format (also the game's
own: OverlayText, DrawText, Draw2D_TextF0, ...) whose arguments, one by one,
are not of the kind the format asks for; `--all` also those whose format is
no literal. Under half a minute.
"""
import argparse
import collections
import concurrent.futures
import glob
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import arg_effect_census as aec  # noqa: E402
import eval_order_census as eoc  # noqa: E402

_CONV = re.compile(r"%(%|[-+ #0]*(\*|\d+)?(?:\.(\*|\d+)?)?(hh|h|ll|l|L|w)?([a-zA-Z]))")


def wanted(fmt):
    out = []
    for m in _CONV.finditer(fmt):
        if m.group(1) == "%":
            continue
        out += ["int"] * ((m.group(2) == "*") + (m.group(3) == "*"))
        c = m.group(5)
        out.append("float" if c in "fFeEgGaA" else "pointer" if c in "sSpn" else "long long" if m.group(4) == "ll" else "int")
    return out


def scan(path):
    ci = aec.bindings()
    K, T = ci.CursorKind, ci.TypeKind
    lines, odd, calls = [], [], 0

    def literals(n):
        return [m for m in n.walk_preorder() if m.kind == K.STRING_LITERAL]

    def kind(a):
        t = a.type.get_canonical()
        if t.kind in (T.FLOAT, T.DOUBLE, T.LONGDOUBLE):
            return "float"
        if t.kind in (T.LONGLONG, T.ULONGLONG):
            return "long long"
        if t.kind in (T.POINTER, T.CONSTANTARRAY, T.INCOMPLETEARRAY, T.NULLPTR):
            return "pointer"
        return "struct" if t.kind == T.RECORD else "int"

    with tempfile.TemporaryDirectory() as tmp:
        tu, own = eoc.parse(ci, path, tmp)
        for top in tu.cursor.get_children():
            f = top.location.file
            if f is None or not (os.path.realpath(f.name) in own or "/include/game/" in os.path.realpath(f.name) or "/src/" in f.name):
                continue
            for n in top.walk_preorder():
                if n.kind != K.CALL_EXPR:
                    continue
                args = [a for a in n.get_arguments() if a is not None]
                kids = list(n.get_children())
                ft = kids[0].type if kids else None
                r = n.referenced
                if r is not None and r.type.kind == T.FUNCTIONPROTO:
                    ft = r.type
                elif ft is not None and ft.kind == T.POINTER:
                    ft = ft.get_pointee()
                if ft is None or ft.kind != T.FUNCTIONPROTO or not ft.is_function_variadic():
                    continue
                named = len(list(ft.argument_types()))
                calls += 1
                where = "%s:%d %s" % (path, n.location.line, n.spelling)
                have = [kind(a) for a in args[named:]]
                lits = literals(args[named - 1]) if named and len(args) >= named else []
                if not lits:
                    if have:
                        odd.append(where)
                    continue
                for lit in lits:
                    text = lit.spelling
                    want = wanted(text)
                    same = {"pointer": "int"}   # one general register, one stack word
                    a, b = ([same.get(x, x) for x in v] for v in (have, want))
                    # more arguments than the format takes are harmless
                    if a[:len(b)] != b:
                        lines.append("%s %s\n    takes %s\n    gets  %s" % (where, text[:100], ", ".join(want), ", ".join(have)))
                    elif any(w == "pointer" and h != "pointer" for w, h in zip(want, have)):
                        lines.append("%s %s\n    a number for %%s: gets  %s" % (where, text[:100], ", ".join(have)))
    return calls, lines, odd


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--all", action="store_true")
    args = ap.parse_args()
    paths = sorted(p for d in ("game", "sound", "util", "triforce", "sysdolphin")
                   for p in glob.glob(os.path.join("src", d, "**", "*.c*"), root_dir=aec.ROOT, recursive=True))
    total, lines, odd = 0, collections.OrderedDict(), collections.OrderedDict()
    with concurrent.futures.ProcessPoolExecutor() as ex:
        for c, l, o in ex.map(scan, paths, chunksize=4):
            total += c
            lines.update(dict.fromkeys(l))
            odd.update(dict.fromkeys(o))
    print("\n".join(lines))
    if args.all:
        print("\nformat is no literal:\n" + "\n".join(odd))
    print("%d variadic calls, %d not as their format says, %d with a format that is no literal" % (total, len(lines), len(odd)))


if __name__ == "__main__":
    main()
