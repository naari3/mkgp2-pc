#!/usr/bin/env python3
"""Calls game functions that no play reaches, one by one, under the lockstep
checker: each call is compared with main.dol's like any call of a play.

    python3 port/tools/direct_call.py --iso THE.iso --list never.txt [--groups branch] [--only REGEX]
                                      [--calls 4] [--state race|attract] [--work DIR]

--list is the --out file of never_called.py (unit, name, group, referrers).
Needs the lockstep build and its table (docs/port/float_math.md):

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --lockstep
    python3 port/tools/lockstep_check.py table --iso THE.iso

The game is started once with the checker on, driven to the chosen state (a
Grand Prix race on the automatic driver, or the attract loop), and then each
function is called through the control port's `call fork`: in a copy of the
process, so that a crash or a hang ends that copy only and the game stays as
it was for the next call. Each copy writes its own notes; at the end
`lockstep_check.py report` reads them with the rest.

The arguments come from the function's types in the debug information of the
port's build (the .ll files next to the objects): an enumeration gets its
values, a flag 0 and 1, an index small numbers, a float a few ordinary values,
a vector or a matrix a buffer with an ordinary position or rotation, and a
pointer to a class (this as well) an object of that class that the running
game holds in a global variable (or a global object of the class). A
function whose object the game does not hold at that moment is left out and
named in the summary. Functions that return a structure (the port's ABI
returns those through a hidden pointer and the callee pops it) are left out
too.

Linux only (the call is i386 cdecl; on Windows a method takes this in ecx).
"""
import argparse, glob, os, random, re, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
BUILD = os.path.join(ROOT, "build", "pc-census-lockstep")
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402

