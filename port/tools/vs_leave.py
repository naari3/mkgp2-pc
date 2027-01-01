#!/usr/bin/env python3
"""A linked versus with cards that one player leaves through the Esc menu,
and the versus after it (docs/port/leave_check.md, "With a card in a linked versus").

    python3 -I port/tools/vs_leave.py --iso ISO --card BASE [--places entry,select,...]

BASE as in vs_cards.py, which this stands on: two copies of the no-graphics
build at real time, a card in each. For every place one copy (by turns the
first and the second) goes to the title with `flow=3,0`, as the menu does:

    entry    5 s after the cards, still held at the slot
    card     its card has just been taken in
    select   at the character selection, linked
    load     the race is being loaded
    race     10 s after the start
    goal     its own kart is at the goal, the results not yet on
    result   on the result screen
    late     10 s of presses into the result screens

The other copy plays on or gets the link error screen and leaves that the
same way. Then both cards must be out of the units (every card taken in was
given back or ejected), both files whole (checksum, version), without a
half-written file beside them, never gone back, and the card of the one that left
no further than one game. Then a whole race is run and checked as in vs_cards.py: the
copies must link, agree on the ranks, and each card count that one game.
"""
import argparse
import glob
import os
import re
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import card_life  # noqa: E402
import link_soak  # noqa: E402
import vs_cards  # noqa: E402
from link_soak import say  # noqa: E402

PLACES = ("entry", "card", "select", "load", "race", "goal", "result", "late")


