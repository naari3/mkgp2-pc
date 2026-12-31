"""Port-side corrections to game sources, kept as patches.

The game sources under src/ and include/ come from the decompilation and
stay as they are there: they reproduce the arcade program, including the
places where it reads or writes outside an object and only works because of
how the console's stack happens to be laid out. Where such a place breaks
on the PC, the correction lives here in the port as
port/patches/<source path>.patch, a unified diff against the file, and is
applied to a copy in the build folder just before the file is compiled.

A patch whose context no longer matches the source stops the build: the
source changed upstream and the patch has to be looked at again. With
MKGP2PC_PATCH_MISS=warn (mkgp2-decomp's `tools/host_check.py --link`, which
builds a newer upstream tree than the patches were written for) the whole
patch of that file is left out instead (half of a patch seldom compiles)
and the hunks that missed are named on stderr.

Functions the port adds to a game source, and need the source's own types or
statics, stand in port/patches/parts/<unit>.inc, and the patch holds only the
#include line: upstream's changes around that line then have little to
collide with. Before writing a patch see whether the source can be written so
that it is right on both machines and still matches main.dol; that belongs in
mkgp2-decomp.

A game function whose whole body the port replaces is not patched: it is
listed in port/patches/replaced.txt (file, function, hash of the game's
definition) and defined in the port instead. The game's definition is
renamed to a static mkgp2pc_replaced_<name> in the compiled copy, so the
calls in its file and everywhere else reach the port's. When upstream changes
the definition its hash no longer matches and the build stops, as for a
patch that misses: look at the new body, bring the port's definition along,
and write the new hash (`python3 port/tools/source_patches.py --check` lists
every entry, `--rehash` prints the lines for the current sources).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DIR = os.path.join(ROOT, "port", "patches")


def slashes(path):
    """A backslash is an escape character in a #line directive (Windows paths)."""
    return path.replace("\\", "/") if os.sep == "\\" else path


def patch_for(path):
    p = os.path.join(DIR, path + ".patch")
    return p if os.path.exists(p) else None


REPLACED = os.path.join(DIR, "replaced.txt")


def replaced():
    """port/patches/replaced.txt: {source path: [(function, hash), ...]}."""
    out = {}
    if os.path.exists(REPLACED):
        for line in open(REPLACED, encoding="utf-8"):
            f = line.split("#", 1)[0].split()
            if f:
                out.setdefault(f[0], []).append((f[1], f[2] if len(f) > 2 else ""))
    return out


def replaced_key(path):
    """What of replaced.txt the compiled copy of `path` depends on."""
    return " ".join(f"{n}={h}" for n, h in replaced().get(path, []))


def _skip(text, i):
    """Index after the comment, string or character literal at i, or None."""
    if text.startswith("//", i):
        j = text.find("\n", i)
        return len(text) if j < 0 else j
    if text.startswith("/*", i):
        j = text.find("*/", i + 2)
        return len(text) if j < 0 else j + 2
    if text[i] in "\"'":
        q, j = text[i], i + 1
        while j < len(text) and text[j] != q:
            j += 2 if text[j] == "\\" else 1
        return j + 1
    return None


def find_definition(text, func):
    """(start of the head line, index of its "{", index after its "}") of the
    one definition of `func` that starts a line, or None."""
    found = []
    for m in re.finditer(r"^(?!static\b|\s)[^\n;{}#=]*?\b" + re.escape(func) + r"\s*\([^;{}]*\)\s*(?:const\s*)?\{", text, re.M):
        found.append(m)
    if len(found) != 1:
        return None
    m = found[0]
    i, depth = m.end() - 1, 0
    while i < len(text):
        j = _skip(text, i)
        if j is not None:
            i = j
            continue
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return m.start(), m.end() - 1, i + 1
        i += 1
    return None


def definition_hash(text, func):
    d = find_definition(text, func)
    if d is None:
        return None
    body = " ".join(text[d[0]:d[2]].split())
    return hashlib.sha1(body.encode("utf-8", "surrogateescape")).hexdigest()[:12]


