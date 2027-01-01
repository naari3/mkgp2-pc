#!/usr/bin/env python3
"""Two linked copies with different test menu settings: which cabinet's
setting is used, whether the link stays in step, and whether both link again
in the next versus game.

Builds on settings_check.py (the no-graphics build under gdb, driven through
the control port). Each check starts two copies in network versus on demand
(`MKGP2PC_LINK_MODE=network`), changes settings on one of them, plays and
reads what each copy did. Results: docs/port/link_settings_check.md.

    python3 -I port/tools/link_settings_check.py --iso ISO [check ...]
"""
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import behavior_check as B  # noqa: E402
import settings_check as S  # noqa: E402

say = B.say
FLOW_RACE = "4"
FLOW_RESULT = "13"

# CoinState Coin (src/triforce/amcoin.c, include/triforce/amcoin_private.h)
COIN_FREEPLAY = 0x07
COIN_SLOT0 = 0x20


def coin_state(g):
    raw = g.read(g.sym("Coin"), 0x40)
    cfg = raw[:0x20]
    credit, coin, per = struct.unpack("<III", raw[0x20:0x2C])
    return {"freePlay": cfg[7], "coinSetting": cfg[6], "coinMul": list(cfg[8:10]), "coinsPerCredit": cfg[11],
            "startCost": list(cfg[12:20]), "credit": credit, "coin": coin, "perCredit": per}


def set_coins_per_credit(g, n):
    """What the system menu's COIN SETTING does (the game's own test menu has
    no line for it; the PC version has no setting either): n coins a credit
    (CoinTable[n] for n 2..5)."""
    base = g.sym("Coin")
    g.w8(base + 6, n)          # cfg.coinSetting
    g.w8(base + 0x0B, n)       # cfg.coinsPerCredit
    for i in range(4):
        g.send("w32 %s %d" % (hex(base + COIN_SLOT0 + 0x10 * i + 8), n))   # slot[i].perCredit


def set_free_play(g, on=1):
    g.w8(g.sym("Coin") + COIN_FREEPLAY, on)


def read_mode(g):
    return g.u32(g.sym("g_gameMode")) & 0xFF


def wait_joined(games, limit):
    """The arcade program's link: True once every copy has counted every
    copy joined (PcbSync_CountJoinedPcbs) for three seconds."""
    n = len(games)
    joined, steady, end = [], 0, time.time() + limit
    while time.time() < end:
        joined = [S.call_i(g, "PcbSync_CountJoinedPcbs__Fv") for g in games]
        steady = steady + 1 if joined == [n] * n else 0
        if steady >= 6:
            break
        time.sleep(0.5)
    games[0].joined_before = joined
    return steady >= 6


