#!/usr/bin/env python3
"""Linked races one after another for a long time, with players leaving and
coming back, rooms made anew and waits at the title in between.

    python3 port/tools/link_soak.py --iso ISO --copies 2 --races 24
    python3 port/tools/link_soak.py --iso ISO --copies 4 --races 24 --room --seed 2

2 to 4 copies of the no-graphics build (MKGP2PC_HZ=60, real time: copies at
full speed drift apart) in network mode with the development control port
(docs/port/control.md) and the link probe (MKGP2PC_LINK_PROBE). A race: a
coin in every copy, the item button until all are in the race, every kart on
`autodrive`, until every copy has seen the goal of all karts; then back to
the title. Between races, chosen from --seed:

    race     nothing: the next race
    drop     in the next race one copy ends at once (SIGKILL) 15 to 60 s
             after the start; the others get the game's link error screen
             and are sent to the title (flow=3,0); the copy is started again
    rejoin   at the title one copy ends and is started again
    room     all copies end and start again with a new room name
             (--room: the rendezvous server src/local.js and fakestun.py run
             on 127.0.0.1; copies on one machine also meet without it, by
             their LAN announcement, so this checks leaving and making
             rooms on the server, not that only one room meets)
    wait     all copies stay at the title (attract loop) --wait seconds
    sitout   (3 or 4 copies) one copy, or with four one or two, stays at
             the title: the others race without it

Per race it writes: race clock speed (median, worst second), own input
delay (mean, worst), the item button delay (--items), retraces without a
step, whether every copy holds the same rank and laps for every kart, and
what the game counted for every kart (control port `tally`: items used,
items of the kart that hit, hits taken, hits the drift's shield took) and
whether every copy counted the same (a build without `tally` says nothing), and
after the race, per copy, address space, private memory, threads, handles
and the game's heap (control port `usage`), and the fixed tables a long run
must give back (`slots`: fails when one holds more at the end). At the end, per copy and per
start of that copy, the first and last samples: what grows from race to
race in a copy that ran throughout.

With --gfx the copies are the graphics build, each on an Xvfb display of
its own (Vulkan on the processor, so slow: give --limit room), as a
player starts it from the launcher: --card gives each a card (one of the
first game, which the game rewrites as this game's at the first entry),
--hires DIR the enlarged textures, --set NAME=VALUE more settings
(MKGP2PC_ASPECT=16:9), --same-folder runs all copies in one folder with one
card file, as two games started from the launcher of one installation do
(two players on one PC: MKGP2PC_PAD_PLAYER 1, 2, ...).

--arcade runs the arcade program's link instead (fixed cabinet numbers,
MKGP2PC_PCB_ID 1, 2, ... in copy order). --fast WHEN:WHO puts copies at full
speed as F10 does (control port `speed full`; the no-graphics build then
runs as fast as it can, far faster than the graphics build): WHEN is entry
(from the coin on) or race (10 s after the start), WHO a copy number or
all; given more than once, each applies. Every copy is back at 60 frames a
second when the race is over.

--between KIND has KIND between every two races instead of the choice by
--seed; --drop-who host|client says which copy a drop ends (the host is the
cabinet whose race the others follow). --error-title leaves the link error
screen to the copies (run with --set MKGP2PC_LINK_ERROR_TITLE=N, docs/port/
cabinet_link.md "When a cabinet leaves"): they are not sent to the title, and
the line says how long they took. --menu S (--gfx): S s into every race
without a drop the first copy (--menu-who) presses P (`pausekey`) and has the
port's menu open for 10 s (--menu-hold); with --set MKGP2PC_LINK_NOSTOP=1 the race goes on and ends
agreed, without it the others get the link error screen.

Exit status 0 when every race without a drop ended with all copies agreed,
and every drop ended in the link error screen for the others.
Written for docs/port/census.md section 95.
"""
import argparse
import os
import random
import re
import shutil
import signal
import socket
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from extra_plays import blank_card  # noqa: E402
from mkgp2ctl import Control  # noqa: E402
from link_conditions import BUTTON, PROBE, karts, status  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
RDV = os.path.join(ROOT, "port", "server", "rendezvous")
MB = 1048576.0
WHAT = {"race": 6, "drop": 1, "rejoin": 1, "room": 1, "wait": 1, "sitout": 2}
# the fixed tables a long run must give back (control port `slots`, soak.py)
SLOTS = ("os_threads", "os_queues", "os_alarms", "os_alarms_armed", "board_waiting", "board_answers", "link_sockets",
         "link_channels", "sdk_sockets_busy", "sdk_requests")
