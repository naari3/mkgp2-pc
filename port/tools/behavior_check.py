#!/usr/bin/env python3
"""Measures what the game does against what mkgp2-decomp's docs/behavior/
says it does (docs/port/behavior_check.md).

    python3 port/tools/behavior_check.py --iso ISO [check ...] [--work DIR]
    python3 port/tools/behavior_check.py --list

Each check starts the build without graphics (build/pc-census/mkgp2-nogfx)
under gdb with breakpoints that write the game's values to a log instead of
stopping it (port/tools/behavior_gdb.py), drives the game through the
control port (docs/port/control.md), and then compares the log with the
numbers and rules of the document. A check prints one line per rule:
"agrees", "DIFFERS" or "not seen" (the play did not reach it), with what was
measured. The logs stay in --work/<check>/.
"""
import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
GDB_SCRIPT = os.path.join(ROOT, "port", "tools", "behavior_gdb.py")
CAR = "((clCarObject *)this)"
PLAYER = "this->isPlayer == 1"


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Run:
    """One copy of the game under gdb with the given probes."""

    def __init__(self, args, name, probes, env=None, port_offset=0):
        self.args, self.name = args, name
        self.work = os.path.abspath(os.path.join(args.work, name))
        shutil.rmtree(self.work, ignore_errors=True)
        os.makedirs(self.work)
        self.log = os.path.join(self.work, "log.jsonl")
        with open(os.path.join(self.work, "probes.json"), "w") as f:
            json.dump(probes, f, indent=1)
        self.port = args.control + port_offset
        e = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(self.port),
                 MKGP2PC_CARD="0", MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy",
                 BEHAVIOR_PROBES=os.path.join(self.work, "probes.json"), BEHAVIOR_LOG=self.log)
        e.update(env or {})
        if "MKGP2PC_LINK_MODE" in e:
            e.pop("MKGP2PC_LINK")
        self.proc = subprocess.Popen(["gdb", "-q", "-batch", "-x", GDB_SCRIPT, "--args", os.path.abspath(args.exe)],
                                     cwd=self.work, env=e, stdout=open(os.path.join(self.work, "gdb.txt"), "w"),
                                     stderr=subprocess.STDOUT, start_new_session=True)
        self.c = None
        for _ in range(1200):
            try:
                self.c = Control(port=self.port, timeout=900.0)
                break
            except Exception:
                if self.proc.poll() is not None:
                    break
                time.sleep(0.5)
        if self.c is None:
            raise RuntimeError(f"{name}: the control port did not answer (see {self.work}/gdb.txt)")
        self.race_from = None

    def send(self, *cmds):
        out = None
        for cmd in cmds:
            out = self.c.send(cmd)
        return out

    def status(self):
        return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(self.c.send("status")[1])))

    def mailbox(self, *lines):
        """gdb commands run at the next hit of a probe marked "mailbox"."""
        with open(self.log + ".cmd.tmp", "w") as f:
            f.write("\n".join(lines) + "\n")
        os.replace(self.log + ".cmd.tmp", self.log + ".cmd")

    def mailbox_done(self, timeout=30):
        end = time.time() + timeout
        while os.path.exists(self.log + ".cmd") and time.time() < end:
            time.sleep(0.05)
        return not os.path.exists(self.log + ".cmd")

    def to_race(self, choice=None, before="37", limit=300, presses=None):
        """Two coins and the item button through the selection screens. choice:
        {global: value} written on the screen before the race (scene `before`,
        GP_PLEASE 37) through the mailbox of the menu probe."""
        self.send("wait 600", "coin", "coin", "wait 300")
        start, written = time.time(), False
        while True:
            if time.time() - start > limit:
                raise RuntimeError(f"{self.name}: the race did not start")
            d = self.status()
            if d.get("flow") == "4":
                self.race_from = int(d["retrace"])
                return d
            if choice and not written and d.get("scene") == before:
                self.mailbox(*[f"set var {k} = {v}" for k, v in choice.items()])
                written = self.mailbox_done()
            for cmd in (presses or {}).get(d.get("scene"), ["press item 4"]):
                self.send(cmd)
            self.send("wait 40")

    def wait_race_started(self, limit=120):
        end = time.time() + limit
        while time.time() < end:
            if self.status().get("race_started") == "1":
                return True
            time.sleep(0.2)
        return False

    def records(self, probe=None, race_only=True):
        out = []
        for line in open(self.log):
            try:
                r = json.loads(line)
            except ValueError:
                continue
            if probe and r.get("p") != probe:
                continue
            if race_only and self.race_from is not None and r.get("f", 0) < self.race_from:
                continue
            out.append(r)
        return out

    def stop(self):
        try:
            self.c.send("quit")
        except Exception:
            pass
        time.sleep(2)
        try:
            os.killpg(self.proc.pid, 9)
        except Exception:
            pass


# time attack: the cancel button held on the class screen (clFlowClass)
TA_PRESSES = {"11": ["hold cancel", "wait 30", "press item 4", "wait 10", "release cancel"]}

MENU_PROBE = {"name": "menu", "loc": "clFlow::Update", "mailbox": True, "quiet": True}


class Report:
    def __init__(self, doc):
        self.doc, self.lines = doc, []

    def add(self, rule, verdict, measured):
        self.lines.append((rule, verdict, measured))
        say(f"  [{verdict}] {rule}: {measured}")

    def agree(self, rule, ok, measured):
        self.add(rule, "agrees" if ok else "DIFFERS", measured)

    def unseen(self, rule, why):
        self.add(rule, "not seen", why)


def _compiled(path):
    """The source the build compiled (a patched unit's copy in build/pc-census)
    and what to add to its line numbers: the copy starts with `#line 1`, so
    its second line is line 1 in the debug information."""
    patched = os.path.join(ROOT, "build", "pc-census", path.replace("/", "__") + ".patched.cpp")
    if not os.path.exists(patched):
        return os.path.join(ROOT, path), 0
    with open(patched, encoding="utf-8") as f:
        return patched, -1 if f.readline().startswith("#line 1 ") else 0


def line_of(path, text):
    """The line number, as the build's debug information counts it, of the
    first line that starts with text."""
    src, shift = _compiled(path)
    for n, line in enumerate(open(src, encoding="utf-8"), 1):
        if line.rstrip("\n").startswith(text):
            return n + shift
    raise RuntimeError(f"{path}: no line {text!r}")


def line_after(path, anchor, text):
    """The line number (as line_of) of the first line starting with text
    after the line that starts with anchor."""
    src, shift = _compiled(path)
    seen = False
    for n, line in enumerate(open(src, encoding="utf-8"), 1):
        seen = seen or line.startswith(anchor)
        if seen and line.rstrip("\n").startswith(text):
            return n + shift
    raise RuntimeError(f"{path}: no line {text!r} after {anchor!r}")


def per_frame(recs):
    """The last record of each frame (a probe can be hit twice in one)."""
    out = {}
    for r in recs:
        out[r["f"]] = r
    return [out[f] for f in sorted(out)]


# ---------------------------------------------------------------- driving

CAR_VALS = {
    "coins": "this->coinCount", "dcoins": "this->driver.ptr_->coins", "sm": "this->coinBonusSmoothed",
    "cb": "this->movement.ptr_->coinBonus", "hit": "this->movement.ptr_->hit",
    "wcd": "this->wallHitCooldown", "kcd": "this->kartHitCooldown", "icd": "this->itemHitCooldown",
    "x": "this->movement.ptr_->posXYZ.x", "y": "this->movement.ptr_->posXYZ.y", "z": "this->movement.ptr_->posXYZ.z",
    "px": "this->movement.ptr_->prevPos.x", "pz": "this->movement.ptr_->prevPos.z",
    "vx": "this->movement.ptr_->velocity.x", "vy": "this->movement.ptr_->velocity.y",
    "vz": "this->movement.ptr_->velocity.z", "off": "this->movement.ptr_->airborne",
    "started": "this->raceStarted", "lc": "this->losesCoins", "drift": "this->drifting",
    "accel": "this->accelInput", "brake": "this->brakeInput",
}


def car_probe(extra=None, mailbox=True):
    vals = dict(CAR_VALS)
    vals.update(extra or {})
    return {"name": "car", "loc": "clCarObject::MainUpdate", "cond": PLAYER, "vals": vals, "mailbox": mailbox}


LOSE_PROBE = {"name": "lose", "loc": "clCarObject::LoseHitCoin", "cond": PLAYER,
              "vals": {"coins": "this->driver.ptr_->coins", "lc": "this->losesCoins"}, "callers": 1}


