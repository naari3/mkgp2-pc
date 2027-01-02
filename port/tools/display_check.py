#!/usr/bin/env python3
"""The screen changes under the running game (docs/port/interruptions.md).

    python3 port/tools/display_check.py --iso ISO [--exe build/pc-gfx/cmake/mkgp2-gfx]
    python3 port/tools/display_check.py --iso ISO --exe port/tools/wine_gfx.sh

One copy of the build with graphics on a screen of its own (Xvfb, with
openbox) in the attract loop. One after another, the screen is made two
monitors and a second is added (xrandr --setmonitor), the window is
moved onto it, the first monitor is taken away, the window is minimized and
restored. After each change the game has to run on: its control port answers
`wait 120` (two seconds of the game's frames) and the retrace count has
moved. Fails on a crash, a hang or a copy that ended.

Needs Xvfb, openbox, xdotool and xrandr (x11-xserver-utils). Linux and Wine
only: a real monitor, another display scale or resolution (Xvfb's cannot
change) and a real driver are the PC's (next_pc_build.md).
"""
import argparse
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402

STEPS = [
    ("the screen made two monitors", ["xrandr", "--setmonitor", "L", "960/254x1200/317+0+0", "screen"]),
    ("a second monitor", ["xrandr", "--setmonitor", "R", "960/254x1200/317+960+0", "none"]),
    ("the window moved to the second", ["xdotool", "windowmove", "{win}", "1100", "100"]),
    ("the first monitor taken away", ["xrandr", "--delmonitor", "L"]),
    ("the second taken away too", ["xrandr", "--delmonitor", "R"]),
    ("minimized", ["xdotool", "windowminimize", "{win}"]),
    ("restored", ["xdotool", "windowmap", "{win}"]),
    ("moved back", ["xdotool", "windowmove", "{win}", "100", "100"]),
]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "display_check"))
    ap.add_argument("--display", type=int, default=178)
    ap.add_argument("--control", type=int, default=29640)
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    disp = f":{args.display}"
    xenv = dict(os.environ, DISPLAY=disp)
    xv = subprocess.Popen(["Xvfb", disp, "-screen", "0", "1920x1200x24"], stderr=subprocess.DEVNULL)
    time.sleep(1)
    wm = subprocess.Popen(["openbox"], env=xenv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    env = dict(xenv, XDG_DATA_HOME=os.path.join(os.path.abspath(args.work), "user"), MKGP2_ISO=os.path.abspath(args.iso),
               MKGP2PC_CONTROL=str(args.control), SDL_AUDIODRIVER="dummy", MKGP2PC_LINK="0", MKGP2PC_CARD="0")
    env.setdefault("MKGP2PC_BACKEND", "vulkan")
    env.setdefault("MKGP2PC_ALLOW_CPU", "1")
    log = open(os.path.join(args.work, "log.txt"), "w")
    game = subprocess.Popen([os.path.abspath(args.exe)], cwd=args.work, env=env, stdout=log, stderr=subprocess.STDOUT,
                            start_new_session=True)
    bad = 0

    def x(cmd):
        r = subprocess.run(cmd, env=xenv, capture_output=True, text=True)
        return (r.stdout + r.stderr).strip()

    def retrace(c):
        ok, lines, _ = c.send("where")
        m = re.search(r"retrace (\d+)", " ".join(lines))
        return int(m.group(1)) if m else -1
    try:
        c = None
        for _ in range(480):
            try:
                c = Control(port=args.control, timeout=120.0)
                break
            except Exception:
                if game.poll() is not None:
                    break
                time.sleep(0.5)
        if c is None:
            print("FAIL: the control port did not answer")
            return 1
        c.send("wait 300")
        win = (x(["xdotool", "search", "--onlyvisible", "--name", "."]).split() or ["0"])[-1]
        last = retrace(c)
        print(f"window {win}, retrace {last}")
        for name, cmd in STEPS:
            said = x([w.replace("{win}", win) for w in cmd])
            time.sleep(1)
            try:
                c.send("wait 120")
                now = retrace(c)
            except Exception as e:
                print(f"FAIL  {name}: the game does not answer ({e})")
                bad += 1
                break
            good = now > last and game.poll() is None
            bad += not good
            print(f"{'ok  ' if good else 'FAIL'}  {name}: retrace {last} -> {now}" + (f" ({said[:70]})" if said else ""))
            last = now
        text = open(os.path.join(args.work, "log.txt"), errors="replace").read()
        for line in text.splitlines():
            if line.startswith(("crash:", "hang:", "stall:", "display:")):
                print("  " + line[:160])
                bad += line.startswith(("crash:", "hang:"))
        try:
            c.send("quit")
        except Exception:
            pass
        time.sleep(3)
    finally:
        if game.poll() is None:
            os.killpg(game.pid, 9)
        wm.kill()
        xv.kill()
    print("PASS" if bad == 0 else f"FAIL: {bad}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
