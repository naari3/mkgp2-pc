#!/usr/bin/env python3
"""Pictures of the game's main screens and of every course, to compare two builds.

    python3 port/tools/screen_check.py shoot --exe A/mkgp2-gfx --out shots/a [--aspect 16:9] [--hires DIR]
    python3 port/tools/screen_check.py shoot --exe B/mkgp2-gfx --out shots/b ...
    python3 port/tools/screen_check.py compare shots/a shots/b

The pictures stay on this machine: nothing of the game goes into the
repository. Each "play" below is one run of the rendering build under its
own Xvfb, without the frame limit and with every frame drawn, so that a
retrace shows the same picture in every run (census.md 89 and 93, frame_shots.py).
The game reads the clock in many places (blinking, menus, random seeds,
busy waits) and the dummy sound device runs on wall time; so each run sets
MKGP2PC_FRAME_CLOCK=1 (os_min.c: the time base follows the frame counter)
and MKGP2PC_AUDIO_DUMP=/dev/null (sound mixed a frame at a time). A build
from before the frame clock (main before 2026-12-31) needs that OSGetTime
copied in, with the same starting date, or every blink and the demo races
differ. Inputs are given by retrace (MKGP2PC_SCRIPT: coins, the item button, the
test switch). Where a control-port command is needed (autodrive), the game
is paused at that retrace by the script, the command is sent while it
stands, and it is resumed, so the command lands on the same frame every
run. A course is reached by making the attract demo load it (force_cup.gdb;
the line of the breakpoint is looked up in the build's own source, --src).

Plays (--plays picks some by name, `course_*` all courses; `--plays quick`
is the short set for the daily upstream check, under two minutes a build
on four cores):
  boot      the NOTICE screen, the logo, the attract pages and its demo race
  gp        coins, every selection screen of a Grand Prix, the course intro,
            the race on autodrive, the goal, results and the podium
  menus     the same up to the first seconds of the race
  card      the same start with the card reader on and no card: the card
            screens
  test      the test mode's menu and pages
  course_<cup>_<long>_<variant>_r<rev>
            each course the game can ask for (cup rounds and the course
            menu), in the demo race, four retraces each

Options that change the picture: --aspect 16:9 (MKGP2PC_ASPECT), --hires DIR
(MKGP2PC_HIRES with that folder). Compare only folders shot with the same
options.

compare prints, for each picture, how many pixels differ (or, when the
second folder was shot with --burst N, that the same picture is k frames
away: the builds differ in timing only), writes a picture
of the differences (`*_diff.png`, changed pixels white) and a side-by-side
of the two (`*_ab.png`) into the second folder, and a summary,
compare.txt. Builds whose race runs differ (a change in the game's float
maths or in the order of random numbers moves the karts) cannot be
compared frame by frame in races: the summary says which plays differ from
their first picture on.

Linux only (Xvfb, gdb for the courses).
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from frame_shots import read_xwd, save_png  # noqa: E402
from mkgp2ctl import Control  # noqa: E402

ITEM_DOWN, ITEM_UP = "sw=00,00,20", "sw=00,00,00"


def presses(first, last, every):
    """The item button pressed for six frames every `every` retraces."""
    out = []
    for r in range(first, last + 1, every):
        out += [(r, ITEM_DOWN), (r + 6, ITEM_UP)]
    return out


# Retraces checked with main of 2026-12-31 and the build of 2026-12-22: the
# selection screens are the same in both (title 609, entry 703, ... loading
# 2116, race flow 2152). A picture is taken in the middle of each screen.
GP_INPUT = [(700, "coin"), (710, "coin")] + presses(1000, 2800, 90)
GP_SHOTS = {650: "title", 800: "entry", 1000: "class", 1200: "chara", 1420: "camera", 1620: "cup",
            1800: "round", 2000: "items", 2140: "loading", 2300: "intro", 2600: "intro2"}
PLAYS = {
    "boot": dict(shots={60: "notice", 700: "logo", 900: "attract1", 1100: "attract2", 1300: "attract3",
                        1500: "demo1", 2400: "demo2", 3600: "demo3"}),
    "gp": dict(input=GP_INPUT, shots={**GP_SHOTS, 3000: "race1", 4000: "race2", 6000: "race3"},
               # autodrive from the countdown's end (2874 on 12-31, 2907 on 12-22): before both
               ctl={2860: ["autodrive on plain"]}, after="race_ended", after_shots=[60, 300, 600, 900, 1200, 1500]),
    # the gp play without the race to its goal: for the daily check (--plays quick)
    "menus": dict(input=GP_INPUT, shots={**GP_SHOTS, 3000: "race1"}),
    # card reader on, no card: the NOTICE lasts longer, then the card offer and the name entry
    "card": dict(input=GP_INPUT[:2] + presses(1000, 1400, 90), env={"MKGP2PC_CARD": "1"},
                 shots={1100: "make_card", 1300: "make_card2", 1500: "name", 1800: "name2"}),
    # the test switch restarts the program into the test mode (port/platform/runtime/reset.c):
    # the pictures and presses count from that restart (MKGP2PC_RESET_SCRIPT_FILE)
    "test": dict(input=[(700, "op=40"), (706, "op=00")],
                 after_reset=[(400, "op=80"), (406, "op=00"), (600, "op=80"), (606, "op=00"), (800, "op=40"),
                              (806, "op=00"), (1200, "op=40"), (1206, "op=00")],
                 shots={300: "menu", 500: "menu2", 700: "menu3", 1000: "page", 1400: "page2"}),
}
QUICK = ["boot", "menus", "test"]


def course_list(src):
    """(cup, long, variant, reverse) the game can ask for, from clFlow.cpp (as cup_sweep.sh)."""
    text = src("src/game/clFlow.cpp")
    try:  # the tables name cups by enum (include/game/GameIds.h) since 2026-12
        names = {n: int(v, 0) for n, v in re.findall(r"\b([A-Za-z_]\w*) = (-?\w+),", src("include/game/GameIds.h"))}
    except Exception:
        names = {}

    def table(name):
        body = text[text.index(name):]
        body = body[body.index("{"):body.index("};")]
        return [[names[v] if v in names else int(v, 0) for v in re.findall(r"-?\w+", row)[:3]]
                for row in re.findall(r"\{([^{}]*)\}", body)]

    rounds = table("CupCourseEntry g_cupCourseEntries")
    seen = []
    for row, cup in enumerate([7, 1, 8, 2, 3, 4, 5, 6]):
        for long_, variant, rev in rounds[row * 8:row * 8 + 8]:
            seen.append((cup, long_, variant, rev))
    for entry in table("CourseSelectEntry g_courseSelectEntries"):
        seen.append((entry[0], entry[1], entry[2], 0))
    return sorted(set(seen))


def source_reader(where):
    """Read a file of the build's source: a folder, or a git revision of this repository."""
    if os.path.isdir(where):
        return lambda path: open(os.path.join(where, path)).read()
    return lambda path: subprocess.run(["git", "-C", ROOT, "show", f"{where}:{path}"], check=True,
                                       capture_output=True, text=True).stdout


