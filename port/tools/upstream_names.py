#!/usr/bin/env python3
"""Names of the decompilation that the port's own files use, after a merge
from upstream.

Upstream renames symbols all the time (`lbl_806CF140` -> `g_vsMyPcb`). The
game sources arrive renamed through the merge; the port's own code, its
tools, its patches and its notes still say the old name. This compares
config/GNLJ82/symbols.txt of the commit before the merge with the current
one, by address, and looks for every name that is gone in the files under
port/ (with --docs also in the notes under docs/port/ and port/, which are
mostly a record of what was true when they were written).

    python3 port/tools/upstream_names.py <commit before the merge>           # report
    python3 port/tools/upstream_names.py <commit before the merge> --apply   # rewrite

Without --apply the exit status is 1 when a code file (not a note) still
uses a name that is gone. --apply rewrites whole words in every file listed;
a name whose address has no symbol any more, or several, is only reported.
"""
import argparse
import collections
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SYMBOLS = "config/GNLJ82/symbols.txt"
_LINE = re.compile(r"^(\S+) = (\S+?):0x([0-9A-Fa-f]+);")
TEXT = (".c", ".h", ".cpp", ".hpp", ".py", ".md", ".txt", ".patch", ".sh", ".gdb", ".cmake", ".ps1", ".inc")


def table(text):
    by_name = collections.defaultdict(set)
    by_addr = collections.defaultdict(set)
    for line in text.splitlines():
        m = _LINE.match(line)
        if m:
            key = (m.group(2), int(m.group(3), 16))
            by_name[m.group(1)].add(key)
            by_addr[key].add(m.group(1))
    return by_name, by_addr


def renames(old_rev):
    old = subprocess.run(["git", "show", f"{old_rev}:{SYMBOLS}"], cwd=ROOT, capture_output=True, text=True, check=True).stdout
    old_names, _ = table(old)
    new_names, new_addr = table(open(os.path.join(ROOT, SYMBOLS)).read())
    out = {}
    for name, keys in old_names.items():
        if name in new_names:
            continue
        now = set()
        for k in keys:
            now |= new_addr.get(k, set())
        out[name] = sorted(now)
    return out


def files(docs):
    for top in ("port", os.path.join("docs", "port")) if docs else ("port",):
        for base, dirs, names in os.walk(os.path.join(ROOT, top)):
            dirs[:] = [d for d in dirs if d not in ("extern", ".git", "__pycache__")]
            for n in sorted(names):
                if not docs and n.endswith((".md", ".txt")) and n != "CMakeLists.txt":
                    continue
                if n == "upstream_names.py":
                    continue
                if n.endswith(TEXT):
                    yield os.path.relpath(os.path.join(base, n), ROOT)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("old", help="commit of this repository before the merge (its symbols.txt is the old one)")
    ap.add_argument("--docs", action="store_true", help="look in the notes (.md, .txt) too")
    ap.add_argument("--only", metavar="PREFIX", action="append", default=[],
                    help="only files under this path (may be given more than once), e.g. port/platform")
    ap.add_argument("--apply", action="store_true", help="rewrite the names that have exactly one new name")
    args = ap.parse_args()
    gone = renames(args.old)
    if not gone:
        print("no symbol name of the old symbols.txt is gone")
        return 0
    # (also behind the linker's --wrap prefixes: `__wrap_HudManager_DrawMasked`
    # in port/gfx stops wrapping anything, silently, when the name goes)
    word = re.compile(r"(?:(?<![\w.])|(?<=__wrap_)|(?<=__real_))(?:" + "|".join(sorted(map(re.escape, gone), key=len, reverse=True)) + r")(?![\w]|\.(?:c|cpp|h|s|o)\b)")
    hits = collections.defaultdict(lambda: collections.defaultdict(list))
    for path in files(args.docs):
        if args.only and not path.replace(os.sep, "/").startswith(tuple(args.only)):
            continue
        full = os.path.join(ROOT, path)
        text = open(full, encoding="utf-8", errors="surrogateescape").read()
        found = set(word.findall(text))
        if not found:
            continue
        for i, line in enumerate(text.split("\n"), 1):
            if path.endswith(".patch") and (not line.startswith("+") or line.startswith("+++")):
                continue
            for name in set(word.findall(line)):
                hits[name][path].append(i)
        if args.apply:
            repl = lambda m: gone[m.group(0)][0] if len(gone[m.group(0)]) == 1 else m.group(0)
            if path.endswith(".patch"):
                # only the lines a patch adds are the port's: the context and
                # the removed lines have to stay what the source says (a
                # comment upstream may still use the old name), and so do
                # the file names in the header
                new = "\n".join(word.sub(repl, l) if l.startswith("+") and not l.startswith("+++") else l
                                for l in text.split("\n"))
            else:
                new = word.sub(repl, text)
            if new != text:
                open(full, "w", encoding="utf-8", errors="surrogateescape").write(new)
    code_left = 0
    for name in sorted(hits):
        now = gone[name]
        to = now[0] if len(now) == 1 else ("no symbol at its address any more" if not now else "one of " + ", ".join(now))
        print(f"{name} -> {to}")
        for path, lines in sorted(hits[name].items()):
            done = args.apply and len(now) == 1
            print(f"    {path}:{','.join(map(str, lines[:8]))}{'...' if len(lines) > 8 else ''}{'  (rewritten)' if done else ''}")
            if not done and not path.endswith((".md", ".txt")):
                code_left += 1
    print(f"{len(gone)} names gone upstream, {len(hits)} of them used by the port")
    return 1 if code_left else 0


if __name__ == "__main__":
    sys.exit(main())
