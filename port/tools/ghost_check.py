#!/usr/bin/env python3
"""Races every time attack course against the game's staff ghost and checks
that the ghost drives its recording to the end on the course's line.

    python3 port/tools/ghost_check.py --iso /path/to/the.iso [--exe EXE] [--jobs 4] [--only NAME]

The ghost (clGameTimeAttack, taNormalRecords / taReverseRecords, the
ta_*.bin files of the disc) races only at 150cc and only once the player's
card has the course's GHOST flag (PlayerData::completed[1][0][...]). Each
play goes to the time attack course as port/tools/sanitize_play.py does and,
on the screen before the race, also writes g_ccClass = 150cc and that flag
into g_playerData. TIME is held (the control port's `clock hold`) and the
player's kart stays on the grid (--drive lets the automatic driver race it).
Once a second the play reads the
ghost's entry in the time attack path manager (g_taPathManager, entry
g_taGhostHandle): its lap, its node and its position, and its distance to
the course path. A ghost that steers by garbage leaves
the line within seconds and does not finish (mkgp2-pc docs/port/census.md
section 59: only the first sixteenth of the recording was put in host byte
order).

A play passes when the ghost finishes all laps (the entry's lap counts the
laps done and reaches g_totalLaps at the goal)
with its replay counter (g_taGhostFrame) near the recording's length and
was never far from the path. Reported per course: laps, frames, the largest
distance from the path, and the sanitizer reports of that copy are in its
log.txt.
"""
import argparse
import concurrent.futures
import math
import os
import queue
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402
import sanitize_play  # noqa: E402

ROOT = sanitize_play.ROOT
# PlayerData::completed[2][8][4] at 0x28: [1] is the GHOST flag
COMPLETED = 0x28
# PathManager: entries of 0x98 bytes from 0x10 (port/platform/debug/control.c)
ENTRY0, ENTRY_SIZE = 0x10, 0x98
E_NODE, E_PX, E_TIME, E_LAP = 0x04, 0x0C, 0x4C, 0x50
AROUND = 299    # frames of a recording before the start and after the goal (295 to 302 in the 32 plays)
FAR = 600.0   # course units off the path that count as off the course (long jumps reach 511; before the fixes ghosts were thousands off)


def seg_dist(x, z, a, b):
    """Distance from (x, z) to the piece of path from a to b."""
    dx, dz = b[0] - a[0], b[1] - a[1]
    n = dx * dx + dz * dz
    t = 0.0 if n == 0 else max(0.0, min(1.0, ((x - a[0]) * dx + (z - a[1]) * dz) / n))
    return math.hypot(x - a[0] - t * dx, z - a[1] - t * dz)


