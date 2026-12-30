#!/usr/bin/env python3
"""What each game function does in main.dol and in the port's build, without
running either: which functions it calls, which slots of virtual tables,
which variables, and which offsets of a structure it uses.

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
    python3 port/tools/dol_census.py --iso THE.iso [--only REGEX] [--all]

The decomp's own build is main.dol byte for byte, so a difference comes from
the port: a patch taken over wrongly, a name wired to another symbol, a
virtual slot moved by mwcc_cxx_abi.py, a header of port/compat. About ten
seconds; docs/port/upstream_sync.md says when to run it. Known differences
and their reasons are in port/tools/dol_census_known.txt (`--all` shows them).
"""
import argparse
import collections
import concurrent.futures
import glob
import os
import re
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "port", "tools"))
import gekko_math_check  # noqa: E402
from mwcc_data_layout import plain_name  # noqa: E402

KNOWN = os.path.join(ROOT, "port", "tools", "dol_census_known.txt")


class Dol:
    def __init__(self, path):
        self.raw = open(path, "rb").read()
        self.head = struct.unpack(">54I", self.raw[:0xD8])
        self.fns, self.objs = {}, []
        names = {}
        for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
            m = re.match(r"(\S+) = \.(\w+):0x(\w+); // type:(\w+)(?: size:0x(\w+))?", line)
            if not m:
                continue
            at, size = int(m.group(3), 16), int(m.group(5) or "0", 16)
            names[m.group(1)] = at
            if m.group(4) == "function":
                self.fns[at] = (m.group(1), size)
            elif m.group(4) == "object":
                self.objs.append((at, max(size, 1), m.group(1)))
        self.objs.sort()
        self.starts = [o[0] for o in self.objs]
        self.sda = {13: names.get("_SDA_BASE_", 0), 2: names.get("_SDA2_BASE_", 0)}
        if not all(self.sda.values()):
            self.sda = self._bases()

    def _bases(self):
        """r13 and r2, as __init_registers sets them: lis, ori"""
        out = {}
        at = next(a for a, (n, _) in self.fns.items() if n == "__init_registers")
        for a in range(at, at + self.fns[at][1], 4):
            w = self.word(a)
            if w >> 26 == 15 and not w >> 16 & 31:
                out[w >> 21 & 31] = (w & 0xFFFF) << 16
            elif w >> 26 == 24 and w >> 21 & 31 == w >> 16 & 31:
                out[w >> 16 & 31] = out.get(w >> 16 & 31, 0) | w & 0xFFFF
        return {r: out[r] for r in (13, 2)}

    def word(self, a):
        h = self.head
        for k in range(18):
            if h[36 + k] and h[18 + k] <= a < h[18 + k] + h[36 + k]:
                return struct.unpack_from(">I", self.raw, h[k] + a - h[18 + k])[0]
        return 0

    def object(self, a):
        import bisect
        k = bisect.bisect_right(self.starts, a) - 1
        if k >= 0 and a < self.objs[k][0] + self.objs[k][1]:
            return self.objs[k][2]
        return None

    def function(self, at):
        """(calls by name, slots of indirect calls, variables)"""
        calls, slots, data = collections.Counter(), collections.Counter(), set()
        name, size = self.fns[at]
        start = {13: self.sda[13], 2: self.sda[2]}
        reg, states = dict(start), {}
        loaded, ctr = {}, None   # register -> displacement it was loaded with

        anchors = set()

        def use(a, base=None):
            n = self.fns[a][0] if a in self.fns else self.object(a)
            if n:
                data.add(n)
            # MWCC reaches all of a unit's data from the address of the first object
            if base is not None and base not in self.sda.values() and base != a and self.object(base) != n:
                anchors.add(self.object(base))
        for a in range(at, at + size, 4):
            w = self.word(a)
            op, d, s = w >> 26, w >> 21 & 31, w >> 16 & 31
            if a in states:   # what held at the branch that comes here
                reg = {**states[a], **reg}
            if op in (16, 18) and not w & 1:
                bits = 16 if op == 16 else 26
                t = w & (1 << bits) - 4
                t = a + (t - (1 << bits) if t >> bits - 1 else t)
                if a < t < at + size:
                    states[t] = {**states.get(t, {}), **reg}
                if op == 16:
                    continue
                if at <= t < at + size:
                    reg = dict(start)
                    continue
            if w == 0x4E800020:
                reg = dict(start)
                continue
            imm = w & 0xFFFF
            simm = imm - 0x10000 if imm & 0x8000 else imm
            if op == 18:
                t = a + ((w & 0x3FFFFFC) - (0x4000000 if w & 0x2000000 else 0))
                if t in self.fns and (w & 1 or not at <= t < at + size):
                    calls[self.fns[t][0]] += 1
                if w & 1:
                    for r in [0] + list(range(3, 13)):
                        reg.pop(r, None)
                        loaded.pop(r, None)
                continue
            if op == 19 and w >> 1 & 0x3FF == 528 and w & 1:   # bctrl
                if ctr is not None:
                    slots[ctr] += 1
                for r in [0] + list(range(3, 13)):
                    reg.pop(r, None)
                    loaded.pop(r, None)
                continue
            if op == 31 and w >> 1 & 0x3FF == 467:             # mtspr
                if (w >> 16 & 31) == 9:
                    ctr = loaded.get(d)
                continue
            if op == 15 and s == 0:
                reg[d] = imm << 16
                loaded.pop(d, None)
                continue
            if op in (12, 13, 14) and s and s in reg:
                base = reg[s]
                reg[d] = base + simm & 0xFFFFFFFF
                use(reg[d], base if base & 0xFFFF else None)
                loaded.pop(d, None)
                continue
            if op == 14 or op == 15:
                reg.pop(d, None)
                loaded.pop(d, None)
                continue
            if 32 <= op <= 55 or op in (56, 57, 60, 61):
                if op in (56, 57, 60, 61):
                    simm = (w & 0xFFF) - (0x1000 if w & 0x800 else 0)
                if s and s in reg:
                    use(reg[s] + simm & 0xFFFFFFFF, reg[s] if reg[s] & 0xFFFF else None)
                if op in (33, 35, 37, 39, 41, 43, 45, 49, 51, 53, 55) and s in reg:
                    reg[s] = reg[s] + simm & 0xFFFFFFFF
                if op in (32, 33, 34, 35, 40, 41, 42, 43):
                    reg.pop(d, None)
                    loaded.pop(d, None)
                    if op == 32 and d == s == 12:   # lwz r12, slot(r12)
                        loaded[d] = simm
                continue
            if op == 31:
                x = w >> 1 & 0x3FF
                if x == 444 and d == (w >> 11 & 31):           # mr
                    for table in (reg, loaded):
                        if d in table:
                            table[s] = table[d]
                        else:
                            table.pop(s, None)
                    continue
                if x == 266 and d in reg:
                    pass
                target = s if x in (28, 60, 124, 284, 316, 412, 444, 476, 24, 536, 792, 824, 922, 954, 26) else d
                if x not in (0, 32, 151, 183, 215, 247, 407, 439, 144, 146, 663, 695, 727, 759, 983, 535, 567, 599, 631):
                    reg.pop(target, None)
                    loaded.pop(target, None)
                continue
            if op in (20, 21, 23, 24, 25, 26, 27, 28, 29):
                if op == 24 and d in reg:
                    reg[s] = reg[d] | imm
                    use(reg[s])
                else:
                    reg.pop(s, None)
                loaded.pop(s, None)
                continue
            if op in (7, 8, 12, 13):
                reg.pop(d, None)
                loaded.pop(d, None)
        return calls, slots, data, anchors


