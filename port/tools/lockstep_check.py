#!/usr/bin/env python3
"""The table for the lockstep build, and its result (docs/port/float_math.md).

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --lockstep
    python3 port/tools/lockstep_check.py table --iso THE.iso [--each 20] [--only REGEX]
    MKGP2PC_LOCKSTEP=build/lockstep/table python3 port/tools/sync_smoke.py --iso THE.iso \\
        --exe build/pc-census-lockstep/mkgp2-nogfx solo
    python3 port/tools/lockstep_check.py report

`table` finds each game function and each static object both in the port's
executable and in main.dol (config/GNLJ82/symbols.txt) by name, and the
types of the arguments in the LLVM IR of the build. port/lockstep/lockstep.c
reads it. `report` lists the functions that gave other results than the
console's code, those whose own code is at fault first (no function they
called differed).
"""
import argparse
import bisect
import collections
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "port", "tools"))
import gekko_math_check  # noqa: E402
from mwcc_data_layout import plain_name  # noqa: E402

BUILD = os.path.join(ROOT, "build", "pc-census-lockstep")
WORK = os.path.join(ROOT, "build", "lockstep")

# functions of the libraries that only calculate: the console's code for them
# can run under the interpreter
PURE = re.compile(r"(PS|C_)(MTX|VEC|QUAT)|(__ieee754_|__kernel_)?(sin|cos|tan|asin|acos|atan2?|fmod|pow|exp|log|floor|ceil|"
                  r"ldexp|frexp|modf|copysign|sqrt|rem_pio2)f?$|mem(cpy|set|move|cmp)$|str(len|cmp|cpy|ncpy|ncmp|chr|cat)$|"
                  r"abs$|__fill_mem$|__cvt_|__div2|__mod2|__sh[lr]2|_(save|rest)[gf]pr|s?rand$|__construct_array$|__ptmf_(test|cmp)$|wcs(len|cpy|cmp)$|__dynamic_cast$|__copy$|__destroy_arr$|GXProject$")

# objects of main.dol that live under another name in the port's own code
ALIAS = {
    "g_lcgState": "mkgp2pc_rand_next",  # MSL's rand() state, port/compat/msl_rand.c
    # symbols.txt still has the name from before the source's
    "g_transparentDrawActive": "g_sceneLightsActive", "g_transparentDrawSlots": "g_sceneLightSlots",
    "g_transparentDrawHead": "g_sceneLightsHead", "g_sceneDrawListNextId": "g_sceneLightsNextId",
}
# declared int, but without a return statement (main.dol has none either) and
# with callers that ignore it: whatever is in the register
NO_RESULT = {"Update__12clFlowCCDateFv", "Update__12clFlowCCItemFv", "Update__17clFlowCCCharaItemFv",
             "Update__10clFlowCCGPFv", "Update__14clFlowCCBattleFv"}
# classes with members in front of the virtual table's address (their bytes),
# which the port's compiler puts first (vptr_layout_census.py lists them)
BEHIND = {"clAreaData": 4, "clCSPartsInerface": 20, "clKPCharaData": 16, "clModel": 28}


