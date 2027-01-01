#!/usr/bin/env python3
"""One card from its purchase to its renewal and on: every write checked
against the play that made it (docs/port/census.md section 97).

    python3 port/tools/card_life.py --iso ISO [--exe build/pc-census/mkgp2-nogfx] [--games 60]

One copy of the game (the build without graphics at full speed by default;
any build whose control port has the memory commands) with an empty card
slot: the first play buys a new card in the game, every later play puts that
card in again. The plays go round Grand Prix races at the three classes with
other cups and characters, time attack, a continue after the race, the game
closed between plays and in the middle of a race; once the card has no plays left
the card screen's renewal (two coins) is taken and the new card is played on.

After each play the card file is decoded with the field tables of the disc's
main.dol (docs/wip/notes/card/mkgp2card.py, written apart from the port) and
compared with the card before the play and with what the game said during it:

  REMAIN, PLAYCOUNT  one less / one more per race played (PlayerData_UsePlay;
                     not the challenge game or the time attack's second pass;
                     PLAYCOUNT stops at 50), REMAIN 50 again after a renewal,
                     the rest carried over
  COIN_MILAGE        grows by the coins the result gave (g_earnedCoins), at
                     most 99999
  RESULT-GP-*        a GP round won in 1st raises that cup's rank to round + 1
                     (URA round + 2); never falls
  GET-ITEM-LIST      never loses an item; a new item is LAST-GET-ITEM
  TA record          changes only after a time attack: the last run's time,
                     course and class (StoreTaRun keeps the last, not the best)
  read back          what the game unpacked at the next race start
                     (g_playerDataAtRaceStart) is what the file holds

Card files stay in --work (never in the repository).
"""
import argparse
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "docs", "wip", "notes", "card"))
from mkgp2ctl import Control  # noqa: E402
import mkgp2card  # noqa: E402

FLOW_TITLE, FLOW_CARD, FLOW_CLASS, FLOW_CHARA, FLOW_CUP, FLOW_ROUND = 2, 9, 11, 13, 21, 27
CUPS = ("MR", "DK", "WC", "PC", "KP", "RB", "YI", "DN")
CLASSES = ("50", "100", "150")

# PlayerData (include/game/PlayerData.h): offset, size, signed
PD = {"wins": (0x0E, 2, 0), "losses": (0x10, 2, 0), "raceTime": (0x14, 4, 0), "playsLeft": (0x198, 1, 1),
      "playCount": (0x1AC, 4, 1), "coinMilage": (0x1B4, 4, 1), "lastGetItem": (0x0D, 1, 0)}
PD_SIZE = 0x1DC


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def decode(path):
    if not os.path.exists(path):
        return None
    buf = open(path, "rb").read()
    lay = mkgp2card.layout(mkgp2card.SCHEMAS["v2"])
    d = {}
    for name, bits, count in mkgp2card.SCHEMAS["v2"]:
        d[name] = [mkgp2card.get(buf, lay, name, i) for i in range(count)] if count > 1 else mkgp2card.get(buf, lay, name)
    d["_bytes"] = buf
    d["_valid"] = mkgp2card.checksum(buf) == buf[3] and buf[:3] == b"MKA"
    return d


