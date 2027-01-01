#!/usr/bin/env python3
"""Plays the race checks do not make, for the sanitizer and coverage builds
(docs/port/sanitize.md): the test menu, the attract loop, a continue, and
the developers' flows.

    python3 port/tools/extra_plays.py --iso /path/to/the.iso PLAY... [--exe EXE] [--work DIR]

PLAY is one of:

  testmode   the test menu page by page: from the top menu each entry in
             turn (SERVICE to it, TEST), then SERVICE and TEST at random
             inside the page until it is back at the top menu. --rounds
             times, with fewer TEST presses each round so that the lower
             items of a page are picked too. --card FILE (or --newcard)
             fits the card reader, whose pages need it; --region 1|2 writes
             the cabinet's region (g_backupData.options.region) for the
             overseas pages and then enters with flow=12,0 instead of the
             TEST button (a reset would read the backup memory again).
             --hidden then opens the card pages 24 (renew) and 25 (card
             create), which no menu line leads to.
  attract    no coin: the attract loop and its demo races for --secs.
  attractparts the attract loop in six short copies (the steps before the
             play demo twice, then each of the four play demos), --secs each
             at most, for builds that cannot run the loop for long.
  continue   a coin, a Grand Prix race the kart does not drive (TIME runs
             out), then a coin and the item button on the screens after it
             (the continue), the next race driven, then no input until the
             attract loop.
  items      for --secs: coins, random choices on the screens before a race
             (characters, cups), and in each race the automatic driver with
             the item button pressed every second or two, so that the
             characters' items are used and hit karts. --card FILE fits a
             card (its item selection screen).
  giveitems  a Grand Prix race (TIME held, the automatic driver) in which the
             play hands every item in turn to the player through the item
             roulette's given-item slot (as ItemSelect::PutGivenItem does)
             and uses it, and hands the same item to two computer karts (as
             their item box does, clEnemyThink pendingItem) so that it is
             used on the others and the player; every eighth item the player
             holds a shield first. --only A-B limits the item ids. Needs the
             memory commands of the sanitizer build.
  giveversus the same with two linked copies (as sync_smoke.py versus): the
             copies take turns, so each item is used by one player on the
             other, both ways; after each race both continue (a coin each).
  cardfaults the card unit's errors (the control port's cardfault,
             port/platform/triforce/card_reader.c), one fresh copy each: a
             Grand Prix race with a card (--card FILE, or a new card bought
             after the race) while the unit answers one kind of command with
             an error, does not answer, or stays busy. --only NAME,NAME.
  netplays   linked copies (sync_smoke.py's versus) in situations the race
             checks do not make: "continue" (after the race both put in a
             coin and race again), "join" (a third copy that has stood in
             the attract loop puts in its coin after the first race),
             "drop_race" and "drop_entry" (one copy is killed in the race,
             or on the selection screens: the other shows the link error,
             and TEST), "bonus" (VS BONUS on: the winner races again, and a
             third copy puts in its coin meanwhile), "renew_empty" (a card
             with no plays left, no new cards, and an eject that jams).
             --only.
  devflows   each entry of the developers' scene list (main.cpp
             g_sceneDefs: Title, ModeSelect, Game, Cab, Miyoshi, Yamana,
             Hidaka, Yokome, Miyazaki, the viewers, Live Test, Ending) with
             flow=N,0, random presses, then back to the attract loop.

The TEST button restarts the game (OSResetSystem, port/platform/runtime/
reset.c): the copy reconnects to the control port after it. Each play runs
in its own folder under --work; the log is log.txt there.
"""
import argparse
import os
import random
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control, ControlError  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FLOW_TEST = "12"
DEV_FLOWS = [0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19]
# TestPage (include/game/types/TestPage.h): the page shown and the top menu's cursor
PAGE_NEXT, PAGE_CURSOR = 16, 20
# clTestMode::cursor (the card menu's line), the word holding failed (0x5B)
PAGE_CARD_CURSOR, PAGE_FAILED_WORD = 0x18, 0x58
TOPLINE_CARD_TEST, TESTPAGE_CARD_TEST = 4, 5
TESTPAGE_CARDRW_RENEW, TESTPAGE_CARD_CREATE = 24, 25
# BackupOptions.region in g_backupData
BACKUP_REGION = 32


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Copy:
    def __init__(self, args, name, card=None):
        self.args, self.port = args, args.control
        args.control += 1
        self.work = os.path.join(os.path.abspath(args.work), name)
        shutil.rmtree(self.work, ignore_errors=True)
        os.makedirs(self.work)
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(self.port),
                   SDL_AUDIODRIVER="dummy", MKGP2PC_FAST="1", MKGP2PC_LINK="0",
                   ASAN_OPTIONS="halt_on_error=0:detect_leaks=0" + (":" + os.environ["ASAN_OPTIONS"] if os.environ.get("ASAN_OPTIONS") else ""),
                   UBSAN_OPTIONS="print_stacktrace=1")
        if getattr(args, "backup", None):  # the cabinet's settings and records
            shutil.copy(args.backup, os.path.join(self.work, "backup_ram.bin"))
            env.pop("MKGP2PC_BACKUP_FILE", None)
        if card:
            if card != "NEW":
                shutil.copy(card, os.path.join(self.work, "card.bin"))
            env.update(MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=os.path.join(self.work, "card.bin"))
        else:
            env["MKGP2PC_CARD"] = "0"
        self.env = env
        self.p = None
        self.start()

    def start(self):
        self.p = subprocess.Popen([os.path.abspath(self.args.exe)], cwd=self.work, env=self.env,
                                  stdout=open(os.path.join(self.work, "log.txt"), "a"), stderr=subprocess.STDOUT,
                                  start_new_session=True)
        self.connect()
        self.send("wait 600")

    def connect(self):
        for _ in range(240):
            if self.p.poll() is not None:
                raise RuntimeError("the game ended (status %s), see %s/log.txt" % (self.p.returncode, self.work))
            try:
                self.c = Control(port=self.port, timeout=60.0)
                return
            except Exception:
                time.sleep(0.5)
        raise RuntimeError("no control port")

    def send(self, cmd):
        """A command. Across a reset (the process replaces itself) reconnect; None then."""
        try:
            return self.c.send(cmd)
        except Exception:
            time.sleep(2)
            self.connect()
            self.c.send("wait 120")
            return None

    def status(self):
        r = self.send("status")
        return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(r[1]))) if r else {}

    def u32(self, where):
        r = self.send("u32 %s" % (hex(where) if isinstance(where, int) else where))
        try:
            return int(r[1][0].split()[-1], 16)
        except Exception:
            return None

    def close(self):
        try:
            self.c.send("quit")
        except Exception:
            pass
        end = time.time() + 5
        while time.time() < end and self.p.poll() is None:
            time.sleep(0.2)
        try:
            os.killpg(self.p.pid, 9)
        except Exception:
            pass