def check_coins(args):
    """kart_driving.md, Coins: the bonus is 0.4 / 15 a coin, at most 0.4,
    eased 0.1 a frame; the movement scale is 10 + bonus (4 % at 15 coins)."""
    rep = Report("kart_driving.md")
    laps = {}
    runs = []
    # two time attack races (no other karts, no items) on the same course: the coins are held at 0 on one lap and at
    # 15 on another, in both orders, and the lap times compared
    for name, c2, c3 in (("coins_a", 0, 15), ("coins_b", 15, 0)):
        force = ("set var this->driver.ptr_->coins = (this->driver.ptr_->lapsLeft == 2 ? %d : "
                 "(this->driver.ptr_->lapsLeft == 1 ? %d : this->driver.ptr_->coins))" % (c2, c3))
        p = car_probe({"laps": "this->driver.ptr_->lapsLeft", "goal": "this->goalReached"})
        p["exec"] = [force]
        run = Run(args, name, [MENU_PROBE, p])
        try:
            run.to_race(presses=TA_PRESSES)
            run.wait_race_started()
            run.send("autodrive on plain")
            end = time.time() + 600
            while time.time() < end and not race_ended(run):
                time.sleep(1)
        finally:
            run.stop()
        recs = per_frame(run.records("car"))
        starts = {}
        for r in recs:
            if r.get("laps") is not None and r["laps"] not in starts:
                starts[r["laps"]] = r["f"]
            if r.get("laps") == 1:
                starts[0] = r["f"] + 1  # MainUpdate is no longer called after the goal
        # lapsLeft is 3 on the first lap after the line and 1 on the last
        for left, coins in ((2, c2), (1, c3)):
            if left in starts and left - 1 in starts:
                laps.setdefault(coins, []).append((starts[left - 1] - starts[left]) / 60.0)
        runs.append(run)
    if laps.get(0) and laps.get(15) and len(laps[0]) == len(laps[15]):
        t0, t15 = sum(laps[0]) / len(laps[0]), sum(laps[15]) / len(laps[15])
        rep.agree("15 coins: the kart covers 4 % more ground (laps about 4 % shorter)", abs(t0 / t15 - 1.04) < 0.015,
                  "lap with 0 coins %s s, with 15 coins %s s; 0/15 = %.3f" %
                  ("/".join("%.2f" % t for t in laps[0]), "/".join("%.2f" % t for t in laps[15]), t0 / t15))
    else:
        rep.unseen("15 coins: laps about 4 % shorter", "laps measured: %s" % laps)
    run = runs[0]
    recs = [r for r in per_frame(run.records("car")) if r.get("started") == 1 and r.get("cb") is not None]
    # coins -> bonus once settled
    settled = {}
    for a, b in zip(recs, recs[1:]):
        if a["coins"] == b["coins"] and abs(a["cb"] - b["cb"]) < 1e-6:
            settled.setdefault(a["coins"], set()).add(round(a["cb"], 5))
    want = {c: round(min(0.4, 0.4 / 15.0 * c), 5) for c in settled}
    ok = all(settled[c] == {want[c]} for c in settled)
    rep.agree("bonus = 0.4 / 15 a coin, at most 0.4",
              ok, ", ".join(f"{c} coins: {sorted(settled[c])}" for c in sorted(settled)))
    # easing: change of the bonus between frames
    steps = sorted({round(abs(b["cb"] - a["cb"]), 4) for a, b in zip(recs, recs[1:]) if abs(b["cb"] - a["cb"]) > 1e-6})
    rep.agree("eased 0.1 a frame", steps and max(steps) <= 0.1 + 1e-4, "bonus changes seen: %s" % steps[:12])
    # movement scale: distance moved this frame against the velocity
    ratio = {}
    for r in recs:
        if r["off"] != 0 or r["px"] is None:
            continue
        v = math.hypot(r["vx"], r["vz"])
        if v < 3:
            continue
        # PhysicsStep: displacement = v / 60 * (1 + 1/120) * (10 + bonus), plus offsets
        d = math.hypot(r["x"] - r["px"], r["z"] - r["pz"])
        ratio.setdefault(round(r["cb"], 4), []).append(d / (v / 60.0 * (1 + 1 / 120.0)))
    meds = {k: sorted(v)[len(v) // 2] for k, v in ratio.items() if len(v) > 30}
    if 0.0 in meds and 0.4 in meds:
        rep.agree("15 coins move the kart 4 % further each frame", abs(meds[0.4] / meds[0.0] - 1.04) < 0.003,
                  "distance / speed: %.4f at 0 coins, %.4f at 15 or more (x%.4f)" % (meds[0.0], meds[0.4], meds[0.4] / meds[0.0]))
    else:
        rep.unseen("15 coins move the kart 4 % further", "bonus values seen: %s" % sorted(meds))
    # real speed on the ground: distance per frame at 0 and at the full bonus
    return rep


def check_walls(args):
    """kart_driving.md, Walls: a wall bump costs a coin; scraping pays once,
    the next bump counts 30 frames after the kart left the wall (60 at the
    start); a front hit keeps 0.7 of the speed."""
    rep = Report("kart_driving.md")
    p = car_probe({"laps": "this->driver.ptr_->lapsLeft"})
    p["exec"] = ["set var this->driver.ptr_->coins = (this->driver.ptr_->coins < 5 ? 10 : this->driver.ptr_->coins)"]
    lose = dict(LOSE_PROBE, callers=1)
    run = Run(args, "walls", [MENU_PROBE, p, lose])
    try:
        run.to_race(presses=TA_PRESSES)
        run.wait_race_started()
        run.send("accel 1")
        side = 1
        for i in range(14):
            # into the side of the road, held there for a while, then back
            run.send("autodrive on plain", "wait %d" % (150 + 37 * i), "autodrive off", "accel 1",
                     "steer %d" % side, "wait %d" % (40 + 15 * i))
            side = -side
        run.send("autodrive on plain", "wait 200")
    finally:
        run.stop()
    recs = per_frame(run.records("car"))
    recs = [r for r in recs if r.get("started") == 1]
    contact = [r["f"] - 1 for r in recs if r.get("hit") == 1]
    losses = [r["f"] for r in run.records("lose") if r["callers"] and r["callers"][0] == "clCarObject::PerFrameStep"]
    if not contact:
        rep.unseen("wall bump costs a coin", "no wall contact")
        return rep
    # wallHitCooldown: 60 at the start, back to 30 on every frame of contact,
    # counted down before the check: a contact costs a coin when the last one
    # was 30 or more frames before
    start = recs[0]["f"] - 1
    want, last = [], None
    for f in contact:
        if (last is None and f - start >= 60) or (last is not None and f - last >= 30):
            want.append(f)
        last = f
    gaps = sorted({b - a for a, b in zip(contact, contact[1:]) if b - a > 1})
    rep.agree("a bump costs one coin; contact keeps the cooldown at 30, so scraping pays once",
              want == losses, "%d frames of wall contact, %d coins lost (rule: %d); gaps between contacts: %s; "
              "lost at %s, rule %s" % (len(contact), len(losses), len(want), gaps[:20], losses[:8], want[:8]))
    near = [g for g in gaps if 25 <= g <= 35]
    rep.add("next bump counts 30 frames after leaving the wall", "agrees" if near and want == losses else "not seen",
            "gaps of 25-35 frames seen: %s" % near)
    # speed kept on a hit: |v| on the contact frame over the frame before
    by_f = {r["f"]: r for r in recs}
    ratios, seen = [], set(contact)
    for f in contact:
        a, b = by_f.get(f), by_f.get(f + 1)
        if a and b and not any(f - k in seen for k in range(1, 30)):
            va, vb = math.hypot(a["vx"], a["vz"]), math.hypot(b["vx"], b["vz"])
            if va > 5:
                ratios.append(round(vb / va, 2))
    front = [x for x in ratios if x < 0.8]
    rep.add("a front hit keeps 0.7 of the velocity", "measured",
            "speed after / before the first frame of each bump: %s (%d of %d below 0.8: front hits)" %
            (sorted(ratios), len(front), len(ratios)))
    return rep


def race_ended(run):
    """g_raceEnded can still hold the end of the attract demo's race: count
    it only well after this race began."""
    d = run.status()
    return d.get("race_ended") == "1" and int(d["retrace"]) > run.race_from + 3000


def wait_race_end(run, limit=600):
    end = time.time() + limit
    while time.time() < end and not race_ended(run):
        time.sleep(1)


def race_to_end(run, limit=600):
    run.wait_race_started()
    run.send("autodrive on plain")
    wait_race_end(run, limit)


def check_karts(args):
    """kart_driving.md, Other karts: the first contact sets kartHitCooldown to
    60; a coin is lost only when it had run out, so staying in contact costs
    one coin."""
    rep = Report("kart_driving.md")
    p = car_probe()
    p["exec"] = ["set var this->driver.ptr_->coins = (this->driver.ptr_->coins < 5 ? 10 : this->driver.ptr_->coins)"]
    run = Run(args, "karts", [MENU_PROBE, p, LOSE_PROBE])
    try:
        run.to_race()
        race_to_end(run)
    finally:
        run.stop()
    recs = {r["f"]: r for r in per_frame(run.records("car")) if r.get("started") == 1}
    contact = sorted(f - 1 for f, r in recs.items() if r.get("kcd") == 60 and f - 1 in recs)
    losses = sorted(r["f"] for r in run.records("lose") if r["callers"] and r["callers"][0] == "clCarObject::Collide")
    want = [f for f in contact if recs[f]["kcd"] <= 1]
    held = sum(1 for a, b in zip(contact, contact[1:]) if b - a < 60)
    if not contact:
        rep.unseen("kart contact costs a coin once per 60 frames", "no kart contact")
    else:
        rep.agree("a kart contact costs a coin only when the 60-frame cooldown has run out",
                  want == losses, "%d frames with a contact (%d within 60 frames of the last), %d coins lost, rule %d; lost at %s" %
                  (len(contact), held, len(losses), len(want), losses[:10]))
    return rep


START_PROBE = {"name": "start", "loc": "clCarObject::ApplyInput", "cond": PLAYER + " && this->raceStarted != 1",
               "vals": {"sf": "this->startFrames", "rocket": "this->rocketStart", "prog": "this->movement.ptr_->speedCurve.progress",
                        "accel": "accel", "active": "active", "boost": "this->boost.ptr_->level"}}


def latest(run, probe):
    last = None
    for line in open(run.log):
        if ('"p": "%s"' % probe) in line:
            last = line
    return json.loads(last) if last else None


def check_start(args):
    """kart_driving.md, Speed: the rocket start, the accelerator rising in
    frames 241 to 329 after Lakitu's drop, in the 15-frame window before the
    start, gives SPEEDCLASS_ROCKET_START for 1 second."""
    rep = Report("kart_driving.md")
    boost = {"name": "boost", "loc": "KartBoost::Apply", "cond": "this->isPlayer", "vals": {"level": "level", "dur": "duration"}}
    results = []
    first = None
    for k in (None, 200, 95, 84, 81, 79, 40, 14, 8, 4):
        run = Run(args, "start_%s" % k, [MENU_PROBE, START_PROBE, boost])
        try:
            run.send("release all")
            run.to_race(presses=TA_PRESSES)
            run.send("accel 0")
            if k is not None:
                # frames from the drop to the start are those of the first run
                while True:
                    r = latest(run, "start")
                    if r and r["sf"] >= 1:
                        break
                    time.sleep(0.02)
                now = int(run.status()["retrace"])
                drop_f = r["f"] - r["sf"] + 1
                target = drop_f + first - k
                if target - now < 2:
                    rep.unseen("rocket start, pressed %d frames before" % k, "too late to time the press")
                    continue
                run.send("wait %d" % (target - now), "accel 1")
            run.wait_race_started()
            run.send("wait 120")
        finally:
            run.stop()
        recs = [r for r in run.records("start", race_only=False) if r["sf"] > 0]
        start = [r for r in recs if r["active"] == 1]
        if not start:
            rep.unseen("rocket start", "the start was not seen")
            continue
        s = start[0]
        if k is None:
            first = s["sf"]
            rep.add("the start comes at frame ... after Lakitu's drop", "measured", "frame %d" % first)
            continue
        pressed = [r for r in recs if r["accel"] > 0]
        at = pressed[0]["sf"] if pressed else None
        rises = [r["sf"] for a, r in zip(recs, recs[1:]) if r["prog"] > a["prog"]]
        b = [r for r in run.records("boost", race_only=False) if r["level"] == 4]
        # the rule: the mark is cleared at every multiple of 15 and set by a
        # rise of the speed curve in frames 241..329; it counts at the start
        window = (s["sf"] // 15) * 15
        want = any(window <= f < s["sf"] and 240 < f < 330 for f in rises)
        got = bool(b)
        results.append((k, at, got))
        rep.agree("pedal down %d frames before the start (frame %s): rocket start %s" % (k, at, "yes" if want else "no"),
                  want == got, "rocket start %s%s; curve rising in frames %s..%s" %
                  ("given" if got else "not given", " (%.1f s)" % b[0]["dur"] if b else "",
                   rises[0] if rises else "-", rises[-1] if rises else "-"))
    return rep


def check_hop(args):
    """kart_driving.md, Hops and drifts: the jump input (by default the
    brake added while the accelerator is held, cmd.cpp; not a button) gives
    an upward speed of 12.5; refused while still rising; a landed hop starts
    a drift that holds ITEMFX_SHIELD and ends within 10 degrees."""
    rep = Report("kart_driving.md")
    p = car_probe({"lift": "this->movement.ptr_->liftVelocity.y", "hopping": "this->hopping",
                   "shield": "(int)(this->driver.ptr_->itemBus->mask & 0x40)", "dt": "this->driftTime",
                   "yaw_v": "this->movement.ptr_->velocity.x", "fx": "this->movement.ptr_->orientation.m[2][0]",
                   "fz": "this->movement.ptr_->orientation.m[2][2]"})
    jump = {"name": "jump", "loc": "KartMovement::TryJump", "vals": {"lift_before": "this->liftVelocity.y",
                                                                  "up": "this->orientation.m[1][1]"}, "callers": 1}
    end = {"name": "enddrift", "loc": "clCarObject::EndDrift", "cond": PLAYER + " && this->drifting",
           "vals": {"resp": "this->movement.ptr_->response", "vx": "this->movement.ptr_->velocity.x",
                    "vz": "this->movement.ptr_->velocity.z", "fx": "this->movement.ptr_->orientation.m[2][0]",
                    "fz": "this->movement.ptr_->orientation.m[2][2]", "hit": "this->movement.ptr_->hit"}, "callers": 1}
    run = Run(args, "hop", [MENU_PROBE, p, jump, end])
    tests = []
    try:
        run.to_race(presses=TA_PRESSES)
        run.wait_race_started()
        run.send("autodrive on plain", "wait 300")
        for i in range(6):
            # the item button: no hop
            f = int(run.status()["retrace"])
            run.send("press item 4", "wait 60")
            tests.append(("item", f))
            # brake added to the held accelerator, straight on
            # (the automatic driver sets the pedals itself: off for the hop)
            run.send("autodrive off", "accel 1", "steer %s" % ("0" if i % 2 == 0 else "0.6" if i % 4 == 1 else "-0.6"), "wait 20")
            f = int(run.status()["retrace"])
            run.send("brake 1", "wait 3", "brake 0", "wait 2", "brake 1", "wait 3", "brake 0", "wait 30", "steer 0", "wait 50")
            tests.append(("brake", f))
            run.send("autodrive on plain", "wait 200")
    finally:
        run.stop()
    recs = per_frame(run.records("car"))
    by_f = {r["f"]: r for r in recs}
    jumps = run.records("jump")
    for kind, f in tests:
        js = [j for j in jumps if f <= j["f"] < f + (60 if kind == "item" else 100)]
        if kind == "item":
            rep.agree("the item button does not hop", not js, "jump input seen %d times" % len(js))
            continue
        if not js:
            rep.agree("brake added to the accelerator hops", False, "no jump input in 100 frames")
            continue
        j = js[0]
        after = by_f.get(j["f"] + 1)
        lift = after["lift"] if after else None
        # PhysicsStep takes 1.15 off in the same frame; tilt adds 12.5 * (1 - up)
        want = 12.5 * (1 - j["up"]) + 12.5 - 1.15
        second = js[1] if len(js) > 1 else None
        rising = second is not None and second["lift_before"] > 0
        rep.agree("brake added to the accelerator hops at 12.5", lift is not None and abs(lift - want) < 0.01,
                  "lift after the frame %.3f (12.5 * (2 - up) - 1.15 = %.3f); %d jump inputs, the second %s" %
                  (lift if lift is not None else float("nan"), want, len(js),
                   "while rising: refused" if rising else "after the hop" if second else "none"))
    # drifts: from a landed hop, with the shield, ended near the travel direction
    drifts, cur = [], None
    for r in recs:
        if r.get("drift") == 1 and cur is None:
            cur = [r]
        elif r.get("drift") == 1:
            cur.append(r)
        elif cur is not None:
            drifts.append((cur, r))
            cur = None
    shield = all(all(x["shield"] for x in d[1:]) for d, _ in drifts)
    ends = []
    for r in run.records("enddrift"):
        ang = abs(math.degrees(math.atan2(r["vx"], r["vz"]) - math.atan2(r["fx"], r["fz"]))) % 360
        ang = min(ang, 360 - ang)
        why = ("wall" if r["hit"] else "response %.2f" % r["resp"] if r["resp"] >= 0.2 else "%.1f deg" % ang)
        ends.append("%s (%s)" % (why, r["callers"][0].split("::")[-1]))
    rep.agree("a drift holds ITEMFX_SHIELD", drifts and shield, "%d drifts, lengths %s frames" %
              (len(drifts), [len(d) for d, _ in drifts]))
    rep.add("a drift ends once the kart points within 10 degrees of its travel", "measured",
            "how each drift ended: %s" % ends)
    return rep


def check_roulette(args):
    """item_roulette.md: a box starts a 120-frame spin; the slot is rolled
    from the counter % 3 and moved on when it is the last one; the item
    button stops it on the slot shown; then the slot's item is equipped."""
    rep = Report("item_roulette.md")
    upd = {"name": "sel", "loc": "ItemSelect::Update", "cond": "this->isPlayer == 1 && (this->timer > 0 || this->spinning)",
           "vals": {"timer": "this->timer", "slot": "this->slot", "last": "this->lastSlot", "spin": "this->spinning",
                    "uses": "this->usesLeft", "btn": "buttons"}}
    spin = {"name": "spin", "loc": "ItemSelect::StartRouletteSpin", "cond": "this->isPlayer == 1",
            "vals": {"last": "this->lastSlot", "uses": "this->usesLeft", "queued": "this->queuedItem",
                     "counter": "g_itemRouletteCounter", "items": "this->slots"}}
    dec = {"name": "dec", "loc": "ItemSelect.cpp:%d" % line_of("src/game/ItemSelect.cpp", "            slot = lastSlot;"),
           "cond": "this->isPlayer == 1", "vals": {"slot": "this->lastSlot", "item": "this->slots[this->lastSlot].itemId"}}
    run = Run(args, "roulette", [MENU_PROBE, upd, spin, dec])
    presses = []
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain")
        import random
        rnd = random.Random(7)
        end = time.time() + 400
        seen = 0
        while time.time() < end and not race_ended(run):
            r = latest(run, "sel")
            if r and r["timer"] > 0 and r["f"] != seen:
                seen = r["f"]
                if rnd.random() < 0.6:  # stop it by hand after a random time
                    k = rnd.randint(5, 110)
                    presses.append(k)
                    run.send("wait %d" % k, "press item 2")
                run.send("wait 160", "press item 2", "wait 10")  # use the item
            time.sleep(0.05)
    finally:
        run.stop()
    sel = per_frame(run.records("sel"))
    spins = run.records("spin")
    decs = run.records("dec")
    if not spins:
        rep.unseen("roulette", "no item box was broken")
        return rep
    # each spin: frames from the start to the decision, pressed or not
    by_f = {r["f"]: r for r in sel}
    lengths, stopped_ok, stopped_bad, rolled, repeats = [], 0, [], [], 0
    for sp in spins:
        f = sp["f"]
        rs = [by_f[g] for g in range(f, f + 130) if g in by_f]
        dec = next((r for r in decs if f <= r["f"] < f + 130), None)
        pressed = next((r for r in rs if r["btn"] and r["timer"] > 1), None)
        first = rs[0] if rs else None
        if first:
            rolled.append(first["last"])
            if first["last"] == sp["last"]:
                repeats += 1
        if dec is None:
            continue
        if pressed:
            shown = (pressed["timer"] // 3) % 3
            (stopped_ok := stopped_ok + 1) if dec["slot"] == shown else stopped_bad.append((shown, dec["slot"]))
        else:
            lengths.append(dec["f"] - f)
    rep.agree("without a press the spin lasts 120 frames", lengths and set(lengths) == {120},
              "frames from the box to the item: %s" % sorted(set(lengths)))
    rep.agree("the item button stops on the slot shown", not stopped_bad and stopped_ok > 0,
              "%d stopped by the button on the shown slot%s" % (stopped_ok, ", wrong: %s" % stopped_bad if stopped_bad else ""))
    rep.agree("a rolled slot is never the last one", repeats == 0,
              "%d spins, rolled slots %s; same as the last: %d" % (len(spins), rolled, repeats))
    items = sorted({tuple(r["items"][i]["itemId"] for i in range(3)) for r in spins if r.get("items")})
    rep.add("three choices", "measured", "slot items: %s" % items)
    return rep


def check_cpu_items(args):
    """cpu_karts.md, Items: an item box gives a computer kart the next item
    of its list (GetItemList), in turn from a cursor shared by all karts
    (ReplayRandCursor_Advance), whatever its rank."""
    rep = Report("cpu_karts.md")
    adv = {"name": "adv", "loc": "ReplayRandCursor_Advance", "vals": {"cursor": "g_replayRandCursor", "count": "count",
                                                                     "list": "(int)items"}, "callers": 1}
    pend = {"name": "pend", "loc": "clEnemyThink::SetPendingItem", "vals": {"item": "item", "me": "(unsigned long)this",
                                                                           "thinks": "g_enemyThinks"}}
    lists = {"name": "lists", "loc": "clEnemyThinkBoxGrandPrix::UpdateKart", "cond": "kart == 0 && $once == 0",
             "exec": ["set $once = 1"],
             "vals": {"ids": "g_clEnemyParam->itemListIds", "tables": "(int)g_aiItemLists"}}
    rank = {"name": "rank", "loc": "clEnemyThinkBoxGrandPrix::UpdateKart", "cond": "g_enemyThinks[kart]->itemBoxHit",
            "vals": {"kart": "kart"}}
    run = Run(args, "cpu_items", [MENU_PROBE, adv, pend, lists, rank], env=None)
    try:
        run.mailbox("set $once = 0")
        run.to_race()
        race_to_end(run)
    finally:
        run.stop()
    advs = [r for r in run.records("adv") if r["callers"] and "UpdateKart" in (r["callers"][0] or "")]
    pends = [r for r in run.records("pend") if r["item"] != 0]
    if not advs:
        rep.unseen("the computer karts' items", "no box hit by a computer kart")
        return rep
    # the cursor goes up by one per draw, whichever kart draws
    cur = [a["cursor"] for a in advs]
    steps = {b - a for a, b in zip(cur, cur[1:])}
    rep.agree("one shared cursor, one step per draw", steps <= {1},
              "%d draws, cursor %d..%d, steps %s" % (len(advs), cur[0], cur[-1], sorted(steps)))
    # the item is list[cursor % count]
    bad, ok, seen = [], 0, {}
    for a, p in zip(advs, pends):
        kart = p["thinks"].index(p["me"]) if p["me"] in p["thinks"] else None
        idx = a["cursor"] % a["count"]
        seen.setdefault(kart, []).append((idx, p["item"]))
    for kart, xs in sorted(seen.items(), key=lambda x: (x[0] is None, x[0])):
        by_idx = {}
        for idx, item in xs:
            by_idx.setdefault(idx, set()).add(item)
        consistent = all(len(v) == 1 for v in by_idx.values())
        ok += consistent
        if not consistent:
            bad.append(kart)
    lst = run.records("lists", race_only=False)
    rep.add("lists by kart", "measured", "itemListIds %s" % (lst[0]["ids"] if lst else "?"))
    rep.agree("the item is the list's entry at cursor % length (the same index always gives the same item)",
              not bad, "karts %s; per kart (index: item): %s" %
              (sorted(k for k in seen if k is not None), {k: sorted(set(v)) for k, v in seen.items()}))
    return rep


HIT_VALS = {"dmg": "(unsigned long)this->stateBlock.ptr_->damage.ptr_->active", "phys": "this->physicsOn",
            "l0": "this->effectTable.ptr_->lanes[0].itemId", "t0": "this->effectTable.ptr_->lanes[0].timer",
            "l1": "this->effectTable.ptr_->lanes[1].itemId", "t1": "this->effectTable.ptr_->lanes[1].timer",
            "guard": "this->effectTable.ptr_->hitGuardFrames", "boost": "this->boost.ptr_->level",
            "mask": "(unsigned int)this->driver.ptr_->itemBus->mask"}
BODY_ITEMS = ["ITEM_MIDORI_KOURA", "ITEM_HAMMER_M", "ITEM_BANANA", "ITEM_JUMBO_BANANA", "ITEM_DENGEKI_STICK",
              "ITEM_BOMB_EXPLOSION", "ITEM_TATUMAKI_HIT", "ITEM_BOSS_GARAGA"]
EFFECT_ITEMS = ["ITEM_TERESA", "ITEM_GABYOU", "ITEM_TARAI", "ITEM_GENKAKU_KINOKO", "ITEM_HIGH_BEAM_HIT",
                "ITEM_RAKUGAKI_PEN", "ITEM_DASH_KINOKO"]


def idle(r):
    return r and r["dmg"] == 0 and r["l0"] < 0 and r["l1"] < 0 and r["icd"] == 0 and r["guard"] <= 0 and r["boost"] == 0


def wait_for(run, pred, limit=120):
    end = time.time() + limit
    while time.time() < end:
        r = latest(run, "car")
        if pred(r):
            return r
        time.sleep(0.05)
    return None


def check_hits(args):
    """item_hits.md: an item stops the kart (body damage) or starts a timed
    effect of its table row; 45 frames of cooldown after body damage; a
    drifting kart's shield blocks it; a coin is lost."""
    rep = Report("item_hits.md")
    p = car_probe(HIT_VALS)
    p["exec"] = ["set var this->driver.ptr_->coins = (this->driver.ptr_->coins < 5 ? 10 : this->driver.ptr_->coins)"]
    run = Run(args, "hits", [MENU_PROBE, p, LOSE_PROBE])
    plan = []
    try:
        run.to_race()  # a GP race: time attack has no item effects set up (clRubStar)
        run.wait_race_started()
        run.send("autodrive on plain", "clock hold", "wait 300")
        for item in BODY_ITEMS + EFFECT_ITEMS:
            if not wait_for(run, idle, 120):
                rep.unseen(item, "the kart did not come back to its plain state")
                continue
            run.send("wait 30")
            run.mailbox("bh-inject " + item)
            run.mailbox_done()
            plan.append(item)
            time.sleep(0.3)
        # the cooldown after body damage: once more while it runs, once after
        wait_for(run, idle, 120)
        run.mailbox("bh-inject ITEM_MIDORI_KOURA",
                    "when ((clCarObject *)this)->stateBlock.ptr_->damage.ptr_->active == 0 && ((clCarObject *)this)->itemHitCooldown == 30 ; bh-inject ITEM_BANANA",
                    "when ((clCarObject *)this)->stateBlock.ptr_->damage.ptr_->active == 0 && ((clCarObject *)this)->itemHitCooldown == 0 ; bh-inject ITEM_BANANA")
        run.mailbox_done()
        wait_for(run, idle, 120)
        # a drift's shield
        run.send("wait 60", "autodrive off", "accel 1", "steer 0.6", "wait 20", "brake 1", "wait 3", "brake 0")
        run.mailbox("when ((clCarObject *)this)->drifting == 1 ; bh-inject ITEM_BANANA")
        run.send("wait 120", "steer 0", "autodrive on plain", "wait 120")
    finally:
        run.stop()
    recs = per_frame(run.records("car"))
    by_f = {r["f"]: r for r in recs}
    injects = run.records("inject")
    losses = [r["f"] for r in run.records("lose")]
    rows = []
    for inj in injects[:len(plan)]:
        f = inj["f"]
        before = by_f.get(f)
        after = [by_f[g] for g in range(f + 1, f + 2400) if g in by_f]
        v0 = math.hypot(before["vx"], before["vz"]) if before else 0
        dmg = 0
        for r in after:
            if r["dmg"] == 0:
                break
            dmg += 1
        lane = None
        for r in after[:2]:
            if r["l0"] >= 0 or r["l1"] >= 0:
                lane = r
                break
        lane_len = 0
        if lane is not None:
            lid = lane["l0"] if lane["l0"] >= 0 else lane["l1"]
            for r in after:
                if lid not in (r["l0"], r["l1"]):
                    break
                lane_len += 1
        speeds = [math.hypot(r["vx"], r["vz"]) for r in after]
        low = min(speeds[:max(dmg, 30)]) if speeds else 0
        back = next((i + 1 for i, v in enumerate(speeds) if i >= dmg and v >= 0.9 * v0), None)
        coin = any(f - 1 <= x <= f + 1 for x in losses)
        icd = after[0]["icd"] if after else None
        boost = next((r["boost"] for r in after[:3] if r["boost"]), 0)
        rows.append((inj["item"], inj["result"], dmg, lane_len, v0, low, back, coin, icd, boost))
        what = ("body damage %d frames (%.1f s), lowest speed %.1f of %.1f, back to 90 %% after %s frames, item cooldown %s"
                % (dmg, dmg / 60, low, v0, back, icd)) if dmg else (
               "effect lane %d frames (%.1f s), speed low %.1f of %.1f" % (lane_len, lane_len / 60, low, v0)) if lane_len else (
               "boost level %d" % boost if boost else "no effect seen")
        if inj["item"] == "ITEM_DASH_KINOKO":
            rep.agree("the dash mushroom only boosts (SPEEDCLASS_DASH), no coin lost", boost == 5 and not coin and not lane_len,
                      what + (", coin lost" if coin else ", no coin lost"))
            continue
        rep.add(inj["item"], "measured" if inj["result"] else "NOT TAKEN", what + (", coin lost" if coin else ", no coin lost"))
    extra = injects[len(plan):]
    if len(extra) >= 3:
        rep.agree("no item hit while the 45 frames of cooldown after body damage run", extra[1]["result"] == 0 and extra[2]["result"] == 1,
                  "banana 15 frames into the cooldown: %s; after it: %s" %
                  ("taken" if extra[1]["result"] else "refused", "taken" if extra[2]["result"] else "refused"))
    else:
        rep.unseen("cooldown after body damage", "%d of 3 hits made" % len(extra))
    if len(extra) >= 4:
        f = extra[3]["f"]
        coin = any(f - 1 <= x <= f + 1 for x in losses)
        rep.agree("a drifting kart's shield blocks the hit, no coin lost", extra[3]["result"] == 0 and not coin,
                  "banana while drifting: %s, %s" % ("taken" if extra[3]["result"] else "refused", "coin lost" if coin else "no coin lost"))
    else:
        rep.unseen("the drift's shield", "no hit made while drifting")
    return rep


def check_cpu(args):
    """cpu_karts.md, Speed range: catching up adds 4.2 per waypoint past
    followDistance and lasts 240 frames, holding back -2.4 per waypoint for
    120; the bonus counts on the first frame only; the speed range moves
    toward its target by the tuning's accelRate."""
    rep = Report("cpu_karts.md")
    f_tbx = "src/game/clEnemyThinkBox.cpp"
    setline = line_after(f_tbx, "void clEnemyThinkBoxGrandPrix::CalcTargetSpeed", "        ctrl->SetSpeed(min, max);")
    rng = {"name": "range", "loc": "clEnemyThinkBox.cpp:%d" % setline,
           "vals": {"kart": "kart", "min": "min", "max": "max", "pace": "record->paceState", "timer": "record->paceTimer",
                    "wp": "record->waypoint", "follow": "this->followDistance", "rank": "record->driver->rank"}}
    catch = {"name": "catch", "loc": "clEnemyThinkBoxGrandPrix::CatchUpBonus",
             "vals": {"state": "record->paceState", "wp": "record->waypoint", "owp": "other->waypoint",
                      "follow": "this->followDistance", "kart": "record - g_aiPairRecords"}}
    hold = dict(catch, name="hold", loc="clEnemyThinkBoxGrandPrix::HoldBackBonus")
    ai = {"name": "ai", "loc": "clEnemyRunInterface::AccelInterpolate",
          "vals": {"k": "this->kartId", "cmin": "this->minimumSpeed", "cmax": "this->maximumSpeed", "rmin": "minSpeed", "rmax": "maxSpeed"}}
    um = {"name": "um", "loc": "clEnemyRunInterface::UpdateMovement", "cond": "this->path.ptr_ != 0",
          "vals": {"k": "this->kartId", "cmin": "this->minimumSpeed", "cmax": "this->maximumSpeed",
                   "vx": "this->velocity.x", "vz": "this->velocity.z"}}
    run = Run(args, "cpu", [MENU_PROBE, rng, catch, hold, ai, um])
    try:
        run.to_race()
        race_to_end(run, limit=300)
    finally:
        run.stop()
    ranges = run.records("range")
    by = {}
    for r in ranges:
        by.setdefault(r["kart"], {})[r["f"]] = r
    # catch-up and hold-back starts: the bonus on that frame, the state's length
    rows = {"catch": [], "hold": []}
    for kind, per, length in (("catch", 4.2, 240), ("hold", -2.4, 120)):
        for c in run.records(kind):
            if c["state"] != 0:
                continue
            k, f = c["kart"], c["f"]
            want = abs(per * (abs(c["wp"] - c["owp"]) - c["follow"])) * (1 if per > 0 else -1)
            cur, prev, nxt = by.get(k, {}).get(f), by.get(k, {}).get(f - 1), by.get(k, {}).get(f + 1)
            if not (cur and prev and nxt):
                continue
            # the range changes by the bonus on the first frame only; the
            # rest of the range moves a little from frame to frame
            back = cur["max"] - nxt["max"]
            frames = 0
            g = f + 1
            while g in by[k] and by[k][g]["pace"] == cur["pace"] and g - f < 2000:
                frames += by[k][g]["rank"] > 0  # the timer stands while the kart leads
                g += 1
            rows[kind].append((k, round(want, 2), round(cur["max"] - prev["max"], 2), round(back, 2), frames + 1))
    for kind, label, length in (("catch", "catching up: +4.2 per waypoint past followDistance, 240 frames", 240),
                                ("hold", "holding back: -2.4 per waypoint, 120 frames", 120)):
        xs = rows[kind]
        if not xs:
            rep.unseen(label, "not started in this race")
            continue
        # another bonus can change on the same frame now and then
        ok = sum(abs(w - j) < 0.6 and abs(w - b) < 0.6 for _, w, j, b, _ in xs) >= 0.9 * len(xs)
        lens = sorted({n for *_, n in xs})
        rep.agree(label + " (counted while the kart is not first)", ok and lens and max(lens) <= length,
                  "%d starts; (bonus by the rule, range change into the first frame, out of it): %s; state lasted %s frames" %
                  (len(xs), [(w, j, b) for _, w, j, b, _ in xs[:6]], lens))
    # accelRate: the step of the speed range per frame
    ais, ums = run.records("ai"), run.records("um")
    first, second = [], []
    um_by = {(r["f"], r["k"]): r for r in ums}
    ai_by = {(r["f"], r["k"]): r for r in ais}
    for (f, k), a in ai_by.items():
        u = um_by.get((f, k))
        n = ai_by.get((f + 1, k))
        if u and abs(a["rmax"] - a["cmax"]) > 3:
            first.append(round(u["cmax"] - a["cmax"], 3))
            if n:
                second.append(round(n["cmax"] - u["cmax"], 3))
    big1 = sorted({x for x in first if abs(x) > 0.01})
    big2 = sorted({x for x in second if abs(x) > 0.01})
    rep.add("the speed range moves by the tuning's accelRate a frame", "measured",
            "far from its target, the top of the range moved %s in AccelInterpolate and then %s more in UpdateMovement "
            "(the same step twice a frame)" % (big1[:6], big2[:6]))
    return rep


def plain_copy(args, k, env):
    """A second copy of the game without gdb, for linked races."""
    work = os.path.join(args.work, "copy%d" % (k + 1))
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    e = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(args.control + k),
             MKGP2PC_CARD="0", SDL_AUDIODRIVER="dummy")
    e.update(env)
    proc = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=e, stdout=open(os.path.join(work, "log.txt"), "w"),
                            stderr=subprocess.STDOUT, start_new_session=True)
    for _ in range(600):
        try:
            return proc, Control(port=args.control + k, timeout=900.0)
        except Exception:
            time.sleep(0.5)
    raise RuntimeError("the second copy did not answer")


def check_versus(args):
    """kart_driving.md / cpu_karts.md: the versus catch-up of a human kart
    behind the leading human: +0.625 at a gap of 1, up to +1.25 at 3, held
    120 frames after it caught up, then -0.05."""
    rep = Report("kart_driving.md")
    link = {"MKGP2PC_LINK_MODE": "network", "MKGP2PC_HZ": "60", "MKGP2PC_LINK_PORT": str(args.control + 300)}
    cu = {"name": "catchup", "loc": "car.cpp:%d" % line_of("src/game/car.cpp", "        bonus += catchUpBonus;"),
          "vals": {"gap": "this->driver.ptr_->gapToLeader", "after": "catchUpFrames", "add": "catchUpBonus",
                   "wd": "this->movement.ptr_->wallDamping", "player": "this->isPlayer"}}
    p = car_probe({"rank": "this->driver.ptr_->rank"})
    p["exec"] = ["set var this->driver.ptr_->coins = 0"]
    run = Run(args, "versus", [MENU_PROBE, p, cu], env=link)
    proc, other = plain_copy(args, 1, link)
    try:
        for c in (run.c, other):
            c.send("wait 600")
            c.send("coin")
        end = time.time() + 300
        while time.time() < end:
            a, b = run.status(), dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(other.send("status")[1])))
            if a.get("flow") == "4" and b.get("flow") == "4":
                run.race_from = int(a["retrace"])
                break
            for c in (run.c, other):
                c.send("press item 4")
            run.send("wait 40")
        run.wait_race_started()
        other.send("autodrive on plain")
        run.send("wait 400", "autodrive on plain")  # this copy's kart starts late: behind the other human
        end = time.time() + 400
        while time.time() < end and not race_ended(run):
            time.sleep(2)
    finally:
        run.stop()
        try:
            other.send("quit")
        except Exception:
            pass
        os.killpg(proc.pid, 9)
    cus = [r for r in run.records("catchup") if r.get("player") == 1]
    if not cus:
        rep.unseen("versus catch-up", "KartMovement_UpdateCatchUp was not called")
        return rep
    seen = {}
    for c in cus:
        key = "gap %d" % min(c["gap"], 3) if c["gap"] > 0 else ("held" if c["add"] > 0 else "caught up")
        seen.setdefault(key, set()).add(round(c["add"], 4))
    want = {"gap 1": {0.625}, "gap 2": {0.9375}, "gap 3": {1.25}, "held": {0.625}, "caught up": {-0.05}}
    rep.agree("bonus by the gap to the leading human: 0.625 at 1, 0.9375 at 2, 1.25 at 3 or more; 0.625 while "
              "held, then -0.05", bool(seen) and all(seen[k] <= want[k] for k in seen),
              "; ".join("%s: %s" % (k, sorted(v)) for k, v in sorted(seen.items())))
    held, n = [], 0
    for c in cus:
        if c["gap"] <= 0 and c["after"] >= 0 and c["add"] > 0:
            n += 1
        elif n:
            held.append(n)
            n = 0
    rep.agree("held 120 frames after catching up (unless it falls behind again)", bool(held) and max(held) <= 120
              and 120 in held, "frames held: %s" % held[:12])
    wd = {}
    for c in cus:
        wd.setdefault("behind or held" if c["add"] > 0 else "ahead", set()).add(round(c["wd"], 2))
    rep.agree("wall slowdown 1.0 while behind or held, 0.7 otherwise",
              wd.get("behind or held", {1.0}) == {1.0} and wd.get("ahead", {0.7}) == {0.7},
              "; ".join("%s: %s" % (k, sorted(v)) for k, v in wd.items()))
    return rep


