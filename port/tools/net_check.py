#!/usr/bin/env python3
"""The cabinet link between two processes, with a rendezvous server of its own.

    python3 port/tools/net_check.py            # Linux, or Windows itself
    python3 port/tools/net_check.py --wine     # the Windows code under Wine

Builds port/tests/net/drive.c with the port's netlink.c, netmeet.c and
netrelay.c (no game, no disc image) and links two of it: on one PC, over a
bad line, with one side killed and started again, and by a room name through
port/server/rendezvous (Node) and a STUN server, all of it on 127.0.0.1.
Nothing leaves this computer and the public server is not asked. Half a
minute. Runs in CI on Windows (docs/port/build.md, "What CI runs on Windows").
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import win_toolchain as tc  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
WINDOWS = os.name == "nt"
PARTS = ["port/tests/net/drive.c"] + ["port/platform/triforce/%s.c" % n for n in ("netlink", "netmeet", "netrelay")]
SERVER = os.path.join(ROOT, "port", "server", "rendezvous")


class Copy:
    """One process: `name` for its log, `env` its MKGP2PC_ variables without the prefix."""
    def __init__(self, check, name, seconds, **env):
        self.log = os.path.join(check.work, name + ".log")
        full = {k: v for k, v in check.env.items()}
        full.update({"MKGP2PC_" + k: str(v) for k, v in env.items()})
        with open(self.log, "wb") as f:
            self.p = subprocess.Popen(check.cmd + [str(seconds)], env=full, stdout=f, stderr=subprocess.STDOUT)

    def text(self):
        with open(self.log, "rb") as f:
            return f.read().decode("utf-8", "replace").replace("\r", "")

    def wait_for(self, pattern, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            m = re.search(pattern, self.text())
            if m or self.p.poll() is not None:
                return m
            time.sleep(0.05)
        return None

    def end(self, limit=60):
        try:
            self.p.wait(limit)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        m = re.search(r"end: links (\d+) sent (\d+) got (\d+) wrong (\d+) gap (\d+)", self.text())
        return dict(zip(("links", "sent", "got", "wrong", "gap"), map(int, m.groups()))) if m else None

    def kill(self):
        self.p.kill()
        self.p.wait()


def fine(r, links=1, kilobytes=100, gap=2000):
    return r is not None and r["links"] == links and r["wrong"] == 0 and r["got"] > kilobytes * 1000 and r["gap"] < gap


class Check:
    def __init__(self, args):
        self.work = os.path.abspath(args.work)
        shutil.rmtree(self.work, ignore_errors=True)
        os.makedirs(self.work)
        windows = args.wine or WINDOWS
        exe = os.path.join(self.work, "drive.exe" if windows else "drive")
        subprocess.check_call([tc.tool("gcc") if windows else "cc", "-O1", "-w", "-D_GNU_SOURCE", "-D_WIN32_WINNT=0x0A00", "-I" + os.path.join(ROOT, "port", "platform", "include")]
                              + [os.path.join(ROOT, *p.split("/")) for p in PARTS]
                              + (["-static", "-lws2_32", "-lwinhttp"] if windows else ["-lpthread", "-lm"]) + ["-o", exe])
        self.cmd = [exe]
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("MKGP2") and "proxy" not in k.lower()}
        if args.wine:
            self.cmd = [args.wine_bin, exe]
            self.env = {k: v for k, v in self.env.items() if k in ("PATH", "HOME")}
            self.env.update(WINEDEBUG="-all", WINEPREFIX=os.path.join(self.work, "wine"), WINEDLLOVERRIDES="mscoree,mshtml=")
            subprocess.call([args.wine_bin, "wineboot", "-i"], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # ---- what is played; each gives (good, what it saw)
    def one_pc(self):
        """two copies on one PC find each other"""
        a, b = (Copy(self, "one_pc%d" % k, 10, LINK_PORT=20000, PCB_ID=k) for k in (1, 2))
        ra, rb = a.end(), b.end()
        return fine(ra) and fine(rb), (ra, rb)

    def bad_line(self):
        """40 ms late, up to 20 ms more, 8 % lost: every byte arrives, in order"""
        a, b = (Copy(self, "bad_line%d" % k, 12, LINK_PORT=20200, PCB_ID=k, LINK_DELAY=40, LINK_JITTER=20, LINK_LOSS=8) for k in (1, 2))
        ra, rb = a.end(), b.end()
        return fine(ra) and fine(rb), (ra, rb)

    def killed(self):
        """one side is killed and started again: the other notices and links anew"""
        a = Copy(self, "killed1", 24, LINK_PORT=20400, PCB_ID=1)
        b = Copy(self, "killed2", 60, LINK_PORT=20400, PCB_ID=2)
        linked = b.wait_for(r"at 3 ", 10)
        b.kill()
        time.sleep(1)
        c = Copy(self, "killed3", 14, LINK_PORT=20400, PCB_ID=2)
        rc, ra = c.end(), a.end()
        return bool(linked) and fine(rc) and ra is not None and ra["links"] == 2 and ra["wrong"] == 0, (ra, rc)

    def server(self, log, port):
        with open(os.path.join(self.work, log), "wb") as f:
            p = subprocess.Popen(["node", os.path.join(SERVER, "src", "local.js"), str(port)], stdout=f, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", port), 1).close()
                break
            except OSError:
                time.sleep(0.1)
        return p

    def room(self):
        """by a room name in Japanese, both asking for number 1; the server goes away later"""
        server = self.server("room_server.log", 20810)
        stun = subprocess.Popen([sys.executable, os.path.join(SERVER, "test", "fakestun.py"), "127.0.0.1", "20820", "20821"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        env = dict(LINK_PORT=20600, PCB_ID=1, LINK_ROOM="合言葉 と é 한", LINK_SERVER="http://127.0.0.1:20810",
                   LINK_STUN="127.0.0.1:20820,127.0.0.1:20821", LINK_RELAY=0)
        try:
            a = Copy(self, "room1", 22, **env)
            first = a.wait_for(r"this is cabinet (\d)", 12)
            b = Copy(self, "room2", 16, **env)
            second = b.wait_for(r"this is cabinet (\d)", 12)
            # (the same public address: the link itself is left to the announcements)
            placed = a.wait_for(r"reached from outside at 127\.0\.0\.1:20664", 12) and b.wait_for(r"reached from outside at 127\.0\.0\.1:20665", 12)
            b.wait_for(r"at 5 ", 12)
            server.kill()        # a game under way does not need it
            rb, ra = b.end(), a.end()
        finally:
            server.kill()
            stun.kill()
        numbers = [m and m.group(1) for m in (first, second)]
        good = numbers == ["1", "2"] and bool(placed) and fine(rb) and ra is not None and ra["wrong"] == 0
        return good, (numbers, "STUN answered both" if placed else "STUN did not answer both", ra, rb)

    def no_server(self):
        """no server answers: the start waits for a few seconds only and goes on"""
        a = Copy(self, "no_server1", 1, LINK_PORT=21000, PCB_ID=1, LINK_ROOM="x", LINK_SERVER="http://127.0.0.1:20990", LINK_STUN="127.0.0.1:20991")
        m = a.wait_for(r"cabinet 1 after (\d+) ms", 30)
        r = a.end()
        return bool(m) and int(m.group(1)) < 11000 and r is not None, (m and m.group(0), r)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--wine", action="store_true")
    ap.add_argument("--wine-bin", default="wine")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "net_check"))
    ap.add_argument("--only", default="one_pc,bad_line,killed,room,no_server")
    args = ap.parse_args()
    c = Check(args)
    names = args.only.split(",")
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(len(names)) as pool:
        for name, (good, seen) in zip(names, pool.map(lambda n: getattr(c, n)(), names)):
            failed += not good
            print("%s  link, %s: %s" % ("ok  " if good else "FAIL", getattr(c, name).__doc__, " ".join(map(str, seen))))
            if not good:
                for f in sorted(os.listdir(c.work)):
                    if re.fullmatch(name + r"\w*\.log", f):
                        with open(os.path.join(c.work, f), encoding="utf-8", errors="replace") as t:
                            print("    %s\n      %s" % (f, "      ".join(t.readlines()[-25:])))
    print("FAILED: %d" % failed if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
