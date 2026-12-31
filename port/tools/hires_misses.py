#!/usr/bin/env python3
"""Which textures the game drew without a high-resolution picture, and why.

    MKGP2PC_HIRES_MISSES=1 MKGP2PC_HIRES=1 mkgp2-gfx ...    (any plays; log to files)
    python3 port/tools/hires_misses.py --hires DIR [--iso ISO] LOG... [--json OUT]

With MKGP2PC_HIRES_MISSES=1 Aurora logs every texture key it looked for and
did not find, once per run (`texture_replacement: missing runtime key WxH
tex=<xxh64> [tlut=<xxh64>] fmt=<F>`), and writes the texture as DDS into
<cache>/texture_dumps (docs/port/hires_textures.md "Finding what is not
replaced"). This reads the logs and sorts every key:

  made, not used   the folder has a picture for the same texels (same size,
                   format and texel hash) under another palette hash, or the
                   same texels at another size: a naming or matching fault of
                   the port or of mkgp2-hires
  not made         no picture for these texels, and the disc file that holds
                   them (--iso: every file and main.dol searched for them):
                   mkgp2-hires left that file or texture out
  made by the game no file of the disc nor main.dol holds these texels (only with --iso): a
                   picture the game makes while it runs (shadow maps, frame
                   copies, the camera), which hires cannot replace

and prints them with the number of logs (plays) each one appeared in, most
first. Pictures and names stay outside the repository.
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

KEY = re.compile(r"missing runtime key (\d+)x(\d+) tex=([0-9a-f]{16}|\$)(?: tlut=([0-9a-f]{16}|\$))? fmt=(\d+)")
NAME = re.compile(r"tex1_(\d+)x(\d+)(?:_m)?_([0-9a-f]{16})(?:_([0-9a-f]{16}))?_(\d+)\.png$")
FORMATS = {0: "I4", 1: "I8", 2: "IA4", 3: "IA8", 4: "RGB565", 5: "RGB5A3", 6: "RGBA8", 8: "C4", 9: "C8", 10: "C14X2",
           14: "CMPR"}


def folder_names(root):
    """(w, h, tex, tlut, fmt) of every base picture of the folder."""
    names = {}
    for base, _, files in os.walk(root):
        for f in files:
            if "_mip" in f:
                continue
            m = NAME.match(f)
            if m:
                w, h, tex, tlut, fmt = m.groups()
                names[(int(w), int(h), tex, tlut, int(fmt))] = os.path.relpath(os.path.join(base, f), root)
    return names


def disc_search(iso, keys):
    """{key: [disc file]} for the keys whose texels some file of the disc holds,
    raw or after the 8-byte header of a zlib file, or main.dol's data, at any
    32-byte boundary (three processes, about three minutes for the whole disc)."""
    import multiprocessing
    sys.path.insert(0, os.path.join(ROOT, "port", "hires"))
    import make_hires
    disc = make_hires.Disc(iso)
    names = [n for n in disc.files if not n.lower().endswith((".dsp", ".samp", ".pool", ".sdir", ".proj"))]
    want = {}
    for k in keys:
        want.setdefault(make_hires.tex_size(k[0], k[1], k[4]), {})[k[2]] = k
    found = collections.defaultdict(list)
    for addr, data in disc.sections:  # main.dol's own data holds a few too
        for size, hashes in want.items():
            for at in range(0, len(data) - size + 1, 32):
                key = hashes.get(xxhash_hex(data[at:at + size]))
                if key:
                    found[key].append("main.dol 0x%08X" % (addr + at))
    with multiprocessing.Pool(3, initializer=_search_init, initargs=(iso, want)) as pool:
        for hits in pool.imap_unordered(_search_file, names, chunksize=8):
            for key, name in hits:
                found[key].append(name)
    return found


def xxhash_hex(b):
    import xxhash
    return xxhash.xxh64(b).hexdigest()


def _search_init(iso, want):
    global _DISC, _WANT
    sys.path.insert(0, os.path.join(ROOT, "port", "hires"))
    import make_hires
    _DISC, _WANT = make_hires.Disc(iso), want


def _search_file(name):
    import xxhash
    import zlib
    data = _DISC.read(name)
    variants = [data]
    if len(data) > 16:
        try:
            variants.append(zlib.decompress(data[8:]))
        except Exception:
            pass
    hits = set()
    for v in variants:
        for size, hashes in _WANT.items():
            for at in range(0, len(v) - size + 1, 32):
                key = hashes.get(xxhash.xxh64(v[at:at + size]).hexdigest())
                if key:
                    hits.add((key, name))
    return sorted(hits)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--hires", required=True, help="the high-resolution folder the plays used")
    ap.add_argument("--iso", help="the disc image: look for the texels of each key without a picture on it")
    ap.add_argument("--json", help="write the sorted keys here")
    ap.add_argument("logs", nargs="+")
    args = ap.parse_args()

    seen = collections.Counter()
    for path in args.logs:
        keys = set()
        with open(path, errors="replace") as f:
            for line in f:
                m = KEY.search(line)
                if m:
                    w, h, tex, tlut, fmt = m.groups()
                    keys.add((int(w), int(h), tex, tlut, int(fmt)))
        seen.update(keys)
    names = folder_names(args.hires)
    by_texels = collections.defaultdict(list)
    by_hash = collections.defaultdict(list)
    for (w, h, tex, tlut, fmt), name in names.items():
        by_texels[(w, h, tex, fmt)].append(name)
        by_hash[tex].append(name)
    lone = [k for k in seen if not (by_texels.get((k[0], k[1], k[2], k[4])) or by_hash.get(k[2]))]
    disc = disc_search(args.iso, lone) if args.iso and lone else None

    rows = []
    for key, n in seen.most_common():
        w, h, tex, tlut, fmt = key
        near = by_texels.get((w, h, tex, fmt)) or by_hash.get(tex)
        where = [(f, "") for f in disc.get(key, [])] if disc is not None else []
        if near:
            kind = "made, not used"
        elif disc is not None and not where:
            kind = "made by the game"
        else:
            kind = "not made"
        rows.append(dict(w=w, h=h, tex=tex, tlut=tlut, fmt=FORMATS.get(fmt, fmt), plays=n, kind=kind,
                         near=near or [], sources=where))
    groups = collections.defaultdict(list)
    for r in rows:
        groups[r["kind"]].append(r)
    print("%d keys missing in %d logs; folder has %d pictures" % (len(rows), len(args.logs), len(names)))
    for kind in ("made, not used", "not made", "made by the game"):
        print("\n%s: %d" % (kind, len(groups[kind])))
        for r in groups[kind]:
            src = ", ".join("%s%s" % (f, " (" + why + ")" if why else "") for f, why in r["sources"][:3])
            print("  %4dx%-4d %-6s tex=%s%s  plays %d  %s%s" % (
                r["w"], r["h"], r["fmt"], r["tex"], " tlut=" + r["tlut"] if r["tlut"] else "", r["plays"],
                src, ("  near: " + ", ".join(r["near"][:2])) if r["near"] else ""))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
