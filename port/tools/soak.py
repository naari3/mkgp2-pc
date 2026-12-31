#!/usr/bin/env python3
"""Plays on and on in the same running game and watches what it uses
(docs/port/soak.md).

    python3 port/tools/soak.py --iso ISO [--exe EXE] [--plays 40] [--seed 1]
    python3 port/tools/soak.py --iso ISO --what race,card,test,leave,wait

Two linked copies (one with --copies 1). A play, chosen from --seed:

    race     a race without a card, to the goal and back to the title
    card     the same with the copy's card put in; the first card play buys
             the card (a second coin), and every card play has to write it
             with one play less left (REMAIN, docs/port/census.md 97)
    new      the same, with a second coin and no card: the game sells one
    versus   both copies race each other
    leave    a race left through the way of the Esc menu's "Title"
    select   the selection screens left the same way
    test     the test menu, a few of its pages
    join     one copy leaves the test menu for the title, then all of them
             meet in the network entry screen and leave the selection after it
    wait     nobody plays: the attract loop
    course   only when asked for by --what: the next of the 55 courses in
             turn, left some time after the start (writes the game's choice:
             needs a window or the sanitizer build)

After every play, back at the title, `usage` of the control port is asked
(address space and its largest hole, private memory, the game's heap,
threads, handles), and in the races too. At the end: the first and second
half of the run against each other, for every number and copy. What grows by
the same amount per play in both halves is never given back.
"""
import argparse
import os
import random
import re
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import extra_plays  # noqa: E402
import sanitize_play  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "docs", "wip", "notes", "card"))
import mkgp2card  # noqa: E402
from sync_smoke import Copies, crashed, say, status  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
MB = 1048576.0
SHOWN = [("space_used", MB), ("space_largest", MB), ("private", MB), ("regions", 1), ("threads", 1), ("handles", 1),
         ("heap_used", 1024.0), ("heap_largest", 1024.0), ("heap_blocks", 1), ("heap_holes", 1)]
WHAT = {"race": 3, "card": 3, "new": 1, "versus": 3, "leave": 4, "select": 2, "test": 2, "join": 2, "wait": 1}


def card_remain(path):
    """REMAIN of a card file (the field tables of docs/wip/notes/card/mkgp2card.py); None without one."""
    if not os.path.exists(path):
        return None
    buf = open(path, "rb").read()
    return mkgp2card.get(buf, mkgp2card.layout(mkgp2card.SCHEMAS["v2"]), "REMAIN")


def usage(c):
    return {k: int(v) for k, v in re.findall(r"(\w+) (\d+)", " ".join(c.send("usage")[1]))}