def all_plays(src):
    plays = dict(PLAYS)
    for combo in course_list(src):
        plays["course_%d_%d_%d_r%d" % combo] = dict(course=combo, shots={1500: "a", 1800: "b", 2100: "c", 2700: "d"})
    return plays


def status(c):
    return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(c.send("status")[1])))


def drop_stale_lock(display):
    """An Xvfb that was killed leaves its lock; once its process number belongs
    to another program, Xvfb takes the display for one in use and does not start."""
    lock = f"/tmp/.X{display}-lock"
    try:
        pid = int(open(lock).read())
        with open(f"/proc/{pid}/comm") as f:
            name = f.read().strip()
    except (OSError, ValueError):
        return  # no lock, or nobody has the number: Xvfb sees to it
    if name not in ("Xvfb", "Xorg"):
        os.remove(lock)


def run_play(args, name, play, slot, line):
    out = os.path.join(args.out, name)
    work = os.path.join(os.path.abspath(args.out), ".run", name)
    fb = os.path.join(work, "fb")
    subprocess.run(["rm", "-rf", work])
    os.makedirs(fb)
    os.makedirs(out, exist_ok=True)
    for old in os.listdir(out):
        if old.endswith(".png"):
            os.remove(os.path.join(out, old))
    display, port = args.display + slot, args.control + slot
    stops = sorted(set(play["shots"]) | set(play.get("ctl", {})))
    # --burst N: a shot also takes the N frames before and after it (the game
    # stops N frames early and goes on a frame at a time)
    early = {r: (args.burst if r in play["shots"] and r not in play.get("ctl", {}) else 0) for r in stops}
    pauses = [(r - early[r], "pause") for r in stops]
    script = sorted(play.get("input", []) + ([] if "after_reset" in play else pauses))
    env = dict(os.environ, DISPLAY=f":{display}", XDG_DATA_HOME=os.path.join(work, "user"),
               MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_NOLIMIT="1", MKGP2PC_CARD="0", MKGP2PC_LINK="0",
               SDL_AUDIODRIVER="dummy", MKGP2PC_CONTROL=str(port), MKGP2PC_SPIKE_MS="0", MKGP2PC_STALL_MS="0",
               # the time base and the sound follow the frame counter, not the machine's speed
               MKGP2PC_FRAME_CLOCK="1", MKGP2PC_AUDIO_DUMP=os.devnull,
               MKGP2PC_SCRIPT="; ".join(f"{r} {cmd}" for r, cmd in script))
    env.pop("MKGP2PC_ASPECT", None)
    if args.aspect:
        env["MKGP2PC_ASPECT"] = args.aspect
    if args.hires:
        env.update(MKGP2PC_HIRES="1", MKGP2PC_HIRES_DIR=os.path.abspath(args.hires))
    env.update(play.get("env", {}))
    if getattr(args, "backup", None):  # the cabinet's settings and records (backup_ram.bin in the play's folder)
        shutil.copy(args.backup, os.path.join(work, "backup_ram.bin"))
        env.pop("MKGP2PC_BACKUP_FILE", None)
    if "after_reset" in play:
        path = os.path.join(work, "after_reset.txt")
        with open(path, "w") as f:
            f.write("".join(f"{r} {cmd}\n" for r, cmd in sorted(play["after_reset"] + pauses)))
        env["MKGP2PC_RESET_SCRIPT_FILE"] = path
    cmd = [os.path.abspath(args.exe)]
    if "course" in play:
        cup, long_, variant, rev = play["course"]
        cmd = ["gdb", "-q", "-batch", "-ex", f"set $cup={cup}", "-ex", f"set $long={long_}",
               "-ex", f"set $variant={variant}", "-ex", f"set $rev={rev}", "-ex", f"set $line={line}",
               "-ex", "set $maxloads=1000",
               "-x", os.path.join(HERE, "force_cup.gdb"), cmd[0]]
    drop_stale_lock(display)
    xvfb = subprocess.Popen(["Xvfb", f":{display}", "-screen", "0", "1280x1024x24", "-fbdir", fb],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.0)
    log = open(os.path.join(work, "log.txt"), "w")
    game = subprocess.Popen(cmd, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    taken, note = 0, ""

    def shot(label):
        time.sleep(args.settle)
        w, h, rows = read_xwd(os.path.join(fb, "Xvfb_screen0"))
        save_png(os.path.join(out, label + ".png"), w, h, rows)

    try:
        c = None
        for _ in range(400):
            try:
                c = Control(port, timeout=60)
                break
            except Exception:
                if game.poll() is not None:
                    break
                time.sleep(0.25)
        if c is None:
            return name, 0, "the control port did not answer"
        if "after_reset" in play:
            # The reset starts the program again (a new process that opens
            # the port again, or the same one with the frame counter from 0)
            deadline = time.time() + args.limit
            last = 0
            while True:
                try:
                    r = int(status(c).get("retrace", 0))
                    if r < last:
                        break
                    last = r
                except Exception:
                    c = None
                    for _ in range(400):
                        try:
                            c = Control(port, timeout=60)
                            break
                        except Exception:
                            time.sleep(0.25)
                    if c is None:
                        return name, 0, "the control port did not answer after the reset"
                    break
                if time.time() > deadline or game.poll() is not None:
                    return name, 0, "no reset"
                time.sleep(0.1)
        for r in stops:
            deadline = time.time() + args.limit
            while True:
                s = status(c)
                if s.get("paused") == "1" and int(s.get("retrace", 0)) >= r - early[r]:
                    break
                if time.time() > deadline or game.poll() is not None:
                    return name, taken, f"retrace {r} not reached"
                time.sleep(0.1)
            if r in play["shots"]:
                label = "%06d_%s" % (r, play["shots"][r])
                for k in range(-early[r], early[r] + 1):
                    if k > -early[r]:
                        c.send("step")
                    shot(label if k == 0 else "%s@%+d" % (label, k))
                    taken += 1
            for command in play.get("ctl", {}).get(r, []):
                c.send(command)
            if r != stops[-1] or not play.get("after"):
                c.send("resume")
        if play.get("after"):
            # From the last stop on, the game goes on in steps of ten frames
            # (resume, wait 10, pause: the same frames every run) until the
            # status field turns 1 (the goal); pictures are counted from
            # that step.
            at = stops[-1]

            def advance(n):
                nonlocal at
                c.send("resume")
                c.send(f"wait {n}")
                c.send("pause")
                at += n

            deadline = time.time() + args.limit * 4
            while status(c).get(play["after"]) != "1":
                if time.time() > deadline or game.poll() is not None:
                    return name, taken, f"{play['after']} never came"
                advance(10)
            note = f"{play['after']} by script retrace {at}"
            done = 0
            for n in play["after_shots"]:
                advance(n - done)
                done = n
                shot("after_%04d" % n)
                taken += 1
        try:
            c.send("quit")
        except Exception:
            pass
    except Exception as e:  # a copy that dies closes the port
        return name, taken, f"ended: {e}"
    finally:
        for _ in range(20):
            if game.poll() is not None:
                break
            time.sleep(0.25)
        if game.poll() is None:
            os.killpg(game.pid, 9)
            game.wait()
        xvfb.kill()
        xvfb.wait()
    return name, taken, note


def shoot(args):
    src = source_reader(args.src)
    plays = all_plays(src)
    names = list(plays)
    if args.plays:
        want = []
        for w in args.plays.split(","):
            want += QUICK if w == "quick" else [n for n in names if n == w or (w.endswith("*") and n.startswith(w[:-1]))]
        names = [n for n in names if n in want]
    text = src("src/game/clCSSceneAttract.cpp").splitlines()
    line = next(i for i, t in enumerate(text, 1) if "g_courseVariantIdx = 0;" in t) + 1
    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, "options.txt"), "w") as f:
        f.write(f"exe {os.path.abspath(args.exe)}\naspect {args.aspect or '4:3'}\nhires {args.hires or 'off'}\n")
    slots = list(range(args.jobs))
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        busy = {}
        for name in names:
            if len(busy) == args.jobs:
                done, _ = concurrent.futures.wait(busy, return_when=concurrent.futures.FIRST_COMPLETED)
                for d in done:
                    slots.append(busy.pop(d))
                    report(d.result())
            slot = slots.pop(0)
            busy[pool.submit(run_play, args, name, plays[name], slot, line)] = slot
        for d in concurrent.futures.as_completed(busy):
            report(d.result())


