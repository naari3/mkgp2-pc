#!/usr/bin/env python3
"""The game's fused multiply-adds, on LLVM IR text.

MWCC (-fp_contract on) turns a multiplication and the addition behind it, in
one expression, into fmadds and its relatives, which round once. clang marks
the same places as llvm.fmuladd (-ffp-contract=on, its default) and leaves
the choice to the CPU; the i686 has no such instruction and rounds twice.
Here each becomes a call of the port's mkgp2pc_fmaddf / mkgp2pc_fmadd
(port/compat/gekko_math.c), which round once.

MWCC decides after it has put inline functions into their callers and taken
common subexpressions out (tried with GC/2.6, 2026-12-30), which leaves these
products unfused; clang decides on the source. The IR is changed to match:

- the factors have a common part that is calculated for the first time there:
  `v->x * v->x + k`, `(a->x - b->x) * b->x + k`, `l[i] * r[i] + k` (the offset
  of i), `p->q->x * p->q->y + k` (p->q). Not if it was there before, as in
  `if (v->x > k) k = v->x * v->x + k`, and not for a register variable,
  `x * x + k`. In a sum of two products the other one is fused then.
  "Before" goes by MWCC's order: _Function.sharing.
- of two products in a sum the one that needs more registers is calculated
  first and the other one is fused, the left one if they need the same
  (and always in a difference):
  `k * table[i][j] + k * v->x` fuses the second (_Function.cost). A product
  with a call in it, also of an inline function, comes before one without.
- the same product stands there more than once, `a * b + c` and later
  `a * b - d` (not `b * a`): it is calculated once, and that is a value. The
  second one may stand behind an `if`, not inside another branch than the first.
- nothing in the product changes in the loop it stands in, `a[i] + k * d`:
  it is calculated before the loop.
- `l[i][0] * r[0][c] + l[i][1] * r[1][c]`, the first product of a matrix
  multiplication (row 0 of an array under a variable, by another element under
  a variable): the second one is fused. Without the variables, the first.
- both factors are constants once an inline function stands in its caller:
  `a + d * k` in f(a, d) called as f(x, 3.0f). Such a call goes to a copy of
  the function with the plain operations ("name.k").

port/tools/lockstep_check.py checks the result: `fused` counts the
instructions of each function, a run compares the values.

FLAGS make clang calculate with SSE2: a float operation then rounds to float
and a double one to double, as on the console. The x87, which clang takes for
the i686 otherwise, keeps 64 bits until the result is stored.
-mstackrealign: SSE wants 16-byte stack slots, and not every caller (thread
entries, the ABI thunks) leaves the stack so.
"""
import functools
import os
import re

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

FLAGS = ["-msse2", "-mfpmath=sse", "-mstackrealign"]

# built with -fp_contract off (configure.py)
OFF = ("src/musyx/",)

_CALL = re.compile(r"^(\s*)(%[\w.]+) = call (float|double) @llvm\.fmuladd\.f(?:32|64)\(\w+ ([^,]+), \w+ ([^,]+), \w+ ([^,)]+)\)(.*)$")
_DEF = re.compile(r"^\s*(%[\w.]+) = (.*?)(?:, !dbg !\d+)?$")
_NAME = re.compile(r"%[\w.]+")
_LOAD = re.compile(r"load ([\w.]+), ptr ([%@][\w.]+)")
_STORE = re.compile(r"^\s*store ([\w.]+) ([^,]+), ptr ([%@][\w.]+),")
_NUMBER = re.compile(r"-?[\d.]+(e[+-]\d+)?$|0x\w+$")


_SIZE = {"float": 4, "i32": 4, "ptr": 4, "double": 8, "i64": 8, "i16": 2}


@functools.lru_cache(maxsize=None)
def _dol_functions():
    """main.dol's function names, and the same by the part before the arguments
    (made whole before anyone sees them: link_census.py asks from several threads)"""
    with open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8") as f:
        names = {l.split(" = ")[0] for l in f if " = .text:" in l}
    prefix = {}
    for x in names:
        prefix.setdefault(x.split("__")[0] if not x.startswith("__") else x, []).append(x)
    return names, prefix


def _separate(name):
    """is the function one of its own in main.dol? Then it stands in no caller."""
    names, prefix = _dol_functions()
    ids, rest = [], re.sub(r"^_ZN?K?L?", "", name.strip('"'))
    while rest[:1].isdigit():
        n = re.match(r"\d+", rest).group()
        ids.append(rest[len(n):len(n) + int(n)])
        rest = rest[len(n) + int(n):]
    if not ids:
        return name in names
    key = ids[-1] + "__" + ("%d%s" % (len(ids[-2]), ids[-2]) if len(ids) > 1 else "F")
    return any(x.startswith(key) for x in prefix.get(ids[-1], ()))


