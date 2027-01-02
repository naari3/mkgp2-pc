#!/usr/bin/env python3
"""One linked race of 2 to 4 copies over a worse network, measured.

    python3 port/tools/link_conditions.py --iso ISO --copies 2 --rtt 100 --jitter 20 --loss 2
    python3 port/tools/link_conditions.py --iso ISO --copies 4 --rtt 50 --event "kill 2 at 40"

Starts the copies with MKGP2PC_LINK_MODE=network and the development control
port (docs/port/control.md), puts a coin into each, presses the button until
all are in the race, and lets every kart drive itself (`autodrive on`). The
network is made worse inside each copy, where a datagram leaves
(MKGP2PC_LINK_DELAY = half the round trip, MKGP2PC_LINK_JITTER,
MKGP2PC_LINK_LOSS; docs/port/cabinet_link.md): in a cloud container `tc
netem` is not available. With MKGP2PC_LINK_PROBE every copy logs, once a
second of the race, how fast its race clock ran, after how long a change of
its own pedals or wheel reached its kart, after how long a press of a button
(the item button with --items) came back in the host's frame, and how many
retraces had no step.

--event does one thing to one copy, so many seconds after the start signal:
  K is a copy's number, or `host` (the copy that leads the race) or `client` (the last other one)
  kill K at S          copy K ends at once (SIGKILL: a crash, or the power)
  stop K at S for D    copy K stands still for D seconds (SIGSTOP; a PC that hangs)
  pause K at S for D   the game's own pause (the P key) for D seconds; only the rendering build has it
  title K at S         copy K leaves the race for the title (the Esc menu's row)
  rate K at S to R     copy K makes R frames a second from then on (a slower PC;
                       the control port's "speed", so no-graphics build only for R other than 60)

--entry-only stops once all copies are in the race and says whether they
are in one race together. --press-once K lets only copy K press the entry
screen's button, once, and says whether that closed the entry screen (a
network game's entry screen waits for the button).

At the end it prints, per copy, the race speed (median and worst second),
the input delay, the retraces without a step, and what the copy holds as
each kart's rank, laps and race time; then whether all copies agree. Exit
status 0 when every copy that was left alone reached the goal of all karts
and the copies agree.

--netns runs copy K in the network namespace hK, as
port/server/rendezvous/test/net.sh makes them (each behind a router of its
own; root), and reaches its control port through socat. --set NAME=VALUE
adds to every copy's environment (a room, the rendezvous server, a relay).

Made for the no-graphics executable (build/pc-census/mkgp2-nogfx); the
rendering one works too (--exe build/pc-gfx/cmake/mkgp2-gfx, with DISPLAY set;
all copies may share one X display). Written
for docs/port/census.md, sections 72, 74, 77 and 81.
"""
import argparse
import os
import re
import signal
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
PROBE = re.compile(r"probe: (host|client(?: \(drives its kart\))?) race clock (-?[\d.]+) s/s, (\d+) retraces, "
                   r"input comes back after (-?\d+) ms \(worst (\d+), (\d+) changes\), (\d+) retraces without a step")
BUTTON = re.compile(r"probe: a button press comes back after (\d+) ms \(worst (\d+), (\d+) presses\)")
KART = re.compile(r"kart (\d)( own)? .* node (-?\d+) lap (-?\d+) rank (-?\d+) time ([\d.]+)")


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def status(c):
    try:
        lines = c.send("status")[1]
    except Exception:
        return None
    return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", " ".join(lines))}


def karts(c):
    try:
        return {int(m.group(1)): (int(m.group(4)), int(m.group(5)), float(m.group(6)), bool(m.group(2)))
                for m in (KART.search(t) for t in c.send("karts")[1]) if m}
    except Exception:
        return None


