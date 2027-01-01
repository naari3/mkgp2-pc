#!/usr/bin/env python3
"""Players who press start at the same moment ("one, two, three, go") in
network versus: do they all end up in one race?

    python3 -I port/tools/coin_together.py --iso ISO --copies 4 --trials 10
    sudo python3 -I port/tools/coin_together.py --iso ISO --copies 4 --trials 10 --lan

2 to 4 copies of the no-graphics build (MKGP2PC_HZ=60) in network mode, as
the launcher starts them. Each trial: every copy waits at the title (the
link is off there, so nobody is heard), then all put a coin in and press
start in the same instant (one thread per copy behind a barrier, --spread
seconds apart at most; a coin at the title starts the game by itself). Then it is checked that every copy took a cabinet number of
its own and came into the entry screen, and, after the first copy closes the
entry, that every copy is in one race (each copy's `karts` lists every
cabinet). Then all go back to the title for the next trial.

Without --lan all copies run on this machine (several windows on one PC).
--other-exe EXE runs the last --other copies from another build, say one
from before the numbers were claimed, to see that old and new builds still
come together.

With --lan each copy is in a network namespace of its own on one bridge
(10.77.0.k/24), like PCs on one home network: they find each other only by
the LAN broadcast. --lan needs root, iproute2 and socat (the control ports
are brought out of the namespaces with it).

Writes one line per trial and exits 0 when every trial had every copy in
one race. docs/port/cabinet_link.md, "Start at the same moment".
"""
import argparse
import os
import random
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402
from link_conditions import status  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))


