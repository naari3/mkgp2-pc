#!/usr/bin/env python3
"""A client cabinet leaves a linked play, at a chosen place: with
MKGP2PC_LINK_STAY=1 the others go on without it (docs/port/cabinet_link.md,
"When a cabinet leaves").

    python3 port/tools/stay_check.py --iso ISO --copies 3 --where race
    python3 port/tools/stay_check.py --iso ISO --copies 4 --where all --rtt 100 --jitter 20 --loss 5

2 to 4 copies of the no-graphics build, as link_soak.py starts them (network
mode, 60 frames a second, the control port), with MKGP2PC_LINK_STAY=1 (--off:
without it, where every other copy should show the link error screen). Each
trial: a coin in every copy, the item button until all are in the race,
every kart on `autodrive`; one copy that is not the host ends at once
(SIGKILL) at --where:

    entry    in the entry, 2 s after the last coin (before the play is
             settled): the others play without it, a race of one kart fewer
    select   after the entry, in the selection screens
    race     15 to 45 s into the race: its kart drives on by itself
    result   on the results screen after the race
    rematch  after a race all together, every copy takes the next linked
             race (a coin after it); one leaves while they wait for each
             other in its entry: the others race the next one without it
    continue (3 or 4 copies) the same, but one copy takes no coin (its
             play is over); the others wait for each other in the entry of
             the next race, and one of them leaves there

all: each of them in turn. After each trial the copy that left is started
again and all race once more together (the link forgets who left).

Per trial it checks that no other copy showed the link error screen, that
the race ended on every other copy with the same ranks and laps for every
kart, that the others came back to the title by themselves, and the race
after. --late N:S has copy N drive only from S s into the race on (race:
the one who leaves is then the client ahead, so that its kart, driven on by
the host, is likely to finish ahead of copy N, which the card rule is
about). --copy-set N:NAME=VALUE gives copy N a setting of its own (after
--set): switches that differ between cabinets. A copy with
MKGP2PC_LINK_STAY=0 makes every trial expect the link error on all the
others (every cabinet of a play must have the switch). It lists the copies' "link: ..." lines (what each decided). With
--card each copy has a card, and the line says which place counted on it.
Exit status 0 when every trial passed.
"""
import argparse
import os
import random
import re
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from link_conditions import karts  # noqa: E402
from link_soak import ROOT, Soak, kill_group, say, tally  # noqa: E402

PLACES = ("entry", "select", "race", "result", "rematch", "continue")
SAID = re.compile(r"^link: (cabinet \d left.*|the host, .*|on the card .*)$", re.M)


