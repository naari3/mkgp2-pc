#!/usr/bin/env python3
"""Random input in network versus games of 2 to 4 copies (docs/port/fuzz.md).

    python3 port/tools/fuzz_versus.py --iso ISO [--exe EXE] [--copies 2] [--rounds 6] [--seed 1]
    python3 port/tools/fuzz_versus.py --iso ISO [--exe EXE] --copies N --again WORK/SEED

A round: a coin in every copy (now and then one comes late or not at all),
then random input in each: item, cancel, wheel, pedals, coins, autodrive,
one screen back, the ways out of the Esc menu. How likely a copy leaves
differs from round to round; in some nobody does. Then the players calm
down: every copy drives by itself and presses the item button only. Now each
must get back to the attract loop, or show the game's link error, within
--calm frames; one that does neither HANGS. Copies with the link error leave
it by the menu. After the last round a plain game must start linked in all.

What was sent goes to inputs.txt: copy, its frame, command. --again sends the
same commands in the same order with the same gaps; the copies' own timing
is not the same twice, so a fault may need more than one try.
"""
import argparse
import os
import random
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from sync_smoke import Copies, crashed, say  # noqa: E402
import fuzz  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
WAYS = ["flow=3,0", "flow=3,0", "flow=3,1", "flow=3,2", "flow=3,3", "flow=4,-1", "back", "back"]


class Fault(Exception):
    pass