def testmode(args):
    rnd = random.Random(args.seed)
    cp = Copy(args, "testmode" + ("_region%d" % args.region if args.region is not None else ""),
              "NEW" if args.newcard else args.card)
    seen = {}

    def set_region():
        r = cp.send("sym g_backupData")
        base = int(r[1][0].split()[-1], 16) + BACKUP_REGION
        w = cp.u32(base)
        cp.send("w32 %s %s" % (hex(base), hex((w & ~0xFF) | (args.region & 0xFF))))

    def enter():
        for k in range(12):
            if args.region is not None:
                set_region()
            if cp.status().get("flow") == FLOW_TEST:
                return True
            if k < 8 and args.region is None:
                cp.send("press test 10")   # (a press while the game is busy is sometimes not seen)
            else:
                cp.send("flow=12,0")
            cp.send("wait 200")
        return cp.status().get("flow") == FLOW_TEST

    def page():
        d = cp.u32("g_flowDispatcher")
        g = cp.u32(d + 8) if d else None
        return (cp.u32(g + PAGE_NEXT), cp.u32(g + PAGE_CURSOR)) if g else (None, None)

    try:
        for r in range(args.rounds):
            p_service = (0.6, 0.75, 0.85)[r % 3]
            for target in range(10):           # the eleventh entry leaves test mode
                if not enter():
                    say("testmode: the test menu was not reached")
                    return False
                nxt, cur = page()
                if nxt != 0:
                    cp.send("flow=12,0")
                    cp.send("wait 120")
                    nxt, cur = page()
                for _ in range(14):
                    if cur == target:
                        break
                    cp.send("press service 4")
                    cp.send("wait 10")
                    nxt, cur = page()
                if cur != target:
                    continue                    # not offered (the card entry without a reader)
                cp.send("press test 4")
                cp.send("wait 30")
                for i in range(args.inner):
                    nxt, cur = page()
                    if nxt is not None:
                        seen[nxt] = seen.get(nxt, 0) + 1
                    if i > 2 and nxt == 0:
                        break
                    cp.send("press service 4" if rnd.random() < p_service else "press test 4")
                    cp.send("wait %d" % rnd.choice((10, 20, 40, 90, 200, 400)))
            say("testmode: round %d, pages seen %s" % (r, sorted(seen)))
        for hidden in ((TESTPAGE_CARDRW_RENEW, TESTPAGE_CARD_CREATE) if args.hidden else ()):
            if not enter():
                say("testmode: the test menu was not reached")
                return False
            if page()[0] != TESTPAGE_CARD_TEST:
                if page()[0] != 0:
                    cp.send("flow=12,0")
                    cp.send("wait 120")
                for _ in range(14):
                    nxt, cur = page()
                    if cur == TOPLINE_CARD_TEST:
                        break
                    cp.send("press service 4")
                    cp.send("wait 10")
                cp.send("press test 4")
            cp.send("wait 400")                 # the print font goes to the reader first
            g = cp.u32(cp.u32("g_flowDispatcher") + 8)
            if page()[0] != TESTPAGE_CARD_TEST:
                say("testmode: page %d: the card menu was not reached" % hidden)
                return False
            # The card menu offers 0-9 (9 leaves); TEST opens 15 + cursor with
            # its enter phase. 25 is cursor 10; 24 would be the leaving line,
            # so it opens 23 and sets next to 24 at once: 23 enters with the
            # same state 24 does (ResetCardTest: sub 1, step 0, tick 0).
            cp.send("w32 %s %d" % (hex(g + PAGE_CARD_CURSOR), hidden - 15 if hidden != TESTPAGE_CARDRW_RENEW else 8))
            cp.send("press test 1")
            cp.send("wait 1")
            if hidden == TESTPAGE_CARDRW_RENEW:
                cp.send("w32 %s %d" % (hex(g + PAGE_NEXT), hidden))
                w = cp.u32(g + PAGE_FAILED_WORD)  # failed = 0 (the top byte here)
                cp.send("w32 %s %s" % (hex(g + PAGE_FAILED_WORD), hex(w & 0x00FFFFFF)))
            cp.send("wait 30")
            if page()[0] != hidden:
                say("testmode: page %d was not opened (page %s)" % (hidden, page()[0]))
                return False
            for i in range(args.inner):
                nxt, cur = page()
                if nxt is not None:
                    seen[nxt] = seen.get(nxt, 0) + 1
                if i > 2 and nxt != hidden:
                    break
                cp.send("press service 4" if rnd.random() < 0.6 else "press test 4")
                cp.send("wait %d" % rnd.choice((10, 20, 40, 90, 200, 400)))
            say("testmode: page %d, then page %s; pages seen %s" % (hidden, page()[0], sorted(seen)))
        return True
    finally:
        cp.close()