def report(result):
    name, taken, note = result
    print(f"{name}: {taken} pictures{(' - ' + note) if note else ''}", flush=True)


def compare(a, b):
    from PIL import Image, ImageChops
    lines, bad = [], 0
    for play in sorted(p for p in os.listdir(a) if os.path.isdir(os.path.join(a, p)) and not p.startswith(".")):
        first = None
        rows = []
        for name in sorted(n for n in os.listdir(os.path.join(a, play)) if n.endswith(".png")
                           and not n.endswith(("_diff.png", "_ab.png")) and "@" not in n):
            pa, pb = os.path.join(a, play, name), os.path.join(b, play, name)
            if not os.path.exists(pb):
                rows.append(f"  {name}: missing in {b}")
                first = first or name
                continue
            ia, ib = Image.open(pa).convert("RGB"), Image.open(pb).convert("RGB")
            diff = ImageChops.difference(ia, ib).convert("L").point(lambda v: 255 if v else 0)
            n = diff.histogram()[255]
            box = diff.getbbox()
            shift = None
            if n:
                # the same picture a few frames earlier or later (--burst on the second build)?
                for k in sorted(range(-60, 61), key=abs):
                    pk = pb[:-4] + "@%+d.png" % k
                    if k and os.path.exists(pk):
                        dk = ImageChops.difference(ia, Image.open(pk).convert("RGB")).convert("L")
                        if dk.getbbox() is None:
                            shift = k
                            break
            if shift is not None:
                rows.append(f"  {name}: the same picture {shift:+d} frames away in {b}")
                continue
            rows.append(f"  {name}: {n} pixels differ" + (f" in {box}" if box else ""))
            if n:
                first = first or name
                diff.save(pb[:-4] + "_diff.png")
                crop = box and (max(0, box[0] - 16), max(0, box[1] - 16), box[2] + 16, box[3] + 16)
                sa, sb = ia.crop(crop), ib.crop(crop)
                ab = Image.new("RGB", (sa.width * 2 + 8, sa.height), "magenta")
                ab.paste(sa, (0, 0))
                ab.paste(sb, (sa.width + 8, 0))
                ab.save(pb[:-4] + "_ab.png")
        if not rows:
            first = "(no pictures in %s)" % a
        elif os.path.isdir(os.path.join(b, play)):
            for name in sorted(n for n in os.listdir(os.path.join(b, play)) if n.endswith(".png")
                               and not n.endswith(("_diff.png", "_ab.png")) and "@" not in n
                               and not os.path.exists(os.path.join(a, play, n))):
                rows.append(f"  {name}: missing in {a}")
                first = first or name
        bad += first is not None
        lines.append(f"{play}: " + (f"differs from {first} on" if first else "same") )
        lines += rows
    text = "\n".join(lines) + f"\n{bad} plays differ\n"
    open(os.path.join(b, "compare.txt"), "w").write(text)
    print(text, end="")
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="what", required=True)
    s = sub.add_parser("shoot")
    s.add_argument("--exe", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    s.add_argument("--src", default=ROOT, help="the build's source: a folder or a git revision (default: this tree)")
    s.add_argument("--plays", help="comma-separated names, 'course_*' for every course, 'quick' for boot, menus and test")
    s.add_argument("--aspect", help="16:9 for the wide picture")
    s.add_argument("--backup", help="a backup memory file (backup_ram.bin) every play starts with")
    s.add_argument("--hires", metavar="DIR", help="high-resolution textures from this folder")
    s.add_argument("--jobs", type=int, default=4)
    s.add_argument("--display", type=int, default=110, help="first Xvfb display number")
    s.add_argument("--control", type=int, default=29910, help="first control port")
    s.add_argument("--burst", type=int, default=0, metavar="N",
                   help="also the N frames before and after each picture (for builds whose timing differs)")
    s.add_argument("--settle", type=float, default=1.0, help="seconds paused before the screen is read")
    s.add_argument("--limit", type=float, default=900, help="seconds to reach each picture")
    c = sub.add_parser("compare")
    c.add_argument("a")
    c.add_argument("b")
    args = ap.parse_args()
    if args.what == "compare":
        sys.exit(compare(args.a, args.b))
    if not args.iso:
        ap.error("--iso (or MKGP2_ISO) is needed")
    shoot(args)


if __name__ == "__main__":
    main()