ALIAS = {"_Znwj": "__nw__FUl", "_ZnwjPKci": "__nw__FUl", "__nw__FUlPCci": "__nw__FUl", "_Znaj": "__nwa__FUl", "_ZdlPv": "__dl__FPv",
         "_ZdlPvj": "__dl__FPv", "_ZdaPv": "__dla__FPv", "_ZdaPvj": "__dla__FPv", "snprintf": "sprintf", "vsnprintf": "vsprintf",
         "sinf": "sin", "cosf": "cos", "tanf": "tan", "asinf": "asin", "acosf": "acos", "atanf": "atan", "atan2f": "atan2"}
# what each compiler takes for its own purposes, or calls in its own way: a
# destructor directly, through the table, or not at all when it is empty; and
# the standard library, which is the host's here
RUNTIME = re.compile(r"__dt__|Q\d3std|abs$|__(nw|nwa|dl|dla)__|mem(cpy|set|move)$|__(copy|div2|mod2|cvt_|sh[lr]2|save|rest|ptmf_|construct_|destroy_|"
                     r"destroy_|dynamic_cast|unexpected|throw|end_catch|fill_mem|register_global)|_(save|rest)[gf]pr|mkgp2pc_|__(c|gxx|cxa)|_Unwind|llvm")


# strings, numbers and tables that have no name in the source
LITERAL = re.compile(r"@|lbl_|jumptable_|__vt__|__RTTI|str_|s_|\.\.\.")


