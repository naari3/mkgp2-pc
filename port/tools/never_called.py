#!/usr/bin/env python3
"""Game functions that no play under the checker ever called, with why.

The lockstep checker (port/lockstep, docs/port/float_math.md) counts every
call of every game function it watches, in notes.*.sum next to its notes.
A function no play called is not compared either; this lists them, for the
game's own code (the units under game/ in splits.txt), and puts each one in
one of these groups, from main.dol's own references (read from main.dol
by address: branches, lis/addi pairs, words in data, small data):

  not watched     the port has no body of its own for it (the checker's
                  table has no F line): folded into its caller, or the port
                  supplies another one. No play can count it.
  no reference    nothing in main.dol refers to it: linked, never used.
  dead callers    referred to only by functions that are themselves never
                  called and not referred to by any called one.
  virtual         only in a virtual table, and no play called that slot:
                  "class used" when a play ran some other function of
                  the class, "class never used" when none did.
                  For these the list also names the called functions
                  that lead to the class's constructor (the path not taken).
  data only       only in a table of the game's (a state machine, a list of
                  callbacks) that no called function's path picked.
  branch          a function the plays did call refers to it: the plays
                  did not take that path (a menu line, an error, a mode).
  unwatched       referred to by a function the checker does not watch.

  ", developer screens" is added when every called function that leads to
  it belongs to the developers' screens (DEVELOPER below): those are reached
  only from the debug scene list, not in a cabinet's own flow.

Usage:
  never_called.py [--dol FILE] [--notes GLOB ...] [--out FILE]

  --dol    main.dol (default build/lockstep/main.dol, which
           `lockstep_check.py table --iso` writes).
  --notes  notes.*.sum files or directories holding them, to count calls
           from (default build/lockstep, where every play under the
           checker writes; `lockstep_check.py table` empties it, so keep
           copies of earlier plays' notes and give them here too).
  --out    one line per function: unit, name, group, up to 3 referrers.
Prints the count of each group and the units with most in "branch".
"""
import argparse, bisect, collections, glob, os, re, struct, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


# The developers' screens (docs/port/debug.md): reached only from the debug
# scene list, never in a cabinet's own flow.
DEVELOPER = re.compile(r"clYokome|clEzTop|clMiyazaki|Miyazaki|clHidaka|DbgMenu|DbgScene|DrawDebugOverlay|clLiveTest")


def game_functions():
    units, cur = [], None
    for l in open(os.path.join(ROOT, "config/GNLJ82/splits.txt")):
        m = re.match(r"^(\S.*):$", l)
        if m:
            cur = m.group(1)
            continue
        m = re.match(r"\s+\.text\s+start:0x(\w+) end:0x(\w+)", l)
        if m and cur:
            units.append((int(m.group(1), 16), int(m.group(2), 16), cur))
    units.sort()
    starts = [u[0] for u in units]
    fns = {}
    for l in open(os.path.join(ROOT, "config/GNLJ82/symbols.txt")):
        m = re.match(r"(\S+) = \.text:0x(\w+); // type:function", l)
        if not m:
            continue
        a = int(m.group(2), 16)
        i = bisect.bisect_right(starts, a) - 1
        if i >= 0 and a < units[i][1] and units[i][2].startswith("game/"):
            fns[m.group(1)] = units[i][2]
    return fns


def symbols():
    """every function and object of symbols.txt: (address, size, name, kind)"""
    out = []
    for l in open(os.path.join(ROOT, "config/GNLJ82/symbols.txt")):
        m = re.match(r"(\S+) = \S+:0x(\w+); // type:(function|object)(?: size:0x(\w+))?", l)
        if m:
            out.append((int(m.group(2), 16), int(m.group(4) or "0", 16), m.group(1), "fn" if m.group(3) == "function" else "obj"))
    out.sort()
    return out