def signatures():
    """host symbol, and (unit, symbol) -> 'result:arguments'"""
    out = {}

    def letter(t):
        if t.startswith(("ptr", "i32")):
            return "i"
        if t.startswith("float"):
            return "f"
        if t.startswith("double"):
            return "d"
        if t.startswith("i64"):
            return "l"
        if t.startswith("i16"):
            return "H" if "signext" in t else "h"
        if t.startswith(("i8", "i1")):
            return "B" if "signext" in t else "b"
        return "?"

    for ll in glob.glob(os.path.join(BUILD, "src__*.ll")):
        # the names link_census.py gave the unit's C++ functions
        syms = ll[:-3] + ".o.cxxsyms"
        new = dict(l.split()[:2] for l in open(syms) if len(l.split()) >= 2) if os.path.exists(syms) else {}
        for line in open(ll, encoding="utf-8", errors="replace"):
            if not line.startswith("define "):
                continue
            m = re.match(r'define (.*?)@("[^"]+"|[\w.$]+)\((.*)$', line)
            if not m:
                continue
            head, name, rest = m.groups()
            depth, args, cur = 1, [], ""
            for ch in rest:
                depth += {"(": 1, ")": -1}.get(ch, 0)
                if depth == 0:
                    break
                if ch == "," and depth == 1:
                    args.append(cur.strip())
                    cur = ""
                else:
                    cur += ch
            if cur.strip():
                args.append(cur.strip())
            ret = re.search(r"((?:signext |zeroext )?)(void|ptr|float|double|i\d+)\s*$", head)
            r = "v" if not ret or ret.group(2) == "void" else letter(ret.group(2) + " " + ret.group(1))
            if "..." in args:
                continue
            # clang passes a struct of a few words as its members, %pos.0, %pos.1
            letters, group = [], None
            for x in args:
                k = re.search(r"%([\w.]+)\.(\d+)$", x)
                if k and k.group(2) != "0" and group == k.group(1):
                    letters[-1] = "V%d" % (int(letters[-1][1:]) + 4)
                elif k and k.group(2) == "0":
                    letters.append("V4")
                else:
                    letters.append(letter(x))
                group = k.group(1) if k else None
            sig = r + ":" + "".join(letters)
            if "?" not in sig:
                name = name.strip('"')
                out[new.get(name, name)] = sig
                out[(os.path.basename(ll)[:-3], new.get(name, name))] = sig  # (static ones of the same name)
    return out


def wide_variables():
    """the game's variables that hold 64-bit integers: name -> the integers' offsets"""
    out = {}
    for ll in glob.glob(os.path.join(BUILD, "src__*.ll")):
        text = open(ll, encoding="utf-8", errors="replace").read()
        if "i64" not in text:
            continue
        types = dict(re.findall(r'^(%(?:"[^"]+"|[\w.$]+)) = type (.*)$', text, re.M))
        done = {}

        def layout(t):
            """size, alignment and the offsets of the 64-bit integers of an IR type"""
            t = t.strip()
            if t in done:
                return done[t]
            m = re.match(r"\[(\d+) x (.*)\]$", t)
            if t in types:
                r = layout(types[t])
            elif m:
                size, align, at = layout(m.group(2))
                r = (size * int(m.group(1)), align, [k * size + x for k in range(int(m.group(1)) if at else 0) for x in at])
            elif t[:1] in "{<":
                packed = t[0] == "<"
                body = t[2:-2] if packed else t[1:-1]
                parts, depth, cur = [], 0, ""
                for ch in body:
                    depth += {"[": 1, "{": 1, "<": 1, "]": -1, "}": -1, ">": -1}.get(ch, 0)
                    if ch == "," and depth == 0:
                        parts.append(cur)
                        cur = ""
                    else:
                        cur += ch
                parts += [cur] if cur.strip() else []
                size, align, at = 0, 1, []
                for x in parts:
                    n, a, sub = layout(x)
                    a = 1 if packed else a
                    size = (size + a - 1) // a * a
                    at += [size + k for k in sub]
                    size, align = size + n, max(align, a)
                r = ((size + align - 1) // align * align, align, at)
            else:
                r = {"i1": (1, 1, []), "i8": (1, 1, []), "i16": (2, 2, []), "i64": (8, 4, [0]), "double": (8, 4, [])}.get(t, (4, 4, []))
            done[t] = r
            return r

        for name, t in re.findall(r'^@("[^"]+"|[\w.$]+) = [^\n]*?\bglobal (\[\d+ x [^\]]+\](?= )|%"[^"]+"|%[\w.$]+|i64)', text, re.M):
            at = layout(t)[2]
            if at:
                name = name.strip('"')
                out[name] = out[plain_name(name)] = at
    return out


def small_arrays():
    """The start values of the port's arrays of 16-bit numbers and of bytes, as
    main.dol has them -> 2 or 1. MWCC copies them to the stack word by word."""
    out = {}
    for ll in glob.glob(os.path.join(BUILD, "src__*.ll")):
        text = open(ll, encoding="utf-8", errors="replace").read()
        for m in re.findall(r"\[i16 -?\d+(?:, i16 -?\d+)+\]", text):
            out[b"".join((int(x) & 0xFFFF).to_bytes(2, "big") for x in re.findall(r"i16 (-?\d+)", m))] = 2
        for m in re.findall(r"^@__const\.\S+ = [^\[\n]*constant (?:\[\d+ x )+i8\]+ (.*), align \d+$", text, re.M):
            if "zeroinitializer" not in m and "undef" not in m:
                out[b"".join(re.sub(rb"\\([0-9A-F]{2})", lambda x: bytes([int(x.group(1), 16)]), c.encode("latin-1", "replace"))
                             for c in re.findall(r'c"([^"]*)"', m))] = 1
        for m in re.findall(r"^@__const\.\S+ = .*constant %struct\.\S+ \{ (i8 -?\d+(?:, i8 -?\d+)+) \}, align 1$", text, re.M):
            out[bytes(int(x) & 0xFF for x in re.findall(r"i8 (-?\d+)", m))] = 1  # (a GXColor)
    return out


def units():
    """(start, end, source file) of every section piece, config/GNLJ82/splits.txt"""
    out, unit = [], None
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "splits.txt"), encoding="utf-8"):
        m = re.match(r"(\S+):\s*$", line)
        if m:
            unit = m.group(1)
        m = re.match(r"\s+\.\w+\s+start:0x(\w+) end:0x(\w+)", line)
        if m and unit:
            out.append((int(m.group(1), 16), int(m.group(2), 16), unit))
    return sorted(out)