def link_race(args, name, hz, probes, then=None, extra=None):
    """Two linked copies under gdb through the menus to a race on autodrive;
    hz is each copy's frame rate (MKGP2PC_HZ); then(runs) is what to do in
    the race (default: a minute of it); extra adds to both copies' environment.
    Returns the runs."""
    runs = []
    try:
        for k in range(2):
            env = {"MKGP2PC_LINK_MODE": "network", "MKGP2PC_HZ": str(hz[k]), "MKGP2PC_LINK_PORT": str(args.control + 310),
                   "MKGP2PC_LINK_PACE": "0", **(extra or {})}  # the arcade program's waiting rule, not the port's
            runs.append(Run(args, "%s%d" % (name, k + 1), probes, env=env, port_offset=k))
            time.sleep(3)  # the first one up becomes cabinet 1, the host
        for r in runs:
            r.send("wait 600", "coin")
        end = time.time() + 400
        while time.time() < end:
            st = [r.status() for r in runs]
            if all(d.get("flow") == "4" for d in st):
                for r, d in zip(runs, st):
                    r.race_from = int(d["retrace"])
                break
            for r in runs:
                r.send("press item 4")
            time.sleep(0.7)
        for r in runs:
            r.wait_race_started(300)
            r.send("autodrive on plain")
        (then or (lambda runs: time.sleep(60)))(runs)
    finally:
        for r in runs:
            r.stop()
    return runs