def attract(args):
    cp = Copy(args, "attract")
    route = []
    try:
        end = time.time() + args.secs
        while time.time() < end:
            if cp.p.poll() is not None:
                say("attract: the game ended; route %s" % " ".join(route))
                return False
            d = cp.status()
            k = "%s/%s" % (d.get("flow"), d.get("scene"))
            if not route or route[-1] != k:
                route.append(k)
            time.sleep(2)
        say("attract: route %s" % " ".join(route))
        return True
    finally:
        cp.close()


# clCSSceneAttract (read on the PC build): index, firstLoop (a byte), demoIndex
ATTRACT_INDEX, ATTRACT_FIRST_LOOP, ATTRACT_DEMO = 0x0C, 0x18, 0x20
ATTRACT_PLAYDEMO_STEP, ATTRACT_NAMCAM2_STEP = 8, 9


def attractparts(args):
    """The attract loop in short copies, for builds that cannot run it for
    long (the 32-bit sanitizer build with graphics runs out of memory within
    one round). Two copies run the steps before the play demo, the second
    with firstLoop cleared (the promotion movie's other cut); four copies
    each start on one play demo (demoIndex 0-3, which the loop shows one per
    round) by setting index to the step before it while the first logo is
    up, and run through the NamCam page after it."""
    ok = True
    for part in ("steps", "steps2", 0, 1, 2, 3):
        cp = Copy(args, "attractparts_%s" % part)
        route = []
        try:
            a = 0
            for _ in range(120):
                a = cp.u32("g_attractScene")
                if a:
                    break
                cp.send("wait 30")
            if not a:
                say("attractparts: %s: no attract scene" % part)
                ok = False
                continue
            if part == "steps2":
                w = cp.u32(a + ATTRACT_FIRST_LOOP)
                cp.send("w32 %s %s" % (hex(a + ATTRACT_FIRST_LOOP), hex(w & ~0xFF)))
            elif part != "steps":
                cp.send("w32 %s %d" % (hex(a + ATTRACT_DEMO), part))
                cp.send("w32 %s %d" % (hex(a + ATTRACT_INDEX), ATTRACT_PLAYDEMO_STEP - 1))
            end, done = time.time() + args.secs, False
            while time.time() < end:
                if cp.p.poll() is not None:
                    say("attractparts: %s: the game ended; steps %s" % (part, route))
                    ok = False
                    break
                i = cp.u32(a + ATTRACT_INDEX)
                if i is not None and (not route or route[-1] != i):
                    route.append(i)
                if isinstance(part, str):
                    done = i == ATTRACT_PLAYDEMO_STEP
                else:
                    done = ATTRACT_PLAYDEMO_STEP in route and i not in (ATTRACT_PLAYDEMO_STEP, ATTRACT_NAMCAM2_STEP)
                if done:
                    break
                time.sleep(2)
            if done:
                say("attractparts: %s: steps %s" % (part, route))
            elif cp.p.poll() is None:
                say("attractparts: %s: not over in %d s; steps %s" % (part, args.secs, route))
                ok = False
        finally:
            cp.close()
    return ok


def continue_play(args):
    cp = Copy(args, "continue")
    route = []
    try:
        cp.send("coin")
        cp.send("coin")
        cp.send("wait 300")
        start, races, racing = time.time(), 0, False
        while time.time() - start < 1500:
            d = cp.status()
            k = "%s/%s" % (d.get("flow"), d.get("scene"))
            if not route or route[-1] != k:
                route.append(k)
            if d.get("flow") == "4":
                if not racing:
                    racing, races = True, races + 1
                    if races > 1:
                        cp.send("wait 200")
                        cp.send("autodrive on")
                time.sleep(2)
                continue
            racing = False
            if races == 0:
                cp.send("press item 4")
                cp.send("wait 40")
            elif races == 1:
                cp.send("coin")
                cp.send("press item 4")
                cp.send("wait 120")
            elif d.get("flow") == "3" and d.get("scene") == "2":
                say("continue: %d races, route %s" % (races, " ".join(route)))
                cp.send("wait 300")
                return races >= 2
            else:
                time.sleep(2)
        say("continue: not back in the attract loop, route %s" % " ".join(route))
        return False
    finally:
        cp.close()


