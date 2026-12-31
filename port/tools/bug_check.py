#!/usr/bin/env python3
"""Makes the bugs of mkgp2-decomp's docs/notes/original_bugs.md happen in
the running game and measures them (docs/port/behavior_check.md, "Original
bugs").

    python3 -I port/tools/bug_check.py --iso ISO [check ...] [--work DIR]
    python3 -I port/tools/bug_check.py --list

The same machinery as port/tools/behavior_check.py: the no-graphics build
under gdb, breakpoints that log the game's values, the control port to
drive it. Each check prints, per bug, "as written" (the game does what the
entry says), "DIFFERS" or "not seen". With --gfx the graphics build runs
instead (on an Xvfb display) and --shots DIR keeps pictures of the moments
the check names.
"""
import argparse
import math
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import behavior_check as B  # noqa: E402

ROOT = B.ROOT
SRC = os.path.join(ROOT, "src", "game")


class Report(B.Report):
    def agree(self, rule, ok, measured):
        self.add(rule, "as written" if ok else "DIFFERS", measured)


def line(path, text, after=None):
    return "%s:%d" % (os.path.basename(path), B.line_after(path, after, text) if after else B.line_of(path, text))


def gfx_env(args, k=0):
    """The graphics build on its own Xvfb display (as link_soak.py --gfx)."""
    if not args.gfx:
        return {}
    display = ":%d" % (args.display + k)
    if not hasattr(args, "_xvfb"):
        args._xvfb = []
    args._xvfb.append(subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL, start_new_session=True))
    time.sleep(1)
    return {"DISPLAY": display, "MKGP2PC_ALLOW_CPU": "1", "MKGP2PC_BACKEND": os.environ.get("MKGP2PC_BACKEND", "vulkan"),
            "LP_NUM_THREADS": "2"}


def shot(args, run, name, wait=0):
    """A picture of the next frame drawn (--gfx --shots only)."""
    if not (args.gfx and args.shots):
        return None
    os.makedirs(args.shots, exist_ok=True)
    path = os.path.abspath(os.path.join(args.shots, name + ".png"))
    if wait:
        run.send("wait %d" % wait)
    run.send("shot " + path)
    return path


def item_race(args, name, items, probes, use_every=1.0, limit=420, until=None, shots=None):
    """A GP race with the roulette's three slots set to items (ITEM_* names),
    the player on autodrive pressing the item button every use_every seconds.
    until(run) ends it early. shots: {probe name: (picture name, frames)}
    keeps the picture drawn about that many frames after the probe first
    logged (--gfx --shots): while a picture is still wanted, the game is
    photographed every few frames and the nearest one is kept."""
    choice = {"g_roundItemChoices[%d]" % i: it for i, it in enumerate(items)}
    run = B.Run(args, name, [B.MENU_PROBE] + probes, env=gfx_env(args))
    burst = os.path.join(run.work, "burst")
    taken = []  # (frame, path)
    want = dict(shots or {}) if args.gfx and args.shots else {}
    try:
        run.to_race(choice, limit=600 if args.gfx else 300)
        run.wait_race_started(600 if args.gfx else 120)
        run.send("autodrive on")
        end = time.time() + limit
        while time.time() < end and not B.race_ended(run):
            run.send("press item 4")
            stop = time.time() + use_every
            while want and time.time() < stop:
                os.makedirs(burst, exist_ok=True)
                f = int(run.status()["retrace"])
                path = os.path.join(burst, "%07d.png" % f)
                run.send("shot " + path)
                taken.append((f, path))
                for probe, (pic, after) in list(want.items()):
                    rs = run.records(probe)
                    if rs and f > rs[0]["f"] + after + 30:
                        best = min((t for t in taken if t[0] >= rs[0]["f"] + after),
                                   key=lambda t: t[0], default=None)
                        if best and os.path.exists(best[1]):
                            os.makedirs(args.shots, exist_ok=True)
                            shutil.copy(best[1], os.path.join(args.shots, pic + ".png"))
                            print("  picture %s: frame %d, %d after the first record"
                                  % (pic, best[0], best[0] - rs[0]["f"]))
                        del want[probe]
                time.sleep(0.1)
            if until and until(run):
                break
            if not want:
                time.sleep(max(0, stop - time.time()))
    finally:
        run.stop()
    return run


def by_object(records, key="obj"):
    out = {}
    for r in records:
        out.setdefault(r[key], []).append(r)
    return out