def check_link(args):
    """link_versus.md: in a linked race the host waits (at most 4 frames)
    while a cabinet is 2 or more inputs behind (the arcade rule:
    MKGP2PC_LINK_PACE=0); a client waits for the host only while its ring
    is empty, and otherwise runs the newest frame again. Two linked copies
    under gdb, one of them run slower (MKGP2PC_HZ 30 against 60)."""
    rep = Report("link_versus.md")
    f = "src/game/clGameBattle.cpp"
    host = {"name": "hostwait", "loc": "clGameBattle.cpp:%d" % line_after(f, "        /* host: wait (at most 4 frames)",
                                                                          "            if (++waits > 4) {"),
            "vals": {"lag": "lag", "waits": "waits"}}
    client = {"name": "clientwait", "loc": "clGameBattle.cpp:%d" % line_after(f, "        /* client: wait for the host's frame */",
                                                                              "            if (g_pcbLinkError == 1) {"),
              "vals": {"got": "got"}}
    frame = {"name": "frame", "loc": "clGameBattle.cpp:%d" % line_after(f, "int clGameBattle::Update()",
                                                                       "    RaceVoice_PlaySyncRecvVoice();"),
             "vals": {"host": "g_isCommHost", "rd": "g_ringReadIdx", "wr": "g_ringWriteIdx"}}
    for slow in (1, 0):  # the client slow, then the host slow
        hz = [60, 60]
        hz[slow] = 30
        runs = link_race(args, "link-slow%d-" % (slow + 1), hz, [MENU_PROBE, host, client, frame])
        for r, rate in zip(runs, hz):
            frames = r.records("frame")
            if not frames:
                rep.unseen("%s (%d Hz)" % (r.name, rate), "no race frame seen")
                continue
            fs = [x["f"] for x in frames]
            if frames[0]["host"] == 1:
                if slow == 0:
                    continue
                hits = r.records("hostwait")
                spans, j = [], 0
                for a, b in zip(fs, fs[1:]):
                    n = 0
                    while j < len(hits) and hits[j]["f"] < b:
                        n += hits[j]["f"] >= a
                        j += 1
                    spans.append(n)
                rep.agree("host at %d Hz, client at 30 Hz: the host waits, at most 4 frames a step" % rate,
                          bool(spans) and 0 < max(spans) <= 5,
                          "%d race frames, %d with a wait, at most %d passes of the wait loop in one (the 5th gives up); lags %s"
                          % (len(frames), sum(1 for x in spans if x), max(spans or [0]), sorted({w["lag"] for w in hits})))
            else:
                if slow == 1:
                    continue
                ws = r.records("clientwait")
                again = sum(1 for a, b in zip(frames, frames[1:]) if a["rd"] == b["rd"])
                rep.agree("client at %d Hz, host at 30 Hz: no wait once frames came; the newest frame is run again" % rate,
                          not ws and again > 0,
                          "%d race frames, %d passes of the wait loop, %d frames ran the same ring entry as the frame before; "
                          "entries queued (write - read) %s" % (len(frames), len(ws), again,
                                                                sorted({(x["wr"] - x["rd"]) % 64 for x in frames})))
    return rep