def play_linked(games, plan, limit=600, stuck=0):
    """One game on each copy, started together: coins in the attract loop
    (the entry screen), then races until both are back in the attract loop.
    plan[k]: {"start": coins put in for the game, "cont": coins put in at
    each result screen (None: no continue; 0: continue without a coin, free
    play), "conts": continues at most}. Returns per copy the races seen
    ((mode, host, cabinet) at the start of each race), the frames with the
    link error screen and whether it came back. stuck: give up once the
    other copies are back and a copy has been in the result for that many
    seconds (its "stuck" is then True)."""
    n = len(games)
    st = [{"races": [], "prev": None, "in_game": False, "conts": 0, "errors": 0, "paying": False,
           "flows": [], "done": False, "stuck": False, "result_at": 0} for _ in games]
    for g in games:
        g.send("wait 120")
    if n > 1 and getattr(games[0], "arcade", False):
        # the arcade program's link is always on: coins only once the
        # cabinets hear each other (else each one plays alone)
        wait_joined(games, 120)
    for g, p in zip(games, plan):
        if p.get("card"):
            g.send("card", "wait 30")
    for g, p in zip(games, plan):
        for _ in range(p.get("start", 1)):
            g.send("coin")
        g.cabinets = set()
    end = time.time() + limit
    while time.time() < end:
        ds = [g.status() for g in games]
        for k, (g, d, s, p) in enumerate(zip(games, ds, st, plan)):
            flow, scene = d.get("flow"), d.get("scene")
            g.cabinets.add(int(d.get("cabinet", 0)))
            key = (flow, scene)
            if key != s["prev"]:
                s["flows"].append(key)
            attract = flow == "3" and scene == "2"
            if d.get("link_error") == "1":
                s["errors"] += 1
            if flow == FLOW_RACE and (s["prev"] is None or s["prev"][0] != FLOW_RACE):
                s["in_game"] = True
                s["races"].append((read_mode(g), int(d.get("host", 0)), int(d.get("cabinet", 0))))
                g.send("autodrive on")
            if flow == FLOW_RESULT and (s["prev"] is None or s["prev"][0] != FLOW_RESULT):
                s["result_at"] = time.time()
                s["paying"] = p.get("cont") is not None and s["conts"] < p.get("conts", 1)
                if s["paying"]:
                    s["conts"] += 1
                    for _ in range(p["cont"]):
                        g.send("coin")
            s["prev"] = key
            if attract and s["in_game"]:
                s["done"] = True
            if s["done"] or flow == FLOW_RACE:
                continue
            if flow == FLOW_RESULT and not s["paying"]:
                continue          # the result and the continue run out by themselves
            g.send("press item 4")
        if all(s["done"] for s in st):
            break
        if stuck and any(s["done"] for s in st) and all(
                s["done"] or (s["prev"][0] == FLOW_RESULT and time.time() - s["result_at"] > stuck) for s in st):
            for s in st:
                s["stuck"] = not s["done"]
            break
        time.sleep(0.7)
    return st


def linked(races):
    """Whether a race of two copies was one linked versus race: both in
    versus mode, one host."""
    return len(races) == 2 and all(m == 2 for m, h, c in races) and sorted(h for m, h, c in races) == [0, 1]


def check_probe(args):
    """(development) the coin settings of a new copy"""
    rep = S.Report("link")
    g = S.Game(args, "probe", S.new_backup(args, "probe"))
    try:
        S.boot(g, 300)
        rep.add("coin state", "measured", str(coin_state(g)))
    finally:
        g.quit()
    return rep


def pair(args, name, env=None, probes=(), card=False):
    bks = [S.new_backup(args, "%s%d" % (name, k)) for k in (1, 2)]
    games = S.linked_pair(args, name, bks, env=env, probes=probes)
    for g in games:
        S.boot(g, 300)
    return games


def summary(st):
    return "; ".join("copy %d races %s, link error frames %d, back %s" % (k + 1, s["races"], s["errors"], s["done"])
                     for k, s in enumerate(st))


def check_bonus_relink(args):
    """VS BONUS on cabinet 1: the winner plays on alone, the other goes back
    to the attract loop; then a second versus game: do both link again?"""
    rep = S.Report("link")
    games = pair(args, "bonus_relink")
    try:
        for g in games:
            g.set_field("vsBonus", 1)
        first = play_linked(games, [{}, {}], limit=700)
        second = play_linked(games, [{}, {}], limit=500)
    finally:
        for g in games:
            g.quit()
    r1 = [s["races"] for s in first]
    one = [r[0] for r in r1 if r]
    extra = [r[1:] for r in r1]
    two = [s["races"][0] for s in second if s["races"]]
    extra2 = [s["races"][1:] for s in second]
    rep.agree("game 1: one linked versus race; the winner plays on alone (a race not in versus), the other goes back",
              linked(one) and sorted(len(e) for e in extra) == [0, 1] and all(m != 2 for e in extra for m, h, c in e)
              and all(s["done"] and s["errors"] == 0 for s in first), summary(first))
    rep.agree("game 2 right after it: both link again for a versus race (its winner plays on too), both back",
              linked(two) and sorted(len(e) for e in extra2) == [0, 1]
              and all(s["done"] and s["errors"] == 0 for s in second), summary(second))
    return rep


