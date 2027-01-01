#!/usr/bin/env python3
"""The cabinet's own records (the time attack tables in the backup memory:
for each class, cup, round length and direction the 50 best times and the
first ten's name, character and title; Backup.cpp TaRecord_InsertResult)
when the table is empty, half full, full, holds the same time, and when the
new time goes first or last; with a card and without. The computer's clock
and the player's files are not touched.

    python3 -I port/tools/record_check.py --iso ISO --base CARD [--only NAME,...]

--base is a card the game bought (card_life.py --games 1); never a
player's own card. Each case plays one time attack (100cc, the first
course offered, autodrive) in the build without graphics under gdb. At the
goal, just before the time goes into the table, gdb fills the course's table
as the case wants around the race's own time T, and marks the ten name
records (titleName 200 + place, a value no title uses) so that their moves
can be followed. Then it checks:

  - the place the game gives (g_taLastInsertedRank) and the table after it:
    still sorted, T at that place, the times below moved down one, the last
    one dropped, the name records moved the same way for places under 10;
  - the ranking screen after the race (clCSPartsTARanking), which comes
    only for a place in the ten: ten rows with the table's times, the new
    row's character and the name records in their new order;
  - after the game is closed and started again on the same backup file, the
    table the game reads back is the one it had.

Cases: empty (599.999 everywhere: 1st), half (25 times below T: 26th, no
name), ninth (9 below: 10th, the last name place), full (50 below: not in
the table), tie (T three times: after them, 4th), first (50 above: 1st,
the 50th drops), last (49 below, one above: 50th).
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import behavior_check as B  # noqa: E402
from mkgp2ctl import Control  # noqa: E402

KEY = "[g_ccClass - 1][g_cupId][g_longRoundFlag][g_reverseRoundFlag]"
TIMES = "g_backupData.times" + KEY
NAMES = "g_backupData.names" + KEY
DEFAULT = 599.999


def preset(case):
    """gdb commands (in TaRecord_InsertResult's frame, `time` = T) and the
    expected place."""
    cmds = []
    if case == "empty":
        vals, place = ["%r" % DEFAULT] * 50, 0
    elif case == "half":
        vals, place = ["time - %d" % (25 - i) for i in range(25)] + ["%r" % DEFAULT] * 25, 25
    elif case == "ninth":
        vals, place = ["time - %d" % (9 - i) for i in range(9)] + ["%r" % DEFAULT] * 41, 9
    elif case == "full":
        vals, place = ["time - %d" % (50 - i) for i in range(50)], -1
    elif case == "tie":
        vals, place = ["time"] * 3 + ["%r" % DEFAULT] * 47, 3
    elif case == "first":
        vals, place = ["time + %d" % (i + 1) for i in range(50)], 0
    elif case == "last":
        vals, place = ["time - %d" % (49 - i) for i in range(49)] + ["time + 1"], 49
    else:
        raise ValueError(case)
    cmds += ["set var %s[%d] = %s" % (TIMES, i, v) for i, v in enumerate(vals)]
    cmds += ["set var %s[%d].extra[2] = %d" % (NAMES, i, 200 + i) for i in range(10)]
    return cmds, place


CASES = ["empty", "half", "ninth", "full", "tie", "first", "last"]


def probes(case):
    cmds, _ = preset(case)
    rank_line = B.line_after("src/game/Backup.cpp", "int TaRecord_InsertResult(", "    return g_taLastInsertedRank;")
    return [B.MENU_PROBE,
            {"name": "insert", "loc": "TaRecord_InsertResult", "cond": "$_isvoid($mk_preset)",
             "vals": {"time": "time", "cls": "g_ccClass - 1", "cup": "g_cupId", "long": "g_longRoundFlag",
                      "rev": "g_reverseRoundFlag", "chara": "kart"},
             "exec": cmds + ["set $mk_preset = 1"]},
            {"name": "every", "loc": "TaRecord_InsertResult",
             "vals": {"time": "time", "cls": "g_ccClass - 1", "cup": "g_cupId", "long": "g_longRoundFlag",
                      "rev": "g_reverseRoundFlag", "chara": "kart"}},
            {"name": "placed", "loc": "Backup.cpp:%d" % rank_line, "vals": {"rank": "g_taLastInsertedRank"}},
            {"name": "row", "loc": "clCSPartsTARanking.cpp:%d" % B.line_after(
                "src/game/clCSPartsTARanking.cpp", "    int rank = TaRecord_GetLastInsertedRank();",
                "        vec.push_back(new PanelIcon(960.0f + xs[0]"),
             "vals": {"row": "row", "time": "time", "chara": "entry->chara", "mark": "entry->titleName", "rank": "rank"}}]


def table_offsets(cls, cup, lng, rev):
    k = ((cls * 9 + cup) * 2 + lng) * 2 + rev
    return 0x31E0 + k * 50 * 4, 0x4E0 + k * 10 * 16


def read_table(c, key):
    """(times, names) of the course from the running game's memory."""
    t_off, n_off = table_offsets(*key)

    def read(where, n):
        out = bytearray()
        for line in c.send("read g_backupData+%#x %d" % (where, n))[1]:
            for word in line.split(":", 1)[1].split():
                out += bytes.fromhex(word)
        return bytes(out[:n])
    times = list(struct.unpack("<50f", read(t_off, 200)))
    raw = read(n_off, 160)
    names = [struct.unpack("<6HbBBB", raw[i * 16:i * 16 + 16]) for i in range(10)]
    return times, names


def expected(case, T, player_name, chara, title3):
    """The table after the insert, as the game should leave it (times rounded to float)."""
    f = lambda x: struct.unpack("<f", struct.pack("<f", x))[0]  # noqa: E731
    cmds, place = preset(case)
    vals = [c.split(" = ", 1)[1] for c in cmds if c.startswith("set var " + TIMES)]
    before = [f(eval(v, {"time": T})) for v in vals]
    after = list(before)
    if place >= 0:
        after = before[:place] + [f(T)] + before[place:49]
    marks = [200 + i for i in range(10)]
    if 0 <= place < 10:
        marks = marks[:place] + ["new"] + marks[place:9]
    return before, after, marks, place


def run_case(args, case, card, slot):
    env = {"MKGP2PC_FAST": "1"}
    if card:
        env["MKGP2PC_CARD"] = "1"
    name = "%s-%s" % (case, "card" if card else "nocard")
    run = B.Run(args, name, probes(case), env=env, port_offset=slot)
    if card:
        shutil.copy(card, os.path.join(run.work, "card.bin"))
    bad, notes = [], []
    try:
        run.send("wait 600", "coin", "wait 20")
        if card:
            run.send("card", "wait 120")
        end, raced = time.time() + 900, False
        while time.time() < end:
            d = run.status()
            if d.get("flow") == "4":
                if not raced and d.get("race_started") == "1":
                    run.send("autodrive on plain")
                    raced = True
                time.sleep(1)
                continue
            if raced and d.get("flow") == "3" and d.get("scene") == "2":
                break
            for cmd in B.TA_PRESSES.get(d.get("scene"), ["press item 4"]) if not raced else ["press item 4"]:
                run.send(cmd)
            run.send("wait 40")
        else:
            raise RuntimeError("did not get back to the title")
        ins = run.records("insert", race_only=False)
        if not ins:
            raise RuntimeError("no time went into a table")
        ins = ins[0]
        key = (ins["cls"], ins["cup"], ins["long"], ins["rev"])
        live = read_table(run.c, key)
    finally:
        run.stop()
    T = ins["time"]
    placed = run.records("placed", race_only=False)
    got = placed[0]["rank"] if placed else None
    before, want, marks, place = expected(case, T, None, ins["chara"], None)
    f = lambda x: struct.unpack("<f", struct.pack("<f", x))[0]  # noqa: E731
    want_first, marks_first = list(want), list(marks)
    later = [e for e in run.records("every", race_only=False)[1:]
             if (e["cls"], e["cup"], e["long"], e["rev"]) == key]
    for e in later:   # a second time attack on the same course in the play (the game's own)
        p = next((i for i, t in enumerate(want) if f(e["time"]) < t), -1)
        if p >= 0:
            want = want[:p] + [f(e["time"])] + want[p:49]
            if p < 10:
                marks = marks[:p] + ["new"] + marks[p:9]
        notes.append("then %.3f at %d" % (e["time"], p))
    times, names = live
    if got != place:
        bad.append("place %s, not %s" % (got, place))
    if any(abs(a - b) > 1e-4 for a, b in zip(times, want)):
        k = next(i for i, (a, b) in enumerate(zip(times, want)) if abs(a - b) > 1e-4)
        bad.append("table differs from place %d: %.3f, not %.3f" % (k, times[k], want[k]))
    if times != sorted(times):
        bad.append("table not in order")
    got_marks = [("new" if n[9] < 200 else n[9]) for n in names]
    if got_marks != marks:
        bad.append("name records %s, not %s" % (got_marks, marks))
    if 0 <= place < 10 and not later and names[place][6] != ins["chara"]:
        bad.append("new name record's character %d, not %d" % (names[place][6], ins["chara"]))
    rows = run.records("row", race_only=False)
    if not 0 <= got < 10:
        # the ten-best screen comes only for a place in the ten (clCSSceneAccoladeTA); the
        # result shows "n / 50" instead. A later pass of the play may show its own.
        if rows and not later:
            bad.append("a ranking screen for place %s" % got)
    elif len(rows) < 10:
        bad.append("ranking screen: %d rows" % len(rows))
    else:
        rows = rows[:10]   # the screen after this case's race (a later pass shows its own)
        shown = [round(r["time"], 3) for r in rows]
        if shown != [round(t, 3) for t in want_first[:10]]:
            bad.append("ranking screen times %s, table %s" % (shown, [round(t, 3) for t in want_first[:10]]))
        if rows[0]["rank"] != got:
            bad.append("ranking screen marks place %s" % rows[0]["rank"])
        if [("new" if r["mark"] < 200 else r["mark"]) for r in rows] != marks_first:
            bad.append("ranking screen names %s" % [r["mark"] for r in rows])
        if 0 <= got < 10 and rows[got]["chara"] != ins["chara"]:
            bad.append("ranking screen character %d on the new row, not %d" % (rows[got]["chara"], ins["chara"]))
    # the same backup file in a new run
    again = reopen(args, run.work, key, slot)
    if again != live:
        bad.append("after a restart the table reads %s" % ("differently" if again else "nothing"))
    notes.append("T %.3f, place %s, restart %s" % (T, got, "same" if again == live else "DIFFERS"))
    return name, not bad, "; ".join(bad + notes)


def reopen(args, work, key, slot):
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(args.control + slot + 5),
               SDL_AUDIODRIVER="dummy", MKGP2PC_LINK="0", MKGP2PC_CARD="0", MKGP2PC_FAST="1")
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=open(os.path.join(work, "reopen.txt"), "w"),
                         stderr=subprocess.STDOUT, start_new_session=True)
    try:
        for _ in range(240):
            try:
                c = Control(port=args.control + slot + 5, timeout=300.0)
                break
            except Exception:
                time.sleep(0.5)
        else:
            return None
        c.send("wait 600")
        return read_table(c, key)
    finally:
        try:
            os.killpg(p.pid, 9)
        except Exception:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--base", help="a card the game bought; without it only the runs without a card")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "record_check"))
    ap.add_argument("--control", type=int, default=29540)
    ap.add_argument("--only", help="these cases (%s)" % ",".join(CASES))
    ap.add_argument("--no-card", action="store_true", help="only without a card")
    args = ap.parse_args()
    args.gfx = False
    if not args.iso:
        ap.error("--iso is needed")
    bad = 0
    picks = args.only.split(",") if args.only else CASES
    cards = [None] if args.no_card or not args.base else [args.base, None]
    n = 0
    for card in cards:
        for case in picks:
            try:
                name, ok, text = run_case(args, case, card and os.path.abspath(card), 0)
            except Exception as e:  # noqa: BLE001
                name, ok, text = "%s-%s" % (case, "card" if card else "nocard"), False, "%s: %s" % (type(e).__name__, e)
            n += 1
            bad += not ok
            B.say("%-14s %s %s" % (name, "ok " if ok else "BAD", text))
    B.say("%d runs, %d with a fault" % (n, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
