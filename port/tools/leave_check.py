#!/usr/bin/env python3
"""What a play left through the Esc menu leaves behind (docs/port/leave_check.md).

    python3 port/tools/leave_check.py --iso ISO --record KIND
    python3 port/tools/leave_check.py --iso ISO --what KIND [--part 0/3] [--every 1200] [--row title]

The cabinet has no way out of a play but its end, so the game's own clean-up
sits on that road (clGameOver's destructor, the result screens). The port's
menu cuts a play anywhere. --record plays one kind to its own end and keeps
what all of the game's own static variables held, standing at the title and
at the start of the race of a next play, before and after it (a file in
--work; record every kind first, several at once with other --control).
--what then leaves plays of a kind at every screen of it and every so many
frames (five times as far apart in a race), and compares the variables at the same two places with all that was
recorded. A word that held none of those values is listed by its variable
with the places it was left from. Linux, the no-graphics build
(link_census.py ... --link); memory is read through /proc.

Kinds: plain (one coin), buy (a card bought), card (that card used), cont
(coins enough, the next race wanted), ta (time attack), cup (the Rainbow
cup's round 4: prizes, challenge, staff roll), demo (the attract loop),
test (the test menu). Rows of the menu: title, class, character, cup, list,
restart (the last five are followed by a while there, then the title).
"""
import argparse
import bisect
import glob
import hashlib
import os
import pickle
import random
import re
import shutil
import signal
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from reach_check import CUP_ROW, course_table  # noqa: E402
from sync_smoke import Copies, crashed, say, status  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
ROWS = {"title": "flow=3,0", "class": "flow=3,1", "cup": "flow=3,2", "character": "flow=3,3", "restart": "flow=4,-1",
        "list": "flow=-4,-1"}
COINS = {"plain": 1, "buy": 2, "card": 1, "cont": 2, "ta": 1, "cup": 1, "demo": 0, "test": 0}
# counters, clocks and records that go on whatever the player does
NOISE = re.compile(r"^(g_backup|g_play[sS]tat|s_stats|Coin$|g_rand|.*[sS]eed)")