def parse_event(text):
    if not text:
        return None
    r = re.fullmatch(r"rate (\d|host|client) at (\d+(?:\.\d+)?) to (\d+)", text.strip())
    if r:
        who = r.group(1)
        return "rate", int(who) - 1 if who.isdigit() else who, float(r.group(2)), float(r.group(3))
    m = re.fullmatch(r"(kill|stop|pause|title) (\d|host|client) at (\d+(?:\.\d+)?)(?: for (\d+(?:\.\d+)?))?", text.strip())
    if not m or (m.group(1) in ("stop", "pause")) != (m.group(4) is not None):
        raise SystemExit(f"--event: cannot read {text!r}")
    who = m.group(2)
    return m.group(1), int(who) - 1 if who.isdigit() else who, float(m.group(3)), float(m.group(4) or 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--copies", type=int, default=2, choices=[2, 3, 4])
    ap.add_argument("--rtt", type=int, default=0, help="round trip in ms (each way gets half)")
    ap.add_argument("--jitter", type=int, default=0, help="each datagram 0..ms later on top, each way")
    ap.add_argument("--loss", type=int, default=0, help="per cent of datagrams lost, each way")
    ap.add_argument("--event", help="see above")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "link_conditions"))
    ap.add_argument("--link-port", type=int, default=29400, help="MKGP2PC_LINK_PORT (another one per group running at once)")
    ap.add_argument("--control", type=int, default=29801, help="control port of the first copy; the others take the next ones")
    ap.add_argument("--entry-only", action="store_true", help="stop once all copies are in the race: did they enter it together?")
    ap.add_argument("--press-once", type=int, metavar="K",
                    help="only copy K presses the entry screen's button, once: does that one press close it? (implies --entry-only)")
    ap.add_argument("--items", type=float, metavar="S",
                    help="every S seconds of the race each copy presses the item button (for the item delay)")
    ap.add_argument("--limit", type=float, default=420, help="seconds the race may take after its start")
    ap.add_argument("--netns", action="store_true", help="copy K runs in the network namespace hK (net.sh)")
    ap.add_argument("--set", action="append", default=[], metavar="NAME=VALUE", help="more environment for every copy")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    event = parse_event(args.event)
    n = args.copies
    if args.press_once is not None:
        if not 1 <= args.press_once <= n:
            ap.error("--press-once: no such copy")
        args.entry_only = True

    procs, logs, forwards = [], [], []
    for k in range(n):
        d = os.path.join(args.work, f"cab{k + 1}")
        os.makedirs(d, exist_ok=True)
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_LINK_MODE="network", MKGP2PC_TRACE_LINK="1",
                   MKGP2PC_LINK_PROBE="1", MKGP2PC_HZ="60", MKGP2PC_CARD="0", MKGP2PC_CONTROL=str(args.control + k), MKGP2PC_LINK_PORT=str(args.link_port),
                   MKGP2PC_LINK_DELAY=str(args.rtt // 2), MKGP2PC_LINK_JITTER=str(args.jitter),
                   MKGP2PC_LINK_LOSS=str(args.loss), XDG_DATA_HOME=os.path.abspath(d), SDL_AUDIO_DRIVER="dummy")
        for item in args.set:
            name, _, value = item.partition("=")
            env[name] = value
        logs.append(os.path.join(d, "log.txt"))
        cmd = [os.path.abspath(args.exe)]
        if args.netns:
            cmd = ["ip", "netns", "exec", f"h{k + 1}"] + cmd
            forwards.append(subprocess.Popen(["socat", f"TCP-LISTEN:{args.control + k},bind=127.0.0.1,reuseaddr,fork",
                                              f"EXEC:ip netns exec h{k + 1} socat STDIO TCP\\:127.0.0.1\\:{args.control + k}"],
                                             stderr=subprocess.DEVNULL))
        procs.append(subprocess.Popen(cmd, cwd=d, env=env, stdout=open(logs[-1], "w"), stderr=subprocess.STDOUT))
    cs = [None] * n
    gone = set()      # copies the event took out, or that stopped on the link error screen
    errored = {}
    marks = {}        # log length of each copy at the start signal
    try:
        for k in range(n):
            for _ in range(120):
                try:
                    cs[k] = Control(port=args.control + k, timeout=120.0)
                    break
                except Exception:
                    time.sleep(0.5)
            else:
                say(f"copy {k + 1} does not answer on its control port")
                return 2
        for c in cs:
            c.send("wait 600")  # the attract loop
        for c in cs:
            c.send("coin")
        for c in cs:
            c.send("wait 600")  # every copy in the entry screen before any presses the button
        t0 = time.time()
        if args.press_once is not None:
            # a network game's entry screen (flow step 7) stays open until somebody presses the button
            def past_entry():
                return all(int((status(c) or {}).get("scene", 0)) > 7 for c in cs)
            cs[args.press_once - 1].send("press item 4")
            while time.time() - t0 < 60 and not past_entry():
                time.sleep(0.25)
            if not past_entry():
                say(f"ONE PRESS LOST: copy {args.press_once} pressed once, the entry screen still open after 60 s:",
                    [(status(c) or {}).get("scene") for c in cs])
                return 1
            say(f"one press of copy {args.press_once} closed the entry screen after {time.time() - t0:.1f} s")
        while time.time() - t0 < 240:
            if all((status(c) or {}).get("flow") == "4" for c in cs):
                break
            for c in cs:
                c.send("press item 4")
            cs[0].send("wait 40")
            if all((status(c) or {}).get("flow") == "4" for c in cs):
                break
        else:
            say("NOT all copies in the race:", [status(c) for c in cs])
            return 1
        if args.entry_only:
            t0 = time.time()  # the karts exist once the course is loaded
            while time.time() - t0 < 120 and not all((status(c) or {}).get("race_started") == "1" for c in cs):
                time.sleep(0.25)
            # in one race together: as many karts as copies on every copy, and one host
            counts = [len([1 for t in cs[k].send("karts")[1] if "node" in t]) for k in range(n)]
            hosts = [(status(c) or {}).get("host") for c in cs]
            together = counts == [n] * n and hosts.count("1") == 1
            say(("linked" if together else "NOT LINKED") + f": karts {counts}, host {hosts}")
            return 0 if together else 1
        for c in cs:
            c.send("autodrive on")
        t0 = time.time()
        while time.time() - t0 < 120 and not all((status(c) or {}).get("race_started") == "1" for c in cs):
            time.sleep(0.25)
        start = time.time()
        for k in range(n):
            marks[k] = os.path.getsize(logs[k])
        hosts = [(status(c) or {}).get("host") for c in cs]
        if event is not None and not isinstance(event[1], int):  # the host, or the last client
            pick = [k for k in range(n) if (hosts[k] == "1") == (event[1] == "host")]
            event = (event[0], pick[-1], event[2], event[3])
        say(f"{n} copies, round trip {args.rtt} ms, jitter {args.jitter} ms, loss {args.loss} %: race started, host {hosts}")

        done_event = event is None
        resumed = None
        ended_at = {}
        held = {}
        errored = {}
        settled = set()   # ended copies whose view of the karts is final (they left the race scene)
        pressed_at = 0.0
        while time.time() - start < args.limit:
            time.sleep(1)
            now = time.time() - start
            if not done_event and now >= event[2]:
                what, k, _, dur = event
                done_event = True
                say(f"event: {args.event} (copy {k + 1})")
                if what == "kill":
                    procs[k].send_signal(signal.SIGKILL)
                    gone.add(k)
                elif what == "stop":
                    procs[k].send_signal(signal.SIGSTOP)
                    resumed = (now + dur, lambda k=k: procs[k].send_signal(signal.SIGCONT))
                elif what == "pause":
                    cs[k].send("pause")
                    resumed = (now + dur, lambda k=k: cs[k].send("resume"))
                elif what == "title":
                    cs[k].send("flow=3,0")
                    gone.add(k)
                elif what == "rate":
                    cs[k].send(f"speed {int(dur)}")
            if resumed and now >= resumed[0]:
                resumed[1]()
                say("event over")
                resumed = None
            if resumed:
                continue
            if args.items and now - pressed_at >= args.items:
                pressed_at = now
                for k in range(n):
                    if k not in gone and k not in ended_at:
                        cs[k].send("press item 4")
            for k in range(n):
                if k in ended_at and k not in gone and k not in settled:
                    # race_ended is this copy's own goal; the karts behind it finish later
                    s = status(cs[k])
                    if s and s.get("flow") == "4":
                        v = karts(cs[k])
                        if v:
                            held[k] = v
                    if not s or s.get("flow") != "4" or now - ended_at[k] > 60:
                        settled.add(k)
                if k in gone or k in ended_at:
                    continue
                if procs[k].poll() is not None:
                    say(f"copy {k + 1} ENDED (exit {procs[k].returncode})")
                    gone.add(k)
                    continue
                s = status(cs[k])
                if s and s.get("link_error") == "1":
                    say(f"copy {k + 1}: the game's link error screen")
                    errored[k] = now
                    gone.add(k)
                    continue
                if s and s.get("race_ended") == "1":
                    ended_at[k] = now
                    held[k] = karts(cs[k])
            if all(k in gone or k in settled for k in range(n)):
                break
        left = [k for k in range(n) if k not in gone]
        for k in left:
            if k not in held:
                held[k] = karts(cs[k])
        last = {k: status(cs[k]) for k in left}
    finally:
        for p in procs:
            if p.poll() is None:
                p.send_signal(signal.SIGCONT)
                p.kill()
        for p in procs:
            p.wait()
        for p in forwards:
            p.kill()

    ok = True
    rows = []
    for k in range(n):
        text = open(logs[k], errors="replace").read()[marks.get(k, 0):]
        probes = [m for m in PROBE.finditer(text)]
        # the first second holds the countdown; a second in which the TIME went up holds a lap's extra time
        speeds = [float(m.group(2)) for m in probes][1:]
        speeds = [v for v in speeds if v >= 0]
        delays = [int(m.group(4)) for m in probes if int(m.group(4)) >= 0]
        worst = max([int(m.group(5)) for m in probes] or [0])
        still = sum(int(m.group(7)) for m in probes)
        role = probes[-1].group(1) if probes else "?"
        buttons = [(int(m.group(1)), int(m.group(2)), int(m.group(3))) for m in BUTTON.finditer(text)]
        r = f"copy {k + 1} ({role})"
        if speeds:
            r += (f": race clock {statistics.median(speeds):.2f} s/s (worst second {min(speeds):.2f}, "
                  f"seconds under 0.95: {sum(s < 0.95 for s in speeds)} of {len(speeds)})")
        if delays:
            r += f", own input {statistics.mean(delays):.0f} ms (worst {worst})"
        if buttons:
            presses = sum(c for _, _, c in buttons)
            r += (f", item button {sum(a * c for a, _, c in buttons) / presses:.0f} ms "
                  f"(worst {max(w for _, w, _ in buttons)}, {presses} presses)")
        r += f", {still} retraces without a step"
        if k in ended_at:
            r += f", race over after {ended_at[k]:.0f} s"
        elif k not in gone:
            st = last.get(k) or {}
            r += f", race NOT over after {args.limit:.0f} s (TIME {st.get('time')}, flow {st.get('flow')}"
            r += ", the game's LINK ERROR screen)" if st.get("link_error") == "1" else ")"
            ok = False
        elif k in errored:
            r += f", LINK ERROR screen after {errored[k]:.0f} s"
        else:
            r += ", taken out"
        rows.append(r)
    for r in rows:
        print(r)
    views = []
    for k in sorted(held):
        v = held[k]
        if not v:
            print(f"copy {k + 1}: no karts")
            ok = False
            continue
        print(f"copy {k + 1} holds: " + "; ".join(f"kart {i + 1}{' (own)' if o else ''} rank {rk + 1} lap {lp} time {t:.3f}"
                                                  for i, (lp, rk, t, o) in sorted(v.items())))
        views.append(v)
        if len(v) < n - len(gone):
            print(f"copy {k + 1} raced with {len(v)} kart(s) of {n}: the copies were not in one race")
            ok = False
    order = [{i: (lp, rk) for i, (lp, rk, t, o) in v.items()} for v in views]
    same = all(v == order[0] for v in order[1:])
    print("copies agree on rank and laps of every kart" if same else "copies DIFFER in rank or laps")
    if same and views:
        # each copy times the laps itself (PathManager::Update); a client counts a lap when the host's frame
        # says so, so its times run late by the way back from the host
        apart = max(abs(v[i][2] - w[i][2]) for v in views for w in views for i in v if v[i][2] > 0 and w[i][2] > 0)
        print(f"race times apart by up to {apart:.3f} s between copies")
    return 0 if ok and same else 1


if __name__ == "__main__":
    sys.exit(main())
