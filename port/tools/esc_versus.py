#!/usr/bin/env python3
"""A network versus game that one copy leaves through the Esc menu
(docs/port/fuzz.md): at the selection screens, in the race, after the goal.

    python3 port/tools/esc_versus.py --iso ISO [--exe EXE] [--offsets 60,300,...]

Two copies on this computer, as in sync_smoke.py versus. Each round: a coin
in both, the item button in both; at the offset (frames after the coins) one
copy, by turns the first and the second, goes to the title. The other plays
on alone if the two were not linked yet; else it shows the game's link error
and leaves that by the menu too (in every other pair of rounds after the
first copy has put in a coin again). Both must stay alive and be back in the attract loop by themselves
in the end, and one more game must start linked after the last round.
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from sync_smoke import Copies, crashed, say  # noqa: E402


def to_race(copies, limit, frames=None):
    """Presses the item button in both: until both race, or for so many frames."""
    began = time.time()
    done = 0
    st = None
    while time.time() - began < limit:
        if st is None or copies.met(st):
            copies.all("press item 4")
        copies.cs[0].send("wait 40")
        done += 40
        st = copies.states()
        racing = all(s.get("flow") == "4" for s, _ in st)
        if racing:
            copies.all("autodrive on")
        if frames is not None and done >= frames or frames is None and racing:
            return [s for s, _ in st]
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(os.path.dirname(os.path.dirname(HERE)), "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(os.path.dirname(os.path.dirname(HERE)), "build", "esc_versus"))
    ap.add_argument("--control", type=int, default=29560)
    ap.add_argument("--link-port", type=int, default=29640)
    ap.add_argument("--offsets", default="60,300,500,700,1200,1800,4000,9000")
    ap.add_argument("--out", default="flow=3,0", help="the way out (esc_repeat.py's OUT)")
    ap.add_argument("--limit", type=float, default=150, help="seconds for one part of a round")
    ap.add_argument("--realtime", action="store_true")
    args = ap.parse_args()
    copies = Copies(args, "leave", 2, True)
    failed = []
    try:
        copies.all("wait 600")
        for n, offset in enumerate([int(v) for v in args.offsets.split(",")] + [None]):
            copies.all("coin")
            if offset is None or offset >= 600:
                copies.cs[0].send("wait 600")   # they find each other; the item button would go on alone
            st = to_race(copies, args.limit * (1 + (offset or 0) / 4000), offset)
            if not copies.alive():
                failed.append(f"offset {offset}: " + crashed(copies))
                break
            if offset is None:
                copies.cs[0].send("wait 300")
                karts = [len([line for line in c.send("karts")[1] if "node" in line]) for c in copies.cs] if st else None
                say(f"the last game: karts {karts}")
                if karts != [2, 2]:
                    failed.append("the game after the last round is not linked: " + "; ".join(t for _, t in copies.states()))
                break
            linked = None   # known in the race only
            if all(s.get("flow") == "4" for s in st or []):
                linked = [len([line for line in c.send("karts")[1] if "node" in line]) for c in copies.cs] == [2, 2]
                if not linked:
                    failed.append(f"offset {offset}: the race is not linked")
                    break
            where = [f"flow {s.get('flow')} scene {s.get('scene')}" for s in st or [s for s, _ in copies.states()]]
            copies.cs[n % 2].send(args.out)
            began, back, lost = time.time(), None, False
            while time.time() - began < args.limit * 4:
                copies.cs[0].send("wait 100")
                if not copies.alive():
                    break
                copies.cs[1 - n % 2].send("press item 4")
                copies.cs[1 - n % 2].send("autodrive on")   # it finishes its race
                if copies.states()[1 - n % 2][0].get("link_error") == "1":
                    # the game's error screen, which waits for TEST: out by the menu as well
                    if not lost and n // 2 % 2 == 0:
                        # the one that left plays again meanwhile, and its
                        # connection comes in under the error screen
                        copies.cs[n % 2].send("coin")
                        copies.cs[0].send("wait 600")
                        copies.cs[n % 2].send(args.out)
                    lost = True
                    copies.cs[1 - n % 2].send(args.out)
                if all(s.get("link_error") == "0" and s.get("flow") == "3" and s.get("scene") == "2" for s, _ in copies.states()):
                    back = time.time() - began
                    break
            if not copies.alive():
                failed.append(f"offset {offset} ({where}): " + crashed(copies))
                break
            if back is None:
                failed.append(f"offset {offset} ({where}): not back in the attract loop: " + "; ".join(t for _, t in copies.states()))
                break
            say(f"offset {offset}: copy {n % 2 + 1} left at {where[n % 2]}, the other at {where[1 - n % 2]}{', linked' if linked else ''}{', which showed the link error and left the same way' if lost else ''}; both in the attract loop after {back:.0f} s")
            copies.all("autodrive off")
            copies.all("release all")
            copies.cs[0].send("wait 300")
    finally:
        copies.close()
    for f in failed:
        say("FAIL", f)
    say("FAILED" if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