def replace_functions(text, path):
    """Rename the game's definitions of the functions the port replaces."""
    for func, want in replaced().get(path, []):
        d = find_definition(text, func)
        have = definition_hash(text, func)
        if d is None or have != want:
            why = "has no definition of it any more" if d is None else \
                f"changed it (hash {have}, replaced.txt has {want})"
            msg = (f"{path}: upstream {why}; the port replaces {func} (port/patches/replaced.txt): "
                   "look at the game's new definition and bring the port's along")
            if os.environ.get("MKGP2PC_PATCH_MISS") == "warn":
                print("REPLACED CHANGED: " + msg, file=sys.stderr)
                if d is None:
                    continue
            else:
                raise SystemExit(msg)
        head = text[d[0]:d[1]]
        head = re.sub(r'^extern\s+"C"\s+', "", head)
        head = re.sub(r"\b" + re.escape(func) + r"(\s*\()", "mkgp2pc_replaced_" + func + r"\1", head, count=1)
        text = text[:d[0]] + "static __attribute__((unused)) " + head + text[d[1]:]
    return text


def apply(text, patch, name="patch"):
    src = text.split("\n")
    out = []
    pos = 0
    missed = []
    lines = patch.split("\n")
    i = 0
    while i < len(lines) and not lines[i].startswith("@@"):
        i += 1
    while i < len(lines):
        m = re.match(r"@@ -(\d+)(?:,(\d+))? \+\d+(?:,\d+)? @@", lines[i])
        if not m:
            raise SystemExit(f"{name}: bad hunk header: {lines[i]}")
        start = int(m.group(1)) - 1
        i += 1
        old, new = [], []
        while i < len(lines) and not lines[i].startswith("@@"):
            l = lines[i]
            i += 1
            if l.startswith("\\") or (l == "" and i == len(lines)):
                continue
            if l[:1] in (" ", ""):
                old.append(l[1:])
                new.append(l[1:])
            elif l[0] == "-":
                old.append(l[1:])
            elif l[0] == "+":
                new.append(l[1:])
            else:
                raise SystemExit(f"{name}: bad patch line: {l}")
        # the line number is a hint only; the context has to match exactly
        at = None
        for d in sorted(range(-200, 201), key=abs):
            s = start + d
            if s >= pos and src[s:s + len(old)] == old:
                at = s
                break
        if at is None:
            # already in the source (a correction on its way out of upstream)
            for d in sorted(range(-200, 201), key=abs):
                s = start + d
                if s >= pos and src[s:s + len(new)] == new:
                    at = s
                    old = new
                    break
        if at is None:
            if os.environ.get("MKGP2PC_PATCH_MISS") == "warn":
                missed.append(start + 1)
                continue
            raise SystemExit(f"{name}: hunk at line {start + 1} does not match the source; "
                             "the source changed, review the patch")
        out += src[pos:at] + new
        pos = at + len(old)
    if missed:
        print(f"PATCH MISS: {name}: hunks at lines {', '.join(map(str, missed))} do not match; "
              "the whole patch is left out", file=sys.stderr)
        return text
    return "\n".join(out + src[pos:])


def patched_source(path, out):
    """Write the patched copy of `path` (relative to the repository root) to
    `out` and return True, or return False when the file has no patch."""
    p = patch_for(path)
    if not p and path not in replaced():
        return False
    full = os.path.join(ROOT, path)
    text = open(full, encoding="utf-8", errors="surrogateescape").read()
    if p:
        text = apply(text, open(p, encoding="utf-8").read(), os.path.relpath(p, ROOT))
    text = replace_functions(text, path)
    with open(out, "w", encoding="utf-8", errors="surrogateescape") as f:
        # diagnostics and debug information keep naming the original file
        f.write(f'#line 1 "{slashes(full)}"\n' + text)
    return True


def main():
    """--check: does each replaced function still have the hash in
    replaced.txt; --rehash: the lines of replaced.txt for the current
    sources (after their patches)."""
    rehash = "--rehash" in sys.argv[1:]
    bad = 0
    for path, funcs in sorted(replaced().items()):
        full = os.path.join(ROOT, path)
        if not os.path.exists(full):
            print(f"{path}: gone")
            bad += 1
            continue
        text = open(full, encoding="utf-8", errors="surrogateescape").read()
        p = patch_for(path)
        if p:
            text = apply(text, open(p, encoding="utf-8").read(), os.path.relpath(p, ROOT))
        for func, want in funcs:
            have = definition_hash(text, func)
            if rehash:
                print(f"{path} {func} {have or 'NOT-FOUND'}")
            else:
                state = "ok" if have == want else ("no definition" if have is None else f"CHANGED (now {have})")
                print(f"{path} {func}: {state}")
            bad += have != want
    return 1 if bad and not rehash else 0


if __name__ == "__main__":
    sys.exit(main())