class Soak:
    def __init__(self, args):
        self.args = args
        os.makedirs(args.work, exist_ok=True)
        # an empty slot: the first card play buys the card in the game, as a player does (a card made
        # outside, with no plays left, was refused and never written)
        self.c = Copies(args, "soak", args.copies, args.copies > 1, cards={k: None for k in range(args.copies)})
        self.n = args.copies
        self.at_title = [[] for _ in range(self.n)]
        self.in_race = [[] for _ in range(self.n)]
        self.plays = []
        self.courses, self.next = sanitize_play.plays(["gp"]), 0

    def state(self, k):
        return status(self.c.cs[k])[0]

    def send(self, k, *cmds):
        for cmd in cmds:
            ok, _, why = self.c.cs[k].send(cmd)
            if not ok:
                raise RuntimeError("copy %d: %s: %s" % (k + 1, cmd, why))

    def title(self, k):
        s = self.state(k)
        return s.get("flow") == "3" and s.get("scene") == "2"

    def drive(self, who, until, seconds):
        """Presses the button in copies `who` until until(k, state) holds for each."""
        left, raced, end = set(who), set(), time.time() + seconds
        while left:
            if time.time() > end:
                raise RuntimeError("no way on: " + "; ".join("copy %d %s" % (k + 1, self.state(k)) for k in sorted(left)))
            for k in sorted(left):
                s = self.state(k)
                if until(k, s, k in raced):
                    left.discard(k)
                elif s.get("link_error") == "1":
                    self.send(k, "flow=3,0")
                elif s.get("flow") == "4" and s.get("race_started") == "1":
                    if k not in raced:
                        raced.add(k)
                        self.send(k, "autodrive on")
                        self.in_race[k].append(usage(self.c.cs[k]))
                    time.sleep(0.1)
                    self.send(k, "wait 60")
                else:
                    if self.args.varied and s.get("flow") == "3" and s.get("scene") != "2":
                        self.send(k, *["press right 4", "wait 12"] * self.random.randrange(4))
                    self.send(k, "press item 4", "wait 40")

    def back(self, k, s, raced):
        return raced and s.get("flow") == "3" and s.get("scene") == "2"

    def play(self, what, k, r):
        limit = self.args.limit
        who = [k]
        if what == "versus":
            who = list(range(self.n))
        if what in ("race", "card", "new", "versus"):
            card = os.path.join(self.c.dirs[k], "card.bin")
            buy = what == "new" or (what == "card" and not os.path.exists(card))
            for i in who:
                self.send(i, "coin")
            if buy:
                self.send(k, "wait 20", "coin")    # the new card's price
            elif what == "card":
                self.send(k, "wait 60", "card")
            log = os.path.join(self.c.dirs[k], "log.txt")
            mark = os.path.getsize(log)
            before = card_remain(card) if what == "card" and not buy else None
            self.drive(who, self.back, limit)
            if what == "card" or buy:
                with open(log, errors="replace") as f:
                    f.seek(mark)
                    written = "card: written" in f.read()
                after = card_remain(card)
                if not written or after is None or (before is not None and after >= before and before > 0):
                    raise RuntimeError("copy %d: the card was not written as a play (written %s, REMAIN %s -> %s)"
                                       % (k + 1, written, before, after))
        elif what == "leave":
            self.send(k, "coin")
            self.drive([k], lambda i, s, raced: s.get("flow") == "4", limit)
            self.send(k, "wait %d" % r.choice((2, 60, 300, 900, 2000)), "flow=3,0")
        elif what == "course":
            _, _, cup, rnd, (long_round, variant, reverse) = self.courses[self.next % len(self.courses)]
            self.next += 1
            choice = {"g_cupId": cup, "g_roundIndex": rnd, "g_longRoundFlag": long_round, "g_courseVariantIdx": variant,
                      "g_reverseRoundFlag": reverse}

            def chosen(i, s, raced):
                if s.get("scene") == "37":
                    self.send(k, *["w32 %s %d" % c for c in choice.items()])
                return s.get("flow") == "4" and s.get("race_started") == "1"
            self.send(k, "coin")
            self.drive([k], chosen, limit)
            self.send(k, "autodrive on")
            self.in_race[k].append(usage(self.c.cs[k]))
            self.send(k, "wait %d" % r.choice((300, 900, 1500)), "flow=3,0")
        elif what == "select":
            self.send(k, "coin")
            scene = r.choice(("9", "11", "13", "19", "21", "27"))
            self.drive([k], lambda i, s, raced: s.get("scene") == scene or s.get("flow") == "4", limit)
            self.send(k, "flow=3,0")
        elif what == "join":
            self.send(k, "flow=12,0", "wait 200")
            for i in range(self.n):
                self.send(i, "flow=3,0", "wait 300", "coin")
            end, scenes = time.time() + 40, []
            while not scenes or any(s in ("2", "7", "8") for s in scenes):
                if time.time() > end:
                    raise RuntimeError("the entry screen does not close: scenes %s" % scenes)
                scenes = [self.state(i).get("scene") for i in range(self.n)]
                for i, s in enumerate(scenes):
                    if s in ("2", "7"):
                        self.send(i, "wait 200", "press item 4", "wait 30")
            hosts = [self.state(i).get("host") for i in range(self.n)]
            if hosts.count("1") != 1:    # exactly one leads a linked game, none when each went on alone
                raise RuntimeError("the copies did not meet in the entry screen: host %s" % hosts)
            for i in range(self.n):
                self.send(i, "flow=3,0")
        elif what == "test":
            self.send(k, "flow=12,0", "wait 200")
            # not the entry EXIT, where the cursor starts: it starts the game anew
            for key in ["service"] * r.randrange(1, 7) + ["test"] + ["service"] * r.randrange(4) + ["test"]:
                self.send(k, "press %s 4" % key, "wait 40")
            self.send(k, "flow=3,0")
        else:
            self.send(k, "wait 6000")
        # the attract loop goes round by itself; a credit left would keep the next play out of step
        end = time.time() + limit
        self.send(k, "wait 200")
        left = set(range(self.n))   # (each on its own: the attract loop goes on to other screens)
        while left:
            if time.time() > end:
                raise RuntimeError("not back at the title: %s" % [self.state(i) for i in range(self.n)])
            for i in sorted(left):
                if self.title(i):
                    left.discard(i)
                else:
                    self.send(i, "wait 60")
        for i in range(self.n):
            self.send(i, "autodrive off", "release all")

    def run(self):
        r = self.random = random.Random(self.args.seed)
        names = self.args.what.split(",") if self.args.what else [w for w in WHAT if self.n > 1 or w not in ("versus", "join")]
        for c in self.c.cs:
            c.send("wait 600")
        began = time.time()
        for n in range(self.args.plays):
            what, k = r.choices(names, [WHAT.get(w, 1) for w in names])[0], r.randrange(self.n)
            at = time.time()
            self.play(what, k, r)
            self.plays.append(what)
            line = []
            for i in range(self.n):    # the attract loop anew: always the same moment of it
                self.send(i, "flow=3,0")
            for i in range(self.n):
                self.send(i, "wait 400")
            for i, c in enumerate(self.c.cs):
                u = usage(c)
                u["at"] = time.time() - began
                self.at_title[i].append(u)
                line.append("used %.0f hole %.0f private %.0f heap %.0fK/%d thr %d hnd %d" % (
                    u["space_used"] / MB, u["space_largest"] / MB, u["private"] / MB, u["heap_used"] / 1024, u["heap_holes"], u["threads"], u["handles"]))
            say("%3d %-6s copy %d %4.0f s | %s" % (n + 1, what, k + 1, time.time() - at, " | ".join(line)))

    def report(self):
        for title, rows in (("back at the title", self.at_title), ("at the start of a race", self.in_race)):
            for i, us in enumerate(rows):
                if len(us) < 8:
                    continue
                us = us[2:]    # what is loaded once
                h = len(us) // 2
                say("copy %d, %s (%d samples): median of the first half, of the second, most, least" % (i + 1, title, len(us)))
                for name, unit in SHOWN:
                    v = [u[name] / unit for u in us]
                    say("  %-14s %9.0f %9.0f %9.0f %9.0f" % (name, statistics.median(v[:h]), statistics.median(v[h:]), max(v), min(v)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "soak"))
    ap.add_argument("--copies", type=int, default=2)
    ap.add_argument("--plays", type=int, default=40)
    ap.add_argument("--what", help="only these, with commas between")
    ap.add_argument("--varied", action="store_true", help="another class, character and cup each time (else always the first)")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--limit", type=float, default=300, help="seconds a play may take")
    ap.add_argument("--control", type=int, default=28100)
    ap.add_argument("--link-port", type=int, default=31000)
    ap.add_argument("--realtime", action="store_true")
    args = ap.parse_args()
    args.work = os.path.abspath(args.work)
    s = Soak(args)
    result = "PASS"
    try:
        s.run()
    except Exception as e:
        time.sleep(2)
        result = "FAILED after %d plays: %s" % (len(s.plays), crashed(s.c) or e)
    finally:
        s.c.close()
    s.report()
    say(result)
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
