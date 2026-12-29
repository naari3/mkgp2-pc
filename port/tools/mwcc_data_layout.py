#!/usr/bin/env python3
"""Give data objects MWCC's alignment in clang's LLVM IR.

MWCC aligns every array and struct object to at least 4 bytes; clang gives a
`char` array alignment 1. The decompiled code still reads some data through
an anchor ("the string 0xBC bytes after lbl_802E96B8"), which only works
when the objects of a unit sit at the same distances as in the original.
First seen in Scene3D_Init: the name of the archive's public symbol is read
relative to an unrelated object and came out six bytes off.

Scalars keep their natural alignment, as under MWCC. String literals get
the 4 bytes as well (_LITERAL below); other objects the compiler made itself
(private constants) are left alone.
"""
import re

_GLOBAL = re.compile(
    r'^(@(?!\.)[\w.$"]+ = (?!private |internal unnamed_addr )[^\n]*?\b(?:global|constant) '
    r'(?:\[|%struct\.|%class\.|%union\.|\{|<\{)[^\n]*?, align )([12])\b', re.M)


# String literals. MWCC starts each on a 4-byte boundary and fills up with
# zeros; the host puts them back to back. SetTextureW__11TextManagerFPCve copies its
# format as 16-bit words up to a zero word and is handed plain Shift-JIS
# strings: after an even number of bytes the end mark it finds is the
# string's zero byte plus one byte of that padding. Without the padding the
# copy runs into the next literal and off the end of its buffer (the versus
# course name, once upstream had turned the named strings of the generated
# data files into literals).
_LITERAL = re.compile(r'^(@\.str[\w.]* = private unnamed_addr constant \[\d+ x i(?:8|16)\] [^\n]*, align )[12]((?:, !dbg !\d+)?)$', re.M)

_DEF = re.compile(
    r'^(@([\w.$]+) = (?!private |internal |external |extern_weak |linkonce|weak|available_externally )[^\n]*?)\b(?:common )?(global|constant) ([^\n]*?), align (\d+)', re.M)

# The same for an object that is local to its file: `static` in C, or a
# namespace-scope `const` in C++ (internal linkage there, `_ZL<length><name>`
# in the object). Upstream moves data out of the generated autodata files
# into the units that own it, often as such constants, and the code goes on
# reading the neighbours through one anchor (card_pack__FP10PlayerDataPUci takes its field names
# from a pointer table 0x18F0 bytes after PlayerData's first table).
_DEF_LOCAL = re.compile(
    r'^(@([\w.$]+) = internal (?:unnamed_addr )?)(global|constant) ([^\n]*?), align (\d+)', re.M)


def plain_name(sym):
    """The source name of a data symbol: itself, or the last part of a C++
    name (`_ZL12lbl_8039DFD8`, a namespace-scope constant; `_ZN16unit_fn_
    801ECA14L35clEnemyRunInterface_rodata_803BD920E`, the same inside a
    namespace, which is how units joined from several files keep their
    constants apart)."""
    if not sym.startswith("_Z") or sym.startswith(("_ZT", "_ZG")):   # (not vtables, type information, guards)
        return sym
    for m in re.finditer(r"L?(\d+)", sym):
        k = int(m.group(1))
        rest = sym[m.end():]
        if len(rest) in (k, k + 1) and re.fullmatch(r"\w+", rest[:k]) and rest[k:] in ("", "E") and not rest[:1].isdigit():
            return rest[:k]
    return sym

SECTIONS = ("rodata", "data", "sdata", "sdata2")


