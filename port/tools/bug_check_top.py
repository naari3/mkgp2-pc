"""Checks of bug_check.py for the entries of original_bugs.md whose code is
at 0x80200000 and above: the race panels, the result screens, the menus and
the challenge games. bug_check.py adds CHECKS to its own list."""
import math
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import behavior_check as B  # noqa: E402
import bug_check as G  # noqa: E402

KEPT = os.environ.get("BUG_CHECK_KEPT")  # judge the logs of an earlier run again
SPRITE = "g_SpriteHandlePool[(%s - 1) %% 500].%s"


def at(name, text, after=""):
    """file:line of the first line of a game source that holds text, behind
    the first one that holds after, as the build's debug information counts
    it."""
    path, shift = B._compiled("src/game/" + name)
    seen = False
    for n, line in enumerate(open(path, encoding="utf-8"), 1):
        seen = seen or after in line
        if seen and text in line:
            return "%s:%d" % (os.path.basename(name), n + shift)
    raise RuntimeError("%s: no %r" % (name, text))


def sprites(array, count, what="visible"):
    return {"%s%d" % (what, i): SPRITE % ("%s[%d]" % (array, i), what) for i in range(count)}


class Kept:
    """The log of an earlier run of a check (BUG_CHECK_KEPT=1)."""
    race_from = None
    records = B.Run.records

    def __init__(self, args, name):
        self.log = os.path.join(args.work, name, "log.jsonl")


def whole_race(args, name, probes, limit=900, choice=None, extra=None):
    """A GP race on autodrive to its goal and 10 seconds on; extra(run) is
    called once a second."""
    if KEPT:
        return Kept(args, name)
    run = B.Run(args, name, [B.MENU_PROBE] + probes, env=G.gfx_env(args))
    try:
        run.to_race(choice, limit=600 if args.gfx else 300)
        run.wait_race_started()
        run.send("autodrive on")
        end, ended = time.time() + limit, 0
        while time.time() < end and ended < 2:
            if extra:
                extra(run)
            if B.race_ended(run):
                run.send("wait 400")
                ended += 1
            time.sleep(0.5)
    finally:
        run.stop()
    return run


