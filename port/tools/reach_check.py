#!/usr/bin/env python3
"""Screens a normal player reaches only late: the challenge invitation and
the staff roll, played to with the usual one-cabinet game and watched to the
end.

    python3 -I port/tools/reach_check.py --iso ISO [--cases NAME,...] [--gfx] [--lockstep]

A case wins one GP round on autodrive with the round chosen in the game's
own variables at the round screen (g_cupId, g_roundIndex, as
sanitize_play.py does), in a cabinet whose record says JPN, ENG(A) or ENG
(region_check.py backups). After the goal nothing is pressed for a while;
where a screen still stands after --idle seconds, the copy presses the
pedal (item) once, as a player would. The route of scenes after the goal,
and the time each stood, goes to the report; --gfx also keeps a picture of
every scene (the graphics build under Xvfb) and the sound of the whole play
(MKGP2PC_AUDIO_DUMP, 16-bit stereo 32 kHz), with the loudness of each scene
in the report. --lockstep runs the checker build with MKGP2PC_LOCKSTEP
(docs/port/float_math.md); `lockstep_check.py report` afterwards.

Why these rounds (src/game/card2.cpp PlayerData::RecordRoundClear,
clCSSceneAccolade.cpp, clResultType00.cpp): a round won for the first time
raises the cup's rank; the invitation (clCSPartsChallenge) comes with the
win that makes the rank 4 (round 4, index 3) or 9 (round 8, index 7), and
the staff roll (clCSSceneEnding) with the first win of round 4 or 8 of the
Rainbow cup (cup 6) where card play counts, and of round 4 or 8 of any cup
in ENG and in ENG(A) with CARD R/W OFF. Without a card the player's record
starts empty, so one win does both. Results: docs/port/reach_check.md.
"""
import argparse
import array
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402
from frame_shots import read_xwd, save_png  # noqa: E402
from extra_plays import Hand, CAR_DRIVER  # noqa: E402
from sanitize_play import course_table, CUP_ROW  # noqa: E402

ITEM_TRIPLE_KINOKO = 0x7D

