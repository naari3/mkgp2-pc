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
    vcard    the same, each copy with its card put in (the first time bought):
             the copies have to meet (one host, every copy racing) and every
             card has to be written with one play less
    vleave   a linked game with the cards, which one copy leaves the Esc
             menu's way at some moment: at a selection screen, in the race,
             after the goal. The others show the link error and leave it the
             same way, or play on alone; every card has to stay readable
    leave    a race left through the way of the Esc menu's "Title"
    quit     a race with the card in, left the same way; the card play after it
             has to find the card still in the unit, or at the slot, and write it
    fresh    a race with a card just bought, left the same way: nothing was written
             on that card, so the next card screen gives it back and has to ask
             for another
    select   the selection screens left the same way
    test     the test menu, a few of its pages
    join     one copy leaves the test menu for the title, then all of them
             meet in the network entry screen and leave the selection after it
    wait     nobody plays: the attract loop
    full     a race with full screen switched on and off two to four times on
             the way (title, selection, race; script `fullscreen`, as
             Alt+Enter), left off; every switch must say "changed 0 times"
             (docs/port/fullscreen.md). Only the build with graphics
    renew    the card play with the card's REMAIN set to 0 first: the card
             screen offers the renewal (two coins), and the card written
             after the race has plays again
    remake   the card file taken away and a new card bought in the game (as
             a player who lost the card): the new one must be written
    restart  the copy ended (`quit`, as the window's close box) and started
             again in the same folder; then a card play: the card and the
             settings must be read as they were
    course   only when asked for by --what: the next of the 55 courses in
             turn, left some time after the start (writes the game's choice:
             needs a window or the sanitizer build)

With --ini every copy gets a settings file (MKGP2PC_INI, as from the
settings program); after every play the file and the card must still be
read as they were (the card: APP-CODE, checksum, version; the file: every
line but `fullscreen`). --desktop WxH gives each copy with graphics an Xvfb
screen of that size with openbox, so that full screen really covers a
screen.

After every play, back at the title, `usage` of the control port is asked
(address space and its largest hole, private memory, the game's heap,
threads, handles), and in the races too. At the end: the first and second
half of the run against each other, for every number and copy. What grows by
the same amount per play in both halves is never given back. `disk` is what
lies in the copy's folder (log, dumps, records, card).

A build with graphics takes its settings from the environment (MKGP2PC_ASPECT,
MKGP2PC_SCALE, MKGP2PC_MSAA, MKGP2PC_HIRES, MKGP2PC_HIRES_DIR...). Its log then
also gives the long frames of the running races: `game` is the game's own part
of a frame, without the drawing, in frames longer than MKGP2PC_SPIKE_MS. Where
the processor draws, MKGP2PC_FAST_SHOW_HZ=5 leaves most of the time to the
game, and MKGP2PC_SPIKE_MS=6 shows what would be felt on a PC (soak.md, "With
all the records on").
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
from sync_smoke import FLOW_ENTRY, Copies, crashed, say, status  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
MB = 1048576.0
SHOWN = [("space_used", MB), ("space_largest", MB), ("private", MB), ("regions", 1), ("threads", 1), ("handles", 1),
         ("disk", 1024.0), ("heap_used", 1024.0), ("heap_largest", 1024.0), ("heap_blocks", 1), ("heap_holes", 1)] + [(s, 1) for s in (
    "os_threads", "os_queues", "os_alarms", "os_alarms_armed", "board_waiting", "board_answers", "link_sockets", "link_channels",
    "sdk_sockets_busy", "sdk_requests")]
WHAT = {"race": 3, "card": 3, "new": 1, "versus": 3, "vcard": 3, "vleave": 2, "leave": 4, "quit": 1, "fresh": 1, "select": 2,
        "test": 2, "join": 2, "wait": 1}
# asked for by --what only (full needs graphics; the others change the card or end the copy)
EXTRA = {"full": 3, "renew": 1, "remake": 1, "restart": 1}
INI = "[settings]\nwide=1\nscale=2.25\naa=1\nhires=1\nfullscreen=0\nshadow_smooth=1\n"


def card_remain(path):
    """REMAIN of a card file (the field tables of docs/wip/notes/card/mkgp2card.py); None without one."""
    if not os.path.exists(path):
        return None
    buf = open(path, "rb").read()
    return mkgp2card.get(buf, mkgp2card.layout(mkgp2card.SCHEMAS["v2"]), "REMAIN")


def card_ok(path):
    """None when the card file is one the game accepts, else why not."""
    if not os.path.exists(path):
        return None
    ok, _, why = mkgp2card.check(bytearray(open(path, "rb").read()))
    return None if ok else "; ".join(why)


def set_remain(path, value):
    buf = bytearray(open(path, "rb").read())
    mkgp2card.put(buf, mkgp2card.layout(mkgp2card.SCHEMAS["v2"]), "REMAIN", value)
    mkgp2card.fix_checksum(buf)
    open(path, "wb").write(bytes(buf))


def ini_lines(path):
    """The settings file's lines, `fullscreen=` left out (the game changes that one)."""
    raw = open(path, "rb").read()
    text = raw.decode("utf-16") if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else raw.decode("utf-8", "replace")
    return [l.strip() for l in text.splitlines() if l.strip() and not l.strip().startswith("fullscreen=")]


def folder_bytes(top):
    """What a copy's own folder holds; a linked hires folder is not followed."""
    return sum(os.lstat(os.path.join(d, f)).st_size for d, _, names in os.walk(top) for f in names)


def race_frames(path):
    """From a log of the build with graphics: (frames of the running races, the
    retrace, length and game part in ms of those above MKGP2PC_SPIKE_MS, draws
    waited for in them left out). A race runs from its 120th frame on, as in the
    `race events:` line."""
    spikes, races = [], []
    with open(path, errors="replace") as f:
        for line in f:
            m = re.match(r"spike: retrace (\d+) frame ([\d.]+) ms: game ([\d.]+) ", line)
            if m and "[loading]" not in line:
                spikes.append((int(m[1]), float(m[2]), float(m[3])))
            m = re.match(r"race events: (\d+) frames from retrace (\d+)", line)
            if m:
                races.append((int(m[2]) + 120, int(m[2]) + int(m[1]) - 1))
    return sum(max(0, b - a) for a, b in races), [x for x in spikes if any(a <= x[0] < b for a, b in races)]


def usage(c):
    return {k: int(v) for k, v in re.findall(r"(\w+) (\d+)", " ".join(c.send("usage")[1]))}


SLOTS = ("os_threads", "os_queues", "os_alarms", "os_alarms_armed", "board_waiting", "board_answers", "link_sockets",
         "link_channels", "sdk_sockets_busy", "sdk_requests")


def slots(c):
    """The fixed tables a long run must give back (`slots` on the control
    port): the port's slots for the game's threads, message queues and alarms,
    the media board's waiting requests and answers, the link's sockets and
    connections, the socket library's numbers with a request open and its 64
    request channels (g_amNetChans). At the title, with the link asleep, each
    must come back to where it was: with all 64 channels taken, for one, the
    link can no longer send a request (docs/port/soak.md). {} from a build
    without the command."""
    ok, lines, _ = c.send("slots")
    return {k: int(v) for k, v in re.findall(r"(\w+) (\d+)", " ".join(lines))} if ok else {}


class Soak:
    def __init__(self, args):
        self.args = args
        os.makedirs(args.work, exist_ok=True)
        # an empty slot: the first card play buys the card in the game, as a player does (a card made
        # outside, with no plays left, was refused and never written)
        if args.ini:
            # each copy its own file, made before the start (Copies empties the folders first: set by name)
            args.copy_env = dict(getattr(args, "copy_env", None) or {}, MKGP2PC_INI="mkgp2-pc.ini")
        self.c = Copies(args, "soak", args.copies, args.copies > 1, cards={k: None for k in range(args.copies)})
        self.ini_want = []
        if args.ini:
            for d in self.c.dirs:
                with open(os.path.join(d, "mkgp2-pc.ini"), "wb") as f:
                    f.write(b"\xff\xfe" + INI.replace("\n", "\r\n").encode("utf-16-le"))
            self.ini_want = [ini_lines(os.path.join(d, "mkgp2-pc.ini")) for d in self.c.dirs]
        self.restarts = []    # (play number, copy)
        self.switches = 0
        self.n = args.copies
        self.at_title = [[] for _ in range(self.n)]
        self.in_race = [[] for _ in range(self.n)]
        self.plays = []
        self.linked_races, self.left_at = 0, []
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
                elif len(who) > 1 and s.get("flow") == "3" and s.get("scene") == str(FLOW_ENTRY) and not self.c.met(self.c.states()):
                    self.send(k, "wait 20")    # the entry starts the game with those there: not before all are
                else:
                    # not on the card screen (scene 9): there "right" is the choice to play without buying one
                    if self.args.varied and s.get("flow") == "3" and s.get("scene") not in ("2", "9"):
                        self.send(k, *["press right 4", "wait 12"] * self.random.randrange(4))
                    self.send(k, "press item 4", "wait 40")

    def back(self, k, s, raced):
        return raced and s.get("flow") == "3" and s.get("scene") == "2"

    def cards_in(self, who):
        """A coin in each of `who`, then its card. Returns {copy: (card file, REMAIN before or None: bought, log size)}."""
        out = {}
        for i in who:    # a card is bought in a play of its own (in a linked game the second coin came at another screen)
            if not os.path.exists(os.path.join(self.c.dirs[i], "card.bin")):
                self.play("card", i, self.random)
                self.send(i, "flow=3,0", "wait 400")
        for i in who:
            card = os.path.join(self.c.dirs[i], "card.bin")
            out[i] = (card, card_remain(card) if os.path.exists(card) else None,
                      os.path.getsize(os.path.join(self.c.dirs[i], "log.txt")))
            self.send(i, "coin")
        for i in who:
            self.send(i, "wait 60", "card")
        return out

    def cards_written(self, cards):
        for i, (card, before, mark) in cards.items():
            with open(os.path.join(self.c.dirs[i], "log.txt"), errors="replace") as f:
                f.seek(mark)
                written = "card: written" in f.read()
            after = card_remain(card)
            if not written or after is None or (before is not None and after >= before and before > 0):
                raise RuntimeError("copy %d: the card was not written as a play (written %s, REMAIN %s -> %s)"
                                   % (i + 1, written, before, after))

    def play(self, what, k, r):
        limit = self.args.limit
        who = [k]
        if what == "vcard":
            who = list(range(self.n))
            cards = self.cards_in(who)
            hosts = {}

            def met(i, s, raced):
                if s.get("flow") == "4" and s.get("race_started") == "1" and i not in hosts:
                    hosts[i] = s.get("host")
                return self.back(i, s, raced)
            self.drive(who, met, limit)
            if len(hosts) != self.n or list(hosts.values()).count("1") != 1:
                raise RuntimeError("the copies did not race linked: host %s" % hosts)
            self.cards_written(cards)
            self.linked_races += 1
        elif what == "vleave":
            who = list(range(self.n))
            cards = self.cards_in(who)
            at = r.choice(("select", "race", "goal"))
            frames = {"select": 0, "race": r.choice((60, 600, 2400)), "goal": 0}[at]
            done = {}

            def moment(i, s, raced):    # the others go on until the one leaving is there
                if i != k:
                    return done.get(k, False)
                done[k] = reached(s)
                return done[k]

            def reached(s):
                if at == "select":
                    return s.get("scene") in ("11", "13", "19", "21", "27") or s.get("flow") == "4"
                if at == "race":
                    return s.get("flow") == "4" and s.get("race_started") == "1"
                if s.get("flow") != "4" or s.get("race_started") != "1":
                    return False
                own = [ln for ln in self.c.cs[k].send("karts")[1] if " own " in ln]
                m = re.search(r" time ([\d.]+)", own[0]) if own else None
                return m is not None and float(m[1]) > 0    # its race time is set at the goal
            self.drive(who, moment, limit)
            self.send(k, "wait %d" % max(frames, 1), "flow=3,0")
            self.drive([i for i in who if i != k], lambda i, s, raced: self.title(i) or
                       (s.get("link_error") != "1" and self.back(i, s, raced)), limit)
            for i, (card, _, _) in cards.items():
                if os.path.exists(card) and card_remain(card) is None:
                    raise RuntimeError("copy %d: the card cannot be read after the play was left (%s)" % (i + 1, at))
            self.left_at.append(at)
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
                # 30 frames for the reader to take the card in: a press in the same frames
                # plays without it (seen once in 18 plays, the card left at the slot)
                self.send(k, "wait 60", "card", "wait 30")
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
        elif what in ("renew", "remake", "restart"):
            card = os.path.join(self.c.dirs[k], "card.bin")
            if what == "restart":
                code = self.c.restart(k)
                self.restarts.append((len(self.plays), k))
                say("copy %d ended with %s and started again" % (k + 1, code))
                self.send(k, "wait 600")
                end, cleaned = time.time() + limit, False
                while not self.title(k):
                    if time.time() > end:
                        raise RuntimeError("copy %d: not at the title after the start: %s" % (k + 1, self.state(k)))
                    self.send(k, "wait 60")
                    if not cleaned and self.state(k).get("flow") == "-1" and int(self.state(k).get("retrace", "0")) > 3000:
                        # after 100 card writes the start asks for the card unit's cleaning
                        # (clCardPrinterChecker): cancel chooses it, a card put in is the cleaning card
                        say("copy %d: the start asks for the card unit's cleaning" % (k + 1))
                        self.send(k, "press cancel 4", "wait 200", "card")
                        cleaned = True
            if what == "remake" and os.path.exists(card):
                os.remove(card)
            if not os.path.exists(card):
                self.play("card", k, r)    # buys it
                return
            if what == "renew":
                set_remain(card, 0)
            log = os.path.join(self.c.dirs[k], "log.txt")
            mark = os.path.getsize(log)
            self.send(k, "coin", "wait 60", "card", "wait 30")
            if what == "renew":
                # no plays left: the card screen offers the renewal for the price of a new card
                self.send(k, "wait 120", "coin", "wait 20", "coin", "wait 60")
            self.drive([k], self.back, limit)
            with open(log, errors="replace") as f:
                f.seek(mark)
                written = "card: written" in f.read()
            after = card_remain(card)
            if not written or not after:
                raise RuntimeError("copy %d: %s: the card was not written with plays left (written %s, REMAIN %s)"
                                   % (k + 1, what, written, after))
        elif what == "full":
            log = os.path.join(self.c.dirs[k], "log.txt")
            mark = os.path.getsize(log)
            times = r.randrange(2, 5)
            at = sorted(r.sample(("title", "select", "race", "race2"), min(times, 4)))
            done = []

            def fs_reports():
                with open(log, errors="replace") as f:
                    f.seek(mark)
                    return re.findall(r"fullscreen: (on|off), client area \S+, frame buffer \S+ \(before \S+, changed (\d+) times\)", f.read())

            def settle():
                # the report comes 90 shown frames after the switch (fewer are shown than run
                # with MKGP2PC_FAST), and reaches the file a little later
                for _ in range(60):
                    if len(fs_reports()) >= len(done):
                        return
                    self.send(k, "wait 30")
                    time.sleep(0.2)

            def toggle(where):
                if where in at and where not in done:
                    done.append(where)
                    self.send(k, "fullscreen")
                    settle()

            toggle("title")
            self.send(k, "coin")

            def step(i, s, raced):
                if s.get("flow") == "3" and s.get("scene") not in ("2", None):
                    toggle("select")
                if s.get("flow") == "4" and s.get("race_started") == "1":
                    toggle("race")
                    if raced:
                        toggle("race2")
                return self.back(i, s, raced)
            self.drive([k], step, limit)
            if len(done) % 2:
                self.send(k, "fullscreen")    # left as it began: off
                done.append("end")
            settle()
            reports = fs_reports()
            self.switches += len(reports)
            if len(reports) != len(done) or any(c != "0" for _, c in reports) or (reports and reports[-1][0] != "off"):
                raise RuntimeError("copy %d: full screen switched at %s; reports %s" % (k + 1, done, reports))
        elif what in ("leave", "quit", "fresh"):
            self.send(k, "coin")
            if what == "quit":
                self.send(k, "wait 60", "card")
            elif what == "fresh":
                self.send(k, "wait 20", "coin")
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
        names = self.args.what.split(",") if self.args.what else [w for w in WHAT if self.n > 1 or w not in ("versus", "vcard", "vleave", "join")]
        weights = dict(WHAT, **EXTRA)
        for c in self.c.cs:
            c.send("wait 600")
        began = time.time()
        for n in range(self.args.plays):
            what, k = r.choices(names, [weights.get(w, 1) for w in names])[0], r.randrange(self.n)
            at = time.time()
            self.play(what, k, r)
            self.plays.append(what)
            for i, d in enumerate(self.c.dirs):
                bad = card_ok(os.path.join(d, "card.bin"))
                if bad:
                    raise RuntimeError("copy %d: the card is no longer one the game accepts after %s: %s" % (i + 1, what, bad))
                if self.ini_want and ini_lines(os.path.join(d, "mkgp2-pc.ini")) != self.ini_want[i]:
                    raise RuntimeError("copy %d: the settings file changed after %s: %s" % (i + 1, what, ini_lines(os.path.join(d, "mkgp2-pc.ini"))))
            line = []
            for i in range(self.n):    # the attract loop anew: always the same moment of it
                self.send(i, "flow=3,0")
            for i in range(self.n):
                self.send(i, "wait 400")
            for i, c in enumerate(self.c.cs):
                u = usage(c)
                u["at"] = time.time() - began
                u["disk"] = folder_bytes(self.c.dirs[i])
                u.update(slots(c))
                self.at_title[i].append(u)
                line.append("used %.0f hole %.0f private %.0f disk %.0fK heap %.0fK/%d thr %d hnd %d slots %s" % (
                    u["space_used"] / MB, u["space_largest"] / MB, u["private"] / MB, u["disk"] / 1024, u["heap_used"] / 1024, u["heap_holes"], u["threads"], u["handles"],
                    "/".join(str(u.get(s, "?")) for s in SLOTS)))
            say("%3d %-6s copy %d %4.0f s | %s" % (n + 1, what, k + 1, time.time() - at, " | ".join(line)))

    def grown(self):
        """The fixed tables (SLOTS) that held more at the title at the end than
        at any time in the first half of the run: something is taken and not
        given back."""
        out = []
        for i, us in enumerate(self.at_title):
            us = us[1:]
            for name in SLOTS:
                v = [u[name] for u in us if name in u]
                if len(v) >= 6 and v[-1] > max(v[:len(v) // 2]):
                    out.append("copy %d %s %s" % (i + 1, name, " ".join(map(str, v))))
        return out

    def report(self):
        if self.linked_races or self.left_at:
            say("linked card races %d; linked card games left at %s" % (self.linked_races, ", ".join(self.left_at) or "none"))
        if self.restarts or self.switches:
            say("copies started again after plays %s; full screen reports %d" % (
                ", ".join("%d (copy %d)" % (n + 1, k + 1) for n, k in self.restarts) or "none", self.switches))
        for title, rows in (("back at the title", self.at_title), ("at the start of a race", self.in_race)):
            for i, us in enumerate(rows):
                # a copy started again starts its numbers again: only what came after its last start
                last = max([n for n, k in self.restarts if k == i] or [-1])
                if title == "back at the title" and last >= 0:
                    us = us[last + 1:]
                if len(us) < 8:
                    continue
                us = us[2:]    # what is loaded once
                h = len(us) // 2
                say("copy %d, %s (%d samples): median of the first half, of the second, most, least" % (i + 1, title, len(us)))
                for name, unit in SHOWN:
                    if name not in us[0]:
                        continue
                    v = [u[name] / unit for u in us]
                    say("  %-14s %9.0f %9.0f %9.0f %9.0f" % (name, statistics.median(v[:h]), statistics.median(v[h:]), max(v), min(v)))


        for i, d in enumerate(self.c.dirs):
            frames, long = race_frames(os.path.join(d, "log.txt"))
            if frames:
                game = sorted((x[2] for x in long), reverse=True)
                say("copy %d: %d frames of running races; the game's part in ms, frames over %s (of %d long ones), the longest %s" % (
                    i + 1, frames, ", ".join("%d: %d" % (ms, sum(g > ms for g in game)) for ms in (8, 12, 16, 25, 50)), len(game),
                    " ".join("%.1f" % g for g in game[:8])))
                # in the order of the log: do the long frames get longer or more as the run goes on?
                h = len(long) // 2
                if h >= 10:
                    a, b = [x[2] for x in long[:h]], [x[2] for x in long[h:]]
                    say("copy %d: long frames of the first half / second half: %d / %d, the game's part median %.1f / %.1f ms, 90%% %.1f / %.1f ms" % (
                        i + 1, len(a), len(b), statistics.median(a), statistics.median(b), sorted(a)[int(len(a) * .9)], sorted(b)[int(len(b) * .9)]))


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
    ap.add_argument("--ini", action="store_true", help="a settings file for each copy (MKGP2PC_INI), checked after every play")
    ap.add_argument("--desktop", help="WxH: an Xvfb screen of that size with openbox for each copy with graphics")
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
    grew = s.grown()
    if grew and result == "PASS":
        result = "FAILED: taken and not given back: " + "; ".join(grew)
    say(result)
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