def check_hud(args):
    """The race panels as they leave the screen after the goal (rank, face,
    time, lap), and the time digits that stop 1 to the left."""
    rep = G.Report("original_bugs.md")
    value = "this->%s.ptr_->value"
    probes = [
        {"name": "rank", "loc": "clRnkDisp::Update", "cond": "this->state >= 4 && this->state != 8",
         "vals": {"state": "this->state", "scale": "*this->scale.ptr_", "slide": "*this->slide.ptr_"}},
        {"name": "rankgone", "loc": "clRnkDisp::Update", "cond": "this->state == 8", "every": 30,
         "vals": {"slide": "*this->slide.ptr_"}},
        {"name": "face", "loc": "clFRnkDisp::Update", "cond": "this->phase >= 4", "every": 1,
         "vals": {"phase": "this->phase", "slide": "*this->slide.ptr_"}},
        {"name": "rec", "loc": "clRecDisp::Update", "cond": "this->state >= 5",
         "vals": dict(sprites("this->sprites", 4), on0=SPRITE % ("this->sprites[0]", "onScreen"), state="this->state", offset="this->offset",
                      x0=SPRITE % ("this->sprites[0]", "x"))},
        {"name": "digits", "loc": "DigitPanel::Update", "cond": "this->state == 1 || this->state >= 5",
         "vals": dict(sprites("this->sprites", 10), on5=SPRITE % ("this->sprites[5]", "onScreen"), obj="(unsigned long)this", state="this->state",
                      tween="this->tweens[5]", x="this->position.x", x5=SPRITE % ("this->sprites[5]", "x"))},
        {"name": "lap", "loc": "clLapDisp::Update", "cond": "this->state >= 5",
         "vals": dict(sprites("this->sprites", 3), on0=SPRITE % ("this->sprites[0]", "onScreen"), state="this->state", x0=SPRITE % ("this->sprites[0]", "x"))},
    ]
    run = whole_race(args, "hud", probes)
    rank, gone = run.records("rank"), run.records("rankgone")
    fade = [r for r in rank if r["state"] == 6]
    steps = [sum(r["state"] == n for r in rank) for n in (4, 5, 6)]
    slide = gone[-1]["slide"]["range"] if gone else {}
    rep.agree("the rank's last shrink is set on the slide, so the rank is gone one frame after it grew (%s)"
              % at("clRnkDisp.cpp", "slide->Set(0.95f, 0.1f, 5);"),
              len(fade) == 1 and bool(gone) and abs(slide["from"] - 0.95) < 1e-4 and abs(slide["to"] - 0.1) < 1e-4,
              "frames growing, shrinking, fading: %s; then the slide still holds %s to %s, never stepped"
              % (steps, slide.get("from"), slide.get("to")))
    face = run.records("face")
    out = [r for r in face if r["phase"] == 4]
    rep.agree("the face leaves in one frame, no slide (%s)" % at("clFRnkDisp.cpp", "faceRank->HideFaceRank();"),
              len(out) == 1 and face[-1]["phase"] == 5 and out[0]["slide"]["range"]["to"] == 0,
              "%d frame in PHASE_SLIDE_OUT, the slide set for it: %s" % (len(out), out[0]["slide"]["range"] if out else None))
    for name, unit, n in (("rec", "clRecDisp.cpp", 4), ("lap", "LapDispControls.cpp", 3)):
        rs = [r for r in run.records(name) if r["state"] == 6]
        shown = sum(all(r["visible%d" % i] == 1 for i in range(n)) for r in rs)
        rep.agree("the %s panel's sprites stay shown after they left, off the screen's edge (%s)"
                  % ({"rec": "time", "lap": "lap"}[name], unit),
                  len(rs) > 30 and shown == len(rs) and not any(r["on0"] for r in rs),
                  "%d frames hidden, in %d of them all %d sprites shown, x %s (the edge is at 0 and 640)"
                  % (len(rs), shown, n, rs[-1]["x0"] if rs else None))
    digits = run.records("digits")
    left = [r for r in digits if r["state"] == 6][4:]
    still = {tuple(i for i in range(10) if r["visible%d" % i]) for r in left}
    rep.agree("the digits' slide-out hides sprites 0 to 3 only; the others stay left of the screen (clRecDisp.cpp)",
              (4, 5, 6, 7, 8, 9) in still and not any(r["on5"] for r in left),
              "shown after the slide-out: %s, x %s" % (sorted(still)[:3], left[-1]["x5"] if left else None))
    moved = sorted({r["x5"] - r["x"] for r in digits if r["state"] == 1 and r["f"] > run.records("digits")[0]["f"] + 40})
    first = sorted({(r["obj"], r["x5"] - r["x"]) for r in digits if r["state"] == 5 and r["f"] == [q for q in digits if q["state"] == 5][0]["f"]})
    rep.agree("the time digits stop at an offset of 1, not 0 (clRecDisp.cpp)",
              any(d == 50 for _, d in first) and any(d == 51 for _, d in first),
              "the 6th sprite's x from the panel's, per row, when the race ends: %s" % [d for _, d in first])
    return rep


def check_lastsecs(args):
    """The last-seconds numbers when a little time is added: at 3.5 seconds
    left the time is set back to 4.5, so 4 is due again and then 3."""
    rep = G.Report("original_bugs.md")
    probes = [
        B.car_probe(),
        {"name": "num", "loc": "clRaceCountNum_Create", "vals": {"number": "number", "left": "g_raceTimeRemaining"}},
        {"name": "warn", "loc": "HudManager::SetTimeLeft", "cond": "g_raceTimeRemaining < 6.5", "every": 6,
         "vals": {"left": "v", "warn": "this->warnSecond"}},
    ]
    run = B.Run(args, "lastsecs", [B.MENU_PROBE] + probes)
    try:
        run.to_race()
        run.wait_race_started()
        run.mailbox("set var g_raceTimeRemaining = 6.4f",
                    "when g_raceTimeRemaining < 3.5f ; set var g_raceTimeRemaining = 4.5f")
        end = time.time() + 120
        while time.time() < end and not [r for r in run.records("num") if r["number"] == 1]:
            time.sleep(0.5)
    finally:
        run.stop()
    nums, warn = run.records("num"), run.records("warn")
    back = [b for a, b in zip(warn, warn[1:]) if b["left"] > a["left"] + 0.3]
    after = [r["number"] for r in nums if back and r["f"] > back[0]["f"]]
    rep.agree("after a small extension the first number due is not shown again (%s)"
              % at("HudManager.cpp", "if (timeLeft <= 5.0f && timeLeft > 4.0f && warnSecond < 2) {"),
              bool(back) and after[:1] == [2],
              "numbers shown: %s; time set from 3.5 back to %.1f, then shown: %s (3 was due first)"
              % ([(r["number"], round(r["left"], 1)) for r in nums], back[0]["left"] if back else -1, after))
    return rep