def _order(a, b, weight):
    return (a, b) if weight(a) < weight(b) else (b, a)


def _blocks(lines):
    """the blocks in order, and the ones before each"""
    label, order, succ = "entry", ["entry"], {}
    for l in lines:
        m = re.match(r"([\w.]+):", l)
        if m:
            label = m.group(1)
            if label != "entry":
                order.append(label)
        elif "label %" in l and "@llvm" not in l:
            succ.setdefault(label, []).extend(re.findall(r"label %([\w.]+)", l))
    pred = {b: [] for b in order}
    for b, to in succ.items():
        for t in to:
            pred.setdefault(t, []).append(b)
    return order, pred


def _dominators(lines):
    order, pred = _blocks(lines)
    dom = {b: set(order) for b in order}
    dom["entry"] = {"entry"}
    changed = True
    while changed:
        changed = False
        for b in order[1:]:
            new = {b} | (set.intersection(*(dom.get(p, set()) for p in pred[b])) if pred[b] else set())
            if new != dom[b]:
                dom[b], changed = new, True
    return dom


class _Function:
    def __init__(self, lines, args, inline, near=()):
        self.near, self.asked = near, set()
        self.defs, self.uses, self.stores, self.taken = {}, {}, {}, set()
        self.args, self.order = args, {}
        for l in lines:
            m = _DEF.match(l)
            if m:
                self.defs[m.group(1)] = m.group(2)
                self.order[m.group(1)] = len(self.order)
            m = _STORE.match(l)
            if m:
                self.stores.setdefault(m.group(3), []).append(m.group(2))
            if "@llvm.dbg." in l:
                continue
            for v in _NAME.findall(l):
                self.uses[v] = self.uses.get(v, 0) + 1
            if " call " in l and "@llvm." not in l:
                f = re.search(r'@("[^"]+"|[\w.$]+)\(', l)
                if not f or f.group(1) not in inline:
                    self.taken.update(_NAME.findall(l))

    def base(self, p):
        """the local variable an address belongs to, or None"""
        while True:
            d = self.defs.get(p, "")
            m = re.match(r"getelementptr .*?ptr ([%@][\w.]+)", d)
            if not m:
                return p if d.startswith("alloca") else None
            p = m.group(1)

    def argument(self, p):
        """the number of the pointer argument an address belongs to, or None"""
        for _ in range(25):
            if p in self.args:
                return self.args.index(p)
            d = self.defs.get(p, "")
            m = re.match(r"getelementptr .*?ptr ([%@][\w.]+)", d)
            if m:
                p = m.group(1)
                continue
            m = re.match(r"load ptr, ptr (%[\w.]+)", d)
            s = self.stores.get(m.group(1), []) if m else []
            if len(s) != 1:
                return None
            p = s[0]
        return None

    def key(self, v, depth=0):
        """a text for the value: the same for the same expression"""
        d = self.defs.get(v)
        if d is None or depth > 25 or d.startswith(("alloca", "phi", "call")):
            return v
        m = _LOAD.match(d)
        if m and self.simple(m.group(2)):
            s = self.stores.get(m.group(2), [])
            if len(s) == 1:
                return self.key(s[0], depth + 1)
        return "(" + _NAME.sub(lambda m: self.key(m.group(), depth + 1), d) + ")"

    def unsigned(self, res, a, b):
        """the first factor as the source has it: for `c - a * b` clang puts
        the sign on a, right before the fmuladd (on a constant: c comes before b)"""
        m = re.search(r"fmuladd.*, \w+ (\S+)\)", self.defs[res])
        if not m:
            return a
        order = self.order
        n = re.match(r"fneg \w+ (\S+)$", self.defs.get(a, ""))
        if n and order[a] == order[res] - 1:
            return n.group(1)
        if re.match(r"-|0x[89A-F]", a) and order.get(m.group(1), 0) < order.get(b, 0):
            return a[1:] if a[0] == "-" else "0x%016X" % (int(a, 16) ^ 1 << 63)
        return a

    def simple(self, p):
        return bool(re.match(r"alloca (float|double|ptr|i\d+)\b", self.defs.get(p, ""))) and p not in self.taken

    def repeated(self, lines):
        """the results of the products that are calculated once for several
        places or for all turns of a loop"""
        block, label, order, succ, text = {}, "entry", ["entry"], {}, {}
        found, clock = {}, 0
        change = {}  # block -> the clock at each call and store in it
        turns = {}   # how often each local variable was set
        for l in lines:
            m = re.match(r"([\w.]+):", l)
            if m:
                label = m.group(1)
                order.append(label)
                continue
            if l.startswith("  br ") or l.startswith("  switch ") or l.lstrip().startswith("i32 ") or " to label %" in l:
                succ.setdefault(label, []).extend(re.findall(r"label %([\w.]+)", l))
            m = _STORE.match(l)
            if m and self.simple(m.group(3)):   # a local variable: it changes nothing else
                turns[m.group(3)] = turns.get(m.group(3), 0) + 1
            elif " call " in l and "@llvm." not in l or l.lstrip().startswith("store "):
                clock += 1
                change.setdefault(label, []).append(clock)
            m = _DEF.match(l)
            if not m:
                continue
            o = re.match(r"fmul \w+ ([^,]+), ([^,]+)$", m.group(2)) or re.match(r"call \w+ @llvm\.fmuladd\.f\d+\(\w+ ([^,]+), \w+ ([^,]+),", m.group(2))
            if o and not (_NUMBER.match(o.group(1)) and _NUMBER.match(o.group(2))):
                k = [self.key(self.unsigned(m.group(1), *o.groups())), self.key(o.group(2))]
                k += sorted((v, turns[v]) for v in set(_NAME.findall(k[0] + k[1])) if v in turns)
                fixed = all(self.fixed(v) for v in o.groups())
                whole = tuple(self.key(v) for v in re.findall(r"\w+ ([^,()]+)", m.group(2).split("(", 1)[-1])) if "fmuladd" in m.group(2) else ()
                found.setdefault(tuple(k), []).append((m.group(1), label, clock if not fixed else -1, whole))
        dom, pred = _dominators(lines), _blocks(lines)[1]
        out = self.hoisted(lines, pred, dom)
        # (where the whole sum is the same, that is the value calculated once)
        found = {k: v for k, v in found.items() if len(v) > 1 and len({p[3] for p in v}) > 1 or sum(p[3] == () for p in v) > 1}

        at = {b: i for i, b in enumerate(order)}

        def straight(b1, b2):
            """b2 comes behind b1, and no loop turns back to between them"""
            return b1 in dom[b2] and not any(at.get(t, 0) > at[b1] and at[t] <= at[b2] < at.get(b, 0) for b, to in succ.items() for t in to if t in at)

        def unchanged(b1, c1, b2, c2):
            """no call or store on a way from the first place to the second"""
            if c1 == c2:
                return True
            if b1 == b2 or any(c > c1 for c in change.get(b1, ())) or any(c <= c2 for c in change.get(b2, ())):
                return False
            between, todo = set(), list(pred[b2])
            while todo:
                b = todo.pop()
                if b not in between and b != b1:
                    between.add(b)
                    todo += pred.get(b, [])
            return not any(change.get(b) for b in between)

        for places in found.values():
            for i, (r1, b1, c1, w1) in enumerate(places):
                for r2, b2, c2, w2 in places[i + 1:]:
                    if (w1 != w2 or w1 == ()) and (c1 == c2 == -1 and b1 in dom[b2] or -1 not in (c1, c2) and (b1 == b2 or straight(b1, b2)) and unchanged(b1, c1, b2, c2)):
                        out |= {r1, r2}
        return out

    def hoisted(self, lines, pred, dom):
        loops = []
        for b in pred:
            for p in pred[b]:
                if b in dom.get(p, ()):  # a way back
                    body, todo = {b}, [p]
                    while todo:
                        x = todo.pop()
                        if x not in body:
                            body.add(x)
                            todo += pred.get(x, [])
                    loops.append(body)
        if not loops:
            return set()
        label, where, out = "entry", {}, set()  # where a variable is set
        places = []
        for l in lines:
            m = re.match(r"([\w.]+):", l)
            if m:
                label = m.group(1)
                continue
            m = _STORE.match(l)
            if m:
                where.setdefault(m.group(3), set()).add(label)
            m = _DEF.match(l)
            if m:
                where[m.group(1)] = {label}
                o = re.match(r"fmul \w+ ([^,]+), ([^,]+)$", m.group(2)) or re.match(r"call \w+ @llvm\.fmuladd\.f\d+\(\w+ ([^,]+), \w+ ([^,]+),", m.group(2))
                if o:
                    places.append((m.group(1), label, o.groups()))

        def still(v, body, depth=0):
            d = self.defs.get(v)
            if d is None:
                return True
            if depth > 25 or d.startswith("phi"):
                return False
            if d.startswith("call") and "@llvm.fmuladd" not in d:
                return not where[v] & body
            m = _LOAD.match(d)
            if m:
                p = m.group(2)
                return self.simple(p) and (not where.get(p, set()) & body or len(self.stores.get(p, [])) == 1 and still(self.stores[p][0], body, depth + 1))
            return all(still(q, body, depth + 1) for q in _NAME.findall(d))

        for res, b, ab in places:
            if any(b in body and all(still(v, body) for v in ab) for body in loops):
                out.add(res)
        return out

    def fixed(self, v, depth=0):
        """is v made only of constants, arguments and variables that are set once?"""
        d = self.defs.get(v)
        if d is None:
            return True
        if depth > 25 or d.startswith(("phi", "call")) and "@llvm.fmuladd" not in d:
            return d.startswith("call")
        m = _LOAD.match(d)
        if m:
            s = self.stores.get(m.group(2), [])
            return self.simple(m.group(2)) and len(s) == 1
        return all(self.fixed(q, depth + 1) for q in _NAME.findall(d))

    def memory(self, p):
        """is a float at address p in memory (not in a local variable MWCC keeps in registers)?
        Second: the pointer argument that decides it, or None"""
        b = self.base(p)
        if b is not None:
            return b in self.taken, None
        k = self.argument(p)
        return k is None or k not in self.near, k

    def sharing(self, lines):
        """The products whose factors have an expression in common that is not
        there from before: MWCC's common subexpressions. It then takes the
        product apart. The values are visited in MWCC's order: statement by
        statement, in an operation the smaller operand first, of two equal
        ones the right one."""
        label, clock, at, place, stored = "entry", 0, {}, {}, {}
        roots, loaded = [], {}
        for n, l in enumerate(lines):
            m = re.match(r"([\w.]+):", l)
            if m:
                label = m.group(1)
                continue
            d = _DEF.match(l)
            if d:
                at[d.group(1)], place[d.group(1)] = n, (label, clock)
                m = _LOAD.match(d.group(2))
                if m:
                    loaded.setdefault(m.group(2), []).append(d.group(1))
            s = _STORE.match(l)
            if s:
                stored.setdefault(s.group(3), []).append((n, label, clock))
                roots.append((n, [s.group(2), s.group(3)], s.group(3)))
                if not self.simple(s.group(3)):
                    clock += 1
            elif " call " in l and "@llvm." not in l:
                m = re.search(r"@(\"[^\"]+\"|[\w.$]+)\(", l)
                roots.append((n, _call_args(l, m.end()) if m else _NAME.findall(l.split(" = ")[-1]), None))
                clock += 1
            elif "@llvm.dbg." not in l and re.match(r"\s*(br|ret|switch|%[\w.]+ = phi|call void @llvm)\b", l):
                roots.append((n, [v for v in _NAME.findall(l.split(" = ")[-1].split("label")[0]) if v in self.defs], None))

        def alike(v, seen):
            """no memory read below v, or none written in between"""
            d = self.defs.get(v)
            if d is None or d.startswith("alloca"):
                return False
            m = _LOAD.match(d)
            if m and not self.simple(m.group(2)) or d.startswith("call") and "@llvm" not in d:
                return True
            return any(alike(q, seen) for q in _NAME.findall(d))

        name_of = {}  # a load of a variable that is only a name -> the value
        for p, at_store in stored.items():
            if self.simple(p) and len(at_store) == 1 and len(loaded.get(p, [])) == 1 and self.uses.get(p, 0) <= 3:
                v = loaded[p][0]
                value = self.stores[p][0]
                b, c = place[v]
                if b == at_store[0][1] and (c == at_store[0][2] or not alike(value, None)):
                    name_of[v] = (p, value)
        names = {p for p, _ in name_of.values()}
        order, pred = _blocks(lines)
        nth = {b: i for i, b in enumerate(order)}
        back = [(nth[t], nth[b]) for t, bs in pred.items() for b in bs if t in nth and nth[t] <= nth.get(b, -1)]
        turning = {p for p, w in stored.items() if self.simple(p) and len(w) > 1 and any(
            i <= nth.get(x[1], -1) <= j for x in w for i, j in back)}  # (loop counters)

        self.name_of = name_of
        size = {}

        def weight(v, depth=0):
            if v in size:
                return size[v]
            if v in name_of:
                size[v] = weight(name_of[v][1], depth + 1)
                return size[v]
            d = self.defs.get(v)
            if d is None or depth > 40 or d.startswith(("alloca", "phi")):
                return 0
            m = _LOAD.match(d)
            size[v] = 1 if m and self.simple(m.group(2)) else 1 + sum(weight(q, depth + 1) for q in _NAME.findall(d))
            return size[v]

        keys, reads = {}, {}

        def key(v, depth=0):
            if v in keys:
                return keys[v]
            d = self.defs.get(v)
            if v in name_of:
                k = key(name_of[v][1], depth + 1)
                reads[v] = reads.get(name_of[v][1], False)
            elif d is None or depth > 40 or d.startswith(("alloca", "phi", "call")) and "@llvm.fmuladd" not in d:
                k = v
            else:
                m = _LOAD.match(d)
                if m and self.simple(m.group(2)):
                    p = m.group(2)
                    if len(self.stores.get(p, [])) == 1:
                        k = key(self.stores[p][0], depth + 1)
                        reads[v] = reads.get(self.stores[p][0], False)
                    else:
                        k = "%s:%d" % (p, sum(1 for x in stored.get(p, ()) if x[0] < at[v]))
                else:
                    k = "(" + _NAME.sub(lambda x: key(x.group(), depth + 1), d) + ")"
                    reads[v] = bool(m) or any(reads.get(q) for q in _NAME.findall(d))
            keys[v] = k
            return k

        events, below, products = {}, {}, []
        time = [0]

        def visit(v, depth=0):
            """visits v, returns the keys of the expressions in it"""
            if v in below:
                return below[v]
            if v in name_of:
                below[v] = out = visit(name_of[v][1], depth + 1)
                return out
            d = self.defs.get(v)
            if d is None or depth > 60 or d.startswith(("alloca", "phi")) or d.startswith("call") and "@llvm." not in d:
                return {}
            out = {}
            below[v] = out

            def event(k, mem, arg=None):
                time[0] += 1
                events.setdefault(k, []).append((time[0], place[v][0], place[v][1] if mem else -1))
                out.setdefault(k, (time[0], place[v][0], place[v][1] if mem else -1, arg))

            def add(more):
                for k, w in more.items():
                    if k not in out or w[0] < out[k][0]:
                        out[k] = w

            m = _LOAD.match(d)
            if m:
                p = m.group(2)
                if self.simple(p):
                    return out
                mem, arg = self.memory(p) if m.group(1) in ("float", "double") else (True, None)
                add(visit(p, depth + 1))
                if mem or arg is not None:
                    event(key(v), True, arg)
                return out
            m = re.match(r"getelementptr (?:inbounds )?(.*?), ptr ([^,]+)(.*)$", d)
            if m:
                add(visit(m.group(2), depth + 1))
                for x in re.findall(r"i32 (%[\w.]+)", m.group(3)):
                    add(visit(x, depth + 1))
                    q = _LOAD.match(self.defs.get(x, ""))
                    c = re.match(r"(?:add|sub)(?: nsw)?(?: nuw)? i32 (%[\w.]+), -?\d+$", self.defs.get(x, ""))
                    if not (q and q.group(2) in turning):
                        event("%s*%s" % (key(c.group(1)) if c else key(x), _SIZE.get(m.group(1), m.group(1))), reads.get(x, False))
                return out
            if "@llvm.fmuladd" in d:
                a, b, c = re.findall(r"(?:float|double) ([^,()]+)", d.split("(", 1)[1])
                left = at.get(c, -1) < min([at[x] for x in (a, b) if x in at], default=0)  # c + a * b

                def product():
                    products.append((v, a, b))
                    for x in _order(a, b, weight):
                        add(visit(x, depth + 1))
                    before[v] = time[0]
                w, u = weight(a) + weight(b) + 1, weight(c)
                if w < u or w == u and left:
                    product()
                    add(visit(c, depth + 1))
                else:
                    add(visit(c, depth + 1))
                    product()
            else:
                m = re.match(r"(fadd|fsub|fmul|fdiv|add|sub|mul|and|or|xor|shl|ashr|lshr|sdiv|udiv|icmp|fcmp)\b.* ([^ ,]+), ([^ ,]+)$", d)
                if m:
                    if m.group(1) == "fmul":
                        products.append((v, m.group(2), m.group(3)))
                    for x in _order(m.group(2), m.group(3), weight):
                        add(visit(x, depth + 1))
                else:
                    for x in _NAME.findall(d):
                        add(visit(x, depth + 1))
                    if d.startswith(("sitofp", "uitofp", "icmp", "zext", "sext", "trunc", "fneg")):
                        return out  # (no expression of its own there)
            event(key(v), reads.get(v, False))
            return out

        before = {}
        for n, values, to in roots:
            if to in names:
                continue
            for v in reversed(values):
                visit(v)
        out = set()
        dom = None
        for v, a, b in products:
            x, y = below.get(a, {}), below.get(b, {})
            for k in set(x) & set(y):
                t, block, clk, arg = min(x[k], y[k], key=lambda w: w[0])
                if x[k][2] != y[k][2]:
                    continue  # read again
                if arg is not None:
                    self.asked.add(arg)
                    if arg in self.near:
                        continue
                if dom is None:
                    dom = _dominators(lines)
                if not any(t2 < t and c2 == clk and (b2 == block or b2 in dom.get(block, ())) for t2, b2, c2 in events[k]):
                    out.add(v)
        return out

    def first_row(self, a, b):
        """is it `r[0][c]` times `l[i][0]` or `l[0][i]`?"""
        def shape(v):
            m = _LOAD.match(self.defs.get(v, ""))
            m = m and re.match(r"getelementptr inbounds \[\d+ x float\], ptr (%[\w.]+), i32 0, i32 (\S+)$", self.defs.get(m.group(2), ""))
            if not m:
                return None
            row = re.match(r"getelementptr inbounds \[\d+ x [^,]+\], ptr %[\w.]+, (?:i32 0, )?i32 (\S+)$", self.defs.get(m.group(1), ""))
            return row and (row.group(1), m.group(2))
        x, y = shape(a), shape(b)
        if not x or not y:
            return False
        rows = [s[0] == "0" and s[1][0] == "%" for s in (x, y)]
        return any(rows) and all(s[0][0] == "%" or s[1][0] == "%" for s in (x, y))

    def cost(self, v, depth=0):
        """the registers MWCC reckons with for v: of two products in a sum it
        calculates the costlier one first, and fuses the other"""
        if v in self.name_of:   # (a variable that holds a call's result is only a variable)
            v = self.name_of[v][1]
            return 1 if " call " in " " + self.defs.get(v, "") and "@llvm.fmuladd" not in self.defs[v] else self.cost(v, depth + 1)
        d = self.defs.get(v)
        if d is None:
            return 0 if _NUMBER.match(v) else 1
        if depth > 40:
            return 1
        m = _LOAD.match(d)
        if m:
            return self.address_cost(m.group(2))
        m = re.match(r"fneg \w+ (\S+)$", d) or re.match(r"fp(?:trunc|ext) \w+ (\S+) to", d)
        if m:
            return self.cost(m.group(1), depth + 1)
        m = re.match(r"f(?:add|sub|mul|div) \w+ ([^ ,]+), ([^ ,]+)$", d)
        if m:
            return self.both(m.group(1), m.group(2), depth)
        if "@llvm.fmuladd" in d:
            a, b, c = re.findall(r"(?:float|double) ([^,()]+)", d.split("(", 1)[1])
            x, y = self.both(a, b, depth), self.cost(c, depth + 1)
            return max(x, y) + (x == y)
        if re.match(r"(?:tail )?call ", d):   # also of an inline function, and __fabs
            return 100
        return 1

    def both(self, a, b, depth=0):
        x, y = self.cost(a, depth + 1), self.cost(b, depth + 1)
        return max(x, y) + (x == y)

    def address_cost(self, p):
        """a register for the address and one for each index, but only one in
        all if a member or an element other than the first comes before them"""
        steps = []
        while True:
            m = re.match(r"getelementptr (?:inbounds )?.*?, ptr ([%@][\w.]+)((?:, i\d+ [^,]+)*)$", self.defs.get(p, ""))
            if not m:
                break
            steps = re.findall(r"i\d+ ([^,]+)", m.group(2)) + steps
            p = m.group(1)
        indexes = [k for k, x in enumerate(steps) if x[0] == "%"]
        if not indexes or any(x != "0" for x in steps[:indexes[0]]):
            return 1
        return 1 + len(indexes)

    def params(self, v, out, depth=0):
        """adds the parameters v is calculated from; False if it needs anything else but constants"""
        if _NUMBER.match(v):
            return True
        if v in self.args:
            out.add(self.args.index(v))
            return True
        d = self.defs.get(v)
        if d is None or depth > 25:
            return False
        m = _LOAD.match(d)
        if m:
            s = self.stores.get(m.group(2), [])
            return self.simple(m.group(2)) and len(s) == 1 and self.params(s[0], out, depth + 1)
        if d.startswith(("fadd", "fsub", "fmul", "fdiv", "fneg", "fpext", "fptrunc", "sitofp")):
            ops = re.sub(r"^\w+ ((reassoc|nnan|ninf|nsz|arcp|contract|afn|fast) )*\w+ ", "", d)
            return all(self.params(o, out, depth + 1) for o in re.split(r", | to \w+", ops) if o)
        return False