def sh(*cmd, check=True):
    return subprocess.run(list(cmd), check=check, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class Lan:
    """Namespaces lan1..lanN on a bridge in namespace lanhub."""

    def __init__(self, n):
        self.n = n
        self.down()
        sh("ip", "netns", "add", "lanhub")
        sh("ip", "-n", "lanhub", "link", "add", "br0", "type", "bridge")
        sh("ip", "-n", "lanhub", "link", "set", "br0", "up")
        for k in range(1, n + 1):
            ns = f"lan{k}"
            sh("ip", "netns", "add", ns)
            sh("ip", "-n", ns, "link", "set", "lo", "up")
            sh("ip", "link", "add", f"cl{k}", "netns", "lanhub", "type", "veth", "peer", "name", "e0", "netns", ns)
            sh("ip", "-n", "lanhub", "link", "set", f"cl{k}", "master", "br0")
            sh("ip", "-n", "lanhub", "link", "set", f"cl{k}", "up")
            sh("ip", "-n", ns, "addr", "add", f"10.77.0.{k}/24", "broadcast", "10.77.0.255", "dev", "e0")
            sh("ip", "-n", ns, "link", "set", "e0", "up")
            sh("ip", "-n", ns, "route", "add", "default", "dev", "e0")  # 255.255.255.255 goes out on e0

    def down(self):
        for k in range(1, 5):
            sh("ip", "netns", "del", f"lan{k}", check=False)
        sh("ip", "netns", "del", "lanhub", check=False)


class Copies:
    def __init__(self, args):
        self.args, self.n = args, args.copies
        self.procs, self.cs, self.logs, self.bridges = [None] * self.n, [None] * self.n, [None] * self.n, []
        self.lan = Lan(self.n) if args.lan else None
        shutil.rmtree(args.work, ignore_errors=True)

    def start(self, k):
        a = self.args
        d = os.path.join(a.work, f"cab{k + 1}")
        os.makedirs(d, exist_ok=True)
        port = a.control + k
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(a.iso), MKGP2PC_LINK_MODE="network", MKGP2PC_TRACE_LINK="1",
                   MKGP2PC_HZ="60", MKGP2PC_CARD="0", MKGP2PC_CONTROL=str(port), MKGP2PC_LINK_PORT=str(a.link_port),
                   MKGP2PC_LINK_PACE="0", XDG_DATA_HOME=d, SDL_AUDIO_DRIVER="dummy")
        cmd = [os.path.abspath(a.other_exe if a.other_exe and k >= self.n - a.other else a.exe)]
        if self.lan:
            cmd = ["ip", "netns", "exec", f"lan{k + 1}"] + cmd
            sock = os.path.join(os.path.abspath(a.work), f"ctl{k + 1}.sock")
            self.bridges.append(subprocess.Popen(["ip", "netns", "exec", f"lan{k + 1}", "socat", f"UNIX-LISTEN:{sock},fork",
                                                  f"TCP:127.0.0.1:{port}"], stderr=subprocess.DEVNULL))
            self.bridges.append(subprocess.Popen(["socat", f"TCP-LISTEN:{port},fork,reuseaddr,bind=127.0.0.1",
                                                  f"UNIX-CONNECT:{sock}"], stderr=subprocess.DEVNULL))
        self.logs[k] = os.path.join(d, "log.txt")
        self.procs[k] = subprocess.Popen(cmd, cwd=d, env=env, stdout=open(self.logs[k], "w"), stderr=subprocess.STDOUT,
                                         start_new_session=True)
        for _ in range(240):
            try:
                c = Control(port=port, timeout=600.0)
                if c.send("status")[0]:
                    self.cs[k] = c
                    break
            except Exception:
                if self.procs[k].poll() is not None:
                    raise RuntimeError(f"copy {k + 1} ended at the start ({self.logs[k]})")
            time.sleep(0.5)
        else:
            raise RuntimeError(f"copy {k + 1} does not answer on its control port")

    def st(self, k):
        return status(self.cs[k]) or {}

    def all(self, what, seconds, nudge=None):
        end = time.time() + seconds
        while True:
            ss = [self.st(k) for k in range(self.n)]
            if all(what(s) for s in ss):
                return ss
            if time.time() > end:
                return None
            if nudge:
                for k, s in enumerate(ss):
                    nudge(k, s)
            time.sleep(0.5)

    def to_title(self):
        def nudge(k, s):
            if not (s.get("flow") == "3" and s.get("scene") == "2"):
                self.cs[k].send("flow=3,0")
        if self.all(lambda s: s.get("flow") == "3" and s.get("scene") == "2", 120, nudge) is None:
            raise RuntimeError("not all copies back at the title: %s" % [self.st(k) for k in range(self.n)])

    def log_mark(self):
        return [os.path.getsize(p) for p in self.logs]

    def log_since(self, k, mark):
        with open(self.logs[k], errors="replace") as f:
            f.seek(mark[k])
            return f.read()

    def trial(self, num, rnd):
        n, cs = self.n, self.cs
        self.to_title()
        # the link sleeps at the title: after 3 s nobody is heard any more
        time.sleep(self.args.idle + rnd.uniform(0, 2))
        mark = self.log_mark()
        gate = threading.Barrier(n)
        delays = [rnd.uniform(0, self.args.spread) for _ in range(n)]

        def go(k):
            gate.wait()
            time.sleep(delays[k])
            # a coin at the title starts the game at once; the start button
            # after it for a title that waits for one (credits left over)
            cs[k].send("coin")
            cs[k].send("press item 4")
        ts = [threading.Thread(target=go, args=(k,)) for k in range(n)]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        # each copy either comes into the entry screen or goes on alone (card screen)
        ss = self.all(lambda s: s.get("scene") in ("7", "9"), 30)
        if ss is None:
            return False, "not all copies left the title: %s" % [self.st(k) for k in range(n)]
        time.sleep(2)
        ss = [self.st(k) for k in range(n)]
        cabs = [s.get("cabinet") for s in ss]
        scenes = [s.get("scene") for s in ss]
        notes = []
        for k in range(n):
            text = self.log_since(k, mark)
            for line in text.splitlines():
                if "network versus" in line or "in use" in line or "already there" in line:
                    notes.append(f"{k + 1}: {line.strip()}")
        cs[0].send("wait 200")
        # the first copy closes the entry; the rest press on through the menus
        start = time.time()
        while not all(self.st(k).get("flow") == "4" for k in range(n)):
            if time.time() - start > self.args.limit:
                break
            for k in range(n):
                cs[k].send("press item 4")
            cs[0].send("wait 40")
        self.all(lambda s: s.get("flow") != "4" or s.get("race_started") == "1", 60)
        karts = []
        for k in range(n):
            if self.st(k).get("flow") == "4":
                karts.append(len([1 for t in cs[k].send("karts")[1] if t.startswith("kart ")]))
            else:
                karts.append(0)
        ok = karts == [n] * n and len(set(cabs)) == n
        line = (f"trial {num}: {'together' if ok else 'NOT TOGETHER'}; cabinets {cabs}, scenes {scenes}, "
                f"karts seen {karts}, presses {[round(d, 2) for d in delays]}")
        return ok, line + ("" if ok else "\n    " + "\n    ".join(notes))

    def close(self):
        for p in self.procs:
            if p is not None and p.poll() is None:
                os.killpg(p.pid, signal.SIGKILL)
        for b in self.bridges:
            b.kill()
        if self.lan:
            self.lan.down()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--copies", type=int, default=4, choices=[2, 3, 4])
    ap.add_argument("--trials", type=int, default=10)
    ap.add_argument("--spread", type=float, default=0.0, help="the presses are up to this many seconds apart")
    ap.add_argument("--idle", type=float, default=4.0, help="seconds at the title before the coins")
    ap.add_argument("--lan", action="store_true", help="each copy in a network namespace of its own on one bridge")
    ap.add_argument("--other-exe", help="another build (an older one) for the last --other copies")
    ap.add_argument("--other", type=int, default=1)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--limit", type=float, default=240, help="seconds from the entry to the race")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "coin_together"))
    ap.add_argument("--link-port", type=int, default=29650)
    ap.add_argument("--control", type=int, default=29951)
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    for k in range(args.copies):
        with socket.socket() as probe:
            if probe.connect_ex(("127.0.0.1", args.control + k)) == 0:
                ap.error(f"something listens on control port {args.control + k} already")
    rnd = random.Random(args.seed)
    copies = Copies(args)
    bad = 0
    try:
        for k in range(args.copies):
            copies.start(k)
            time.sleep(1)
        for num in range(1, args.trials + 1):
            ok, line = copies.trial(num, rnd)
            print(line, flush=True)
            bad += not ok
    finally:
        copies.close()
    print(f"{args.trials - bad} of {args.trials} trials with every copy in one race")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