def check_cans(args):
    """The cans (ITEM_AKIKAN) on the kart they hit: a 1200-frame timer, set
    to 0 ten frames in whether or not the kart was struck (CheckShakenOff)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_SealMissile.cpp")
    clamp = {"name": "clamp", "loc": line(f, "        CheckShakenOff(work);", "void Item_SealMissile_ClampOn("),
             "vals": {"obj": "(unsigned long)self", "t0": "work->timers[0]", "t2": "work->timers[2]",
                      "shaken": "work->shaken",
                      "kind": "self->kind"}}
    run = item_race(args, "cans", ["ITEM_AKIKAN"] * 3, [clamp], until=lambda r: len(by_object(r.records("clamp"))) >= 4,
                    shots={"clamp": ("cans-on-kart", 3)})
    objs = by_object(run.records("clamp"))
    if not objs:
        rep.unseen("cans fall off at once", "no can clamped on a kart")
        return rep
    lens = [len(v) for v in objs.values()]
    rep.agree("the cans fall off 10 frames after they clamp on, not after 1200", all(n <= 12 for n in lens),
              "%d cans clamped; frames held %s; timer at the start %s" % (len(objs), lens, sorted({v[0]["t0"] for v in objs.values()})))
    return rep


def check_mic(args):
    """The used microphone (ITEM_SUPER_STAR): its fade test compares the
    height limit with phase, which the spin left at 0, so it never fades."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_SuperStar.cpp")
    rise = {"name": "rise", "loc": line(f, "        work->speed += g_superStarRiseAccel;", "void Item_SuperStar_SpinAndRise("),
            "vals": {"obj": "(unsigned long)self", "height": "work->height", "phase": "work->phase",
                     "alpha": "self->sprite.alpha", "limit": "g_superStarFadeHeight"}}
    run = item_race(args, "mic", ["ITEM_SUPER_STAR"] * 3, [rise], limit=300, shots={"rise": ("mic-rising", 40)})
    objs = by_object(run.records("rise"))
    if not objs:
        rep.unseen("the used microphone never fades", "no microphone was used")
        return rep
    last = [v[-1] for v in objs.values()]
    rep.agree("the used microphone never fades: it rises on until the race ends",
              all(r["alpha"] >= 0.99 for v in objs.values() for r in v) and all(r["phase"] == 0 for r in last),
              "%d used; rising frames %s; last heights %s (fade height %s); alpha always %s" % (
                  len(objs), [len(v) for v in objs.values()], [round(r["height"]) for r in last], last[0]["limit"],
                  sorted({round(r["alpha"], 2) for v in objs.values() for r in v})))
    return rep


def check_tacks(args):
    """The three thrown tacks (ITEM_TRIPLE_GABYOU): the pitch table is picked
    by the held item's variant (0), so all three go out level."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "GabyouTriple.cpp")
    throw = {"name": "throw", "loc": line(f, "                        Vec2_RotateY(&c->velocity, &c->velocity, yaws[c->variant]);"),
             "vals": {"v": "c->variant", "held": "self->variant", "vx": "c->velocity.x", "vy": "c->velocity.y",
                      "vz": "c->velocity.z"}}
    run = item_race(args, "tacks", ["ITEM_TRIPLE_GABYOU"] * 3, [throw], until=lambda r: len(r.records("throw")) >= 9)
    rs = run.records("throw")
    if not rs:
        rep.unseen("the three tacks fly level", "no tacks were thrown")
        return rep
    throws = {}
    for r in rs:
        throws.setdefault(r["f"], {})[r["v"]] = round(math.degrees(math.atan2(r["vy"], math.hypot(r["vx"], r["vz"]))), 1)
    rep.agree("the three tacks of a throw go out at the same pitch (the table has 0, -5, -15 degrees)",
              all(len(set(t.values())) == 1 for t in throws.values()) and {r["held"] for r in rs} == {0},
              "%d throws; pitch of tacks 0, 1, 2 in each: %s; held item's variant %s" % (
                  len(throws), [[t.get(k) for k in range(3)] for t in throws.values()], sorted({r["held"] for r in rs})))
    return rep


def check_firecrackers(args):
    """Five firecrackers (ITEM_KANNSYAKU_DAMA) take the first five of seven
    bends (12, 8, 4, 0, -4, -8, -12 degrees), so they lean to one side."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_KannsyakuDama.cpp")
    piece = {"name": "piece", "loc": line(f, "            self->FaceVelocity();", "void Item_KannsyakuDama_PieceFlight("),
             "vals": {"v": "self->variant", "vx": "self->velocity.x", "vz": "self->velocity.z",
                      "dx": "work->dir.x", "dz": "work->dir.z", "obj": "(unsigned long)self"}}
    run = item_race(args, "firecrackers", ["ITEM_KANNSYAKU_DAMA"] * 3, [piece],
                    until=lambda r: len(r.records("piece")) >= 15)
    rs = run.records("piece")
    if not rs:
        rep.unseen("the firecrackers lean to one side", "none thrown")
        return rep
    turn = {}
    for r in rs:
        a = math.degrees(math.atan2(r["vx"], r["vz"]) - math.atan2(r["dx"], r["dz"]))
        a = (a + 180) % 360 - 180
        turn.setdefault(r["v"], []).append(round(a, 1))
    mean = sum(sum(v) for v in turn.values()) / sum(len(v) for v in turn.values())
    rep.agree("five pieces, variants 0-4: turned 12, 8, 4, 0, -4 degrees, on average 4 to one side",
              sorted(turn) == [0, 1, 2, 3, 4] and abs(abs(mean) - 4) < 1.5,
              "turn from the throw by piece %s; mean %.1f" % ({k: sorted(set(v)) for k, v in sorted(turn.items())}, mean))
    return rep


