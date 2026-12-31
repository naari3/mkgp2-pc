#!/usr/bin/env python3
"""Leaves the graphics executable again and again while work is still under
way on its other threads (docs/port/threads.md).

    python3 port/tools/quit_check.py --iso ISO [--exe EXE] [--rounds 20] [--jobs 2] [--hires FOLDER]

Each round starts a copy, lets it run for a random time (right after the
start, in the start-up screens, while a race is loading, in the race, while
changing races all the time, before a restart into the test menu), has it do something that gives the background
threads work (switches the high-resolution textures, writes a dump), and
leaves at once: by the control port, by closing the window or by SIGTERM.
The copy must be gone within 10 s with exit code 0, without a crash report,
and its files must be whole: the backup memory file and Aurora's pipeline
cache, which the next round uses again. Nothing is drawn (MKGP2PC_BACKEND=null),
so that it runs many times as fast as the game. Needs xvfb, openbox and
xdotool. The Windows build: --exe port/tools/wine_gfx.sh --ways quit,close.
"""
import argparse
import concurrent.futures
import glob
import os
import random
import re
import shutil
import signal
import sqlite3
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SELECT = ["flow=3,1", "flow=3,3", "flow=3,2", "flow=3,0", "flow=4,-1"]


def start(args, number, env, d):
    log = open(os.path.join(d, "log.txt"), "w")
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT)
    for _ in range(1200):
        try:
            return p, Control(port=args.control + number, timeout=60.0)
        except Exception:
            if p.poll() is not None:
                return p, None
            time.sleep(0.05)
    return p, None


def restart(args, number, p, c, d):
    """F1: the game starts itself again (port/platform/runtime/reset.c), in
    the test mode, with the old one's threads at work until the last moment."""
    try:
        for _ in range(10):   # the first start-up screens do not look at the button
            c.send("press test 4")
            c.send("wait 200")
    except Exception:
        pass   # the old process is gone
    for _ in range(1200):
        try:
            c = Control(port=args.control + number, timeout=60.0)
            c.send("wait 60")
            with open(os.path.join(d, "log.txt"), errors="replace") as f:
                if f.read().count("Aurora initializing") == 2:
                    return c
            time.sleep(0.05)
        except Exception:
            if p.poll() is not None:
                break
            time.sleep(0.05)
    raise RuntimeError("not back after the restart")


def play(c, r, where):
    def send(line):
        ok, _, why = c.send(line)
        if not ok:
            raise RuntimeError(f"{line}: {why}")
    if where == "start":
        time.sleep(r.random() * 0.8)
        return
    send(f"wait {r.randint(150, 900)}")
    if where in ("screens", "restart"):
        return
    send("coin")
    for _ in range(60):
        send("press item 4")
        send("wait 40")
        flow = re.search(r"flow (-?\d+)", " ".join(c.send("status")[1]))
        if flow and flow.group(1) == "4":
            break
    if where == "load":
        send(f"wait {r.randint(1, 60)}")
    elif where == "race":
        send("autodrive on")
        send(f"wait {r.randint(100, 2500)}")
    else:   # from one race or screen to the next before the last is there
        for _ in range(r.randint(3, 12)):
            send(r.choice(SELECT))
            send(f"wait {r.randint(1, 45)}")


def whole(d, base, checked):
    bad = [f"crash report {os.path.basename(x)}" for x in glob.glob(os.path.join(d, "dumps", "crash_*"))]
    f = os.path.join(d, "backup_ram.bin")
    if os.path.exists(f) and os.path.getsize(f) != 0x10010:
        bad.append(f"backup_ram.bin has {os.path.getsize(f)} bytes")
    for db in (glob.glob(os.path.join(base, "home", "**", "pipeline_cache.db"), recursive=True) +
               glob.glob(os.path.join(base, "wine", "drive_c", "users", "*", "AppData", "Roaming", "*", "pipeline_cache.db"))):
        with sqlite3.connect(db) as con:
            said = con.execute("PRAGMA integrity_check").fetchone()[0]
        if said != "ok":
            bad.append(f"pipeline_cache.db: {said}")
        checked.append(db)
    return bad


def one(args, number):
    base = os.path.abspath(os.path.join(args.work, str(number)))
    shutil.rmtree(base, ignore_errors=True)
    home = os.path.join(base, "home")
    os.makedirs(home)
    port = args.control + number
    display = f":{port}"
    x = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0", MKGP2PC_LINK="0",
               SDL_AUDIO_DRIVER="dummy", MKGP2PC_FAST="1", MKGP2PC_BACKEND="null", MKGP2PC_ALLOW_CPU="1", DISPLAY=display,
               HOME=home, XDG_DATA_HOME=home, MKGP2PC_WINE_PREFIX=os.path.join(base, "wine"))
    env.setdefault("MKGP2PC_STALL_MS", "40")   # the stall watch writes its reports at the same time
    env.pop("XAUTHORITY", None)
    if args.hires:
        env.update(MKGP2PC_HIRES="1", MKGP2PC_HIRES_DIR=os.path.abspath(args.hires))
    time.sleep(1.5)
    wm = subprocess.Popen(["openbox"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    failed, checked = 0, []
    r = random.Random(args.seed + number)
    try:
        for n in range(args.rounds):
            where = r.choice(["start", "screens", "load", "race", "change", "change", "restart"])
            extra = r.choice([None, None, "dump"] + (["press hires 2"] * 2 if args.hires else []))
            out = r.choice(args.ways.split(","))
            d = os.path.join(base, f"round{n}")
            os.makedirs(d)
            p, c = start(args, number, env, d)
            why = []
            try:
                if c is None:
                    raise RuntimeError(f"no control port (exit code {p.poll()})")
                play(c, r, where)
                if extra:
                    c.send(extra)
                    time.sleep(r.random() * 0.1)
                if where == "restart":
                    c = restart(args, number, p, c, d)
                if out == "quit":
                    c.send("quit")
                elif out == "term":
                    p.send_signal(signal.SIGTERM)
                else:
                    subprocess.run(["xdotool", "key", "alt+F4"], env=env, check=True)   # openbox closes the window
                code = p.wait(timeout=10)
                if code != 0:
                    why.append(f"exit code {code}")
            except subprocess.TimeoutExpired:
                why.append("still there after 10 s")
            except Exception as e:
                time.sleep(3)
                why.append(f"{type(e).__name__}: {e} (exit code {p.poll()})")
            if p.poll() is None:
                p.kill()
                p.wait()
            why += whole(d, base, checked)
            if why:
                failed += 1
                print(f"copy {number} round {n}: {where}, {extra or 'nothing'}, {out}: " + "; ".join(why), flush=True)
            else:
                shutil.rmtree(d, ignore_errors=True)
    finally:
        wm.kill()
        x.kill()
    print(f"copy {number}: {args.rounds - failed} of {args.rounds} rounds passed, "
          f"pipeline cache read after {len(checked)}", flush=True)
    return failed == 0 and bool(checked)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "quit_check"))
    ap.add_argument("--control", type=int, default=29880, help="first control port (one per copy)")
    ap.add_argument("--rounds", type=int, default=20, help="per copy")
    ap.add_argument("--jobs", type=int, default=2, help="copies side by side")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--hires", help="a folder made by mkgp2-hires: its textures are loading while the copy leaves")
    ap.add_argument("--ways", default="quit,close,term", help="ways to leave (under Wine without term: it reaches Wine, not the game)")
    args = ap.parse_args()
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        return 0 if all(list(pool.map(lambda n: one(args, n), range(args.jobs)))) else 1


if __name__ == "__main__":
    sys.exit(main())