def items(args):
    rnd = random.Random(args.seed)
    cp = Copy(args, "items_%d" % args.seed, args.card)
    races, racing = 0, False
    try:
        end = time.time() + args.secs
        while time.time() < end:
            if cp.p.poll() is not None:
                say("items: the game ended")
                return False
            d = cp.status()
            if d.get("flow") == "4":
                if not racing:
                    racing, races = True, races + 1
                    cp.send("autodrive on")
                cp.send("press item 4")
                cp.send("wait %d" % rnd.choice((40, 60, 90, 120)))
                continue
            racing = False
            if d.get("flow") == "3" and d.get("scene") == "2":
                cp.send("coin")
                cp.send("coin")
            cp.send("press %s 4" % rnd.choice(("item", "item", "item", "left", "right", "left", "right", "cancel")))
            cp.send("wait %d" % rnd.choice((10, 20, 40)))
        say("items: %d races" % races)
        return races > 0
    finally:
        cp.close()


# ItemSelect (include/game/types/ItemSelect.h) and clEnemyThink fields
IS_SLOT3, IS_SLOT, IS_LASTSLOT, IS_ACTIVE, IS_TIMER, IS_USESLEFT, IS_QUEUED = 0x1C, 0x54, 0x58, 0x60, 0x64, 0x6C, 0x70
CAR_DRIVER, DRIVER_ITEM, DRIVER_CHARA = 0x2C, 0x2C0, 0x1F8
ET_DRIVER, ET_PENDING_TIMER, ET_PENDING_ITEM = 0x10, 0x98, 0x9C
# items only one character's roulette holds, which need that character's
# model: the fire breath reads Bowser's fire joint, null for the others
# (KartDriver::GetJointByIdx), and would crash on the console too
OWN_ITEMS = {0x12: 4}  # ITEM_HONOO_NO_MOTO: CHARA_BOWSER
# every item a kart can hold (GameIds.h ItemId), not the hit forms, the
# explosions, the banana train's cars or ITEM_NO_EQUIP
NOT_HELD = {0x00, 0x35, 0x36, 0x45, 0x49, 0x4B, 0x4F, 0x53, 0x57, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x70,
            0x8D, 0x9C, 0x9E, 0x9F}
TRIPLES = set(range(0x7B, 0x88))
SHIELDS = [0x22, 0x23, 0x28]


class Hand:
    """Hands items to karts through the memory commands of one copy."""

    def __init__(self, send):
        self.send = send
        self.a_sel, self.a_car, self.a_et = self.sym("g_itemSelects"), self.sym("g_carObjects"), self.sym("g_enemyThinks")

    def sym(self, name):
        return int(self.send("sym %s" % name)[1][0].split()[-1], 16)

    def u32(self, a):
        r = self.send("u32 %s" % (hex(a) if isinstance(a, int) else a))
        try:
            return int(r[1][0].split()[-1], 16)
        except Exception:
            return None

    def s32(self, a):
        v = self.u32(a)
        return None if v is None else (v - (1 << 32) if v & 0x80000000 else v)

    def w32(self, a, v):
        self.send("w32 %s %s" % (hex(a), hex(v & 0xFFFFFFFF)))

    def player(self, index=0):
        """The player's ItemSelect and clCarObject (index: g_vsMyPcb in versus)."""
        return self.u32(self.a_sel + 4 * index), self.u32(self.a_car + 4 * index)

    def free(self, sel, car):
        drv = self.u32(car + CAR_DRIVER)
        return bool(drv and self.s32(drv + DRIVER_ITEM) == -1 and self.s32(sel + IS_TIMER) == 0
                    and self.s32(sel + IS_SLOT) == -1 and self.s32(sel + IS_QUEUED) == -1)

    def give_player(self, sel, item):
        """What ItemSelect::PutGivenItem does; the timer last, so the next frame equips it."""
        self.w32(sel + IS_SLOT3, item)
        self.w32(sel + IS_SLOT3 + 4, 1)
        self.w32(sel + IS_SLOT, 3)
        self.w32(sel + IS_LASTSLOT, 3)
        self.w32(sel + IS_USESLEFT, 3 if item in TRIPLES else 1)
        self.w32(sel + IS_ACTIVE, (self.u32(sel + IS_ACTIVE) & ~0xFFFF) | 0x0100)  # spinning 0, active 1
        self.w32(sel + IS_TIMER, 1)

    def cpus(self, item=None):
        ets = [e for e in (self.u32(self.a_et + 4 * k) for k in range(8)) if e]
        return [e for e in ets if self.may_hold(self.u32(e + ET_DRIVER), item)]

    def may_hold(self, drv, item):
        """False for a character's own item and a kart of another character."""
        return item not in OWN_ITEMS or bool(drv) and self.s32(drv + DRIVER_CHARA) == OWN_ITEMS[item]

    def give_cpu(self, et, item):
        """What an item box does for a computer kart (clEnemyThink::SetPendingItem), due at once."""
        self.w32(et + ET_PENDING_ITEM, item)
        self.w32(et + ET_PENDING_TIMER, 1)


