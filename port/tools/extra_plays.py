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
  attract    no coin: the attract loop and its demo races for --secs.
  continue   a coin, a Grand Prix race the kart does not drive (TIME runs
             out), then a coin and the item button on the screens after it
             (the continue), the next race driven, then no input until the
             attract loop.
  items      for --secs: coins, random choices on the screens before a race
             (characters, cups), and in each race the automatic driver with
             the item button pressed every second or two, so that the
             characters' items are used and hit karts. --card FILE fits a
             card (its item selection screen).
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
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FLOW_TEST = "12"
DEV_FLOWS = [0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19]
# TestPage (include/game/types/TestPage.h): the page shown and the top menu's cursor
PAGE_NEXT, PAGE_CURSOR = 16, 20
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
        return True
    finally:
        cp.close()


def attract(args):
    cp = Copy(args, "attract")
    try:
        end = time.time() + args.secs
        while time.time() < end:
            if cp.p.poll() is not None:
                say("attract: the game ended")
                return False
            cp.status()
            time.sleep(2)
        return True
    finally:
        cp.close()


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


PLAYS = {"testmode": testmode, "attract": attract, "continue": continue_play, "items": items, "devflows": devflows}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plays", nargs="+", choices=list(PLAYS))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-san", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "extra_plays"))
    ap.add_argument("--control", type=int, default=29950, help="control port of the first copy")
    ap.add_argument("--card", help="testmode, items: the card in the reader")
    ap.add_argument("--newcard", action="store_true", help="testmode: an empty card file")
    ap.add_argument("--region", type=int, help="testmode: the cabinet's region (0 Japan, 1 and 2 overseas)")
    ap.add_argument("--rounds", type=int, default=6, help="testmode: passes over the top menu")
    ap.add_argument("--inner", type=int, default=200, help="testmode: presses inside a page at most")
    ap.add_argument("--secs", type=int, default=900, help="attract, items: seconds")
    ap.add_argument("--seed", type=int, default=1)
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
