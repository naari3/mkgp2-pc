#!/usr/bin/env python3
"""Is the port's game code still main.dol's? One command for after a sync.

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
    python3 port/tools/dol_check.py --iso THE.iso [--static] [--versus]

First dol_census.py (15 seconds): the functions, virtual slots, variables and
offsets each function uses. Then the lockstep build and four plays with
it at the same time (a solo race, a race that ends without the goal, the
attract loop, the test menu; about four minutes), and the report of
lockstep_check.py. `--static` stops after the first part; `--versus` adds a
linked race. The exit status is 0 when nothing new was found.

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


def tool(name, *args, **kw):
    return subprocess.run([sys.executable, os.path.join(TOOLS, name), *args], cwd=ROOT, **kw).returncode


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--static", action="store_true", help="only the comparison without a play")
    ap.add_argument("--versus", action="store_true", help="a linked race too")
    ap.add_argument("--control", type=int, default=30100, help="first control port of the plays")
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
    plays = [("solo", "sync_smoke.py", ["solo"]),
             ("continue", "extra_plays.py", ["continue"]),
             ("attract", "extra_plays.py", ["--secs", "200", "attract"]),
             ("testmode", "extra_plays.py", ["--region", "1", "--rounds", "1", "--inner", "60", "testmode"])]
    if args.versus:
        plays.append(("versus", "sync_smoke.py", ["--link-port", "29840", "versus"]))
    env = dict(os.environ, MKGP2PC_LOCKSTEP=os.path.join(ROOT, "build", "lockstep", "table"))
    running, start = [], time.time()
    for k, (name, script, rest) in enumerate(plays):
        log = open(os.path.join(WORK, name + ".txt"), "w")
        running.append((name, log, subprocess.Popen(
            [sys.executable, os.path.join(TOOLS, script), *iso, "--exe", EXE, "--work", os.path.join(WORK, name),
             "--control", str(args.control + 10 * k), *rest], cwd=ROOT, env=env, stdout=log, stderr=log, stdin=subprocess.DEVNULL)))
    for name, log, p in running:
        if p.wait():
            bad = 1
        print("%s: %s (%s, %d s)" % (name, "PASS" if not p.returncode else "FAILED", os.path.relpath(log.name, ROOT), time.time() - start))
    return tool("lockstep_check.py", "report") or bad


if __name__ == "__main__":
    sys.exit(main())
