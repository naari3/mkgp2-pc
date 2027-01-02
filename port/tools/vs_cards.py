#!/usr/bin/env python3
"""Linked versus with a card in every copy: after each race every card file
is read back and checked against the race (docs/port/behavior_check.md,
"Three and four linked copies").

    python3 -I port/tools/vs_cards.py --iso ISO --card BASE [--copies 4] [--races 3]

BASE is a card of this game that the game wrote (card_life.py or
extra_plays.py buy one; card files stay in --work, never in the
repository). Each copy gets its own copy of it with other WINS, LOSE and
COIN_MILAGE, so that a card carrying another cabinet's numbers shows.

The races are link_soak.py's (the no-graphics build at MKGP2PC_HZ=60, every
kart on autodrive, all copies must agree on ranks and laps). After --races
plain races comes one in which one copy is killed 15 to 60 s after the
start (the others get the link error screen), then one more plain race
with the killed copy started again. After each race, per card:

  the file           valid checksum, version 2
  REMAIN             one less for a race played (not for a copy killed
                     before its card was written)
  WINS, LOSE         the copy that finished first (own rank 0) one more
                     win, every other copy one more loss (clRankLog::
                     HandleRaceResult, up to 999); no change without a race
  the rest           this card's own numbers, not another cabinet's

Exit status 0 when every check held.
"""
import argparse
import os
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import card_life  # noqa: E402
import link_soak  # noqa: E402
import veteran_card  # noqa: E402
from link_conditions import karts  # noqa: E402

say = link_soak.say
KEYS = ("REMAIN", "WINS", "LOSE", "COIN_MILAGE_TAG", "PLAYCOUNT-TAG")