def after_race(run, until, limit=400, pace=1.2):
    """Through the result screens and the continue question with the item
    button and two coins, until until(run) or limit seconds."""
    run.send("coin", "wait 20", "coin")
    end = time.time() + limit
    while time.time() < end and not until(run):
        run.send("press item 4")
        time.sleep(pace)


def check_screens(args):
    """Result screens of a won race: the coin window, the backdrop's light and
    the next round notice."""
    rep = G.Report("original_bugs.md")
    alpha = SPRITE % ("this->fade", "color[0]") + " & 255"
    probes = [
        {"name": "next", "loc": "NextWnd::Update", "cond": "this->state != 0",
         "vals": {"state": "this->state", "timer": "this->timer", "alpha": "this->spr[1]->alpha"}},
        {"name": "leave", "loc": "clResultType00::Leave",
         "vals": {"from": "state", "better": "g_roundResult->rankImproved", "alpha": "g_flashFx->alpha"}},
        {"name": "hide", "loc": "FlashFx::Hide", "callers": 3, "vals": {"alpha": "this->alpha", "speed": "this->speed"}},
        {"name": "getrace", "loc": "clCSSceneGetRace::Update", "cond": "this->done == 0",
         "vals": {"state": "this->state", "timer": "this->timer", "dark": alpha}},
    ]
    if KEPT:
        run = Kept(args, "result-screens")
    else:
        run = B.Run(args, "result-screens", [B.MENU_PROBE] + probes, env=G.gfx_env(args))
        try:
            run.to_race()
            run.wait_race_started()
            run.send("autodrive on")
            B.wait_race_end(run)
            after_race(run, lambda r: r.status().get("flow") == "4" and r.records("getrace"))
        finally:
            run.stop()
    count = [r for r in run.records("next") if r["state"] == 3]
    rep.agree("the coins-to-go count does not fade out (%s)" % at("csSceneCoinMilage.cpp", "if (timer >= 250 && timer >= 260) {"),
              any(r["timer"] >= 259 for r in count) and all(r["alpha"] == 1 for r in count if r["timer"] >= 250),
              "alpha by timer from 250: %s, then gone" % [(r["timer"], r["alpha"]) for r in count if r["timer"] >= 250])
    hides = [r for r in run.records("hide") if "Leave" in " ".join(r["callers"]) or "clCSSceneCoinMilage::Update" in r["callers"]]
    leave = [r for r in run.records("leave") if r["from"] == 2 and r["better"] == 1]
    rep.agree("the backdrop is hidden at once at the end of the coin screen: by clCSSceneCoinMilage::Update, one frame "
              "before clResultType00::Leave's FadeOut and Hide",
              bool(leave) and leave[0]["alpha"] == 0 and len(hides) > 1 and hides[0]["alpha"] == 1 and "clCSSceneCoinMilage::Update" in hides[0]["callers"],
              "Hide called by %s" % [(r["callers"][0], "alpha %.2f" % r["alpha"], "frame %d" % r["f"]) for r in hides])
    dark = [r for r in run.records("getrace")]
    step = [(a["dark"], b["dark"]) for a, b in zip(dark, dark[1:]) if b["dark"] < a["dark"]]
    rep.agree("the dark layer of the next round notice goes in one frame (%s)" % at("clCSSceneGetRace.cpp", "float alpha = 0.0f;"),
              step == [(255, 0)], "alpha steps down: %s; the notice then lasts %d frames more" % (step, sum(r["state"] == 4 for r in dark)))
    return rep