# name: region record (None: a new JPN one), cup, round index, class (None:
# the one the presses give, 100cc), mode, a card in the reader (a file the
# game wrote), and presses on a scene before the race (scene: [buttons]).
CASES = {
    "jpn_rb4": dict(cup=6, rnd=3),
    "jpn_rb8": dict(cup=6, rnd=7),
    "enga_rb4": dict(region="enga", cup=6, rnd=3),
    "eng_rb4": dict(region="eng", cup=6, rnd=3),
    "eng_rb8": dict(region="eng", cup=6, rnd=7),
    # prizes shown as more than one model (clCSSceneAccolade's ItemShowcase):
    # the banana train (three, DK cup round 3) and the pump (two, cup 8 round 2)
    "jpn_dk3_train": dict(cup=2, rnd=2),
    "jpn_dn2_pump": dict(cup=8, rnd=1),
    # time attack at 150cc without a ghost, faster than the cabinet's record:
    # the ghost message of the result and the banner of the accolade
    # (firstClear, clGameTimeAttack::RecordCourseResult)
    # The disc's time to beat there (taNormalRecords[0][0], 122.1 s) is out of
    # the autodrive's reach (about 138 s at 150cc), so the case raises it to
    # 999 s: what follows the goal is as after a player's faster time.
    "jpn_ta150": dict(mode="ta", cup=1, rnd=0, cc=2,
                      words=[(("taNormalRecords", "_ZL15taNormalRecords"), 12, 0x4479C000)]),
    # time attack with a card: the password and the coin continue
    "jpn_ta_card": dict(mode="ta", cup=1, rnd=0, card=True),
    # the card check pages: the red button turns the page (clFlowCardCheck)
    # screens no play under the checker had reached (never_called.py, 2027-01-01)
    # the first-person view: time attack with 4000 coins of mileage, cancel in the race
    "jpn_ta_fpv": dict(mode="ta", cup=1, rnd=0, card=True, card_preset="mileage-high",
                       race_press=[("cancel", 15)]),
    # a continue after a time attack: the second result screen. Its
    # constructor reads the password back (TaPassword_Get*) only while one is
    # valid, but every race's clGame constructor clears it, so that never
    # happens in a cabinet's flow (kept as the play that shows it)
    "jpn_ta_continue": dict(mode="ta", cup=1, rnd=0, card=True, plays=2, **{"continue": True}),
    # every coin of the course: the coin screen's perfect bonus (clCoinPerfect)
    "jpn_perfect": dict(cup=1, rnd=0, perfect=True),
    # items whose use runs a kart animation of their own (KartItem.cpp, the
    # BIYOYONPUNCH and CONGA states): the punch, the banana train, the tongue,
    # handed to the player one after another
    # (SetAnimState refuses a state the character's model has no part for, so
    # Mario never enters them: one case per character with such items)
    # items a computer kart uses on the leader, the player: the tornado and
    # Boss Galaga lift the player's kart (CarBodyDamage), the others fall or
    # roll onto it
    "jpn_hit_by": dict(cup=1, rnd=0, cpu_give=[0x4E, 0x6B, 0x3B, 0x38, 0x37, 0x88], cpu_every=6),
    # a drift of 5 s (clRankLog::OnDriftEnd, the long-drift title)
    "jpn_long_drift": dict(cup=1, rnd=0, drift=8, drift_steer=[0.35, 0.5, 0.65, 0.8]),
    # the checker and the 64-bit effect mask of a kart (ItemEffectBus::mask):
    # KartDriver::GetItemCollision with flags of either half
    "jpn_bus_mask": dict(cup=1, rnd=0, race_calls=[
        (20 + k, "w32 {b10} %d ; w32 {b14} %d ; GetItemCollision__10KartDriverCFv i {drv}" % (lo, hi))
        for k, (lo, hi) in enumerate([(0, 0), (0, 0x00800000), (0, 0x01000000), (0x40, 0), (0x400, 0), (0x80, 0),
                                      (0x00800000, 0), (0x01000000, 0), (0, 0x40), (0, 0x400)])]),
    "jpn_char_items": dict(cup=6, rnd=0, give=[0x0B, 0x2A, 0x7A, 0x12] * 2),
    "jpn_items_dk": dict(cup=6, rnd=0, chara=6, give=[0x0B, 0x2A, 0x7A, 0x12] * 2),
    "jpn_items_wario": dict(cup=6, rnd=0, chara=2, give=[0x0B, 0x2A, 0x7A, 0x12] * 2),
    "jpn_items_yoshi": dict(cup=6, rnd=0, chara=7, give=[0x0B, 0x2A, 0x7A, 0x12] * 2),
    "jpn_items_bowser": dict(cup=6, rnd=0, chara=4, give=[0x0B, 0x2A, 0x7A, 0x12] * 2),
    # a Grand Prix race lost on time (the kart never moves): the time-up
    # display, then the continue screen
    "jpn_timeup": dict(cup=1, rnd=0, race_time=5.0),
    # the same, and on the continue screen no is chosen before the coins go
    # in: the credit moves the cursor back to yes (clRsContinueTask::ChooseYes),
    # yes plays the round again. One coin for the first play (one start takes
    # one): two would leave a credit, and the screen would open ready
    "jpn_timeup_coin": dict(cup=1, rnd=0, race_time=5.0, continue_coin=True, coins=1),
    # the player's rolling and dropped items: the egg and the barrel rolling
    # off when they miss (RollAndFade), the bean block, the petit monster
    # and the klaxon
    # the Koopa challenge (cup 13) played by hand: shells thrown, lanes changed
    # (KPPlayerKart's animations, CastleDebris::TriggerNear)
    "jpn_kp_challenge": dict(cup=13, rnd=0),
    # Teresa both ways: the player's steals from the computer karts and theirs
    # from the player (clCarObject / clEnemyThink::GrantItem)
    "jpn_teresa": dict(cup=1, rnd=0, give=[0x2B, 0x0B] * 8, cpu_give=[0x2B, 0x0B], cpu_every=5),
    # a card play: the wheel moved on the character select (its caption,
    # FlowCaption_SetValue) and the item select left until its time runs out
    # (ItemSelectState::FillRemainingSlots)
    # The item select comes only with a card on rounds 4 and 8, in the Koopa cup
    # and in the Rainbow cup's first rounds (IsItemSelectAllowed): the Koopa
    # cup is written on the round screen, before it is left.
    "jpn_card_idle": dict(cup=5, rnd=0, card=True, scene_cmds={
        "27": ["w32 g_cupId 5"],
        "13": ["steer 1", "wait 20", "steer 0", "wait 30", "steer 1", "wait 20", "steer 0", "wait 30",
               "steer -1", "wait 20", "steer 0", "wait 30"],
        "33": ["wait 10"]}, scene_idle=("33",)),
    # the same with "no" to the card's last items (ITEMFLOW_ASK_LAST, which
    # says yes by itself after 10 s; the wheel to the left picks no): the
    # selection itself is then left until its 30 s run out
    # (ItemSelectState::FillRemainingSlots)
    "jpn_card_pick": dict(cup=5, rnd=0, card=True, scene_cmds={
        "27": ["w32 g_cupId 5"], "33": ["wait 150", "steer -1", "wait 15", "steer 0", "wait 15", "press item 4"]},
        scene_idle=("33",)),
    # items that hit or bounce off the player's kart: the computer karts throw
    # them while the player holds shields and stars (Item_DeflectFromKart,
    # RaceVoice_OnItemDeflected, the HIT_KART reactions, CancelItem, KlaxonJump)
    "jpn_hit_by2": dict(cup=1, rnd=0, give=[0x22, 0x24] * 10,
                        cpu_give=[0x6A, 0x59, 0x5A, 0x8E, 0x3C, 0x5F, 0x39, 0x4A, 0x2C, 0x90, 0x56, 0x42],
                        cpu_every=4),
    # time up in time attack: only there is the HUD drawn whole (HudManager::
    # DrawAll), so only there the banner's own Draw runs (clTimeupDisp, clTimeupTime)
    "jpn_ta_timeup": dict(mode="ta", cup=1, rnd=0, race_time=5.0),
    # the triple items (Item_Tick_Triple)
    "jpn_triple": dict(cup=1, rnd=0, give=[0x7B, 0x7C, 0x7D, 0x81, 0x84]),
    "jpn_roll": dict(cup=1, rnd=0, give=[0x38, 0x37, 0x8E, 0x6A, 0x2C] * 6),
    "jpn_card_pages": dict(cup=1, rnd=0, card=True, presses={"9": ["cancel"] * 7}),
}
RATE = 32000


