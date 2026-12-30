#!/usr/bin/env python3
"""Group the uninitialised reads that Memcheck reported.

    python3 port/tools/memcheck_report.py DIR [DIR ...]

Reads every memcheck.*.txt below the folders (port/tools/memcheck.sh) and
prints, under the variable or heap block the value came from (known with
MEMCHECK_ORIGINS=yes only), each place that used it: how many reports, then the
three innermost calls of the game.
"""
import glob
import os
import re
import sys

# frames that only pass the value on
PASS_ON = re.compile(r"LUT_Trig|\((math_fns|[swe]_\w+)\.\w+:")


def main():
    found = {}
    files = sum((glob.glob(os.path.join(d, "**", "memcheck.*.txt"), recursive=True) for d in sys.argv[1:]), [])
    for path in files:
        text = re.sub(r"(?m)^==\d+== ?", "", open(path, errors="replace").read())
        for block in text.split("\n\n"):
            if "ninitialised" not in block:
                continue
            use, origin, in_origin = [], [], False
            for line in block.strip().split("\n"):
                if "was created by" in line:
                    in_origin = True
                    origin.append(line.strip())
                m = re.search(r"(?:at|by) 0x\w+: (.*)", line)
                if m:
                    (origin if in_origin else use).append(m.group(1))
            key = (tuple(origin[:3]), tuple(f for f in use if not PASS_ON.search(f))[:3])
            found[key] = found.get(key, 0) + 1
    last = None
    for (origin, use), count in sorted(found.items()):
        if origin != last:
            print("\n" + (" | ".join(origin) or "origin not recorded"))
            last = origin
        print(f"  {count:4} " + " < ".join(use))
    print(f"\n{len(files)} files, {len(found)} places")


if __name__ == "__main__":
    main()