class Game:
    def __init__(self, args):
        self.args, self.port = args, args.control
        self.work = os.path.abspath(args.work)
        self.card = os.path.join(self.work, "card.bin")
        self.p, self.c, self.runs = None, None, 0
        self.env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(self.port),
                        SDL_AUDIODRIVER="dummy", MKGP2PC_LINK="0", MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=self.card)
        if not args.real_speed:
            self.env["MKGP2PC_FAST"] = "1"

    def start(self):
        self.runs += 1
        log = open(os.path.join(self.work, "log%02d.txt" % self.runs), "w")
        self.p = subprocess.Popen([os.path.abspath(self.args.exe)], cwd=self.work, env=self.env, stdout=log,
                                  stderr=subprocess.STDOUT, start_new_session=True)
        for _ in range(600):
            if self.p.poll() is not None:
                raise RuntimeError("the game ended at its start (status %s)" % self.p.returncode)
            try:
                self.c = Control(port=self.port, timeout=600.0)
                break
            except Exception:
                time.sleep(0.5)
        else:
            raise RuntimeError("no control port")
        self.until(lambda s: s.get("flow") == "3" and s.get("scene") == "2", 600, "the title")

    def stop(self, how):
        """'quit': the game's own end (the window closed); 'kill': the power cut."""
        if how == "quit":
            try:
                self.c.send("quit")
            except Exception:
                pass
            try:
                self.p.wait(30)
            except subprocess.TimeoutExpired:
                pass
        if self.p.poll() is None:
            os.killpg(self.p.pid, signal.SIGKILL)
            self.p.wait()
        self.p = None

    def log_text(self):
        return open(os.path.join(self.work, "log%02d.txt" % self.runs), errors="replace").read()

    def send(self, *cmds):
        r = None
        for cmd in cmds:
            r = self.c.send(cmd)
        return r

    def state(self):
        return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(self.c.send("status")[1])))

    def u32(self, where):
        r = self.c.send("u32 %s" % where)
        return int(r[1][0].split()[-1], 16)

    def read(self, where, n):
        r = self.c.send("read %s %d" % (where, n))
        out = bytearray()
        for line in r[1]:
            for word in line.split(":", 1)[1].split():
                out += bytes.fromhex(word)
        return bytes(out[:n])

    def until(self, done, secs, what, press=None):
        end = time.time() + secs
        while time.time() < end:
            if self.p.poll() is not None:
                raise RuntimeError("the game ended (status %s) waiting for %s" % (self.p.returncode, what))
            s = self.state()
            if done(s):
                return s
            if press:
                press(s)
            else:
                self.send("wait 30")
        raise RuntimeError("no %s in %d s: %s" % (what, secs, self.state()))


def field(buf, name):
    off, size, signed = PD[name]
    return int.from_bytes(buf[off:off + size], "little", signed=bool(signed))  # the host's order


def play(g, kind, rnd, note):
    """One game from the coin to the title. Returns what happened in it."""
    seen = {"races": [], "kind": kind, "card_lines": []}
    marks = len(g.log_text())
    g.send("coin", "wait 20")
    # a second credit: the new card's price on the first play
    g.send("coin" if not os.path.exists(g.card) else "wait 1", "wait 60")
    if os.path.exists(g.card):
        g.send("card", "wait 60")
        left = decode(g.card)
        if left and left["REMAIN"] == 0:
            # no plays left: the card screen offers the renewal, for the price of a new card
            seen["renew_offer"] = True
            g.send("wait 120", "coin", "wait 20", "coin", "wait 60")
    rights = {FLOW_CLASS: rnd.randrange(3), FLOW_CHARA: rnd.randrange(4), FLOW_CUP: rnd.randrange(8),
              FLOW_ROUND: rnd.randrange(2)}
    done_scenes = set()

    def to_race(s):
        sc = int(s.get("scene", -1))
        if s.get("flow") == "3" and sc in rights and sc not in done_scenes and kind != "ta":
            done_scenes.add(sc)
            for _ in range(rights[sc]):
                g.send("press right 4", "wait 12")
        held = kind == "ta" and sc == FLOW_CLASS
        if held:
            g.send("hold cancel", "wait 30")
        g.send("press item 4", "wait 40")
        if held:
            g.send("release cancel")

    def own_kart():
        return any(" own" in line for line in g.c.send("karts")[1])

    # a race on the track: after the goal flow 4 goes on (the result, the replay) without karts
    in_race = lambda s: s.get("flow") == "4" and s.get("race_started") == "1" and s.get("race_ended") == "0" and own_kart()
    g.until(in_race, 900, "a race", to_race)

    def race_info():
        info = {"mode": g.u32("g_gameMode"), "cc": g.u32("g_ccClass"), "cup": g.u32("g_cupId") - 1,  # 1..8
                "round": g.u32("g_roundIndex"), "ura": g.u32("g_reverseRoundFlag")}
        info["start"] = g.read("g_playerDataAtRaceStart", PD_SIZE)
        info["challenge"] = info["cup"] >= 8   # a cup's challenge game (cups 9 to 16), after a win once the cup is at rank 4
        info["mileage"] = g.u32("g_playerData+0x1b4")   # the coins on the card so far (coinMilage)
        return info

    races = 0
    while True:
        info = race_info()
        g.send("wait 120", "autodrive on plain")
        if kind == "quit_mid" and races == 0:
            g.send("wait 600")
            seen["races"].append(info)
            seen["stopped"] = "quit in the race"
            g.stop("quit")
            break
        s = g.until(lambda s: s.get("race_ended") == "1" or s.get("flow") != "4", 2400, "the goal")
        rank = None
        for line in g.c.send("karts")[1]:
            m = re.search(r"own .* rank (\d+)", line)
            if m:
                rank = int(m.group(1))
        if info["mode"] == 1:
            info["time"] = float(g.c.send("f32 g_totalRaceTime")[1][0].split()[-1])
        g.send("wait 400")
        info["rank"] = rank
        seen["races"].append(info)
        races += 1
        # the result screens count the coins (g_earnedCoins holds the last race's until then): read them
        # once the game is on to its next race (a continue) or back at the title
        def after(s):
            if kind == "continue" and races == 1 and not seen.get("paid"):
                seen["paid"] = True
                g.send("coin")
            g.send("press item 4", "wait 40")
        title = lambda s: s.get("flow") == "3" and s.get("scene") == "2"
        s = g.until(lambda s: in_race(s) or title(s), 1500, "the next race or the title", after)
        info["earned"] = g.u32("g_earnedCoins")
        info["added"] = g.u32("g_playerData+0x1b4") - info["mileage"]   # what the result put on the card
        if not in_race(s):
            break
    text = g.log_text()[marks:]
    seen["card_lines"] = [l for l in text.splitlines() if l.startswith("card:")]
    return seen


