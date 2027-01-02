#!/usr/bin/env python3
"""Play-through checks for a build, driven through the control port.

Made for the upstream sync (docs/port/upstream_sync.md): after a merge of
mkgp2-decomp the game has to get through the same things the build before
the merge got through. Each check starts fresh copies of the game, plays
with the automatic driver (docs/port/control.md) and passes when every copy
is back in the attract loop and still alive.

    python3 port/tools/sync_smoke.py --iso /path/to/the.iso [check...]

Checks (all of them when none is named):

  solo      one copy: coin, default choices, the automatic driver to the
            goal, then no input until the attract loop is back. The screens
            after the goal include the card question ("make a card?"), which
            is left to time out.
  timeout   one copy: the same start, then nothing: the kart stands on the
            grid until TIME runs out, and the game goes back by itself.
  versus    two linked copies (MKGP2PC_LINK_MODE=network): both join, both
            drive to the goal, no input afterwards.
  versus3, versus4
            the same with three and four linked copies (not run by
            default: they are not part of the sync's checks).

--course N[r] makes the linked checks race slot N of the course select (0
to 15, r: reverse) in place of the default one (the pipeline census of the
versus courses, census.md 84).

The no-graphics executable (build/pc-census/mkgp2-nogfx) is the default and
takes a few minutes for everything; --exe build/pc-gfx/cmake/mkgp2-gfx runs
the full one, each copy in its own Xvfb display (xvfb-run), which is several
times slower.

--exe port/tools/wine_nogfx.sh plays the Windows executable under Wine; two
names with a comma between them give linked copies of two builds (then with
--realtime, or the faster build's kart laps the other).

Each copy runs in its own folder under --work and logs to log.txt there.
Exit status 0 when every check passed.
"""
import argparse
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def status(c):
    text = " ".join(c.send("status")[1])
    return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", text)}, text


