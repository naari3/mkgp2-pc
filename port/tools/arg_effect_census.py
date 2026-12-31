#!/usr/bin/env python3
"""Calls whose arguments change state that another argument depends on.

MWCC works out the arguments of a call from the last to the first; clang
(i386 and Windows GNU targets) from the first to the last. Where two
arguments draw a random number, or one argument changes a variable that
another one reads, the port gets another result than the console:
`Vec3_Set(&v, Rand_RangeFloat(a, b), Rand_RangeFloat(c, d), ...)` draws z
first on the console, x first on the PC (docs/port/float_math.md, "Order of
call arguments"). The same holds for the operands of `+`, `-`, `*`, ...:
those are listed as well when both sides draw a random number.

Reads the sources (after the port's patches, port/tools/source_patches.py)
with libclang, the flags of compile_census.py. Needs the Python bindings:
`pip install libclang==18.1.1` (or those of the installed clang).

    python3 port/tools/arg_effect_census.py [path...]      # default: src/game, src/sysdolphin, ...

Lists each call with the arguments that matter; exit status 1 when there is
one. A call written with the later arguments in locals first (the game's
source does so where it matters, docs/thread_tips.md of mkgp2-decomp) is not
listed.
"""
import concurrent.futures
import glob
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compile_census as cc  # noqa: E402
import source_patches  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# functions whose every call changes state the next call sees: the game's
# random numbers (g_lcgState, src/game/MathLib.cpp) and the C library's
STATEFUL = re.compile(r"(^|_)(s?rand|Rand\w*|Random\w*)$")
TARGET = "i386-linux-gnu"


def bindings():
    try:
        import clang.cindex as ci
    except ImportError:
        sys.exit("arg_effect_census: needs the libclang Python bindings (pip install libclang==18.1.1)")
    for lib in sorted(glob.glob("/usr/lib/llvm-*/lib/libclang-*.so*")) + sorted(glob.glob("/usr/lib/llvm-*/lib/libclang.so*")):
        try:
            ci.Config.set_library_file(lib)
            break
        except Exception:
            pass
    return ci


# CXBinaryOperatorKind and CXUnaryOperatorKind of libclang (Index.h)
B_SEQUENCED = {20, 21, 33}          # && || ,
B_ASSIGN = set(range(22, 33))       # = *= /= %= += -= <<= >>= &= ^= |=
U_STEP = {1, 2, 3, 4}               # x++ x-- ++x --x


def op_kinds(ci):
    import ctypes
    lib = ci.conf.lib
    b, u = lib.clang_getCursorBinaryOperatorKind, lib.clang_getCursorUnaryOperatorKind
    b.argtypes, b.restype = [ci.Cursor], ctypes.c_int
    u.argtypes, u.restype = [ci.Cursor], ctypes.c_int
    return b, u


def ref_key(n):
    r = n.referenced
    return (r.get_usr() or r.spelling) if r else n.spelling


def effects(ci, node, ops):
    """(random draws, variables written, variables read) inside an expression"""
    K = ci.CursorKind
    binop, unop = ops
    draws, written, read = [], set(), set()
    for n in node.walk_preorder():
        if n.kind == K.CALL_EXPR and STATEFUL.search(n.spelling or ""):
            draws.append(n.spelling)
            continue
        target = None
        if n.kind in (K.BINARY_OPERATOR, K.COMPOUND_ASSIGNMENT_OPERATOR) and binop(n) in B_ASSIGN:
            target = next(n.get_children(), None)
        elif n.kind == K.UNARY_OPERATOR and unop(n) in U_STEP:
            target = next(n.get_children(), None)
        if target is not None:
            for r in target.walk_preorder():
                if r.kind in (K.DECL_REF_EXPR, K.MEMBER_REF_EXPR):
                    written.add(ref_key(r))
                    break
        if n.kind in (K.DECL_REF_EXPR, K.MEMBER_REF_EXPR):
            read.add(ref_key(n))
    return draws, written, read


def scan(path):
    ci = bindings()
    K = ci.CursorKind
    ops = op_kinds(ci)
    full = os.path.join(ROOT, path)
    src = full
    with tempfile.TemporaryDirectory() as tmp:
        patched = os.path.join(tmp, os.path.basename(path))
        if source_patches.patched_source(path, patched):
            src = patched
        args = ["-target", TARGET, "-m32"] + cc.base_flags(path)[1:] + ["-include", cc.COMPAT, "-I", os.path.dirname(full)]
        args += ["-x", "c++", "-std=gnu++98"] if cc.is_cxx(path, TARGET) else ["-x", "c", "-std=gnu99"]
        cwd = os.getcwd()
        os.chdir(ROOT)
        try:
            tu = ci.Index.create().parse(src, args=args)
        finally:
            os.chdir(cwd)
    own = {os.path.realpath(full), os.path.realpath(src)}
    out = []
    for n in tu.cursor.walk_preorder():
        if not n.location.file or os.path.realpath(os.path.join(ROOT, n.location.file.name)) not in own:
            continue
        if n.kind == K.CALL_EXPR:
            parts = list(n.get_arguments())
        elif n.kind == K.BINARY_OPERATOR:
            parts = list(n.get_children())
            if len(parts) != 2 or ops[0](n) in B_SEQUENCED | B_ASSIGN:
                continue
        else:
            continue
        eff = [effects(ci, a, ops) for a in parts]
        why = []
        if sum(1 for d, _, _ in eff if d) >= 2:
            why.append("random numbers in %d %s" % (sum(1 for d, _, _ in eff if d), "arguments" if n.kind == K.CALL_EXPR else "operands"))
        for i, (_, w, _) in enumerate(eff):
            for j, (_, w2, r2) in enumerate(eff):
                if i != j and w & (w2 | r2):
                    why.append("%s written by one argument, used by another" % ", ".join(sorted(w & (w2 | r2))))
        if why:
            out.append("%s:%d %s: %s" % (path, n.location.line, n.spelling or "operator", "; ".join(sorted(set(why)))))
    return out


def main():
    paths = sys.argv[1:] or sorted(p for d in ("game", "sound", "ui", "util", "resource", "triforce", "sysdolphin")
                                   for p in glob.glob(os.path.join("src", d, "**", "*.c*"), root_dir=ROOT, recursive=True))
    found = []
    with concurrent.futures.ProcessPoolExecutor() as ex:
        for res in ex.map(scan, paths):
            found += res
    for line in sorted(set(found)):
        print(line)
    print("%d files, %d calls whose arguments depend on the order they are worked out in" % (len(paths), len(set(found))))
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