def check_coin_wait(args):
    """Linked versus, continue without enough credit: the "more coins" panel
    is stepped twice a frame."""
    rep = G.Report("original_bugs.md")
    probes = [B.MENU_PROBE,
              {"name": "panel", "loc": "CoinCounter::Update", "callers": 1,
               "vals": {"obj": "(unsigned long)this", "state": "this->window->state", "timer": "this->window->timer"}}]

    def then(runs):
        for r in runs:
            B.wait_race_end(r)
        end = time.time() + 300
        while time.time() < end and not any(q["state"] != 0 for r in runs for q in r.records("panel")[-400:]):
            for r in runs:
                r.send("press item 4")
            time.sleep(1.5)
        time.sleep(15)
    runs = [Kept(args, "coin-wait%d" % k) for k in (1, 2)] if KEPT else B.link_race(args, "coin-wait", (60, 60), probes, then)
    for k, r in enumerate(runs):
        frames = {}
        for q in r.records("panel"):
            frames.setdefault(q["f"], []).append(q)
        twice = [f for f, v in frames.items() if len(v) == 2]
        opened = [f for f in twice if frames[f][0]["state"] == 2]
        rep.agree("cabinet %d: the \"more coins\" panel steps twice a frame (%s)" % (k + 1, at("RsContinueTaskBT.cpp", "case STATE_COIN_COUNT:")),
                  bool(opened), "%d frames with two calls; open for %d frames instead of 180" % (len(twice), len(opened)))
    return rep


def check_item_burst(args):
    """The burst behind a used item in the mirror never gets past its growing
    half: the icon goes first."""
    rep = G.Report("original_bugs.md")
    probes = [
        {"name": "burst", "loc": "clMrrItem::Draw", "cond": "this->burst != 0",
         "vals": {"obj": "(unsigned long)this", "frame": "this->burst->grow.ptr_->frame", "length": "this->burst->grow.ptr_->duration",
                  "to": "this->burst->grow.ptr_->range.to"}},
    ]
    run = whole_race(args, "item-burst", probes)
    burst, lives = run.records("burst"), {}
    for r in burst:
        life = lives.setdefault(r["obj"], [[]])
        if life[-1] and r["f"] != life[-1][-1]["f"] + 1:
            life.append([])
        life[-1].append(r)
    lives = [x for v in lives.values() for x in v]
    lasts = [(x[-1]["to"], x[-1]["frame"]) for x in lives]
    rep.agree("the mirror's item burst is deleted with the icon before it finished growing (%s)" % at("clMrrDisp2.cpp", "bool clMrrItemEffect::Draw("),
              len(lives) > 5 and all(t == 1.0 and f < 10 for t, f in lasts),
              "%d bursts (10 frames to grow, 10 to shrink); seen for %s frames" % (len(lives), sorted({len(x) for x in lives})))
    return rep


def challenge(args, name, cup, probes, secs=90, until=None, drive=True, turn=None):
    """A challenge game (cup 9-16) driven by challenge_goals.py for secs
    seconds from its start, or until until(run)."""
    import challenge_goals
    if KEPT:
        return Kept(args, name)
    run = B.Run(args, name, [B.MENU_PROBE] + probes, env=G.gfx_env(args))
    try:
        run.to_race({"g_cupId": cup, "g_ccClass": 0})
        goals, began, limit = None, None, time.time() + 300
        while time.time() < limit and not (until and until(run)):
            d = run.status()
            if d.get("flow") == "15":
                if began is None:
                    if turn:
                        run.mailbox(*turn)
                    began, goals = time.time(), challenge_goals.Goals(run, cup)
                    limit = began + secs
                    if drive:
                        run.send("autodrive on 300 1.6 %d" % challenge_goals.SIGN.get(cup, 1))
                elif drive and d.get("race_ended") != "1":
                    m = re.search(r"player (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)", " ".join(run.send("status")[1]))
                    goals.steer((float(m.group(1)), float(m.group(3))) if m else None)
            elif began is not None:
                break
            else:
                run.send("press item 4")
                time.sleep(0.5)
            time.sleep(0.1)
    finally:
        run.stop()
    return run