FLOW_NAMES = {2: "title", 6: "figure", 7: "entry", 9: "card", 11: "class", 13: "chara", 15: "kart", 19: "camera",
              21: "cup", 23: "course", 25: "course BT", 27: "round", 33: "item", 34: "roulette", 37: "GP please",
              38: "TA please", 39: "BT please", 42: "finished", 48: "figure BT", 49: "entry BT"}


def flow_probe():
    return {"name": "flow", "loc": "clFlow.cpp:%d" % line_after("src/game/clFlow.cpp", "int clFlow::Update()",
                                                              "    OpenChild(next);"),
            "cond": "next != -1", "vals": {"next": "next"}}


def flow_steps(run):
    return [FLOW_NAMES.get(r["next"], r["next"]) for r in run.records("flow", race_only=False)]


def check_flow(args):
    """screen_flow.md: the menu steps of GP and time attack without a card,
    and where the next menus start after the race (no continue)."""
    rep = Report("screen_flow.md")
    want = {"GP": ["card", "class", "chara", "camera", "cup", "round", "GP please", "finished"],
            "TA": ["card", "class", "chara", "camera", "course", "TA please", "finished"]}
    for mode, presses in (("GP", None), ("TA", TA_PRESSES)):
        run = Run(args, "flow-" + mode.lower(), [flow_probe()])
        try:
            run.to_race(presses=presses)
            run.wait_race_started()
            run.send("autodrive on plain")
            wait_race_end(run, 900)
            end = time.time() + 400
            while time.time() < end and run.status().get("flow") != "3":  # 3: the menus again
                run.send("press item 4", "wait 60")
            run.send("wait 300")
        finally:
            run.stop()
        steps = flow_steps(run)
        before = steps.index("finished") + 1 if "finished" in steps else len(steps)
        rep.agree("%s without a card: %s" % (mode, " > ".join(want[mode])), steps[:before] == want[mode],
                  " > ".join(map(str, steps[:before])))
        rep.agree("%s, no continue: the next menus open on the title" % mode, steps[before:before + 1] in ([], ["title"]),
                  "after the race: %s" % (" > ".join(map(str, steps[before:])) or "no step opened: the new clFlow starts on the title"))
    return rep


def check_course(args):
    """course_features.md: item boxes break within 15 and the breaker waits
    60 frames; a dash zone's auto run (Rainbow cup, GP) ends when the kart
    leaves the zone."""
    rep = Report("course_features.md")
    f_box = "src/game/clItemBoxManager.cpp"
    box = {"name": "box", "loc": "clItemBoxManager.cpp:%d" % line_of(f_box, "                    responder->PickUp(&x, &y, &z);"),
           "vals": {"d2": "d.x*d.x+d.y*d.y+d.z*d.z", "resp": "(unsigned long)responder", "cd": "responder->cooldown"}}
    near = {"name": "near", "loc": "clItemBoxManager.cpp:%d" % line_of(f_box, "                if (box->IsPickedUp() == 1) {"),
            "vals": {"d2": "d.x*d.x+d.y*d.y+d.z*d.z", "resp": "(unsigned long)responder", "cd": "responder->cooldown",
                     "picked": "(int)box->IsPickedUp()"}, "quiet": False}
    ar = {"name": "autorun", "loc": "car.cpp:%d" % line_after("src/game/car.cpp", "void clCarObject::ProcessWarp()",
                                                            "    if (dash == WARPRUN_DRIVING) {"),
          "cond": PLAYER, "vals": {"dash": "dash", "zone": "this->autoRun.ptr_->zone", "timer": "this->autoRun.ptr_->timer",
                                  "inzone": "this->inWarpZone", "vx": "this->autoRun.ptr_->vel.x",
                                  "vz": "this->autoRun.ptr_->vel.z", "yaw": "this->movement.ptr_->yaw",
                                  "exit": "this->autoRun.ptr_->yawTarget"}}
    run = Run(args, "course", [MENU_PROBE, car_probe(), box, near, ar])
    try:
        run.to_race({"g_cupId": 6})
        race_to_end(run, 900)
    finally:
        run.stop()
    boxes = run.records("box", race_only=True)
    if boxes:
        d = [r["d2"] ** 0.5 for r in boxes]
        rep.agree("a kart within 15 of a box breaks it", max(d) < 15.0,
                  "%d boxes broken, at %.1f to %.1f" % (len(boxes), min(d), max(d)))
        last, gaps = {}, []
        for r in boxes:
            if r["resp"] in last:
                gaps.append(r["f"] - last[r["resp"]])
            last[r["resp"]] = r["f"]
        refused = [r for r in run.records("near", race_only=True) if r["cd"] > 0 and r["picked"] != 1]
        # the breakpoint on the PickUp line lands after the call: cooldown reads 60 there
        rep.agree("then that kart waits 60 frames before it breaks another", all(r["cd"] in (0, 60) for r in boxes)
                  and (not gaps or min(gaps) >= 60), "shortest gap between one kart's boxes %s frames; %d times "
                  "a waiting kart passed a box (cooldown %s left)" % (min(gaps) if gaps else "-", len(refused),
                                                                      sorted({r["cd"] for r in refused})[:8]))
    else:
        rep.unseen("item boxes", "no box was broken")
    ars = [r for r in run.records("autorun", race_only=True)]
    runs, cur = [], None
    for r in ars:
        if r["dash"] == 1:
            if cur is None:
                cur = {"from": r["f"], "frames": 0, "inzone": 0, "v": []}
            cur["frames"] += 1
            cur["inzone"] += r["inzone"]
            cur["v"].append(round((r["vx"] ** 2 + r["vz"] ** 2) ** 0.5, 1))
        elif cur is not None:
            runs.append(cur)
            cur = None
    if runs:
        rep.agree("a dash zone's auto run lasts while the kart is in the zone (the 5 s timer is set again each frame there)",
                  all(x["frames"] == x["inzone"] for x in runs),
                  "; ".join("%d frames, %d of them in the zone, speed %s..%s" % (x["frames"], x["inzone"], x["v"][0],
                                                                                 max(x["v"])) for x in runs[:6]))
    else:
        rep.unseen("auto run", "the kart drove through no dash zone (%d probe hits)" % len(ars))
    return rep