def game_name(n, known):
    """the name main.dol's symbols have for a symbol of the port"""
    n = plain_name(n)
    if n in known:
        return n
    m = re.match(r"mkgp2pc_[cd]t2?__(.*)$", n)
    if m:
        return m.group(1)
    m = re.match(r"_Z\d+(mkgp2pc_\w+?)f+$|_Z\d+([a-z]+2?)f+$", n)
    if m:
        n = m.group(1) or m.group(2)
    n = re.sub(r"^(mkgp2pc_|mk_)", "", n)
    return ALIAS.get(n, n)


def port_side(build, known):
    """name -> (calls, slots, variables) of each function in the units' IR"""
    fns, inner, aliases = {}, {}, []
    for ll in glob.glob(os.path.join(build, "src__*.ll")):
        syms = ll[:-3] + ".o.cxxsyms"
        new = dict(l.split()[:2] for l in open(syms) if len(l.split()) >= 2) if os.path.exists(syms) else {}
        rec, slot = None, {}
        for line in open(ll, encoding="utf-8", errors="replace"):
            if line.startswith("define "):
                name = re.search(r'@("[^"]+"|[\w.$]+)\(', line).group(1).strip('"')
                rec = (collections.Counter(), collections.Counter(), set(), ll, new, name)
                slot = {}
                if " internal " not in line and "linkonce_odr" not in line:
                    fns[game_name(new.get(name, name), known)] = rec
                else:
                    fns.setdefault(game_name(new.get(name, name), known), rec)
                inner[(ll, name)] = rec
                continue
            m = re.match(r"@([\w.$]+) = .*\balias .*@([\w.$]+)$", line)
            if m:
                aliases.append((ll, m.group(1), m.group(2)))
            if rec is None or "@llvm.dbg." in line:
                continue
            if line.startswith("}"):
                rec = None
                continue
            m = re.match(r"\s*(%[\w.]+) = getelementptr inbounds ptr, ptr %vtable[\w.]*, i\d+ (\d+)", line)
            if m:
                rec[1][4 * int(m.group(2))] += 1
            line = re.sub(r"!\w+.*$", "", line)
            m = re.search(r'\bcall [^@\n]*?@("[^"]+"|[\w.$]+)\(', line)
            if m:
                rec[0][m.group(1).strip('"')] += 1
                line = line[m.end():]
            for n in re.findall(r'@("[^"]+"|[\w.$]+)', line):
                n = n.strip('"')
                if not n.startswith("llvm."):
                    rec[2].add(n)
    for ll, a, b in aliases:   # a class's C1 and C2 are one function
        if (ll, b) in inner:
            inner.setdefault((ll, a), inner[(ll, b)])
    return fns, inner