def check_dn_stop(args):
    """The jump challenge (DN): the kart after its landing."""
    rep = G.Report("original_bugs.md")
    probes = [
        {"name": "landed", "loc": at("clCGameDN.cpp", "car->ApplyInput(steer, speed, 0.0f, 1);"),
         "mailbox": True,
         "vals": {"steer": "steer", "heading": "heading"}},
        {"name": "stopping", "loc": at("clCGameDN.cpp", "car->ApplyInput(goalSteer,"),
         "vals": {"steer": "goalSteer", "yaw": "car->movement.ptr_->yaw"}},
    ]
    # a kart that lands 15 degrees off the course's heading, to see it steered
    run = challenge(args, "dn-stop", 16, probes, turn=[
        "when g_raceEnded != 1 && heading > 1 && car != 0 ; set var car->movement.ptr_->yaw = car->movement.ptr_->yaw - 15"])
    landed, stop = run.records("landed", race_only=False), run.records("stopping", race_only=False)
    rep.agree("just after the landing the kart is steered back to the course's heading (%s)" % at("clCGameDN.cpp", "SteerStraight(heading, steer);"),
              any(r["steer"] == -0.5 for r in landed) and landed[-1]["heading"] >= 175,
              "steering %s; heading %.1f after the turn given to it, %.1f at the end"
              % (sorted({r["steer"] for r in landed}), min((r["heading"] for r in landed), default=0), landed[-1]["heading"] if landed else 0))
    rep.agree("past the last line it is not steered (%s)" % at("clCGameDN.cpp", "car->ApplyInput(goalSteer,"),
              len(stop) > 10 and {r["steer"] for r in stop} == {0.0}, "%d frames, steering %s" % (len(stop), sorted({r["steer"] for r in stop})))
    return rep


def check_kp_flame(args):
    """The Bowser challenge (KP): a flame's height does not count."""
    rep = G.Report("original_bugs.md")
    probes = [{"name": "hit", "loc": at("clCGameKP.cpp", "return 1;", "KoopaFireball::HitsPlayer(const Vec &pos) {"),
               "vals": {"kart": "pos.y", "flame": "this->flames[i].pos.y", "dy": "dy", "age": "this->flames[i].age"}},
              {"name": "near", "loc": at("clCGameKP.cpp", "float dy = pos.y - offset.y;"), "every": 3,
               "vals": {"kart": "pos.y", "flame": "this->flames[i].pos.y", "age": "this->flames[i].age"}}]
    run = challenge(args, "kp-flame", 13, probes, drive=False)
    hits = run.records("hit", race_only=False)
    far = [r for r in hits if abs(r["kart"] - r["flame"]) >= 5]
    rep.agree("a flame hits from any height: only the kart's own height is tested (%s)" % at("clCGameKP.cpp", "float dy = pos.y - offset.y;"),
              bool(far), "%d of %d frames with a hit had the flame 5 or more above or below the kart (%.1f to %.1f)"
              % (len(far), len(hits), min((r["flame"] - r["kart"] for r in far), default=0), max((r["flame"] - r["kart"] for r in far), default=0)))
    return rep


def check_wc_left(args):
    """The banana challenge (WC): what its destructor leaves allocated."""
    rep = G.Report("original_bugs.md")
    probes = [{"name": "gone", "loc": at("clCGameWC.cpp", "ChallengeGame_ReleaseAll();", "clCGameWC::~clCGameWC() {"),
               "vals": {"banana": "(unsigned long)this->banana", "edges": "(unsigned long)this->edges"}},
              {"name": "bdtor", "loc": "BananaField::~BananaField", "vals": {"this": "(unsigned long)this"}}]
    run = challenge(args, "wc-left", 11, probes, secs=200, until=lambda r: r.records("gone", race_only=False))
    gone = run.records("gone", race_only=False)
    if not gone:
        rep.unseen("the banana challenge's end", "its destructor was not reached")
        return rep
    rep.agree("bananas and course edges are not deleted (%s)" % at("clCGameWC.cpp", "clCGameWC::~clCGameWC() {"),
              all(gone[0][k] for k in ("banana", "edges")) and not run.records("bdtor", race_only=False),
              "both still set at the end of the destructor, no ~BananaField call")
    return rep