class Variables:
    """The static data of the objects compiled from the game's own sources."""

    def __init__(self, exe, pid):
        mine = set()
        objs = glob.glob(os.path.join(ROOT, "build", "pc-census", "src__game__*.o"))
        out = subprocess.run(["nm", "--defined-only", "-A"] + objs, capture_output=True, text=True).stdout
        for line in out.splitlines():
            f = line.split()
            if len(f) >= 3 and f[-2] in "bBdDCV":
                mine.add(f[-1])
        self.syms = []
        for line in subprocess.run(["nm", "--defined-only", "-S", exe], capture_output=True, text=True).stdout.splitlines():
            f = line.split()
            if len(f) == 4 and f[2] in "bBdDV" and f[3] in mine and not f[3].startswith("_ZT"):
                self.syms.append((int(f[0], 16), int(f[1], 16), f[3]))
        self.syms = sorted(set(self.syms))
        self.pid = pid
        self.exe_end = max(a + n for a, n, _ in self.syms)
        self.at = [a for a, _, _ in self.syms]

    def copy(self):
        lo, hi = self.at[0] & ~3, self.exe_end + 3 & ~3
        with open("/proc/%d/mem" % self.pid, "rb", 0) as mem:
            mem.seek(lo)
            data = mem.read(hi - lo)
        return struct.unpack("<%dI" % (len(data) // 4), data)

    def name(self, i):
        x = (self.at[0] & ~3) + i * 4
        j = bisect.bisect(self.at, x + 3) - 1
        if j < 0:
            return None
        a, n, s = self.syms[j]
        return (s, x - a) if x < a + n else None


def build_of(exe):
    """The variables move with every build, and so what was recorded counts for one build."""
    with open(exe, "rb") as f:
        return hashlib.sha1(f.read()).hexdigest()


class Known:
    """Every value each word was seen with at one of the two places."""

    def __init__(self, v):
        self.v, self.sets = v, None

    def add(self, words):
        if self.sets is None:
            self.sets = [{w} for w in words]
            return
        for s, w in zip(self.sets, words):
            s.add(w)

    def differs(self, words):
        out = []
        for i, (s, w) in enumerate(zip(self.sets, words)):
            if w in s or len(s) > 4:
                continue
            if w > self.v.exe_end and any(x > self.v.exe_end and x < 0xFFFF0000 for x in s) and w < 0xFFFF0000:
                f = [struct.unpack("<f", struct.pack("<I", x))[0] for x in (w, *s)]
                if not all(x == x and 1e-6 < abs(x) < 1e7 for x in f):    # a place in the heap each time
                    continue
            n = self.v.name(i)
            if n and not NOISE.match(n[0]):
                out.append((n, w, sorted(s)))
        return out


class Player:
    def __init__(self, args):
        self.args, self.r = args, random.Random(args.seed)
        self.c = Copies(args, "copy%d" % args.control, 1, False, cards={0: None})
        self.card = os.path.join(self.c.dirs[0], "card.bin")
        self.v = Variables(args.exe, self.c.procs[0].pid)

    def send(self, *cmds):
        for cmd in cmds:
            ok, lines, why = self.c.cs[0].send(cmd)
            if not ok:
                raise RuntimeError("%s: %s" % (cmd, why))
        return lines

    def state(self):
        return status(self.c.cs[0])[0]

    def title(self, leave):
        """To the title, `leave` asking for it or the game going there by itself."""
        self.send("autodrive off", "release all")
        if leave:
            self.send("flow=3,0")
        end = time.time() + 120
        while True:
            self.send("wait 4")
            s = self.state()
            if s.get("flow") == "3" and s.get("scene") == "2":
                break
            if time.time() > end:
                raise RuntimeError("not at the title: %s" % s)
        self.send("wait 200")

    def copy(self):
        os.kill(self.v.pid, signal.SIGSTOP)
        try:
            return self.v.copy()
        finally:
            os.kill(self.v.pid, signal.SIGCONT)

    def begin(self, kind):
        """One play's coins and card; what is left of older coins goes."""
        coin = int(self.send("sym Coin")[0].split()[-1], 16)
        self.send("w32 %#x 0" % (coin + 0x20), "w32 %#x 0" % (coin + 0x24))    # CoinState.slot[0]: credit, coin
        if kind != "card" and os.path.exists(self.card):
            os.rename(self.card, self.card + ".kept")
        if kind == "card":
            shutil.copy(self.card + ".played", self.card)
        for _ in range(COINS[kind]):
            self.send("coin", "wait 20")
        if kind == "card":
            self.send("wait 40", "card")
        if kind == "test":
            self.send("flow=12,0", "wait 200")
        self.raced = self.picked = False
        self.route = []
        self.races = 0
        self.from_ = int(self.state()["retrace"])

    def step(self, kind, s):
        """Goes on a little with a play of this kind."""
        scene, flow = s.get("scene"), s.get("flow")
        if kind == "demo":
            self.send("wait 40")
        elif kind == "test":
            self.send("press %s 4" % self.r.choice(("service", "service", "test")), "wait 30")
        elif flow == "4" and s.get("race_started") == "1" and s.get("race_ended") == "0":
            if not self.raced:
                self.raced = True
                self.races += 1
                self.send("autodrive on")
            self.send("wait 40")
        else:
            if flow != "4" or s.get("race_ended") == "1":
                self.raced = self.raced and flow == "4"
            if kind == "cont" and self.races == 1 and s.get("race_ended") == "1" and not self.picked:
                self.picked = True
                self.send("coin", "wait 20", "coin")
            if kind == "cup" and flow == "3" and scene == "37":
                lng, var, rev = course_table()[CUP_ROW[6]][3]
                for n, x in (("g_cupId", 6), ("g_roundIndex", 3), ("g_longRoundFlag", lng), ("g_courseVariantIdx", var),
                             ("g_reverseRoundFlag", rev)):
                    self.send("w32 %s %d" % (n, x))
            if kind == "ta" and flow == "3" and scene == "11":
                self.send("hold cancel", "wait 20", "press item 4", "wait 20", "release cancel")
            else:
                self.send("press item 4", "wait 36")

    def play(self, kind, frames=None, until=None):
        """Plays for so many frames, or to its own end. Returns where it stood."""
        self.begin(kind)
        end, away = time.time() + self.args.limit, kind in ("demo", "test")
        while True:
            s = self.state()
            went = int(s["retrace"]) - self.from_
            here = "%s/%s%s" % (s.get("flow"), s.get("scene"),
                                "" if s.get("flow") != "4" else " race" if s.get("race_started") == "1" and s.get("race_ended") == "0"
                                else " after" if s.get("race_ended") == "1" else " load")
            if not self.route or self.route[-1][0] != here:
                self.route.append((here, went))
            away = away or not (s.get("flow") == "3" and s.get("scene") == "2")
            if frames is not None and went >= frames:
                return here, False
            if until and until(s):
                return here, False
            if away and s.get("flow") == "3" and s.get("scene") == "2" and kind not in ("demo", "test"):
                return here, True
            if kind in ("demo", "test") and went >= self.args.idle:
                return here, True
            if time.time() > end:
                raise RuntimeError("%s goes no further: %s" % (kind, s))
            self.step(kind, s)

    def finish(self, kind):
        """On from where a row of the menu went to, to the end of that play."""
        self.raced, end = False, time.time() + self.args.limit
        while True:
            s = self.state()
            if s.get("flow") == "3" and s.get("scene") == "2":
                return
            if time.time() > end:
                raise RuntimeError("no end after the menu: %s" % s)
            self.step(kind if kind != "cont" else "plain", s)

    def to_race(self):
        self.play("plain", until=lambda s: s.get("flow") == "4" and s.get("race_started") == "1")
        self.send("wait 30")
        return self.copy()


def references(args):
    """What the variables hold at the two places in plays that were not cut short."""
    kind = args.record
    g = Player(args)
    at_title, at_race = [], []
    try:
        g.title(False)
        at_title.append(g.copy())
        for w in (1, 60, 300):    # what moves while the title stands
            g.send("wait %d" % w)
            at_title.append(g.copy())
        at_race.append(g.to_race())
        g.title(True)
        if kind == "card":
            g.play("buy")
            shutil.copy(g.card, g.card + ".played")
            g.title(False)
        at = time.time()
        _, ended = g.play(kind)
        frames, route, races = int(g.state()["retrace"]) - g.from_, g.route, g.races
        if kind == "buy":
            shutil.copy(g.card, os.path.join(args.work, "card.played"))
        g.title(kind in ("demo", "test"))
        for w in (1, 50):
            at_title.append(g.copy())
            g.send("wait %d" % w)
        at_race.append(g.to_race())
        say("%-6s to its own end: %d races, %d frames, %.0f s: %s" % (kind, races, frames, time.time() - at, route))
    finally:
        g.c.close()
    with open(os.path.join(args.work, kind + ".ref"), "wb") as f:
        pickle.dump((build_of(args.exe), at_title, at_race, route, frames), f)
    return 0


def check(args):
    g = Player(args)
    at_title, at_race = Known(g.v), Known(g.v)
    points = []
    for path in sorted(glob.glob(os.path.join(args.work, "*.ref"))):
        with open(path, "rb") as f:
            build, title, race, route, frames = pickle.load(f)
        if build != build_of(args.exe):
            raise SystemExit("%s is of another build: --record again" % path)
        for w in title:
            at_title.add(w)
        for w in race:
            at_race.add(w)
        if os.path.basename(path) == args.what + ".ref":
            ends = [b for _, b in route[1:]] + [frames]
            for (here, a), b in zip(route, ends):    # soon after every change of the screen, and every so often
                points += [a + d for d in (0, 45, 200) if a + d < b] + list(range(a + args.every, b, args.every * (5 if here.endswith(" race") else 1)))
    points = sorted(p for p in set(points) if args.first <= p <= args.last)[args.part[0]::args.part[1]]
    seen, done = {}, 0

    def note(where, words, known, place):
        new = 0
        for (sym, off), w, refs in known.differs(words):
            if (where, sym, off) not in seen:
                new += 1
                if new < 20:
                    say("  %s %s+0x%x = %x (else %s)" % (where, sym, off, w, " ".join("%x" % x for x in refs)))
            seen.setdefault((where, sym, off), [[], w, refs])[0].append(place)
        return new

    try:
        if args.what == "card":
            shutil.copy(os.path.join(args.work, "card.played"), g.card + ".played")
        g.title(False)
        for frames in points:
            at = time.time()
            here, _ = g.play(args.what, frames)
            if args.row != "title":
                g.send("autodrive off", "release all", ROWS[args.row], "wait %d" % args.stay)
                if args.finish:
                    g.finish(args.what)
            g.title(not args.finish)
            place = "%s+%d %s" % (args.what, frames, here)
            new = note("title", g.copy(), at_title, place)
            heap = dict(x.split() for x in re.findall(r"heap_used \d+|heap_blocks \d+|heap_largest \d+", " ".join(g.send("usage"))))
            new += note("race", g.to_race(), at_race, place)
            g.title(True)
            done += 1
            say("%-5s %6d frames, %-10s %d new, heap used %d blocks %d largest free %d, %.0f s" % (
                args.what, frames, here, new, int(heap["heap_used"]), int(heap["heap_blocks"]), int(heap["heap_largest"]), time.time() - at))
    except Exception as e:
        time.sleep(1)
        say("STOPPED: %s" % (crashed(g.c) or e))
        return 1
    finally:
        g.c.close()
        say("%d of %d places" % (done, len(points)))
        for (where, sym, off), (places, w, refs) in sorted(seen.items()):
            say("%s %s+0x%x = %x (else %s): %d times, first %s; last %s" % (
                where, sym, off, w, " ".join("%x" % x for x in refs), len(places), places[0], places[-1]))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "leave"))
    ap.add_argument("--record", choices=sorted(COINS), help="play this kind to its own end and keep what the variables hold")
    ap.add_argument("--what", choices=sorted(COINS), default="plain", help="the kind to cut short")
    ap.add_argument("--part", default="0/1", help="k/n: every n-th place from the k-th on")
    ap.add_argument("--row", default="title", choices=sorted(ROWS))
    ap.add_argument("--finish", action="store_true", help="with another row: play on from there to the end")
    ap.add_argument("--first", type=int, default=0, help="only places from this frame of the play on")
    ap.add_argument("--last", type=int, default=1 << 30, help="only places up to this frame")
    ap.add_argument("--stay", type=int, default=300, help="frames in the place another row goes to")
    ap.add_argument("--every", type=int, default=600)
    ap.add_argument("--idle", type=int, default=9000, help="frames of the demo and test kinds")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--limit", type=float, default=300)
    ap.add_argument("--control", type=int, default=28700)
    args = ap.parse_args()
    args.exe = os.path.abspath(args.exe)
    os.makedirs(args.work, exist_ok=True)
    args.part = [int(x) for x in args.part.split("/")]
    return references(args) if args.record else check(args)


if __name__ == "__main__":
    sys.exit(main())
