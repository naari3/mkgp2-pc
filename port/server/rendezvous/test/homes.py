#!/usr/bin/env python3
"""Two to four players in different homes, games in a row.

Each copy of the no-graphics build runs behind its own home router
(`HOMES=N net.sh`, `NATk=random` for symmetric ones) and is set up as the
launcher sets up network versus with a room name and the rendezvous server
(no PCB ID). The servers run in inet: fakestun.py, src/local.js and coturn's
turnserver as the relay, so the players behind symmetric routers go through
it. Then, --games times: a coin on every copy, the item button until all
are in the race, the automatic driver, the results and the attract loop.
A game counts when every copy holds N karts, one host and N different
cabinet numbers, and every copy is back in the attract loop afterwards.

    HOMES=4 NAT2=random NAT4=random sh net.sh
    ISO=/path/to/disc.iso python3 homes.py 4 [--games 3] [--bad]

--bad adds 80 ms round trip, 40 ms jitter and 2 % loss in every copy.
Logs under $OUT (default /tmp/mkgp2pc-homes): cabK/log.txt, turn.log.
Needs root, socat and coturn. See docs/port/internet_play.md, the test rig.
"""
import os, re, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
from mkgp2ctl import Control

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(R)))
ISO = os.path.abspath(os.environ.get("ISO") or os.environ.get("MKGP2_ISO") or sys.exit("ISO=/path/to/disc.iso"))
EXE = os.path.abspath(os.environ.get("EXE", os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx")))
n = int(sys.argv[1])
bad = "--bad" in sys.argv
games = int(sys.argv[sys.argv.index("--games") + 1]) if "--games" in sys.argv else 2
SRV = "203.0.113.1"
ctl = 29950
work = os.environ.get("OUT", "/tmp/mkgp2pc-homes")
os.makedirs(work, exist_ok=True)
t00 = time.time()


def say(*a):
    print(f"{time.time() - t00:6.1f}", *a, flush=True)


INET = ["ip", "netns", "exec", "inet"]
helpers = [
    subprocess.Popen(INET + [sys.executable, f"{R}/test/fakestun.py", SRV, "3478", "53"], stdout=open(work + "/stun.log", "w"), stderr=subprocess.STDOUT),
    subprocess.Popen(INET + ["turnserver", "-n", "--log-file=stdout", f"--listening-ip={SRV}", "--listening-port=3479", f"--relay-ip={SRV}",
                             "--min-port=49152", "--max-port=49200", "--lt-cred-mech", "--user=mkgp2:relaytest", "--realm=mkgp2pc",
                             "--fingerprint", "--no-tls", "--no-dtls", "--no-tcp-relay", "--no-cli", "--allowed-peer-ip=203.0.113.0-203.0.113.255"],
                     stdout=open(work + "/turn.log", "w"), stderr=subprocess.STDOUT),
    subprocess.Popen(INET + ["env", f"MKGP2PC_TEST_TURN={SRV} 3479 mkgp2 relaytest", "node", f"{R}/src/local.js", "8787", SRV],
                     stdout=open(work + "/server.log", "w"), stderr=subprocess.STDOUT),
]
time.sleep(0.7)
procs, bridges, cs, logs = {}, [], [], []


def start(k):
    d = f"{work}/cab{k + 1}"
    os.makedirs(d, exist_ok=True)
    # what the launcher sets for ネット対戦 with 合言葉 and 仲介サーバー, PCB ID 自動
    env = dict(os.environ, MKGP2_ISO=ISO, MKGP2PC_LINK_MODE="network", MKGP2PC_LINK_ROOM="あいことば 4", MKGP2PC_LINK_SERVER=f"http://{SRV}:8787",
               MKGP2PC_LINK_STUN=f"{SRV}:3478,{SRV}:53", MKGP2PC_TRACE_LINK="1", MKGP2PC_HZ="60", MKGP2PC_CARD="0",
               MKGP2PC_CONTROL=str(ctl + k), XDG_DATA_HOME=d, SDL_AUDIO_DRIVER="dummy")
    env.pop("MKGP2PC_PCB_ID", None)
    if bad:
        env.update(MKGP2PC_LINK_DELAY="40", MKGP2PC_LINK_JITTER="40", MKGP2PC_LINK_LOSS="2")
    pre = ["ip", "netns", "exec", f"h{k + 1}"]
    logs.append(f"{d}/log.txt")
    procs[k] = subprocess.Popen(pre + [EXE], cwd=d, env=env, stdout=open(logs[-1], "w"), stderr=subprocess.STDOUT)
    sock = f"{work}/ctl{k}.sock"
    bridges.append(subprocess.Popen(pre + ["socat", f"UNIX-LISTEN:{sock},fork", f"TCP:127.0.0.1:{ctl + k}"]))
    bridges.append(subprocess.Popen(["socat", f"TCP-LISTEN:{ctl + k},fork,reuseaddr,bind=127.0.0.1", f"UNIX-CONNECT:{sock}"]))
    for _ in range(120):
        try:
            return Control(port=ctl + k, timeout=300.0)
        except Exception:
            time.sleep(0.5)
    raise SystemExit(f"copy {k + 1} no control")


def status(c):
    try:
        lines = c.send("status")[1]
    except Exception:
        return {}
    return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", " ".join(lines))}


rc = 1
try:
    for k in range(n):
        cs.append(start(k))
        time.sleep(1)
    for c in cs:
        c.send("wait 600")
    ok_games = 0
    for g in range(1, games + 1):
        for c in cs:
            c.send("coin")
        for c in cs:
            c.send("wait 600")
        say(f"game {g}: in entry:", [status(c).get("scene") for c in cs])
        t0 = time.time()
        while time.time() - t0 < 240 and not all(status(c).get("flow") == "4" for c in cs):
            for c in cs:
                c.send("press item 4")
            cs[0].send("wait 40")
        t0 = time.time()
        while time.time() - t0 < 120 and not all(status(c).get("race_started") == "1" for c in cs):
            time.sleep(0.5)
        sts = [status(c) for c in cs]
        karts = [len([1 for t in c.send("karts")[1] if "node" in t]) for c in cs]
        hosts = [s.get("host") for s in sts]
        cabs = [s.get("cabinet") for s in sts]
        together = karts == [n] * n and hosts.count("1") == 1 and len(set(cabs)) == n
        say(f"game {g}: {'LINKED' if together else 'NOT LINKED'}: karts {karts}, host {hosts}, cabinet {cabs}, link_error {[s.get('link_error') for s in sts]}")
        if not together:
            break
        for c in cs:
            c.send("autodrive on")
        t0 = time.time()
        back = False
        err = False
        while time.time() - t0 < 900:
            time.sleep(2)
            sts = [status(c) for c in cs]
            if any(s.get("link_error") == "1" for s in sts):
                err = True
                break
            for c in cs:
                c.send("press item 4")
            if all(s.get("flow") == "3" and s.get("scene") == "2" for s in sts):
                back = True
                break
        say(f"game {g}: {'back in the attract loop' if back else 'LINK ERROR' if err else 'NOT back'} after {time.time() - t0:.0f} s:",
            [(s.get("flow"), s.get("scene"), s.get("link_error")) for s in sts])
        if not back:
            break
        ok_games += 1
        cs[0].send("wait 120")
    say(f"{ok_games} of {games} games linked and finished")
    rc = 0 if ok_games == games else 1
finally:
    for k, p in procs.items():
        p.kill()
    for p in list(procs.values()) + bridges + helpers:
        try:
            p.kill()
            p.wait(5)
        except Exception:
            pass
    for k, f in enumerate(logs):
        lines = [l.strip() for l in open(f, errors="replace") if re.search(r"room:|relay:|connected|version|differ", l)]
        say(f"copy {k + 1}:", " | ".join(lines[:14]))
sys.exit(rc)