SHOWN = [("space_used", MB, "MB"), ("private", MB, "MB"), ("threads", 1, ""), ("handles", 1, ""), ("heap_used", 1024.0, "KB")]


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def kill_group(p):
    """The copy and what it started (Wine's processes under wine_nogfx.sh)."""
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except Exception:
        pass
    p.wait()


TALLY_KINDS = ("used", "hit_given", "hit_taken", "blocked", "hops", "boxes",
               "touched", "replayed", "missed", "unseen",  # MKGP2PC_LINK_HITS=owner, per screen
               "use_waits", "use_ms",  # own kart: item button down to the use
               "use_dropped",  # a use said by the kart's cabinet, not made here
               "box_ask", "roulette")  # a box asked for the kart's roulette; its roulette started


def tally(c):
    """The game's per-race counters of every kart (control port `tally`):
    {kart: (used, hit_given, hit_taken, blocked, hops, boxes, touched,
    replayed, missed, unseen)}; {} from a build without the command."""
    out = {}
    for t in c.send("tally")[1]:
        w = t.lstrip("= ").split()
        if len(w) >= 2 and w[0] == "kart":
            v = dict(zip(w[2::2] if w[2] != "own" else w[3::2], (w[3::2] if w[2] != "own" else w[4::2])))
            try:
                out[int(w[1])] = tuple(int(v.get(k, 0)) for k in TALLY_KINDS)
            except (KeyError, ValueError):
                return {}
    return out


def usage(c):
    try:
        lines = c.send("usage")[1] + c.send("slots")[1]
        return {k: int(v) for k, v in re.findall(r"(\w+) (\d+)", " ".join(lines))}
    except Exception:
        return {}