def compare(before, after, seen, renewed):
    """What is wrong with the card written in this play; and notes."""
    bad, notes = [], []
    if after is None:
        return ["no card file"], notes
    if not after["_valid"]:
        bad.append("checksum or APP-CODE wrong")
    if after["VERSION"] != 2:
        bad.append("version %s" % after["VERSION"])
    races = [r for r in seen["races"] if "rank" in r and not r["challenge"]]
    every = [r for r in seen["races"] if "rank" in r]
    written = any("written" in l for l in seen["card_lines"])
    if seen.get("stopped"):
        if after["_bytes"] != (before or {}).get("_bytes"):
            bad.append("the card changed although the game was stopped in its first race")
        return bad, notes
    if not written:
        bad.append("no card write in this play: %s" % seen["card_lines"])
    if before is None:
        notes.append("new card: REMAIN %d PLAYCOUNT %d coins %d" % (after["REMAIN"], after["PLAYCOUNT-TAG"], after["COIN_MILAGE_TAG"]))
        return bad, notes
    # a play per race; the challenge game and the time attack's second pass (its replay) are not plays
    games = len([r for r in races if r["mode"] != 1]) + (1 if any(r["mode"] == 1 for r in races) else 0)
    if renewed:
        if after["REMAIN"] != 50 - games:
            bad.append("REMAIN %d after the renewal and %d game(s)" % (after["REMAIN"], games))
        notes.append("renewed: REMAIN %d -> %d" % (before["REMAIN"], after["REMAIN"]))
    else:
        if before["REMAIN"] - after["REMAIN"] != games:
            bad.append("REMAIN %d -> %d for %d game(s)" % (before["REMAIN"], after["REMAIN"], games))
    want_pc = min(before["PLAYCOUNT-TAG"] + games, 63)
    if after["PLAYCOUNT-TAG"] != want_pc and not (before["PLAYCOUNT-TAG"] >= 50 and after["PLAYCOUNT-TAG"] == before["PLAYCOUNT-TAG"]):
        notes.append("PLAYCOUNT %d -> %d for %d game(s)" % (before["PLAYCOUNT-TAG"], after["PLAYCOUNT-TAG"], games))
    if every:   # the last race's result: up to what the card got
        every[-1]["added"] = after["COIN_MILAGE_TAG"] - every[-1]["mileage"]
    earned = sum(r["added"] for r in every)
    want = min(before["COIN_MILAGE_TAG"] + earned, 99999)
    if after["COIN_MILAGE_TAG"] != want:
        bad.append("coins %d -> %d, the results gave %s" % (before["COIN_MILAGE_TAG"], after["COIN_MILAGE_TAG"],
                                                             [r["added"] for r in every]))
    for i, r in enumerate(every):
        nxt = every[i + 1] if i + 1 < len(every) else None
        # a race that leads to the cup's challenge game shows no coins: the challenge's result adds
        # them with its own (AddChallengeCoins); the time attack's first pass neither
        if nxt is not None and (nxt["challenge"] or (r["mode"] == 1 and nxt["mode"] == 1)):
            continue
        if r["added"] != r["earned"] and not (before["COIN_MILAGE_TAG"] + earned > 99999):
            bad.append("%s race: %d coins added, the result counted %d" % ("challenge" if r["challenge"] else "a", r["added"], r["earned"]))
    for cc in range(3):
        for cup in range(8):
            k = "RESULT-GP-%s-%s" % (CLASSES[cc], CUPS[cup])
            if after[k] < before[k]:
                bad.append("%s fell %d -> %d" % (k, before[k], after[k]))
            elif after[k] > before[k]:
                why = [r for r in races if r["mode"] == 0 and r["cc"] == cc and r["cup"] == cup and r["rank"] == 0]
                if not why:
                    bad.append("%s rose %d -> %d with no GP win there" % (k, before[k], after[k]))
                else:
                    want_rank = max(r["round"] + (2 if r["round"] >= 4 else 1) for r in why)
                    if after[k] != max(before[k], want_rank) and after[k] not in (5, 10):
                        bad.append("%s %d -> %d after winning round(s) %s" % (k, before[k], after[k], [r["round"] for r in why]))
    for r in races:
        if r["mode"] == 0 and r["rank"] == 0:
            k = "RESULT-GP-%s-%s" % (CLASSES[r["cc"]], CUPS[r["cup"]])
            want_rank = r["round"] + (2 if r["round"] >= 4 else 1)
            if after[k] < want_rank:
                bad.append("%s is %d after a win in round %d" % (k, after[k], r["round"]))
    lost = [i for i, (a, b) in enumerate(zip(before["GET-ITEM-LIST"], after["GET-ITEM-LIST"])) if a and not b]
    got = [i for i, (a, b) in enumerate(zip(before["GET-ITEM-LIST"], after["GET-ITEM-LIST"])) if b and not a]
    if lost:
        bad.append("items lost: %s" % lost)
    if got:
        notes.append("items got: %s, LAST-GET-ITEM %d" % (got, after["LAST-GET-ITEM"]))
    if after["LAST-GET-ITEM"] != before["LAST-GET-ITEM"]:
        notes.append("LAST-GET-ITEM %d -> %d" % (before["LAST-GET-ITEM"], after["LAST-GET-ITEM"]))
    # the card keeps the last time attack run, faster or not (StoreTaRun, clCSSceneAccoladeTA.cpp)
    ta_keys = [k for k in after if k.startswith("TA-RECORD")]
    ta = [r for r in races if r["mode"] == 1]
    if ta:
        t = ta[-1]
        want = {"TA-RECORD-TA": int(1000.0 * t["time"]), "TA-RECORD-STG": t["cup"] + 1, "TA-RECORD-CLASS": t["cc"]}
        got = {k: after[k] for k in want}
        if abs(got["TA-RECORD-TA"] - want["TA-RECORD-TA"]) > 1 or got["TA-RECORD-STG"] != want["TA-RECORD-STG"] \
                or got["TA-RECORD-CLASS"] != want["TA-RECORD-CLASS"]:
            bad.append("time attack record %s, the run was %s" % (got, want))
        else:
            notes.append("TA record %d ms" % after["TA-RECORD-TA"])
    elif any(after[k] != before[k] for k in ta_keys):
        bad.append("the time attack record changed without a time attack")
    for k in ("WINS", "LOSE"):
        if after[k] != before[k]:
            notes.append("%s %d -> %d" % (k, before[k], after[k]))
    if after["TITLE"] != before["TITLE"]:
        notes.append("TITLE %d -> %d" % (before["TITLE"], after["TITLE"]))
    return bad, notes