def check_continue(args):
    """VS BONUS off, a continue paid at the versus result. Copy 1 has free
    play, copy 2 two coins a credit (the system menu's COIN SETTING, set
    in memory). Both continue: the next race is versus again, linked. Then
    only copy 2 continues: it plays on alone."""
    rep = S.Report("link")
    games = pair(args, "continue")
    try:
        set_free_play(games[0], 1)
        set_coins_per_credit(games[1], 2)
        coins = [coin_state(g) for g in games]
        both = play_linked(games, [{"start": 1, "cont": 0}, {"start": 2, "cont": 2}], limit=800)
        one = play_linked(games, [{"start": 1}, {"start": 2, "cont": 2}], limit=700)
        again = play_linked(games, [{"start": 1}, {"start": 2}], limit=500)
    finally:
        for g in games:
            g.quit()
    rep.add("coin settings", "measured", "copy 1 %s; copy 2 %s" % (coins[0], coins[1]))
    rb = [s["races"] for s in both]
    rep.agree("both continue (free play / two coins): two linked versus races, both back",
              all(len(r) == 2 for r in rb) and linked([r[0] for r in rb]) and linked([r[1] for r in rb])
              and all(s["done"] and s["errors"] == 0 for s in both), summary(both))
    ro = [s["races"] for s in one]
    rep.agree("only copy 2 continues: copy 2 plays on alone, copy 1 goes back",
              len(ro[0]) == 1 and len(ro[1]) == 2 and linked([ro[0][0], ro[1][0]]) and ro[1][1][0] != 2
              and all(s["done"] and s["errors"] == 0 for s in one), summary(one))
    ra = [s["races"][0] for s in again if s["races"]]
    rep.agree("the next versus game links again", linked(ra) and all(s["done"] and s["errors"] == 0 for s in again),
              summary(again))
    return rep


# What the menus and the result decided (the names of the values are the
# game's; B.line_of finds the lines in the patched units too).
PROBES = [
    {"name": "title", "loc": "clFlowTitle.cpp:%d" % B.line_of("src/game/clFlowTitle.cpp",
        "        if (player->IsHeld(INPUT_CANCEL) || PcbSync_CountJoinedPcbsAdvancedKarts() == 1) {"),
     "vals": {"w0": "g_pcbLinkSlots[0].hdr.word", "w1": "g_pcbLinkSlots[1].hdr.word", "my": "g_myPcbId"}},
    {"name": "milage_skip", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
        "clCSSceneCoinMilage::clCSSceneCoinMilage()", "        state = STATE_DONE;"), "vals": {"mode": "g_gameMode"}},
    {"name": "milage_on", "loc": "csSceneCoinMilage.cpp:%d" % B.line_after("src/game/csSceneCoinMilage.cpp",
        "clCSSceneCoinMilage::clCSSceneCoinMilage()", "    if (g_cupId >= CUP_MR_CHALLENGE) {"), "vals": {"mode": "g_gameMode"}},
    {"name": "result", "loc": "clResultType02.cpp:%d" % B.line_of("src/game/clResultType02.cpp",
        "        switch (state) {"), "vals": {"state": "state"}},
]


def buy_cards(games):
    """Each copy alone buys a card (BUY A CARD FREE) unless it has one."""
    for g in games:
        g.set_field("freeBuy", 1)
    for g in games:
        if not os.path.exists(g.card_file):
            play_linked([g], [{"start": 1}], limit=500)
    return [os.path.exists(g.card_file) for g in games]