def check_oil(args):
    """The landed oil (ITEM_NEBANEBA_OIL) never makes its pool object, so
    karts only meet the blob."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "NebanebaOilItem.cpp")
    act = {"name": "oil", "loc": "Item_NebanebaOil_Active",
           "vals": {"obj": "(unsigned long)self", "child": "(unsigned long)work->child", "step": "self->step"}}
    hit = {"name": "hitkind", "loc": "ItemObject::DispatchHit", "cond": "this->kind == 0x4A || this->kind == 0x4B",
           "vals": {"kind": "this->kind"}}
    run = item_race(args, "oil", ["ITEM_NEBANEBA_OIL"] * 3, [act, hit], limit=300, shots={"oil": ("oil-landed", 60)})
    del f
    objs = by_object(run.records("oil"))
    if not objs:
        rep.unseen("the oil pool", "no oil landed")
        return rep
    hits = run.records("hitkind")
    rep.agree("the landed oil has no pool object (child stays 0); only the blob hits",
              all(r["child"] == 0 for v in objs.values() for r in v) and all(h["kind"] == 0x4A for h in hits),
              "%d oils, %d frames on the ground, child always %s; hits by kind %s" % (
                  len(objs), sum(len(v) for v in objs.values()),
                  sorted({r["child"] for v in objs.values() for r in v}), sorted({h["kind"] for h in hits})))
    return rep


def check_boxes(args):
    """A broken item box (clItemBox::Idle) comes back the frame after its
    timer was last cleared, not after 3 seconds."""
    rep = Report("original_bugs.md")
    idle = {"name": "idle", "loc": "clItemBox::Idle", "vals": {"obj": "(unsigned long)this", "timer": "this->timer"}}
    run = item_race(args, "boxes", ["ITEM_BANANA"] * 3, [idle], limit=200, use_every=3.0,
                    until=lambda r: len(by_object(r.records("idle"))) >= 12, shots={"idle": ("box-gone", 1)})
    rs = run.records("idle")
    if not rs:
        rep.unseen("item box wait", "no box broken")
        return rep
    gone = []
    for v in by_object(rs).values():
        n = 0
        for a, b in zip(v, v[1:]):
            n += 1
            if b["f"] - a["f"] > 1:
                gone.append(n)
                n = 0
        gone.append(n + 1)
    rep.agree("a broken box comes back two frames after its debris, unless a kart stays on its spot (3 s = 180 frames)",
              max(gone) < 180 and min(gone) <= 2,
              "%d gone spells; frames gone %s" % (len(gone), sorted(gone)[:20]))
    return rep


def check_noko(args):
    """DK challenge: every Koopa starts facing along the path's first
    segment, because the nearest-point search measures point 0 each time."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "nokonoko", "NokoNoko.cpp")
    near = {"name": "noko", "loc": line(f, "    nearest = kNokoNokoPath[best];", "NokoNoko::NokoNoko(Vec *pos)"),
            "vals": {"best": "best", "x": "this->pos.x", "z": "this->pos.z"}}
    run = B.Run(args, "noko", [B.MENU_PROBE, near], env=gfx_env(args))
    try:
        run.to_race({"g_cupId": 10, "g_ccClass": 0}, limit=600 if args.gfx else 300)
        end = time.time() + (600 if args.gfx else 120)
        while time.time() < end and run.status().get("flow") != "15":
            run.send("press item 4")
            time.sleep(0.5)
        shot(args, run, "dk-challenge-koopas", wait=120)
        run.send("accel 1", "wait 120")
        shot(args, run, "dk-challenge-koopas-2", wait=1)
    finally:
        run.stop()
    rs = run.records("noko", race_only=False)
    if not rs:
        rep.unseen("Koopas face the first path segment", "no Koopa made")
        return rep
    rep.agree("every Koopa picks path point 0 as the nearest", {r["best"] for r in rs} == {0},
              "%d Koopas; nearest point picked %s; placed from (%.0f, %.0f) to (%.0f, %.0f)" % (
                  len(rs), sorted({r["best"] for r in rs}), min(r["x"] for r in rs), min(r["z"] for r in rs),
                  max(r["x"] for r in rs), max(r["z"] for r in rs)))
    return rep


