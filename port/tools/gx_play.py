#!/usr/bin/env python3
"""Plays courses on the rendering build and keeps, at chosen moments, the
frame's GX commands and its picture (docs/port/gx_features.md).

    python3 port/tools/gx_play.py --iso THE.iso [--only cup1_round0] [--at 60,600,1500]
        [--msaa] [--jobs 2] [--out build/gx_play]

The courses and the way to a race are those of sanitize_play.py: the course
is written into the game's choice on the screen before the race, then the
automatic driver races. --at is counted in frames after the start screen.
Each moment gives <out>/<play>/<frames>.png and a folder of the dump (F9,
docs/port/dumps.md) under <out>/<play>/dumps with gx_fifo.bin.gz;
gx_state_census.py --fifo sums those up. Linux only (Xvfb).
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402
from frame_shots import read_xwd, save_png  # noqa: E402
from sanitize_play import plays, say, ROOT  # noqa: E402


def play(args, k, spec):
    name, mode, cup, rnd, (long_round, variant, reverse) = spec
    work = os.path.join(os.path.abspath(args.out), name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    port, display = args.control + k, f":{args.display + k}"
    xvfb = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x1024x24", "-fbdir", work], stderr=subprocess.DEVNULL)
    env = dict(os.environ, DISPLAY=display, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port),
               MKGP2PC_CARD="0", MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               MKGP2PC_BACKUP="0", MKGP2PC_ALLOW_CPU="1")
    # full speed leaves most frames undrawn; what follows the frames drawn
    # before (the lens flare's fading) needs every one
    env["MKGP2PC_NOLIMIT" if args.every_frame else "MKGP2PC_FAST"] = "1"
    if args.msaa:
        env["MKGP2PC_MSAA"] = "4"
    log = open(os.path.join(work, "log.txt"), "w")
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT)
    before = {"gp": "37", "ta": "38"}.get(mode, "37")
    choice = {"g_cupId": cup, "g_roundIndex": rnd, "g_longRoundFlag": long_round,
              "g_courseVariantIdx": variant, "g_reverseRoundFlag": reverse}
    try:
        c = None
        while c is None and p.poll() is None:
            try:
                c = Control(port=port, timeout=600.0)
            except Exception:  # not up yet
                time.sleep(0.5)
        if c is None:
            return name, "ended before the control port answered"

        def do(line):
            ok, lines, why = c.send(line)
            if not ok:
                raise RuntimeError(f"{line}: {why}")
            return " ".join(lines)

        def st():
            return dict(re.findall(r"(\w+) (-?[\d.]+)", do("status")))

        dumps = os.path.join(work, "dumps")

        def dump():
            do("dump")
            do("wait 20")
            if not args.keep:  # the memory files are 30 MB a dump
                for folder, _, names in os.walk(dumps):
                    if "summary.txt" in names or "gx_fifo.bin.gz" in names:
                        for n in names:
                            if n != "gx_fifo.bin.gz":
                                os.unlink(os.path.join(folder, n))

        if mode == "attract":
            now = 0
            for at in args.at:
                do(f"wait {at - now}")
                do(f"shot {work}/{at}.png")
                dump()
                now = at + 20
            return name, "ok"
        for line in ("wait 600", "coin", "coin", "wait 300"):
            do(line)
        scene = None
        race = "15" if mode == "ch" else "4"
        for _ in range(200):
            d = st()
            if d.get("flow") == race:
                break
            if args.menus and d.get("scene") != scene:
                scene = d.get("scene")
                do("wait 60")
                do(f"shot {work}/scene{scene}.png")
                dump()
            if d.get("scene") == before:
                for n, v in choice.items():
                    do(f"w32 {n} {v}")
            held = mode == "ta" and d.get("scene") == "11"
            if held:
                do("hold cancel")
                do("wait 30")
            do("press item 4")
            do("wait 40")
            if held:
                do("release cancel")
        else:
            return name, "the race did not start"
        do("autodrive on plain")
        now = 0
        for at in args.at:
            do(f"wait {at - now}")
            now = at
            if not c.send(f"shot {work}/{at}.png")[0]:  # with MSAA the frame buffer cannot be read: the screen
                do("pause")
                time.sleep(1.0)
                w, h, rows = read_xwd(os.path.join(work, "Xvfb_screen0"))
                save_png(f"{work}/{at}.png", w, h, rows)
                do("resume")
            for line in args.read:
                say(name, at, line, do(line))
            if not args.no_dump:
                dump()
                now += 20
        try:
            c.send("quit")
            p.wait(20)
        except Exception:
            pass
        return name, "ok"
    except Exception as e:
        return name, f"stopped: {e} (status {p.poll()})"
    finally:
        for q in (p, xvfb):
            if q.poll() is None:
                q.kill()
            q.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("modes", nargs="*", default=["gp"], help="gp, ta, ch, attract")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "gx_play"))
    ap.add_argument("--only", help="plays whose name matches this expression")
    ap.add_argument("--at", default=[300, 900], type=lambda s: [int(x) for x in s.split(",")])
    ap.add_argument("--read", action="append", default=[], help="a control command sent at each moment, its answer printed")
    ap.add_argument("--menus", action="store_true", help="also every selection screen on the way")
    ap.add_argument("--keep", action="store_true", help="keep all files of a dump, not the GX commands only")
    ap.add_argument("--no-dump", action="store_true", help="pictures only")
    ap.add_argument("--every-frame", action="store_true", help="draw every frame (several times slower)")
    ap.add_argument("--msaa", action="store_true")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--control", type=int, default=29950)
    ap.add_argument("--display", type=int, default=150)
    args = ap.parse_args()
    todo = plays([m for m in args.modes if m != "attract"])
    if "attract" in args.modes:
        todo.append(("attract", "attract", 0, 0, (0, 0, 0)))
    todo = [s for s in todo if args.only is None or re.search(args.only, s[0])]
    say(f"{len(todo)} plays, {args.jobs} at a time")
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        for name, result in ex.map(lambda ks: play(args, ks[0], ks[1]), enumerate(todo)):
            say(name, result)
            bad += result != "ok"
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