class Cards(link_soak.Soak):
    def card(self, k):
        return os.path.join(self.args.work, f"cab{k + 1}", "card.bin")

    def prepare(self):
        for k in range(self.n):
            os.makedirs(os.path.dirname(self.card(k)), exist_ok=True)
            veteran_card.write(self.args.base, self.card(k), None,
                               ["WINS=%d" % (10 * (k + 1)), "LOSE=%d" % (k + 1), "COIN_MILAGE_TAG=%d" % (1000 * (k + 1))])
        return [card_life.decode(self.card(k)) for k in range(self.n)]

    def to_title(self, ks, seconds):
        """link_soak's, with the item button through the result and card
        screens (with a card the game waits there for a press)."""
        end, left = time.time() + seconds, set(ks)
        while left:
            if time.time() > end:
                raise RuntimeError("not back at the title: " + "; ".join(f"copy {k + 1} {self.st(k)}" for k in sorted(left)))
            for k in sorted(left):
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ENDED (exit {self.procs[k].returncode}), see {self.logs[k]}")
                s = self.st(k)
                if s.get("link_error") == "1":
                    self.cs[k].send("flow=3,0")
                if s.get("flow") == "3" and s.get("scene") == "2":
                    left.discard(k)
                elif s.get("flow") == "4" and s.get("race_ended") != "1":
                    self.cs[k].send("wait 60")
                else:
                    self.cs[k].send("press item 4")
                    self.cs[k].send("wait 40")

    def own_ranks(self):
        """Each copy's own kart's rank as that copy saw it at the goal."""
        out = {}
        for k in range(self.n):
            v = self.last_held.get(k) or {}
            own = [rk for (lp, rk, t, o) in v.values() if o]
            out[k] = own[0] if own else None
        return out

    def race(self, num, drop):
        self.last_held = {}
        real = karts

        def spy(c):
            v = real(c)
            k = self.cs.index(c) if c in self.cs else None
            if v and k is not None:
                self.last_held[k] = v
            return v
        link_soak.karts = spy
        try:
            return super().race(num, drop)
        finally:
            link_soak.karts = real

    def check(self, num, before, after, played, ranks):
        bad, notes = [], []
        for k in range(self.n):
            b, a = before[k], after[k]
            tag = f"card {k + 1}"
            if a is None or not a["_valid"] or a["VERSION"] != 2:
                bad.append(f"{tag}: not a valid version 2 card")
                continue
            if k not in played:
                if any(a[x] != b[x] for x in KEYS):
                    notes.append(f"{tag} (copy killed): " + ", ".join(f"{x} {b[x]} -> {a[x]}" for x in KEYS if a[x] != b[x]))
                else:
                    notes.append(f"{tag} (copy killed): unchanged")
                continue
            if b["REMAIN"] - a["REMAIN"] != 1:
                bad.append(f"{tag}: REMAIN {b['REMAIN']} -> {a['REMAIN']}")
            rank = ranks.get(k)
            if rank is None:
                if (a["WINS"], a["LOSE"]) != (b["WINS"], b["LOSE"]):
                    notes.append(f"{tag}: no finish seen; WINS {b['WINS']} -> {a['WINS']}, LOSE {b['LOSE']} -> {a['LOSE']}")
            else:
                want = (b["WINS"] + 1, b["LOSE"]) if rank == 0 else (b["WINS"], b["LOSE"] + 1)
                if (a["WINS"], a["LOSE"]) != want:
                    bad.append(f"{tag}: rank {rank + 1}, WINS {b['WINS']} -> {a['WINS']}, LOSE {b['LOSE']} -> {a['LOSE']}")
            # another cabinet's numbers on this card
            for j in range(self.n):
                if j != k and a["COIN_MILAGE_TAG"] // 1000 == j + 1 and b["COIN_MILAGE_TAG"] // 1000 == k + 1:
                    bad.append(f"{tag}: COIN_MILAGE {a['COIN_MILAGE_TAG']} looks like card {j + 1}'s")
        winners = [k for k in played if ranks.get(k) == 0]
        notes.append("ranks " + " ".join(f"{k + 1}:{'-' if ranks.get(k) is None else ranks[k] + 1}" for k in range(self.n))
                     + "; cards " + " | ".join(f"{k + 1}: W{after[k]['WINS']} L{after[k]['LOSE']} R{after[k]['REMAIN']} "
                                               f"C{after[k]['COIN_MILAGE_TAG']}" for k in range(self.n) if after[k]))
        if len(winners) > 1:
            bad.append(f"more than one copy finished first: {[k + 1 for k in winners]}")
        return bad, notes

    def run(self):
        import random
        self.random = random.Random(self.args.seed)
        before = self.prepare()
        for k in range(self.n):
            self.start(k)
        self.to_title(range(self.n), 120)
        plan = ["race"] * self.args.races + ["drop", "race"]
        failed = retries = 0
        for num, what in enumerate(plan, 1):
            dropped_before = set()
            procs = list(self.procs)
            ok, line = self.race(num, what == "drop")
            if what == "drop":
                dropped_before = {k for k in range(self.n) if self.procs[k] is not procs[k]}
            time.sleep(2)
            after = [card_life.decode(self.card(k)) for k in range(self.n)]
            if not ok and "NOT TOGETHER" in line and what != "drop" and retries < 3:
                # the copies split into two games: each card counted a game of
                # its own, which is not what is checked here; run it again
                say("    " + line + "; cards not checked, the race is run again")
                plan.append(what)
                retries += 1
                before = after
                continue
            say(("    " if ok else "BAD ") + line + (" [drop]" if what == "drop" else ""))
            played = [k for k in range(self.n) if k not in dropped_before]
            ranks = self.own_ranks() if what != "drop" else {}
            bad, notes = self.check(num, before, after, played, ranks) if what != "drop" else self.check_drop(before, after, dropped_before)
            for n in notes:
                say("      " + n)
            for b in bad:
                say("   BAD " + b)
            failed += (not ok) + len(bad)
            before = after
        return failed

    def check_drop(self, before, after, dropped):
        """A race left by one copy: the others saw the link error screen. No card
        may be broken; what each one counts is noted."""
        bad, notes = [], []
        for k in range(self.n):
            b, a = before[k], after[k]
            if a is None or not a["_valid"] or a["VERSION"] != 2:
                bad.append(f"card {k + 1}: not a valid version 2 card after the drop")
                continue
            ch = ", ".join(f"{x} {b[x]} -> {a[x]}" for x in KEYS if a[x] != b[x]) or "unchanged"
            notes.append(f"card {k + 1}{' (the copy that was killed)' if k in dropped else ''}: {ch}")
            if a["REMAIN"] > b["REMAIN"] or a["WINS"] < b["WINS"] or a["LOSE"] < b["LOSE"]:
                bad.append(f"card {k + 1}: went back ({ch})")
        return bad, notes


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(link_soak.ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--card", dest="base", required=True, help="a version 2 card the game wrote")
    ap.add_argument("--copies", type=int, default=4, choices=[2, 3, 4])
    ap.add_argument("--races", type=int, default=3, help="plain races before the one with a drop")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--work", default=os.path.join(link_soak.ROOT, "build", "vs_cards"))
    ap.add_argument("--link-port", type=int, default=29470)
    ap.add_argument("--control", type=int, default=29871)
    ap.add_argument("--limit", type=float, default=420)
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    # what link_soak's Soak reads
    args.room = args.gfx = args.same_folder = False
    args.hires, args.set, args.items = None, [], None
    args.rtt = args.jitter = args.loss = 0
    args.card = True
    args.arcade, args.fast = False, []
    if not hasattr(args, "wait"):
        args.wait = 180
    args.work = os.path.abspath(args.work)
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    s = Cards(args)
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
