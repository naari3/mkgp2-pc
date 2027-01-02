#!/usr/bin/env python3
"""Checks names of mkgp2-decomp that were guessed from the code against what
happens in the running game (docs/port/behavior_check.md, "Guessed names").

    python3 -I port/tools/name_check.py --iso ISO [check ...] [--work DIR]
    python3 -I port/tools/name_check.py --list

The machinery of port/tools/behavior_check.py: the no-graphics build under
gdb, breakpoints that log the game's values, the control port to drive it.
"""
import argparse
import collections
import math
import os
import random
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import behavior_check as B  # noqa: E402
import extra_plays as X  # noqa: E402

GAME_IDS = open(os.path.join(B.ROOT, "include", "game", "GameIds.h"), encoding="utf-8").read()


def enum_names(*enums):
    """value -> name of enums of GameIds.h"""
    out = {}
    for enum in enums:
        body = re.search(r"enum %s \{(.*?)\n\};" % enum, GAME_IDS, re.S).group(1)
        n = -1
        for name, _, v in re.findall(r"^\s+(\w+)( = (-?\w+))?,?", re.sub(r"/\*.*?\*/", "", body, flags=re.S), re.M):
            n = int(v, 0) if v else n + 1
            out.setdefault(n, name)
    return out


SYNC_PROBE = {"name": "sync", "loc": "SetSyncTarget", "callers": 2,
              "vals": {"v": "v", "old": "g_syncTarget", "mode": "g_gameMode", "started": "g_raceStarted", "ended": "g_raceEnded"}}


def sync_lines(run, rep):
    names = enum_names("FlowStep", "RaceSyncStep", "ResultSyncTarget", "AttractSyncTarget", "SystemSyncTarget")
    seen = collections.OrderedDict()
    for r in run.records("sync", race_only=False):
        if r["v"] != r["old"]:
            seen.setdefault((r["v"], r["callers"][0], r["callers"][1], r["started"], r["ended"]), []).append(r["f"])
    for (v, c0, c1, started, ended), fs in seen.items():
        rep.add("%#x %s" % (v, names.get(v, "?")), "measured",
                "set by %s < %s, race started %s ended %s, frames %s" % (c0, c1, started, ended, fs[:4]))


def check_sync(args):
    """SetSyncTarget (the step the linked cabinets wait for each other at): the
    attract loop, the test button, a solo race to its end, and two linked
    copies through their race to the screens behind it."""
    rep = B.Report("GameIds.h")
    run = B.Run(args, "sync", [B.MENU_PROBE, SYNC_PROBE])
    try:
        end = time.time() + args.secs
        while time.time() < end and len({r["v"] for r in run.records("sync", race_only=False)} & {3, 4, 5}) < 3:
            run.send("wait 300")
        try:
            run.send("press test", "wait 300")  # the test menu restarts the game: the connection ends
        except Exception:
            time.sleep(5)
        sync_lines(run, rep)
    finally:
        run.stop()
    return rep


def after_race(runs, rep, secs, coins=False):
    """Autodrive to the goal, then the item button (the default answer) until every copy is back at the
    title. With coins, each copy gets two at the continue screen and the run ends at SYNC_NEXT_RACE."""
    for r in runs:
        r.send("autodrive on plain")
    end, raced, paid = time.time() + secs, set(), set()
    while time.time() < end and len(raced) < len(runs):
        for r in runs:
            d = r.status()
            if coins and r.name not in raced:
                sync = [s["v"] for s in r.records("sync", race_only=False)]
                if 0x32 in sync:
                    raced.add(r.name)
                elif sync and sync[-1] == 0x31 and r.name not in paid:
                    paid.add(r.name)
                    r.send("coin", "coin")
            if d.get("flow") != "4":
                r.send("press item 4")
                if not coins and d.get("flow") == "3" and d.get("scene") == "2":
                    raced.add(r.name)
        time.sleep(0.5)
    for r in runs:
        B.say(r.name)
        sync_lines(r, rep)


