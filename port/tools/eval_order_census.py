#!/usr/bin/env python3
"""Expressions whose value depends on when a function call in them runs.

arg_effect_census.py looks at what stands in the expression itself (random
numbers, `x++`). This one follows the calls: which variables and members each
function of the game writes, also through the functions it calls.

MWCC (GC/2.6, -O4,p; tried with small functions) runs a call first and reads
variables afterwards, wherever they stand; clang goes from left to right:

    a + f()          MWCC: f, then a           clang: a, then f
    s(a, f())        MWCC: f, then a           clang: a, then f
    s(f(), g())      MWCC: g, then f           clang: f, then g
    p->m(f())        MWCC: f, then p           clang: p, then f
    q()->m(f())      MWCC: f, then q           clang: q, then f

`f() - g()`, assignments (`a[i] = f()`, `a[f()] = g()`, `a += f()`) and
`&&`, `||`, `?:` go the same way in both.

    pip install libclang==18.1.1
    python3 port/tools/eval_order_census.py [--calls]

Lists the places where the call writes what the other side reads. A member is
known by its name, not by its object, and an address handed to a function as
a pointer or reference to non-const counts as written, so most lines are no
difference: read them (docs/port/undefined.md has the result). `--calls` adds
the pairs of calls in one argument list of which one writes what the other
reads. About a minute.
"""
import argparse
import collections
import concurrent.futures
import glob
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import arg_effect_census as aec  # noqa: E402
import compile_census as cc  # noqa: E402
import source_patches  # noqa: E402

ROOT = aec.ROOT


def children(n):
    return list(n.get_children())


def parse(ci, path, tmp):
    full = os.path.join(ROOT, path)
    src = full
    patched = os.path.join(tmp, os.path.basename(path))
    if source_patches.patched_source(path, patched):
        src = patched
    args = ["-target", aec.TARGET, "-m32"] + cc.base_flags(path)[1:] + ["-include", cc.COMPAT, "-I", os.path.dirname(full)]
    args += ["-x", "c++", "-std=gnu++98"] if cc.is_cxx(path, aec.TARGET) else ["-x", "c", "-std=gnu99"]
    os.chdir(ROOT)
    return ci.Index.create().parse(src, args=args), {os.path.realpath(full), os.path.realpath(src)}


