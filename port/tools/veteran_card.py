#!/usr/bin/env python3
"""Cards of a player who has played a long time, for testing what only such
a player meets (decomp docs/behavior/card_and_unlocks.md).

    python3 -I port/tools/veteran_card.py BASE OUT --preset NAME [FIELD=VALUE ...]
    python3 -I port/tools/veteran_card.py --list

BASE is a card file the game wrote (card_life.py --games 1 buys one; never a
player's own card). The preset's fields are written over it with
docs/wip/notes/card/mkgp2card.py (the disc's field tables), the checksum is
fixed, and FIELD=VALUE pairs (mkgp2card names, NAME[i]=v for one slot) are
written last. Then play it with card_life.py --card OUT, which checks every
write the game makes, or bug_check.py --card OUT.

Card files stay out of the repository.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "docs", "wip", "notes", "card"))
import mkgp2card as C  # noqa: E402

CUPS = ("MR", "DK", "WC", "PC", "KP", "RB", "YI", "DN")
CLASSES = ("50", "100", "150")


def ranks(value, classes=CLASSES, cups=CUPS):
    return {"RESULT-GP-%s-%s" % (cc, cup): value for cc in classes for cup in cups}


def items(n=105):
    return {"GET-ITEM-LIST[%d]" % i: 1 for i in range(n)}


def ghosts(value=1):
    out = {}
    for cup in CUPS:
        for i in range(4):
            out["GHOST-%s[%d]" % (cup, i)] = value
            out["WIN-GHOST-%s[%d]" % (cup, i)] = value
    return out


PRESETS = {
    # every cup and URA cup cleared in every class, every item, every course
    # record, counters at their limits, one play left, mileage just under the
    # last milestone (4000: the first-person view)
    "maxed": dict(ranks(10), **items(), **ghosts(), **{
        "WINS": 999, "LOSE": 999, "PLAYCOUNT-TAG": 50, "RANKIN-TAG[0]": 1, "REMAIN": 1,
        "COIN_MILAGE_TAG": 3995}),
    # mileage near the 17-bit field's top and the game's 99999
    "mileage-high": dict(ranks(10), **{"COIN_MILAGE_TAG": 99990, "REMAIN": 20}),
    # mileage just under 65536
    "mileage-65535": {"COIN_MILAGE_TAG": 65530, "REMAIN": 20},
    # the front side of every cup cleared in every class: the URA cups open
    "front-cleared": dict(ranks(4), **{"REMAIN": 20}),
    # rounds 0 and 1 of every cup cleared in every class: the round screen
    # opens on round 2 (the third tile)
    "round-2": dict(ranks(2), **{"REMAIN": 20}),
    # mileage just under each kind of milestone (kart 1470, tune 1590, item 3670)
    "milestones": {"COIN_MILAGE_TAG": 1465, "REMAIN": 20},
    # a fresh card's counters at the top: the last play of a card
    "last-play": {"REMAIN": 1, "PLAYCOUNT-TAG": 49},
}


def write(base, out, preset, extra=()):
    buf = bytearray(open(base, "rb").read()[:C.SIZE])
    ok, ver, why = C.check(buf)
    if not ok or ver != 2:
        raise SystemExit("%s: not a version 2 card the game accepts (%s)" % (base, "; ".join(why) or "version %d" % ver))
    lay = C.layout(C.SCHEMAS["v2"])
    fields = dict(PRESETS[preset]) if preset else {}
    for kv in extra:
        k, v = kv.split("=", 1)
        fields[k] = int(v, 0)
    for k, v in fields.items():
        idx = 0
        if "[" in k:
            k, idx = k[:-1].split("[")
            idx = int(idx)
        off, width, n = lay[k]
        if v >= 1 << width:
            raise SystemExit("%s=%d does not fit its %d bits" % (k, v, width))
        C.put(buf, lay, k, v, idx)
    C.fix_checksum(buf)
    assert C.check(buf)[0]
    open(out, "wb").write(buf)
    return fields


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("base", nargs="?")
    ap.add_argument("out", nargs="?")
    ap.add_argument("fields", nargs="*", help="FIELD=VALUE written after the preset")
    ap.add_argument("--preset", choices=sorted(PRESETS))
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    if args.list or not args.out:
        for k, v in PRESETS.items():
            print("%-14s %d fields" % (k, len(v)))
        return 0
    fields = write(args.base, args.out, args.preset, args.fields)
    print("wrote %s: %d fields over %s" % (args.out, len(fields), args.base))
    return 0


if __name__ == "__main__":
    sys.exit(main())