def _args(define):
    i = define.index("(", define.index("@"))
    if '@"' in define:
        i = define.index("(", define.index('"', define.index('@"') + 2))
    depth, part, out = 0, "", []
    for c in define[i + 1:]:
        if c == ")" and depth == 0:
            break
        depth += (c == "(") - (c == ")")
        if c == "," and depth == 0:
            out.append(part)
            part = ""
        else:
            part += c
    if part.strip():
        out.append(part)
    return [a.split()[-1] for a in out]


def _function(lines, define, inline, const=(), near=()):
    """the function's lines rewritten, the number of products, and the parameter sets that make one constant"""
    if not any("@llvm.fmuladd." in l for l in lines):
        return lines, 0, [], set()
    f = _Function(lines, _args(define), inline, near)
    sets = []
    repeated = f.repeated(lines) | f.sharing(lines)

    def plain(a, b, res):
        if res in repeated:
            return True
        used = set()
        if f.params(a, used) and f.params(b, used):
            if used <= set(const):
                return True
            sets.append(used)
        return f.first_row(a, b)

    out, n = [], 0
    for l in lines:
        m = _CALL.match(l)
        if not m:
            out.append(l)
            continue
        ind, res, ty, a, b, c, tail = m.groups()
        call = "@mkgp2pc_fmaddf" if ty == "float" else "@mkgp2pc_fmadd"
        n += 1
        # the other product of the sum
        neg = re.match(r"fneg \w+ (%\S+)$", f.defs.get(c, ""))
        p = neg.group(1) if neg else c
        o = re.match(r"fmul \w+ (\S+), (\S+)$", f.defs.get(p, ""))
        o = o and f.uses[p] == 2 and f.uses[c] == 2 and not plain(o.group(1), o.group(2), p) and o.groups()
        if plain(a, b, res) or o and not neg and f.both(a, b) > f.both(*o):
            t = "%mwf." + res[1:]
            out.append("%s%s = fmul %s %s, %s%s" % (ind, t, ty, a, b, tail))
            if o:
                if neg:
                    out.append("%s%s.n = fneg %s %s%s" % (ind, t, ty, o[0], tail))
                out.append("%s%s = call %s %s(%s %s, %s %s, %s %s)%s" % (ind, res, ty, call, ty, t + ".n" if neg else o[0], ty, o[1], ty, t, tail))
            else:
                out.append("%s%s = fadd %s %s, %s%s" % (ind, res, ty, t, c, tail))
        else:
            out.append("%s%s = call %s %s(%s %s, %s %s, %s %s)%s" % (ind, res, ty, call, ty, a, ty, b, ty, c, tail))
    return out, n, sets, f.asked