class Leave(Soak):
    def start(self, k):
        # --copy-set: this copy's own settings after the common ones
        common = self.args.set
        self.args.set = common + [kv.partition(":")[2] for kv in self.args.copy_set
                                  if kv.partition(":")[0] == str(k + 1)]
        try:
            super().start(k)
        finally:
            self.args.set = common

    def trial(self, where, off):
        n, cs = self.n, self.cs
        marks = [os.path.getsize(self.logs[k]) for k in range(n)]
        for c in cs:
            c.send("coin")
            time.sleep(1)
        if self.args.card:
            for c in cs:
                c.send("wait 30")
                c.send("card")
        for c in cs:
            c.send("wait 600")
        gone, errored, seen = None, set(), {}
        t0 = time.time()

        def leave(k, why):
            nonlocal gone
            kill_group(self.procs[k])
            gone = k
            say(f"   copy {k + 1} ({why}) ends")

        def watch():
            for k in range(n):
                if k == gone:
                    continue
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ENDED (exit {self.procs[k].returncode}), see {self.logs[k]}")
                s = self.st(k)
                seen[k] = s
                if s.get("link_error") == "1":
                    errored.add(k)

        if where == "entry":
            time.sleep(2)
            # the highest cabinet number is never the host
            cab = {k: int(self.st(k).get("cabinet", -1)) for k in range(n)}
            leave(max(cab, key=cab.get), f"cabinet {max(cab.values())}, in the entry")
        gone_too = []   # continue: the copy whose play ended without a coin
        alive = lambda: [k for k in range(n) if k != gone and k not in gone_too]   # noqa: E731

        def play(where, coin=None):
            t0 = time.time()
            while not all(seen.get(k, {}).get("flow") == "4" for k in alive()):
                if time.time() - t0 > 240 or errored:
                    break
                watch()
                # the selection screens: character (13) to the course roulette (34)
                if where == "select" and gone is None and all(13 <= int(seen.get(k, {}).get("scene", 0)) <= 34
                                                             for k in range(n)):
                    hosts = [k for k in range(n) if seen[k].get("host") == "1"]
                    if hosts:
                        leave(self.random.choice([k for k in range(n) if k not in hosts]),
                              f"not the host, on screen {seen[0].get('scene')}")
                        continue
                for k in alive():
                    cs[k].send("press item 4")
                cs[alive()[0]].send("wait 40")
            t1 = time.time()
            while not errored and not all(seen.get(k, {}).get("race_started") == "1" for k in alive()):
                if time.time() - t1 > 120:
                    raise RuntimeError("the race did not start: %s" % [seen.get(k) for k in alive()])
                watch()
                time.sleep(0.25)
            counts = {k: len([1 for t in cs[k].send("karts")[1] if "node" in t]) for k in alive()}
            late, late_at = (int(self.args.late.split(":")[0]) - 1, float(self.args.late.split(":")[1])) \
                if self.args.late else (None, 0)
            for k in alive():
                if k != late:
                    cs[k].send("autodrive on")
            start, ended, held, drop_at = time.time(), {}, {}, self.random.uniform(15, 45)
            tallies = {}
            while not errored and time.time() - start < self.args.limit:
                time.sleep(1)
                if late is not None and late in alive() and late_at and time.time() - start >= late_at:
                    cs[late].send("autodrive on")
                    late_at = 0
                if where == "race" and gone is None and time.time() - start >= drop_at:
                    # the client ahead of the others: its kart, driven on by
                    # the host, then likely finishes ahead of someone, which
                    # the card rule is about
                    ahead = {}
                    for k in range(n):
                        if seen.get(k, {}).get("host") != "1" and k != late:
                            own = [rk for lp, rk, t, o in (karts(cs[k]) or {}).values() if o]
                            ahead[k] = own[0] if own else 9
                    k = min(ahead, key=ahead.get)
                    leave(k, f"not the host, {drop_at:.0f} s into the race, in place {ahead[k] + 1}")
                watch()
                for k in alive():
                    if k not in ended and seen[k].get("race_ended") == "1":
                        ended[k] = time.time()
                        if coin is not None and coin(k):
                            cs[k].send("coin")   # for the next race, before the screens after this one
                    # the newest view in the race (the race ends when every
                    # kart is at the goal, so the last one holds them all)
                    if seen[k].get("flow") == "4" and seen[k].get("race_started") == "1":
                        v = karts(cs[k])
                        if v:
                            held[k] = v
                            tallies[k] = tally(cs[k])
                if len(ended) == len(alive()) and all(seen[k].get("flow") != "4" for k in alive()):
                    break
            return counts, held, tallies

        def target(k):
            """The copy's sync target (g_syncTarget), -1 unknown."""
            try:
                m = re.search(r":\s*([0-9a-f]{8})", " ".join(cs[k].send("u32 g_syncTarget")[1]))
                return int(m.group(1), 16) if m else -1
            except Exception:
                return -1

        if where in ("rematch", "continue"):
            # a race all together; then the players take the next linked
            # race (a coin after it) and wait for each other in its entry
            # (FLOW_ENTRY_BT), where one of them leaves. rematch: all of
            # them go on; continue: all but one
            def stays():
                """continue: the copy of the highest cabinet takes no coin (never the host)"""
                if where != "continue":
                    return None
                cab = {k: int(seen.get(k, {}).get("cabinet", -1)) for k in range(n)}
                return max(cab, key=cab.get)

            play(None, lambda k: k != stays())
            hosts = [k for k in range(n) if seen.get(k, {}).get("host") == "1"]
            stays = stays()
            waiting = [k for k in alive() if k != stays]
            wanted = (48, 49, 50)   # FLOW_FIGURE_BT, FLOW_ENTRY_BT (the wait for the others) and the step after
            t2 = time.time()
            while not errored and time.time() - t2 < 180:
                watch()
                at = {k: target(k) for k in waiting}
                if all(v in wanted for v in at.values()):
                    break
                time.sleep(0.1)
            else:
                at = {}
            if errored or not at:
                raise RuntimeError("not waiting for the next race: %s" % [(seen.get(k), target(k)) for k in waiting])
            leave(self.random.choice([k for k in waiting if k not in hosts]),
                  "not the host, waiting for the next race (sync target %s)" % ",".join(hex(v) for v in at.values()))
            if stays is not None:
                self.to_title([stays], 240)   # its play over; it is not in the next race
                seen.pop(stays, None)
                gone_too.append(stays)
            counts, held, tallies = play(None)
        else:
            counts, held, tallies = play(where)
        if where == "result" and not errored:
            # the results screen: every copy has left the race scene
            time.sleep(2)
            hosts = [k for k in range(n) if seen.get(k, {}).get("host") == "1"]
            leave(self.random.choice([k for k in range(n) if k not in hosts]),
                  f"not the host, after the race on screen {seen[0].get('scene')}")
        # the others: back at the title by themselves, no link error on the way
        back = time.time()
        while time.time() - back < 240:
            watch()
            if errored or all(seen[k].get("flow") == "3" and seen[k].get("scene") == "2" for k in alive()):
                break
            for k in alive():
                cs[k].send("wait 60")
            time.sleep(1)
        home = [k for k in alive() if seen[k].get("flow") == "3" and seen[k].get("scene") == "2"]
        views = [{i: (lp, rk) for i, (lp, rk, t, o) in held[k].items()} for k in alive() if k in held]
        same = len(views) == len(alive()) and all(v == views[0] for v in views[1:])
        said = {k: SAID.findall(open(self.logs[k], errors="replace").read()[marks[k]:]) for k in range(n)}
        line = f"{where:6s} {n} copies: copy {gone + 1 if gone is not None else '?'} left"
        line += "; race of " + ",".join(f"{counts[k]}" for k in sorted(counts)) + " karts"
        if off:
            ok = gone is not None and errored == set(alive())
            line += "; the others " + ("all got the link error screen (without the switch)" if ok else
                                       f"NOT all got the link error screen: {sorted(k + 1 for k in errored)}")
        else:
            ok = gone is not None and not errored and len(home) == len(alive()) and same
            line += "; link error screen on copies " + ",".join(str(k + 1) for k in sorted(errored)) if errored else \
                "; no link error"
            line += "; ranks and laps " + ("agree" if same else "DIFFER") + (
                " (" + "".join(str(views[0][i][1] + 1) for i in sorted(views[0])) + ")" if same and views else
                " " + " | ".join(f"copy {k + 1}: {held[k]}" for k in alive() if k in held))
            tv = [{i: v[:3] for i, v in tallies[k].items()} for k in alive() if tallies.get(k)]
            if len(tv) == len(alive()) and tv:
                used = all({i: v[0] for i, v in t.items()} == {i: v[0] for i, v in tv[0].items()} for t in tv)
                taken = all({i: v[2] for i, v in t.items()} == {i: v[2] for i, v in tv[0].items()} for t in tv)
                line += "; items used " + ("agree" if used else "apart") + ", hits taken " + ("agree" if taken else "apart")
            line += "; the others back at the title" if len(home) == len(alive()) else \
                "; NOT back at the title: " + ", ".join(f"copy {k + 1} {seen[k]}" for k in alive() if k not in home)
        say(("    " if ok else "BAD ") + line)
        for k in range(n):
            for t in said[k]:
                say(f"      copy {k + 1}: {t}")
        # the copy that left comes back; all race once more together
        for k in alive():
            if seen[k].get("link_error") == "1":
                cs[k].send("flow=3,0")
        if gone is not None:
            self.stop(gone)
            self.start(gone)
        self.to_title(range(n), 240)
        again, again_line = self.race(0, False)
        say(("    " if again else "BAD ") + "then all again: " + again_line)
        return ok and again


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--copies", type=int, default=3, choices=[2, 3, 4])
    ap.add_argument("--where", choices=PLACES + ("all",), default="all")
    ap.add_argument("--times", type=int, default=1, help="trials of each place")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--off", action="store_true", help="without MKGP2PC_LINK_STAY: the others get the link error")
    ap.add_argument("--rtt", type=int, default=0)
    ap.add_argument("--jitter", type=int, default=0)
    ap.add_argument("--loss", type=int, default=0)
    ap.add_argument("--card", action="store_true", help="a card in each copy")
    ap.add_argument("--late", metavar="N:S", help="copy N drives (autodrive) only from S s into each race on, so "
                    "that the kart of the one who leaves is likely to finish ahead of it (the card rule)")
    ap.add_argument("--set", action="append", default=[], metavar="NAME=VALUE", help="another setting")
    ap.add_argument("--copy-set", action="append", default=[], metavar="N:NAME=VALUE",
                    help="a setting of copy N only (after --set): switches that differ between cabinets")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "stay_check"))
    ap.add_argument("--link-port", type=int, default=29650)
    ap.add_argument("--control", type=int, default=29951)
    ap.add_argument("--limit", type=float, default=420, help="seconds a race may take")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    args.work = os.path.abspath(args.work)
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    if not args.off:
        args.set = ["MKGP2PC_LINK_STAY=1"] + args.set
    # a copy without the switch: every cabinet must have it, so the others
    # get the link error as without it
    off = args.off or any(kv.partition(":")[2].startswith("MKGP2PC_LINK_STAY=") and
                          not kv.partition(":")[2].endswith("=1") for kv in args.copy_set)
    # what link_soak.py's copies and races need besides
    for name, value in dict(room=False, gfx=False, hires=None, same_folder=False, arcade=False, menu=None,
                            items=None, fast=[], error_title=False, drop_who="any", display=120,
                            server_port=8787, stun_port=3478).items():
        setattr(args, name, value)
    s = Leave(args)
    s.random = random.Random(args.seed)
    bad = 0
    try:
        for k in range(s.n):
            s.start(k)
        s.to_title(range(s.n), 120)
        for _ in range(args.times):
            for where in PLACES if args.where == "all" else (args.where,):
                if where == "continue" and s.n < 3:
                    continue
                bad += not s.trial(where, off)
        result = "PASS" if bad == 0 else f"{bad} trials BAD"
    except Exception as e:
        result = f"FAILED: {e}"
    finally:
        s.close()
    say(result)
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