def check_camera(args):
    """camera.md: the intro is three shots of the course, 120 frames each,
    each fading in over its first 20 frames and out over its last 20. Time
    attack builds the player's camera with isPlayer 0 (clGameTimeAttack), so
    it has no intro."""
    rep = Report("camera.md")
    f = "src/game/playcamera.cpp"
    cam = {"name": "cam", "loc": "playcamera.cpp:%d" % line_after(f, "void clPlayCamera::Tick(", "            FadeAtCut(shotFrame);"),
           "vals": {"t": "t", "idx": "idx", "sf": "shotFrame", "black": "this->blackAlpha", "left": "this->introLeft"}}
    for mode, presses in (("GP", None), ("TA", TA_PRESSES)):
        run = Run(args, "camera-" + mode.lower(), [MENU_PROBE, cam])
        try:
            run.to_race(presses=presses)
            run.wait_race_started()
            run.send("wait 120")
        finally:
            run.stop()
        rs = []
        for r in run.records("cam", race_only=False):  # the intro starts before the tool sees the race
            if rs and r["f"] != rs[-1]["f"] + 1:
                rs = []
            rs.append(r)
        if rs and rs[-1]["f"] < run.race_from - 600:
            rs = []  # the attract demo's
        if mode == "TA":
            rep.agree("TA: no intro (the camera is made with isPlayer 0)", not rs, "%d intro frames" % len(rs))
            continue
        shots = {}
        for r in rs:
            shots[r["idx"]] = shots.get(r["idx"], 0) + 1
        rep.agree("%s: three shots of 120 frames" % mode, len(shots) == 3 and all(abs(n - 120) <= 1 for n in shots.values()),
                  "%d intro frames; frames per shot %s" % (len(rs), [shots[k] for k in sorted(shots)]))
        fade_in = next((r["sf"] for r in rs if r["idx"] == 0 and r["black"] <= 0.0), None)
        end_black = [r["black"] for r in rs if r["sf"] == 119]
        rep.agree("%s: each shot fades in over 20 frames and out over its last 20" % mode, fade_in is not None and 19 <= fade_in <= 21,
                  "black reaches 0 on frame %s of the shot; black on a shot's last frame %s (it starts darkening after frame 100, "
                  "0.05 a frame)" % (fade_in, end_black))
    return rep


CHALLENGE_LIMITS = {9: (20, 15), 10: (35, 30), 11: (30, 25), 12: (45, 40), 13: (35, 32), 14: (120, 120), 15: (60, 50),
                    16: (30, 30)}  # 50cc, front / URA


def check_challenges(args):
    """challenges.md: the time limit of each challenge game (50cc, no card:
    the clock the control port shows when the game starts) and whether the
    kart loses coins there (coins given to the kart, then into the walls:
    the coin count only drops when the course has coins to take back)."""
    rep = Report("challenges.md")
    p = car_probe({"lc": "this->losesCoins", "rows": "g_coinRowCount"})
    p["exec"] = ["set var this->driver.ptr_->coins = (this->driver.ptr_->coins < 5 ? 10 : this->driver.ptr_->coins)"]
    names = {9: "MR", 10: "DK", 11: "WC", 12: "PC", 13: "KP", 14: "RB", 15: "YI", 16: "DN"}
    for cup in sorted(names):
        run = Run(args, "challenge-%s" % names[cup].lower(), [MENU_PROBE, p, LOSE_PROBE])
        clock, began, ended = None, None, None
        try:
            run.to_race({"g_cupId": cup, "g_ccClass": 0})
            end = time.time() + 400
            while time.time() < end:
                d = run.status()
                if d.get("flow") == "15":  # the challenge game (control.c's nav state)
                    if clock is None:
                        clock, began = float(d.get("time", 0)), int(d["retrace"])
                        run.send("accel 1", "steer 1")
                elif clock is not None:
                    ended = int(d["retrace"])
                    break
                else:
                    run.send("press item 4")
                time.sleep(0.3)
        finally:
            run.stop()
        want = CHALLENGE_LIMITS[cup][0]
        rep.agree("%s: time limit %d s at 50cc" % (names[cup], want), clock is not None and want - 1 < clock <= want,
                  "clock %s when the game began; game ran %s frames" % (clock, ended - began if ended and began else "?"))
        recs = [r for r in run.records("car", race_only=False) if began and r["f"] >= began]
        calls = [r for r in run.records("lose", race_only=False) if began and r["f"] >= began and r.get("coins", 0) > 0]
        drops = sum(1 for a, b in zip(recs, recs[1:]) if b["coins"] < a["coins"] and b["coins"] > 0)
        rep.add("%s: coins lost in the game" % names[cup], "measured",
                "losesCoins %s, coin rows on the course %s; %d hit(s) or bump(s) asked for a coin (%s), %d coin(s) "
                "actually lost" % (sorted({r.get("lc") for r in recs}), sorted({r.get("rows") for r in recs}), len(calls),
                   ", ".join(sorted({c for r in calls for c in r.get("callers", [])})), drops))
    return rep


