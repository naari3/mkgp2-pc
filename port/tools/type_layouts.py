#!/usr/bin/env python3
"""Writes the layouts of the game's structures, for dump_inspect.py `view`.

    type_layouts.py <executable> [-o types.json.gz]

The units are compiled with -g, so the executable's debug information
(DWARF) has every structure, class, union, enum and typedef as the host
compiler laid them out, and the type of every global variable. This reads
it with llvm-dwarfdump (part of LLVM; clang's packages carry it) and keeps
what a dump reader needs:

    types     name -> [{size, kind, members: [[offset, name, type, bit size, bit offset]],
                        bases: [[offset, type]], values: {enumerator: value}}]
              (more than one entry where units have different types of one name)
    typedefs  name -> type
    vars      global variable -> type
    base      base type -> size

Types are written as the debug information names them ("Cell *",
"float[3]", "const char *"). The layout is the host's (32-bit, the build's
own flags), which is what the dump's memory holds. A Windows executable has
the same layouts as the Linux one of the same commit, so the file from a
Linux build serves dumps of either.
"""
import argparse
import gzip
import json
import re
import shutil
import subprocess
import sys

DIE = re.compile(r"^0x([0-9a-f]+):(\s+)(DW_TAG_\w+|NULL)")
ATTR = re.compile(r"^\s+(DW_AT_\w+)\s+\((.*)\)\s*$")
REF = re.compile(r'^0x([0-9a-f]+)(?: "(.*)")?$')
RECORDS = {"DW_TAG_structure_type": "struct", "DW_TAG_class_type": "class", "DW_TAG_union_type": "union"}


def number(text):
    text = text.strip()
    try:
        return int(text, 0)
    except ValueError:
        m = re.match(r"DW_OP_plus_uconst 0x([0-9a-f]+)", text)
        return int(m.group(1), 16) if m else None


def string(text):
    return text[1:-1] if text.startswith('"') and text.endswith('"') else text


def ref_name(text):
    m = REF.match(text.strip())
    return (m.group(2) or "") if m else ""


def read(exe):
    tool = shutil.which("llvm-dwarfdump") or next((shutil.which("llvm-dwarfdump-%d" % v) for v in range(30, 10, -1)
                                                   if shutil.which("llvm-dwarfdump-%d" % v)), None)
    if tool is None:
        sys.exit("needs llvm-dwarfdump (apt install llvm)")
    p = subprocess.Popen([tool, "--debug-info", exe], stdout=subprocess.PIPE, text=True, errors="replace", bufsize=1 << 20)
    stack = []          # [(depth, tag, attrs, children)]
    cur = None
    for line in p.stdout:
        m = DIE.match(line)
        if m:
            depth = len(m.group(2))
            tag = m.group(3)
            while stack and stack[-1][0] >= depth:
                done = stack.pop()
                yield done, [s[1] for s in stack]
            if tag == "NULL":
                cur = None
                continue
            cur = (depth, tag, {}, [])
            if stack:
                stack[-1][3].append(cur)
            stack.append(cur)
            continue
        if cur is not None:
            a = ATTR.match(line)
            if a:
                cur[2][a.group(1)] = a.group(2)
    while stack:
        done = stack.pop()
        yield done, [s[1] for s in stack]
    p.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("-o", "--out", default="types.json.gz")
    a = ap.parse_args()
    types, typedefs, variables, base = {}, {}, {}, {}
    seen = set()
    for (depth, tag, attrs, children), parents in read(a.exe):
        name = string(attrs.get("DW_AT_name", ""))
        if tag in RECORDS or tag == "DW_TAG_enumeration_type":
            if not name or "DW_AT_declaration" in attrs or "DW_AT_byte_size" not in attrs:
                continue
            entry = {"size": number(attrs["DW_AT_byte_size"]), "kind": RECORDS.get(tag, "enum")}
            if tag == "DW_TAG_enumeration_type":
                entry["values"] = {string(c[2].get("DW_AT_name", "")): number(c[2].get("DW_AT_const_value", "0")) or 0
                                   for c in children if c[1] == "DW_TAG_enumerator"}
            else:
                members, bases = [], []
                for c in children:
                    ca = c[2]
                    if c[1] == "DW_TAG_member" and "DW_AT_data_member_location" in ca:
                        off = number(ca["DW_AT_data_member_location"])
                        bits = number(ca.get("DW_AT_bit_size", "0")) or 0
                        bitoff = number(ca.get("DW_AT_data_bit_offset", "-1"))
                        members.append([off, string(ca.get("DW_AT_name", "")), ref_name(ca.get("DW_AT_type", "")), bits, bitoff])
                    elif c[1] == "DW_TAG_member" and "DW_AT_data_bit_offset" in ca:
                        bitoff = number(ca["DW_AT_data_bit_offset"])
                        members.append([bitoff // 8 & ~3, string(ca.get("DW_AT_name", "")), ref_name(ca.get("DW_AT_type", "")),
                                        number(ca.get("DW_AT_bit_size", "0")) or 0, bitoff % 32])
                    elif c[1] == "DW_TAG_inheritance":
                        bases.append([number(ca.get("DW_AT_data_member_location", "0")) or 0, ref_name(ca.get("DW_AT_type", ""))])
                entry["members"] = members
                if bases:
                    entry["bases"] = bases
            key = json.dumps([name, entry], sort_keys=True)
            if key not in seen:
                seen.add(key)
                types.setdefault(name, []).append(entry)
        elif tag == "DW_TAG_typedef" and name:
            t = ref_name(attrs.get("DW_AT_type", ""))
            if t and t != name:
                typedefs.setdefault(name, t)
        elif tag == "DW_TAG_base_type" and name:
            base[name] = number(attrs.get("DW_AT_byte_size", "0"))
        elif tag == "DW_TAG_variable" and name and parents and parents[-1] == "DW_TAG_compile_unit":
            t = ref_name(attrs.get("DW_AT_type", ""))
            if t and (name not in variables or "DW_AT_location" in attrs):
                variables[name] = t
            if "DW_AT_linkage_name" in attrs and t:
                variables.setdefault(string(attrs["DW_AT_linkage_name"]), t)
    out = {"exe": a.exe, "types": types, "typedefs": typedefs, "vars": variables, "base": base}
    with gzip.open(a.out, "wt", encoding="utf-8") as f:
        json.dump(out, f, separators=(",", ":"))
    print("%s: %d types (%d with more than one layout), %d typedefs, %d variables" %
          (a.out, len(types), sum(1 for v in types.values() if len(v) > 1), len(typedefs), len(variables)))


if __name__ == "__main__":
    main()
