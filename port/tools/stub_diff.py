#!/usr/bin/env python3
"""What a link stubs that another link did not: lost data and lost code.

link_census.py --link fills every name nothing defines with a stub (a
function that reports itself, an object of zeros). After a merge of
upstream, a name that is stubbed now and was not before is something the
merge lost. This compares two generated stubs.c files and sorts the new
names by what symbols.txt says they are:

    python3 port/tools/stub_diff.py <old build>/stubs.c [build/pc-census/stubs.c]

  LOST DATA   initialised data in the image (.data, .rodata, .sdata,
              .sdata2): zeros here are wrong. Usually a compiler literal the
              matching build exports under a name
              (port/platform/runtime/exported_literals.c).
  LOST CODE   a function of the game: the stub does nothing.
  zero data   .bss and friends: a stub of zeros is what the object is.
  other       not in symbols.txt (host C++ names, type information).

The old build is a worktree of the commit before the merge, linked the same
way. Instead of its stubs.c the old side can be a list of names, one per
line, as `--list` prints it: CI compares each build without graphics with
port/tools/stubs_nogfx.txt, the list of the last main. Exit status 1 when
data or code was lost.

    python3 port/tools/stub_diff.py --list build/pc-census/stubs.c > port/tools/stubs_nogfx.txt

With --exact any new name fails, "other" included: for Windows, where a name
of the C library can go missing (stubs_win.txt, the build with graphics):

    python3 port/tools/stub_diff.py --exact port/tools/stubs_win.txt build/pc-gfx-win/stubs.c
    python3 port/tools/stub_diff.py --list build/pc-gfx-win/stubs.c > port/tools/stubs_win.txt
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


# initialised data that is all zeros in the image: a stub is the object
ZERO_IN_IMAGE = {"__ptmf_null"}   # MWCC's null pointer to member, 12 bytes


def names(path):
    text = open(path, encoding="utf-8", errors="replace").read()
    if path.endswith(".txt"):
        return {l.strip() for l in text.splitlines() if l.strip() and not l.startswith("#")}
    # (the start-up callers and thunks at the end of the file are not stubs)
    return set(re.findall(r'^(?:int|char) mkgp2pc_(?:fn|obj)_\d+[^\n]*__asm__\("([^"]+)"\)', text, re.M))


def main():
    exact = "--exact" in sys.argv
    if exact:
        sys.argv.remove("--exact")
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    if sys.argv[1] == "--list":
        print(f"# names {os.path.relpath(sys.argv[2], ROOT)} stubs (port/tools/stub_diff.py --list)")
        for n in sorted(names(sys.argv[2])):
            print(n)
        return 0
    old = names(sys.argv[1])
    new = names(sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "build", "pc-census", "stubs.c"))
    info = {}
    for line in open(os.path.join(ROOT, "config", "GNLJ82", "symbols.txt"), encoding="utf-8"):
        m = re.match(r"(\S+) = \.?(\w+):0x[0-9A-Fa-f]+;.*type:(\w+)", line)
        if m:
            info[m.group(1)] = (m.group(2), m.group(3))
    groups = {"LOST DATA": [], "LOST CODE": [], "zero data": [], "other": []}
    for n in sorted(new - old):
        sec, kind = info.get(n, ("", ""))
        if kind == "function":
            groups["LOST CODE"].append(n)
        elif n in ZERO_IN_IMAGE:
            groups["zero data"].append(n)
        elif sec in ("data", "rodata", "sdata", "sdata2"):
            groups["LOST DATA"].append(f"{n} (.{sec})")
        elif sec in ("bss", "sbss", "sbss2"):
            groups["zero data"].append(n)
        else:
            groups["other"].append(n)
    for g, ns in groups.items():
        print(f"{g}: {len(ns)}")
        if g != "zero data":
            for n in ns:
                print("   ", n)
    print(f"no longer stubbed: {len(old - new)}")
    return 1 if groups["LOST DATA"] or groups["LOST CODE"] or exact and new - old else 0


if __name__ == "__main__":
    sys.exit(main())
