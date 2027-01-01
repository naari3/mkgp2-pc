"""Checks of port/tools/bug_check.py for the entries of mkgp2-decomp's
docs/notes/original_bugs.md in code below 0x80140000 that the other files
do not measure yet (race statistics, the race camera, kart effects, items).

In a file of their own, as bug_check_hi.py, so that threads adding checks at
the same time do not meet. bug_check.py takes them in with the others:

    python3 -I port/tools/bug_check.py --iso ISO rank-local cam-shake ...
"""
import os
import time

import behavior_check as B
from bug_check import Report, SRC, line, gfx_env
from bug_check_hi import gp_race


def race_with(args, name, choice, probes, limit=300, use_every=1.0, until=None, drive=("autodrive on plain",)):
    """A GP race with globals set before it (choice: {name: value}, e.g. the
    roulette's g_roundItemChoices[i] and g_characterId), the player on
    autodrive (or what drive sends) pressing the item button every
    use_every seconds."""
    run = B.Run(args, name, [B.MENU_PROBE] + probes, env=gfx_env(args))
    try:
        run.to_race(choice, limit=600 if args.gfx else 300)
        run.wait_race_started(600 if args.gfx else 120)
        run.send(*drive)
        end = time.time() + limit
        while time.time() < end and not B.race_ended(run):
            run.send("press item 4")
            time.sleep(use_every)
            if until and until(run):
                break
    finally:
        run.stop()
    return run


def items(*names):
    return {"g_roundItemChoices[%d]" % i: n for i, n in enumerate(names)}


def check_rank_local(args):
    """IsLocalSlot (RankLog.cpp): the range test `slot < 0 && slot > 3` is
    never true; which slots ask decides whether that matters."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "RankLog.cpp")
    seen = {"name": "slot", "loc": line(f, "    if (g_gameMode != GAMEMODE_VS) {", "static unsigned char IsLocalSlot(int slot) {"),
            "vals": {"slot": "slot"}}
    wall = {"name": "wall", "loc": line(f, "        g_wallHits++;", "void clRankLog::OnWallHit(int slot)"),
            "vals": {"slot": "slot"}}
    box = {"name": "box", "loc": line(f, "        g_itemboxHitPending = 1;", "void clRankLog::OnItemBoxHit(int slot)"),
           "vals": {"slot": "slot"}}
    run = gp_race(args, "rank-local", [seen, wall, box], after=60)
    slots = sorted({r["slot"] for r in run.records("slot")})
    if not slots:
        rep.unseen("other karts counted as the player", "no statistics call in the race")
        return rep
    counted = sorted({r["slot"] for r in run.records("wall") + run.records("box")})
    rep.agree("the test never turns a slot away, but in a GP race only the player's kart (slot 0) asks, so nothing changes",
              slots == [0] and counted in ([], [0]),
              "slots asked about %s; counted for slots %s (wall hits %d, item boxes %d)"
              % (slots, counted, len(run.records("wall")), len(run.records("box"))))
    return rep


def check_cam_shake(args):
    """PlayCamShake (playcamera.cpp): nothing sets the shake's timer, so the
    race camera never shakes."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "playcamera.cpp")
    probes = [{"name": "tick", "loc": line(f, "    if (shake.IsActive() != 0) {", "void clPlayCamera::StepSimple("),
               "vals": {"timer": "shake.timer"}},
              {"name": "tick", "loc": line(f, "    if (shake.IsActive() != 0) {", "void clPlayCamera::Tick("),
               "vals": {"timer": "shake.timer"}},
              {"name": "step", "loc": "PlayCamShake::Step"}]
    run = gp_race(args, "cam-shake", probes, after=60)
    ticks = run.records("tick")
    if not ticks:
        rep.unseen("the shake timer stays 0", "the race camera did not step")
        return rep
    timers = sorted({r["timer"] for r in ticks})
    rep.agree("the shake timer is 0 in every camera step of a GP race and PlayCamShake::Step never runs",
              timers == [0] and not run.records("step"),
              "%d camera steps, timer values %s, Step ran %d times" % (len(ticks), timers, len(run.records("step"))))
    return rep


