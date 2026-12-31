#!/usr/bin/env python3
"""Is the port's game code still main.dol's? One command for after a sync.

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
    python3 port/tools/dol_check.py --iso THE.iso [--static] [--versus] [--more [NAME,...]] [--card FILE]

First dol_census.py (15 seconds): the functions, virtual slots, variables and
offsets each function uses. Then the lockstep build and six plays with
it at the same time (a solo race, a race that ends without the goal, the
attract loop, the test menu, one challenge game, and a race in which the
items that stick to a kart are handed out, ITEM_JIGEN_BAKUDAN_SMALL to
ITEM_MEMAI_KIN; about six minutes), the functions of
port/lockstep/calls_low.txt that no play calls, each called once in a copy
of a race (direct_call.py), and the report of lockstep_check.py.
`--static` stops after the first part; `--versus` adds a linked race. The
exit status is 0 when nothing new was found.

`--more` (by hand, not part of the daily sync: about three hours on
four cores) plays the rest of what the play scripts reach, three at a time:
the eight challenge games, every Grand Prix course (with its gimmicks) and
every time attack course, every item handed to the player and to computer
karts (sanitize_play.py, extra_plays.py giveitems), the developers' scenes,
the whole attract loop in parts (extra_plays.py attractparts), the test menu with its two hidden card pages, the card unit's faults with a
new card, and with `--card FILE` (a card.bin the game wrote, for example
build/dol_check/more_cardfaults/cardfault_new_ok/card.bin) the faults that need a card and
races with the card (item choice, card update). `--more gp,ta` plays those
groups only; MORE below lists them. The notes of all plays add up in one
report; port/tools/never_called.py lists the game functions none of them
called (docs/port/checker_reach.md).

docs/port/upstream_sync.md step 6 says what to do with a finding.
"""
import argparse
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "port", "tools")
EXE = os.path.join(ROOT, "build", "pc-census-lockstep", "mkgp2-nogfx")
WORK = os.path.join(ROOT, "build", "dol_check")


# --more: the play groups, each a list of plays (script, arguments)
MORE = {
    "challenge": lambda a: [["sanitize_play.py", "--jobs", "1", "ch"]],
    "gp": lambda a: [["sanitize_play.py", "--jobs", "1", "gp"]],
    "ta": lambda a: [["sanitize_play.py", "--jobs", "1", "ta"]],
    "items": lambda a: [["extra_plays.py", "--only", "0x01-0x4F", "--secs", "3000", "giveitems"],
                        ["extra_plays.py", "--only", "0x50-0x9E", "--secs", "3000", "giveitems"]],
    "devflows": lambda a: [["extra_plays.py", "devflows"]],
    # the whole attract loop: logos, ranking, sales pages, each play demo
    "attract": lambda a: [["extra_plays.py", "--secs", "900", "attractparts"]],
    "testmode": lambda a: [["extra_plays.py", "--newcard", "--hidden", "--rounds", "1", "testmode"]],
    "cardfaults": lambda a: [["extra_plays.py", "--only", "new_empty,new_dispense_system,new_print_error,new_write_error,new_silent,new_ok,gp1_v0,gp1_v1", "cardfaults"]]
                            + ([["extra_plays.py", "--card", os.path.abspath(a.card), "cardfaults"],
                                ["extra_plays.py", "--card", os.path.abspath(a.card), "--secs", "900", "items"]] if a.card else []),
}


def tool(name, *args, **kw):
    return subprocess.run([sys.executable, os.path.join(TOOLS, name), *args], cwd=ROOT, **kw).returncode


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--static", action="store_true", help="only the comparison without a play")
    ap.add_argument("--versus", action="store_true", help="a linked race too")
    ap.add_argument("--control", type=int, default=30100, help="first control port of the plays")
    ap.add_argument("--more", nargs="?", const=",".join(MORE), metavar="NAME,...", help="the long plays too (by hand): " + ", ".join(MORE))
    ap.add_argument("--card", help="--more: a card file for the plays with a card")
    ap.add_argument("--jobs", type=int, default=3, help="--more: plays at the same time")
    args = ap.parse_args()
    if not args.iso:
        ap.error("--iso or MKGP2_ISO is needed")
    iso = ["--iso", args.iso]
    bad = tool("dol_census.py", *iso)
    if args.static:
        return bad
    os.makedirs(WORK, exist_ok=True)
    with open(os.path.join(WORK, "build.txt"), "w") as log:
        if tool("link_census.py", "game", "sound", "ui", "util", "resource", "triforce", "sysdolphin", "--link", "--lockstep",
                stdout=log, stderr=log):
            print("the lockstep build failed: " + log.name)
            return 2
    if tool("lockstep_check.py", "table", *iso):
        return 2
    plays = [("solo", "sync_smoke.py", ["--limit", "500", "solo"]),
             ("continue", "extra_plays.py", ["continue"]),
             ("attract", "extra_plays.py", ["--secs", "200", "attract"]),
             ("testmode", "extra_plays.py", ["--region", "1", "--rounds", "1", "--inner", "60", "testmode"]),
             ("challenge", "sanitize_play.py", ["--only", "cup11", "ch"]),
             ("items", "extra_plays.py", ["--only", "0x2E-0x31", "--secs", "600", "giveitems"]),
             # functions no play calls, each called once in a copy of a race (direct_call.py)
             ("direct_low", "direct_call.py", ["--names", os.path.join(ROOT, "port", "lockstep", "calls_low.txt"), "--calls", "1"])]
    if args.versus:
        plays.append(("versus", "sync_smoke.py", ["--limit", "500", "--link-port", "29840", "versus"]))
    if args.more:
        names = args.more.split(",")
        bad_names = [n for n in names if n not in MORE]
        if bad_names:
            ap.error("--more: no play group " + ", ".join(bad_names))
        for n in names:
            for k, rest in enumerate(MORE[n](args)):
                plays.append(("more_%s%s" % (n, k or ""), rest[0], rest[1:]))
    env = dict(os.environ, MKGP2PC_LOCKSTEP=os.path.join(ROOT, "build", "lockstep", "table"))
    # the daily plays at once; the --more plays after them, --jobs at a time
    daily = len(plays) - sum(len(MORE[n](args)) for n in (args.more.split(",") if args.more else []))
    waiting, running, start = list(enumerate(plays)), [], time.time()
    while waiting or running:
        while waiting and (waiting[0][0] < daily or len(running) < max(1, args.jobs)):
            k, (name, script, rest) = waiting.pop(0)
            log = open(os.path.join(WORK, name + ".txt"), "w")
            running.append((name, log, subprocess.Popen(
                [sys.executable, os.path.join(TOOLS, script), *iso, "--exe", EXE, "--work", os.path.join(WORK, name),
                 "--control", str(args.control + 10 * k), *rest], cwd=ROOT, env=env, stdout=log, stderr=log, stdin=subprocess.DEVNULL)))
        time.sleep(2)
        for item in list(running):
            name, log, p = item
            if p.poll() is None:
                continue
            running.remove(item)
            if p.returncode:
                bad = 1
            print("%s: %s (%s, %d s)" % (name, "PASS" if not p.returncode else "FAILED", os.path.relpath(log.name, ROOT), time.time() - start), flush=True)
    return tool("lockstep_check.py", "report") or bad


if __name__ == "__main__":
    sys.exit(main())
