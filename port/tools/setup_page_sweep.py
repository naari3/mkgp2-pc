#!/usr/bin/env python3
"""Races started from the developers' set-up page, one setting after another.

The page (entry "Game" of the developers' scene list, docs/port/debug.md)
offers combinations the normal game never builds, and some of them end the
program (docs/port/census.md section 52). This script starts a fresh copy of
the game for each line of settings, walks through the scene list to the page
with the control port (docs/port/control.md), sets the rows, leaves with
`devstart`, lets the automatic driver run for a while and says whether the
copy is still alive. A copy that dies runs under gdb, so the line names the
function it died in.

    python3 port/tools/setup_page_sweep.py --iso /path/to/the.iso
    python3 port/tools/setup_page_sweep.py --iso ... "stage=4 type=1 mode=1" "enemy=0 frames=6000"

A line is `row=value ...`; rows are stage, type, direction, zone, chara,
kart, mode, enemy, count, round, class, jump, level (numbers as the page
shows them) and item0..item2 (the next item number the page offers at or
after the value). Other words on a line:

    frames=N     frames to let the race run (default 2500)
    pre=race     first a normal play is started (coin, default choices) and
                 left for the scene list during its race
    pre=select   first a coin and one press, left in the selection screens
    again=N      the page is used N more times in the same run
    then         between two groups of rows: the race of the first group is
                 left for the scene list and the page is set again

Without lines, the built-in list (134 lines, about ten minutes with the
no-graphics executable on four cores). --exe build/pc-gfx/cmake/mkgp2-gfx
runs the full executable under xvfb-run, one copy at a time (several copies
under a software renderer give false failures), about three minutes a line.
--exe port/tools/wine_nogfx.sh runs the Windows executable under Wine.

The cabinet link is off (`MKGP2PC_LINK=0`) unless `MKGP2PC_LINK_MODE` is set
in the environment, which is then passed on.

Each copy runs in its own folder under --work with its log in log.txt; the
rows as the page showed them are in page.txt. Exit status 1 when a copy
died or the page could not be operated.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ROWS = {"stage": 0, "type": 1, "direction": 2, "zone": 3, "chara": 4, "kart": 5, "mode": 6, "enemy": 7, "count": 8,
        "round": 9, "class": 10, "jump": 11, "level": 12, "item0": 13, "item1": 14, "item2": 15}
GAME_ROW = 8   # overlay row of "Game" in the scene list (entry 2, the list starts at row 6)


def full(exe):
    """The executable with graphics?"""
    return "gfx" in os.path.basename(exe).replace("nogfx", "")


def builtin():
    lines = ["stage=0", "stage=8 type=1 zone=3"]
    lines += [f"enemy={e} frames=6000" for e in (0, 1, 2)]
    for s in range(1, 9):
        lines += [f"stage={s} type={t} direction=1 zone={(s + t) % 3 + 1} frames=1500" for t in (0, 1)]
        lines.append(f"stage={s} type=1 mode=1 frames=1500")
    lines += ["mode=2", "stage=4 type=1 mode=2"]
    lines += [f"chara={c} kart=1 frames=1200" for c in range(13)]
    for c in (1, 5, 9, 12):
        lines += [f"chara={c} kart=2 frames=1200", f"chara={c} kart=3 frames=1200"]
    lines += ["level=0", "level=2 class=2 enemy=7 frames=6000", "count=0", "stage=5 round=7", "item0=160 item1=170 item2=180",
              "pre=race", "pre=select", "again=2", "then stage=4 type=1", "stage=4 type=1 then stage=7 then stage=2 type=1 mode=1"]
    lines += [f"stage={s}" for s in range(9, 17)]
    # eight karts: grid places 7 and 8 lie behind the path's first node on some courses
    for s in range(1, 9):
        lines += [f"stage={s} type={t} direction={d} enemy={e} frames=600" for t in (0, 1) for d in (0, 1) for e in (6, 7)]
    return lines


def one(args, number, line):
    visits, opt = [{}], {"frames": 2500, "pre": "boot", "again": 0}
    for word in line.split():
        if word == "then":
            visits.append({})
            continue
        k, v = word.split("=")
        if k in ROWS:
            visits[-1][k] = int(v)
        elif k == "pre":
            opt[k] = v
        elif k in opt:
            opt[k] = int(v)
        else:
            raise SystemExit(f"{line}: no such row or option: {k}")
    port = args.control + number
    d = os.path.abspath(os.path.join(args.work, f"{number:03d}"))
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
               SDL_AUDIODRIVER="dummy", MKGP2PC_FAST="1", MKGP2PC_DEBUG="1")
    if "MKGP2PC_LINK_MODE" not in env:   # a link mode given from outside is kept (the BATTLE rows)
        env["MKGP2PC_LINK"] = "0"
    cmd = ["gdb", "-batch", "-ex", "handle all nostop noprint pass"]
    for sig in ("SIGSEGV", "SIGBUS", "SIGFPE", "SIGILL", "SIGABRT"):
        cmd += ["-ex", f"handle {sig} stop print"]
    cmd += ["-ex", "run", "-ex", "bt 14", os.path.abspath(args.exe)]
    if args.exe.endswith(".sh"):   # wine_nogfx.sh: Wine writes the backtrace
        cmd = [os.path.abspath(args.exe)]
    if full(args.exe):
        cmd = ["xvfb-run", "-a"] + cmd
    with open(os.path.join(d, "log.txt"), "w") as log:
        p = subprocess.Popen(cmd, cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    ok = False
    try:
        c = None
        for _ in range(240):
            try:
                c = Control(port=port, timeout=600.0)
                break
            except Exception:
                if p.poll() is not None:
                    break
                time.sleep(0.5)
        if c is None:
            raise RuntimeError("no answer on the control port")

        def status():
            text = " ".join(c.send("status")[1])
            return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", text)}

        def overlay():
            out = {}
            for row in c.send("overlay")[1]:
                m = re.match(r"layer 2 column (\d+) row (\d+): (.*)", row)
                if m:
                    out[(int(m.group(1)), int(m.group(2)))] = m.group(3)
            return out

        def shown(o, row):
            return int(re.search(r": *(\d+) :", o[(3, row)]).group(1))

        def race(frames):
            for _ in range(600):
                s = status()
                if s.get("flow") == "4" and s.get("race_started") == "1":
                    break
                c.send("wait 10")
            c.send("autodrive on")
            c.send(f"wait {frames}")
            return status()

        def normal_play():
            c.send("coin")
            c.send("coin")
            for _ in range(200):
                if status()["flow"] == "4":
                    break
                c.send("press item 4")
                c.send("wait 40")

        def page(sets):
            c.send("flow=-4,-1")
            c.send("wait 40")
            for _ in range(30):   # the list remembers its cursor
                o = overlay()
                cursor = [k[1] for k in o if o[k] == "=>"]
                if (cursor[0] if cursor else 6) == GAME_ROW:
                    break
                c.send("press service 3")
                c.send("wait 6")
            c.send("press item")
            c.send("wait 40")
            if status()["flow"] != "2":
                raise RuntimeError("the set-up page did not open")
            row = 0
            for k, v in sets.items():
                while row != ROWS[k]:
                    c.send("press devdown 3")
                    c.send("wait 6")
                    row = (row + 1) % 16
                if row >= 13:   # item rows step while the button is held, over the numbers that exist
                    c.send("hold item")
                    for _ in range(4000):
                        if shown(overlay(), row) >= v:
                            break
                        c.send("wait 2")
                    else:
                        raise RuntimeError(f"{k}: no item number at or after {v}")
                    c.send("release item")
                    c.send("wait 6")
                    continue
                for _ in range(40):
                    o = overlay()
                    if o.get((0, row)) != ">>":
                        raise RuntimeError(f"the cursor is not on row {row}")
                    if shown(o, row) == v:
                        break
                    c.send("press item 3")
                    c.send("wait 6")
                else:
                    raise RuntimeError(f"{k}: value {v} not offered")
            o = overlay()
            with open(os.path.join(d, "page.txt"), "a") as f:
                f.write("\n".join(o[k] for k in sorted(o) if k[0] == 3 and k[1] < 16) + "\n\n")
            c.send("press devstart 3")
            c.send("wait 20")

        c.send("wait 200")
        if opt["pre"] == "race":
            normal_play()
            race(600)
        elif opt["pre"] == "select":
            c.send("coin")
            c.send("coin")
            c.send("wait 60")
            c.send("press item 4")
            c.send("wait 120")
        s = {}
        for sets in visits * (1 + opt["again"]):
            page(sets)
            s = race(opt["frames"])
        result = "alive, " + " ".join(f"{k} {s.get(k)}" for k in ("flow", "race_started", "race_ended"))
        own = [row for row in c.send("karts")[1] if " own " in f" {row} "]
        if own:   # where the player's kart is: node, lap and rank show whether the race counts it
            m = re.search(r"node -?\d+.*", own[0])
            result += ", own kart " + (m.group(0) if m else own[0])
        ok = True
    except Exception as e:
        time.sleep(3)   # gdb is writing the backtrace
        text = open(os.path.join(d, "log.txt"), errors="replace").read()
        m = re.search(r"received signal (\w+).*?\n((?:#.*\n)+)", text, re.S)
        if m:
            frames = []
            for row in m.group(2).splitlines()[:5]:
                at = re.search(r" at (\S+)$", row)
                frames.append(re.sub(r"^#\d+ +(0x[0-9a-f]+ in )?", "", row).split(" (")[0] + (" " + at.group(1) if at else ""))
            result = f"DIED {m.group(1)}: " + " < ".join(frames)
        elif "Unhandled exception" in text:
            result = "DIED " + " ".join(text[text.index("Unhandled exception"):].split())[:300]
        else:
            result = f"FAILED {type(e).__name__}: {e}"[:300]
    finally:
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except Exception:
            pass
    print(f"{number:03d} {line or '(defaults)'} -> {result}", flush=True)
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("lines", nargs="*", help="settings, one run each (default: the built-in list)")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "setup_page_sweep"))
    ap.add_argument("--control", type=int, default=29800, help="first control port (one per run)")
    ap.add_argument("--jobs", type=int, default=0, help="copies at a time (default: 3, and 1 for the full executable)")
    args = ap.parse_args()
    lines = args.lines or builtin()
    jobs = args.jobs or (1 if full(args.exe) else 3)
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        results = list(pool.map(lambda nl: one(args, nl[0], nl[1]), enumerate(lines, 1)))
    print(f"{sum(results)} of {len(results)} alive")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