def read_back(before, races, renewed):
    """The card the game read at the start of each race: g_playerDataAtRaceStart."""
    bad = []
    if before is None or not races or (before["REMAIN"] == 0 and not renewed):
        return bad   # (a card with no plays left is given back unread)
    buf = races[0]["start"]
    for name, key in (("coinMilage", "COIN_MILAGE_TAG"), ("wins", "WINS"), ("losses", "LOSE"),
                      ("lastGetItem", "LAST-GET-ITEM")):
        if field(buf, name) != before[key]:
            bad.append("read back %s %d, the file has %d" % (name, field(buf, name), before[key]))
    # REMAIN and PLAYCOUNT may already count this game at race start
    if field(buf, "playsLeft") not in ((50, 49) if renewed else (before["REMAIN"], before["REMAIN"] - 1)):
        bad.append("read back playsLeft %d, the file has %d" % (field(buf, "playsLeft"), before["REMAIN"]))
    extra = list(buf[0x121:0x121 + 0x69])
    if [1 if x else 0 for x in extra] != before["GET-ITEM-LIST"]:
        bad.append("read back item list differs from the file")
    ranks = list(buf[0x1BA:0x1BA + 24])
    want = [before["RESULT-GP-%s-%s" % (CLASSES[cc], CUPS[cup])] for cc in range(3) for cup in range(8)]
    if ranks != want:
        bad.append("read back cup ranks %s, the file has %s" % (ranks, want))
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "card_life"))
    ap.add_argument("--control", type=int, default=29470)
    ap.add_argument("--games", type=int, default=60, help="plays in all (a renewal needs about 50)")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--card", help="begin with this card (one the game wrote) in place of buying one")
    ap.add_argument("--real-speed", action="store_true", help="without MKGP2PC_FAST (the build with graphics)")
    args = ap.parse_args()
    if not args.iso:
        ap.error("--iso is needed")
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    rnd = random.Random(args.seed)
    if args.card:
        shutil.copy(args.card, os.path.join(args.work, "card.bin"))
    g = Game(args)
    g.start()
    order = ["gp", "gp", "ta", "gp", "continue", "restart", "gp", "quit_mid", "gp", "kill"]
    problems, history, renewals = [], [], 0
    try:
        for n in range(args.games):
            kind = order[n % len(order)] if n else "gp"
            if kind in ("restart", "kill"):
                g.stop("quit" if kind == "restart" else "kill")
                g.start()
                kind = "gp"
            if g.p is None:
                g.start()
            before = decode(g.card)
            baks = sorted(f for f in os.listdir(g.work) if f.startswith("card.bin.bak"))
            seen = play(g, kind, rnd, "")
            if g.p is None:
                g.start()
            after = decode(g.card)
            renewed = None
            if sorted(f for f in os.listdir(g.work) if f.startswith("card.bin.bak")) != baks and before is not None:
                renewed, renewals = "renewed", renewals + 1
            bad, notes = compare(before, after, seen, renewed)
            bad += read_back(before, seen["races"], renewed)
            every = [r for r in seen["races"] if "rank" in r]
            line = "%2d %-9s REMAIN %s PLAY %s coins %s | %s" % (
                n + 1, seen["kind"] + (" RENEWED" if renewed else ""), after and after["REMAIN"],
                after and after["PLAYCOUNT-TAG"], after and after["COIN_MILAGE_TAG"],
                " ".join("%s %scc %s r%d: %s, +%d" % ("CH" if r["challenge"] else {0: "GP", 1: "TA", 2: "VS"}.get(r["mode"], r["mode"]),
                                                   CLASSES[r["cc"]] if r["cc"] < 3 else r["cc"],
                                                   CUPS[r["cup"] % 8], r["round"],
                                                   "rank %s" % (r["rank"] + 1 if r["rank"] is not None else "?"),
                                                   r.get("added", r["earned"])) for r in every) or seen.get("stopped", "no race"))
            say(line + ("" if not notes else " | " + "; ".join(notes)))
            for b in bad:
                say("   WRONG: " + b)
            problems += ["%d: %s" % (n + 1, b) for b in bad]
            history.append(line)
            shutil.copy(g.card, os.path.join(g.work, "card_after_%02d.bin" % (n + 1))) if os.path.exists(g.card) else None
    finally:
        if g.p is not None:
            g.stop("quit")
    say("%d plays, %d renewal(s), %d problem(s)" % (len(history), renewals, len(problems)))
    for p in problems:
        say("  " + p)
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