FULL = {}  # a class's description with its members, from whichever unit has them
REF = re.compile(r'@("[^"]+"|[A-Za-z_][\w.$]*)')
ATTR = re.compile(r'(\w+): ("(?:[^"\\]|\\.)*"|!\d+|[-\w|.]+)')


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Unit:
    """One .ll: its metadata and its function definitions."""

    def __init__(self, path):
        self.md, self.defs, self.globals, self.refs = {}, [], {}, {}
        names = {}
        syms = path[:-3] + ".o.cxxsyms"
        if os.path.exists(syms):
            for l in open(syms):
                p = l.split()
                if len(p) >= 2:
                    names[p[0]] = p[1]
        self.names = names
        inside = None
        for line in open(path, encoding="utf-8", errors="replace"):
            if inside is not None:
                if line.startswith("}"):
                    inside = None
                else:
                    for r in REF.findall(line):
                        if r != inside:
                            self.refs.setdefault(inside, set()).add(r.strip('"'))
                continue
            if line.startswith("!"):
                m = re.match(r"!(\d+) = (?:distinct )?(.*)$", line)
                if m:
                    self.md[int(m.group(1))] = m.group(2)
            elif line.startswith("define "):
                m = re.match(r'define (.*?)@("[^"]+"|[\w.$]+)\((.*)\)[^(]*!dbg !(\d+)', line)
                if m:
                    self.defs.append((m.group(2).strip('"'), m.group(1), m.group(3), int(m.group(4))))
                    inside = m.group(2).strip('"')
                elif line.rstrip().endswith("{"):
                    m = re.match(r'define .*?@("[^"]+"|[\w.$]+)\(', line)
                    inside = m.group(1).strip('"') if m else None
            elif line.startswith("@"):
                m = re.match(r'@("[^"]+"|[\w.$]+) = .*!dbg !(\d+)', line)
                if m:
                    self.globals[int(m.group(2))] = m.group(1).strip('"')

    def attrs(self, i):
        t = self.md.get(i, "")
        return dict(ATTR.findall(t)), t

    def ref(self, v):
        return int(v[1:]) if v and v.startswith("!") and v[1:].isdigit() else None

    def tuple_of(self, i):
        t = self.md.get(i, "")
        return [int(x) if x.isdigit() else None for x in re.findall(r"!(\d+)|null", t)] if t.startswith("!{") else []

    def type(self, i, depth=0):
        """A plain description of a type: (kind, ...)."""
        if i is None:
            return ("void",)
        if depth > 20:
            return ("other",)
        a, t = self.attrs(i)
        name = a.get("name", "").strip('"')
        if t.startswith("!DIBasicType"):
            size = int(a.get("size", "0"))
            enc = a.get("encoding", "")
            if "float" in enc:
                return ("float",) if size == 32 else ("double",)
            if "boolean" in enc:
                return ("bool",)
            return ("int", size, "unsigned" not in enc and "unsigned_char" not in enc, name)
        if t.startswith("!DIDerivedType"):
            tag = a.get("tag", "")
            base = self.ref(a.get("baseType"))
            if tag in ("DW_TAG_pointer_type", "DW_TAG_reference_type", "DW_TAG_rvalue_reference_type"):
                return ("ptr", self.type(base, depth + 1), "DIFlagArtificial" in a.get("flags", ""))
            if tag == "DW_TAG_typedef":
                inner = self.type(base, depth + 1)
                return inner if inner[0] != "int" else inner[:3] + (name or inner[3],)
            if tag == "DW_TAG_ptr_to_member_type":
                return ("other",)
            return self.type(base, depth + 1)  # const, volatile
        if t.startswith("!DICompositeType"):
            tag = a.get("tag", "")
            ident = a.get("identifier", "").strip('"') or name
            size = int(a.get("size", "0") or 0) // 8
            if tag == "DW_TAG_enumeration_type":
                vals = []
                for e in self.tuple_of(self.ref(a.get("elements"))):
                    ea, _ = self.attrs(e)
                    if "value" in ea:
                        try:
                            vals.append(int(ea["value"]))
                        except ValueError:
                            pass
                return ("enum", size * 8 or 32, vals, name)
            if tag == "DW_TAG_array_type":
                return ("array", self.type(self.ref(a.get("baseType")), depth + 1), size)
            fields, bases = [], []
            for e in self.tuple_of(self.ref(a.get("elements"))):
                ea, et = self.attrs(e)
                if et.startswith("!DIDerivedType") and ea.get("tag") == "DW_TAG_member" and "DIFlagStaticMember" not in ea.get("flags", ""):
                    fields.append((ea.get("name", "").strip('"'), int(ea.get("offset", "0")) // 8, self.ref(ea.get("baseType"))))
                elif et.startswith("!DIDerivedType") and ea.get("tag") == "DW_TAG_inheritance":
                    b, _ = self.attrs(self.ref(ea.get("baseType")))
                    bases.append(b.get("identifier", "").strip('"') or b.get("name", "").strip('"'))
            t = ("struct", ident, size, name, fields, bases, self)
            if fields and ident not in FULL:
                FULL[ident] = t
            return FULL.get(ident, t) if not fields else t
        if t.startswith("!DISubroutineType"):
            return ("fnptr",)
        return ("other",)


def scan(units_glob):
    """Every game function with its parameters; the global variables by type."""
    funcs, gvars, derived, callers = {}, [], {}, {}
    for path in sorted(glob.glob(units_glob)):
        if path.endswith(".host.ll"):
            continue
        u = Unit(path)
        unit = os.path.basename(path)[:-3]
        for gid, sym in u.globals.items():
            a, t = u.attrs(gid)
            var = u.ref(a.get("var"))
            if var is None:
                continue
            va, _ = u.attrs(var)
            ty = u.type(u.ref(va.get("type")))
            gvars.append((u.names.get(sym, sym), ty))
            if ty[0] == "struct":
                for b in ty[5]:
                    derived.setdefault(b, set()).add(ty[1])
        for caller, refs in u.refs.items():  # who calls or takes the address of whom
            for r in refs:
                callers.setdefault(u.names.get(r, r), set()).add(u.names.get(caller, caller))
        for name, head, irargs, dbg in u.defs:
            a, _ = u.attrs(dbg)
            sty = u.ref(a.get("type"))
            ta, _ = u.attrs(sty)
            types = u.tuple_of(u.ref(ta.get("types")))
            if not types:
                continue
            argnames = {}
            for mid, text in u.md.items():
                if text.startswith("!DILocalVariable") and ("scope: !%d," % dbg) in text and " arg: " in text:
                    la = dict(ATTR.findall(text))
                    argnames[int(la["arg"])] = la.get("name", "").strip('"')
            params = [u.type(x) for x in types[1:]]
            ret = u.type(types[0])
            mw = u.names.get(name, name)
            funcs[mw] = dict(ir=name, unit=unit, ret=ret, params=params, names=[argnames.get(k + 1, "") for k in range(len(params))],
                             sret="sret" in irargs, byval="byval" in irargs or re.search(r"%[\w.]+\.1\b", irargs) is not None,
                             variadic="..." in irargs)
            for t in params:
                if t[0] == "struct":
                    for b in t[5]:
                        derived.setdefault(b, set()).add(t[1])
    return funcs, gvars, derived, callers


# ---- arguments ----

INDEX = re.compile(r"idx|index|kart|player|slot|^no$|^i$|^n$|num|id$|Id$|cabinet|side|lane|^k$|which|seat|course|cup|round|rank|place|chara|lap")
FLAG = re.compile(r"^(is|has|on|enable|flag|visible|show|use|b)[A-Z_]|flag|enable|on$|^b$")
TIME = re.compile(r"time|frame|timer|count|delay|duration|wait|tick")
ANGLE = re.compile(r"angle|rot|yaw|pitch|roll|theta|dir")


def scalars(t, name):
    k = t[0]
    if k == "bool":
        return [0, 1]
    if k == "enum":
        vals = sorted(set(t[2]))
        return vals[:12] if vals else [0, 1]
    if k == "int":
        bits, signed = t[1], t[2]
        if bits == 8 or FLAG.search(name):
            base = [0, 1, 2] if bits == 8 and not FLAG.search(name) else [0, 1]
        elif INDEX.search(name):
            base = [0, 1, 2, 3, 5, 7]
        elif TIME.search(name):
            base = [0, 1, 30, 60, 600]
        else:
            base = [0, 1, 2, 3, 10, 100] + ([-1] if signed else [])
        return base
    if k in ("float", "double"):
        if ANGLE.search(name):
            return [0.0, 0.5, 1.5707964, -1.0, 3.1415927]
        if TIME.search(name):
            return [0.0, 1.0, 0.016666668, 2.5, 30.0]
        return [0.0, 1.0, 0.5, -1.0, 2.0, 10.0, 100.0, 0.25]
    return None


def words_of(t, v):
    import struct as st
    k = t[0]
    if k == "float":
        return [st.unpack("<I", st.pack("<f", v))[0]]
    if k == "double":
        lo, hi = st.unpack("<II", st.pack("<d", v))
        return [lo, hi]
    if k == "int" and t[1] == 64:
        return [v & 0xFFFFFFFF, (v >> 32) & 0xFFFFFFFF]
    return [v & 0xFFFFFFFF]


def is_vec(t):
    return t[0] == "struct" and t[2] in (12, 16) and len(t[4]) >= 3 and all(f[0] in ("x", "y", "z", "w") for f in t[4][:3])


def is_mtx(t):
    return (t[0] == "struct" and t[2] in (48, 64) and re.search(r"Mtx|Matrix", t[3] or "")) or (
        t[0] == "array" and t[2] in (48, 64)) or (t[0] == "array" and t[2] == 16 and t[1][0] == "float")  # float (*)[4]


def fill_for(t, rnd):
    """Words to put behind a pointer to t (a buffer the call may read)."""
    import struct as st
    f = lambda x: st.unpack("<I", st.pack("<f", x))[0]
    if t[0] == "struct" and is_vec(t):
        pos = rnd.choice([(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (-523.5, 1461.9, -2141.0), (100.0, 5.0, -200.0)])
        return [f(x) for x in pos] + ([f(1.0)] if t[2] == 16 else [])
    if is_mtx(t):
        c, s = rnd.choice([(1.0, 0.0), (0.0, 1.0), (0.70710677, 0.70710677)])
        m = [c, 0.0, -s, 10.0, 0.0, 1.0, 0.0, 5.0, s, 0.0, c, -20.0]
        if t[2] in (16, 64):  # a row pointer: a 4x4 to be safe
            m += [0.0, 0.0, 0.0, 1.0]
        return [f(x) for x in m]
    if t[0] == "int" and t[1] == 8:
        return [0x00434241]  # "ABC"
    if t[0] in ("float", "double", "int", "enum", "bool"):
        return [0]
    return None


def find_objects(g, gvars, wanted, derived, budget):
    """The objects the running game holds: global objects and what global
    pointers point at, and from there the objects their members point at or
    hold (a few steps deep), by the types of the debug information. Reads go
    to the game a few hundred at a time (it answers them all between two
    frames)."""
    objects, seen, queue = {}, set(), []
    structs = [(sym, ty) for sym, ty in gvars if ty[0] == "struct"]
    for (sym, ty), (ok, out, _) in zip(structs, g.batch(["sym %s" % sym for sym, _ in structs])):
        if ok and out:
            queue.append((int(out[0].split()[-1], 16), ty, 0))
    queue += [(("*", sym), ty[1], 0) for sym, ty in gvars if ty[0] == "ptr" and ty[1][0] == "struct"]
    reads = 0

    def word_list(out):
        return [int(x, 16) for line in out for x in line.split(":", 1)[1].split()]

    while queue and reads < budget:
        batch, queue = queue[:300], queue[300:]
        ptrs = [k for k, it in enumerate(batch) if isinstance(it[0], tuple)]
        for k, (ok, out, _) in zip(ptrs, g.batch(["u32 %s" % batch[k][0][1] for k in ptrs])):
            v = int(out[0].split()[-1], 16) if ok and out else 0
            batch[k] = (v, batch[k][1], batch[k][2]) if 0x08000000 <= v < 0xF0000000 else None
        reads += len(ptrs)
        todo = []
        for it in batch:
            if it is None:
                continue
            addr, ty, depth = it
            if not ty[4]:
                ty = FULL.get(ty[1], ty)
            key = (addr, ty[1])
            if key in seen:
                continue
            seen.add(key)
            entry = ["0x%x" % addr, addr, True, set()]
            objects.setdefault(ty[1], []).append(entry)
            if ty[3]:  # by its plain name too: a unit that only declares it has no identifier
                objects.setdefault(("name", ty[3]), []).append(entry)
            if depth < 4 and ty[4] and ty[2] >= 4:
                todo.append((addr, ty, depth, entry))
        answers = g.batch(["u32 0x%x %d" % (a, min(ty[2], 4096) // 4) for a, ty, _, _ in todo])
        reads += len(todo)
        for (addr, ty, depth, entry), (ok, out, _) in zip(todo, answers):
            if not ok:
                continue
            mem = word_list(out)
            unit = ty[6]
            for fname, off, fid in ty[4]:  # a pool's free entry is not an object the game would pass
                if LIVE.match(fname or "") and off + 1 <= len(mem) * 4:
                    if (mem[off // 4] >> (8 * (off % 4))) & 0xFF == 0:
                        entry[2] = False
                    break
            for fname, off, fid in ty[4]:
                ft = unit.type(fid)
                if off + 4 > len(mem) * 4:
                    continue
                if ft[0] == "ptr" and ft[1][0] == "fnptr" and off % 4 == 0 and mem[off // 4]:
                    entry[3].add(mem[off // 4])  # what the object runs: its tick, update, callback
                elif ft[0] == "struct" and ft[4]:
                    # a smart pointer member (std::auto_ptr) is one step with what it holds
                    free = ft[1] in wanted or "auto_ptr" in (ft[1] or "")
                    queue.append((addr + off, ft, depth + (0 if free else 1)))
                elif ft[0] == "ptr" and ft[1][0] == "struct" and off % 4 == 0:
                    v = mem[off // 4]
                    if 0x08000000 <= v < 0xF0000000:
                        queue.append((v, ft[1], depth + 1))
                elif ft[0] == "array" and ft[1][0] in ("struct", "ptr") and ft[2]:
                    el = ft[1]
                    size = el[2] if el[0] == "struct" else 4
                    if not size:
                        continue
                    for k in range(min(ft[2] // size, 64)):
                        at = off + k * size
                        if el[0] == "struct" and el[4]:
                            queue.append((addr + at, el, depth + 1))
                        elif el[0] == "ptr" and el[1][0] == "struct" and at % 4 == 0 and at + 4 <= len(mem) * 4:
                            v = mem[at // 4]
                            if 0x08000000 <= v < 0xF0000000:
                                queue.append((v, el[1], depth + 1))
    say("%d memory reads, %d objects" % (reads, len(seen)))
    return objects


KNOWN = set()
for _l in open(os.path.join(ROOT, "port", "tools", "lockstep_known.txt")):
    if _l.strip() and not _l.startswith("#"):
        KNOWN.add(_l.split()[0])


def compared(name, answer):
    """What the checker made of the call: the copy's own notes (lockstep_child).
    A difference that comes only from functions of lockstep_known.txt (they
    differ by themselves for a known reason) is told apart."""
    m = re.search(r"pid (\d+)", answer)
    if not m:
        return ""
    path = os.path.join(ROOT, "build", "lockstep", "notes.%s.sum" % m.group(1))
    for _ in range(20):
        if os.path.exists(path):
            break
        time.sleep(0.05)
    try:
        lines = open(path).read().splitlines()
    except OSError:
        return "[no notes]"
    own, me = [], None
    for l in lines:
        q = l.split()
        if len(q) >= 13 and q[0] == "F":
            if int(q[9]):
                own.append(q[1])
            if q[1] == name:
                me = q
    if me is None:
        return "[not compared: not in the table]"
    checked, differ = int(me[5]), int(me[7])
    if differ:
        new = [x for x in own if x not in KNOWN]
        if not new:
            return "[same but known: %s]" % ",".join(sorted(set(own)))
        return "[DIFFER %d of %d: %s]" % (differ, checked, ",".join(sorted(set(new))))
    if checked:
        return "[same]"
    return "[not compared: %s]" % " ".join(me[12:])


LIVE = re.compile(r"^(inUse|isInUse|used|active|isActive|alive|valid|enabled|exists)$")


SCRATCH = 16384
# A card reader (void *pack) is a Bitpack over the card's bytes: made by
# bitpack_init with the schema its caller (LegacyCardData::Unpack) uses.
PACKS = {"CardSaveData_Parser__FP14LegacyCardDataPvUc": ("g_cardFieldsV1", 0x40),
         "UnpackV1__14LegacyCardDataFPvUc": ("g_cardFieldsV0", 0x37)}
WORK_OF = {"ItemObject": 0xEC, "DrawEffect": 0xCC}  # where the work union starts (include/game/types)


def make_ctor(funcs, cls, k, rnd):
    """A constructor of the class that takes only numbers: (its name after
    __ct__, the words of its arguments), or None."""
    name = cls[3] or ""
    if not name or not cls[2] or cls[2] > SCRATCH // 2:
        return None
    prefixes = ("__ct__%d%sF" % (len(name), name), "mkgp2pc_ct____ct__%d%sF" % (len(name), name),
                "mkgp2pc_ct2____ct__%d%sF" % (len(name), name), "_ZN%d%sC2E" % (len(name), name),
                "_ZN%d%sC1E" % (len(name), name))  # the last two: inline ones, under the C++ name
    for fn in sorted(funcs, key=len):  # the port's complete-object constructor has the second name
        if not fn.startswith(prefixes):
            continue
        f = funcs[fn]
        words, spare = [], []
        for t, pname in zip(f["params"][1:], f["names"][1:]):
            vals = scalars(t, pname)
            if vals is None:
                if t[0] == "ptr" and (is_vec(t[1]) or is_mtx(t[1])):  # a matrix or a vector it keeps or reads
                    spare.append(fill_for(t[1], rnd) or [0] * 16)
                    words.append(("spare", len(spare) - 1))
                    continue
                break
            words += words_of(t, vals[(k + rnd.randrange(len(vals))) % len(vals)] if k else vals[0])
        else:
            # clang defines the base-object constructor (ct2) and makes the complete one (ct) its
            # alias, when it is emitted at all
            names = [fn.replace("mkgp2pc_ct2_", "mkgp2pc_ct_"), fn] if "mkgp2pc_ct2_" in fn else [fn]
            names.append(f["ir"])  # an inline one keeps the C++ name
            return names, words, spare
    return None


def callback_like(f):
    """A function with the shape of an item's tick or an effect's update."""
    p = f["params"]
    return (f["ret"][0] == "void" and len(p) == 1 and p[0][0] == "ptr" and p[0][1][0] == "struct"
            and p[0][1][3] in ("ItemObject", "DrawEffect"))


def item_ticks(g, gvars):
    """The item kinds by their tick function (g_itemClassTable, read from
    the running game): {tick address: kind}."""
    for sym, ty in gvars:
        if sym == "g_itemClassTable" and ty[0] == "array" and ty[1][0] == "struct":
            row = ty[1][2]
            tick = next((off for n, off, _ in ty[1][4] if n == "tick"), None)
            ok, out, _ = g.send("sym g_itemClassTable")
            if tick is None or not ok or not row:
                return {}
            base = int(out[0].split()[-1], 16)
            words = []
            for (ok, out, _) in g.batch(["u32 0x%x 1024" % (base + k) for k in range(0, ty[2], 4096)]):
                words += [int(x, 16) for line in out for x in line.split(":", 1)[1].split()] if ok else []
            kinds = {}
            for kind in range(ty[2] // row):
                at = (kind * row + tick) // 4
                if at < len(words) and words[at]:
                    kinds.setdefault(words[at], kind)
            return kinds
    return {}


def make_runner(cls, name, family, tick_kind, host_names):
    """When no item or effect in the race runs the function, one made the
    game's way in the same copy: an item of the kind whose tick leads to it
    (ItemObject_SpawnWithAlias, owned by the first kart, ticked for a while),
    an effect with the function, or the update that leads to it, as its
    callback (DrawEffect_SpawnDirect, following the first kart). Returns
    (steps before the call, the object's word, a note) or None."""
    if cls == "ItemObject":
        # the kind whose tick is nearest: the function itself, then its callers, then theirs
        for host, kind in sorted(tick_kind.items(), key=lambda x: (family.get(host_names.get(x[0]), 9), x[1])):
            tick = host_names.get(host)
            if tick in family:
                steps = ["RaceSlot_GetDriverPtr__Fi i 0", "ItemObject_SpawnWithAlias__Fii i 0x%x 0" % kind,
                         "ItemObject_SetOwner__FP10ItemObjectiP10KartDriver v $2 0 $1",
                         "RaceSlot_GetDriverPtr__Fi i 1", "w32 $2+0x%x $4" % (0xEC + 0x9C)]  # common.target: the next kart
                if tick != name:
                    steps += ["rep 30", "%s v $2" % tick, "end"]
                    return steps, "$2", "item 0x%x made, %s" % (kind, tick), []
                return steps + ["rep 60"], "$2", "item 0x%x made, ticked 60 times" % kind, ["end"]
        return None
    known = set(host_names.values())
    updates = sorted((x for x in family if x.endswith("__FP10DrawEffect") and x in known), key=lambda x: (family[x], x))
    if name in updates:
        updates = [name]
    if not updates:
        return None
    steps = ["DrawEffect_SpawnDirect__FPFP10DrawEffect_v i %s" % updates[0], "RaceSlot_GetDriverPtr__Fi i 0",
             "w32 $1+0x%x $2" % (0xCC + 0x50), "w32 $1+0xcc $2"]  # work.driver, work.target
    if updates[0] != name:
        steps += ["rep 10", "%s v $1" % updates[0], "end"]
        return steps, "$1", "effect made, %s" % updates[0], []
    return steps + ["rep 30"], "$1", "effect made, updated 30 times", ["end"]


class Game:
    def __init__(self, args, port):
        self.args, self.port = args, port
        work = os.path.join(args.work, "game")
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        table = os.path.join(ROOT, "build", "lockstep", "table")
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
                   MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy", MKGP2PC_FAST="1", MKGP2PC_LOCKSTEP=table)
        cmd = [args.exe or os.path.join(BUILD, "mkgp2-nogfx")]
        if args.gdb:  # to see where a call crashes: with --nofork the game stops there and gdb prints the stack
            cmd = ["gdb", "-q", "-batch", "-ex", "handle SIGPIPE nostop noprint", "-ex", "run", "-ex", "bt 30",
                   "-ex", "info registers", "--args"] + cmd
        self.p = subprocess.Popen(cmd, cwd=work, env=env,
                                  stdout=open(os.path.join(work, "log.txt"), "w"), stderr=subprocess.STDOUT,
                                  start_new_session=True)
        self.c = None
        for _ in range(600):
            try:
                self.c = Control(port=port, timeout=120.0)
                break
            except Exception:
                if self.p.poll() is not None:
                    break
                time.sleep(0.5)
        if self.c is None:
            raise SystemExit("the control port did not answer")

    def send(self, cmd):
        return self.c.send(cmd)

    def batch(self, cmds):
        """Several commands at once; the game answers them in order. The
        answers waiting for us must stay under the port's 64 KiB."""
        out, k = [], 0
        while k < len(cmds):
            part, size = [], 0
            while k < len(cmds) and len(part) < 200:
                q = cmds[k].split()
                cost = 120 + (90 * ((int(q[2]) + 7) // 8) if q[0] == "u32" and len(q) > 2 else 0)
                if part and size + cost > 40000:
                    break
                part.append(cmds[k])
                size += cost
                k += 1
            self.c.sock.sendall("".join(x + "\n" for x in part).encode())
            out += [self.c._answer() for _ in part]
        return out

    def status(self):
        return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(self.send("status")[1])))

    def to_race(self):
        self.send("wait 600")
        self.send("coin")
        self.send("coin")
        self.send("wait 300")
        start = time.time()
        while self.status().get("flow") != "4":
            if time.time() - start > 300:
                raise SystemExit("the race did not start")
            self.send("press item 4")
            self.send("wait 40")
        self.send("wait 200")
        self.send("autodrive on plain")
        self.send("wait 900")

    def quit(self):
        try:
            self.send("quit")
        except Exception:
            pass
        time.sleep(2)
        try:
            os.killpg(self.p.pid, 9)
        except Exception:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--list", help="never_called.py --out file")
    ap.add_argument("--names", help="a file of function names, one a line (port/lockstep/calls_low.txt): call these")
    ap.add_argument("--exe", help="the lockstep build's mkgp2-nogfx (default: build/pc-census-lockstep)")
    ap.add_argument("--groups", default="branch", help="groups of the list to call (comma separated, prefix match)")
    ap.add_argument("--only", help="names matching this regular expression")
    ap.add_argument("--skip", help="names matching this are left out")
    ap.add_argument("--range", help="LO-HI: main.dol addresses (hex) of the functions to call, e.g. 0-801D0000")
    ap.add_argument("--calls", type=int, default=4, help="calls of each function, with other arguments")
    ap.add_argument("--state", default="race", choices=["race", "attract"])
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "direct_call"))
    ap.add_argument("--control", type=int, default=39700)
    ap.add_argument("--budget", type=int, default=40000, help="memory reads to look for objects")
    ap.add_argument("--gdb", action="store_true", help="run the game under gdb (with --nofork, a crash prints the stack)")
    ap.add_argument("--nofork", action="store_true", help="call in the game itself, not in a copy")
    ap.add_argument("--dry", action="store_true", help="only say what would be called")
    args = ap.parse_args()
    groups = args.groups.split(",")
    targets = []
    if not args.list and not args.names:
        ap.error("--list or --names")
    for l in (open(args.names) if args.names else []):
        if l.strip() and not l.startswith("#"):
            n = l.split()[0]
            if (not args.only or re.search(args.only, n)) and not (args.skip and re.search(args.skip, n)):
                targets.append(("", n, "listed"))
    for l in (open(args.list) if args.list else []):
        p = l.rstrip("\n").split("\t")
        if len(p) >= 3 and any(p[2].startswith(g) for g in groups) and args.list:
            if args.only and not re.search(args.only, p[1]):
                continue
            if args.skip and re.search(args.skip, p[1]):
                continue
            targets.append((p[0], p[1], p[2]))
    if args.range:
        lo, hi = (int(x, 16) for x in args.range.split("-"))
        addr = {}
        for l in open(os.path.join(ROOT, "build", "lockstep", "table")):
            q = l.split()
            if q and q[0] == "F" and len(q) >= 6:
                addr[q[5]] = int(q[1], 16)
        targets = [t for t in targets if lo <= addr.get(t[1], -1) < hi]
    checked = set()
    for l in open(os.path.join(ROOT, "build", "lockstep", "table")):
        q = l.split()
        if q and q[0] == "F" and len(q) >= 6 and q[3] == "1":
            checked.add(q[5])
    skipped = [t for t in targets if t[1] not in checked]
    targets = [t for t in targets if t[1] in checked]
    if skipped:
        say("%d left out: the checker does not compare them (the port has its own body)" % len(skipped))
    say("%d functions in the groups %s" % (len(targets), args.groups))
    funcs, gvars, derived, callers = scan(os.path.join(BUILD, "src__game__*.ll"))
    say("%d functions with types, %d global variables" % (len(funcs), len(gvars)))

    def kinds(ident):  # a class and every class made from it
        out, todo = {ident}, [ident]
        while todo:
            for d in derived.get(todo.pop(), ()):
                if d not in out:
                    out.add(d)
                    todo.append(d)
        return out

    plan, left = [], {}
    for unit, name, group in targets:
        f = funcs.get(name)
        if f is None:
            left[name] = "no types (not in the port's game units)"
            continue
        if f["sret"] or f["byval"] or f["variadic"]:
            left[name] = "returns or takes a structure by value" if not f["variadic"] else "variadic"
            continue
        if f["ret"][0] in ("struct", "other", "array", "fnptr"):
            left[name] = "returns %s" % f["ret"][0]
            continue
        plan.append((name, group, f))
    say("%d to call, %d left out by type" % (len(plan), len(left)))
    if args.dry:
        for name, group, f in plan:
            print(name, [(t[0], n) for t, n in zip(f["params"], f["names"])])
        return

    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    g = Game(args, args.control)
    try:
        if args.state == "race":
            g.to_race()
        else:
            g.send("wait 1200")
        scratch = int(g.send("scratch")[1][0].split()[0], 16)
        objects = find_objects(g, gvars, set(c for _, _, f in plan for t in f["params"] if t[0] == "ptr" and t[1][0] == "struct"
                                             for c in [t[1][1]]), derived, args.budget)
        say("objects of %d classes found" % len(objects))
        with open(os.path.join(args.work, "objects.txt"), "w") as o:
            for cls in sorted((c for c in objects if isinstance(c, str))):
                o.write("%s %d %s\n" % (cls, len(objects[cls]), " ".join(e[0] for e in objects[cls][:8])))
        tick_kind = item_ticks(g, gvars)
        rnd = random.Random(1)
        results = {}
        host_names, symbols = {}, {}
        for l in open(os.path.join(ROOT, "build", "lockstep", "table")):
            q = l.split()
            if q and q[0] == "F" and len(q) >= 6:
                host_names[int(q[2], 16)] = q[5]
        for name, group, f in plan:
            family = {name: 0}  # the function and who calls it, by distance
            for depth in (1, 2):
                for x in [x for x, dd in family.items() if dd == depth - 1]:
                    for c in callers.get(x, ()):
                        family.setdefault(c, depth)
            outcome = []
            for k in range(args.calls):
                words, setup, at, missing, note = [], [], scratch, None, ""
                pre, post, chosen = [], [], {}  # steps before and after the call; the objects given so far
                for t, pname in zip(f["params"], f["names"]):
                    vals = scalars(t, pname)
                    if vals is not None:
                        words += words_of(t, vals[(k + rnd.randrange(len(vals))) % len(vals)] if k else vals[0])
                        continue
                    if t[0] == "ptr":
                        to = t[1]
                        owner = next((c for c in WORK_OF if c in chosen), None)
                        if to[0] == "struct" and owner and re.search(r"Work(Common)?$", to[3] or ""):
                            # an item's or an effect's work area: the one of the object given before it
                            base = chosen[owner]
                            words.append(base + "+0x%x" % WORK_OF[owner] if isinstance(base, str) else base + WORK_OF[owner])
                            continue
                        if to[0] == "struct" and not is_vec(to) and not is_mtx(to):
                            have = [o for cls in kinds(to[1]) for o in objects.get(cls, ())]
                            if not have and not (to[1] or "").startswith("_ZTS") and to[3]:
                                have = list(objects.get(("name", to[3]), ()))
                            have = [o for o in have if o[2]] or have  # objects in use first
                            # an object whose callback is this function or one that calls it (its tick
                            # and the tick's helpers): an item of the right kind, an effect of the right sort
                            dist = lambda o: min([family.get(host_names.get(v), 9) for v in o[3]] or [9])
                            mine = [o for o in have if dist(o) < 9]
                            if mine and callback_like(f):  # an update or a tick runs on its own kind only
                                mine = [o for o in mine if dist(o) == 0]
                            if mine:
                                have = mine
                            elif any(o[3] for o in have) and not pre and to[3] in ("ItemObject", "DrawEffect"):
                                made = make_runner(to[3], name, family, tick_kind, host_names)
                                if made:
                                    pre, ref, why, post = made
                                    words.append(ref)
                                    chosen[to[3]] = ref
                                    note += " (%s)" % why
                                    continue
                                note = " (no %s runs it: any)" % (to[3] or to[1])
                            elif any(o[3] for o in have):
                                note = " (no %s runs it: any)" % (to[3] or to[1])
                            if not have and not pre:
                                # none in the race: made by its constructor at the end of the scratch area
                                ctor = make_ctor(funcs, to, k, rnd)
                                if ctor:
                                    for cand in ctor[0]:
                                        if cand not in symbols:
                                            symbols[cand] = g.send("sym %s" % cand)[0]
                                    found = [c for c in ctor[0] if symbols[c]]
                                    ctor = (found[0], ctor[1], ctor[2]) if found else None
                                if ctor:
                                    place = scratch + SCRATCH - (to[2] + 31 & ~31)
                                    spare_at, cw = place, []
                                    for w in ctor[1]:
                                        if isinstance(w, tuple):  # its matrix or vector, below the object
                                            fill = ctor[2][w[1]]
                                            spare_at -= 4 * len(fill) + 31 & ~31
                                            setup.append((spare_at, fill))
                                            cw.append(spare_at)
                                        else:
                                            cw.append(w)
                                    pre = ["%s i 0x%x %s" % (ctor[0], place, " ".join("0x%x" % w for w in cw))]
                                    words.append(place)
                                    chosen[to[3]] = place
                                    note += " (made by %s)" % ctor[0]
                                    continue
                            if not have and not pre and to[2] and to[2] <= SCRATCH // 4 and at + to[2] + 64 < scratch + SCRATCH // 2:
                                # neither in the race nor made by a constructor: a zeroed one (a plain
                                # record, or a class whose function reads no table of its own)
                                setup.append((at, [0] * ((to[2] + 3) // 4)))
                                words.append(at)
                                chosen[to[3]] = at
                                at += to[2] + 63 & ~31
                                note += " (zeroed %s)" % (to[3] or to[1])
                                continue
                            if not have:
                                missing = "no %s object" % (to[3] or to[1]) + (" [%s]" % to[1] if args.dry or os.environ.get("DC_DEBUG") else "")
                                break
                            pick = have[k % len(have)][1]
                            chosen.setdefault(to[3], pick)
                            words.append(pick)
                            continue
                        if to[0] == "void" and pname == "pack" and name in PACKS:
                            # the card's bytes (zero the first time, then random), the reader after them
                            raw = [0] * 24 if not k else [rnd.getrandbits(32) for _ in range(24)]
                            setup.append((at, raw))
                            pack = at + 128
                            setup.append((pack, [0] * 32))
                            pre.append("bitpack_init i 0x%x %s 0x%x 0x%x 0" % (pack, PACKS[name][0], PACKS[name][1], at))
                            words.append(pack)
                            at += 128 + 160
                            note += " (a %s reader)" % PACKS[name][0]
                            continue
                        fill = fill_for(to, rnd) if to[0] != "void" else [0] * 128  # a buffer: a card record, a file
                        if fill is None:
                            fill = [0] * 16
                        setup.append((at, fill + [0] * 8))
                        words.append(at)
                        at += 4 * (len(fill) + 8) + 32 & ~31
                        continue
                    missing = "a %s parameter" % t[0]
                    break
                if missing:
                    outcome.append(missing)
                    break
                g.send("scratch")
                for base, ws in setup:
                    for i, w in enumerate(ws):
                        if w:
                            g.send("w32 0x%x 0x%x" % (base + 4 * i, w))
                kind = {"void": "v", "float": "f", "double": "d"}.get(f["ret"][0], "i")
                line = "call %s%s%s %s %s" % ("" if args.nofork else "fork ", "".join(x + " ; " for x in pre), name, kind,
                                              " ".join(w if isinstance(w, str) else "0x%x" % w for w in words)) + \
                    "".join(" ; " + x for x in post)
                with open(os.path.join(args.work, "calls.txt"), "a") as o:
                    o.write("".join("w32 0x%x 0x%x\n" % (b + 4 * i, w) for b, ws in setup for i, w in enumerate(ws) if w))
                    o.write(line + "\n")
                try:
                    ok, out, why = g.send(line)
                except Exception as e:  # without fork a crash ends the game
                    raise SystemExit("%s: %s (see %s)" % (name, e, os.path.join(args.work, "game", "log.txt")))
                outcome.append((("ok " + out[0] + " " + compared(name, out[0])) if ok else why) + note)
                if g.p.poll() is not None:
                    raise SystemExit("the game ended at %s" % name)
            results[name] = outcome
            say(name, "|", "; ".join(str(o) for o in outcome))
        with open(os.path.join(args.work, "results.txt"), "w") as o:
            for name, outcome in results.items():
                o.write("%s\t%s\n" % (name, " | ".join(str(x) for x in outcome)))
            for name, why in left.items():
                o.write("%s\tleft out: %s\n" % (name, why))
        done = sum(1 for v in results.values() if any(str(x).startswith("ok") for x in v))
        same = sum(1 for v in results.values() if any("[same]" in str(x) for x in v))
        differ = [n for n, v in results.items() if any("[DIFFER" in str(x) for x in v)]
        say("%d compared the same in some call; differ: %s" % (same, " ".join(differ) or "none"))
        crashed = sum(1 for v in results.values() if any("crashed" in str(x) for x in v))
        say("%d called, %d with a crash in some call, %d without an object, %d left out by type" % (
            done, crashed, sum(1 for v in results.values() if v and str(v[0]).startswith("no ")), len(left)))
        return 1 if differ else 0
    finally:
        g.quit()


if __name__ == "__main__":
    sys.exit(main())