def item_ids(args):
    lo, hi = 1, 0x9E
    if args.only:
        lo, hi = (int(x, 0) for x in args.only.split("-"))
    return [i for i in range(lo, hi + 1) if i not in NOT_HELD]


def hand_round(h, send, rnd, sel, car, item, shielded):
    """One item: to the player (or a shield first), used; then to two computer karts."""
    if not shielded and not h.may_hold(h.u32(car + CAR_DRIVER), item):
        send("wait 30")
    elif shielded:
        h.give_player(sel, SHIELDS[rnd.randrange(len(SHIELDS))])
        send("wait 40")
        send("press item 4")
        send("wait 30")
    else:
        h.give_player(sel, item)
        send("wait 40")
        for _ in range(3 if item in TRIPLES else 1):
            send("press item 4")
            send("wait 50")
    cpus = h.cpus(item)
    for et in rnd.sample(cpus, min(2, len(cpus))):
        h.give_cpu(et, item)


def giveitems(args):
    rnd = random.Random(args.seed)
    todo = item_ids(args)
    cp = Copy(args, "giveitems_%d" % args.seed, args.card)
    h = Hand(cp.send)
    done, rounds, racing = 0, 0, False
    try:
        cp.send("coin")
        cp.send("coin")
        end = time.time() + args.secs
        while todo and time.time() < end:
            if cp.p.poll() is not None:
                say("giveitems: the game ended")
                return False
            d = cp.status()
            if d.get("flow") != "4":
                racing = False
                if d.get("flow") == "3" and d.get("scene") == "2":
                    cp.send("coin")
                    cp.send("coin")
                cp.send("press item 4")
                cp.send("wait 20")
                continue
            if not racing:
                racing = True
                cp.send("wait 300")       # the countdown
                cp.send("autodrive on")
                cp.send("clock hold")
            sel, car = h.player()
            if not sel or not car:
                cp.send("wait 30")
                continue
            for _ in range(40):
                if h.free(sel, car):
                    break
                cp.send("press item 4")
                cp.send("wait 30")
            else:
                cp.send("wait 60")
                continue
            rounds += 1
            shielded = rounds % 8 == 0
            hand_round(h, cp.send, rnd, sel, car, todo[0], shielded)
            cp.send("wait %d" % rnd.choice((120, 180, 240)))
            if shielded:
                continue
            todo.pop(0)
            done += 1
            if done % 10 == 0:
                say("giveitems: %d given, next 0x%02X" % (done, todo[0] if todo else 0))
        say("giveitems: %d items given, %d left" % (done, len(todo)))
        cp.send("clock run")
        return not todo
    finally:
        cp.close()


def giveversus(args):
    """Two linked copies (sync_smoke's versus) in one race, TIME held: the
    copies take turns, each item to one player, who uses it on the other,
    and (on the copy that runs them) to two computer karts."""
    import sync_smoke
    rnd = random.Random(args.seed)
    todo = item_ids(args)
    args.control += 100
    copies = sync_smoke.Copies(args, "giveversus_%d" % args.seed, 2, True)
    try:
        copies.all("wait 600")
        copies.all("coin")
        copies.cs[0].send("wait 600")
        start = time.time()
        while True:
            if copies.met(copies.states()):
                copies.all("press item 4")
            copies.cs[0].send("wait 40")
            if not copies.alive():
                say("giveversus: a copy ended on the way to the race")
                return False
            st = copies.states()
            if all(s.get("flow") == "4" and s.get("race_started", "1") != "0" for s, _ in st):
                break
            if time.time() - start > 300:
                say("giveversus: the race did not start")
                return False
        copies.all("autodrive on")
        copies.all("clock hold")
        hands = [Hand(c.send) for c in copies.cs]
        mine = [h.u32("g_vsMyPcb") for h in hands]
        say("giveversus: in the race, cabinets %s" % mine)
        done, rounds, races, between = 0, 0, 0, False
        end = time.time() + args.secs
        while todo and time.time() < end:
            if not copies.alive():
                say("giveversus: a copy ended in the race")
                return False
            st = copies.states()
            if not all(s.get("flow") == "4" for s, _ in st):
                # between races: both continue (a coin each), back to a race
                if not any(s.get("flow") == "4" for s, _ in st):
                    if not between:
                        between = True
                        races += 1
                        say("giveversus: race %d over, continuing" % races)
                        copies.all("coin")
                    copies.all("press item 4")
                    copies.cs[0].send("wait 40")
                else:
                    copies.cs[0].send("wait 20")
                continue
            if between:
                between = False
                copies.cs[0].send("wait 300")
                copies.all("autodrive on")
                copies.all("clock hold")
            k = rounds % 2
            h, c = hands[k], copies.cs[k]
            sel, car = h.player(mine[k])
            rounds += 1
            if not sel or not car:
                continue
            for _ in range(40):
                if h.free(sel, car):
                    break
                c.send("press item 4")
                c.send("wait 30")
            else:
                continue
            shielded = rounds % 9 == 0
            hand_round(h, c.send, rnd, sel, car, todo[0], shielded)
            c.send("wait %d" % rnd.choice((60, 120, 180)))
            if shielded or k == 0:
                continue          # each item goes to both copies in turn
            todo.pop(0)
            done += 1
            if done % 10 == 0:
                say("giveversus: %d given, next 0x%02X" % (done, todo[0] if todo else 0))
        say("giveversus: %d items given, %d left" % (done, len(todo)))
        copies.all("clock run")
        return copies.alive()
    finally:
        copies.close()