class Game:
    def __init__(self, args, name):
        self.args, self.n = args, args.copies
        self.c = Copies(args, name, self.n, True)
        self.dir = os.path.join(args.work, name)
        self.log = open(os.path.join(self.dir, "inputs.txt"), "w")
        self.frame = 0

    def send(self, k, cmd):
        self.log.write(f"{k} {self.frame} {cmd}\n")
        self.log.flush()
        try:
            ok, _, why = self.c.cs[k].send(cmd)
        except Exception as e:
            time.sleep(4)
            raise Fault("DIED: " + crashed(self.c) if not self.c.alive() else f"HANGS: copy {k + 1} gives no frame ({e})")
        if not ok and "refused" not in why:
            raise Fault(f"copy {k + 1}: {cmd}: {why}")

    def wait(self, frames):
        self.frame += frames
        try:
            self.c.cs[0].send(f"wait {frames}")
        except Exception as e:
            time.sleep(4)
            raise Fault("DIED: " + crashed(self.c) if not self.c.alive() else f"HANGS: copy 1 gives no frame ({e})")
        if not self.c.alive():
            time.sleep(4)
            raise Fault("DIED: " + crashed(self.c))

    def states(self):
        try:
            return [s for s, _ in self.c.states()]
        except Exception as e:
            time.sleep(4)
            raise Fault("DIED: " + crashed(self.c) if not self.c.alive() else f"HANGS: no answer ({e})")

    def where(self, st):
        return ", ".join(f"copy {k + 1} flow {s.get('flow')} scene {s.get('scene')} started {s.get('race_started')} "
                         f"ended {s.get('race_ended')} time {s.get('time')} error {s.get('link_error')}" for k, s in enumerate(st))

    def look(self, st):
        """What the round came to: screens, and the most karts of players seen in one race."""
        for k, s in enumerate(st):
            self.seen.add(s.get("flow") + ":" + s.get("scene"))
            if s.get("flow") == "4" and s.get("race_started") == "1" and self.linked < self.n:
                self.linked = max(self.linked, self.karts(k))

    def karts(self, k):
        return len([line for line in self.c.cs[k].send("karts")[1] if "node" in line])

    def enter(self):
        """Everybody to the entry screen; there the copies find each other by themselves."""
        self.wait(200)
        for _ in range(20):
            st = self.states()
            out = [k for k, s in enumerate(st) if s.get("flow") == "3" and s.get("scene") == "2"]
            if not out:
                break
            for k in out:   # coins were left: the title waits for the button
                self.send(k, "press item 4")
            self.wait(60)
        self.wait(1000)   # they try each other's ports one after the other

    def random_part(self, r):
        self.seen, self.linked = set(), 0
        coins = [r.choice([0, 0, 0, 0, 0, 100, 700, None]) for _ in range(self.n)]
        if r.random() < 0.75:
            coins = [0] * self.n
        leaves = [r.choice([0, 0, 0, 0.002, 0.01]) for _ in range(self.n)]
        if r.random() < 0.9:   # they wait for each other at the entry
            entered = coins.count(0)
            for k in range(self.n):
                if coins[k] == 0:
                    coins[k] = None
                    self.send(k, "coin")
            if entered == self.n:
                self.enter()
        began = self.frame
        until = self.frame + r.choice([900, 2000, 4000, 9000])
        while self.frame < until:
            for k in range(self.n):
                if coins[k] is not None and self.frame - began >= coins[k]:
                    coins[k] = None
                    self.send(k, "coin")
                    continue
                for _ in range(r.randrange(0, 3)):
                    what = r.random()
                    if what < 0.45:
                        cmd = f"press item {r.randrange(1, 8)}"
                    elif what < 0.60:
                        cmd = f"steer {r.uniform(-1, 1):.2f}"
                    elif what < 0.68:
                        cmd = f"press {r.choice(['left', 'right'])} {r.randrange(1, 30)}"
                    elif what < 0.76:
                        cmd = f"accel {r.choice([0, 0.5, 1, 1])}"
                    elif what < 0.80:
                        cmd = f"press brake {r.randrange(1, 60)}"
                    elif what < 0.85:
                        cmd = f"press cancel {r.randrange(1, 8)}"
                    elif what < 0.86:
                        cmd = "coin"
                    elif what < 0.94:
                        cmd = r.choice(["autodrive on", "autodrive on", "autodrive off"])
                    else:
                        continue
                    self.send(k, cmd)
                if r.random() < leaves[k]:
                    self.send(k, r.choice(WAYS))
            self.wait(r.choice([5, 10, 20, 40]))
            if r.random() < 0.05:
                self.look(self.states())

    def calm(self):
        """Every copy back in the attract loop, by itself or out of the link error."""
        errors = set()
        began = self.frame
        for k in range(self.n):
            self.send(k, "release all")
        still = 0
        shown = None
        while True:
            st = self.states()
            self.look(st)
            now = [(s.get("flow"), s.get("scene"), s.get("race_started"), s.get("race_ended"), s.get("link_error")) for s in st]
            if now != shown:
                shown = now
                self.log.write(f"# {self.frame} {self.where(st)}\n")
            for k, s in enumerate(st):
                if s.get("link_error") == "1":
                    errors.add(k + 1)
                    self.send(k, "flow=3,0")
                elif not (s.get("flow") == "3" and s.get("scene") == "2"):
                    self.send(k, "autodrive on")
                    # Not on the result and continue screens: with coins left
                    # that would be one more race, over and over.
                    if s.get("flow") != "13":
                        self.send(k, "press item 4")
            still = still + 1 if all(s.get("flow") == "3" and s.get("scene") == "2" and s.get("link_error") == "0" for s in st) else 0
            if still > 3:
                break
            if self.frame - began > self.args.calm:
                raise Fault("HANGS: " + self.where(st))
            self.wait(40)
        for k in range(self.n):
            self.send(k, "autodrive off")
        return errors

    def linked_game(self):
        for k in range(self.n):
            self.send(k, "coin")
        self.enter()
        for _ in range(150):
            for k in range(self.n):
                self.send(k, "press item 4")
            self.wait(40)
            st = self.states()
            if all(s.get("flow") == "4" and s.get("race_started") == "1" for s in st):
                break
        else:
            raise Fault("the last game does not start: " + self.where(st))
        karts = [self.karts(k) for k in range(self.n)]
        if karts != [self.n] * self.n:
            raise Fault(f"the last game is not linked: karts {karts}")

    def again(self, path):
        for line in open(path):
            if line.startswith("#"):
                continue
            k, at, cmd = line.rstrip("\n").split(" ", 2)
            if int(at) > self.frame:
                self.wait(int(at) - self.frame)
            self.send(int(k), cmd)
        self.calm()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "fuzz_versus"))
    ap.add_argument("--copies", type=int, default=2)
    ap.add_argument("--rounds", type=int, default=6)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--calm", type=int, default=30000, help="frames within which everybody must be back at the title")
    ap.add_argument("--control", type=int, default=29800, help="control ports from here on, plus ten times the seed")
    ap.add_argument("--link-port", type=int, default=30000, help="first link port, plus 200 times the seed")
    ap.add_argument("--realtime", action="store_true")
    ap.add_argument("--again", metavar="DIR")
    args = ap.parse_args()
    args.work = os.path.abspath(args.work)
    again = args.again and os.path.join(os.path.abspath(args.again), "inputs.txt")
    args.control += args.seed % 100 * 10
    args.link_port += args.seed % 100 * 200
    os.environ.setdefault("ASAN_OPTIONS", "halt_on_error=0:detect_leaks=0")
    os.environ.setdefault("UBSAN_OPTIONS", "print_stacktrace=1")
    began = time.time()
    name = str(args.seed) + ("_again" if again else "")
    game = Game(args, name)
    where = "the start"
    try:
        for c in game.c.cs:
            c.send("wait 600")
        if again:
            game.again(again)
        for n in range(0 if again else args.rounds):
            r = random.Random(args.seed * 1000 + n)
            where = f"round {n + 1}"
            game.random_part(r)
            where = f"round {n + 1}, calm"
            errors = game.calm()
            say(f"seed {args.seed} round {n + 1}: ok; {game.linked} linked at most; link error in copies {sorted(errors) or 'none'}; screens (flow:scene) {' '.join(sorted(game.seen))}")
        where = "the last game"
        game.linked_game()
        result = "PASS"
    except Fault as e:
        result = f"FAILED in {where}, frame {game.frame}: {e}"
    finally:
        game.c.close()
    known = [k.split("#")[0].strip() for k in open(fuzz.KNOWN)]
    for k, d in enumerate(game.c.dirs):
        for what, n in fuzz.reports(os.path.join(d, "log.txt")).items():
            if not any(x and x in what for x in known):
                print(f"new report, copy {k + 1}, {n} times: {what}")
    say(f"seed {args.seed}, {args.copies} copies: {result} ({time.time() - began:.0f} s)")
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
