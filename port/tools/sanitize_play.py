#!/usr/bin/env python3
"""Plays every course on the sanitizer build and lists what the sanitizers
reported (docs/port/sanitize.md).

    python3 port/tools/sanitize_play.py --iso /path/to/the.iso [gp] [ta] [ch] [--jobs 3]
    python3 port/tools/sanitize_play.py --report build/sanitize_play

Each play is one copy of build/pc-census-san/mkgp2-nogfx in its own folder
under --work: two coins, the selection screens with the item button (time
attack: the cancel button held on the class screen, as clFlowClass wants),
then on the screen before the race (GP_PLEASE 37 / TA_PLEASE 38) the course
is written into the game's choice (g_cupId, g_roundIndex and what
SetCourseParams sets from g_cupCourseEntries, src/game/clFlow.cpp) with the
control port's w32, the automatic driver races, and no input follows until
the attract loop is back. One play per distinct course of each cup: the
eight rounds of a cup name 4 to 6 courses (short, long, variants, reverse).

The automatic driver drives with its items and hops (PR 344); with
--chara-cycle the player's character goes round the 13 from play to play,
written with the course, so that each one's own items come up.

--poke writes more of the game's state while a given selection screen shows
(the scene numbers are the FLOW_* of include/game/GameIds.h): with --card,
the coin mileage on the class screen (11) unlocks the kart screen and the
first-person view, the Koopa cup on the round screen (27) makes the round an
item-select one (IsItemSelectAllowed: the item screen, clFlowItem).

After the race, --more-races N inserts two coins and presses the item
button, so the game continues: after a won Grand Prix race and the continue,
a second won race goes straight on (clCSSceneNextRaceGP). --race-press
cancel:20 toggles the first-person view during the race (with the mileage
poke above), --wander steers off the driver's line now and then (the water,
mud and grass effects). A time attack record is beaten with
--poke 38:g_ccClass=2,_ZL15taNormalRecords+12=0x4479C000 (150 cc, the first
cup's record 999 seconds: MarkCourseCompleted, PlayStats_IncTaBestRecord).

ch plays the eight challenge games (cups 9 to 16): g_cupId on GP_PLEASE
makes GameMode_DispatchSceneInit__Fv start the cup's demo, which leads to the
game (flow 15, MiniGame_CreateByCupId). Those have no course path, so the
automatic driver gets its goals from port/tools/challenge_goals.py (the
watermelon and the checkpoints, the goal lines and gates, the coins, the
NokoNokos, the rival's path) ten times a second; these plays run in real
time (MKGP2PC_HZ=60) for that. Where driving does not win, the play writes
the game's win state after a few seconds (marked "assisted" in the result),
so that the code after a win is played too. Then it waits for the attract
loop like the others.

--gfx plays on the build with graphics instead (build/pc-gfx/cmake/mkgp2-gfx
unless --exe says otherwise; under xvfb-run when there is no DISPLAY; in the
cloud also MKGP2PC_BACKEND=vulkan MKGP2PC_ALLOW_CPU=1), each play with a
user folder of its own, so only the pipeline list beside the executable
(port/gfx/package/initial_pipeline_cache.db) is known at the start. Each
race's `race events:` line then has to say that the running race, past its
first two seconds, compiled no pipeline, handed at most 64 KB of texture data
to the GPU and no enlarged picture ("NEW IN THE RACE" in the result
otherwise, and the run fails). A pipeline or texture first met in a race
shows up so in about a minute and a half:

    python3 port/tools/sanitize_play.py --gfx --only gp_cup2_round1

(census.md 129; the hitch: lines in the play's log.txt say in which frame
and after which file.)

The report (report.txt in --work, also printed) gives each place a sanitizer
named once, with how many plays reached it, the first play and the first
frames of its stack.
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
import challenge_goals  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# CupCourse_GetRoundEntry: the table row of each cup id
CUP_ROW = {7: 0, 1: 1, 8: 2, 2: 3, 3: 4, 4: 5, 5: 6, 6: 7}


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def course_table():
    text = open(os.path.join(ROOT, "src", "game", "clFlow.cpp"), encoding="utf-8").read()
    body = text.split("g_cupCourseEntries[9][8] = {", 1)[1].split("};", 1)[0]
    rows = [[tuple(int(x) for x in e) for e in re.findall(r"\{\s*(\d+),\s*(\d+),\s*(\d+)\s*\}", line)]
            for line in body.splitlines() if "{" in line]
    return [r for r in rows if len(r) == 8]


def plays(modes):
    table = course_table()
    out = []
    for mode in modes:
        if mode == "ch":
            out += [(f"ch_cup{cup}", "ch", cup, 0, (0, 0, 0)) for cup in range(9, 17)]
            continue
        for cup in range(1, 9):
            seen = set()
            for rnd in range(8):
                e = table[CUP_ROW[cup]][rnd]
                if e in seen:
                    continue
                seen.add(e)
                out.append((f"{mode}_cup{cup}_round{rnd}", mode, cup, rnd, e))
    return out


def play(args, k, spec):
    name, mode, cup, rnd, (long_round, variant, reverse) = spec
    port = args.control + k
    work = os.path.join(args.work, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
               MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy",
               ASAN_OPTIONS="halt_on_error=0:detect_leaks=0" + (":" + os.environ["ASAN_OPTIONS"] if os.environ.get("ASAN_OPTIONS") else ""),
               UBSAN_OPTIONS="print_stacktrace=1")
    # the challenge games' driver steers from outside the game: real time there
    fast = "MKGP2PC_NOLIMIT" if args.every_frame else "MKGP2PC_FAST"
    env["MKGP2PC_HZ" if mode == "ch" else fast] = "60" if mode == "ch" else "1"
    if getattr(args, "backup", None):  # the cabinet's settings and records (backup_ram.bin in the play's folder)
        shutil.copy(args.backup, os.path.join(work, "backup_ram.bin"))
        env.pop("MKGP2PC_BACKUP_FILE", None)
    if args.card:  # a card in the reader from the start (the card's screens, the time attack's password)
        shutil.copy(args.card, os.path.join(work, "card.bin"))
        env.update(MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=os.path.abspath(os.path.join(work, "card.bin")))
    cmd = [os.path.abspath(args.exe)]
    if args.gfx:
        env.update(XDG_DATA_HOME=os.path.join(work, "user"), MKGP2PC_HITCH_LOG="1")
        if not os.environ.get("DISPLAY"):
            cmd = ["xvfb-run", "-a", "-s", "-screen 0 1280x960x24"] + cmd
    log = open(os.path.join(work, "log.txt"), "w")
    p = subprocess.Popen(cmd, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    before = {"gp": "37", "ta": "38", "ch": "37"}[mode]
    pokes = {}
    for spec in args.poke or ():
        scene, _, sets = spec.partition(":")
        pokes.setdefault(scene, []).extend(tuple(x.split("=", 1)) for x in sets.split(","))
    choice = {"g_cupId": cup, "g_roundIndex": rnd, "g_longRoundFlag": long_round,
              "g_courseVariantIdx": variant, "g_reverseRoundFlag": reverse}
    if args.chara_cycle and mode != "ch":  # each play another character: their own items
        choice["g_characterId"] = k % 13
    result = "the control port did not answer"
    try:
        c = None
        for _ in range(600):
            try:
                c = Control(port=port, timeout=900.0)
                break
            except Exception:
                if p.poll() is not None:
                    break
                time.sleep(0.5)
        if c is None:
            return name, result

        def st():
            return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(c.send("status")[1])))

        def player():
            m = re.search(r"player (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)", " ".join(c.send("status")[1]))
            return (float(m.group(1)), float(m.group(3))) if m else None

        c.send("wait 600")
        c.send("coin")
        c.send("coin")
        if args.card:
            c.send("card")  # held at the slot: without it the card screen sells a new card
        c.send("wait 300")
        start = time.time()
        while True:
            if p.poll() is not None:
                return name, f"ended in the menus (status {p.returncode})"
            if time.time() - start > 300:
                return name, "the race did not start"
            d = st()
            if d.get("flow") == "4":
                break
            for n, v in pokes.get(d.get("scene"), ()):
                done, _, why = c.send(f"w32 {n} {v}")
                if not done:
                    p.kill()
                    return name, f"--poke {n} was not written: " + why
            if d.get("scene") == before:
                for n, v in choice.items():
                    done, _, why = c.send(f"w32 {n} {v}")
                    if not done:  # a build without AddressSanitizer: every play would drive the same course
                        p.kill()
                        return name, "the course was not chosen: " + why
            held = mode == "ta" and d.get("scene") == "11"
            if held:
                c.send("hold cancel")
                c.send("wait 30")
            c.send("press item 4")
            c.send("wait 40")
            if held:
                c.send("release cancel")
        if mode == "ch":
            goals, game_start, assisted, won = challenge_goals.Goals(c, cup), None, None, None
            nodes = "challenge game"
        else:
            c.send("wait 200")
            c.send("autodrive on")
            nodes = " ".join(c.send("path")[1])
        start, ended, back = time.time(), False, False
        pressed = wandered = start
        side, races, ended_now = 1, 0, False
        while time.time() - start < args.limit and p.poll() is None:
            time.sleep(0.1 if mode == "ch" else 2)
            d = st()
            if mode == "ch" and d.get("flow") == "15" and not ended:
                if game_start is None:
                    game_start = time.time()
                    c.send("autodrive on 300 1.6 %d" % challenge_goals.SIGN.get(cup, 1))
                if d.get("race_ended") == "1":
                    won = goals.won()
                    c.send("autodrive off")
                elif assisted is None and time.time() - game_start > challenge_goals.ASSIST_AFTER.get(cup, 1e9):
                    assisted = goals.assist()
                else:
                    goals.steer(player())
            racing = mode != "ch" and d.get("flow") == "4" and d.get("race_ended") == "0"
            if racing and args.race_press and time.time() - pressed > args.race_press[1]:
                c.send(f"press {args.race_press[0]} 2")
                pressed = time.time()
            if racing and args.wander and time.time() - wandered > args.wander:
                c.send("autodrive off")  # off the line the driver keeps to: grass, water, mud
                c.send("accel 1")
                c.send(f"steer {side}")
                c.send("wait 50")
                c.send("autodrive on")
                side, wandered = -side, time.time()
            if mode != "ch" and d.get("race_ended") == "1" and not ended_now:
                races += 1
            ended_now = d.get("race_ended") == "1"
            if mode != "ch" and ended_now and races <= args.more_races:
                c.send("coin")  # the credit the continue screen asks for, then yes on every screen
                c.send("coin")
                c.send("press item 4")
            ended = ended or ended_now
            if d.get("flow") == "3" and d.get("scene") == "2":
                back = True
                c.send("wait 300")
                break
        alive = p.poll() is None
        if mode == "ch":
            nodes = "%s%s" % ("won" if won else "NOT WON" if won is not None else "win flag not read",
                              ", assisted: " + assisted if assisted else ", driven")
        if races > 1:
            nodes += ", %d races" % races
        result = "%s, %s, %s (%s)" % ("race ended" if ended else "RACE NOT ENDED",
                                      "back in the attract loop" if back else "NOT BACK in the attract loop",
                                      "alive" if alive else f"ENDED with status {p.returncode}", nodes)
        try:
            c.send("quit")
        except Exception:
            pass
        time.sleep(3)
    except Exception as e:
        # a copy that dies mid-play closes the control port: that play's
        # result, not the end of the run
        time.sleep(3)
        result = f"ENDED with status {p.poll()} ({e})"
    finally:
        try:
            os.killpg(p.pid, 9)
        except Exception:
            pass
    if args.gfx:
        result += race_events(os.path.join(work, "log.txt"))
    return name, result


# the running race of the build with graphics, past its first 120 frames
RUNNING = re.compile(r"^race events: .*\| running: pipelines \+(\d+) upload (\d+) KB .* hires \+(\d+) \((\d+) KB\)", re.M)


def race_events(log):
    """What the races of a play with graphics met while running: ", races
    clean" or ", NEW IN THE RACE: ..." (pipelines compiled, texture data
    handed to the GPU above 64 KB, enlarged pictures)."""
    text = open(log, errors="replace").read()
    found = [tuple(int(x) for x in m) for m in RUNNING.findall(text)]
    if not found:
        return ", no race events line"
    bad = [f"race {i + 1}: pipelines +{pl}, upload {up} KB, hires +{h} ({hk} KB)"
           for i, (pl, up, h, hk) in enumerate(found) if pl > 0 or up > 64 or h > 0]
    return f", NEW IN THE RACE: {'; '.join(bad)}" if bad else f", {len(found)} race(s) met nothing new"


def pipeline_list_check(exe):
    """The pipelines of the shipped list that the list beside the executable
    lacks (an older copy makes them look new in the race)."""
    here = os.path.join(os.path.dirname(os.path.abspath(exe)), "initial_pipeline_cache.db")
    shipped = os.path.join(ROOT, "port", "gfx", "package", "initial_pipeline_cache.db")
    if not os.path.exists(here):
        return f"no {here}: every pipeline is new"
    import pipeline_list
    key = lambda r: (r[0], r[1])  # noqa: E731 (type, hash)
    have = {key(r) for r in pipeline_list.read(here)[1]}
    lacks = sum(key(r) not in have for r in pipeline_list.read(shipped)[1])
    if lacks:
        return f"{here} lacks {lacks} pipelines of {shipped}: copy it over"
    return None


def report(work):
    seen = {}
    order = []
    for name in sorted(os.listdir(work)):
        path = os.path.join(work, name, "log.txt")
        if not os.path.exists(path):
            continue
        lines = open(path, errors="replace").read().replace(ROOT + "/", "").splitlines()
        for i, line in enumerate(lines):
            m = re.search(r"((?:src|port|include)/\S+?:\d+):\d+: runtime error: (.*)", line)
            m2 = re.search(r"ERROR: AddressSanitizer: (\S+)", line)
            m3 = re.search(r"==heap_redzones== (.*)", line)
            if not (m or m2 or m3):
                continue
            frames = []
            for f in lines[i + 1:i + 40]:
                if frames and not f.strip().startswith("#"):
                    break   # (the end of this stack)
                fm = re.search(r"#\d+ 0x\w+ in (.+?) ((?:src|port|include|/)\S*)", f)
                if fm:
                    frames.append(f"{fm.group(1)} {fm.group(2)}")
            if m:
                key = (m.group(1), re.sub(r"-?\d+(\.\d+)?", "N", m.group(2)))
                what = m.group(2)
            elif m2:
                key = (m2.group(1), frames[0] if frames else "?")
                what = m2.group(1) + ": " + (lines[i + 1].split(" at ")[0] if i + 1 < len(lines) else "")
            else:
                key = (m3.group(1)[:60], frames[1] if len(frames) > 1 else "?")
                what = m3.group(1)
            if key not in seen:
                seen[key] = [set(), name, what, frames[:6]]
                order.append(key)
            seen[key][0].add(name)
    out = []
    for key in order:
        plays_, first, what, frames = seen[key]
        out.append(f"{key[0]}: {what}\n  {len(plays_)} play(s), first {first}\n    " + "\n    ".join(frames))
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("modes", nargs="*", default=["gp", "ta"], help="gp, ta, ch")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-san", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "sanitize_play"))
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--control", type=int, default=29900, help="control port of the first copy")
    ap.add_argument("--limit", type=int, default=400, help="seconds from the race to the attract loop")
    ap.add_argument("--only", help="plays whose name contains this (or one of these, comma-separated)")
    ap.add_argument("--card", help="a card.bin the game wrote: each play starts with a copy of it in the reader")
    ap.add_argument("--backup", help="a backup memory file (backup_ram.bin) each play starts with: the settings, "
                    "for example an overseas region (settings_check.py region_backup)")
    ap.add_argument("--poke", action="append", metavar="SCENE:NAME=VALUE[,NAME=VALUE]",
                    help="write these into the game (w32) while that selection screen shows, e.g. "
                         "11:g_playerData+0x1B4=99999 (a card's coin mileage: the kart and view unlocks) or "
                         "27:g_cupId=5 (the round screen decides in the Koopa cup: an item-select round)")
    ap.add_argument("--race-press", metavar="BUTTON:SECONDS", type=lambda v: (v.split(":")[0], float(v.split(":")[1])),
                    help="press this button every so many seconds during the race (cancel: the first-person view, "
                         "with a coin mileage of 4,000 or more)")
    ap.add_argument("--wander", type=float, metavar="SECONDS",
                    help="every so many seconds steer off the driver's line for a moment (water, mud, grass)")
    ap.add_argument("--more-races", type=int, default=0, metavar="N",
                    help="after a race, two coins and the item button: continue to the next race (a won Grand "
                         "Prix race goes to the next round) up to N times")
    ap.add_argument("--chara-cycle", action="store_true",
                    help="the player's character goes round the 13 from play to play (written with the course), "
                         "so that the automatic driver meets each one's own items")
    ap.add_argument("--gfx", action="store_true",
                    help="the build with graphics (default build/pc-gfx/cmake/mkgp2-gfx): each race must compile no "
                         "pipeline and hand the GPU no texture data while it runs")
    ap.add_argument("--every-frame", action="store_true",
                    help="draw every frame (MKGP2PC_NOLIMIT): MKGP2PC_FAST leaves most out, and what "
                         "only they would have drawn is not met; with MKGP2PC_BACKEND=null almost as fast")
    ap.add_argument("--report", metavar="WORK", help="only the report of an earlier run")
    args = ap.parse_args()
    if args.gfx:
        if args.exe == ap.get_default("exe"):
            args.exe = os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx")
        warn = pipeline_list_check(args.exe)
        if warn:
            say("WARNING:", warn)
    if args.report:
        sys.stdout.write(report(args.report))
        return 0
    todo = [s for s in plays(args.modes) if args.only is None or any(o in s[0] for o in args.only.split(","))]
    os.makedirs(args.work, exist_ok=True)
    say(f"{len(todo)} plays, {args.jobs} at a time")
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        for name, result in ex.map(lambda ks: play(args, ks[0], ks[1]), enumerate(todo)):
            say(name, result)
            bad += "NOT" in result or "ENDED with" in result or "did not" in result or "NEW IN THE RACE" in result
    text = report(args.work)
    open(os.path.join(args.work, "report.txt"), "w").write(text)
    sys.stdout.write(text)
    say(f"{len(todo) - bad} of {len(todo)} plays went round to the attract loop")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