class Copies:
    def __init__(self, args, name, count, linked, cards=None):
        """cards: {copy: card file} fits a card unit to those copies."""
        self.procs, self.cs, self.dirs, self.cmds = [], [], [], []
        exes = args.exe.split(",")
        gfx = "gfx" in os.path.basename(args.exe).replace("nogfx", "")
        for k in range(count):   # a copy left over from another run would answer in the new one's place
            with socket.socket() as probe:
                if probe.connect_ex(("127.0.0.1", args.control + k)) == 0:
                    raise RuntimeError(f"something listens on control port {args.control + k} already")
        for k in range(count):
            d = os.path.abspath(os.path.join(args.work, name, f"cab{k}"))
            shutil.rmtree(d, ignore_errors=True)
            os.makedirs(d)
            self.dirs.append(d)
            env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(args.control + k),
                       MKGP2PC_CARD="0", SDL_AUDIODRIVER="dummy", **({"MKGP2PC_HZ": "60"} if getattr(args, "realtime", False) else {"MKGP2PC_FAST": "1"}))
            if linked:
                env.update(MKGP2PC_LINK_MODE="network", MKGP2PC_LINK_PORT=str(args.link_port), MKGP2PC_TRACE_LINK="1")
            else:
                env.update(MKGP2PC_LINK="0")
            if cards and k in cards:
                if cards[k] is not None:  # None: the unit with an empty slot (a card bought in the game)
                    shutil.copy(cards[k], os.path.join(d, "card.bin"))
                env.update(MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=os.path.join(d, "card.bin"))
            env.update(getattr(args, "copy_env", None) or {})
            exe = os.path.abspath(exes[k % len(exes)])
            desktop = getattr(args, "desktop", None)
            if gfx and desktop:
                # a screen of that size with a window manager: full screen and
                # window sizes as on a desktop (soak.py --desktop)
                cmd = ["xvfb-run", "-a", "-s", f"-screen 0 {desktop}x24", "sh", "-c", 'openbox >/dev/null 2>&1 & sleep 1; exec "$0"', exe]
            else:
                cmd = (["xvfb-run", "-a"] if gfx else []) + [exe]
            self.cmds.append((cmd, d, env))
            log = open(os.path.join(d, "log.txt"), "w")
            self.procs.append(subprocess.Popen(cmd, cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT,
                                               start_new_session=True))
        self.control = args.control
        for k in range(count):
            self.cs.append(self.connect(k))

    def connect(self, k):
        for _ in range(240):
            try:
                return Control(port=self.control + k, timeout=600.0)
            except Exception:
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ended before its control port opened (see {self.dirs[k]}/log.txt)")
                time.sleep(0.5)
        raise RuntimeError(f"copy {k + 1} does not answer on its control port")

    def restart(self, k):
        """Ends copy k (`quit`, as the window's close box) and starts it again
        in the same folder, with its card and settings; the log goes on."""
        try:
            self.cs[k].send("quit")
        except Exception:
            pass
        end = time.time() + 20
        while time.time() < end and self.procs[k].poll() is None:
            time.sleep(0.2)
        code = self.procs[k].poll()
        for sig in (signal.SIGTERM, signal.SIGKILL):
            try:
                os.killpg(self.procs[k].pid, sig)
            except Exception:
                pass
            time.sleep(1)
        cmd, d, env = self.cmds[k]
        log = open(os.path.join(d, "log.txt"), "a")
        self.procs[k] = subprocess.Popen(cmd, cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        self.cs[k] = self.connect(k)
        return code

    def alive(self):
        return all(p.poll() is None for p in self.procs)

    def all(self, command):
        return [c.send(command) for c in self.cs]

    def states(self):
        return [status(c) for c in self.cs]

    def met(self, st):
        """st (from states()): may the button be pressed, as far as the
        network entry screen goes? There it starts the game with those who
        are connected, so not before every copy is on that screen and
        counts all of them (the number it shows). The connections take real
        time, the ports one after the other; without the frame limit the
        screens come so quickly that a press every 40 frames closed each
        copy's entry screen for itself, and each raced alone."""
        scenes = [int(s.get("scene", "0")) if s.get("flow") == "3" else -1 for s, _ in st]
        if FLOW_ENTRY not in scenes:
            return True
        if min(scenes) < FLOW_ENTRY:
            return False
        for c, scene in zip(self.cs, scenes):
            if scene == FLOW_ENTRY:
                roles = " ".join(c.send("u32 " + ENTRY_ROLES)[1]).split()[-1]
                if [roles[i:i + 2] for i in range(0, 8, 2)].count("01") < len(self.cs):
                    return False
        return True

    def close(self):
        # The whole process group, and not politely for long: under xvfb-run
        # the game is a grandchild, and the full executable takes SIGTERM as
        # a request it may not get round to. A copy left behind keeps its
        # control port, and the next check would talk to it.
        # First `quit`: a copy that ends by itself runs its exit handlers
        # (the coverage build writes what it reached then).
        for c in self.cs:
            try:
                c.send("quit")
            except Exception:
                pass
        end = time.time() + 5
        while time.time() < end and any(p.poll() is None for p in self.procs):
            time.sleep(0.2)
        for sig, grace in ((signal.SIGTERM, 3), (signal.SIGKILL, 5)):
            for p in self.procs:
                try:
                    os.killpg(p.pid, sig)
                except Exception:
                    pass
            end = time.time() + grace
            while time.time() < end and any(group_alive(p.pid) for p in self.procs):
                time.sleep(0.2)


def group_alive(pgid):
    try:
        os.killpg(pgid, 0)
        return True
    except Exception:
        return False


def crashed(copies):
    """What the logs say when a copy is gone."""
    out = []
    for k, d in enumerate(copies.dirs):
        if copies.procs[k].poll() is not None:
            tail = open(os.path.join(d, "log.txt"), errors="replace").read().splitlines()[-12:]
            out.append(f"copy {k + 1} ended (status {copies.procs[k].returncode}):\n    " + "\n    ".join(tail))
    return "\n".join(out)


def out_of_time(last):
    """A linked race that is over without every kart at the goal: was that
    the game's own rule and nothing else? TIME is cut to 15 seconds when the
    first kart is at the goal, and a kart further behind than that is timed
    out. The copies of a linked race each step their own kart once per frame
    of their own, so under a software renderer, where the copies do not get
    the same number of frames, one kart falls behind however it is driven
    (measured 2026-12-24, census section 53: the client 49 frames to the
    host's 60 on the build after the sync, and as far behind on the build
    before it). That is not a fault of the game. What would be one is a kart
    whose laps are not counted (the fault of 2026-12-22), so: yes only if a
    kart is at the goal, TIME is at zero, and every other kart is on the lap
    the winner finished. Returns the note for the report, or None."""
    karts = []
    for line in last:
        m = re.search(r"node (-?\d+) lap (-?\d+) rank (\d+)\b.* time ([\d.]+) ended (\d)", line)
        if m is None:
            return None
        karts.append((int(m.group(1)), int(m.group(2)), float(m.group(4)), m.group(5) == "1"))
    done = [k for k in karts if k[3]]
    rest = [k for k in karts if not k[3]]
    if not done or not rest or any(k[2] > 0 for k in karts):
        return None
    laps = max(k[1] for k in done)
    if any(k[1] != laps - 1 for k in rest):
        return None
    return "TIME ran out for %d of %d karts after the first goal, on the last lap at node %s (laps counted)" % (
        len(rest), len(karts), ", ".join(str(k[0]) for k in rest))


# --course: the linked game's course select (flow_course.cpp, scene
# FLOW_COURSE_BT). Each cabinet votes for the slot under its cursor; the
# host takes the most votes (PCBComm_ComputeSyncState). The cursor and the
# reverse flag are written into every copy's clFlowCourse while it is still
# selecting, and the next press of the item button decides as if chosen.
FLOW_COURSE_BT = "25"
FLOW_ENTRY = 7  # the first screen after the coin
# PcbSyncTable::roles, a byte for each cabinet: 1 (PCBROLE_ENTRY) while it
# waits on the entry screen (include/game/types/PcbSyncTable.h, clGame.h)
ENTRY_ROLES = "g_pcbSyncTable+4"
# g_flowDispatcher->current (clFlow) ->child (clFlowCourse): selection,
# state, reverse (include/game/types/FlowDispatcher.h, src/game/clFlow.cpp,
# include/game/clFlowCourse.h; the PC build keeps the layout)
FLOW_CURRENT, FLOW_CHILD = 0x08, 0x08
COURSE_SELECTION, COURSE_STATE, COURSE_REVERSE = 0x08, 0x0C, 0x1C
STATE_SELECT = 1


def course_choice(text):
    """--course N or Nr: slot N (0 to 15, two to a cup in the order of the
    screen: short, long) of the versus course select, r for reverse."""
    reverse = text.endswith("r")
    n = int(text[:-1] if reverse else text)
    if not 0 <= n <= 15:
        raise argparse.ArgumentTypeError("the course slot is 0 to 15")
    return n, int(reverse)


def word(c, where):
    m = re.search(r":\s*([0-9a-f]{8})", " ".join(c.send(f"u32 {where}")[1]))
    return int(m.group(1), 16) if m else None


def choose_course(choice, copies, st, chosen):
    """Puts every copy's cursor on the slot asked for, once, while it selects."""
    for k, (s, _) in enumerate(st):
        if k in chosen or s.get("scene") != FLOW_COURSE_BT:
            continue
        c = copies.cs[k]
        flow = word(c, "g_flowDispatcher")
        current = word(c, flow + FLOW_CURRENT) if flow else None
        child = word(c, current + FLOW_CHILD) if current else None
        if not child or word(c, child + COURSE_STATE) != STATE_SELECT:
            continue
        c.send(f"w32 {child + COURSE_SELECTION} {choice[0]}")
        c.send(f"w32 {child + COURSE_REVERSE} {choice[1]}")
        chosen.add(k)


def run(args, name, count, drive):
    linked = count > 1
    copies = Copies(args, name, count, linked)
    try:
        copies.all("wait 600")  # the attract loop
        copies.all("coin")
        if not linked:
            copies.all("coin")
        copies.cs[0].send("wait 600" if linked else "wait 300")   # (linked copies find each other meanwhile)
        start = time.time()
        chosen = set()
        in_menus = set()
        selecting = entering = False
        while True:
            if selecting or entering:
                # no press while a copy's cursor is still to be set, nor
                # on the entry screen before the copies have met there
                copies.cs[0].send("wait 10")
            else:
                copies.all("press item 4")
                copies.cs[0].send("wait 40")
            if not copies.alive():
                return False, "ended on the way to the race\n" + crashed(copies)
            st = copies.states()
            if args.course is not None:
                choose_course(args.course, copies, st, chosen)
                selecting = any(k not in chosen and s.get("scene") == FLOW_COURSE_BT for k, (s, _) in enumerate(st))
            # (a race before the menus is the attract loop's demonstration
            # race, met when the coin came during it: not this race)
            for k, (s, _) in enumerate(st):
                if s.get("flow") == "3" and int(s.get("scene", "0")) >= FLOW_ENTRY:
                    in_menus.add(k)
            entering = linked and not copies.met(st)
            if len(in_menus) == count and all(s.get("flow") == "4" and s.get("race_started", "1") != "0" for s, _ in st):
                break
            if time.time() - start > args.limit:
                return False, "the race did not start: " + "; ".join(t for _, t in st)
        say(f"{name}: in the race ({time.time() - start:.0f} s)")
        if linked:
            copies.cs[0].send("wait 300")
            karts = [len([line for line in c.send("karts")[1] if "node" in line]) for c in copies.cs]
            if karts != [count] * count:
                return False, f"the copies do not race each other: karts {karts}"
        if drive:
            copies.all("autodrive on")
        start = time.time()
        ended = False
        last = []
        note = ""
        while time.time() - start < args.limit * 12:
            time.sleep(2)
            if not copies.alive():
                return False, "ended during or after the race\n" + crashed(copies)
            st = copies.states()
            if drive and not ended and all(s.get("flow") == "4" for s, _ in st):
                # (for the report when the race is over without a goal: where
                # the karts were and what the clock said, last seen)
                now = ["%s time %s ended %s" % (" ".join(line for line in c.send("karts")[1] if "own" in line)[:100],
                                                  s.get("time", "?"), s.get("race_ended", "?"))
                        for c, (s, _) in zip(copies.cs, st)]
                if all("node" in line for line in now): # (none once a copy clears its race away)
                    last = now
            if not ended and all(s.get("race_ended") == "1" for s, _ in st):
                ended = True
                ranks = [" ".join(line for line in c.send("karts")[1] if "own" in line)[:100] for c in copies.cs]
                say(f"{name}: race over ({time.time() - start:.0f} s): {ranks}")
            if all(s.get("flow") == "3" and s.get("scene") == "2" for s, _ in st):
                if drive and not ended:
                    late = out_of_time(last)
                    if late is None:
                        return False, "back in the attract loop without the race having ended; last seen in the race: %s" % last
                    note = "; " + late
                copies.cs[0].send("wait 300")
                if not copies.alive():
                    return False, "ended in the attract loop\n" + crashed(copies)
                return True, f"back in the attract loop after {time.time() - start:.0f} s{note}"
        return False, "not back in the attract loop: " + "; ".join(t for _, t in copies.states())
    finally:
        copies.close()


CHECKS = {"solo": (1, True), "timeout": (1, False), "versus": (2, True), "versus3": (3, True), "versus4": (4, True)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*", choices=[[]] + list(CHECKS), help="default: solo, timeout, versus")
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "sync_smoke"))
    ap.add_argument("--control", type=int, default=29711, help="control port of the first copy")
    ap.add_argument("--realtime", action="store_true",
                    help="60 frames a second in place of as many as possible: for copies of different speed, whose karts "
                         "each drive at their own copy's pace")
    ap.add_argument("--link-port", type=int, default=29520)
    ap.add_argument("--limit", type=float, default=150, help="seconds the way to the race may take (the rest: 12 times that)")
    ap.add_argument("--course", metavar="N[r]", type=course_choice,
                    help="linked checks: race slot N (0 to 15) of the course select, r for reverse, in place of the "
                         "default, written into the copies' cursor through the control port")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    bad = 0
    for name in args.checks or ["solo", "timeout", "versus"]:
        count, drive = CHECKS[name]
        try:
            ok, text = run(args, name, count, drive)
        except Exception as e:  # a copy that never came up, a dropped connection
            ok, text = False, f"{type(e).__name__}: {e}"
        say(f"{name}: {'PASS' if ok else 'FAIL'}: {text}")
        bad += not ok
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