def card_pair(args, name, cards, arcade=False):
    """Two linked copies; cards[k] True: a reader with a card file of its
    own (none at the start: the card screen offers a new card). arcade:
    the arcade program's link with PCB IDs 1 and 2 (the cabinet numbers
    stay put), else network versus on demand."""
    games = []
    for k in range(2):
        e = {"MKGP2PC_LINK_MODE": "network", "MKGP2PC_LINK_PORT": str(args.control + 310), "MKGP2PC_LINK_PACE": "0"}
        if arcade:
            e.update(MKGP2PC_LINK_MODE="arcade", MKGP2PC_PCB_ID=str(k + 1))
        work = os.path.join(os.path.abspath(args.work), "%s%d_card" % (name, k + 1))
        os.makedirs(work, exist_ok=True)
        path = os.path.join(work, "card.bin")
        if os.path.exists(path) and not args.keep_cards:
            os.remove(path)
        e.update({"MKGP2PC_CARD": "1", "MKGP2PC_CARD_FILE": path} if cards[k] else {"MKGP2PC_CARD": "0"})
        g = S.Game(args, "%s%d" % (name, k + 1), S.new_backup(args, "%s%d" % (name, k + 1)), list(PROBES), env=e,
                   port_offset=k)
        g.card_file = path
        g.arcade = arcade
        games.append(g)
        time.sleep(3)
    for g in games:
        S.boot(g, 300)
    return games


def reader_off(g):
    """CARD R/W OFF as the test menu's EXIT leaves it."""
    g.set_field("cardRw", 0)
    g.send("call CardRwOff_Set__Fi v 1")
    g.w8(g.sym("g_scheduleGateReload"), 1)


def flows_seen(s):
    return sorted({int(sc) for f, sc in s["flows"] if f == "3"})


def check_cards(args):
    """Card play on one copy only. First each copy buys a card in a game
    alone (BUY A CARD FREE; versus never offers one, clFlowCard). Game 1:
    copy 1 (cabinet 1) with its card, copy 2 with CARD R/W OFF. Game 2: both
    with their cards. Game 3: copy 1 with its card, copy 2 with the reader
    on and no card. Each a linked race, both back, the cards written."""
    rep = S.Report("link")
    games = card_pair(args, "cards", [True, True])
    res = []
    try:
        for g in games:
            g.set_field("freeBuy", 1)
        for g in games:
            play_linked([g], [{"start": 1}], limit=500)
        made = [os.path.exists(g.card_file) for g in games]
        sums = lambda: [open(g.card_file, "rb").read() if os.path.exists(g.card_file) else None for g in games]
        before = sums()
        reader_off(games[1])
        res.append(("copy 1 with its card, copy 2 CARD R/W OFF", play_linked(games, [{"card": True}, {}], limit=600)))
        mid = sums()
        games[1].set_field("cardRw", 1)
        games[1].send("call CardRwOff_Set__Fi v 0")
        games[1].w8(games[1].sym("g_scheduleGateReload"), 1)
        res.append(("both with their cards", play_linked(games, [{"card": True}, {"card": True}], limit=600)))
        after = sums()
        res.append(("copy 1 with its card, copy 2 reader on, no card", play_linked(games, [{"card": True}, {}], limit=600)))
        last = sums()
    finally:
        for g in games:
            g.quit()
    rep.agree("each copy alone buys a card (free)", made == [True, True], "card files %s" % made)
    for (name, st), changed in zip(res, ([before[0] != mid[0], before[1] != mid[1]],
                                         [mid[0] != after[0], mid[1] != after[1]],
                                         [after[0] != last[0], after[1] != last[1]])):
        rep.agree("%s: one linked race, both back" % name,
                  linked([s["races"][0] for s in st if s["races"]]) and all(s["done"] and s["errors"] == 0 for s in st),
                  "%s; card written by copy %s; menu scenes copy 1 %s, copy 2 %s" % (
                      summary(st), changed, flows_seen(st[0]), flows_seen(st[1])))
    return rep


REGION = {"JPN": 0, "ENGA": 1, "ENG": 2}