def locals_by_file(exe):
    """(source file as the object names it, plain name) -> host addresses of the static symbols"""
    out, file = collections.defaultdict(set), ""
    for line in subprocess.run(["readelf", "-sW", exe], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) < 8 or not p[0].endswith(":"):
            continue
        if p[3] == "FILE":
            file = p[7]
        elif p[4] == "LOCAL" and p[3] in ("OBJECT", "FUNC", "NOTYPE"):
            n = p[7]
            m = re.match(r"_ZL(\d+)(\w+)$", n) or re.match(r"_ZZ.*E(\d+)([A-Za-z_]\w*?)(?:_\d+)?$", n)
            if m and len(m.group(2)) >= int(m.group(1)):
                n = m.group(2)[:int(m.group(1))]
            m = re.match(r"[A-Za-z_]\w*\.([A-Za-z_]\w*)$", n)  # clang's name for a C function's static
            if m and p[3] == "OBJECT":
                n = m.group(1)
            for x in {n, p[7], plain_name(p[7])}:
                out[(file, x)].add(int(p[1], 16))
    return out


# variables main.dol has under such names never change

# 64-bit integers in the game's classes: a piece of a method's name, the offset
WIDE = [("__13ItemEffectBusF", 0x10), ("__13ItemEffectBusF", 0x18), ("__13clFlowEntryBTF", 0x10), ("__14clFlowFigureBTF", 0x18),
        ("__12clFlowFigureF", 0x18), ("__18clRsContinueTaskBTF", 0x48), ("__19clCSSceneNextRaceBTF", 0x30)]