# name: (command, status characters or "mute", times, card: "file" | "new" | None)
CARD_FAULTS = {
    "init_system": ("10", "-A-", 40, "file"),          # the power-on check
    "init_silent": ("10", "mute", 400, "file"),
    "read_unusable": ("33", "-1-", 3, "file"),         # THIS CARD CAN NOT BE USED
    "read_jam": ("33", "-3-", 3, "file"),
    "read_system": ("33", "-A-", 3, "file"),
    "read_silent": ("33", "mute", 60, "file"),         # no answer: the retries run out
    "write_error": ("53", "-2-", 3, "file"),
    "write_jam": ("53", "-3-", 3, "file"),
    "eject_jam": ("80", "--2", 6, "file"),
    "busy": ("any", "--3", 30, "file"),
    "new_empty": ("B0", "--5", 6, "new"),              # the dispenser has no card
    "new_dispense_system": ("B0", "-A-", 3, "new"),
    "new_print_error": ("7C", "-5-", 3, "new"),
    "new_write_error": ("53", "-2-", 3, "new"),
    "new_silent": ("B0", "mute", 60, "new"),
    "file_ok": (None, None, 0, "file"),                # no fault: a race with a card
    "new_ok": (None, None, 0, "new"),                  # no fault: a card made after the race
    # not a fault: a card of the first game (GP 1, card versions 0 and 1),
    # which this game reads and rewrites (CardSaveData_Parser.cpp)
    "gp1_v0": (None, None, 0, "gp1v0"),
    "gp1_v1": (None, None, 0, "gp1v1"),
}