def check_regions(args):
    """Card play with the regions and GAME MODE / CARD R/W of the two
    cabinets different. IsCardPlayAvailable: JPN always, ENG never, ENG(A)
    with its own GAME MODE and CARD R/W on and, on cabinets 2-4, cabinet
    1's GAME MODE (its broadcast `cardRw` bit is `cardRwAvailable`). Each
    copy first buys a card alone in JPN; then the regions are written into
    the records in memory (no menu line sets them) and each case is a fresh
    pair of copies with the arcade program's link (PCB IDs 1 and 2), the
    copy named "with a card" putting its card in. Card play shows as the
    coin mileage after the race (clCSSceneCoinMilage skips itself without
    it). A cabinet 2 with the coin mileage and a cabinet 1 without waits
    there for good (SYNC_COIN_MILAGE comes in cabinet 1's snapshot, and
    IsSyncReached has no time limit): the original program's code."""
    rep = S.Report("link")
    # name, (region, settings, card) of cabinet 1 and of cabinet 2, card play expected (cabinet 1, 2)
    cases = [
        ("ENG(A) cabinet 1 GAME MODE OFF, ENG(A) cabinet 2 with a card", ("ENGA", {"cardRwAvailable": 0}, False), ("ENGA", {}, True), (0, 0)),
        ("ENG(A) cabinet 1 CARD R/W OFF, ENG(A) cabinet 2 with a card", ("ENGA", {"cardRw": 0}, False), ("ENGA", {}, True), (0, 1)),
        ("ENG(A) cabinet 1 with a card, ENG(A) cabinet 2 CARD R/W OFF", ("ENGA", {}, True), ("ENGA", {"cardRw": 0}, False), (1, 0)),
        ("ENG cabinet 1, JPN cabinet 2 with a card", ("ENG", {}, False), ("JPN", {}, True), (0, 1)),
        ("JPN cabinet 1, ENG(A) cabinet 2 with a card", ("JPN", {}, False), ("ENGA", {}, True), (1, 1)),
        ("JPN cabinet 1 with a card, ENG cabinet 2", ("JPN", {}, True), ("ENG", {}, False), (1, 0)),
    ]
    pick = os.environ.get("LSC_CASES")
    games = card_pair(args, "regions", [True, True], arcade=True)
    try:
        made = buy_cards(games)
    finally:
        for g in games:
            g.quit()
    rep.agree("each copy alone buys a card (free)", made == [True, True], "card files %s" % made)
    keep = args.keep_cards
    args.keep_cards = True
    for i, (name, c1, c2, want) in enumerate(cases):
        if pick and str(i) not in pick.split(","):
            continue
        for attempt in range(4):
            games = card_pair(args, "regions", [True, True], arcade=True)
            if wait_joined(games, 60) or attempt == 3:
                break
            # the two link objects sometimes keep closing each other's
            # connection (docs/port/link_settings_check.md): start again
            rep.add("%s: attempt %d, the copies did not join in 60 s" % (name, attempt + 1), "measured",
                    "joined %s" % games[0].joined_before)
            for g in games:
                g.kill()
            time.sleep(3)
        try:
            for g, (r, o, card) in zip(games, (c1, c2)):
                g.set_field("region", REGION[r])
                for k, v in dict({"cardRwAvailable": 1, "cardRw": 1}, **o).items():
                    g.set_field(k, v)
            before = [open(g.card_file, "rb").read() for g in games]
            st = play_linked(games, [{"card": c1[2]}, {"card": c2[2]}], limit=600, stuck=90)
            after = [open(g.card_file, "rb").read() for g in games]
        finally:
            for g in games:
                g.kill()
        written = [a != b for a, b in zip(after, before)]
        cabs = [s["races"][0][2] if s["races"] else 0 for s in st]
        play = [int(bool(g.records("milage_on", race_only=False))) for g in games]
        ok = linked([s["races"][0] for s in st if s["races"]]) and cabs == [1, 2] and all(s["errors"] == 0 for s in st)
        # a cabinet 2 with the coin mileage waits for cabinet 1's snapshot,
        # which a cabinet 1 that skipped the screen never sends
        hang = [False, bool(want[1] and not want[0])]
        exp = "cabinet 2 waits at the coin mileage for good, cabinet 1 goes back" if hang[1] else "both back"
        rep.agree("%s: coin mileage (card play) on %s; %s" % (name, list(want), exp),
                  ok and play == list(want) and [s["stuck"] for s in st] == hang and all(
                      s["done"] for s, h in zip(st, hang) if not h),
                  "%s; coin mileage shown %s; item select seen %s; card written %s; stuck in the result %s; joined before the coins %s" % (
                      summary(st), play, [int(33 in flows_seen(s)) for s in st], written, [s["stuck"] for s in st],
                      getattr(games[0], "joined_before", None)))
    args.keep_cards = keep
    return rep