def _call_args(line, at):
    depth, part, out = 0, "", []
    for c in line[at:]:
        if c == ")" and depth == 0:
            break
        depth += (c == "(") - (c == ")")
        if c == "," and depth == 0:
            out.append(part)
            part = ""
        else:
            part += c
    return [a.split()[-1] for a in out + [part] if a.strip()]


def rewrite(text, path):
    if path.replace("\\", "/").startswith(OFF) or "@llvm.fmuladd." not in text:
        return text, 0
    inline = set(re.findall(r'^define (?:linkonce_odr|internal) .*?@("[^"]+"|[\w.$]+)\(', text, re.M))
    out, fn, define, n, total = [], None, "", 0, 0
    sets, bodies = {}, {}
    for l in text.split("\n"):
        if fn is None:
            out.append(l)
            if l.startswith("define "):
                fn, define = [], l
        elif l == "}":
            done, k, s, asked = _function(fn, define, inline)
            out += done + [l]
            total += k
            name = re.search(r'@("[^"]+"|[\w.$]+)\(', define).group(1)
            if name in inline:
                bodies[name] = (define, fn)
                if (s or asked) and not _separate(name):
                    sets[name] = (s, asked)
            fn = None
        else:
            fn.append(l)
    if sets:
        # calls that need a copy: constants in the places that make a product
        # constant, local variables where the function reads through a pointer
        call = re.compile(r"call [^@]*@(" + "|".join(re.escape(x) for x in sets) + r")\(")
        clones = {}

        def redirect(lines, define, near=()):
            if not any(call.search(l) for l in lines):
                return lines
            f, lines = _Function(lines, _args(define), inline, near), list(lines)
            for i, l in enumerate(lines):
                m = call.search(l)
                if not m:
                    continue
                name = m.group(1)
                args = _call_args(l, m.end())
                const = tuple(k for k, a in enumerate(args) if _NUMBER.match(a))
                if not any(s <= set(const) for s in sets[name][0]):
                    const = ()
                local = tuple(k for k in sorted(sets[name][1]) if k < len(args) and (
                    f.base(args[k]) not in f.taken | {None} or f.argument(args[k]) in set(near)))
                if const or local:
                    new = name.strip('"') + "".join(".k%d" % k for k in const) + "".join(".l%d" % k for k in local)
                    if (name, const, local) not in clones:
                        clones[(name, const, local)] = new
                        todo.append((name, const, local))
                    lines[i] = l[:m.start(1)] + new + l[m.end(1):]
            return lines

        todo, done, fn = [], [], None
        for l in out:
            if fn is None:
                done.append(l)
                if l.startswith("define "):
                    fn, define = [], l
            elif l == "}":
                done += redirect(fn, define) + [l]
                fn = None
            else:
                fn.append(l)
        out = done
        while todo:
            name, const, local = todo.pop()
            define, fn = bodies[name]
            body = redirect(_function(fn, define, inline, const, local)[0], define, local)
            d = define.replace("@" + name + "(", "@" + clones[(name, const, local)] + "(", 1).replace("linkonce_odr", "internal", 1)
            d = re.sub(r" (dso_local|comdat|!dbg !\d+|unnamed_addr)(?=[ {])", "", d)
            body = [re.sub(r", !dbg !\d+", "", b) for b in body if "@llvm.dbg." not in b]
            out += ["", d] + body + ["}"]
    text = "\n".join(out)
    text = re.sub(r"^declare (float|double) @llvm\.fmuladd\.f\d+\(", lambda m: "declare %s @mkgp2pc_fmadd%s(" % (m.group(1), "f" if m.group(1) == "float" else ""), text, flags=re.M)
    return text, total