def check_syncsolo(args):
    """As sync: a solo race to its end and the screens behind it."""
    rep = B.Report("GameIds.h")
    run = B.Run(args, "syncsolo", [B.MENU_PROBE, SYNC_PROBE])
    try:
        run.to_race()
        run.wait_race_started()
        after_race([run], rep, 900)
    finally:
        run.stop()
    return rep


def check_synclink(args):
    """As sync: two linked copies through the menus, their race and the screens behind it."""
    rep = B.Report("GameIds.h")
    B.link_race(args, "synclink", (60, 60), [B.MENU_PROBE, SYNC_PROBE], lambda runs: after_race(runs, rep, 900))
    return rep


def check_synccoin(args):
    """As synclink, and a coin in each copy at the continue screen."""
    rep = B.Report("GameIds.h")
    B.link_race(args, "synccoin", (60, 60), [B.MENU_PROBE, SYNC_PROBE], lambda runs: after_race(runs, rep, 900, True))
    return rep


def check_synccard(args):
    """As synclink, with the card reader on and no card: declining the continue leads to the card screen."""
    rep = B.Report("GameIds.h")
    B.link_race(args, "synccard", (60, 60), [B.MENU_PROBE, SYNC_PROBE], lambda runs: after_race(runs, rep, 900),
                {"MKGP2PC_CARD": "1", "MKGP2PC_CARD_FILE": os.path.join(args.work, "no_card.bin")})
    return rep


def item_paths(moves):
    """category -> Counter: whether each item the player let out stays at the
    kart (within 60 units along its heading), goes ahead or is left behind"""
    table = open(os.path.join(B.ROOT, "src", "game", "ItemAlias.cpp"), encoding="utf-8", errors="replace").read()
    if "ITEMCAT_" not in table:
        table = open(os.path.join(B.ROOT, "src", "game", "ItemClassTable.cpp"), encoding="utf-8", errors="replace").read()
    rows = re.findall(r"^    \{ \w+, [^,]+, (ITEMCAT_\w+|-1),", table, re.M)
    out, live = collections.defaultdict(collections.Counter), {}

    def finish(key):
        way = [d for d in live.pop(key)[2:]]  # the first samples can predate the placing
        far = next((d for d in way if abs(d) > 60), 0)
        if len(way) >= 3 and 0 <= key[1] < len(rows):
            out[rows[key[1]]]["ahead" if far > 0 else "behind" if far else "stays"] += 1

    for r in moves:
        speed = math.hypot(r["vx"], r["vz"])
        here = {(e["i"], e["kind"]): e for e in r.get("each", [])}
        for key in [k for k in live if k not in here]:
            finish(key)
        for key, e in here.items():
            if e["driver"] == r["me"] and speed >= 3:
                live.setdefault(key, []).append(((e["x"] - r["px"]) * r["vx"] + (e["z"] - r["pz"]) * r["vz"]) / speed)
    for key in list(live):
        finish(key)
    return out


