#!/usr/bin/env python3
"""Work on the port's source patches as ordinary edits.

port/patches/<source path>.patch are applied to copies of the sources at
build time (source_patches.py); the tree itself stays as upstream has it. To
change a patch, or to move it after upstream renamed or joined its file,
it is easier to edit the source than the patch:

    python3 port/tools/patch_edit.py apply     # every patch into the tree
    ... edit files under src/ and include/ ...
    python3 port/tools/patch_edit.py save      # edits -> patches, tree restored
    python3 port/tools/patch_edit.py save --keep   # the same, edits stay

`save` writes one patch per edited file, removes the patch of a file that
has no edit left, and puts the tree back (git checkout of src/ and
include/). Between `apply` and `save` nothing under src/ or include/ may be
committed, and a build has to wait for `save` (the build would find its
patches applied already and stop at the first changed one).

`apply` says which patches did not go in: after a merge of upstream those
are the ones to carry over by hand (the patch file names the old place).
"""
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PATCHES = os.path.join("port", "patches")


def git(*args, **kw):
    return subprocess.run(["git"] + list(args), cwd=ROOT, **kw)


def patches():
    return sorted(glob.glob(os.path.join(ROOT, PATCHES, "**", "*.patch"), recursive=True))


def edited():
    out = git("diff", "--name-only", "--", "src", "include", capture_output=True, text=True).stdout
    return out.split()


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "apply":
        if edited():
            print("src/ or include/ has edits already; `save` or discard them first")
            return 1
        bad = 0
        for p in patches():
            r = git("apply", "--whitespace=nowarn", p, capture_output=True, text=True)
            if r.returncode != 0:
                bad += 1
                print("not applied:", os.path.relpath(p, ROOT))
        print(f"{len(patches()) - bad} of {len(patches())} patches applied")
        return 1 if bad else 0
    if cmd == "save":
        changed = edited()
        if not changed and "--empty" not in sys.argv:
            print("no edits under src/ or include/ (not in edit mode? `save --empty` removes every patch)")
            return 1
        keep = set()
        for path in changed:
            d = git("diff", "--no-color", "--", path, capture_output=True).stdout.decode("utf-8", "surrogateescape")
            out = os.path.join(ROOT, PATCHES, path + ".patch")
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
                f.write(d[d.index("--- a/"):])
            keep.add(out)
        for p in patches():
            if p not in keep:
                print("removed:", os.path.relpath(p, ROOT))
                os.remove(p)
        print(len(keep), "patches")
        if "--keep" not in sys.argv:
            git("checkout", "--", "src", "include", check=True)
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