class Leave(vs_cards.Cards):
    def wait_for(self, what, ks, test, press=True, seconds=300):
        end = time.time() + seconds
        while not test():
            if time.time() > end:
                raise RuntimeError(f"no {what}: " + "; ".join(f"copy {k + 1} {self.st(k)}" for k in ks))
            for k in ks:
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ENDED, see {self.logs[k]}")
                if press:
                    self.cs[k].send("press item 4")
            self.cs[ks[0]].send("wait 30")

    def go(self, place, who):
        """Both into a game, up to the place. Returns where each copy stood."""
        both = range(self.n)
        for k in both:
            self.cs[k].send("coin")
            time.sleep(1)
        for k in both:
            self.cs[k].send("wait 30")
            self.cs[k].send("card")
        if place == "entry":
            time.sleep(5)
            return
        if place == "card":
            took = self.units()[who][0]
            self.wait_for("card taken in", both, lambda: self.units()[who][0] > took)
            return
        for k in both:
            self.cs[k].send("wait 600")

        def st(k, **want):
            s = self.st(k)
            return all(s.get(a) == b for a, b in want.items())
        if place == "select":
            self.wait_for("selection screen", both, lambda: all(self.st(k).get("scene") in ("25", "33", "39") for k in both))
            return
        self.wait_for("race", both, lambda: all(st(k, flow="4") for k in both))
        if place == "load":
            return
        self.wait_for("start", both, lambda: all(st(k, race_started="1") for k in both), press=False)
        karts = [len([1 for t in self.cs[k].send("karts")[1] if "node" in t]) for k in both]
        if karts != [self.n] * self.n:
            raise RuntimeError(f"the race is not linked: karts {karts}")
        for k in both:
            self.cs[k].send("autodrive on")
        if place == "race":
            time.sleep(10)
            return
        self.wait_for("goal", both, lambda: st(who, race_ended="1"), press=False, seconds=self.args.limit)
        if place == "goal":
            return
        self.wait_for("result screen", [who], lambda: st(who, flow="13"))
        if place == "late":
            for _ in range(10):
                self.cs[who].send("press item 4")
                self.cs[who].send("wait 56")

    def units(self):
        """Per copy, how many cards went in and came out."""
        out = []
        for k in range(self.n):
            text = open(self.logs[k], errors="replace").read()
            out.append((len(re.findall(r"^card: taken in", text, re.M)),
                        len(re.findall(r"^card: (?:given back|ejected card taken out)", text, re.M)),
                        len(re.findall(r"^card: written to", text, re.M))))
        return out

    def leave(self, place, who):
        before, units = [card_life.decode(self.card(k)) for k in range(self.n)], self.units()
        self.go(place, who)
        where = [f"flow {s.get('flow')} scene {s.get('scene')}" for s in map(self.st, range(self.n))]
        self.cs[who].send("flow=3,0")
        self.cs[who].send("wait 120")
        gave = self.units()[who]
        self.to_title(range(self.n), self.args.limit)
        for k in range(self.n):
            self.cs[k].send("autodrive off")
            self.cs[k].send("release all")
            self.cs[k].send("wait 300")
        bad = []
        after = [card_life.decode(self.card(k)) for k in range(self.n)]
        now = self.units()
        if gave[0] != gave[1]:
            bad.append(f"copy {who + 1} still has a card in the unit at the title")
        for k in range(self.n):
            a, b = after[k], before[k]
            tag = f"card {k + 1}{' (left)' if k == who else ''}"
            if now[k][0] != now[k][1]:
                bad.append(f"{tag}: {now[k][0]} taken in, {now[k][1]} came out")
            if a is None or not a["_valid"] or a["VERSION"] != 2:
                bad.append(f"{tag}: not a valid version 2 card")
                continue
            odd = [f for f in glob.glob(self.card(k) + ".*") if not f.endswith(".lock")]
            if odd:
                bad.append(f"{tag}: left beside it: {[os.path.basename(f) for f in odd]}")
            changed = ", ".join(f"{x} {b[x]} -> {a[x]}" for x in a if not x.startswith("_") and a[x] != b.get(x))
            games = (a["WINS"] + a["LOSE"]) - (b["WINS"] + b["LOSE"])
            if not 0 <= b["REMAIN"] - a["REMAIN"] <= 1 or not 0 <= games <= 1 or a["WINS"] < b["WINS"] or a["LOSE"] < b["LOSE"]:
                bad.append(f"{tag}: {changed}")
            say(f"      {tag}: {now[k][0] - units[k][0]} taken in, {now[k][2] - units[k][2]} written; {changed or 'as it was'}")
        return where, bad

    def run(self):
        self.prepare()
        for k in range(self.n):
            self.start(k)
        self.to_title(range(self.n), 120)
        failed = 0
        for num, place in enumerate(self.args.places.split(",")):
            who = (num + self.args.seed) % 2
            where, bad = self.leave(place, who)
            say(f"{'BAD ' if bad else '    '}{place}: copy {who + 1} left at {where[who]}, the other at {where[1 - who]}")
            for again in range(3):
                before = [card_life.decode(self.card(k)) for k in range(self.n)]
                ok, line = self.race(num, False)
                time.sleep(2)
                if ok or "NOT TOGETHER" not in line:
                    break
                say(f"    {line}; the race is run again")
            after = [card_life.decode(self.card(k)) for k in range(self.n)]
            worse, notes = self.check(num, before, after, list(range(self.n)), self.own_ranks())
            say(("    " if ok else "BAD ") + "then " + line)
            for n in notes:
                say("      " + n)
            for b in bad + worse:
                say("   BAD " + b)
            failed += len(bad) + len(worse) + (not ok)
        return failed


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(link_soak.ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--card", dest="base", required=True, help="a version 2 card the game wrote")
    ap.add_argument("--places", default=",".join(PLACES))
    ap.add_argument("--seed", type=int, default=0, help="1: the second copy leaves first")
    ap.add_argument("--work", default=os.path.join(link_soak.ROOT, "build", "vs_leave"))
    ap.add_argument("--link-port", type=int, default=29480)
    ap.add_argument("--control", type=int, default=29891)
    ap.add_argument("--limit", type=float, default=420)
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    if set(args.places.split(",")) - set(PLACES):
        ap.error("places: " + ", ".join(PLACES))
    # what link_soak's Soak reads
    args.copies, args.card = 2, True
    args.room = args.gfx = args.same_folder = args.arcade = False
    args.hires, args.set, args.items, args.fast = None, [], None, []
    args.rtt = args.jitter = args.loss = 0
    args.work = os.path.abspath(args.work)
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    s = Leave(args)
    try:
        failed = s.run()
        result = "PASS" if failed == 0 else f"{failed} problems"
    except Exception as e:
        result = f"FAILED: {e}"
    finally:
        s.close()
    say(result)
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