def original_objects(root):
    """name -> (section, address) for the initialised data of symbols.txt.

    A name symbols.txt has more than once (file-local objects: 63 units call
    their speed-curve table `sSpeedCurves`) is listed once per address under
    `<name>__at_<ADDRESS>`; unit_objects() says which of them a unit's own
    definition is."""
    import os
    seen = {}
    for line in open(os.path.join(root, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\w+) = \.(\w+):0x([0-9A-Fa-f]+);.*type:object", line)
        if m and m.group(2) in SECTIONS:
            seen.setdefault(m.group(1), []).append((m.group(2), int(m.group(3), 16)))
    out = {}
    for name, places in seen.items():
        if len(places) == 1:
            out[name] = places[0]
        else:
            for sec, addr in places:
                out["%s__at_%08X" % (name, addr)] = (sec, addr)
    return out


_UNIT_RANGES = {}


def unit_ranges(root):
    """source path -> [(start, end), ...]: the address ranges splits.txt
    gives the unit."""
    import os
    if root not in _UNIT_RANGES:
        out, cur = {}, None
        for line in open(os.path.join(root, "config", "GNLJ82", "splits.txt"), encoding="utf-8"):
            m = re.match(r"(\S+):\s*$", line)
            if m:
                cur = out.setdefault("src/" + m.group(1), [])
                continue
            m = re.match(r"\s+\S+\s+start:0x([0-9A-Fa-f]+) end:0x([0-9A-Fa-f]+)", line)
            if m and cur is not None:
                cur.append((int(m.group(1), 16), int(m.group(2), 16)))
        _UNIT_RANGES[root] = out
    return _UNIT_RANGES[root]


_UNIT_RENAMES = {}


def unit_renames(root, path):
    """name in the unit's source -> name in symbols.txt, for the data the
    matching build renames after the compile (tools/extab_user_renames.json:
    `"cameraOrigin": "global:clCamera_rodata_802E96B8"`).
    link_census.py renames the symbol in the object file later; the section
    that places the object has to carry the final name."""
    import json
    import os
    if root not in _UNIT_RENAMES:
        with open(os.path.join(root, "tools", "extab_user_renames.json"), encoding="utf-8") as f:
            _UNIT_RENAMES[root] = json.load(f)
    table = _UNIT_RENAMES[root].get(path)
    if not isinstance(table, dict):
        return {}
    return {k: v.replace("global:", "") for k, v in table.items()
            if isinstance(v, str) and re.fullmatch(r"\w+", k) and re.fullmatch(r"(?:global:)?\w+", v)}


def unit_objects(objects, ranges):
    """The table for one unit: the names symbols.txt has more than once
    stand for the object inside the unit's own address ranges."""
    own = {}
    for key, (sec, addr) in objects.items():
        if "__at_" in key and any(a <= addr < b for a, b in ranges):
            own[key.split("__at_")[0]] = key
    return own


BSS = ("bss", "sbss", "sbss2")


def original_bss(root):
    """name -> (section, address, size) for the zero-initialised objects."""
    import os
    out = {}
    for line in open(os.path.join(root, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\w+) = \.(\w+):0x([0-9A-Fa-f]+);.*type:object size:0x([0-9A-Fa-f]+)", line)
        if m and m.group(2) in BSS:
            out[m.group(1)] = (m.group(2), int(m.group(3), 16), int(m.group(4), 16))
    return out


def bss_script(bss, host_sizes, notes, noload=True):
    """Zero-initialised objects: one block per original section, and every
    object's name assigned to its original offset in it (an assignment in
    the script replaces the definitions in the object files). The code
    clears and indexes across object boundaries there (ItemObjectManager_Init__Fv
    clears 0x1EC00 bytes of an object symbols.txt gives 0x1E4CB), so the
    neighbours have to be the original ones. An object whose host definition
    is larger than the room up to the next one keeps its own definition.
    host_sizes: name -> largest size any object file gives it."""
    out = ["SECTIONS", "{"]
    assign = []
    for sec in BSS:
        objs = sorted((a, n, z) for n, (s, a, z) in bss.items() if s == sec)
        if not objs:
            continue
        base = objs[0][0] & ~0x1F
        end = max(a + z for a, n, z in objs)
        # (GNU ld gives every NOLOAD section of a PE image the same address;
        # there the blocks are ordinary zero-filled data)
        out.append("  .mw_%s%s : ALIGN(0x1000) { __mw_%s_start = .; . = . + 0x%X; }"
                   % (sec, " (NOLOAD)" if noload else "", sec, end - base + 32))
        for i, (a, n, z) in enumerate(objs):
            room = (objs[i + 1][0] if i + 1 < len(objs) else end) - a
            if host_sizes.get(n, 0) > max(room, z):
                notes.append("%s: 0x%X bytes here, 0x%X in the original" % (n, host_sizes[n], room))
                continue
            assign.append("%s = __mw_%s_start + 0x%X;" % (n, sec, a - base))
    out += ["}", "INSERT AFTER .bss;"] + assign + [""]
    return "\n".join(out)


def rewrite(text, objects=None, ranges=(), renames=None):
    """objects (from original_objects): every object of that table the unit
    defines goes into an input section of its own, `mw.<section>.<name>`, so
    that the link can put it at its original distance from the others (see
    linker_script). Read-only objects become writable on the way, which lets
    one output section hold them all."""
    text, n = _GLOBAL.subn(lambda m: m.group(1) + "4", text)
    text = _LITERAL.sub(lambda m: m.group(1) + "4" + m.group(2), text)
    if objects:
        own = unit_objects(objects, ranges) if ranges else {}
        renames = renames or {}

        def place(m):
            name = plain_name(m.group(2))
            name = renames.get(name, name)
            key = own.get(name, name)
            o = objects.get(key)
            if o is None or "section " in m.group(0) or "comdat" in m.group(0) or "thread_local" in m.group(0):
                return m.group(0)
            return '%sglobal %s, section "mw.%s.%s", align %s' % (m.group(1), m.group(4), o[0], key, m.group(5))
        text = _DEF.sub(place, text)

        def place_local(m):
            name = plain_name(m.group(2))
            name = renames.get(name, name)
            key = own.get(name, name)
            o = objects.get(key)
            if o is None or "section " in m.group(0) or "comdat" in m.group(0) or "thread_local" in m.group(0):
                return m.group(0)
            return '%sglobal %s, section "mw.%s.%s", align %s' % (m.group(1), m.group(4), o[0], key, m.group(5))
        text = _DEF_LOCAL.sub(place_local, text)
    return text, n


def linker_script(objects, inputs, notes):
    """GNU ld script (INSERT form) that lays the objects out as the original
    does, per original section. inputs: name -> [(size, align), ...] over all
    object files (one entry per defining file). An object is left to the
    catch-all at the end when it is defined more than once, would overlap its
    neighbour (its host type is larger than the original object) or needs an
    alignment its original address does not have."""
    out = ["SECTIONS", "{"]
    for sec in SECTIONS:
        names = sorted((a, n) for n, (s, a) in objects.items() if s == sec and n in inputs)
        if not names:
            continue
        base = names[0][0] & ~0x1F
        out.append("  .mw_%s : ALIGN(0x1000)" % sec)
        out.append("  {")
        out.append("    __mw_%s_start = .;" % sec)
        cursor = 0
        for a, n in names:
            defs = inputs[n]
            size, align = defs[0]
            off = a - base
            if len(defs) != 1:
                notes.append("%s: defined in %d units" % (n, len(defs)))
            elif off < cursor:
                notes.append("%s: overlaps the object before it by 0x%X" % (n, cursor - off))
            elif align > 1 and a % align:
                notes.append("%s: host alignment %d does not fit address 0x%X" % (n, align, a))
            else:
                out.append("    . = __mw_%s_start + 0x%X; *(mw.%s.%s)" % (sec, off, sec, n))
                cursor = off + size
        out.append("    *(mw.%s.*)" % sec)
        out.append("  }")
    out += ["}", "INSERT AFTER .data;", ""]
    return "\n".join(out)


if __name__ == "__main__":
    import sys
    out, n = rewrite(open(sys.argv[1]).read())
    open(sys.argv[2], "w").write(out)
    sys.stderr.write("%d objects realigned\n" % n)
