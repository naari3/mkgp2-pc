#!/usr/bin/env python3
"""The game at other dates: the date and time the PC version hands the game
(MKGP2PC_CLOCK, port/nogfx/os_min.c) set to a year end, a leap day, the
2038 end of a 32-bit time_t, the end of the console's clock (2136) and
later, and turned back between two runs. The computer's clock is not
touched.

    python3 -I port/tools/date_check.py --iso ISO --base CARD [--only NAME,...]

--base is a card the game bought (card_life.py --games 1); never a player's
own card. Each case starts the build without graphics with the card, plays
one GP race with it (card_life.py's play: the card file is checked as
there) and then reads from the game's memory what it keeps of the date:

  g_backupData.card.savedAt   the calendar time card_backup took when the
                              card was written (shown by the test menu)
  g_backupData.time           OSGetTime() at the last Backup_PublishShadowCopy
                              (shown, not judged: nothing reads it)
  stats.totalPlaySeconds      the operation clock's total (OperationClock,
                              seconds of the day; a run over midnight adds
                              86400 before it subtracts)

and checks: the saved date is the date handed to the game plus the time the
play took; the clock total grew by about that time (not by a day, not
backwards); nothing crashed. The cases that cross midnight start 40 s before
it. "back" runs 2030 and then 2027 on the same backup file.

The conversion of ticks to a date itself is checked apart, for every day
from 2000 to 2110 and random times to 9000, against Python
(port/tests/date/, --conversion): the no-graphics build's
OSTicksToCalendarTime and Aurora's (the build with graphics), the latter
for Linux and, with --wine, for Windows under Wine.
"""
import argparse
import datetime
import os
import random
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import card_life  # noqa: E402

EPOCH = datetime.datetime(2000, 1, 1)
TICKS = 40500000
CASES = [
    # name, the date handed to the game (local time), a second run's date
    ("today", None, None),
    ("year-end", "2026-12-31 23:59:45", None),
    ("leap-day", "2028-02-29 23:59:45", None),
    ("not-leap-2100", "2100-02-28 23:59:45", None),
    ("time_t-2038", "2038-01-19 03:13:55", None),
    ("rtc-end-2136", "2136-02-07 06:28:00", None),
    ("far-2200", "2200-12-31 23:59:45", None),
    ("sunday-night", "2027-01-03 21:30:00", None),
    ("back", "2030-06-01 12:00:00", "2027-01-01 12:00:00"),
]
SAVED_AT = "g_backupData+0x68"       # CardBackup.savedAt (BackupData 0x64 + 4)
BACKUP_TIME = "g_backupData+0x18"
PLAY_SECONDS = "g_backupData+0x274"  # PlayStats.totalPlaySeconds


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def read_state(g):
    cal = struct.unpack("<10i", g.read(SAVED_AT, 40))
    ticks = struct.unpack("<q", g.read(BACKUP_TIME, 8))[0]
    secs = g.u32(PLAY_SECONDS)
    saved = None
    if cal[5] > 0:
        try:
            saved = datetime.datetime(cal[5], cal[4] + 1, cal[3], cal[2], cal[1], cal[0])
        except ValueError:
            saved = "bad %s" % (cal,)
    return {"saved": saved, "wday": cal[6], "yday": cal[7], "backup_time": EPOCH + datetime.timedelta(seconds=ticks / TICKS),
            "play_seconds": secs}


def one(args, name, date, work, fresh=True):
    """Plays one GP race with the game's clock started at date; returns (state before, after, start, seconds, bad)."""
    if fresh:
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        shutil.copy(args.base, os.path.join(work, "card.bin"))
    a = argparse.Namespace(**vars(args))
    a.work, a.real_speed = work, False
    g = card_life.Game(a)
    if date:
        g.env["MKGP2PC_CLOCK"] = date
    else:
        g.env.pop("MKGP2PC_CLOCK", None)
    start = datetime.datetime.strptime(date, "%Y-%m-%d %H:%M:%S") if date else datetime.datetime.now().replace(microsecond=0)
    t0 = time.time()
    bad = []
    g.start()
    try:
        before = read_state(g)
        card_before = card_life.decode(g.card)
        seen = card_life.play(g, "gp", random.Random(1), "")
        after = read_state(g)
        wrong, _ = card_life.compare(card_before, card_life.decode(g.card), seen, None)
        bad += ["card: " + w for w in wrong]
    finally:
        if g.p is not None:
            g.stop("quit")
    took = time.time() - t0
    return before, after, start, took, bad


def judge(name, before, after, start, took, bad, prev_seconds=None):
    lo, hi = start - datetime.timedelta(seconds=5), start + datetime.timedelta(seconds=took + 5)
    if not isinstance(after["saved"], datetime.datetime):
        bad.append("card saved at %s" % (after["saved"],))
    elif not lo <= after["saved"] <= hi:
        bad.append("card saved at %s, not between %s and %s" % (after["saved"], lo, hi))
    else:
        d = after["saved"]
        if after["wday"] != d.isoweekday() % 7 or after["yday"] != d.timetuple().tm_yday - 1:
            bad.append("weekday %d / day of year %d, not %d / %d" % (after["wday"], after["yday"], d.isoweekday() % 7,
                                                                      d.timetuple().tm_yday - 1))
    # backup time: informational. Only the test menu and the card writer's
    # rewrite path publish it (Backup_PublishShadowCopy), and nothing reads it
    # (Backup_HoursSinceSaveAtLeast has no caller), so after a restart it is
    # the one the backup file held.
    grew = after["play_seconds"] - (prev_seconds if prev_seconds is not None else before["play_seconds"])
    if not 0 <= grew <= took + 5:
        bad.append("operation clock grew by %d s in a play of %.0f s" % (grew, took))
    say("%-14s %s: from %s, card saved at %s, backup time %s, operation clock %d -> %d (+%d) in %.0f s%s" % (
        name, "ok " if not bad else "BAD", start, after["saved"], after["backup_time"].replace(microsecond=0),
        before["play_seconds"] if prev_seconds is None else prev_seconds, after["play_seconds"], grew, took,
        "".join("\n    " + b for b in bad)))
    return not bad