def check_bag(args):
    """The laughing bag (ITEM_WARAI_BUKURO) on a kart swings only while it
    laughs: hanging (animation 4) it stays still."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_WaraiBukuro.cpp")
    sw = {"name": "swing", "loc": line(f, "        Swing(self, work);"),
          "vals": {"obj": "(unsigned long)self", "anim": "self->sprite.anim", "angle": "work->angle"}}
    run = item_race(args, "bag", ["ITEM_WARAI_BUKURO"] * 3, [sw], limit=300,
                    until=lambda r: len(r.records("swing")) > 3000, shots={"swing": ("laughing-bag", 30)})
    rs = run.records("swing")
    if not rs:
        rep.unseen("the bag swings only while it laughs", "no bag clung to a kart")
        return rep
    moved = {}
    for v in by_object(rs).values():
        for a, b in zip(v, v[1:]):
            if b["f"] == a["f"] + 1:
                moved.setdefault(a["anim"], [0, 0])[abs(b["angle"] - a["angle"]) > 1e-6] += 1
    rep.agree("hanging (animation 4) the swing angle stands still",
              moved.get(4, [0, 0])[0] > 0 and moved.get(4, [0, 0])[1] == 0,
              "frames still / moving by animation: %s" % {k: tuple(v) for k, v in sorted(moved.items())})
    return rep


def check_mushroom(args):
    """The giant mushroom (ITEM_KYODAIKA_KINOKO) in the hand: its first frame
    takes the largest stretch key (v[1]), and its pulse stops at 101."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "ItemObject_Tick.cpp")
    st = {"name": "stretch", "loc": line(f, "        self->Stretch(m, scaled, stretch);", "void Item_Tick_Mushroom("),
          "vals": {"obj": "(unsigned long)self", "phase": "work->phase", "s0": "stretch[0]", "s1": "stretch[1]", "s2": "stretch[2]"}}
    run = item_race(args, "mushroom", ["ITEM_KYODAIKA_KINOKO"] * 3, [st], use_every=4.0, limit=200,
                    until=lambda r: len(by_object(r.records("stretch"))) >= 3)
    objs = by_object(run.records("stretch"))
    if not objs:
        rep.unseen("giant mushroom stretch", "never held")
        return rep
    firsts = [v[0] for v in objs.values()]
    seconds = [v[1] for v in objs.values() if len(v) > 1]
    rep.agree("the first frame is stretched by the largest key (0.5 x 2.6036 + 0.5 = 1.80 tall), the next starts at 1",
              all(max(r["s0"], r["s1"], r["s2"]) > 1.7 for r in firsts) and all(r["s0"] < 1.2 for r in seconds),
              "%d held; first frame %s; second %s; phase at most %s" % (
                  len(objs), [(round(r["s0"], 3), round(r["s1"], 3), round(r["s2"], 3)) for r in firsts[:3]],
                  [(round(r["s0"], 3), round(r["s1"], 3), round(r["s2"], 3)) for r in seconds[:3]],
                  max(r["phase"] for v in objs.values() for r in v)))
    return rep


def check_banana_voice(args):
    """A banana's hit, block or deflection is followed by RaceVoice_OnItemHeld
    without asking, so the announcer takes it for a held banana."""
    rep = Report("original_bugs.md")
    probes = [{"name": n, "loc": "RaceVoice_" + n, "callers": 2, "vals": {}}
              for n in ("OnItemHitKart", "OnItemBlocked", "OnItemDeflected", "OnItemHeld")]
    run = item_race(args, "banana-voice", ["ITEM_BANANA"] * 3, probes, limit=240,
                    until=lambda r: len(r.records("OnItemHitKart")) >= 10)
    after = {}
    held = [(r["f"], " ".join(r["callers"])) for r in run.records("OnItemHeld")]
    for n in ("OnItemHitKart", "OnItemBlocked", "OnItemDeflected"):
        for r in run.records(n):
            if "Item_Banana" in " ".join(r["callers"]):
                k = after.setdefault(n, [0, 0])
                k[0] += 1
                k[1] += any(f == r["f"] and "Item_Banana" in c for f, c in held)
    if not after:
        rep.unseen("banana announcer call", "no banana hit, block or deflection")
        return rep
    rep.agree("every banana hit, block or deflection is followed in the same frame by OnItemHeld",
              all(a == b for a, b in after.values()),
              "banana events and those followed by OnItemHeld: %s" % {k: tuple(v) for k, v in after.items()})
    return rep