class Unit:
    def __init__(self, ci, path):
        self.ci, self.K, self.path = ci, ci.CursorKind, path
        self.binop, self.unop = aec.op_kinds(ci)
        self.fns, self.sites, self.virtual = {}, [], {}

    def key(self, n):
        """a variable or member as a path: `O::pos.x`, or None"""
        K = self.K
        tail = []
        while True:
            if n.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR, K.CSTYLE_CAST_EXPR, K.CXX_STATIC_CAST_EXPR, K.CXX_REINTERPRET_CAST_EXPR,
                          K.CXX_CONST_CAST_EXPR):
                kids = [c for c in children(n) if c.kind.is_expression()]
                if not kids:
                    return None
                n = kids[-1]
            elif n.kind == K.ARRAY_SUBSCRIPT_EXPR:
                n = children(n)[0]
            elif n.kind == K.UNARY_OPERATOR:
                n = children(n)[0]
                if self.K.CALL_EXPR == n.kind:
                    return None
            elif n.kind == K.MEMBER_REF_EXPR:
                r = n.referenced
                if r is None or r.kind not in (K.FIELD_DECL, K.VAR_DECL):
                    return None
                kids = children(n)
                base = kids[0] if kids else None
                if base is not None and base.type.kind != self.ci.TypeKind.POINTER and r.kind == K.FIELD_DECL:
                    k = self.key(base)
                    if k:
                        return k + "." + r.spelling + "".join(tail)
                own = r.semantic_parent
                return (own.spelling if own else "") + "::" + r.spelling + "".join(tail)
            elif n.kind == K.DECL_REF_EXPR:
                r = n.referenced
                if r is None or r.kind not in (K.VAR_DECL, K.PARM_DECL):
                    return None
                local = r.kind == K.PARM_DECL or (r.semantic_parent is not None and r.semantic_parent.kind in
                                                  (K.FUNCTION_DECL, K.CXX_METHOD, K.CONSTRUCTOR, K.DESTRUCTOR))
                if local:
                    return "%%%s@%d" % (r.spelling, r.location.offset)
                return r.spelling if r.linkage != self.ci.LinkageKind.INTERNAL else r.spelling + "@" + self.path
            else:
                return None

    def callee(self, n):
        r = n.referenced
        if r is None:
            return None
        u = r.get_usr()
        if r.kind == self.K.CXX_METHOD and r.is_virtual_method():
            v = "virtual " + r.displayname
            return v
        return u

    def effects(self, node):
        """(reads, writes, callees) of an expression or body"""
        K = self.K
        reads, writes, calls = set(), set(), set()
        stack = [node]
        while stack:
            n = stack.pop()
            if n.kind == K.CALL_EXPR:
                c = self.callee(n)
                calls.add(c or "?")
                r = n.referenced
                params = list(r.get_arguments()) if r is not None else []
                for a, p in zip(n.get_arguments(), params):
                    if a is None:
                        continue
                    t = p.type.get_canonical()
                    if t.kind in (self.ci.TypeKind.POINTER, self.ci.TypeKind.LVALUEREFERENCE) and not t.get_pointee().is_const_qualified():
                        k = None
                        if t.kind == self.ci.TypeKind.LVALUEREFERENCE:
                            k = self.key(a)
                        else:
                            m = a
                            while m.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR, K.CSTYLE_CAST_EXPR) and children(m):
                                m = children(m)[-1]
                            if m.kind == K.UNARY_OPERATOR and self.unop(m) == 5 or \
                                    m.type.get_canonical().kind == self.ci.TypeKind.CONSTANTARRAY:
                                k = self.key(m)
                        if k:
                            writes.add(k)
            target = None
            if n.kind in (K.BINARY_OPERATOR, K.COMPOUND_ASSIGNMENT_OPERATOR) and self.binop(n) in aec.B_ASSIGN:
                target = children(n)[0]
            elif n.kind == K.UNARY_OPERATOR and self.unop(n) in aec.U_STEP:
                target = children(n)[0]
            if target is not None:
                k = self.key(target)
                if k:
                    writes.add(k)
            if n.kind in (K.MEMBER_REF_EXPR, K.DECL_REF_EXPR):
                k = self.key(n)
                if k:
                    reads.add(k)
            stack.extend(children(n))
        return reads, writes, calls

    def site(self, n, fn):
        K = self.K
        parts = []
        if n.kind == K.CALL_EXPR:
            args = [a for a in n.get_arguments() if a is not None]
            kids = children(n)
            head = []
            if kids and kids[0].kind in (K.MEMBER_REF_EXPR, K.UNEXPOSED_EXPR, K.PAREN_EXPR, K.UNARY_OPERATOR):
                if not args or kids[0] != args[0]:
                    head = [kids[0]]
            parts = head + args
            kind = "call"
        elif n.kind == K.BINARY_OPERATOR and self.binop(n) not in aec.B_SEQUENCED | aec.B_ASSIGN:
            parts = children(n)
            kind = "operator"
        if len(parts) < 2:
            return
        eff = [self.effects(p) for p in parts]
        if not any(e[2] for e in eff[1:]):
            return
        toks = " ".join(t.spelling for t in n.get_tokens())[:150]
        self.sites.append(("%s:%d" % (self.path, n.location.line), kind, toks, eff))

    def run(self, tu, own):
        K = self.K
        bodies = (K.FUNCTION_DECL, K.CXX_METHOD, K.CONSTRUCTOR, K.DESTRUCTOR, K.CONVERSION_FUNCTION)
        def ours(n):
            f = n.location.file
            return f is not None and (os.path.realpath(f.name) in own or "/include/game/" in os.path.realpath(f.name) or "/src/" in f.name)

        def walk(n):
            for c in children(n):
                if c.kind in bodies:
                    yield c
                elif c.kind in (K.NAMESPACE, K.CLASS_DECL, K.STRUCT_DECL, K.UNION_DECL, K.LINKAGE_SPEC, K.UNEXPOSED_DECL, K.CLASS_TEMPLATE):
                    yield from walk(c)

        for n in (n for top in children(tu.cursor) if ours(top) for n in ([top] if top.kind in bodies else walk(top))):
            if not n.is_definition():
                continue
            u = n.get_usr()
            self.fns[u] = self.effects(n)
            if n.kind == K.CXX_METHOD and n.is_virtual_method():
                self.virtual.setdefault("virtual " + n.displayname, set()).add(u)
            for m in n.walk_preorder():
                if m.kind in (K.CALL_EXPR, K.BINARY_OPERATOR):
                    self.site(m, u)