def check_local(args):
    """Settings each cabinet uses for itself, all different on copy 2:
    ITEM BUTTON RED, STEERING POWER OFF, CAMERA OFF, prices in coins, GAME
    and ATTRACT volume 0, SPEEDOMETER mph. One linked race, both back."""
    rep = S.Report("link")
    games = pair(args, "local", env={"MKGP2PC_CAMERA": "test", "MKGP2PC_CARD": "1"})
    try:
        g = games[1]
        for k, v in (("itemButtonBlue", 0), ("itemButtonRed", 1), ("steeringPower", 0), ("camera", 0), ("coin", 0),
                     ("volume", 0), ("attractVolume", 0), ("speedKmh", 0)):
            g.set_field(k, v)
        g.send("call CameraOff_Set__Fi v 1")
        st = play_linked(games, [{}, {}], limit=600)
    finally:
        for g in games:
            g.quit()
    rep.agree("copy 2 with its own settings changed: one linked race, both back",
              linked([s["races"][0] for s in st if s["races"]]) and all(s["done"] and s["errors"] == 0 for s in st),
              "%s; photo screen (19) seen copy 1 %s, copy 2 %s" % (summary(st), 19 in flows_seen(st[0]), 19 in flows_seen(st[1])))
    return rep


def check_closing(args):
    """A closing time (card reader off 10 minutes either side) now on copy 2
    only, which has a card in its reader; copy 1 plays with its card. One
    linked race, both back; copy 2's card is not read or written."""
    rep = S.Report("link")
    games = card_pair(args, "closing", [True, True], arcade=True)
    try:
        for g in games:
            g.set_field("freeBuy", 1)
        for g in games:
            play_linked([g], [{"start": 1}], limit=500)
        made = [os.path.exists(g.card_file) for g in games]
        g = games[1]
        t = time.localtime(time.time() + 450)
        h, m = t.tm_hour or 24, t.tm_min // 15 * 15
        for d in range(7):
            g.set_field("hour%d" % d, h)
            g.set_field("minute%d" % d, m)
        g.send("wait 300")
        off = [x.read(x.sym("g_cardRwOff"), 1)[0] for x in games]
        before = [open(x.card_file, "rb").read() for x in games]
        st = play_linked(games, [{"card": True}, {"card": True}], limit=600)
        after = [open(x.card_file, "rb").read() for x in games]
    finally:
        for g in games:
            g.quit()
    written = [a != b for a, b in zip(after, before)]
    rep.agree("copy 2 inside its closing window (reader off %s): linked race, both back; only copy 1's card is used" % off,
              made == [True, True] and off == [0, 1] and written == [True, False]
              and linked([s["races"][0] for s in st if s["races"]]) and all(s["done"] and s["errors"] == 0 for s in st),
              "%s; cards written %s; item select seen %s" % (summary(st), written, [33 in flows_seen(x) for x in st]))
    return rep


CHECKS = {"bonus_relink": check_bonus_relink, "continue": check_continue, "cards": check_cards, "closing": check_closing,
          "local": check_local, "regions": check_regions, "probe": check_probe}


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(B.ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(B.ROOT, "build", "link_settings_check"))
    ap.add_argument("--control", type=int, default=32950)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--keep-cards", action="store_true", help="use the card files a run before bought")
    args = ap.parse_args()
    args.gfx = False
    if args.list or not args.checks:
        for k, f in CHECKS.items():
            print(f"{k:12} {f.__doc__.splitlines()[0]}")
        return 0
    bad = 0
    for k in args.checks:
        say(k)
        rep = CHECKS[k](args)
        bad += sum(1 for r in rep.lines if r[1] == "DIFFERS")
    say("%d lines differ" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
