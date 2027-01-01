#!/usr/bin/env python3
"""Plays the cards of veteran_card.py where only long players get: the 93
coin mileage milestones, one race across each; the titles a card's state
gives; linked versus races at the 999 wins and losses (decomp
docs/behavior/card_and_unlocks.md).

    python3 -I port/tools/veteran_play.py --iso ISO --base CARD milestones [--only 0,5,92] [--jobs 3]
    python3 -I port/tools/veteran_play.py --iso ISO --base CARD versus [--only 998,999,titles,titles-100]
    python3 -I port/tools/veteran_play.py --iso ISO --base CARD titles [--only coin-1470,...]

--base is a card the game bought (card_life.py --games 1); never a player's
own card. Cards and logs stay in --work, out of the repository.

milestones  for each milestone a card one coin short of it, a GP race on
            autodrive under gdb (the no-graphics build at full speed), then
            the card file. Per milestone: the window the coin screen opened
            (ItemWnd::Setup: kind, threshold), what it shows (the kart's
            character, the wig, the item given), what the card holds after
            (COIN_MILAGE, the items, LAST-GET-ITEM), against the table of
            card_and_unlocks.md. --double also plays one race whose coins
            (set to 90 by the test before the milestones are walked) pass
            three milestones, and one with a card that owns every item.
versus      two linked copies (MKGP2PC_LINK_MODE=network), each with a card:
            wins and losses at 998, then at 999 (with every item), then at
            the counts that give the versus titles; both cards are read
            after the race.
titles      a card that meets one title's condition per run (TITLES: the
            coin mileage ranges, every front cup cleared, a cup's first
            clear, the time attack streak), one race under gdb: the title
            DetermineTitle picks, the new title screen, the card's TITLE.
            The cup clears need the autodrive to win; run one again if it
            did not.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "docs", "wip", "notes", "card"))
import behavior_check as B  # noqa: E402
import veteran_card  # noqa: E402
from card_life import decode  # noqa: E402

SRC = os.path.join(ROOT, "src", "game")
CHARAS = (0, 3, 6, 9, 11, 7, 4, 12, 8, 10, 2, 5, 1)   # g_coinMilestoneCharas (CHARA_* values)


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def table():
    """The 93 milestones as card_and_unlocks.md describes them: (threshold, kind, index within the kind)."""
    out, n = [], {"kart": 0, "tune": 0, "ticket": 0, "item": 0}
    for t in list(range(30, 3671, 40)) + [4000]:
        if t == 4000:
            kind = "view"
        elif t <= 1470 and (t - 30) % 120 == 0:
            kind = "kart"
        elif 1590 <= t <= 3030 and (t - 1590) % 120 == 0:
            kind = "tune"
        elif t <= 2230 and (t - 70) % 240 == 0:
            kind = "ticket"
        else:
            kind = "item"
        out.append((t, kind, n.get(kind, 0)))
        n[kind] = n.get(kind, 0) + 1
    return out


def kinds():
    text = open(os.path.join(ROOT, "include", "game", "CoinMilestone.h")).read()
    names = re.findall(r"MILESTONE_(\w+)\s*(?:=\s*(\d+))?\s*[,/]", text)
    short = {"ITEM": "item", "TICKET": "ticket", "ORIGINAL_KART": "kart", "KART_TUNE": "tune", "VIEW_UNLOCK": "view"}
    out, v = {}, 0
    for name, val in names:
        v = int(val) if val else v
        if name in short:
            out[v] = short[name]
        v += 1
    return out


def probes(earned=None):
    ps = [B.MENU_PROBE,
          {"name": "walk", "loc": "CoinMilage.cpp:%d" % B.line_after("src/game/CoinMilage.cpp", "void CheckCoinMilestones(", "    int index = "),
           "vals": {"from": "playerData->coinMilage", "add": "add"}},
          {"name": "grant", "loc": "CoinMilage.cpp:%d" % B.line_after("src/game/CoinMilage.cpp", "void CheckCoinMilestones(",
                                                                       "                g_coinMilestoneRewards[count++] = id;"),
           "vals": {"mileage": "mileage", "id": "id", "thr": "m->threshold"}},
          {"name": "setup", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
                                                                             "void ItemWnd::Setup(", "        state = STATE_OPEN;"),
           "vals": {"n": "n", "type": "e->type", "index": "e->index"}},
          {"name": "item", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
                                                                            "void ItemWnd::Setup(", "            LoadItem();"),
           "vals": {"id": "itemId"}},
          {"name": "noitem", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
                                                                              "void ItemWnd::Setup(", "                state = STATE_IDLE;"),
           "vals": {"id": "itemId"}},
          {"name": "kart", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
                                                                            "void ItemWnd::ShowKart(", "        const char *name = "),
           "vals": {"index": "entry->index", "type": "entry->type", "chara": "g_coinMilestoneCharas[entry->index]"}},
          {"name": "ticket", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
                                                                              "void ItemWnd::ShowTicket(", "        SetTicketText("),
           "vals": {"index": "entry->index", "wig": "g_coinMilestoneTickets[entry->index]"}},
          {"name": "view", "loc": "ItemWnd::ShowViewUnlock", "cond": "this->sub == 0", "vals": {"index": "entry->index"}},
          {"name": "next", "loc": "NextWnd::Start", "vals": {"n": "n"}},
          {"name": "anygrant", "loc": "PlayerData::GrantItem", "vals": {"id": "id"}},
          {"name": "last", "loc": "card2.cpp:%d" % B.line_after("src/game/card2.cpp", "void PlayerData::GrantItem(",
                                                                "                lastGetItem = i;"),
           "vals": {"slot": "i", "id": "id"}},
          {"name": "saved", "loc": "PlayerData::AddCoinMilage", "vals": {"before": "this->coinMilage", "add": "coins"}}]
    if earned is not None:
        ps.append({"name": "force", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after(
            "src/game/csSceneCoinMilage.cpp", "clCSSceneCoinMilage::clCSSceneCoinMilage()", "    CheckEarnedCoinMilestones("),
            "vals": {"was": "g_earnedCoins"}, "exec": ["set var g_earnedCoins = %d" % earned]})
    return ps


TITLE_PROBES = [
    {"name": "title", "loc": "RankLog.cpp:%d" % B.line_after("src/game/RankLog.cpp", "void DetermineTitle(",
                                                             '    DebugPrintf("Normal TitleID is'),
     "vals": {"id": "g_stagingTitleId", "param": "g_titleParam", "name": "g_nameId", "mode": "g_gameMode",
              "cc": "g_ccClass", "cup": "g_cupId", "round": "g_roundIndex", "was": "g_playerData.title"}},
    {"name": "shown", "loc": "clCSSceneGetTitle::Update", "cond": "this->started == 0", "vals": {}},
]


def card_title(c):
    """(title, param, name) of a decoded card (calc_title_params packed it)."""
    hi, lo = (c["TITLE"] >> 6) & 0xF, c["TITLE-PARAM"] | (c["TITLE-PARAM2"] << 3)
    return (0x42, lo, c["TITLE"] & 0x3F) if hi == 0xF else (hi * 16 + lo, 0, c["TITLE"] & 0x3F)


def one_race(args, name, card, port_offset, earned=None, limit=600, choice=None, presses=None):
    """A GP race with card on autodrive to the title; returns (run, card before, card after).
    choice: {global: value} written on the GP_PLEASE screen (37) through the
    menu probe's mailbox; presses: {scene: [commands]} in place of the item
    button there (TA_PRESSES: time attack)."""
    run = B.Run(args, name, probes(earned) + TITLE_PROBES, env={"MKGP2PC_CARD": "1", "MKGP2PC_FAST": "1"}, port_offset=port_offset)
    shutil.copy(card, os.path.join(run.work, "card.bin"))
    before = decode(card)
    try:
        run.send("wait 600", "coin", "wait 20", "card", "wait 120")
        end, raced, run.route = time.time() + limit, False, []
        while time.time() < end:
            d = run.status()
            key = "%s/%s" % (d.get("flow"), d.get("scene"))
            if not run.route or run.route[-1] != key:
                run.route.append(key)
                if args.verbose:
                    say(name, key)
            if d.get("flow") == "4":
                if not raced and d.get("race_started") == "1":
                    run.send("autodrive on")
                    raced = True
                time.sleep(1)
                continue
            if raced and d.get("flow") == "3" and d.get("scene") == "2":
                break
            if choice and not raced and d.get("scene") == "37" and not getattr(run, "chosen", False):
                run.mailbox(*["set var %s = %s" % kv for kv in choice.items()])
                run.chosen = run.mailbox_done()
            for cmd in (presses or {}).get(d.get("scene"), ["press item 4"]) if not raced else ["press item 4"]:
                run.send(cmd)
            run.send("wait 40")
        else:
            raise RuntimeError("%s: did not get back to the title (route %s)" % (name, " ".join(run.route)))
    finally:
        run.stop()
    return run, before, decode(os.path.join(run.work, "card.bin"))


def judge(i, run, before, after, expect, kind_of):
    """What the coin screen and the card did for milestone i; (ok, text)."""
    thr, kind, idx = expect[i]
    bad, notes = [], []
    setups = run.records("setup", race_only=False)
    shown = [(s["n"], kind_of.get(s["type"]), s["index"]) for s in setups]
    walked = run.records("walk", race_only=False)
    add = walked[0]["add"] if walked else None
    if (thr, kind, idx) not in shown:
        bad.append("no %s window for %d (windows %s)" % (kind, thr, shown))
    for s in shown:
        if s not in expect:
            bad.append("window %s not in the table" % (s,))
    if kind in ("kart", "tune"):
        ks = [k for k in run.records("kart", race_only=False) if k["index"] == idx]
        if not ks:
            bad.append("the kart window did not show")
        elif ks[0]["chara"] != CHARAS[idx]:
            bad.append("kart of character %s, not %s" % (ks[0]["chara"], CHARAS[idx]))
        else:
            notes.append("kart of character %d" % ks[0]["chara"])
    if kind == "ticket":
        ts = [t for t in run.records("ticket", race_only=False) if t["index"] == idx]
        if not ts:
            bad.append("the wig window did not show")
        else:
            notes.append("wig %d" % ts[0]["wig"])
    if kind == "view" and not run.records("view", race_only=False):
        bad.append("the view window did not show")
    grants = [g["id"] for g in run.records("grant", race_only=False)]
    items = [r["id"] for r in run.records("item", race_only=False)]
    none = run.records("noitem", race_only=False)
    n_items = sum(1 for s in shown if s[1] == "item")
    if n_items:
        notes.append("items given %s, shown %s%s" % (grants, items, ", none left for %d" % len(none) if none else ""))
        if [g for g in grants if g > 0] != items:
            bad.append("items shown %s are not the items given %s" % (items, grants))
    if after is None or not after["_valid"]:
        bad.append("the card file is missing or broken")
    else:
        got = [k for k, (a, b) in enumerate(zip(before["GET-ITEM-LIST"], after["GET-ITEM-LIST"])) if b and not a]
        lost = [k for k, (a, b) in enumerate(zip(before["GET-ITEM-LIST"], after["GET-ITEM-LIST"])) if a and not b]
        if lost:
            bad.append("items lost from the card: %s" % lost)
        given = [g for g in grants if g > 0]
        every = [g["id"] for g in run.records("anygrant", race_only=False)]   # the race's prize too
        if every and not got:
            bad.append("items given %s but no new item on the card" % every)
        if not every and got:
            bad.append("new items on the card %s but none given" % got)
        last = run.records("last", race_only=False)
        if last and after["LAST-GET-ITEM"] != last[-1]["slot"]:
            bad.append("LAST-GET-ITEM %d, the last item given %d (slot %d)" % (after["LAST-GET-ITEM"], last[-1]["id"],
                                                                              last[-1]["slot"]))
        if [g for g in given if g not in every]:
            bad.append("milestone items %s not granted" % given)
        if len(every) > len(given):
            notes.append("other prizes %s" % [g for g in every if g not in given])
        if add is not None and after["COIN_MILAGE_TAG"] != min(before["COIN_MILAGE_TAG"] + add, 99999):
            bad.append("COIN_MILAGE %d, not %d + %d" % (after["COIN_MILAGE_TAG"], before["COIN_MILAGE_TAG"], add))
        notes.append("mileage %d -> %d (+%s), card items +%s" % (before["COIN_MILAGE_TAG"], after["COIN_MILAGE_TAG"], add, got))
    nxt = run.records("next", race_only=False)
    if nxt and after is not None:
        m = after["COIN_MILAGE_TAG"]
        first = [t for t, _, _ in expect if t > m]
        to = nxt[0]["n"] + m
        if to not in first:
            bad.append("next window says %d coins, to %d: not a milestone" % (nxt[0]["n"], to))
        elif to != first[0]:
            notes.append("next window skips to %d (no item left for the character before)" % to)
        notes.append("next in %d" % nxt[0]["n"])
    return not bad, "; ".join(bad + notes)


def milestones(args):
    expect = table()
    kind_of = kinds()
    short = {"ITEM": "item", "TICKET": "ticket", "ORIGINAL_KART": "kart", "KART_TUNE": "tune", "VIEW_UNLOCK": "view"}
    src = [(4000 if t == "COINS_VIEW_UNLOCK" else int(t), short[k], int(ix)) for t, k, ix in
           re.findall(r"CoinMilestone\((\w+), MILESTONE_(\w+), (\d+)\)", open(os.path.join(SRC, "CoinMilage.cpp")).read())]
    say("the source's table %s the document's (%d milestones)" % ("matches" if src == expect else "DIFFERS from", len(src)))
    os.makedirs(args.work, exist_ok=True)
    jobs = []
    picks = [int(x) for x in args.only.split(",")] if args.only else range(len(expect))
    for i in picks:
        card = os.path.join(args.work, "m%02d.bin" % i)
        veteran_card.write(args.base, card, None, ["COIN_MILAGE_TAG=%d" % (expect[i][0] - 1), "REMAIN=20"])
        jobs.append(("m%02d" % i, card, i, None))
    if args.double:
        i = [k for k, e in enumerate(expect) if e[0] == 1430][0]     # 1430 item, 1470 kart, 1510 wig
        card = os.path.join(args.work, "double.bin")
        veteran_card.write(args.base, card, None, ["COIN_MILAGE_TAG=1429", "REMAIN=20"])
        jobs.append(("double", card, i, 90))
        card = os.path.join(args.work, "allitems.bin")
        i = [k for k, e in enumerate(expect) if e[0] == 3670][0]
        veteran_card.write(args.base, card, None, ["COIN_MILAGE_TAG=3669", "REMAIN=20"] +
                           ["GET-ITEM-LIST[%d]=1" % k for k in range(105)])
        jobs.append(("allitems", card, i, None))
    results = {}

    def work(job, slot):
        name, card, i, earned = job
        for attempt in range(2):
            try:
                run, before, after = one_race(args, name, card, slot, earned)
                return judge(i, run, before, after, expect, kind_of)
            except Exception as e:  # noqa: BLE001
                err = "%s: %s" % (type(e).__name__, e)
        return False, err

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futs = {}
        for n, job in enumerate(jobs):
            futs[pool.submit(work, job, 10 * (n % args.jobs))] = job
            if n < args.jobs:
                time.sleep(3)
        for fut in concurrent.futures.as_completed(futs):
            job = futs[fut]
            ok, text = fut.result()
            results[job[0]] = ok
            t, kind, idx = expect[job[2]]
            say("%-8s %4d %-6s %2d %s %s" % (job[0], t, kind, idx, "ok " if ok else "BAD", text))
    bad = [k for k, v in results.items() if not v]
    say("%d races, %d with a fault%s" % (len(results), len(bad), ": " + " ".join(sorted(bad)) if bad else ""))
    return 1 if bad else 0


CUPS = ("MR", "DK", "WC", "PC", "KP", "RB", "YI", "DN")
ROUND3_DN_100 = {"g_cupId": 8, "g_roundIndex": 3, "g_ccClass": 1, "g_reverseRoundFlag": 0}
TITLES = [
    # name, card fields, what to choose, time attack, what should be given (staging id as SetTitle gives it)
    # the title is picked at the goal, before the coin screen adds the race's
    # coins: the mileage on the card at the start has to be in the range
    ("coin-1470", ["COIN_MILAGE_TAG=1480"], None, False, 0x3C),
    ("coin-4000", ["COIN_MILAGE_TAG=4010"], None, False, 0x3D),
    ("coin-10000", ["COIN_MILAGE_TAG=10010"], None, False, 0x3E),
    # one race past each range: a title of the race instead (no-item, cup cleared ...)
    ("coin-past", ["COIN_MILAGE_TAG=1571"], None, False, None),
    # seven cups' round 3 cleared at 100cc, the eighth won now: every front cup (TitleCheck_NewClearedRecord_Race)
    # (a card with MISS-GP, a GP race not won once, gets the second set: 6 + 1 + 1)
    ("all-front-100", ["MISS-GP=0"] + ["RESULT-GP-100-%s=%d" % (c, 3 if c == "DN" else 4) for c in CUPS],
     ROUND3_DN_100, False, 2),
    ("all-front-100-miss", ["MISS-GP=1"] + ["RESULT-GP-100-%s=%d" % (c, 3 if c == "DN" else 4) for c in CUPS],
     ROUND3_DN_100, False, 8),
    # a cup's round 3 won for the first time: that cup's title (DN is third in its list: 0xD + 2)
    ("first-cup-100", ["RESULT-GP-100-DN=3"], ROUND3_DN_100, False, 0xF),
    # time attack 100cc in the top three with a streak of 1 on the card: the streak title (0x1B + 2)
    ("ta-streak", ["RANKIN-TAG[0]=1"], None, True, 0x1D),
]


def titles(args):
    os.makedirs(args.work, exist_ok=True)
    picks = args.only.split(",") if args.only else [t[0] for t in TITLES]
    bad = 0

    def work(job, slot):
        name, fields, choice, ta, want = job
        card = os.path.join(args.work, "t-%s.bin" % name)
        veteran_card.write(args.base, card, None, fields + ["REMAIN=20"])
        try:
            run, before, after = one_race(args, "t-" + name, card, slot, choice=choice,
                                          presses=B.TA_PRESSES if ta else None)
        except Exception as e:  # noqa: BLE001
            return False, "%s: %s" % (type(e).__name__, e)
        ts = [t for t in run.records("title", race_only=False) if t["mode"] is not None]
        last = ts[-1] if ts else None
        given = last["id"] - 0x2D if last and last["id"] >= 0x2D else (last["id"] if last else None)
        out = "title picked %s (SetTitle %s, param %s, name %s; GP/TA %s cc %s cup %s round %s)" % (
            last and hex(last["id"]), given if given is None else hex(given), last and last["param"],
            last and last["name"], last and last["mode"], last and last["cc"], last and last["cup"], last and last["round"])
        shown = bool(run.records("shown", race_only=False))
        cb, ca = card_title(before), card_title(after) if after else None
        out += "; new title screen %s; card title %s -> %s" % ("shown" if shown else "not shown", cb, ca)
        ok = given == want if want is not None else given not in (0x3C, 0x3D, 0x3E)
        out += "; route %s" % " ".join(run.route)
        if ok and (ca is None or ca[0] != last["id"]):
            ok = False
            out += "; the card does not hold it"
        if ok and not shown:
            ok = False
        rank = [k for k in ("RESULT-GP-100-DN",) if after and after[k] != before[k]]
        if rank:
            out += "; RESULT-GP-100-DN %d -> %d" % (before["RESULT-GP-100-DN"], after["RESULT-GP-100-DN"])
        return ok, out

    jobs = [t for t in TITLES if t[0] in picks]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futs = {}
        for n, job in enumerate(jobs):
            futs[pool.submit(work, job, 10 * (n % args.jobs))] = job
            if n < args.jobs:
                time.sleep(3)
        for fut in concurrent.futures.as_completed(futs):
            ok, text = fut.result()
            bad += not ok
            say("%-14s want %s: %s %s" % (futs[fut][0], futs[fut][4] is not None and hex(futs[fut][4]), "ok " if ok else "BAD", text))
    return 1 if bad else 0


VS_RUNS = [
    # name, fields of card 0, of card 1
    ("998", ["WINS=998", "LOSE=998"], ["WINS=998", "LOSE=998"]),
    # at the top, and every item owned: the win's item has nowhere to go
    ("999", ["WINS=999", "LOSE=999"] + ["GET-ITEM-LIST[%d]=1" % i for i in range(105)],
     ["WINS=999", "LOSE=999"] + ["GET-ITEM-LIST[%d]=1" % i for i in range(105)]),
    # titles: 99 wins (a win makes 100, TitleCheck_WinsMilestone; a loss makes 100 races,
    # TitleCheck_TotalPlaysMilestone) against 2 wins and no loss (a win: TitleCheck_ThreeWinsNoLoss)
    ("titles", ["WINS=99", "LOSE=0"], ["WINS=2", "LOSE=0"]),
    # 99 wins on both: the winner's 100th win (TitleCheck_WinsMilestone, 17 + 3)
    ("titles-100", ["WINS=99", "LOSE=1"], ["WINS=99", "LOSE=1"]),
]


def versus(args):
    import sync_smoke
    os.makedirs(args.work, exist_ok=True)
    bad = 0
    picks = args.only.split(",") if args.only else [v[0] for v in VS_RUNS]
    for name, f0, f1 in [v for v in VS_RUNS if v[0] in picks]:
        cards = {}
        for k, fields in enumerate((f0, f1)):
            cards[k] = os.path.join(args.work, "vs%s_%d.bin" % (name, k))
            veteran_card.write(args.base, cards[k], None, fields + ["REMAIN=20"])
        args.link_port += 7
        copies = sync_smoke.Copies(args, "vs" + name, 2, True, cards=cards)
        route, raced = [], False
        try:
            copies.all("wait 600")
            copies.all("coin")
            copies.all("wait 60")
            copies.all("card")
            start = time.time()
            while time.time() - start < 900:
                if not copies.alive():
                    raise RuntimeError("a copy ended")
                now = copies.states()
                st = [d for d, _ in now]
                key = "%s/%s" % (st[0].get("flow"), st[0].get("scene"))
                if not route or route[-1] != key:
                    route.append(key)
                if all(d.get("flow") == "4" for d in st):
                    if not raced:
                        raced = True
                        copies.all("wait 200")
                        copies.all("autodrive on")
                    time.sleep(2)
                    continue
                if raced and all(d.get("flow") == "3" and d.get("scene") == "2" for d in st):
                    break
                if copies.met(now):
                    copies.all("press item 4")
                copies.all("wait 40")
            else:
                raise RuntimeError("the race did not end on both (route %s)" % " ".join(route))
        finally:
            copies.close()
        afters = [decode(os.path.join(copies.dirs[k], "card.bin")) for k in range(2)]
        befores = [decode(cards[k]) for k in range(2)]
        line = []
        for k in range(2):
            b, a = befores[k], afters[k]
            if a is None or not a["_valid"]:
                line.append("card %d missing or broken" % k)
                bad += 1
                continue
            got = [i for i, (x, y) in enumerate(zip(b["GET-ITEM-LIST"], a["GET-ITEM-LIST"])) if y and not x]
            line.append("card %d: WINS %d -> %d, LOSE %d -> %d, REMAIN %d -> %d, items +%s, LAST-GET-ITEM %d -> %d, "
                        "title %s -> %s, mileage %d -> %d" % (
                            k, b["WINS"], a["WINS"], b["LOSE"], a["LOSE"], b["REMAIN"], a["REMAIN"], got,
                            b["LAST-GET-ITEM"], a["LAST-GET-ITEM"], card_title(b), card_title(a),
                            b["COIN_MILAGE_TAG"], a["COIN_MILAGE_TAG"]))
            if a["WINS"] > 999 or a["LOSE"] > 999:
                bad += 1
                line.append("over 999")
        ok_cards = [a for a in afters if a and a["_valid"]]
        if len(ok_cards) == 2:
            res = [(a["WINS"] - b["WINS"], a["LOSE"] - b["LOSE"]) for a, b in zip(afters, befores)]
            if name == "999":
                if any((a["WINS"], a["LOSE"]) != (999, 999) for a in afters):
                    bad += 1
                    line.append("moved from 999")
            elif sorted(res) != [(0, 1), (1, 0)]:
                bad += 1
                line.append("not one win and one loss: %s" % res)
        say("versus %s: %s; route %s" % (name, "; ".join(line), " ".join(route)))
        for k in range(2):
            log = open(os.path.join(copies.dirs[k], "log.txt"), errors="replace").read()
            for pat in ("Segmentation", "Assertion", "panic", "abort"):
                if pat in log:
                    bad += 1
                    say("copy %d log has %r" % (k, pat))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("what", choices=("milestones", "versus", "titles"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--base", required=True, help="a card the game wrote (card_life.py --games 1)")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "veteran_play"))
    ap.add_argument("--control", type=int, default=29600)
    ap.add_argument("--link-port", type=int, default=29560)
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--only", help="milestones: these indexes (0 to 92); titles: these names")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--double", action="store_true", help="milestones: also the three-at-once and all-items races")
    args = ap.parse_args()
    args.gfx = False
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    return {"milestones": milestones, "versus": versus, "titles": titles}[args.what](args)


if __name__ == "__main__":
    sys.exit(main())