def check_laid(args):
    """Dropped items: their 900-frame life is never read, and the count of
    laid items (g_laidItemTotal) can go below 0 with tacks."""
    rep = Report("original_bugs.md")
    prune = {"name": "laid", "loc": "LaidItems_PruneStale", "vals": {"total": "g_laidItemTotal"}}
    run = item_race(args, "laid", ["ITEM_TRIPLE_GABYOU", "ITEM_BANANA", "ITEM_KANNSYAKU_DAMA"], [prune], limit=300)
    rs = run.records("laid")
    if not rs:
        rep.unseen("laid item count", "never pruned")
        return rep
    totals = [r["total"] for r in rs]
    rep.agree("more than 3 dropped items stay on the course (the count passes 3)", max(totals) > 3,
              "g_laidItemTotal from %d to %d over %d frames" % (min(totals), max(totals), len(rs)))
    if min(totals) < 0:
        rep.agree("the count of laid items goes below 0", True, "lowest %d" % min(totals))
    else:
        rep.unseen("the count of laid items goes below 0", "lowest %d in this race" % min(totals))
    return rep


def check_cpu_timers(args):
    """clEnemyThinkBoxGrandPrix::CalcItemSpeedBonus: the bonk and hit
    timers belong to the think box, so each computer kart's call counts
    them down: five times a frame."""
    rep = Report("original_bugs.md")
    calc = {"name": "calc", "loc": "clEnemyThinkBoxGrandPrix::CalcItemSpeedBonus",
            "vals": {"kart": "kart", "bonk": "this->bonkTimer", "hit": "this->hitTimer"}}
    run = B.Run(args, "cpu-timers", [B.MENU_PROBE, calc])
    try:
        run.to_race()
        B.race_to_end(run, 200)
    finally:
        run.stop()
    rs = run.records("calc")
    per = {}
    for r in rs:
        per.setdefault(r["f"], []).append(r)
    steps = []
    for name in ("bonk", "hit"):
        for fr in sorted(per):
            v = [r[name] for r in per[fr]]
            if len(v) > 1 and v[0] > len(v) and v[-1] > 0:
                steps.append((name, len(v), v[0] - v[-1]))
    if not steps:
        rep.unseen("the timers run once per kart", "no bonk or hit timer ran")
        return rep
    rep.agree("a running timer drops by one for every computer kart in a frame",
              all(d == n - 1 for _, n, d in steps),
              "%d frames with a timer running; (timer, karts that frame, drop from the first kart's call to the last) %s"
              % (len(steps), sorted(set(steps))[:6]))
    return rep


CHECKS = {
    "bag": check_bag,
    "mushroom": check_mushroom,
    "banana-voice": check_banana_voice,
    "laid": check_laid,
    "cpu-timers": check_cpu_timers,
    "cans": check_cans,
    "mic": check_mic,
    "tacks": check_tacks,
    "firecrackers": check_firecrackers,
    "oil": check_oil,
    "boxes": check_boxes,
    "noko": check_noko,
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=None)
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "bug_check"))
    ap.add_argument("--control", type=int, default=29960)
    ap.add_argument("--gfx", action="store_true", help="the graphics build (build/pc-gfx/cmake/mkgp2-gfx) on Xvfb")
    ap.add_argument("--display", type=int, default=140)
    ap.add_argument("--shots", default=None, help="--gfx: keep pictures here")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    if args.exe is None:
        args.exe = os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx") if args.gfx else \
            os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx")
    if args.list or not args.checks:
        for k, fn in CHECKS.items():
            print(f"{k:14} {fn.__doc__.splitlines()[0]}")
        return 0
    try:
        for k in args.checks:
            B.say(k)
            CHECKS[k](args)
    finally:
        for x in getattr(args, "_xvfb", []):
            x.kill()
    return 0


if __name__ == "__main__":
    sys.exit(main())