def main():
    """compares the choice with MWCC's for the functions of port/tests/gekko/fused.cpp"""
    import subprocess
    src = os.path.join(ROOT, "port", "tests", "gekko", "fused.cpp")
    want, space = {}, ""
    for l in open(src, encoding="utf-8"):
        m = re.match(r"namespace (\w+)", l)
        space = m.group(1) if m else space
        m = re.match(r"/\* (\d+|left|right) \*/ \w+ (\w+)\(", l)
        if m:
            want["%d%s%d%s" % (len(space), space, len(m.group(2)), m.group(2))] = m.group(1)
    ir = subprocess.run(["clang++", "-m32", "-O0", "-S", "-emit-llvm", "-w", "-o", "-", src], capture_output=True, text=True, check=True).stdout
    body = {m.group(1): m.group(0) for m in re.finditer(r"^define [^@]*@([\w.]+)\(.*?^}", rewrite(ir, "")[0], re.M | re.S)}

    def count(f):
        return len(re.findall(r"call \w+ @mkgp2pc_fmadd", body[f])) + sum(count(c) for c in re.findall(r"call [^@\n]*@([\w.]+)\(", body[f]) if c in body and c != f)

    def choice(f, like):
        if like.isdigit():
            return str(count(f))
        negated = dict(re.findall(r"(%[\w.]+) = fneg float (\S+)", body[f]))
        for m in re.findall(r"@mkgp2pc_fmaddf\(float (\S+), float (\S+),", body[f]):
            for v in m:
                v = negated.get(v, v)
                if v in ("0x3FE6666660000000", "0x3FE99999A0000000"):
                    return "left" if v == "0x3FE6666660000000" else "right"
    bad = 0
    for f in body:
        k = next((k for k in want if f.startswith("_ZN" + k + "E")), None)
        if k and choice(f, want[k]) != want[k]:
            bad += 1
            print("%s: MWCC %s, here %s" % (k, want[k], choice(f, want[k])))
    print("%d functions, %d with another choice than MWCC's" % (len(want), bad))
    return 1 if bad or not want else 0


if __name__ == "__main__":
    raise SystemExit(main())
