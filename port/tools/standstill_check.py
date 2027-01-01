#!/usr/bin/env python3
"""Is a game that merely stood still taken for one that hangs?

    python3 port/tools/standstill_check.py --iso /path/to/the.iso [solo,entry,race,disc]

The stall watch (port/gfx/video_aurora.c) writes a "hang:" line and a folder
when the game's thread has not come back for 10 s. That must not happen when
the computer slept or the other cabinet did (docs/port/interruptions.md).
SIGSTOP stands for the sleep: nothing of the program runs, its clocks go on.

  solo    one copy from the title to the goal, stopped again and again at
          random places, 4 s each and once 15 s
  entry   two linked copies, one stopped for 15 s on the way to the race
  race    the same in the race
  disc    one copy whose disc image does not answer for 15 s in a race

The executable with graphics, drawing nothing (MKGP2PC_BACKEND=null), at the
game's pace. Every copy has to be free of "hang:" lines; a stopped one has to
say "standstill:" for each stop. Side by side, about 7 minutes. Linux.
"""
import argparse
import concurrent.futures
import os
import random
import signal
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import mkgp2ctl  # noqa: E402
import sync_smoke  # noqa: E402

GFX = os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx")


def game_pid(folder):
    """The game's process working in `folder` (under xvfb-run and its first process)."""
    found = []
    for p in os.listdir("/proc"):
        try:
            if os.path.realpath(f"/proc/{p}/cwd") == folder and "mkgp2-gfx" in os.readlink(f"/proc/{p}/exe"):
                found.append(int(p))
        except (OSError, ValueError):
            pass
    return max(found)


def stop(pid, seconds):
    os.kill(pid, signal.SIGSTOP)
    time.sleep(seconds)
    os.kill(pid, signal.SIGCONT)


def play(args, name, n):
    """One check; (passed, a line to print)."""
    linked = name in ("entry", "race")
    a = argparse.Namespace(exe=GFX, iso=args.iso, work=args.work, control=args.control + 10 * n, link_port=args.link_port + 20 * n,
                           realtime=True, limit=150, course=None)
    dirs = [os.path.join(os.path.abspath(args.work), name, f"cab{k}") for k in range(2 if linked else 1)]
    log = os.path.join(dirs[0], "log.txt")
    with concurrent.futures.ThreadPoolExecutor(1) as pool:
        race = pool.submit(sync_smoke.run, a, name, len(dirs), True)
        rng, stops, began = random.Random(args.seed), 0, time.time()

        def wait(seconds, mark=None):
            """False when the play is over first."""
            end = time.time() + seconds
            while time.time() < end and not race.done():
                if mark and os.path.exists(log) and mark in open(log, errors="replace").read():
                    return True
                time.sleep(0.2)
            return not mark and not race.done()

        if name == "solo":
            wait(200, "boot: start-up screens end")
            while stops < 24 and wait(rng.uniform(3, 9)):
                stop(game_pid(dirs[0]), 15 if stops % 8 == 5 else 4)
                stops += 1
        elif name == "entry":
            wait(200, "link: scene 0x7") and wait(1)
            stop(game_pid(dirs[0]), 15)
            stops = 1
        else:
            while not race.done() and f"{name}: in the race" not in said:
                time.sleep(0.2)
            wait(20)
            if name == "disc":
                fault = os.path.join(dirs[0], "fault")
                open(fault, "w").close()
                time.sleep(15)
                os.remove(fault)
            else:
                stop(game_pid(dirs[0]), 15)
                stops = 1
        if linked:
            # A copy left behind stays on the link error screen for good, as
            # on the cabinet: half a minute is enough, then both are ended.
            wait(30)
            for d in dirs:
                os.kill(game_pid(d), signal.SIGKILL)
        try:
            ok, text = race.result()
        except (OSError, mkgp2ctl.ControlError) as e:
            if not linked:
                raise
            ok, text = False, str(e)
    bad = []
    for k, d in enumerate(dirs):
        lines = open(os.path.join(d, "log.txt"), errors="replace").read().splitlines()
        bad += [f"copy {k + 1}: {l[:300]}" for l in lines if l.startswith("hang:")]
        still = sum(l.startswith("standstill:") for l in lines)
        want = stops if k == 0 else 0
        if still != want:
            bad.append(f"copy {k + 1}: stopped {want} times, {still} standstill lines")
        if name == "disc" and not any("can be read again" in l for l in lines):
            bad.append("the disc's failure was not noticed")
    # (linked copies lose each other over 15 s: the race need not end as usual)
    if not ok and not linked:
        bad.append(text)
    return not bad, f"{name}: {stops} stops, {time.time() - began:.0f} s; {'ended by this check' if linked else text[:200]}" + "".join("\n    WRONG " + b for b in bad)


said = ""


def say(*words):
    global said
    said += " ".join(map(str, words)) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="?", default="solo,entry,race,disc")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "standstill_check"))
    ap.add_argument("--control", type=int, default=34500)
    ap.add_argument("--link-port", type=int, default=34700)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    sync_smoke.say = say
    os.environ.update(MKGP2PC_BACKEND="null", MKGP2PC_ALLOW_CPU="1", SDL_AUDIO_DRIVER="dummy", MKGP2PC_DISC_FAULT="fault")
    names = args.checks.split(",")
    with concurrent.futures.ThreadPoolExecutor(len(names)) as pool:
        jobs = [pool.submit(play, args, name, n) for n, name in enumerate(names)]
        results = [j.result() for j in concurrent.futures.as_completed(jobs) if print(j.result()[1], flush=True) is None]
    passed = all(ok for ok, _ in results)
    print("standstill_check:", "PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