def status(c):
    return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(c.send("status")[1])))


def loudness(path, start, end):
    """RMS of the dump between two byte offsets (16-bit stereo)."""
    if not os.path.exists(path):
        return None
    with open(path, "rb") as f:
        f.seek(start)
        data = f.read(max(0, end - start) & ~3)
    if not data:
        return 0.0
    a = array.array("h")
    a.frombytes(data)
    step = max(1, len(a) // 200000)
    s = a[::step]
    return (sum(x * x for x in s) / len(s)) ** 0.5


def challenge(c, p, spec, args, t0):
    """A challenge game played by hand: the item button and the wheel to each
    side in turn (KP: the shell is thrown with the item button, the wheel
    changes lane), until the game is over (flow 15 left)."""
    route, seen, k = [], False, 0
    while time.time() - t0 < args.limit and p.poll() is None:
        d = status(c)
        key = (d.get("flow"), d.get("scene"))
        if not route or route[-1] != key:
            route.append(key)
        if key[0] == "15":
            seen = True
            steer = spec.get("steer", [1, 0, -1, 0])[k % len(spec.get("steer", [1, 0, -1, 0]))]
            c.send("accel 1")
            c.send("steer %d" % steer)
            c.send("press item 4")
            k += 1
        elif seen and key[0] != "4":
            break
        else:
            c.send("press item 4")
        time.sleep(spec.get("every", 1.0))
    try:
        c.send("quit")
    except Exception:
        pass
    time.sleep(3)
    return {"result": "challenge played" if seen else "challenge not reached", "position": None,
            "route": [{"flow": f, "scene": s, "secs": 0, "pressed": 0} for f, s in route], "ta": {}}


def run_case(args, name, spec, slot, boost=False):
    """boost: after a lost try, the player is handed three mushrooms whenever
    the item slot is empty (through the roulette's given-item slot, as
    extra_plays.py giveitems), so that the autodrive wins the round."""
    region, cup, rnd, cc = spec.get("region"), spec["cup"], spec["rnd"], spec.get("cc")
    mode = spec.get("mode", "gp")
    card = args.card if spec.get("card") else None
    presses = {k: list(v) for k, v in spec.get("presses", {}).items()}
    work = os.path.join(args.out, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(os.path.join(work, "shots"))
    port = args.control + slot
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
               MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy")
    env.pop("MKGP2PC_BACKUP_FILE", None)
    if region:
        shutil.copy(os.path.join(args.backups, "backup_%s.bin" % region), os.path.join(work, "backup_ram.bin"))
    if card:
        shutil.copy(card, os.path.join(work, "card.bin"))
        if spec.get("card_preset") or spec.get("card_fields"):
            # a long player's card (veteran_card.py) over the game-written one
            subprocess.run([sys.executable, "-I", os.path.join(HERE, "veteran_card.py"), card,
                            os.path.join(work, "card.bin")]
                           + (["--preset", spec["card_preset"]] if spec.get("card_preset") else [])
                           + list(spec.get("card_fields", ())), check=True, stdout=subprocess.DEVNULL)
        env.update(MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=os.path.join(work, "card.bin"))
    if args.lockstep:
        env["MKGP2PC_LOCKSTEP"] = os.path.join(ROOT, "build", "lockstep", "table")
    if args.record:
        # a line a retrace, to hold a playback against (replay_check.py)
        env["MKGP2PC_FRAME_TRACE"] = os.path.join(work, "frames.txt")
        os.makedirs(os.path.join(work, "record"))
        env["MKGP2PC_RECORD"] = os.path.join(work, "record")
    audio = os.path.join(work, "sound.raw")
    xvfb = None
    fb = os.path.join(work, "fb")
    if args.gfx:
        os.makedirs(fb)
        display = args.display + slot
        xvfb = subprocess.Popen(["Xvfb", f":{display}", "-screen", "0", "1280x1024x24", "-fbdir", fb],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.0)
        env.update(DISPLAY=f":{display}", XDG_DATA_HOME=os.path.join(work, "user"), MKGP2PC_NOLIMIT="1",
                   MKGP2PC_FRAME_CLOCK="1", MKGP2PC_AUDIO_DUMP=audio, MKGP2PC_SPIKE_MS="0", MKGP2PC_STALL_MS="0")
    else:
        env["MKGP2PC_FAST"] = "1"
    log = open(os.path.join(work, "log.txt"), "w")
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT,
                         start_new_session=True)
    route, note = [], ""

    def shot(label):
        if args.gfx:
            try:
                w, h, rows = read_xwd(os.path.join(fb, "Xvfb_screen0"))
                save_png(os.path.join(work, "shots", label + ".png"), w, h, rows)
            except Exception as e:  # a picture half written: the next one
                return str(e)
        return ""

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
            return name, {"result": "the control port did not answer"}
        if args.record:
            # input.txt keeps the buttons, pedals and autodrive but not the
            # memory writes and calls: each goes in the same line as a status, so
            # both are answered at the same retrace, and is written down as
            # the script line that does it again there (replay_check.py)
            writes = open(os.path.join(work, "writes.txt"), "w")
            plain = c.send

            def send(cmd, plain=plain, writes=writes):
                if not (cmd.startswith("w32 ") or cmd.startswith("call ") and not cmd.startswith("call fork")):
                    return plain(cmd)
                # names become addresses: a script line's '_' stands for a blank
                words = cmd.split()
                for i in (1,):  # the place written, or the function called
                    name, _, off = words[i].partition("+")
                    if re.match(r"[A-Za-z_]", name):
                        base = int(plain("sym %s" % name)[1][0].split()[-1], 16)
                        words[i] = hex(base + (int(off, 0) if off else 0))
                cmd = " ".join(words)
                c.sock.sendall(("%s\nstatus\n" % cmd).encode())
                r, st = c._answer(), c._answer()
                # status says the frames done; the script tick of the one now is one more
                at = int(re.search(r"retrace (\d+)", " ".join(st[1])).group(1)) + 1
                line = "ctl:" + cmd.replace(" ", "_")
                if len(line) > 39:
                    raise RuntimeError("a script command holds 39 characters: " + line)
                writes.write("%s %s\n" % (at, line))
                writes.flush()
                return r
            c.send = send
        continued = False
        for play in range(spec.get("plays", 1)):
            # the credits are cleared at boot (and the card reader's check takes a
            # while): the coins go in once the attract loop runs
            if not continued:
                for _ in range(240):
                    d = status(c)
                    if d.get("flow") == "3" and d.get("scene") == "2":
                        break
                    time.sleep(0.5)
                c.send("wait 120")
                for button in spec.get("attract_press", ()):
                    # the operator's buttons in the attract loop, held a second
                    # (AmCoin counts a service credit after 7 polls held)
                    c.send(f"hold {button}")
                    c.send("wait 60")
                    c.send(f"release {button}")
                    c.send("wait 60")
                for _ in range(spec.get("coins", 2)):
                    c.send("coin")
                if card:
                    c.send("card")   # the card at the slot: the reader takes it in at the card screen
                c.send("wait 300")
            t0 = time.time()
            picked = False
            scene_done = set()
            ta = {}
            choice = []
            while True:
                if p.poll() is not None or time.time() - t0 > args.limit:
                    return name, {"result": "did not reach the race"}
                d = status(c)
                if d.get("flow") == "4":
                    break
                sc = d.get("scene")
                if sc in spec.get("scene_cmds", {}) and sc not in scene_done:
                    # commands sent once when a screen opens (the wheel on a
                    # select screen); then, with scene_idle, the screen is left
                    # alone until it moves on by itself (its timer)
                    scene_done.add(sc)
                    c.send("wait 90")
                    for cmd in spec["scene_cmds"][sc]:
                        c.send(cmd)
                    if sc in spec.get("scene_idle", ()):
                        idle_end = time.time() + 300
                        while time.time() < idle_end and status(c).get("scene") == sc:
                            time.sleep(1.0)
                    continue
                if presses.get(sc):
                    c.send("wait 90")
                    shot("00_scene%s_%d" % (sc, len(presses[sc])))
                    c.send("press %s 4" % presses[sc].pop(0))
                    c.send("wait 60")
                    continue
                if sc == "37" and cup >= 9:
                    # a challenge game (cups 9 to 16): the cup alone picks it
                    # (MiniGame_CreateByCupId); the game itself opens after the
                    # race flow (flow 15)
                    for n, v in (("g_cupId", cup), ("g_ccClass", cc or 0)):
                        c.send(f"w32 {n} {v}")
                    c.send("press item 4")
                    c.send("wait 40")
                    continue
                if sc == {"gp": "37", "ta": "38"}[mode]:
                    # the round's own course (CupCourse_GetRoundEntry's table), as
                    # the round screen would set it
                    lng, var, rev = course_table()[CUP_ROW[cup]][rnd]
                    choice = [("g_cupId", cup), ("g_roundIndex", rnd), ("g_longRoundFlag", lng),
                              ("g_courseVariantIdx", var), ("g_reverseRoundFlag", rev)]
                    if cc is not None:
                        choice.append(("g_ccClass", cc))
                    if spec.get("chara") is not None:
                        # the character (the race builds the driver from it)
                        choice.append(("g_characterId", spec["chara"]))
                    if region == "eng":
                        # ENG offers the kart select (no card play) and the presses
                        # take the second kart, which the autodrive does not win
                        # with: the first kart, as the player picking it
                        choice.append(("g_kartVariant", 0))
                    for names, off, val in spec.get("words", ()):
                        for nm in names:
                            r = c.send(f"sym {nm}")
                            if r[0]:
                                choice.append((hex(int(r[1][0].split()[-1], 16) + off), val))
                                break
                    for n, v in choice:
                        c.send(f"w32 {n} {v}")
                    if mode == "gp" and not picked:
                        # the GP screen's constructor picked the prize for the round
                        # the presses chose (clFlowGpPlease): pick again for this one
                        c.send("call CardReward_RollRandomItem i")
                        c.send(f"call CardReward_Pick i {cup} {rnd}")
                        picked = True
                held = mode == "ta" and sc == "11"   # the class screen: cancel held picks time attack
                if held:
                    c.send("hold cancel")
                    c.send("wait 30")
                c.send("press item 4")
                c.send("wait 40")
                if held:
                    c.send("release cancel")
            if cup >= 9:
                return name, challenge(c, p, spec, args, t0)
            c.send("wait 200")
            c.send("autodrive on plain")
            time_poked = False
            hand = Hand(c.send) if boost or spec.get("give") or spec.get("cpu_give") else None
            cpu_gives, cpu_at = list(spec.get("cpu_give", ())), time.time()
            drift_at, drift_dir, drift_n = time.time(), 1, 0
            race_called, race_t0 = set(), time.time()
            gives = list(spec.get("give", ()))
            last, since, pressed, n, shot_at = None, time.time(), 0.0, 50 * play, 0.0
            goal = None
            race_pressed = {}
            seen13 = False
            pos = None
            while time.time() - t0 < args.limit and p.poll() is None:
                time.sleep(0.5)
                d = status(c)
                if goal is None:
                    for button, every in spec.get("race_press", ()):
                        if time.time() - race_pressed.get(button, 0) > every:
                            c.send(f"press {button} 2")
                            race_pressed[button] = time.time()
                    for k, (after, line) in enumerate(spec.get("race_calls", ())):
                        if k not in race_called and time.time() - race_t0 > after:
                            # a line of `call fork` steps on the player's kart
                            # ({drv}: its KartDriver, {b10}, {b14}: the two words of its
                            # ItemEffectBus::mask in the port's memory)
                            drv = int(c.send("u32 %s" % hex(int(c.send("u32 g_carObjects")[1][0].split()[-1], 16) + CAR_DRIVER))[1][0].split()[-1], 16)
                            bus = int(c.send("u32 %s" % hex(drv + 0x304))[1][0].split()[-1], 16)
                            r = c.send("call fork " + line.format(drv=hex(drv), b10=hex(bus + 0x10), b14=hex(bus + 0x14)))
                            ta["call%d" % k] = " ".join(r[1]) if r[0] else r[2]
                            race_called.add(k)
                    if spec.get("drift") and time.time() - drift_at > spec["drift"]:
                        # a long drift by hand: hop with the wheel turned and keep
                        # it turned (the autodrive lets go after a moment)
                        c.send("autodrive off")
                        c.send("accel 1")
                        steers = spec.get("drift_steer", [1.0])
                        c.send("steer %.2f" % (drift_dir * steers[drift_n % len(steers)]))
                        drift_n += 1
                        c.send("wait 20")
                        c.send("brake 1")
                        c.send("wait 8")
                        c.send("brake 0")
                        car = hand.player()[1] if hand else int(c.send("u32 g_carObjects")[1][0].split()[-1], 16)
                        for k in range(spec.get("drift_frames", 400) // 20 + 15):
                            c.send("wait %d" % (2 if k < 15 else 20))
                            if os.environ.get("REACH_DRIFT_LOG"):  # how long the drift lasted, every 20 frames
                                w = int(c.send("u32 %s" % hex(car + 0xB0))[1][0].split()[-1], 16)
                                t = c.send("f32 %s" % hex(car + 0xB4))
                                print("drift", hex(w), t[1], flush=True)
                        c.send("steer 0")
                        c.send("autodrive on plain")
                        drift_dir = -drift_dir
                        drift_at = time.time()
                        r = c.send("u32 g_longDriftDone")
                        ta["longDrift"] = r[1][0].split()[-1] if r[0] else r[2]
                    if cpu_gives and time.time() - cpu_at > spec.get("cpu_every", 8):
                        # the karts behind the player (who leads on mushrooms) use
                        # what is meant for the leader: each computer kart gets
                        # the next item of the list
                        item = cpu_gives.pop(0)
                        cpu_gives.append(item)
                        for et in hand.cpus(item):
                            hand.give_cpu(et, item)
                        cpu_at = time.time()
                    if spec.get("race_time") and not time_poked and d.get("race_started") == "1":
                        # the time limit cut to a few seconds: the race ends on time
                        # (clGameSingle::CheckTimeUp; below 150 cc a kart left alone
                        # drives on by itself, so it cannot be lost by standing still)
                        c.send("w32 g_raceTimeRemaining 0x%08x" % struct.unpack("<I", struct.pack("<f", spec["race_time"]))[0])
                        time_poked = True
                    if time.time() - pressed > 3:  # items as they come, as a player would
                        if hand:
                            sel, car = hand.player()
                            if sel and car and hand.free(sel, car):
                                item = gives.pop(0) if gives else ITEM_TRIPLE_KINOKO
                                # only what the roulette would give this character
                                # (Bowser's flame to another kart reads a joint its
                                # model does not have: a crash no play can meet)
                                if hand.may_hold(hand.u32(car + CAR_DRIVER), item):
                                    hand.give_player(sel, item)
                                c.send("wait 30")
                        c.send("press item 2")
                        pressed = time.time()
                    if d.get("race_ended") == "1" or (time_poked and float(d.get("time", "1")) <= 0):
                        goal = time.time()
                        pos = " ".join(c.send("u32 g_finalRacePosition")[1])
                        if spec.get("perfect"):
                            # every coin of the course taken (the coin screen's perfect
                            # bonus, CoinMilage.cpp): RoundResult coins = coinGoal
                            rr = int(c.send("call RoundResult_GetInstance__Fv i")[1][0].split()[0], 0)
                            goal_coins = int(c.send(f"u32 {hex(rr + 0x1C)}")[1][0].split()[-1], 16)
                            c.send(f"w32 {hex(rr + 0x18)} {goal_coins}")
                            ta["coinGoal"] = goal_coins
                        if mode == "ta":
                            # what decides the first clear (clGameTimeAttack::RecordCourseResult)
                            for v in ("g_ccClass", "g_taGhostEnabled", "g_longRoundFlag",
                                      "g_reverseRoundFlag", "g_totalRaceTime"):
                                r = c.send(f"u32 {v}")
                                ta[v] = r[1][0].split()[-1] if r[0] else r[2]
                            for addr, _ in choice:
                                if addr.startswith("0x"):
                                    ta[addr] = c.send(f"u32 {addr}")[1][0].split()[-1]
                    else:
                        continue
                key = (d.get("flow"), d.get("scene"))
                now = time.time()
                size = os.path.getsize(audio) if os.path.exists(audio) else 0
                if key != last:
                    if route:
                        route[-1]["secs"] = round(now - since, 1)
                        route[-1]["audio_end"] = size
                    n += 1
                    route.append({"flow": key[0], "scene": key[1], "retrace": d.get("retrace"), "audio_start": size,
                                  "pressed": 0})
                    last, since, shot_at = key, now, now
                    time.sleep(args.settle)
                    shot("%02d_flow%s_scene%s" % (n, key[0], key[1]))
                elif args.gfx and now - shot_at > args.every:
                    shot("%02d_flow%s_scene%s_%04d" % (n, key[0], key[1], now - since))
                    shot_at = now
                if key == last and now - since > args.idle and now - pressed > args.idle:
                    shot("%02d_flow%s_scene%s_wait%d" % (n, key[0], key[1], route[-1]["pressed"]))
                    c.send("press item 4")
                    route[-1]["pressed"] += 1
                    pressed = now
                if key == ("3", "2"):
                    note = "back in the attract loop"
                    break
                if (spec.get("continue_coin") and key[0] == "13" and not ta.get("continue_coin")
                        and c.send("u32 g_creditActiveSlot")[1][0].split()[-1] not in ("0", "00000000")):
                    # the continue screen has taken the coin slot of the next race
                    c.send("autodrive off")   # it holds the wheel otherwise
                    c.send("accel 0")         # the pedal is the decide button here
                    c.send("wait 45")
                    c.send("steer 1")
                    c.send("wait 15")
                    c.send("steer 0")
                    c.send("wait 30")
                    c.send("coin")
                    c.send("coin")
                    c.send("wait 400")   # the coins take a while to count
                    c.send("press item 4")
                    c.send("autodrive on plain")
                    ta["continue_coin"] = 1
                    pressed = now
                if spec.get("continue") and play + 1 < spec.get("plays", 1):
                    # yes on the continue screen (the item button): the same game goes on
                    if key[0] == "13":
                        seen13 = True
                    elif seen13:
                        note = "continued"
                        break
                    if now - pressed > 4:
                        c.send("press item 4")
                        pressed = now
            else:
                note = note or ("ENDED with status %s" % p.returncode if p.poll() is not None else "time limit")
            if note not in ("back in the attract loop", "continued") or play + 1 == spec.get("plays", 1):
                break
            continued = note == "continued"
            note = ""
        if args.record and p.poll() is None:
            r = c.send("record")
            note += " record: " + (" ".join(r[1]) if r[0] else r[2])
        if route and "secs" not in route[-1]:
            route[-1]["secs"] = round(time.time() - since, 1)
            route[-1]["audio_end"] = os.path.getsize(audio) if os.path.exists(audio) else 0
        for r in route:
            if args.gfx:
                r["rms"] = round(loudness(audio, r.pop("audio_start"), r.pop("audio_end")) or 0, 1)
            else:
                r.pop("audio_start", None)
                r.pop("audio_end", None)
        try:
            c.send("quit")
        except Exception:
            pass
        time.sleep(3)
        return name, {"result": note, "position": pos, "route": route, "ta": ta}
    except Exception as e:
        return name, {"result": "ENDED with status %s (%s)" % (p.poll(), e), "route": route}
    finally:
        try:
            os.killpg(p.pid, 9)
        except Exception:
            pass
        if xvfb:
            xvfb.kill()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--cases", default=",".join(CASES))
    ap.add_argument("--gfx", action="store_true", help="the graphics build: pictures and sound")
    ap.add_argument("--lockstep", action="store_true", help="the checker build against main.dol")
    ap.add_argument("--exe")
    ap.add_argument("--record", action="store_true",
                    help="keep what a playback needs: frames.txt, writes.txt and record/ (MKGP2PC_RECORD; replay_check.py)")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "reach_check"))
    ap.add_argument("--backups", default=os.path.join(ROOT, "build", "region_check"))
    ap.add_argument("--card", default=os.path.join(ROOT, "build", "region_check", "card.bin"),
                    help="a card file the game wrote (copied; never the player's own)")
    ap.add_argument("--control", type=int, default=35500)
    ap.add_argument("--display", type=int, default=140)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--limit", type=int, default=1800, help="seconds for a case")
    ap.add_argument("--idle", type=float, default=300,
                    help="seconds a screen may stand before the pedal (the staff roll ends early on it)")
    ap.add_argument("--every", type=float, default=4.0, help="--gfx: seconds between pictures of one scene")
    ap.add_argument("--tries", type=int, default=4, help="plays of a case until the round is won")
    ap.add_argument("--settle", type=float, default=1.0, help="seconds before a scene's picture")
    args = ap.parse_args()
    args.out = os.path.abspath(args.out)
    if not args.exe:
        args.exe = os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx") if args.gfx else \
            os.path.join(ROOT, "build", "pc-census-lockstep" if args.lockstep else "pc-census", "mkgp2-nogfx")
    import concurrent.futures
    names = args.cases.split(",")
    results = {}
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        def until_won(slot, name):
            for k in range(args.tries):
                nm, r = run_case(args, name, CASES[name], slot, boost=k >= 1)
                r["tries"] = k + 1
                r["boosted"] = k >= 1
                if CASES[name].get("mode") == "ta" or r.get("position") is None or \
                        r["position"].endswith("00000000"):
                    return nm, r
            return nm, r
        for name, r in ex.map(lambda ns: until_won(ns[0], ns[1]), enumerate(names)):
            results[name] = r
            print(time.strftime("%H:%M:%S"), name, r.get("result"), "position", r.get("position"),
                  "tries", r.get("tries"), "(mushrooms handed)" if r.get("boosted") else "",
                  r.get("ta") or "", flush=True)
            for x in r.get("route", []):
                print("   flow %s scene %s  %5.1f s  pressed %d%s" % (
                    x["flow"], x["scene"], x.get("secs", 0), x["pressed"],
                    "  rms %.0f" % x["rms"] if "rms" in x else ""), flush=True)
    os.makedirs(args.out, exist_ok=True)
    json.dump(results, open(os.path.join(args.out, "report.json"), "w"), indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