def check_items(args):
    """Every item a kart can hold: to the player, used, and to two computer
    karts. Where it goes (ItemCategory) and what else it creates (the *_HIT
    forms and the explosions)."""
    rep = B.Report("GameIds.h")
    names = enum_names("ItemId")
    spawn = {"name": "spawn", "loc": "ItemObject_SpawnWithAlias", "callers": 2, "vals": {"id": "id", "alias": "aliasKind"}}
    apply_ = {"name": "apply", "loc": "ItemObject::DispatchHit", "vals": {"kind": "this->kind", "kart": "kart", "by": "this->common.driver"}}
    move = {"name": "move", "loc": "ItemObjectManager_Update", "every": 5,
            "vals": {"px": "g_carObjects[0]->movement.ptr_->posXYZ.x", "pz": "g_carObjects[0]->movement.ptr_->posXYZ.z",
                     "vx": "g_carObjects[0]->movement.ptr_->velocity.x", "vz": "g_carObjects[0]->movement.ptr_->velocity.z",
                     "me": "g_carObjects[0]->driver.ptr_"},
            "each": {"list": "g_itemObjectManager.slots", "count": 256, "if": "inUse",
                     "vals": {"kind": "kind", "x": "position.x", "z": "position.z", "state": "state", "released": "released",
                              "driver": "common.driver", "launch": "common.launch"}}}
    run = B.Run(args, "items_%s" % (args.only or "all"), [B.MENU_PROBE, spawn, apply_, move])
    given = []
    try:
        todo, rnd, racing = X.item_ids(args), random.Random(1), False
        while todo:
            d = run.status()
            if d.get("flow") != "4":  # the first race, and the next one after a goal
                racing = False
                run.send(*(["coin", "coin"] if d.get("flow") == "3" and d.get("scene") == "2" else []),
                         "press item 4", "wait 20")
                continue
            if not racing:
                racing = run.wait_race_started()
                run.race_from = run.race_from or int(run.status()["retrace"])
                run.send("autodrive on plain", "clock hold")
                h = X.Hand(run.send)
            sel, car = h.player()
            if not sel or not car or not h.free(sel, car):
                run.send("press item 4", "wait 30")
                continue
            given.append((int(run.status()["retrace"]), todo[0]))
            X.hand_round(h, run.send, rnd, sel, car, todo.pop(0), False)
            run.send("wait 200")
    finally:
        run.stop()
    given.append((1 << 30, None))
    spawns, hits = run.records("spawn"), run.records("apply")
    B.json.dump(given, open(os.path.join(run.work, "given.json"), "w"))
    made = collections.defaultdict(collections.Counter)
    for s in spawns:
        made[s["id"]][s["callers"][0]] += 1
    for k in sorted(made):
        rep.add(names.get(k, hex(k)), "measured", "made by %s; hit karts %d times" %
                (dict(made[k]), sum(r["kind"] == k for r in hits)))
    for cat, n in sorted(item_paths(run.records("move")).items()):
        rep.add(cat, "measured", " ".join("%s %d" % x for x in sorted(n.items())))
    return rep


CREDIT_PROBES = [
    {"name": "confirm", "loc": "CreditMgr_TryConfirmPlay", "callers": 2,
     "vals": {"slot": "slot", "active": "g_creditActiveSlot"}},
    {"name": "active", "loc": "CreditMgr_SetActiveSlot", "callers": 2,
     "vals": {"slot": "slot", "old": "g_creditActiveSlot", "test": "g_playerData.locTestCard"}},
]


def credit_lines(run, rep, names):
    for probe, what in (("active", "made the active slot"), ("confirm", "paid for")):
        seen = collections.OrderedDict()
        for r in run.records(probe, race_only=False):
            if probe == "active" and r["slot"] == r["old"]:
                continue
            seen.setdefault((r["slot"], r["callers"][0], r["callers"][1]), []).append(r["f"])
        for (v, c0, c1), fs in seen.items():
            rep.add("%s: %d %s" % (what, v, names.get(v, "?")), "measured",
                    "by %s < %s, frames %s" % (c0, c1, fs[:4]))