def check_high_beam(args):
    """Item_HighBeam_UpdateBeam: with a wall less than 5 in front of the lamp
    the nearer light spot (fx[3]) is neither moved nor hidden."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "HighBeamItem.cpp")
    near = {"name": "near", "loc": line(f, "        float nearReach = reach - 5.0f;"),
            "vals": {"obj": "(unsigned long)self", "reach": "reach", "vis": "beam->slot.visible",
                     "x": "beam->pos.x", "z": "beam->pos.z"}}
    # autodrive to the first box; once the lamp is lit, full throttle and
    # full lock into the wall on the left
    turned = []

    def into_wall(r):
        if not turned and r.records("near"):
            r.send("autodrive off", "accel 1", "steer -1")
            turned.append(1)
        return sum(1 for x in r.records("near") if x["reach"] < 5) >= 20

    run = race_with(args, "high-beam", items("ITEM_HIGH_BEAM", "ITEM_HIGH_BEAM", "ITEM_HIGH_BEAM"), [near],
                    until=into_wall, limit=150, use_every=0.5)
    rs = run.records("near")
    nxt = {}
    for r in rs:
        nxt.setdefault((r["obj"], r["f"] - 1), r)
    short = [(r, nxt[(r["obj"], r["f"])]) for r in rs if r["reach"] < 5 and (r["obj"], r["f"]) in nxt]
    if not short:
        rep.unseen("the near spot stays where it was", "%d beam frames, none with a wall nearer than 5 (nearest %.1f)"
                   % (len(rs), min([r["reach"] for r in rs] or [0])))
        return rep
    kept = [r for r, n in short if (r["vis"], r["x"], r["z"]) == (n["vis"], n["x"], n["z"])]
    shown = [r for r, _ in short if r["vis"]]
    rep.agree("with a wall nearer than 5 the near spot keeps last frame's place and visibility",
              len(kept) == len(short),
              "%d lamp frames, %d with reach < 5: spot unchanged in %d; it was still shown in %d of them%s"
              % (len(rs), len(short), len(kept), len(shown),
                 "" if shown else " (driving into a wall, the height test hid it further out, so nothing stayed on screen)"))
    return rep
    kept = [r for r, p in short if (r["vis"], r["x"], r["z"]) == (p["vis"], p["x"], p["z"])]
    shown = [r for r, _ in short if r["vis"]]
    rep.agree("with a wall nearer than 5 the near spot keeps last frame's place and visibility",
              len(kept) == len(short),
              "%d lamp frames, %d with reach < 5: spot unchanged in %d; it was still shown in %d of them%s"
              % (len(rs), len(short), len(kept), len(shown),
                 "" if shown else " (driving into a wall, the height test hid it further out, so nothing stayed on screen)"))
    return rep


def check_demo_kp_wind(args):
    """clCGameDemoKP::Update: the test for fading the winds out,
    `time >= 90 || time <= 125`, is always true, so the fade is worked out
    on every frame of the Bowser challenge's demo (clamped, nothing shows)."""
    import bug_check_top
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clCGameDemoKP.cpp")
    fade = {"name": "fade", "loc": line(f, "        JObjTree_SetAdjustColorAlpha(a, 255 - level);", "static inline void FadeParts("),
            "vals": {"time": "(float)time", "level": "level"}}
    run = bug_check_top.challenge(args, "demo-kp-wind", 13, [fade], secs=5, drive=False)
    rs = run.records("fade", race_only=False)
    if not rs:
        rep.unseen("the fade test is always true", "the Bowser challenge's demo did not run")
        return rep
    out = [r for r in rs if not 120 <= r["time"] <= 125]
    rep.agree("the fade line runs on demo frames outside 120-125 too (the test is always true), and there the level is 0 or 255",
              bool(out) and all(r["level"] in (0, 255) for r in out),
              "%d frames, time %.0f to %.0f; %d outside 120-125, levels there %s"
              % (len(rs), min(r["time"] for r in rs), max(r["time"] for r in rs), len(out), sorted({r["level"] for r in out})))
    return rep


def check_lap_frame(args):
    """PathManager::UpdateAll: at the line the lap that ends gets the part t
    of the crossing frame and the next lap starts at 1 - t, but the same
    frame's full 1/60 is then added to the new lap as well, so every lap
    after the first is one frame too long (a time-attack race to its end)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "PathManager.cpp")
    cross = {"name": "cross", "loc": line(f, "                e->lapTimes[e->lap] += FRAME_TIME*t;"), "cond": "e == own",
             "vals": {"lap": "e->lap", "before": "e->lapTimes[e->lap]", "t": "t"}}
    run = B.Run(args, "lap-frame", [B.MENU_PROBE, cross], env=gfx_env(args))
    try:
        run.to_race(presses=B.TA_PRESSES)
        run.wait_race_started()
        run.send("autodrive on plain")
        B.wait_race_end(run, 400)
    finally:
        run.stop()
    cs = run.records("cross")
    if len(cs) < 2:
        rep.unseen("each lap after the first is a frame too long", "fewer than two laps ended")
        return rep
    extra = []
    for a, b in zip(cs, cs[1:]):
        # the line is crossed at (frame - 1 + t) in frames; the lap's time is its
        # 'before' at the next crossing plus that crossing's t
        true = (b["f"] - 1 + b["t"]) - (a["f"] - 1 + a["t"])
        game = (b["before"] + b["t"] / 60.0) * 60.0
        extra.append(game - true)
    rep.agree("each lap after the first is counted one frame too long", all(abs(x - 1.0) < 0.05 for x in extra),
              "laps %s: game minus true time, in frames: %s" % ([c["lap"] + 1 for c in cs[1:]],
                                                                 [round(x, 3) for x in extra]))
    return rep


CHECKS = {
    "demo-kp-wind": check_demo_kp_wind,
    "high-beam": check_high_beam,
    "rank-local": check_rank_local,
    "cam-shake": check_cam_shake,
    "lap-frame": check_lap_frame,
}
