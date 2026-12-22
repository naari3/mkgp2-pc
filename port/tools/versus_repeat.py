#!/usr/bin/env python3
"""Several network versus games in a row in the same two processes.

Starts two copies of the game with MKGP2PC_LINK_MODE=network and the
development control port (docs/port/control.md), and then, as often as asked:
a coin in both, the item button until both are in the race, `autodrive on`,
and back to the attract loop. For every game it prints whether the two
copies raced each other (two karts and the versus course's path on both) or
not, and stops at the first game that does not start on both.

    python3 port/tools/versus_repeat.py --iso /path/to/the.iso --games 10

Made for the no-graphics executable (build/pc-census/mkgp2-nogfx), where a
game takes about 50 seconds; --exe names another one. Each copy runs in its
own folder under --work and writes its log there (log.txt, with the link
trace of MKGP2PC_TRACE_LINK=2).

Written for docs/port/cabinet_link.md, "A second network game in the same
run".
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def status(c):
    lines = c.send("status")[1]
    text = " ".join(lines)
    return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", text)}, text


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--games", type=int, default=5)
    ap.add_argument("--work", default="versus_repeat", help="folder for the two copies' folders and logs")
    ap.add_argument("--link-port", type=int, default=29500, help="MKGP2PC_LINK_PORT (another one per pair running at once)")
    ap.add_argument("--control", type=int, default=29701, help="control port of the first copy; the second takes the next")
    ap.add_argument("--coin-gap", type=int, default=0, help="frames between the first copy's coin and the second's")
    ap.add_argument("--title-sleep", type=float, default=0, help="seconds in the attract loop between two games")
    ap.add_argument("--limit", type=float, default=100, help="seconds a game may take to start on both copies")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")

    procs = []
    for k in range(2):
        d = os.path.join(args.work, f"cab{k}")
        os.makedirs(d, exist_ok=True)
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_LINK_MODE="network", MKGP2PC_TRACE_LINK="2",
                   MKGP2PC_CONTROL=str(args.control + k), MKGP2PC_LINK_PORT=str(args.link_port))
        log = open(os.path.join(d, "log.txt"), "w")
        procs.append(subprocess.Popen([os.path.abspath(args.exe)], cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT))
    linked = 0
    try:
        cs = []
        for k in range(2):
            for _ in range(120):
                try:
                    cs.append(Control(port=args.control + k, timeout=300.0))
                    break
                except Exception:
                    time.sleep(0.5)
            else:
                say(f"copy {k + 1} does not answer on its control port")
                return 2
        for c in cs:
            c.send("wait 600")  # the attract loop
        for game in range(1, args.games + 1):
            for k, c in enumerate(cs):
                c.send("coin")
                if k == 0 and args.coin_gap > 0:
                    c.send(f"wait {args.coin_gap}")
            cs[0].send("wait 600")
            start = time.time()
            both = False
            while time.time() - start < args.limit:
                for c in cs:
                    c.send("press item 4")
                cs[0].send("wait 40")
                if all(status(c)[0].get("flow") == "4" for c in cs):
                    both = True
                    break
            if not both:
                say(f"game {game}: NOT STARTED on both copies within {args.limit:.0f} s:", [status(c)[1] for c in cs])
                break
            for c in cs:
                c.send("autodrive on")
            cs[0].send("wait 300")
            karts = [len([line for line in c.send("karts")[1] if "node" in line]) for c in cs]
            nodes = [" ".join(c.send("path")[1][:1]) for c in cs]
            hosts = [status(c)[0].get("host") for c in cs]
            together = karts == [2, 2] and sorted(hosts) == ["0", "1"]
            linked += together
            say(f"game {game}: {'linked' if together else 'NOT LINKED'}: karts {karts}, host {hosts}, path {nodes}")
            start = time.time()
            back = False
            while time.time() - start < 600:
                time.sleep(1)
                for c in cs:
                    c.send("press item 4")
                if all(s.get("flow") == "3" and s.get("scene") == "2" for s in (status(c)[0] for c in cs)):
                    back = True
                    break
            if not back:
                say(f"game {game}: not back in the attract loop after 600 s:", [status(c)[1] for c in cs])
                break
            cs[0].send("wait 120")
            time.sleep(args.title_sleep)
        say(f"{linked} of {args.games} games linked")
        return 0 if linked == args.games else 1
    finally:
        for p in procs:
            p.terminate()
        for p in procs:
            try:
                p.wait(5)
            except Exception:
                p.kill()


if __name__ == "__main__":
    sys.exit(main())