def check_credit(args):
    """CreditSlot (CreditIds.h): what each slot is made active and paid for at.
    A play with one coin to a race cut to 5 s, no, then two coins on the
    continue screen (the next race); then a play with a new card, bought at
    the card screen."""
    text = open(os.path.join(B.ROOT, "include", "game", "CreditIds.h"), encoding="utf-8").read()
    names = {}
    for name, v in re.findall(r"(CREDIT_SLOT_\w+) = (-?\d+)", text):
        names[int(v)] = name
    rep = B.Report("CreditIds.h")
    run = B.Run(args, "credit", [B.MENU_PROBE] + CREDIT_PROBES)
    try:
        run.send("wait 600", "coin", "wait 300")
        end = time.time() + 300
        while time.time() < end and run.status().get("flow") != "4":
            run.send("press item 4", "wait 40")
        run.wait_race_started()
        run.send("w32 g_raceTimeRemaining 0x%08x" % struct.unpack("<I", struct.pack("<f", 5.0))[0])
        run.send("autodrive on plain")
        end, paid = time.time() + 600, False
        while time.time() < end:
            d = run.status()
            if d.get("flow") == "13" and not paid and run.send("u32 g_creditActiveSlot")[1][0].split()[-1] not in ("0", "00000000"):
                run.send("autodrive off", "accel 0", "wait 45", "steer 1", "wait 15", "steer 0", "wait 30",
                         "coin", "coin", "wait 400", "press item 4", "autodrive on plain")
                paid = True
            if paid and d.get("flow") == "4":
                break
            time.sleep(0.5)
        credit_lines(run, rep, names)
    finally:
        run.stop()
    card = os.path.join(os.path.abspath(args.work), "credit_card", "card.bin")
    run = B.Run(args, "credit_card", [B.MENU_PROBE] + CREDIT_PROBES,
                env={"MKGP2PC_CARD": "1", "MKGP2PC_CARD_FILE": card})
    try:
        run.send("wait 600", "coin", "coin", "card", "wait 300")
        end = time.time() + 400
        while time.time() < end and run.status().get("flow") != "4":
            run.send("press item 4", "wait 40")
        credit_lines(run, rep, names)
    finally:
        run.stop()
    for v in (0, 1):
        # a card of the first game, of card version v: taken over by a rewrite
        # or a renewal (extra_plays.py cardfaults gp1_v0 / gp1_v1)
        name = "credit_gp1v%d" % v
        card = os.path.join(os.path.abspath(args.work), name + ".bin")
        X.blank_card(card, v)
        run = B.Run(args, name, [B.MENU_PROBE] + CREDIT_PROBES,
                    env={"MKGP2PC_CARD": "1", "MKGP2PC_CARD_FILE": card})
        try:
            run.send("wait 600", "coin", "coin", "wait 60", "card", "wait 300")
            end = time.time() + 400
            while time.time() < end and run.status().get("flow") != "4":
                run.send("press item 4", "wait 40")
            credit_lines(run, rep, names)
        finally:
            run.stop()
    return rep


def check_voice(args):
    """VoicePriority (VoiceIds.h): the priority of every announcer line pushed
    in a race driven with items and hops, and who pushed it."""
    text = open(os.path.join(B.ROOT, "include", "game", "VoiceIds.h"), encoding="utf-8").read()
    names = {int(v): n for n, v in re.findall(r"(VOICE_PRIORITY_\w+) = (-?\d+)", text)}
    rep = B.Report("VoiceIds.h")
    run = B.Run(args, "voice", [B.MENU_PROBE, {"name": "push", "loc": "VoiceQueue_Push", "callers": 2,
                                                "vals": {"id": "id", "pri": "priority"}}])
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on")
        end = time.time() + args.secs
        while time.time() < end and run.status().get("race_ended") != "1":
            time.sleep(1)
        seen = collections.OrderedDict()
        for r in run.records("push", race_only=False):
            seen.setdefault((r["pri"], r["callers"][0]), []).append(r["id"])
        for (pri, c0), ids in sorted(seen.items()):
            rep.add("%d %s" % (pri, names.get(pri, "?")), "measured",
                    "%d push(es) by %s, clips %s" % (len(ids), c0, sorted(set(ids))[:8]))
    finally:
        run.stop()
    return rep


CHECKS = {"sync": check_sync, "syncsolo": check_syncsolo, "synclink": check_synclink, "synccoin": check_synccoin,
          "synccard": check_synccard, "items": check_items, "credit": check_credit, "voice": check_voice}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(B.ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(B.ROOT, "build", "name_check"))
    ap.add_argument("--control", type=int, default=37920)
    ap.add_argument("--only", help="items: 0x01-0x30")
    ap.add_argument("--secs", type=int, default=240, help="sync: the longest wait in the attract loop")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    if args.list:
        for k, f in CHECKS.items():
            print("%-8s %s" % (k, " ".join(f.__doc__.split())))
        return 0
    for c in args.checks or list(CHECKS):
        B.say(c)
        CHECKS[c](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