def references(dol):
    """target -> the functions and objects of main.dol that refer to it, by
    address: relative branches, words in data that hold a function's
    address, and lis/addi (or ori) pairs in code; name -> fn/obj"""
    syms = symbols()
    kind = {n: k for a, s, n, k in syms}
    starts = [a for a, s, n, k in syms]
    fnat = {a: n for a, s, n, k in syms if k == "fn"}
    raw = open(dol, "rb").read()
    hdr = struct.unpack(">18I18I18I", raw[:0xD8])
    secs = [(hdr[18 + i], hdr[i], hdr[36 + i], i < 7) for i in range(18) if hdr[36 + i]]

    def owner(a):
        i = bisect.bisect_right(starts, a) - 1
        while i >= 0 and syms[i][1] == 0 and syms[i][0] < a:
            i -= 1  # (an entry without a size: take the one before)
        if i >= 0 and (a < syms[i][0] + max(syms[i][1], 4)):
            return syms[i][2]
        return None

    refs = collections.defaultdict(set)
    DFORM = {14, 24, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55}

    def add(t, at):
        """a reference from the code or data at `at` to address t"""
        o = owner(at)
        if not o:
            return
        if t in fnat:
            if o != fnat[t]:
                refs[fnat[t]].add(o)
            return
        n = owner(t)
        if n and kind.get(n) == "obj" and n != o:
            refs[n].add(o)

    base = {}  # r2, r13: set once by __init_registers (lis, addi)
    for addr, off, size, text in secs:
        words = struct.unpack(">%dI" % (size // 4), raw[off:off + size // 4 * 4])
        hi = {}
        for k, w in enumerate(words):
            at = addr + 4 * k
            if at in fnat:
                hi = {}
            if not text:
                if 0x80000000 <= w < 0x81800000:
                    add(w, at)
                continue
            op, rd, ra, imm = w >> 26, w >> 21 & 31, w >> 16 & 31, w & 0xFFFF
            simm = imm - 0x10000 if imm & 0x8000 else imm
            if op == 18:  # b, bl
                d = w & 0x03FFFFFC
                if d & 0x02000000:
                    d -= 0x04000000
                add((d if w & 2 else at + d) & 0xFFFFFFFF, at)
            elif op == 15 and ra == 0:  # lis
                hi[rd] = imm << 16
            elif op in DFORM and ra in hi:  # addi, ori, a load or a store from a lis
                t = (hi[ra] + (imm if op == 24 else simm)) & 0xFFFFFFFF
                if op == 14 and rd == ra and rd in (2, 13) and rd not in base:
                    base[rd] = t
                add(t, at)
                if op in (14, 24) and rd != ra:
                    hi.pop(rd, None)
            elif op in DFORM and ra in (2, 13) and ra in base:  # small data
                add((base[ra] + simm) & 0xFFFFFFFF, at)
    return refs, kind


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dol", default=os.path.join(ROOT, "build/lockstep/main.dol"))
    ap.add_argument("--notes", nargs="*")
    ap.add_argument("--table", default=os.path.join(ROOT, "build/lockstep/table"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build/never_called.txt"))
    a = ap.parse_args()
    if not os.path.exists(a.dol):
        sys.exit("no %s: lockstep_check.py table --iso puts main.dol there, or give --dol" % a.dol)
    pats = a.notes or [os.path.join(ROOT, "build/lockstep/notes.*.sum")]
    called = set()
    nfiles = 0
    for p in pats:
        for f in glob.glob(p if p.endswith(".sum") else os.path.join(p, "notes.*.sum")):
            nfiles += 1
            for l in open(f, errors="replace"):
                m = re.match(r"F (\S+) calls", l)
                if m:
                    called.add(m.group(1))
    if not nfiles:
        sys.exit("no notes.*.sum found (run plays under the checker first)")
    watched = set(re.findall(r"^F \S+ \S+ \S+ \S+ (\S+)", open(a.table).read(), re.M))
    fns = game_functions()
    refs, kind = references(a.dol)
    never = {n for n in fns if n not in called}

    def referrers(n, through_tables=False):
        """what refers to n, up to the first called (or unwatched) function;
        through never-called functions and data on the way, and through a
        class's virtual table (to its constructor) when asked"""
        out, seen, stack = set(), set(), [n]
        while stack:
            x = stack.pop()
            for r in refs.get(x, ()):
                if r in seen or r == x:
                    continue
                seen.add(r)
                if kind.get(r) == "fn":
                    if r in called:
                        out.add("called:" + r)
                    elif r in watched:
                        stack.append(r)
                    else:
                        out.add("unwatched:" + r)
                elif r.startswith("__vt__"):
                    out.add("vtable:" + r)
                    if through_tables:
                        stack.append(r)
                elif not r.startswith(("@etb", "@eti", "_eti", "extab")):
                    out.add("data:" + r)
                    stack.append(r)
        return out

    groups, rows = collections.Counter(), []
    for n in sorted(never, key=lambda k: (fns[k], k)):
        rs = referrers(n)
        if n not in watched:
            g = "not watched"
        elif not refs.get(n):
            g = "no reference"
        elif any(r.startswith("called:") for r in rs):
            g = "branch"
        elif any(r.startswith("vtable:") for r in rs):
            classes = [r[len("vtable:__vt__"):] for r in rs if r.startswith("vtable:")]
            used = any(("__" + c + "F") in x for c in classes for x in called)
            g = "virtual, class used" if used else "virtual, class never used"
        elif any(r.startswith("unwatched:") for r in rs):
            g = "unwatched"
        elif rs:
            g = "data only"
        else:
            g = "dead callers"
        if g.startswith("virtual"):  # where the class is made: the called function that would make it
            rs |= {r for r in referrers(n, True) if r.startswith("called:")}
        callers = [r[7:] for r in rs if r.startswith("called:")]
        if callers and all(DEVELOPER.search(c) for c in callers) or DEVELOPER.search(n):
            g += ", developer screens"
        groups[g] += 1
        rows.append((fns[n], n, g, sorted(rs, key=lambda r: (not r.startswith("called:"), r))[:3]))
    with open(a.out, "w") as f:
        for u, n, g, rs in rows:
            f.write("%s\t%s\t%s\t%s\n" % (u, n, g, " ".join(rs)))
    print("%d game functions, %d called in %d plays' notes, %d never" % (len(fns), len(called & set(fns)), nfiles, len(never)))
    for g, k in groups.most_common():
        print("  %5d %s" % (k, g))
    print("units with most never-taken branches:")
    for u, k in collections.Counter(u for u, n, g, rs in rows if g == "branch").most_common(15):
        print("  %5d %s" % (k, u))
    print("list:", os.path.relpath(a.out, os.getcwd()))


if __name__ == "__main__":
    main()
