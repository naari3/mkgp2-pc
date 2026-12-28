#!/usr/bin/env python3
"""Carry patches that no longer apply over to the sources after a merge.

After a merge from upstream, `patch_edit.py apply` lists the patches whose
source changed ("not applied: port/patches/....patch"). For each of those
this makes the patched file as it was before the merge (the source of the
commit before the merge plus the patch) and merges that with the new source,
three ways, into the working tree:

    python3 port/tools/patch_edit.py apply | python3 port/tools/patch_retarget.py <commit before the merge>
    python3 port/tools/patch_retarget.py <commit before the merge> port/patches/src/game/clFlow.cpp.patch ...

A conflict where the patch only ADDED lines and upstream changed the lines
around them one for one (a cast, `self` to `this`, a member call) is settled
here: upstream's lines, the port's additions between them. The added lines
are not rewritten, so read them: one that names what upstream renamed
(`self->data`) no longer compiles. What is left carries conflict markers
(`<<<<<<< port` / `||||||| old` / `=======` / `>>>>>>> upstream`) and is
listed; edit those by hand. A file upstream renamed is followed (the merge
goes into the file under its new name, and `patch_edit.py save` then writes
the patch under that name and drops the old one). A file upstream removed
is listed as GONE: its code moved (upstream's docs/notes/unit_moves.md) or
the patch is not needed. A `.c` that is a `.cpp` now is followed, and
`<patch> --to <new source path>` on the command line names the place by hand.

`patch_edit.py save` afterwards turns the tree back into patch files.
"""
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BLOCK = re.compile(r"<<<<<<< port\r?\n(.*?)\|\|\|\|\|\|\| old\r?\n(.*?)=======\r?\n(.*?)>>>>>>> upstream\r?\n", re.S)


def settle(m):
    """Upstream's lines with the port's added lines between them, or the block unchanged."""
    port, old, new = (m.group(i).splitlines(True) for i in (1, 2, 3))
    if len(old) != len(new) or not old:
        return m.group(0)
    out, i = [], 0
    for line in port:
        if i < len(old) and line == old[i]:
            out.append(new[i])
            i += 1
        else:
            out.append(line)
    return "".join(out) if i == len(old) else m.group(0)


_renamed = {}


def renamed(old):
    """Files upstream renamed since `old` (by content, as git finds them): old path -> new path."""
    if old not in _renamed:
        out = subprocess.run(["git", "diff", "-M40%", "--name-status", "--diff-filter=R", old, "HEAD", "--", "src", "include"],
                             capture_output=True, text=True).stdout
        _renamed[old] = {l.split("\t")[1]: l.split("\t")[2] for l in out.splitlines() if l.count("\t") == 2}
    return _renamed[old]


MOVED = {}   # patch file -> new source path, from `--to` on the command line


def main():
    args = sys.argv[1:]
    while "--to" in args:           # <patch> --to <new source path>: where a GONE file's code went
        i = args.index("--to")
        MOVED[args[i - 1]] = args[i + 1]
        del args[i:i + 2]
    if not args or args[0] in ("-h", "--help"):
        sys.exit(__doc__)
    old, patches = args[0], args[1:]
    if not patches:
        patches = [l.split(": ", 1)[1].strip() for l in sys.stdin if l.startswith("not applied: ")]
    os.chdir(ROOT)
    left = 0
    for pf in patches:
        tgt = pf[len("port/patches/"):-len(".patch")]
        base = subprocess.run(["git", "show", f"{old}:{tgt}"], capture_output=True)
        if base.returncode:
            print(f"NOT IN {old}: {tgt} (a patch for a file that was not there?)")
            left += 1
            continue
        with tempfile.TemporaryDirectory() as d:
            work = os.path.join(d, "w")
            os.makedirs(os.path.join(work, os.path.dirname(tgt)))
            subprocess.run(["git", "init", "-q", work], check=True)
            for p in (os.path.join(d, "base"), os.path.join(work, tgt)):
                with open(p, "wb") as f:
                    f.write(base.stdout)
            r = subprocess.run(["git", "apply", "--whitespace=nowarn", os.path.abspath(pf)], cwd=work, capture_output=True, text=True)
            if r.returncode:
                print(f"DOES NOT APPLY TO {old}: {pf}: {r.stderr.strip()[:200]}")
                left += 1
                continue
            new = tgt
            if not os.path.exists(tgt):
                new = renamed(old).get(tgt)
                if new is None and tgt.endswith(".c") and os.path.exists(tgt + "pp"):
                    new = tgt + "pp"    # the same unit as C++, rewritten too far for git to pair
                if new is None and pf in MOVED:
                    new = MOVED[pf]
                if new is None or not os.path.exists(new):
                    print(f"GONE: {tgt}")
                    left += 1
                    continue
            subprocess.run(["git", "merge-file", "--diff3", "-L", "port", "-L", "old", "-L", "upstream",
                            os.path.join(work, tgt), os.path.join(d, "base"), new])
            text = open(os.path.join(work, tgt), encoding="utf-8", errors="surrogateescape", newline="").read()
        if new != tgt:
            print(f"renamed upstream: {tgt} -> {new}")
            tgt = new
        before = len(BLOCK.findall(text))
        text = BLOCK.sub(settle, text)
        after = len(BLOCK.findall(text))
        open(tgt, "w", encoding="utf-8", errors="surrogateescape", newline="").write(text)
        if after:
            left += 1
        print(f"{'CONFLICTS %d' % after if after else 'merged'}: {tgt}" + (f" ({before - after} settled: additions kept on upstream's lines)" if before != after else ""))
    sys.exit(1 if left else 0)


if __name__ == "__main__":
    main()