class Soak:
    def __init__(self, args):
        self.args = args
        self.n = args.copies
        self.procs, self.cs, self.logs = [None] * self.n, [None] * self.n, [None] * self.n
        self.gen = [0] * self.n           # how many times each copy was started
        self.xs = [None] * self.n         # --gfx: each copy's Xvfb
        self.samples = {}                 # (copy, start) -> usage after each race
        self.room = 1
        self.apart = 0                    # races whose copies counted items apart
        self.helpers = []
        if args.room:
            os.makedirs(args.work, exist_ok=True)
            self.helpers = [
                subprocess.Popen([sys.executable, "-I", os.path.join(RDV, "test", "fakestun.py"), "127.0.0.1",
                                  str(args.stun_port), str(args.stun_port + 1)],
                                 stdout=open(os.path.join(args.work, "stun.log"), "w"), stderr=subprocess.STDOUT),
                subprocess.Popen(["node", os.path.join(RDV, "src", "local.js"), str(args.server_port), "127.0.0.1"],
                                 stdout=open(os.path.join(args.work, "server.log"), "w"), stderr=subprocess.STDOUT),
            ]
            time.sleep(1)

    def start(self, k):
        d = os.path.join(self.args.work, "one" if self.args.same_folder else f"cab{k + 1}")
        os.makedirs(d, exist_ok=True)
        card = os.path.join(d, "card.bin")
        # one folder: the second game that inserts a card takes card.bin.2
        # (the first is locked by the first game), and so on (card_reader.c)
        mine = os.path.join(d, "card.bin.%d" % (k + 1)) if self.args.same_folder and k else card
        if self.args.card and not os.path.exists(mine):
            blank_card(mine, 1)  # an empty card of the first game
        for _ in range(60):  # a copy just ended under Wine lets its port go a little later
            with socket.socket() as probe:
                if probe.connect_ex(("127.0.0.1", self.args.control + k)) != 0:
                    break
            time.sleep(0.5)
        else:
            raise RuntimeError(f"something listens on control port {self.args.control + k} already")
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(self.args.iso), MKGP2PC_LINK_MODE="network",
                   MKGP2PC_TRACE_LINK="1", MKGP2PC_LINK_PROBE="1", MKGP2PC_HZ="60", MKGP2PC_CARD="0",
                   MKGP2PC_CONTROL=str(self.args.control + k), MKGP2PC_LINK_PORT=str(self.args.link_port),
                   MKGP2PC_LINK_DELAY=str(self.args.rtt // 2), MKGP2PC_LINK_JITTER=str(self.args.jitter),
                   MKGP2PC_LINK_LOSS=str(self.args.loss), XDG_DATA_HOME=d, SDL_AUDIO_DRIVER="dummy")
        if self.args.card:
            env.update(MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=card)
        if self.args.gfx:
            env.pop("MKGP2PC_HZ")
            display = f":{self.args.display + k}"
            if self.xs[k] is None:
                self.xs[k] = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], stdout=subprocess.DEVNULL,
                                              stderr=subprocess.DEVNULL, start_new_session=True)
                time.sleep(1)
            env.update(DISPLAY=display, MKGP2PC_ALLOW_CPU="1", MKGP2PC_BACKEND=os.environ.get("MKGP2PC_BACKEND", "vulkan"),
                       LP_NUM_THREADS="1", MKGP2PC_PAD_PLAYER=str(k + 1))
            env.pop("XAUTHORITY", None)
        if self.args.hires:
            env.update(MKGP2PC_HIRES="1", MKGP2PC_HIRES_DIR=os.path.abspath(self.args.hires))
        for kv in self.args.set:
            name, _, value = kv.partition("=")
            env[name] = value
        if self.args.arcade:
            env.update(MKGP2PC_LINK_MODE="arcade", MKGP2PC_PCB_ID=str(k + 1))
        if self.args.room:
            env.update(MKGP2PC_LINK_ROOM=f"soak {self.room}", MKGP2PC_LINK_SERVER=f"http://127.0.0.1:{self.args.server_port}",
                       MKGP2PC_LINK_STUN=f"127.0.0.1:{self.args.stun_port}")
            env.pop("MKGP2PC_PCB_ID", None)
        self.gen[k] += 1
        self.logs[k] = os.path.join(d, f"log{k + 1}_{self.gen[k]}.txt")
        self.procs[k] = subprocess.Popen([os.path.abspath(self.args.exe)], cwd=d, env=env, stdout=open(self.logs[k], "w"),
                                         stderr=subprocess.STDOUT, start_new_session=True)
        for _ in range(240):
            try:
                self.cs[k] = Control(port=self.args.control + k, timeout=600.0)
                break
            except Exception:
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ended before its control port opened ({self.logs[k]})")
                time.sleep(0.5)
        else:
            raise RuntimeError(f"copy {k + 1} does not answer on its control port")
        self.cs[k].send("wait 600")

    def stop(self, k):
        p = self.procs[k]
        if p is not None:
            kill_group(p)
        self.procs[k] = None
        try:
            if self.cs[k]:
                self.cs[k].close()
        except Exception:
            pass
        self.cs[k] = None

    def st(self, k):
        return status(self.cs[k]) or {}

    def to_title(self, ks, seconds):
        end, left = time.time() + seconds, set(ks)
        while left:
            if time.time() > end:
                raise RuntimeError("not back at the title: " + "; ".join(f"copy {k + 1} {self.st(k)}" for k in sorted(left)))
            for k in sorted(left):
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ENDED (exit {self.procs[k].returncode}), see {self.logs[k]}")
                s = self.st(k)
                if s.get("link_error") == "1" and not self.args.error_title:
                    self.cs[k].send("flow=3,0")
                if s.get("flow") == "3" and s.get("scene") == "2":
                    left.discard(k)
                else:
                    self.cs[k].send("wait 60")

    def fast(self, when):
        """`speed full` for the copies --fast names at this point."""
        for spec in self.args.fast:
            at, _, who = spec.partition(":")
            if at == when:
                for k in range(self.n) if who == "all" else [int(who) - 1]:
                    self.cs[k].send("speed full")

    def race(self, num, drop, ks=None):
        ks = list(range(self.n)) if ks is None else ks   # the copies that play; the others stay at the title
        n, cs = len(ks), [self.cs[k] for k in ks]
        self.fast("entry")
        for c in cs:
            c.send("coin")
            # a second apart, as players do (coin_together.py checks coins
            # in the same instant)
            time.sleep(1)
        if self.args.card:
            for c in cs:
                c.send("wait 30")
                c.send("card")
        for c in cs:
            c.send("wait 600")
        t0 = time.time()
        while not all(self.st(ks[k]).get("flow") == "4" for k in range(n)):
            if time.time() - t0 > 240:
                raise RuntimeError("NOT all copies in the race: %s" % [self.st(ks[k]) for k in range(n)])
            for c in cs:
                c.send("press item 4")
            cs[0].send("wait 40")
        t0 = time.time()
        while not all(self.st(ks[k]).get("race_started") == "1" for k in range(n)):
            if time.time() - t0 > 120:
                raise RuntimeError("the race did not start: %s" % [self.st(ks[k]) for k in range(n)])
            time.sleep(0.25)
        counts = [len([1 for t in cs[k].send("karts")[1] if "node" in t]) for k in range(n)]
        hosts = [self.st(ks[k]).get("host") for k in range(n)]
        together = counts == [n] * n and hosts.count("1") == 1
        for c in cs:
            c.send("autodrive on")
        start = time.time()
        faster = any(s.startswith("race:") for s in self.args.fast)
        marks = [os.path.getsize(self.logs[ks[k]]) for k in range(n)]
        dropped, drop_at = None, None
        if drop:
            dropped = self.random.randrange(n)
            drop_at = self.random.uniform(15, 60)
        gone, ended_at, held, settled, errored, last = set(), {}, {}, set(), {}, {}
        tallies = {}
        pressed = 0.0
        menu = None if drop or not self.args.menu else "wanted"   # --menu: the first copy's P and Esc in the race
        while time.time() - start < self.args.limit:
            # at full speed a copy is at the goal for less than a second
            time.sleep(0.2 if self.args.fast else 1)
            now = time.time() - start
            if faster and now >= 10:
                faster = False
                self.fast("race")
            if dropped is not None and dropped not in gone and now >= drop_at:
                if self.args.drop_who != "any":
                    # the host is the cabinet whose link the others follow
                    want = "1" if self.args.drop_who == "host" else "0"
                    fit = [k for k in range(n) if k not in gone and self.st(ks[k]).get("host") == want]
                    dropped = self.random.choice(fit) if fit else dropped
                kill_group(self.procs[ks[dropped]])
                gone.add(dropped)
            if menu == "wanted" and now >= self.args.menu:
                mc = cs[self.args.menu_who - 1]
                mc.send("pausekey")
                mc.send("menu")
                menu, menu_at = "open", now
            elif menu == "open" and now >= menu_at + self.args.menu_hold:
                s0 = self.st(ks[self.args.menu_who - 1])
                menu = f"menu {s0.get('menu')} paused {s0.get('paused')}"
                if s0.get("paused") == "1":
                    mc.send("resume")   # without MKGP2PC_LINK_NOSTOP the P key paused it
                if s0.get("menu") == "1":
                    mc.send("menu")
            if self.args.items and now - pressed >= self.args.items:
                pressed = now
                for k in range(n):
                    if k not in gone and k not in ended_at:
                        cs[k].send("press item 4")
            for k in range(n):
                if k in ended_at and k not in gone and k not in settled:
                    s = self.st(ks[k])
                    if s.get("flow") == "4":
                        v = karts(cs[k])
                        if v:
                            held[k] = v
                            tallies[k] = tally(cs[k])
                    if s.get("flow") != "4" or now - ended_at[k] > 60:
                        settled.add(k)
                if k in gone or k in ended_at:
                    continue
                if self.procs[ks[k]].poll() is not None:
                    raise RuntimeError(f"copy {ks[k] + 1} ENDED (exit {self.procs[ks[k]].returncode}), see {self.logs[ks[k]]}")
                s = self.st(ks[k])
                if s.get("link_error") == "1":
                    errored[k] = now
                    gone.add(k)
                elif s.get("race_ended") == "1":
                    ended_at[k] = now
                    held[k] = karts(cs[k])
                    tallies[k] = tally(cs[k])
                else:
                    last[k] = f"flow {s.get('flow')} scene {s.get('scene')} time {s.get('time')}"
            if all(k in gone or k in settled for k in range(n)):
                break
        speeds, delays, worst, still, buttons = [], [], 0, 0, []
        for k in range(n):
            if k == dropped:
                continue
            text = open(self.logs[ks[k]], errors="replace").read()[marks[k]:]
            probes = list(PROBE.finditer(text))
            speeds += [v for v in (float(m.group(2)) for m in probes[1:]) if v >= 0]
            delays += [int(m.group(4)) for m in probes if int(m.group(4)) >= 0]
            worst = max([worst] + [int(m.group(5)) for m in probes])
            still += sum(int(m.group(7)) for m in probes)
            buttons += [(int(m.group(1)), int(m.group(2)), int(m.group(3))) for m in BUTTON.finditer(text)]
        line = f"race {num:2d} {n} copies" + ("" if n == self.n else " (" + ",".join(str(k + 1) for k in ks) + ")") + \
            f" host {ks[hosts.index('1')] + 1 if '1' in hosts else '?'}"
        line += "" if together else f" NOT TOGETHER (karts {counts}, host {hosts})"
        if speeds:
            line += f", clock {statistics.median(speeds):.2f} (worst {min(speeds):.2f})"
        if delays:
            line += f", input {statistics.mean(delays):.0f} ms (worst {worst})"
        if buttons:
            presses = sum(c for _, _, c in buttons)
            if presses:
                line += f", item {sum(a * c for a, _, c in buttons) / presses:.0f} ms (worst {max(w for _, w, _ in buttons)})"
        line += f", {still} retraces without a step"
        ok = together
        if menu is not None:
            line += f"; copy {ks[self.args.menu_who - 1] + 1} pressed P and opened the menu for {self.args.menu_hold:.0f} s " \
                f"({menu} then)"
        if dropped is not None:
            others = [k for k in range(n) if k != dropped]
            fine = all(k in errored for k in others)
            line += f"; copy {ks[dropped] + 1} dropped at {drop_at:.0f} s, " + (
                "the others got the link error screen" if fine else
                "NOT all others got the link error screen: " + ", ".join(
                    f"copy {ks[k] + 1} {'error' if k in errored else 'ended' if k in ended_at else 'racing'}" for k in others))
            ok = ok and fine
        else:
            missing = [k for k in range(n) if k not in ended_at]
            views = [held[k] for k in sorted(held) if held.get(k)]
            order = [{i: (lp, rk) for i, (lp, rk, t, o) in v.items()} for v in views]
            same = len(views) == n and all(v == order[0] for v in order[1:])
            if missing:
                line += "; race NOT over for copies " + ",".join(f"{ks[k] + 1} (last seen {last.get(k)})" for k in missing)
                if errored:
                    line += " (link error screen: " + ",".join(str(ks[k] + 1) for k in sorted(errored)) + ")"
            line += "; ranks and laps " + ("agree" if same else "DIFFER")
            if same:
                apart = max([abs(v[i][2] - w[i][2]) for v in views for w in views for i in v if v[i][2] > 0 and w[i][2] > 0] or [0])
                line += f", times apart {apart:.3f} s"
                line += ", ranks " + "".join(str(order[0][i][1] + 1) for i in sorted(order[0]))
            ok = ok and same and not missing
            tv = [tallies[k] for k in sorted(tallies) if tallies.get(k)]
            if tv:
                # what the game counted for each kart: items used, items of
                # the kart that hit, hits taken, hits the drift's shield took
                karts_in = [i for i in range(4) if any(t.get(i, (0,) * 15)[:6] != (0,) * 6 for t in tv)]
                six = [{i: v[:6] for i, v in t.items()} for t in tv]
                agree = len(tv) == n and all(t == six[0] for t in six[1:])
                total = [sum(tv[0].get(i, (0,) * 15)[j] for i in karts_in) for j in range(4)]
                line += "; items used %d, hit %d, taken %d, shield %d: " % tuple(total)
                if agree:
                    line += "every copy counted the same"
                else:
                    self.apart += 1
                    line += "copies COUNTED APART " + " | ".join(
                        f"copy {ks[k] + 1}: " + " ".join("%d:%s" % (i, "/".join(map(str, tallies[k].get(i, (0,) * 15)[:6]))) for i in karts_in)
                        for k in sorted(tallies) if tallies.get(k))
                own = [sum(t.get(i, (0,) * 15)[j] for t in tv for i in range(4)) for j in range(6, 10)]
                waits = [sum(v[10] for v in t.values()) for t in tv]
                if sum(waits):
                    # each copy counts these for its own kart only: item button down to the item going
                    line += "; own item button to use %.0f ms" % (sum(sum(v[11] for v in t.values()) for t in tv) / sum(waits))
                unmade = sum(v[12] for t in tv for v in t.values())
                if unmade:
                    line += "; uses said but not made %d" % unmade
                if any(v[13] or v[14] for t in tv for v in t.values()):
                    # item boxes that asked for a kart's roulette while it was free for one, and the
                    # roulettes it started, on each copy (a client starts them from the host's frame)
                    line += "; box asks/roulettes " + " ".join(
                        "%d:%s" % (i, ",".join("%d/%d" % (t.get(i, (0,) * 15)[13], t.get(i, (0,) * 15)[14]) for t in tv))
                        for i in karts_in)
                if any(own):
                    # MKGP2PC_LINK_HITS=owner, summed over the screens
                    line += "; hits of karts driven elsewhere: touched %d, said by their cabinet %d, " \
                        "touched but no hit %d, hit but not touched %d" % tuple(own)
        if self.args.fast:
            for k in range(n):
                if k not in gone:
                    cs[k].send("speed 60")
        if dropped is not None:
            self.stop(ks[dropped])
        alive = [k for k in range(n) if k != dropped]
        begun = time.time()
        self.to_title([ks[k] for k in alive], self.args.limit)
        if dropped is not None and self.args.error_title:
            line += f"; the others at the title by themselves {time.time() - begun:.0f} s after the race"
        if dropped is not None:
            self.start(ks[dropped])
            self.to_title([ks[dropped]], 120)
        return ok, line

    def sample(self, num):
        parts = []
        for k in range(self.n):
            u = usage(self.cs[k])
            self.samples.setdefault((k, self.gen[k]), []).append((num, u))
            if u:
                parts.append(f"{k + 1}: {u.get('space_used', 0) / MB:.0f}/{u.get('private', 0) / MB:.0f} MB "
                             f"thr {u.get('threads')} hnd {u.get('handles')} heap {u.get('heap_used', 0) / 1024:.0f}K "
                             "slots " + "/".join(str(u.get(s, "?")) for s in SLOTS))
        say("   usage " + " | ".join(parts))

    def run(self):
        r = self.random = random.Random(self.args.seed)
        for k in range(self.n):
            self.start(k)
        self.to_title(range(self.n), 120)
        bad, between = 0, "race"
        for num in range(1, self.args.races + 1):
            if between == "rejoin":
                k = r.randrange(self.n)
                self.stop(k)
                self.start(k)
                self.to_title([k], 120)
                say(f"   copy {k + 1} left at the title and came back")
            elif between == "room":
                for k in range(self.n):
                    self.stop(k)
                self.room += 1
                for k in range(self.n):
                    self.start(k)
                self.to_title(range(self.n), 120)
                say(f"   all copies started again" + (f" in room 'soak {self.room}'" if self.args.room else ""))
            elif between == "wait":
                time.sleep(self.args.wait)
                say(f"   waited {self.args.wait:.0f} s at the title")
                self.to_title(range(self.n), 120)
            ks = None
            if between == "sitout":
                # one copy, or with four one or two, stays at the title: the
                # others race without it (2 to 4 cabinets from race to race)
                ks = sorted(r.sample(range(self.n), self.n - r.randint(1, self.n - 2)))
            ok, line = self.race(num, between == "drop", ks)
            say(("    " if ok else "BAD ") + line + (" [drop]" if between == "drop" else ""))
            bad += not ok
            self.sample(num)
            between = r.choices(list(WHAT), list(WHAT.values()))[0] if num > 1 else "race"
            between = self.args.between or between
            if between == "sitout" and self.n < 3:
                between = "race"
        return bad

    def report(self):
        for (k, g), rows in sorted(self.samples.items()):
            rows = [(n, u) for n, u in rows if u]
            if len(rows) < 3:
                continue
            (n0, a), (n1, b) = rows[1], rows[-1]   # the first race loads what stays
            say(f"copy {k + 1}, start {g}: after race {n0} -> after race {n1} ({len(rows)} samples): " + ", ".join(
                f"{name} {a.get(name, 0) / unit:.0f} -> {b.get(name, 0) / unit:.0f}{u}" for name, unit, u in SHOWN))

    def grown(self):
        """The fixed tables (SLOTS) that held more after the last race of a
        copy's start than after any race in the first half of it."""
        out = []
        for (k, g), rows in sorted(self.samples.items()):
            for name in SLOTS:
                v = [u[name] for _, u in rows[1:] if name in u]
                if len(v) >= 6 and v[-1] > max(v[:len(v) // 2]):
                    out.append(f"copy {k + 1} start {g} {name} " + " ".join(map(str, v)))
        return out

    def close(self):
        for k in range(self.n):
            self.stop(k)
        for x in self.xs:
            if x is not None:
                kill_group(x)
        for h in self.helpers:
            h.kill()
            h.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--copies", type=int, default=2, choices=[2, 3, 4])
    ap.add_argument("--races", type=int, default=24)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--wait", type=float, default=180, help="seconds at the title for `wait`")
    ap.add_argument("--room", action="store_true", help="room names through a local rendezvous server")
    ap.add_argument("--rtt", type=int, default=0)
    ap.add_argument("--jitter", type=int, default=0)
    ap.add_argument("--loss", type=int, default=0)
    ap.add_argument("--items", type=float, metavar="S", help="every S seconds each copy presses the item button")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "link_soak"))
    ap.add_argument("--link-port", type=int, default=29450)
    ap.add_argument("--control", type=int, default=29851)
    ap.add_argument("--server-port", type=int, default=8787)
    ap.add_argument("--stun-port", type=int, default=3478)
    ap.add_argument("--limit", type=float, default=420, help="seconds a race may take")
    ap.add_argument("--gfx", action="store_true", help="--exe is the graphics build: an Xvfb display each")
    ap.add_argument("--display", type=int, default=120, help="--gfx: the first display")
    ap.add_argument("--card", action="store_true", help="a card in each copy (a first-game card to begin with)")
    ap.add_argument("--hires", metavar="DIR", help="enlarged textures (MKGP2PC_HIRES=1)")
    ap.add_argument("--set", action="append", default=[], metavar="NAME=VALUE", help="another setting")
    ap.add_argument("--same-folder", action="store_true", help="all copies in one folder, one card file")
    ap.add_argument("--arcade", action="store_true", help="the arcade program's link, fixed cabinet numbers")
    ap.add_argument("--menu", type=float, metavar="S",
                    help="--gfx: S s into each race without a drop the first copy presses P and has the menu open for 10 s")
    ap.add_argument("--menu-hold", type=float, default=10, metavar="S", help="--menu: so many seconds")
    ap.add_argument("--menu-who", type=int, default=1, metavar="N", help="--menu: the copy that does it")
    ap.add_argument("--between", choices=list(WHAT), help="this between every two races, not a random choice")
    ap.add_argument("--drop-who", choices=["any", "host", "client"], default="any", help="which copy a drop ends")
    ap.add_argument("--error-title", action="store_true",
                    help="the copies leave the link error screen by themselves (with --set MKGP2PC_LINK_ERROR_TITLE=N)")
    ap.add_argument("--fast", action="append", default=[], metavar="WHEN:WHO",
                    help="full speed (F10): WHEN entry|race, WHO a copy number or all")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    args.work = os.path.abspath(args.work)
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    s = Soak(args)
    try:
        bad = s.run()
        result = "PASS" if bad == 0 else f"{bad} races BAD"
    except Exception as e:
        result = f"FAILED: {e}"
    finally:
        s.close()
    s.report()
    grew = s.grown()
    if grew and result == "PASS":
        result = "FAILED: taken and not given back: " + "; ".join(grew)
    say(result)
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