def conversion(args):
    """OSTicksToCalendarTime of both builds against Python's calendar."""
    out = os.path.abspath(os.path.join(args.work, "conversion"))
    os.makedirs(out, exist_ok=True)
    src = os.path.join(ROOT, "port", "tests", "date")
    aur = os.path.join(ROOT, "port", "extern", "aurora")
    deps = os.path.expanduser(args.deps)
    inc = ["-I" + os.path.join(aur, "include"), "-I" + os.path.join(deps, "fmt", "include"),
           "-I" + os.path.join(deps, "sdl", "include"),
           "-I" + os.path.join(ROOT, "build", "pc-gfx", "cmake", "_deps", "sdl-build", "include-revision")]
    progs = {}
    subprocess.run(["gcc", "-m32", "-O1", "-w", "-I" + ROOT, os.path.join(src, "nogfx_calendar.c"), "-o",
                    os.path.join(out, "nogfx")], check=True)
    progs["no-graphics build (Linux)"] = [os.path.join(out, "nogfx")]
    aurora_src = [os.path.join(src, "aurora_calendar.cpp"), os.path.join(aur, "lib", "dolphin", "os", "OSTime.cpp"),
                  os.path.join(aur, "lib", "time.cpp")]
    fmt = os.path.join(deps, "fmt", "src", "format.cc")
    flags = ["-msse2", "-O2", "-std=gnu++20", "-w", "-DAURORA", "-DTARGET_PC=1"] + inc
    subprocess.run(["g++", "-m32"] + flags + aurora_src + [fmt, "-o", os.path.join(out, "aurora")], check=True)
    progs["Aurora (the build with graphics), Linux"] = [os.path.join(out, "aurora")]
    if args.wine:
        subprocess.run(["i686-w64-mingw32-g++", "-static"] + flags + aurora_src + [fmt, "-o", os.path.join(out, "aurora.exe")],
                       check=True)
        progs["Aurora, Windows under Wine"] = ["env", "-i", "PATH=/usr/bin:/bin", "HOME=/tmp",
                                               "WINEPREFIX=" + os.path.join(ROOT, "build", "wine"), "WINEARCH=win32",
                                               "WINEDEBUG=-all", "wine", os.path.join(out, "aurora.exe")]
    pts = []
    for y in range(2000, 2111):
        d = datetime.datetime(y, 1, 1)
        while d.year == y:
            pts.append(int((d - EPOCH).total_seconds()) + 86399)
            d += datetime.timedelta(days=1)
    rnd = random.Random(1)
    top = int((datetime.datetime(9000, 12, 31) - EPOCH).total_seconds())
    pts += [rnd.randrange(0, top) for _ in range(20000)]
    ok = True
    for what, cmd in progs.items():
        res = subprocess.run(cmd, input="\n".join(map(str, pts)), capture_output=True, text=True).stdout.split("\n")
        first = None
        n = 0
        for line in res:
            if not line.strip():
                continue
            n += 1
            s, y, mo, d, h, mi, se, wd, yd = map(int, line.split())
            dt = EPOCH + datetime.timedelta(seconds=s)
            want = (dt.year, dt.month - 1, dt.day, dt.hour, dt.minute, dt.second, dt.isoweekday() % 7, dt.timetuple().tm_yday - 1)
            if want != (y, mo, d, h, mi, se, wd, yd) and (first is None or s < first[0]):
                first = (s, dt, (y, mo + 1, d, h, mi, se))
        say("%s: %d times, %s" % (what, n, "all right" if first is None else
                                  "wrong from about %s on: %s read as %s" % (first[1].year, first[1], first[2])))
        if first is not None and first[1].year < 2200:
            ok = False
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--base", help="a card the game bought (card_life.py --games 1)")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "date_check"))
    ap.add_argument("--control", type=int, default=29480)
    ap.add_argument("--only", help="these cases (%s)" % ",".join(c[0] for c in CASES))
    ap.add_argument("--conversion", action="store_true", help="only the conversion check")
    ap.add_argument("--wine", action="store_true", help="conversion: also Aurora for Windows under Wine")
    ap.add_argument("--deps", default=os.path.join(os.path.dirname(ROOT), "deps"),
                    help="the sources the gfx build uses (fmt, SDL; conversion)")
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    if args.conversion:
        return 0 if conversion(args) else 1
    if not args.iso or not args.base:
        ap.error("--iso and --base are needed")
    picks = args.only.split(",") if args.only else [c[0] for c in CASES]
    bad = 0
    for name, date, second in [c for c in CASES if c[0] in picks]:
        work = os.path.abspath(os.path.join(args.work, name))
        try:
            before, after, start, took, wrong = one(args, name, date, work)
            ok = judge(name, before, after, start, took, wrong)
            if second:
                b2, a2, s2, t2, w2 = one(args, name, second, work, fresh=False)
                ok = judge(name + " then", b2, a2, s2, t2, w2, prev_seconds=after["play_seconds"]) and ok
        except Exception as e:  # noqa: BLE001
            say("%-14s BAD: %s: %s" % (name, type(e).__name__, e))
            ok = False
        bad += not ok
    say("%d case(s) with a fault" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