class Members:
    """The offsets main.dol's functions load from and store to, against those
    in the machine code of the port's units."""

    def __init__(self, dol, build, known):
        self.dol, self.at = dol, {n: a for a, (n, _) in dol.fns.items()}
        self.has, self.calls = {}, {}
        objs = [ll[:-3] + ".o" for ll in glob.glob(os.path.join(build, "src__*.ll"))]
        objs = [o for o in objs if os.path.exists(o)]
        run = lambda o: subprocess.run(["objdump", "-dr", "--no-show-raw-insn", o], capture_output=True, text=True).stdout
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as ex:
            for text in ex.map(run, objs):
                self._read(text, known)

    def _read(self, text, known):
        cur = None
        for line in text.splitlines():
            m = re.match(r"[0-9a-f]+ <(.+)>:", line)
            if m:
                cur = game_name(m.group(1), known)
                self.has.setdefault(cur, {0})
                self.calls.setdefault(cur, set())
                continue
            if cur is None:
                continue
            m = re.search(r"R_386_(?:PC32|PLT32)\s+(\S+)", line) or re.search(r"\tcall\s+[0-9a-f]+ <([^>+]+)>", line)
            if m:
                self.calls[cur].add(game_name(m.group(1), known))
            for m in re.finditer(r"(-?0x[0-9a-f]+)\((%\w+)", line):
                if m.group(2) not in ("%ebp", "%esp"):
                    self.has[cur].add(int(m.group(1), 16))
            m = re.search(r"\t(?:add|sub|lea|imul)\w*\s+\$(0x[0-9a-f]+),", line)
            if m:
                self.has[cur].add(int(m.group(1), 16))

    def _reach(self, name):
        out, level, seen = set(), {name}, {name}
        for _ in range(6):
            out.update(*(self.has.get(n, ()) for n in level))
            level = {c for n in level for c in self.calls.get(n, ())} - seen
            seen |= level
        return out

    def missing(self, name):
        if name not in self.has:
            return []
        at, size = self.at[name], self.dol.fns[self.at[name]][1]
        there, fixed = set(), set()   # registers that hold the address of a variable
        for a in range(at, at + size, 4):
            w = self.dol.word(a)
            op, d, s = w >> 26, w >> 21 & 31, w >> 16 & 31
            x = (w & 0xFFFF) - (0x10000 if w & 0x8000 else 0)
            if op == 15 and s == 0:
                fixed.add(d)
            elif op == 14:
                (fixed.add if s in fixed else fixed.discard)(d)
            elif 32 <= op <= 55 and op not in (46, 47):
                if s not in (1, 2, 13) and s not in fixed and x >= 16:
                    there.add(x)
                if op in (32, 33, 34, 35, 40, 41, 42, 43):
                    fixed.discard(d)
            elif op == 18 and w & 1:
                fixed -= {0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}
        left = there - self.has[name]
        if left:
            here = {v for v in self._reach(name) if v < 0x20000}
            # an array's place and the member's, or the next word of the same member
            left = {x for x in left if x not in here and x - 4 not in here and x - 8 not in here and not any(x - v in here for v in here)}
        return sorted(left)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--build", default=os.path.join(ROOT, "build", "pc-census"))
    ap.add_argument("--only", help="regular expression: these functions")
    ap.add_argument("--all", action="store_true", help="the known differences too")
    args = ap.parse_args()
    path = os.path.join(ROOT, "build", "dol_census.main.dol")
    gekko_math_check.read_dol(args.iso, path)
    dol = Dol(path)
    dolside = {n: dol.function(a) for a, (n, _) in dol.fns.items()}
    separate = set(dolside)
    dol_objects = {o[2] for o in dol.objs}
    dol_names = separate | dol_objects
    fns, inner = port_side(args.build, dol_names)

    def plain(n, new):
        return game_name(new.get(n, n), dol_names)

    def whole(first):
        """the function with all it calls that main.dol has not as functions of their own"""
        calls, slots, data, todo, seen = set(), set(), set(), [first], {id(first)}
        for rec in todo:
            slots.update(rec[1])
            data.update(plain(x, rec[4]) for x in rec[2])
            own = plain(rec[5], rec[4])
            for c in rec[0]:
                n = plain(c, rec[4])
                sub = inner.get((rec[3], c)) or fns.get(n)
                if n in separate and not (sub and rec[5] != c and n == own):   # (C1 calls C2)
                    calls.add(n)
                elif sub is None:
                    calls.add(n)
                elif id(sub) not in seen:
                    seen.add(id(sub))
                    todo.append(sub)
        return calls, slots, data

    rows = []
    for name in sorted(fns):
        if name not in dolside or args.only and not re.search(args.only, name):
            continue
        calls, slots, data = whole(fns[name])
        c0, s0, d0, anchors = dolside[name]
        rows.append((name, calls, slots, data, set(c0), set(s0), d0, anchors))
    port_names = {plain(x, r[4]) for r in inner.values() for x in r[2]}
    # MWCC also expands functions that exist by themselves: what those do
    # belongs to the caller then
    parts = {n: whole(r) for n, r in fns.items()}
    closure = {}

    def reach(name):
        if name not in closure:
            closure[name] = out = (set(), set(), set())
            level, seen = {name}, {name}
            for _ in range(6):
                below = [parts[n] for n in level if n in parts]
                for x in below:
                    for k in range(3):
                        out[k].update(x[k])
                level = {c for x in below for c in x[0]} - seen
                seen |= level
        return closure[name]
    members = Members(dol, args.build, dol_names)
    known, used = {}, set()
    for line in open(KNOWN, encoding="utf-8"):
        if line.strip() and line[0] != "#":
            known[line.split("  # ")[0].strip()] = line.partition("  # ")[2].strip()
    shown = 0
    for name, calls, slots, data, c0, s0, d0, anchors in rows:
        # what a destructor called there does may be written out here
        inside = {c for x in c0 if x.startswith("__dt__") for c in dolside[x][0]}
        gone = {c for c in calls if c not in c0 and c in separate and c not in inside}
        more = [set(), set(), set()]
        for c in calls & separate:   # (also one that is still called: MWCC expands a recursive function a few levels)
            for k in range(3):
                more[k] |= reach(c)[k]
        # called here, neither called there nor expanded there
        wrong = set()
        for c in gone:
            x = dolside[c]
            if not set(x[0]) <= c0 | more[0] or not set(x[1]) <= s0:
                wrong.add(c)
        new = {c for c in c0 if c not in calls and c not in more[0]}
        out = []
        wrong, new = ({c for c in x if not RUNTIME.search(c)} for x in (wrong, new))
        for c in sorted(wrong):
            out.append("calls %s only here" % c)
        for c in sorted(new):
            out.append("calls %s only in main.dol" % c)
        for s in sorted(slots - s0 - more[1]):
            out.append("slot %x only here" % s)
        for s in sorted(s0 - slots - more[1]):
            out.append("slot %x only in main.dol" % s)
        there = [d for d in sorted((d0 - data - more[2] - anchors) & port_names) if not LITERAL.match(d)]
        for d in there:
            out.append("uses %s only in main.dol" % d)
        # (MWCC's address of a table is not always found, so only beside one that is missing here)
        for d in sorted(data - d0 - more[2]) if there else ():
            if d in dol_objects and not LITERAL.match(d):
                out.append("uses %s only here" % d)
        off = members.missing(name)
        if off:
            out.append("offset %s only in main.dol" % " ".join("%x" % x for x in off))
        for x in out:
            line = "%s: %s" % (name, x)
            if line in known:
                used.add(line)
                if args.all:
                    print("%s  # %s" % (line, known[line]))
                continue
            shown += 1
            print(line)
    if not args.only:
        for line in sorted(set(known) - used):
            print("no longer there, take it out of dol_census_known.txt: " + line)
    print("%d functions compared, %d differences, %d more known" % (len(rows), shown, len(used)))
    return 1 if shown else 0


if __name__ == "__main__":
    sys.exit(main())