def scan(path):
    ci = aec.bindings()
    with tempfile.TemporaryDirectory() as tmp:
        tu, own = parse(ci, path, tmp)
        u = Unit(ci, path)
        u.run(tu, own)
    return u.fns, u.sites, u.virtual


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--calls", action="store_true")
    ap.add_argument("paths", nargs="*")
    args = ap.parse_args()
    paths = sorted(p for d in ("game", "sound", "util", "triforce", "sysdolphin")
                   for p in glob.glob(os.path.join("src", d, "**", "*.c*"), root_dir=ROOT, recursive=True))
    fns, sites, virtual = {}, {}, collections.defaultdict(set)
    with concurrent.futures.ProcessPoolExecutor() as ex:
        for f, s, v in ex.map(scan, paths, chunksize=4):
            fns.update(f)
            for x in s:
                sites[x[0], x[2]] = x
            for k, us in v.items():
                virtual[k] |= us
    # sets of paths as numbers with one bit each: the closure over 40,000
    # functions takes seconds
    names, bit = [], {}

    def mask(keys):
        m = 0
        for k in keys:
            if k not in bit:
                bit[k] = 1 << len(names)
                names.append(k)
            m |= bit[k]
        return m

    def spell(m):
        return ", ".join(sorted(names[i] for i in range(m.bit_length()) if m >> i & 1)[:4])

    R = {u: mask(k for k in e[0] if k[0] != "%") for u, e in fns.items()}
    W = {u: mask(k for k in e[1] if k[0] != "%") for u, e in fns.items()}
    site_masks = {k: [(mask(e[0]), mask(e[1]), e[2]) for e in x[3]] for k, x in sites.items()}

    def resolve(c):
        return virtual.get(c, ()) if c.startswith("virtual ") else (c,) if c in fns else ()

    calls = {u: [t for c in e[2] for t in resolve(c)] for u, e in fns.items()}
    changed = True
    while changed:
        changed = False
        for u in fns:
            r, w = R[u], W[u]
            for t in calls[u]:
                r |= R[t]
                w |= W[t]
            if r != R[u] or w != W[u]:
                R[u], W[u] = r, w
                changed = True

    # writing a member writes the struct it is in, and the other way round
    parts = collections.defaultdict(int)
    for k in list(bit):
        up = k
        while "." in up:
            up = up[:up.rindex(".")]
            if up in bit:
                parts[k] |= bit[up]
                parts[up] |= bit[k]

    def around(m):
        for i in range(m.bit_length()):
            if m >> i & 1:
                m |= parts.get(names[i], 0)
        return m

    def total(e):
        r, w = 0, e[1]
        for c in e[2]:
            for t in resolve(c):
                r |= R[t]
                w |= W[t]
        return around(e[0]), r, w

    count = 0
    for where, kind, text, eff in sorted(sites.values(), key=lambda x: x[0]):
        eff = site_masks[where, text]
        if args.paths and not any(p in where for p in args.paths):
            continue
        t = [total(e) for e in eff]
        why = []
        for i in range(len(eff)):
            for j in range(i + 1, len(eff)):
                if eff[j][2]:
                    m = t[i][0] & t[j][2]
                    if m:
                        why.append("reads %s" % spell(m))
                if args.calls and kind == "call" and eff[i][2] and eff[j][2]:
                    m = t[i][1] & t[j][2] | t[i][2] & t[j][1]
                    if m:
                        why.append("calls share %s" % spell(m))
        if why:
            count += 1
            print("%s %s\n    %s" % (where, text, "; ".join(sorted(set(why)))))
    print("%d files, %d functions, %d expressions with a call, %d to read" % (len(paths), len(fns), len(sites), count))


if __name__ == "__main__":
    main()