def records():
    """{(cup - 1, long, reverse): frames} from the two record tables."""
    text = open(os.path.join(ROOT, "src", "game", "clGameTimeAttack.cpp"), encoding="utf-8").read()
    out = {}
    for table, rev in (("taNormalRecords", 0), ("taReverseRecords", 1)):
        body = text.split(table, 1)[1].split("};", 1)[0]
        rows = re.findall(r"\{\s*CHARA_\w+,\s*\"[^\"]+\",\s*(\d+),\s*([\d.]+)f", body)
        for i, (frames, secs) in enumerate(rows[:16]):
            out[(i // 2, i % 2, rev)] = int(frames), float(secs)
    return out


def plays():
    """The courses the time attack course menu offers (clFlowCourse::TickDecision):
    short and long, forwards and in reverse, of the eight cups; variant 0. The
    grand prix rounds with another variant change the road under the ghost."""
    return [("ta_cup%d_%s%s" % (cup, "long" if lng else "short", "R" if rev else ""), "ta", cup, lng + (4 if rev else 0), (lng, 0, rev))
            for cup in range(1, 9) for rev in (0, 1) for lng in (0, 1)]


def play(args, ports, spec, frames_of):
    port = ports.get()
    try:
        return play1(args, port, spec, frames_of)
    finally:
        ports.put(port)


def play1(args, port, spec, frames_of):
    name, _, cup, rnd, (long_round, variant, reverse) = spec
    frames, secs = frames_of.get((cup - 1, long_round, reverse), (None, 0.0))
    work = os.path.join(args.work, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
               MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy", MKGP2PC_FAST="1",
               ASAN_OPTIONS="halt_on_error=0:detect_leaks=0" + (":" + os.environ["ASAN_OPTIONS"] if os.environ.get("ASAN_OPTIONS") else ""),
               UBSAN_OPTIONS="print_stacktrace=1")
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=open(os.path.join(work, "log.txt"), "w"),
                         stderr=subprocess.STDOUT, start_new_session=True)
    index = long_round + (cup - 1) * 4 + reverse * 2
    try:
        c = None
        for _ in range(600):
            try:
                c = Control(port=port, timeout=900.0)
                break
            except Exception:
                if p.poll() is not None:
                    break
                time.sleep(0.5)
        if c is None:
            return name, "FAIL the control port did not answer"

        def val(cmd):
            r = c.send(cmd)
            try:
                return r[1][0].split()[-1]
            except Exception:
                return None

        def u32(where):
            v = val("u32 %s" % (hex(where) if isinstance(where, int) else where))
            return int(v, 16) if v else 0

        def f32(where):
            v = val("f32 %s" % hex(where))
            return float(v) if v else float("nan")

        def st():
            return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(c.send("status")[1])))

        def set_byte(addr, value):
            base, sh = addr & ~3, 8 * (addr & 3)
            w = u32(base)
            c.send("w32 %s %s" % (hex(base), hex((w & ~(0xFF << sh)) | (value << sh))))

        choice = {"g_cupId": cup, "g_roundIndex": rnd, "g_longRoundFlag": long_round,
                  "g_courseVariantIdx": variant, "g_reverseRoundFlag": reverse, "g_ccClass": 2}
        pd = int(val("sym g_playerData"), 16)
        c.send("wait 600")
        c.send("coin")
        c.send("coin")
        c.send("wait 300")
        start = time.time()
        while True:
            if p.poll() is not None:
                return name, "FAIL ended in the menus (status %s)" % p.returncode
            if time.time() - start > 300:
                return name, "FAIL the race did not start"
            d = st()
            if d.get("flow") == "4":
                break
            if d.get("scene") == "38":
                for n, v in choice.items():
                    c.send("w32 %s %d" % (n, v))
                set_byte(pd + COMPLETED + 32 + index, 1)
            held = d.get("scene") == "11"
            if held:
                c.send("hold cancel")
                c.send("wait 30")
            c.send("press item 4")
            c.send("wait 40")
            if held:
                c.send("release cancel")
        c.send("wait 200")
        car = u32("g_taGhostCar")
        if not car:
            return name, "FAIL no ghost in this race (g_taGhostCar 0)"
        nodes = []
        total = int((re.search(r"nodes (\d+)", " ".join(c.send("path")[1])) or [0, "0"])[1])
        for line in c.send("path 0 %d" % total)[1]:
            m = re.search(r"x (-?[\d.]+) y (-?[\d.]+) z (-?[\d.]+)", line)
            if m:
                nodes.append((float(m.group(1)), float(m.group(3))))
        c.send("clock hold")                # TIME stops: the race lasts until the ghost is done
        if args.drive:
            c.send("autodrive on plain")
        laps = u32("g_totalLaps")
        goal = 0.0
        far, last_lap, frame, t0 = 0.0, 0, 0, time.time()
        while time.time() - t0 < args.limit and p.poll() is None:
            time.sleep(args.step)
            d = st()
            mgr = u32("g_taPathManager")
            h = u32("g_taGhostHandle")
            if not mgr or d.get("flow") != "4":
                break
            e = mgr + ENTRY0 + h * ENTRY_SIZE
            lap = u32(e + E_LAP)
            px = u32(e + E_PX)
            frame = max(frame, u32("g_taGhostFrame"))
            if px and nodes and (frames is None or frame < frames):
                # in one command: with two the game goes on in between. Probably the reason for one reading of
                # 1,116 units "off the path" in a ghost that drove right (2027-01-01)
                x, _, z = (float(v) for v in " ".join(c.send("f32 %s 3" % hex(px))[1]).split(":")[-1].split()[-3:])
                dist = min(seg_dist(x, z, nodes[i], nodes[i - 1]) for i in range(len(nodes)))
                far = max(far, dist)
            if args.trace and px and nodes and frame < (frames or 1 << 30):
                print(name, "frame", frame, "lap", lap, "node", u32(e + E_NODE),
                      "at %.0f %.0f, %.0f from the path" % (x, z, dist), flush=True)
            last_lap = max(last_lap, lap if lap < 100 else 0)
            goal = f32(e + E_TIME)
            if last_lap >= laps or d.get("race_ended") == "1":
                break
        finished = last_lap >= laps
        ok = finished and far < FAR and (frames is None or abs(frames - 60 * goal - AROUND) <= 6)
        res = "%s ghost lap %d of %d, frame %d of %s, time %.3f (recorded %.1f), farthest from the path %.0f" % (
            "PASS" if ok else "FAIL", last_lap, laps, frame, frames, goal, secs, far)
        try:
            c.send("quit")
        except Exception:
            pass
        time.sleep(2)
        return name, res
    except Exception as ex:
        return name, "FAIL %s: %s (status %s)" % (type(ex).__name__, ex, p.poll())
    finally:
        try:
            os.killpg(p.pid, 9)
        except Exception:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-lockstep", "mkgp2-nogfx"),
                    help="default: the lockstep build, which is up to date after dol_check.py")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "ghost_check"))
    ap.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 2))
    ap.add_argument("--control", type=int, default=29850)
    ap.add_argument("--limit", type=float, default=900, help="seconds of race at most")
    ap.add_argument("--only", help="plays whose name contains this")
    ap.add_argument("--drive", action="store_true", help="the automatic driver races the player's kart too "
                    "(it can finish first and end the race)")
    ap.add_argument("--step", type=float, default=1.0, help="seconds between samples")
    ap.add_argument("--trace", action="store_true", help="print each sample (frame, lap, node, position)")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    frames_of = records()
    todo = [s for s in plays() if not args.only or args.only in s[0]]
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        ports = queue.Queue()
        for k in range(args.jobs):
            ports.put(args.control + k)
        futs = [ex.submit(play, args, ports, s, frames_of) for s in todo]
        for f in futs:
            name, res = f.result()
            sanitize_play.say("%s: %s" % (name, res))
            bad += not res.startswith("PASS")
    sanitize_play.say("%d of %d plays failed" % (bad, len(todo)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