def table(args):
    exe = os.path.join(BUILD, "mkgp2-nogfx")
    os.makedirs(WORK, exist_ok=True)
    for old in glob.glob(os.path.join(WORK, "notes.*")):
        os.remove(old)
    dol = os.path.join(WORK, "main.dol")
    gekko_math_check.read_dol(args.iso, dol)
    sigs = signatures()
    code, data = collections.defaultdict(set), collections.defaultdict(set)
    at, kept = collections.defaultdict(set), collections.defaultdict(set)
    end = 0
    sizes = {}  # host address of an object -> its size
    behind = []  # those of BEHIND and the classes derived from them
    bytes_in_front = dict(BEHIND)
    derived = []
    for path in glob.glob(os.path.join(ROOT, "src", "**", "*.cpp"), recursive=True) + glob.glob(os.path.join(ROOT, "include", "**", "*.h"), recursive=True):
        derived += re.findall(r"^(?:struct|class) (\w+) : (?:public )?(\w+)", open(path, encoding="utf-8", errors="replace").read(), re.M)
    for _ in range(4):
        bytes_in_front.update({c: bytes_in_front[b] for c, b in derived if b in bytes_in_front})
    vtables = []  # the port's virtual tables (host address, size)
    for line in subprocess.run(["nm", "-S", exe], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 4:
            sizes[int(p[0], 16)] = int(p[1], 16)
            if p[3].startswith("_ZTV"):
                vtables.append((int(p[0], 16), int(p[1], 16)))
                name = re.sub(r"^_ZTV(?:N12_GLOBAL__N_1)?\d+(\w+?)E?$", r"\1", p[3])
                if name in bytes_in_front:
                    behind.append(vtables[-1] + (bytes_in_front[name],))
            del p[1]
        if len(p) != 3:
            continue
        a, t, n = int(p[0], 16), p[1], p[2]
        if n == "_end":
            end = a
        if t == "A":  # a place the linker script keeps: only where the port has no object of its own
            kept[n].add(a)
        elif t in "tTwW":
            code[n].add(a)
            at[a].add(n)
        elif t in "dDbBrRvVa":
            data[n].add(a)
            if plain_name(n) != n:
                data[plain_name(n)].add(a)
            m = re.match(r"_ZTV(\d+)(\w+)$", n)
            if m:
                data["__vt__" + m.group(1) + m.group(2)].add(a)
    for n, hs in kept.items():
        for x in {n, plain_name(n)}:
            if x not in data:
                data[x] |= hs
    split, own = units(), locals_by_file(exe)
    starts = [u[0] for u in split]

    def unit_of(addr):
        k = bisect.bisect_right(starts, addr) - 1
        return split[k][2] if k >= 0 and addr < split[k][1] else ""

    compiled = {os.path.basename(o)[5:-2] for o in glob.glob(os.path.join(BUILD, "src__*.o"))}

    def in_port(unit):  # one of the units the port compiles from src/
        return unit.replace("/", "__") in compiled or re.sub(r"\.\w+$", "", unit).replace("/", "__") in compiled

    def of_unit(name, addr):
        """the static object or function of this name in the port's object of the same source file"""
        unit = unit_of(addr)
        flat, base, out = "src__" + unit.replace("/", "__"), os.path.basename(unit), set()
        for (f, n), hs in statics.get(name, ()):
            if f == base or f.startswith(flat):
                out |= hs
        return out

    statics = collections.defaultdict(list)
    for (f, n), hs in own.items():
        statics[n].append(((f, n), hs))
    game, mentioned = set(), set()  # names the game's own objects define, and use
    for o in glob.glob(os.path.join(BUILD, "src__*.o")):
        for line in subprocess.run(["nm", o], capture_output=True, text=True).stdout.splitlines():
            p = line.split()
            mentioned |= {p[-1], plain_name(p[-1])}
            if len(p) == 3 and p[1] in "tTwW":
                game.add(p[2])
    only = re.compile(args.only) if args.only else None
    skip = re.compile(args.skip) if args.skip else None
    fns, objs, foreign, strings, aliases = [], [], [], [], []
    # The wrappers clang's virtual tables hold for a deleting destructor with
    # MWCC's flag (`__mwdt._ZN…D0Ev`, link_census.py), by the MWCC name of the
    # destructor: a virtual call through one runs the console's destructor
    # with the flag the console's code passed.
    renamed = {}
    for path in glob.glob(os.path.join(BUILD, "*.cxxsyms")):
        for line in open(path):
            p = line.split()
            if len(p) >= 2:
                renamed[p[0]] = p[1]
    wrapped = collections.defaultdict(set)
    for n, hs in code.items():
        if n.startswith("__mwdt."):
            m = re.match(r"mkgp2pc_dt[012]__(.+)$", renamed.get(n[7:], ""))
            if m:
                wrapped[m.group(1)] |= hs
            m = re.match(r"__mwdt\._ZN12_GLOBAL__N_1(\d+)(\w+)$", n)
            if m:  # of a class in an unnamed namespace, by the class
                wrapped["unnamed " + m.group(2)[:int(m.group(1))]] |= hs
    # what a second base class's virtual table holds: `this` moved back, then
    # the method (@12@Collide__11clCarObjectF… in main.dol)
    thunks = collections.defaultdict(set)
    for n, hs in code.items():
        m = re.match(r"(__mwdt\.)?_ZThn(\d+)_(N\w+)$", n)
        if m:
            to = re.sub(r"^mkgp2pc_dt[012]__", "", renamed.get("_Z" + m.group(3), ""))
            if m.group(1) or not to.startswith("__dt__"):
                thunks["@%s@%s" % (m.group(2), to)] |= hs
    # classes in an unnamed namespace: (class, method) by their Itanium names
    unnamed = collections.defaultdict(set)
    for n, hs in code.items():
        m = re.match(r"_ZN12_GLOBAL__N_1(\d+)(\w+)$", n)
        if m:
            k = int(m.group(1))
            rest = re.match(r"(?:(\d+)(\w+)|C[12]|(D[12]))E", m.group(2)[k:])
            if rest:
                fn = rest.group(2)[:int(rest.group(1))] if rest.group(1) else "__dt" if rest.group(3) else "__ct"
                unnamed[(m.group(2)[:k], fn)] |= hs
    symbols_text = open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8").read()
    numbered = {}  # (unit, 1234): name, of the functions' statics
    for m in re.finditer(r"^(\w+)\$(\d+) = \.\w+:0x(\w+);", symbols_text, re.M):
        numbered[(unit_of(int(m.group(3), 16)), int(m.group(2)))] = m.group(1)
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = (\.\w+):0x(\w+); // type:(\w+)(?: size:0x(\w+))?", line)
        if not m:
            continue
        name, sect, addr, kind, size = m.group(1), m.group(2), int(m.group(3), 16), m.group(4), int(m.group(5) or "0", 16)
        if name in ("strcmp", "strcpy"):
            strings.append((name.upper(), addr))
        if kind == "function" and name in thunks:
            aliases += [(h, addr) for h in thunks[name]]
        elif kind == "function":
            hosts = code.get(name) or set()
            extra = ""
            # A constructor or destructor: the port's own body, not the bridge
            # with MWCC's calling convention (link_census.py cxx_thunks). The
            # Itanium destructor has no flag; the console's gets -1 (destroy,
            # no delete) or 0 (the base part).
            for prefix, flag in (("mkgp2pc_ct__", ""), ("mkgp2pc_ct2__", ""), ("mkgp2pc_dt1__", "K-1"), ("mkgp2pc_dt2__", "K0")):
                if name.startswith(prefix[8:10] == "ct" and "__ct__" or "__dt__") and len(code.get(prefix + name) or ()) == 1:
                    hosts, extra = code[prefix + name], flag
                    break
            unit = unit_of(addr)
            if len(hosts) != 1:
                mine = of_unit(name, addr)
                m = re.match(r"(\w+?)__Q2\d+@unnamed@\w+@(\d+)(\w+)", name)
                if m and not mine:
                    mine = unnamed.get((m.group(3)[:int(m.group(2))], m.group(1)), ())
                if len(mine) == 1:
                    hosts = mine
                else:
                    if re.match(r"v?s?n?printf$", name):
                        foreign.append((addr, name))  # MSL's formatter does not come through the interpreter whole
                    elif hosts and not in_port(unit):
                        foreign.append((addr, "ambiguous:" + name))
                    # else: inlined or static in several units; the console's code of it runs as part of its caller
                    continue
            h = next(iter(hosts))
            flat = "src__" + unit.replace("/", "__")
            sig = next((sigs[k] for n in sorted(at[h]) for k in ((flat, n), n) if k in sigs), None)
            if not sig and (at[h] & game or "@unnamed@" in name):
                aliases.append((h, addr))  # not compared, but the console's code can call it
            if sig and at[h] & game:
                m = re.match(r"__dt__Q2\d+@unnamed@\w+@(\d+)(\w+)", name)
                if m:
                    aliases += [(other, addr) for other in wrapped.get("unnamed " + m.group(2)[:int(m.group(1))], ())]
                for other in (wrapped.get(name, set()) | (code.get(name, set()) if extra or hosts is not code.get(name) else set())) - {h}:
                    aliases.append((other, addr))  # (and the bridge with MWCC's convention)
                fns.append((addr, h, int(name == "main" or not (only and not only.search(name) or skip and skip.search(name))), sig + extra, name))
            elif not PURE.match(name) and not in_port(unit):
                foreign.append((addr, name))
        elif kind == "object" and size:
            hosts = data.get(ALIAS.get(name, name)) or data.get(re.sub(r"\$\d+$", "", name)) or set()
            named = len(hosts) != 1  # static objects of the same name, or one with another symbol: by the source file
            if named:
                hosts = of_unit(re.sub(r"\$\d+$", "", name), addr)
                if not hosts and name in mentioned and "scope:local" not in line:
                    hosts = kept.get(name, ())  # static in some units, a common variable in this one
            if len(hosts) > 1 and "$" in name and sect in (".rodata", ".sdata2"):
                # constants of the same name in several functions of a file: in the order of the source on both sides
                stem, unit = name.split("$")[0], unit_of(addr)
                same = sorted((int(q, 16), n) for n, q in re.findall(r"^(%s\$\d+) = \%s:0x(\w+);" % (re.escape(stem), sect), symbols_text, re.M)
                              if unit_of(int(q, 16)) == unit)
                if len(same) == len(hosts) and all(sizes.get(h) == size for h in hosts):
                    hosts = {sorted(hosts)[[n for _, n in same].index(name)]}
            host = next(iter(hosts)) if len(hosts) == 1 else 0
            if name in ALIAS:
                pass
            elif not named and name not in mentioned and re.sub(r"\$\d+$", "", name) not in mentioned and not name.startswith("__vt__"):
                host = 0  # (a place the linker script keeps; the source has another name)
            if not host and re.match(r"init\$\d+$", name):
                # MWCC's guard of a function's static, whose number is the one before.
                # The port has one too (its first byte is the flag there as well) unless
                # the start value is a constant for clang: then it reads as 1.
                static = numbered.get((unit_of(addr), int(name[5:]) - 1), "?")
                own_guard = {h for (f, n), hs in own.items() if n.startswith("_ZGVZ") and n.endswith(f"E{len(static)}{static}") for h in hs}
                host = own_guard.pop() if len(own_guard) == 1 else 2
            elif not host and sect in (".bss", ".sbss"):
                host = 1  # its value is the port's to know: a function that reads it is given up
            if host > 1 and sect in (".rodata", ".sdata2") and 0 < sizes.get(host, size) < size:
                # symbols.txt gives some constant objects a size that covers
                # the unnamed tables behind them (g_dashSetsYI and
                # WarpDashMgr.cpp's warpTable): those are read from main.dol
                size = sizes[host]
            objs.append((addr, size, host, name))
    wide = wide_variables()
    dol_bytes = open(dol, "rb").read()
    parts = [[int.from_bytes(dol_bytes[t + 4 * k:t + 4 * k + 4], "big") for t in (0, 0x48, 0x90)] for k in range(18)]
    there = sorted((x[0], x[1]) for x in objs if not x[2])  # what only main.dol has
    small = set()
    for value, kind in small_arrays().items():
        k = dol_bytes.find(value) if len(value) > 2 else -1
        while k >= 0:
            for at, to, n in parts:
                if at <= k < at + n:
                    a = to + k - at
                    q = bisect.bisect_right(there, (a, 1 << 32)) - 1
                    # (a short one only where it is the whole object)
                    if q >= 0 and a + len(value) <= sum(there[q]) and (len(value) > 8 or there[q] == (a, len(value))):
                        small.add((a, len(value), kind))
            k = dol_bytes.find(value, k + 1)
    with open(os.path.join(WORK, "table"), "w") as f:
        f.write("DOL %s\nOUT %s\nEACH %d\nINNER %d\nNOTES %d\nEND %x\n" % (dol, os.path.join(WORK, "notes"), args.each, args.inner, args.notes, end))
        for x in strings:
            f.write("%s %x\n" % x)
        for x in WIDE:
            f.write("W %s %x\n" % x)
        for x in sorted(fns):
            if x[4] in NO_RESULT:
                x = x[:3] + ("v" + x[3][1:], x[4])
            f.write("F %x %x %d %s %s\n" % x)
        for x in sorted(fns):
            if args.trace and re.search(args.trace, x[4]):
                f.write("TRACE %s\n" % x[4])
        for x in sorted(objs):
            f.write("D %x %x %x %s\n" % x)
        for x in sorted(objs):
            for k in wide.get(x[3], ()) if x[2] > 2 else ():
                if k < x[1] and (x[2] + k) % 8 == 0:
                    f.write("L %x\n" % (x[2] + k))
        for x in sorted(foreign):
            f.write("X %x %s\n" % x)
        for x in sorted(set(aliases)):
            f.write("H %x %x\n" % x)
        for x in sorted(small):
            f.write("S %x %x %x\n" % x)
        for b in sorted(set(behind)):
            f.write("B %x %x %x\n" % b)
        for x in sorted(set(vtables)):
            f.write("V %x %x\n" % x)
    print("%d functions, %d objects (%d of them only in main.dol), %d functions out of bounds" % (
        len(fns), len(objs), sum(1 for o in objs if o[2] < 2), len(foreign)))


def report(args):
    slow = collections.Counter()
    rows, copies = {}, glob.glob(os.path.join(WORK, "notes.*.sum"))
    for path in copies:
        for line in open(path, encoding="utf-8", errors="replace"):
            m = re.match(r"F (\S+) calls (\d+) checked (\d+) differ (\d+) own (\d+) stopped (\d+) (.*)", line)
            t = line.split()
            if t[:1] == ["T"]:
                slow[t[1]] += float(t[2])
            if m:
                v = tuple(int(v) for v in m.groups()[1:6])
                old = rows.get(m.group(1), (0,) * 5 + ("-",))
                rows[m.group(1)] = tuple(x + y for x, y in zip(old, v)) + (m.group(7) if old[5] == "-" else old[5],)
    rows = [(k,) + v for k, v in rows.items()]
    if len(copies) != 1:
        print("%d copies" % len(copies))
    seen = [r for r in rows if r[2]]
    print("%d functions called, %d compared in %d calls, %d never (what they call is out of bounds)" % (
        len(rows), len(seen), sum(r[2] for r in rows), sum(1 for r in rows if r[5] and not r[2])))
    known = {}
    for line in open(os.path.join(ROOT, "port", "tools", "lockstep_known.txt"), encoding="utf-8"):
        if line.strip() and line[0] != "#":
            known[line.split()[0]] = line.partition("  # ")[2].strip()
    own = sorted((r for r in rows if r[4]), key=lambda r: -r[4])
    if args.all:
        for r in own:
            if r[0] in known:
                print("  known %6d of %6d  %s: %s" % (r[4], r[2], r[0], known[r[0]]))
    more = len(own)
    own = [r for r in own if r[0] not in known]
    print("%d differ, %d of them by themselves; %d known (lockstep_known.txt), new:" % (sum(1 for r in rows if r[3]), more, more - len(own)))
    for r in own[:args.top]:
        print("  %6d of %6d  %s" % (r[4], r[2], r[0]))
    if args.stopped:
        why = collections.Counter(r[6] for r in rows if r[5] and not r[2])
        for w, n in why.most_common(args.top):
            print("  stopped %4d  %s" % (n, w))
    if args.slow:
        print("  the console's side took %d s in all copies" % sum(slow.values()))
        for w, n in slow.most_common(args.top):
            print("  %6.1f s  %s" % (n, w))
    return 1 if own else 0


def fused(args):
    """Compare the number of fused multiply-adds of each function: main.dol's instructions against the IR's calls."""
    import struct
    dol = open(os.path.join(WORK, "main.dol"), "rb").read()
    head = struct.unpack(">54I", dol[:0xD8])
    def word(a):
        for k in range(18):
            if head[36 + k] and head[18 + k] <= a < head[18 + k] + head[36 + k]:
                return struct.unpack_from(">I", dol, head[k] + a - head[18 + k])[0]
        return 0
    fns = {}
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = \.text:0x(\w+); // type:function size:0x(\w+)", line)
        if m:
            fns[int(m.group(2), 16)] = (m.group(1), int(m.group(3), 16))
    dolside = {}
    for at, (name, size) in fns.items():
        n, roots, bl = 0, 0, collections.Counter()
        for a in range(at, at + size, 4):
            w = word(a)
            op, x = w >> 26, w >> 1 & 31
            if op in (59, 63) and 28 <= x <= 31:
                n += 1
            elif op == 63 and x == 26:
                roots += 1
            elif op == 18 and w & 1:
                t = a + ((w & 0x3FFFFFC) - (0x4000000 if w & 0x2000000 else 0))
                bl[fns.get(t, ("?", 0))[0]] += 1
        dolside[name] = (n - 3 * roots, bl)
    ir, ext = {}, {}
    for ll in glob.glob(os.path.join(BUILD, "src__*.ll")):
        syms = ll[:-3] + ".o.cxxsyms"
        new = dict(l.split()[:2] for l in open(syms) if len(l.split()) >= 2) if os.path.exists(syms) else {}
        fn = None
        for line in open(ll, encoding="utf-8", errors="replace"):
            if line.startswith("define "):
                fn = re.search(r'@("[^"]+"|[\w.$]+)\(', line).group(1).strip('"')
                rec = [0, collections.Counter()]
                (ir if "linkonce_odr" not in line and " internal " not in line else ext)[new.get(fn, fn)] = rec
                ext[(ll, fn)] = rec
                rec.append((ll, new))
            elif fn and line.startswith("}"):
                fn = None
            elif fn:
                if "@mkgp2pc_fmadd" in line and " call " in line:
                    rec[0] += 1
                for c in re.findall(r'call [^@\n]*@("[^"]+"|[\w.$]+)\(', line):
                    rec[1][c.strip('"')] += 1
    memo = {}
    cur = None

    def total(rec, depth=0):
        """fused operations of a function with everything it calls that main.dol has not as a function of its own"""
        ll, new = rec[2]
        n = rec[0]
        for c, k in rec[1].items():
            name = new.get(c, c)
            sub = ext.get((ll, c)) or ir.get(name)
            if sub is None or sub is rec or depth > 12:
                continue
            calls = cur[1].get(name, 0)
            left = max(0, k - calls)
            if left:
                n += left * total(sub, depth + 1)
        return n
    bad = 0
    for name in sorted(ir):
        if name not in dolside:
            continue
        cur = dolside[name]
        t = total(ir[name])
        if t != cur[0]:
            bad += 1
            print("%-70s main.dol %3d  IR %3d" % (name[:70], cur[0], t))
    print("%d of %d functions with another count" % (bad, sum(1 for n in ir if n in dolside)))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=("table", "report", "fused"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--each", type=int, default=20, help="outermost calls to check per function")
    ap.add_argument("--trace", help="regular expression: print the calls of these functions, on both sides, where they differ")
    ap.add_argument("--inner", type=int, default=3000, help="the same for calls from another checked function")
    ap.add_argument("--notes", type=int, default=6, help="differences to print per function")
    ap.add_argument("--only", help="regular expression: hook these functions only")
    ap.add_argument("--skip", default=r"^(Am|Net_|NetChan|Jvs|Pcb|PCB|StrPcb|Backup|TCP|HSD_[^MQF]|GX|OS|DVD)",
                    help="regular expression: not these (default: the cabinet's boards and the graphics library)")
    ap.add_argument("--top", type=int, default=60)
    ap.add_argument("--all", action="store_true", help="report: the known differences too, with their reasons")
    ap.add_argument("--slow", action="store_true", help="also where the time of the play went")
    ap.add_argument("--stopped", action="store_true", help="also why functions could not be compared")
    args = ap.parse_args()
    return {"table": table, "report": report, "fused": fused}[args.what](args)


if __name__ == "__main__":
    sys.exit(main())
