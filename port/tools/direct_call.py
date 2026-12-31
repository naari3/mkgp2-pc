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

ATTR = re.compile(r'(\w+): ("(?:[^"\\]|\\.)*"|!\d+|[-\w|.]+)')


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Unit:
    """One .ll: its metadata and its function definitions."""

    def __init__(self, path):
        self.md, self.defs, self.globals = {}, [], {}
        names = {}
        syms = path[:-3] + ".o.cxxsyms"
        if os.path.exists(syms):
            for l in open(syms):
                p = l.split()
                if len(p) >= 2:
                    names[p[0]] = p[1]
        self.names = names
        for line in open(path, encoding="utf-8", errors="replace"):
            if line.startswith("!"):
                m = re.match(r"!(\d+) = (?:distinct )?(.*)$", line)
                if m:
                    self.md[int(m.group(1))] = m.group(2)
            elif line.startswith("define "):
                m = re.match(r'define (.*?)@("[^"]+"|[\w.$]+)\((.*)\)[^(]*!dbg !(\d+)', line)
                if m:
                    self.defs.append((m.group(2).strip('"'), m.group(1), m.group(3), int(m.group(4))))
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
            return ("struct", ident, size, name, fields, bases, self)
        if t.startswith("!DISubroutineType"):
            return ("fnptr",)
        return ("other",)


def scan(units_glob):
    """Every game function with its parameters; the global variables by type."""
    funcs, gvars, derived = {}, [], {}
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
            funcs[mw] = dict(unit=unit, ret=ret, params=params, names=[argnames.get(k + 1, "") for k in range(len(params))],
                             sret="sret" in irargs, byval="byval" in irargs or re.search(r"%[\w.]+\.1\b", irargs) is not None,
                             variadic="..." in irargs)
            for t in params:
                if t[0] == "struct":
                    for b in t[5]:
                        derived.setdefault(b, set()).add(t[1])
    return funcs, gvars, derived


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
        t[0] == "array" and t[2] in (48, 64))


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
        if t[2] == 64:
            m += [0.0, 0.0, 0.0, 1.0]
        return [f(x) for x in m]
    if t[0] == "int" and t[1] == 8:
        return [0x00434241]  # "ABC"
    if t[0] in ("float", "double", "int", "enum", "bool"):
        return [0]
    return None


class Game:
    def __init__(self, args, port):
        self.args, self.port = args, port
        work = os.path.join(args.work, "game")
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        table = os.path.join(ROOT, "build", "lockstep", "table")
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
                   MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy", MKGP2PC_FAST="1", MKGP2PC_LOCKSTEP=table)
        self.p = subprocess.Popen([os.path.join(BUILD, "mkgp2-nogfx")], cwd=work, env=env,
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
        self.send("autodrive on")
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
    ap.add_argument("--list", required=True, help="never_called.py --out file")
    ap.add_argument("--groups", default="branch", help="groups of the list to call (comma separated, prefix match)")
    ap.add_argument("--only", help="names matching this regular expression")
    ap.add_argument("--skip", help="names matching this are left out")
    ap.add_argument("--range", help="LO-HI: main.dol addresses (hex) of the functions to call, e.g. 0-801D0000")
    ap.add_argument("--calls", type=int, default=4, help="calls of each function, with other arguments")
    ap.add_argument("--state", default="race", choices=["race", "attract"])
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "direct_call"))
    ap.add_argument("--control", type=int, default=39700)
    ap.add_argument("--dry", action="store_true", help="only say what would be called")
    args = ap.parse_args()
    groups = args.groups.split(",")
    targets = []
    for l in open(args.list):
        p = l.rstrip("\n").split("\t")
        if len(p) >= 3 and any(p[2].startswith(g) for g in groups):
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
    say("%d functions in the groups %s" % (len(targets), args.groups))
    funcs, gvars, derived = scan(os.path.join(BUILD, "src__game__*.ll"))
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
        # the objects the game holds now: global pointers and global objects, by class
        objects = {}
        for sym, ty in gvars:
            if ty[0] == "ptr" and ty[1][0] == "struct":
                ok, out, _ = g.send("u32 %s" % sym)
                if ok and out:
                    v = int(out[0].split()[-1], 16)
                    if v:
                        objects.setdefault(ty[1][1], []).append((sym, v))
            elif ty[0] == "struct":
                ok, out, _ = g.send("sym %s" % sym)
                if ok and out:
                    objects.setdefault(ty[1], []).append((sym, int(out[0].split()[-1], 16)))
        say("objects of %d classes in global variables" % len(objects))
        rnd = random.Random(1)
        results = {}
        for name, group, f in plan:
            outcome = []
            for k in range(args.calls):
                words, setup, at, missing = [], [], scratch, None
                for t, pname in zip(f["params"], f["names"]):
                    vals = scalars(t, pname)
                    if vals is not None:
                        words += words_of(t, vals[(k + rnd.randrange(len(vals))) % len(vals)] if k else vals[0])
                        continue
                    if t[0] == "ptr":
                        to = t[1]
                        if to[0] == "struct" and not is_vec(to) and not is_mtx(to):
                            have = [o for cls in kinds(to[1]) for o in objects.get(cls, ())]
                            if not have:
                                missing = "no %s object" % (to[3] or to[1])
                                break
                            words.append(have[k % len(have)][1])
                            continue
                        fill = fill_for(to, rnd) if to[0] != "void" else [0] * 16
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
                ok, out, why = g.send("call fork %s %s %s" % (name, kind, " ".join("0x%x" % w for w in words)))
                outcome.append(("ok " + out[0]) if ok else why)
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
        crashed = sum(1 for v in results.values() if any("crashed" in str(x) for x in v))
        say("%d called, %d with a crash in some call, %d without an object, %d left out by type" % (
            done, crashed, sum(1 for v in results.values() if v and str(v[0]).startswith("no ")), len(left)))
    finally:
        g.quit()


if __name__ == "__main__":
    main()