def check_ship(args):
    """The fruit ship of the Mario cup's short course over more than one
    round of its path."""
    rep = G.Report("original_bugs.md")
    probes = [{"name": "ship", "loc": "clModelM::Update", "cond": "this->path == &sPath_MRA_fruitsship_A", "every": 10,
               "vals": {"seg": "this->index", "t": "this->t", "x": "this->pos.x", "z": "this->pos.z"}}]
    run = whole_race(args, "ship", probes, limit=120, choice={"g_cupId": "CUP_MR", "g_roundIndex": 0})
    path = run.records("ship")
    lap = [r for r in path if r["seg"] in (10, 11, 12, 13)]
    first = lap[:next((i for i, r in enumerate(lap) if i and r["f"] > lap[i - 1]["f"] + 100), len(lap))]
    at_z = lambda seg, pick: pick([r["z"] for r in first if r["seg"] == seg] or [0])
    rep.agree("the fruit ship swings back toward the far end of its loop and out again (%s)"
              % at("mapobject/mapobject.cpp", "/* Original bug: the fifth point again"),
              at_z(11, min) < -2000 and at_z(12, max) > -900 and at_z(13, min) < -2000,
              "z along the way: %s" % [round(r["z"]) for r in first[::8]])
    return rep


def check_face_pen(args):
    """Linked versus: the scribble pen and the giant pencil on the face over
    the other cabinet's kart."""
    rep = G.Report("original_bugs.md")
    probes = [B.MENU_PROBE, B.car_probe(),
        {"name": "pen", "loc": at("EnmyFaceEffect.cpp", "PSMTXScale(sc, penScale, penScale, penScale);"), "every": 10,
         "vals": {"type": "this->type", "cos": "rot[1][1]", "sin": "rot[2][1]"}},
              ]

    def then(runs):
        # as EnemyFace_Request does when the item hits that kart; it passes
        # over the cabinet's own kart and the computer's
        for item in ("ITEM_RAKUGAKI_PEN", "ITEM_DODEKA_ENPITU"):
            for r in runs:
                r.mailbox(*["call (void)'EnemyFace_Request__FP10KartDriveri'(g_vsPathManager->entries[%d].kart, %s)" % (k, item)
                            for k in range(2)])
                r.mailbox_done()
            time.sleep(12)
    runs = [Kept(args, "face-pen%d" % k) for k in (1, 2)] if KEPT else B.link_race(args, "face-pen", (60, 60), probes, then)
    for run in runs:
        angles = {}
        for r in run.records("pen"):
            angles.setdefault(r["type"], set()).add(round(math.degrees(math.atan2(r["sin"], r["cos"])) % 360, 1))
        if len(angles) < 2:
            rep.unseen("the pen's tilt", "faces drawn on: %s" % angles)
        else:
            rep.agree("the pen's tilt, 210 or 150 degrees, is taken as radians: 152 and 314 degrees (%s)"
                      % at("EnmyFaceEffect.cpp", "PSMTXRotRad(rot, 'X', type == TYPE_RAKUGAKI_PEN ? 210.0f : 150.0f);"),
                      all(len(a) == 1 for a in angles.values()) and sorted(round(x) for a in angles.values() for x in a) == [152, 314],
                      "turned by %s degrees" % sorted(x for a in angles.values() for x in a))
    return rep


CHECKS = {
    "hud": check_hud,
    "lastsecs": check_lastsecs,
    "dn-stop": check_dn_stop,
    "kp-flame": check_kp_flame,
    "wc-left": check_wc_left,
    "ship": check_ship,
    "item-burst": check_item_burst,
    "face-pen": check_face_pen,
    "result-screens": check_screens,
    "coin-wait": check_coin_wait,
}