def check_testmode(args):
    """test_mode_settings.md: the boot sets the system and game volume to
    GAME x 128 / 15 and the attract volume to ATTRACT x 128 / 15 (defaults
    12 and 8 on a fresh backup)."""
    rep = Report("test_mode_settings.md")
    vol = {"name": "boot", "loc": "BootDispatcher.cpp:%d" % line_of("src/game/BootDispatcher.cpp",
                                                                   "    clSound::setSystemVolume((g_backupData.sound.volume << 7) / 15);"),
           "vals": {"volume": "g_backupData.sound.volume", "attract": "g_backupData.sound.attractVolume"}}
    names = ("setSystemVolume", "setGameVolume", "setAttractVolume")
    sets = [{"name": n, "loc": "clSound::" + n, "vals": {"v": "volume"}} for n in names]
    run = Run(args, "testmode", [vol] + sets)
    try:
        run.send("wait 600")
    finally:
        run.stop()
    b = run.records("boot", race_only=False)
    if not b:
        rep.unseen("boot volumes", "the boot did not reach the volume lines")
        return rep
    v, a = b[0]["volume"], b[0]["attract"]
    got = {n: [r["v"] for r in run.records(n, race_only=False) if r["f"] >= b[0]["f"]][:1] for n in names}
    rep.agree("boot: system and game volume = GAME x 128 / 15, attract = ATTRACT x 128 / 15",
              got["setSystemVolume"] == got["setGameVolume"] == [(v << 7) // 15] and got["setAttractVolume"] == [(a << 7) // 15],
              "GAME %d, ATTRACT %d: set %s" % (v, a, got))
    return rep


VOICE_NAMES = {1: "HOP", 2: "DRIFT_SHIELD", 3: "SLIP", 4: "GOAL_MAMETCH", 5: "BOOST", 6: "ROCKET_START",
               7: "OVERTAKE_1", 8: "OVERTAKE_2", 9: "ITEM", 11: "HIT_RIVAL", 12: "TROUBLE", 13: "SHELL_HIT",
               14: "ITEM_HIT", 15: "BLOWN_UP", 16: "CRUSHED", 17: "BUMP", 18: "WARP", 19: "WIN"}
VOICE_WANT = {"ITEM_BANANA": "SLIP", "ITEM_MIDORI_KOURA": "SHELL_HIT", "ITEM_BOMB_EXPLOSION": "BLOWN_UP",
              "ITEM_TATUMAKI_HIT": "BLOWN_UP", "ITEM_TARAI": "CRUSHED", "ITEM_HIGH_BEAM_HIT": None,
              "ITEM_DASH_KINOKO": "BOOST", "ITEM_HAMMER_M": "ITEM_HIT", "ITEM_GABYOU": "TROUBLE"}


def check_voices(args):
    """voices.md: which character line plays for which event (the player's
    kart); OVERTAKE never plays."""
    rep = Report("voices.md")
    voice = {"name": "voice", "loc": "KartAudioChannel::PlayVoice", "cond": "this == g_carObjects[0]->audio.ptr_",
             "vals": {"line": "line"}, "callers": 1}
    anyv = {"name": "anyvoice", "loc": "KartAudioChannel::PlayVoice", "vals": {"line": "line"}}
    p = car_probe(HIT_VALS)
    p["exec"] = ["set var this->driver.ptr_->coins = (this->driver.ptr_->coins < 5 ? 10 : this->driver.ptr_->coins)"]
    run = Run(args, "voices", [MENU_PROBE, p, voice, anyv])
    events = []
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain", "wait 300")
        for item in VOICE_WANT:
            wait_for(run, idle, 120)
            run.send("wait 30")
            run.mailbox("bh-inject " + item)
            run.mailbox_done()
            time.sleep(0.2)
        wait_for(run, idle, 120)
        f = int(run.status()["retrace"])
        run.send("autodrive off", "accel 1", "steer 1", "wait 90", "autodrive on plain", "wait 120")
        events.append(("wall", f))
        f = int(run.status()["retrace"])
        run.send("autodrive off", "accel 1", "steer 0.6", "wait 20", "brake 1", "wait 3", "brake 0", "wait 60", "steer 0",
                 "autodrive on plain")
        events.append(("hop", f))
        end = time.time() + 400
        while time.time() < end and not race_ended(run):
            time.sleep(1)
        run.send("wait 200")
    finally:
        run.stop()
    voices = run.records("voice")
    injects = run.records("inject")
    for inj in injects:
        v = [VOICE_NAMES.get(x["line"], x["line"]) for x in voices if inj["f"] <= x["f"] <= inj["f"] + 2]
        want = VOICE_WANT.get(inj["item"])
        rep.agree("%s: %s" % (inj["item"], want or "no line"), (v[:1] == [want]) if want else not v, "played %s" % v)
    for kind, f in events:
        v = [VOICE_NAMES.get(x["line"], x["line"]) for x in voices if f <= x["f"] <= f + 150]
        want = {"wall": "BUMP", "hop": "HOP"}[kind]
        rep.agree("%s: %s" % (kind, want), want in v, "played %s" % v)
    lines = {}
    for x in voices:
        lines.setdefault(VOICE_NAMES.get(x["line"], x["line"]), set()).add(x["callers"][0] if x["callers"] else "?")
    rep.add("lines the player's kart played, by caller", "measured",
            "; ".join("%s: %s" % (k, ", ".join(sorted(v))) for k, v in sorted(lines.items())))
    allv = [VOICE_NAMES.get(x["line"], x["line"]) for x in run.records("anyvoice")]
    rep.agree("OVERTAKE_1/2 never play (any kart)", not any(v in ("OVERTAKE_1", "OVERTAKE_2") for v in allv),
              "%d lines from all karts, OVERTAKE: %d" % (len(allv), sum(v in ("OVERTAKE_1", "OVERTAKE_2") for v in allv)))
    return rep


def _either(rec, *keys):
    """The first of the keys the build knows (a member renamed in the decomp
    reaches the port's copy only at the next upstream sync)."""
    for k in keys:
        if rec.get(k) is not None:
            return rec[k]
    return None


def check_drift(args):
    """kart_driving.md, Hops and drifts: in a race of the automatic driver's
    hops in curves, a drift ends within 10 degrees of the travel or once the
    grip (KartMovement::response) is 0.2; KartMovement's drift flag follows
    clCarObject::drifting; KartBoost::CheckDriftShake always answers 0."""
    rep = Report("kart_driving.md")
    M = "this->movement.ptr_->"
    car = {"name": "car", "loc": "clCarObject::MainUpdate", "cond": PLAYER + " && this->drifting",
           "vals": {"resp": M + "response", "mv": M + "drifting", "mv_old": M + "jumpBoost",
                    "shield": "(int)(this->driver.ptr_->itemBus->mask & 0x40)"}}
    start = {"name": "start", "loc": "clCarObject::StartDrift", "cond": PLAYER, "vals": {"resp": M + "response"}}
    end = {"name": "end", "loc": "clCarObject::EndDrift", "cond": PLAYER + " && this->drifting",
           "vals": {"dt": "this->driftTime", "resp": M + "response", "hit": M + "hit",
                    "vx": M + "velocity.x", "vz": M + "velocity.z",
                    "fx": M + "orientation.m[2][0]", "fz": M + "orientation.m[2][2]"}}
    shake = {"name": "shake", "loc": "KartBoost::CheckDriftShake", "callers": 1, "vals": {"t": "driftTime"}}
    shaken = {"name": "shaken", "loc": "StrPcb::StartShake", "cond": "level < -0.5 && frames >= 8", "callers": 1, "vals": {"n": "frames"}}
    run = Run(args, "drift", [MENU_PROBE, car, start, end, shake, shaken])
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain", "autodrive hops on")
        wait_race_end(run, 400)
    finally:
        run.stop()
    cars, ends = run.records("car"), run.records("end")
    if not ends:
        rep.unseen("a drift ends within 10 degrees or at a grip of 0.2", "no drift")
        return rep
    why = []
    for r in ends:
        a = abs(math.degrees(math.atan2(r["vx"], r["vz"]) - math.atan2(r["fx"], r["fz"]))) % 360
        a = min(a, 360 - a)
        # PerFrameStep compares the sine of the angle (the cross product) with
        # 10 degrees in radians, so a drift can end at up to 10.05 degrees
        why.append("wall" if r["hit"] else "grip" if r["resp"] >= 0.2 else "%.2f deg" % a)
    ok = all(w in ("wall", "grip") or math.sin(math.radians(float(w.split()[0]))) < math.radians(10.0) for w in why)
    rep.agree("a drift ends within 10 degrees of the travel (sine < 10 degrees in radians), at a grip of 0.2 or on a wall", ok,
              "%d drifts of %.2f to %.2f s, ended: %s" % (len(ends), min(r["dt"] for r in ends),
                                                          max(r["dt"] for r in ends), why))
    rep.add("the grip while drifting", "measured", "at the start %s, during %.3f to %.3f" % (
        sorted(set(round(r["resp"], 2) for r in run.records("start"))),
        min(r["resp"] for r in cars), max(r["resp"] for r in cars)))
    mv = [_either(r, "mv", "mv_old") for r in cars]
    rep.agree("KartMovement::drifting is set in every frame of a drift", all(v == 1 for v in mv),
              "%d of %d frames" % (sum(1 for v in mv if v == 1), len(mv)))
    rep.agree("the shield is held while drifting", all(r["shield"] for r in cars[1:]), "%d frames" % len(cars))
    shaken_after = [r for r in run.records("shaken") if r["callers"] and "PerFrameStep" in r["callers"][0]]
    rep.agree("CheckDriftShake answers 0: no shake after a drift", not shaken_after,
              "called %d times, shakes from PerFrameStep %d" % (len(run.records("shake")), len(shaken_after)))
    return rep


# ItemSecondaryLane::Handle: the seconds each item is held
LANE_ITEMS = [(0x22, "shield", 7.0), (0x23, "reflecting shield", 5.0), (0x1D, "heavy mushroom", 5.0),
              (0x19, "giant mushroom", 8.0), (0x1C, "invisibility mushroom", 8.0), (0x24, "star", 6.0),
              (0x0C, "cake", 0.5), (0x9A, "magnet", 10.0)]


def check_lane(args):
    """item_hits.md, Items used on oneself: each item lasts the seconds
    ItemSecondaryLane::Handle gives it; the shield, the food and the star hold
    ITEMFX_SHIELD; a drift's end confirms a held shield again."""
    rep = Report("item_hits.md")
    SL = "this->secondary.ptr_->"
    car = {"name": "car", "loc": "clCarObject::MainUpdate", "cond": PLAYER + " && " + SL + "itemId >= 0",
           "vals": {"sl": SL + "itemId", "left": SL + "secondsLeft", "left_old": SL + "blend",
                    "m": "(long long)this->driver.ptr_->itemBus->mask", "drift": "this->drifting"}}
    sel = {"name": "sel", "loc": "ItemSelect::Update", "cond": "this->isPlayer == 1", "mailbox": True, "quiet": True}
    conf = {"name": "conf", "loc": "ItemEffectBus::ApplyItemConfirm", "vals": {"item": "item"}, "callers": 2}
    clr = {"name": "clr", "loc": "ItemEffectBus::ApplyItemEventClear", "vals": {"item": "event"}, "callers": 2}
    run = Run(args, "lane", [MENU_PROBE, car, sel, conf, clr])
    marks = []
    items = LANE_ITEMS + [(0x22, "shield, hopping", 7.0)]
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain", "wait 200")
        for k, (item, name, secs) in enumerate(items):
            if k == len(items) - 1:
                run.send("autodrive hops on")
            # what ItemSelect::PutGivenItem does (extra_plays.py give_player), the timer last
            a = "(char*)this"
            run.mailbox("set var *(int*)(%s+0x1C) = %d" % (a, item), "set var *(int*)(%s+0x20) = 1" % a,
                        "set var *(int*)(%s+0x54) = 3" % a, "set var *(int*)(%s+0x58) = 3" % a,
                        "set var *(int*)(%s+0x6C) = 1" % a,
                        "set var *(int*)(%s+0x60) = (*(int*)(%s+0x60) & ~0xFFFF) | 0x0100" % (a, a),
                        "set var *(int*)(%s+0x64) = 1" % a)
            run.mailbox_done()
            run.send("wait 40")
            marks.append((item, name, secs, int(run.status()["retrace"])))
            run.send("press item 4", "wait %d" % int(secs * 60 + 120))
    finally:
        run.stop()
    cars, confs, clrs = run.records("car"), run.records("conf"), run.records("clr")
    for item, name, secs, f in marks:
        upto = f + int(secs * 60 + 120)
        held = [r for r in cars if f <= r["f"] < upto and r["sl"] == item]
        if not held:
            rep.unseen("the %s lasts %g s" % (name, secs), "not used")
            continue
        cut = [c for c in clrs if held[0]["f"] <= c["f"] <= held[-1]["f"] + 1 and c["item"] == item
               and "TickTimeout" not in " ".join(c["callers"])]
        first = _either(held[0], "left", "left_old")
        if cut:
            rep.unseen("the %s lasts %g s" % (name, secs), "cleared after %d frames by %s" %
                       (len(held), cut[0]["callers"][-1]))
        else:
            rep.agree("the %s lasts %g s" % (name, secs), len(held) == int(secs * 60) and abs(first - secs) < 1e-3,
                      "%d frames, starting at %.3f s" % (len(held), first))
        sh = sum(1 for r in held if r["m"] & 0x40)
        if item in (0x22, 0x24, 0x0C):
            rep.agree("the %s holds ITEMFX_SHIELD" % name, sh == len(held), "%d of %d frames" % (sh, len(held)))
        if name.endswith("hopping"):
            again = [c for c in confs if held[0]["f"] <= c["f"] <= held[-1]["f"] and c["item"] == item
                     and "EndDrift" in " ".join(c["callers"])]
            rep.agree("a drift's end confirms the held shield again", bool(again) and sh == len(held),
                      "%d drift frames, confirmed again from EndDrift %d times" %
                      (sum(1 for r in held if r["drift"]), len(again)))
    return rep


def check_heavybump(args):
    """kart_driving.md, Other karts: a plain kart touching a heavy one takes a
    hammer hit passed as ITEM_EVENT_HEAVY_BUMP (0x123). The computer karts the
    player touches are made heavy for the test."""
    rep = Report("kart_driving.md")
    force = {"name": "touch", "loc": "clCarObject::Collide", "cond": PLAYER,
             "exec": ["set var victim->itemBus->mask = victim->itemBus->mask | 0x10000000"]}
    inc = {"name": "inc", "loc": "clCarObject::ApplyIncomingItem", "cond": PLAYER, "callers": 1,
           "vals": {"arg": "itemIdArg", "kind": "itemObj->kind"}}
    ev = {"name": "ev", "loc": "ItemEffectBus::ApplyItemEventSet", "cond": "event == 0x123", "callers": 2,
          "vals": {"item": "event"}}
    run = Run(args, "heavybump", [MENU_PROBE, force, inc, ev])
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain")
        wait_race_end(run, 400)
    finally:
        run.stop()
    bumps = [r for r in run.records("inc") if r["callers"] and "Collide" in r["callers"][0]]
    if not bumps:
        rep.unseen("touching a heavy kart is a hammer hit as 0x123", "no contact with a computer kart")
        return rep
    rep.agree("touching a heavy kart is a hammer hit as 0x123",
              all(r["arg"] == 0x123 and r["kind"] == 0x02 for r in bumps) and run.records("ev"),
              "%d calls from Collide (ids %s, item kinds %s), %d taken" % (
                  len(bumps), sorted(set(hex(r["arg"]) for r in bumps)), sorted(set(r["kind"] for r in bumps)),
                  len(run.records("ev"))))
    return rep


def check_terrain(args):
    """kart_driving.md, Speed: the terrain probe (terrainL and terrainR are
    one probe), spdScale and mueScale from the TerrainFlag bits, the 0.7 cut
    when the slowdown rises, the wheel rumbling on a wood road. Round 1 of
    cups 1 to 8, the wheel pulled off the racing line now and then."""
    rep = Report("kart_driving.md")
    M = "this->movement.ptr_->"
    car = {"name": "car", "loc": "clCarObject::MainUpdate", "cond": PLAYER, "every": 3,
           "vals": {"tl": M + "terrainL", "tr": M + "terrainR", "mue": M + "mueScale", "spd": M + "spdScale",
                    "air": M + "airborne", "cup": "g_cupId", "variant": "g_courseVariantIdx"}}
    ln = line_of("src/game/kartmove/KartMovement.cpp", "                velocity.Scale(0.7f);")
    cut = {"name": "cut", "loc": "KartMovement.cpp:%d" % ln, "vals": {"t": "terrainR", "v": "currentSpeed"}}
    shake = {"name": "shake", "loc": "StrPcb::StartShake", "cond": "frames == 3"}
    recs = {"car": [], "cut": [], "shake": []}
    runs = []
    for cup in range(1, 9):  # CUP_MR to CUP_DN
        run = Run(args, "terrain%d" % cup, [MENU_PROBE, car, cut, shake])
        try:
            run.to_race(choice={"g_cupId": cup, "g_roundIndex": 0})
            run.wait_race_started()
            run.send("autodrive on plain", "wait 600")
            end, k = time.time() + 300, 0
            while time.time() < end and not race_ended(run):
                k += 1
                run.send("autodrive off", "accel 1", "steer %s" % ("0.9" if k % 2 else "-0.9"), "wait 70",
                         "steer 0", "autodrive on plain", "wait 500")
        finally:
            run.stop()
        for key in recs:
            recs[key] += run.records(key)
        runs.append((run.records("car"), run.records("shake")))
    cars = [r for r in recs["car"] if not r["air"]]
    rep.agree("terrainL and terrainR are the same probe", all(r["tl"] == r["tr"] for r in recs["car"]),
              "%d samples" % len(recs["car"]))

    def want(flags, cup, variant):
        if cup == 2 and flags & 0x80:        # CUP_DK: mud splash read as water, SLIP2 also slows
            flags = (flags & ~0xF00080) | 0x40 | (flags & 0x800000) | (0x100000 if flags & 0x800000 else 0)
        spd = 0.56 if flags & 0x100000 else 0.42 if flags & 0x400000 else 1.0
        mue = 0.9 if cup == 2 and variant == 1 else 1.0
        mue *= (0.63 if flags & 0x200000 else 1.0) * (0.56 if flags & 0x800000 else 1.0)
        return spd, mue
    seen, bad = {}, []
    for r in cars:
        spd, mue = want(r["tl"], r["cup"], r["variant"])
        seen.setdefault(hex(r["tl"]), (round(r["spd"], 2), round(r["mue"], 2)))
        if abs(r["spd"] - spd) > 1e-3 or abs(r["mue"] - mue) > 1e-3:
            bad.append((hex(r["tl"]), r["spd"], r["mue"], spd, mue))
    # a sample can fall in the frame the surface changes: allow a few
    rep.agree("spdScale and mueScale follow the surface's bits", len(bad) <= len(cars) // 200,
              "surfaces met (spdScale, mueScale): %s; %d of %d samples off %s" % (seen, len(bad), len(cars), bad[:3]))
    rep.add("the velocity cut to 0.7 onto a slower surface", "measured",
            "%d cuts: %s" % (len(recs["cut"]), [(hex(r["t"]), round(r["v"])) for r in recs["cut"][:8]]))
    import bisect
    on_wood = sum(1 for r in recs["car"] if r["tl"] == 0x4)
    shaken = 0
    for cars_k, shakes_k in runs:  # frame numbers start again in each run
        fs = [r["f"] for r in cars_k]
        for r in shakes_k:
            i = bisect.bisect_right(fs, r["f"]) - 1
            if i >= 0 and cars_k[i]["tl"] == 0x4:
                shaken += 1
    if on_wood:
        rep.agree("the wheel rumbles on a wood road", shaken >= 0.8 * on_wood,
                  "%d rumbles in %d samples (every third frame) on the wood road" % (shaken, on_wood))
    else:
        rep.unseen("the wheel rumbles on a wood road", "no wood road met")
    return rep


def check_cpuboost(args):
    """cpu_karts.md, Items: a computer kart's dash mushroom (EFFECT_DASH,
    SetItemBoost) scales each frame's movement by 1 + 0.0125 * boostTimer,
    the timer running from 120 down; clEnemyRunInterface::speed is in units
    an hour (TravelForward moves speed / 60^3 a frame). The first computer
    kart to run its frame is handed the mushroom six times."""
    rep = Report("cpu_karts.md")
    mv = {"name": "mv", "loc": "clEnemyRunInterface::UpdateMovement", "cond": "this->kartId == $boostkart",
          "vals": {"t": "this->boostTimer", "ib": "this->itemBoost", "px": "this->position.x", "pz": "this->position.z",
                   "qx": "this->previous.x", "qz": "this->previous.z", "spd": "this->speed"}}
    sb = {"name": "sb", "loc": "clEnemyRunInterface::SetItemBoost", "vals": {"flag": "flag", "k": "this->kartId"},
          "callers": 2}
    th = {"name": "th", "loc": "clEnemyThink::Update", "mailbox": True, "quiet": True}
    run = Run(args, "cpuboost", [MENU_PROBE, mv, sb, th])
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain", "wait 400")
        for i in range(6):
            # what an item box does for a computer kart (extra_plays.py give_cpu): the dash mushroom, due at once
            run.mailbox("set var *(int*)((char*)this+0x9C) = 0x17", "set var *(int*)((char*)this+0x98) = 1",
                        "set $boostkart = ((clEnemyThink *)this)->kartId")
            run.mailbox_done()
            run.send("wait 400")
    finally:
        run.stop()
    import math
    mv, sbs = run.records("mv"), run.records("sb")
    if not sbs:
        rep.unseen("a computer kart's dash mushroom boosts it", "no SetItemBoost")
        return rep
    by_f = {r["f"]: r for r in mv}
    ratios, speeds = [], []
    for b in sbs:
        # the timer is set to 120 in the frame after SetItemBoost (records are
        # taken at UpdateMovement's entry, so they show the frame before)
        f0 = next((f for f in range(b["f"] + 1, b["f"] + 4) if by_f.get(f, {}).get("t") == 120), None)
        if f0 is None:
            continue
        r0 = by_f[f0]
        for k in range(1, 121):
            r, prev = by_f.get(f0 + k), by_f.get(f0 + k - 1)
            if not r or not prev or prev["t"] <= 0:
                break
            step = math.hypot(r["px"] - r["qx"], r["pz"] - r["qz"])
            base = prev["spd"] / 216000.0
            ratios.append((prev["t"], step / base if base else 0))
        speeds.append(r0["spd"] / 216000.0)
    # the step also carries slopes, turns and pushes, so only the shape is
    # tested: about 2.5 times at first, back to about 1 two seconds later
    first = [q for t, q in ratios if t == 120]
    last = [q for t, q in ratios if t <= 3]
    ok = first and last and all(q > 2.0 for q in first) and all(q < 1.3 for q in last)
    rep.agree("the movement is scaled by 1 + 0.0125 * boostTimer from 120 down", bool(ok),
              "%d boosts, %d frames; step / (speed / 60^3) with the timer at 120, 60, 2 (expected 2.5, 1.75, 1.03): %s" % (
                  len(sbs), len(ratios), [round(q, 2) for t, q in ratios if t in (120, 60, 2)][:6]))
    rep.add("speed is in units an hour", "measured", "speed / 60^3 before the boost: %s units a frame" %
            [round(x, 2) for x in speeds])
    return rep


def check_coinrows(args):
    """kart_driving.md, Coins: the course coins. A kart takes an idle coin
    within 24 (240 with the magnet); the coin stays with it (COIN_HELD) until
    the kart loses coins; a lost coin waits its turn (5 frames apart), flies
    20 frames, waits 300 and rises for 30 before it can be taken again."""
    rep = Report("kart_driving.md")
    f = "src/game/CoinSystem.cpp"
    take = {"name": "take", "loc": "CoinSystem.cpp:%d" % line_of(f, "                p->state = COIN_COLLECT;"),
            "vals": {"i": "(int)(p - g_coinRows)", "d2": "toKart.x*toKart.x + toKart.y*toKart.y + toKart.z*toKart.z", "slot": "kart->slot",
                     "magnet": "(int)((kart->itemBus->mask >> 46) & 1)"}}
    drop = {"name": "drop", "loc": "CoinSystem.cpp:%d" % line_of(f, "                c->state = COIN_DROP_WAIT;"),
            "vals": {"i": "(int)(c - g_coinRows)", "t": "t"}}
    wait = {"name": "wait", "loc": "CoinSystem.cpp:%d" % line_of(f, "                c->timer = 300.0f;"),
            "vals": {"i": "(int)(c - g_coinRows)"}}
    idle = {"name": "idle", "loc": "CoinSystem.cpp:%d" % line_of(f, "        state = COIN_IDLE;"),
            "vals": {"i": "(int)(this - g_coinRows)"}}
    run = Run(args, "coinrows", [MENU_PROBE, take, drop, wait, idle])
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain", "wait 600")
        end, k = time.time() + 300, 0
        while time.time() < end and not race_ended(run):
            k += 1
            # into the wall now and then, to lose coins
            run.send("autodrive off", "accel 1", "steer %s" % ("1" if k % 2 else "-1"), "wait 90",
                     "steer 0", "autodrive on plain", "wait 400")
    finally:
        run.stop()
    takes, drops, waits, idles = (run.records(k) for k in ("take", "drop", "wait", "idle"))
    if not takes:
        rep.unseen("a kart takes a coin within 24", "no coin taken")
        return rep
    far = max((r["d2"] ** 0.5, r["magnet"]) for r in takes)
    rep.agree("a kart takes an idle coin within 24 (240 with the magnet)",
              all(r["d2"] < (57600 if r["magnet"] else 576) for r in takes),
              "%d coins taken, the farthest at %.1f (magnet %d)" % (len(takes), far[0], far[1]))
    # a coin's cycle: taken, lost, back in its row
    cycle, held_long = [], 0
    for d in drops:
        t0 = max((r["f"] for r in takes if r["i"] == d["i"] and r["f"] <= d["f"]), default=None)
        w = next((r for r in waits if r["i"] == d["i"] and r["f"] > d["f"]), None)
        back = next((r for r in idles if r["i"] == d["i"] and w and r["f"] > w["f"]), None)
        if w and back:
            cycle.append((round(d["t"]), w["f"] - d["f"], back["f"] - w["f"]))
    rep.agree("a lost coin waits its turn (5 frames apart), flies 20 frames, then waits 300 and rises 30",
              cycle and all(w == t + 20 and 330 <= b <= 340 for t, w, b in cycle),
              "%d coins lost, (turn wait, frames to the respawn wait, frames back to idle): %s" %
              (len(drops), cycle[:8]))
    never_dropped = [r for r in takes if not any(d["i"] == r["i"] and d["f"] > r["f"] for d in drops)]
    rep.add("a taken coin stays with the kart until it is lost", "measured",
            "%d of %d taken coins were never lost in the race and never came back"
            % (len(never_dropped), len(takes)))
    return rep


def check_wallfront(args):
    """kart_driving.md, Walls: a front corner in a wall turns the kart by
    1.5 x its steering (degrees); a wall 5 to 15 high in front of a kart
    faster than 100 with two wheels down lifts it over (speed progress x0.7);
    past progress 2000 a front hit also takes 1 %. Time attack: one kart."""
    rep = Report("kart_driving.md")
    f = "src/game/kartmove/KartMovement.cpp"
    front = {"name": "front", "loc": "KartMovement.cpp:%d" % line_of(f, "                frontHit = 1;"),
             "vals": {"steer": "steerTurn", "yawc": "yawChange", "ht": "hitTimer", "spd": "currentSpeed",
                      "prog": "speedCurve.progress"}}
    low = {"name": "low", "loc": "KartMovement.cpp:%d" % line_of(f, "                        speedCurve.SetProgress(0.7f*speedCurve.progress);"),
           "vals": {"h": "height", "spd": "currentSpeed", "prog": "speedCurve.progress"}}
    lift = {"name": "lift", "loc": "KartMovement.cpp:%d" % line_of(f, "                            LeaveGround();"),
            "vals": {"ly": "liftVelocity.y", "up": "orientation.v[5]"}}
    run = Run(args, "wallfront", [MENU_PROBE, front, low, lift])
    try:
        run.to_race(presses=TA_PRESSES)
        run.wait_race_started()
        run.send("accel 1")
        side = 1
        for i in range(16):
            run.send("autodrive on plain", "wait %d" % (150 + 37 * i), "autodrive off", "accel 1",
                     "steer %d" % side, "wait %d" % (40 + 15 * i))
            side = -side
        run.send("autodrive on plain", "wait 200")
    finally:
        run.stop()
    fronts, lows, lifts = (run.records(k) for k in ("front", "low", "lift"))
    if not fronts:
        rep.unseen("a front wall hit turns the kart", "no front hit")
        return rep
    turned = [r for r in fronts if abs(r["yawc"] - 1.5 * r["steer"]) > 1e-4]
    rep.agree("a front hit turns the kart by 1.5 x its steering", not turned,
              "%d front-corner hits, steering seen %s, turn = 1.5 x steering in all but %d" %
              (len(fronts), sorted({round(r["steer"], 2) for r in fronts})[:10], len(turned)))
    rep.add("a wall 5 to 15 above the front corner at speed over 100 costs 0.3 of the speed progress", "measured",
            "%d such hits (height %s, speed %s), %d lifted the kart over (lift speed %s)" %
            (len(lows), sorted({round(r["h"], 1) for r in lows})[:8], sorted({round(r["spd"]) for r in lows})[:8],
             len(lifts), sorted({round(r["ly"], 2) for r in lifts})[:8]))
    fast = [r for r in fronts if r["prog"] > 2000]
    rep.add("past progress 2000 a front hit takes 1 % of it", "measured",
            "%d of %d front hits came above progress 2000 (highest %.0f)" %
            (len(fast), len(fronts), max(r["prog"] for r in fronts)))
    return rep


CHECKS = {
    "link": check_link,
    "testmode": check_testmode,
    "challenges": check_challenges,
    "camera": check_camera,
    "course": check_course,
    "flow": check_flow,
    "voices": check_voices,
    "versus": check_versus,
    "cpu": check_cpu,
    "hits": check_hits,
    "cpuitems": check_cpu_items,
    "roulette": check_roulette,
    "hop": check_hop,
    "start": check_start,
    "karts": check_karts,
    "coins": check_coins,
    "walls": check_walls,
    "drift": check_drift,
    "lane": check_lane,
    "heavybump": check_heavybump,
    "terrain": check_terrain,
    "cpuboost": check_cpuboost,
    "coinrows": check_coinrows,
    "wallfront": check_wallfront,
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "behavior_check"))
    ap.add_argument("--control", type=int, default=29950)
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    if args.list or not args.checks:
        for k, f in CHECKS.items():
            print(f"{k:12} {f.__doc__.splitlines()[0]}")
        return 0
    for k in args.checks:
        say(k)
        CHECKS[k](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