def blank_card(path, version):
    """An empty card: the header (APP-CODE "MKA", the byte sum, VERSION in the
    top three bits of byte 4) and zeros. Versions 0 and 1 are the first
    game's; 2 is this game's, and its REMAIN of 0 means no plays left."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    data = bytearray(69)
    data[0:3] = b"MKA"
    data[4] = version << 5
    data[3] = sum(data) & 0xFF
    with open(path, "wb") as f:
        f.write(data)


def cardfaults(args):
    names = args.only.split(",") if args.only else list(CARD_FAULTS)
    ok = True
    for name in names:
        cmd, status, times, card = CARD_FAULTS[name]
        if card == "file" and not args.card:
            say("cardfaults: %s needs --card" % name)
            ok = False
            continue
        boot = cmd == "10"            # the power-on check runs before the control port answers
        if boot:
            os.environ["MKGP2PC_CARD_FAULT"] = "%s %s %d" % (cmd, status, times)
        src = args.card if card == "file" else "NEW"
        if card in ("gp1v0", "gp1v1"):
            src = os.path.join(os.path.abspath(args.work), "gp1_%s.bin" % card[-2:])
            blank_card(src, int(card[-1]))
        try:
            cp = Copy(args, "cardfault_" + name, src)
        finally:
            os.environ.pop("MKGP2PC_CARD_FAULT", None)
        try:
            if not boot and cmd is not None:
                cp.send("cardfault %s %s %d" % (cmd, status, times))
            cp.send("wait 600")
            cp.send("coin")
            cp.send("coin")
            if card != "new":
                cp.send("wait 60")
                cp.send("card")
            route, raced, start = [], False, time.time()
            while time.time() - start < args.secs:
                if cp.p.poll() is not None:
                    say("cardfaults: %s: the game ended" % name)
                    ok = False
                    break
                d = cp.status()
                k = "%s/%s" % (d.get("flow"), d.get("scene"))
                if not route or route[-1] != k:
                    route.append(k)
                if d.get("flow") == "4":
                    if not raced:
                        raced = True
                        cp.send("wait 200")
                        cp.send("autodrive on")
                    time.sleep(2)
                    continue
                if raced and d.get("flow") == "3" and d.get("scene") == "2":
                    break
                cp.send("press item 4")
                cp.send("wait 40")
            left = cp.send("cardfault")
            say("cardfaults: %s: route %s, %s" % (name, " ".join(route), " ".join(left[1]) if left else ""))
        finally:
            cp.close()
    return ok


NET_PLAYS = ("continue", "join", "drop_race", "drop_entry", "bonus", "renew_empty")
EJECT_FAULTS = 40


def renew_empty(args):
    """A versus race with a card that has no plays left (versus takes it and
    leaves it in the unit), then the card screen after the race, with no new
    cards in the dispenser: it gives the card back at once, and the unit
    fails that eject too. The game must get back to its attract loop, not end
    (clMnCardRenew::Eject, port/patches; it closed a panel not made yet).
    Needs the memory commands of the sanitizer build."""
    import sync_smoke
    card = os.path.join(os.path.abspath(args.work), "used_up.bin")
    blank_card(card, 2)
    copies = sync_smoke.Copies(args, "net_renew_empty", 2, True, cards={0: card})
    route, raced, armed, jammed_at, tested = [], False, False, 0, False
    try:
        copies.all("wait 600")
        c = copies.cs[0]
        # what a failed dispense leaves behind (Dispenser_MarkEmpty)
        at = int(c.send("sym g_cardDispenserEmpty")[1][0].split()[-1], 16)
        word = int(c.send("u32 %s" % hex(at))[1][0].split()[-1], 16)
        c.send("w32 %s %s" % (hex(at), hex((word & ~0xFF) | 1)))
        copies.all("coin")
        c.send("wait 600")
        c.send("card")
        start = time.time()
        while time.time() - start < args.secs:
            if not copies.alive():
                say("netplays: renew_empty: a copy ended; route %s" % " ".join(route))
                return False
            now = copies.states()
            st = [d for d, *_ in now]
            key = "%s/%s" % (st[0].get("flow"), st[0].get("scene"))
            if not route or route[-1] != key:
                route.append(key)
            if all(d.get("flow") == "4" for d in st):
                if not raced:
                    raced = True
                    copies.all("autodrive on")
                time.sleep(2)
                continue
            if raced and not armed and st[0].get("flow") != "4":
                armed = True
                c.send("cardfault 80 --2 %d" % EJECT_FAULTS)
            if armed:
                left = int(c.send("cardfault")[1][0].split()[-1])
                if not jammed_at and left <= EJECT_FAULTS - 5:   # Eject gives up after five tries
                    jammed_at = time.time()
                if jammed_at and left:
                    c.send("cardfault off")          # the operator clears the jam
                if jammed_at and key == "3/2":
                    say("netplays: renew_empty: the eject failed and the game went on; route %s" % " ".join(route))
                    return True
                if tested and st[0].get("flow") == "12":
                    say("netplays: renew_empty: the eject failed, TEST opened the test menu; route %s" % " ".join(route))
                    return True
                if jammed_at and not tested and time.time() - jammed_at > 90:
                    # the jam (E53) stops the result on the card error screen,
                    # "call an attendant", until the operator's TEST button
                    tested = True
                    r = c.send("u32 g_cardErrorCode")
                    say("netplays: renew_empty: on %s after the failed eject, card error %s; TEST pressed"
                        % (key, r[1][0].split()[-1] if r and r[1] else "?"))
                    c.send("press test 10")
                    for _ in range(120):          # the game restarts (OSResetSystem): connect again
                        time.sleep(1)
                        try:
                            c = copies.cs[0] = sync_smoke.Control(port=args.control, timeout=600.0)
                            c.send("wait 600")
                            break
                        except Exception:
                            pass
                    continue
            if copies.met(now):
                copies.all("press item 4")
            c.send("wait 40")
        say("netplays: renew_empty: %s; route %s" % ("no way on after the failed eject" if jammed_at else
                                                      "the eject was not reached", " ".join(route)))
        return False
    except (OSError, ControlError) as e:
        time.sleep(3)
        say("netplays: renew_empty: %s; route %s" % (e if copies.alive() else "a copy ended", " ".join(route)))
        return False
    finally:
        copies.close()


def netplays(args):
    import sync_smoke
    # sync_smoke's copies take the environment's: go on after a report
    os.environ.setdefault("ASAN_OPTIONS", "halt_on_error=0:detect_leaks=0")
    names = args.only.split(",") if args.only else list(NET_PLAYS)
    ok = True
    base = args.control + 200
    for n, name in enumerate(names):
        args.control = base + 10 * n
        if name == "renew_empty":
            ok = renew_empty(args) and ok
            continue
        count = 3 if name in ("join", "bonus") else 2
        copies = sync_smoke.Copies(args, "net_" + name, count, True)
        playing = [0, 1]
        route = {k: [] for k in range(count)}
        dropped = None

        def look():
            out = []
            for k, c in enumerate(copies.cs):
                if k == dropped:
                    out.append({})
                    continue
                d = sync_smoke.status(c)[0]
                key = "%s/%s" % (d.get("flow"), d.get("scene"))
                if not route[k] or route[k][-1] != key:
                    route[k].append(key)
                out.append(d)
            return out

        try:
            copies.all("wait 600")
            if name == "bonus":
                # the operator's VS BONUS (g_backupData.options.vsBonus): the
                # winner races again for free (clCSSceneAccolade), the next
                # race screens of a linked game (clCSSceneNextRaceBT ...)
                for c in copies.cs:
                    at = int(c.send("sym g_backupData")[1][0].split()[-1], 16) + 0x28
                    w = int(c.send("u32 %s" % hex(at))[1][0].split()[-1], 16)
                    c.send("w32 %s %s" % (hex(at), hex((w & ~0xFF00) | 0x0100)))
            for k in playing:
                copies.cs[k].send("coin")
            copies.cs[0].send("wait 600")
            races, racing, joined, coined, reported, dropped_at = 0, False, False, False, False, 0
            start = time.time()
            while time.time() - start < args.secs:
                if any(copies.procs[k].poll() is not None for k in range(count) if k != dropped):
                    say("netplays: %s: a copy ended" % name)
                    ok = False
                    break
                st = look()
                live = [k for k in playing if k != dropped]
                if dropped is not None and not reported and time.time() - dropped_at > 60:
                    # the cabinet left alone shows the link error and waits
                    # for the operator's TEST button (FlowDispatcher::MainLoop)
                    reported = True
                    r = copies.cs[0].send("u32 g_pcbLinkError")
                    say("netplays: %s: 60 s after the drop: g_pcbLinkError %s; TEST pressed"
                        % (name, r[1][0].split()[-1] if r and r[1] else "?"))
                    copies.cs[0].send("press test 10")
                    racing = False
                    races = max(races, 1)
                    for _ in range(120):          # the game restarts (OSResetSystem): connect again
                        time.sleep(1)
                        try:
                            copies.cs[0] = sync_smoke.Control(port=args.control, timeout=600.0)
                            copies.cs[0].send("wait 600")
                            break
                        except Exception:
                            pass
                    continue
                if all(st[k].get("flow") == "4" for k in live):
                    if not racing:
                        racing, races = True, races + 1
                        for k in live:
                            copies.cs[k].send("autodrive on")
                        if name == "drop_race" and dropped is None:
                            copies.cs[0].send("wait 600")
                            dropped, dropped_at = 1, time.time()
                            os.killpg(copies.procs[1].pid, 9)
                            say("netplays: drop_race: copy 2 killed in race %d" % races)
                    time.sleep(2)
                    continue
                if racing and not any(st[k].get("flow") == "4" for k in live):
                    racing = False
                if name == "drop_entry" and dropped is None and races == 0 and st[1].get("flow") == "3" \
                        and st[1].get("scene") in ("13", "19", "25"):
                    dropped, dropped_at = 1, time.time()
                    os.killpg(copies.procs[1].pid, 9)
                    say("netplays: drop_entry: copy 2 killed on scene %s" % st[1].get("scene"))
                    continue
                # (TEST restarts the game into the test menu, flow 12)
                if reported and (st[0].get("flow") == "12" or st[0].get("flow") == "3" and st[0].get("scene") == "2"):
                    break
                if races >= (2 if name in ("continue", "join", "bonus") else 1) and all(
                        st[k].get("flow") == "3" and st[k].get("scene") == "2" for k in live):
                    break
                if races == 1 and not racing and not coined and name in ("continue", "join", "bonus"):
                    coined = True
                    for k in live:
                        copies.cs[k].send("coin")
                    if name in ("join", "bonus") and not joined:
                        joined = True
                        copies.cs[2].send("coin")
                        playing.append(2)
                for k in [k for k in playing if k != dropped]:
                    copies.cs[k].send("press item 4")
                copies.cs[live[0]].send("wait 40")
            say("netplays: %s: %d races; %s" % (name, races, "; ".join(
                "copy %d: %s" % (k + 1, " ".join(route[k])) for k in range(count))))
        finally:
            copies.close()
    return ok


def devflows(args):
    rnd = random.Random(args.seed)
    cp = Copy(args, "devflows")
    ok = True
    try:
        for f in DEV_FLOWS:
            try:
                if cp.p.poll() is not None:
                    cp.start()
                cp.send("flow=%d,0" % f)
                cp.send("wait 300")
                for _ in range(80):
                    b = rnd.choice(["item", "item", "cancel", "left", "right", "devup", "devdown", "devstart",
                                    "devsub", "accel", "brake"])
                    cp.send("press %s 6" % b)
                    cp.send("wait %d" % rnd.choice((10, 30, 60, 120)))
                cp.send("flow=3,0")
                cp.send("wait 300")
                say("devflows: flow %d done" % f)
            except Exception as e:
                ok = False
                say("devflows: flow %d ended the copy (%s)" % (f, e))
                try:
                    os.killpg(cp.p.pid, 9)
                except Exception:
                    pass
                time.sleep(2)
                cp.start()
        return ok
    finally:
        cp.close()


PLAYS = {"testmode": testmode, "attract": attract, "attractparts": attractparts, "continue": continue_play, "items": items, "giveitems": giveitems, "giveversus": giveversus, "cardfaults": cardfaults, "netplays": netplays, "devflows": devflows}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plays", nargs="+", choices=list(PLAYS))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-san", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "extra_plays"))
    ap.add_argument("--control", type=int, default=29950, help="control port of the first copy")
    ap.add_argument("--card", help="testmode, items: the card in the reader")
    ap.add_argument("--backup", help="a backup memory file (backup_ram.bin) every copy starts with")
    ap.add_argument("--newcard", action="store_true", help="testmode: an empty card file")
    ap.add_argument("--region", type=int, help="testmode: the cabinet's region (0 Japan, 1 and 2 overseas)")
    ap.add_argument("--hidden", action="store_true",
                    help="testmode: also the two card pages no menu line opens (24 renew, 25 card create)")
    ap.add_argument("--rounds", type=int, default=6, help="testmode: passes over the top menu")
    ap.add_argument("--inner", type=int, default=200, help="testmode: presses inside a page at most")
    ap.add_argument("--secs", type=int, default=900, help="attract, items: seconds")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--link-port", type=int, default=29620, help="giveversus: the link's port")
    ap.add_argument("--limit", type=float, default=300, help=argparse.SUPPRESS)
    ap.add_argument("--only", help="giveitems: item ids A-B (default 1-0x9E); cardfaults: the faults, NAME,NAME")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    bad = 0
    for name in args.plays:
        try:
            ok = PLAYS[name](args)
        except Exception as e:
            ok = False
            say("%s: %s: %s" % (name, type(e).__name__, e))
        say("%s: %s" % (name, "PASS" if ok else "FAIL"))
        bad += not ok
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
