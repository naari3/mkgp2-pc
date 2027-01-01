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
    """file:line of a source line (path absolute or from the repository root;
    a patched unit's copy is used as the build compiled it)."""
    rel = os.path.relpath(path, ROOT)
    return "%s:%d" % (os.path.basename(path), B.line_after(rel, after, text) if after else B.line_of(rel, text))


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
        run.send("autodrive on plain")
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


def versus(args, name, probes, course=None, limit=90):
    """Two linked copies under gdb (network versus, the first up is the host)
    through the menus to a race on autodrive, limit seconds of it. course:
    the course both cabinets choose (g_courseSelection, by the wheel)."""
    runs = []
    try:
        for k in range(2):
            env = {"MKGP2PC_LINK_MODE": "network", "MKGP2PC_HZ": "60", "MKGP2PC_LINK_PORT": str(args.control + 310),
                   "MKGP2PC_LINK_PACE": "0"}
            env.update(gfx_env(args, k))
            runs.append(B.Run(args, "%s%d" % (name, k + 1), probes, env=env, port_offset=k))
            time.sleep(3)
        for r in runs:
            r.send("wait 600", "coin")
        end = time.time() + (900 if args.gfx else 400)
        while time.time() < end:
            st = [r.status() for r in runs]
            if all(d.get("flow") == "4" for d in st):
                for r, d in zip(runs, st):
                    r.race_from = int(d["retrace"])
                break
            for r, d in zip(runs, st):
                if course is not None and d.get("scene") in ("23", "25"):
                    sel = int(r.send("u32 g_courseSelection")[1][0].split()[-1], 16)
                    if sel != course:
                        r.send("press %s 4" % ("right" if sel < course else "left"), "wait 15")
                        continue
                r.send("press item 4")
            time.sleep(0.7)
        for r in runs:
            r.wait_race_started(600 if args.gfx else 300)
            r.send("autodrive on plain")
        end = time.time() + limit
        while time.time() < end:
            time.sleep(min(15, max(0, end - time.time())))
            print("  " + " | ".join("retrace %s flow %s link_error %s" % (d.get("retrace"), d.get("flow"), d.get("link_error"))
                                    for d in (r.status() for r in runs)), flush=True)
    finally:
        for r in runs:
            r.stop()
    return runs


def check_vs_cpu(args):
    """The versus host's think box (clEnemyThinkBoxVSsvr) for the computer
    karts: every kart draws its items from kart 0's list, and the test for
    a computer DK ahead never holds, so the reference kart is always the
    first one."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clEnemyThinkBox.cpp")
    item = {"name": "vsitem", "loc": line(f, "            ctrl->SetPendingItem(item);", "void clEnemyThinkBoxVSsvr::UpdateKart("),
            "vals": {"kart": "kart", "item": "item", "list": "(int)(items - g_aiItemLists[0].ids)",
                     "own": "g_clEnemyParam->itemListIds[kart]", "first": "g_clEnemyParam->itemListIds[0]"}}
    speed = {"name": "vsspeed", "loc": line(f, "        if (usePrimary)", "void clEnemyThinkBoxVSsvr::CalcTargetSpeed("),
             "vals": {"kart": "kart", "use": "usePrimary", "rank": "drank"}}
    runs = versus(args, "vs-cpu", [B.MENU_PROBE, item, speed], limit=120)
    items = [r for run in runs for r in run.records("vsitem")]
    speeds = [r for run in runs for r in run.records("vsspeed")]
    if not items:
        rep.unseen("every computer kart draws from kart 0's list", "no computer kart took an item box in the versus race")
    else:
        own = sorted({(r["kart"], r["own"]) for r in items})
        rep.agree("every computer kart draws from kart 0's list",
                  len({r["list"] for r in items}) == 1 and len({r["first"] for r in items}) == 1,
                  "%d items given; list drawn from (offset in ints) %s; kart 0's list id %s"
                  % (len(items), sorted({r["list"] for r in items}), sorted({r["first"] for r in items})))
        # FillItemListIds picks each kart's list with PseudoRandom_NextIndex, which in versus returns the
        # frame's shared seed: every kart gets the same list, so drawing from kart 0's changes nothing
        rep.add("the computer karts' own lists in versus", "no effect" if len({o for _, o in own}) == 1 else "DIFFERS",
                "karts and their own list ids %s: all the same (PseudoRandom_NextIndex gives the frame's shared "
                "seed in versus), so kart 0's list is each kart's own" % own)
    if not speeds:
        rep.unseen("the computer DK test never holds", "CalcTargetSpeed was not reached")
    else:
        rep.agree("usePrimary stays 1 (the test of a computer DK ahead compares the kart's rank with itself)",
                  all(r["use"] == 1 for r in speeds),
                  "%d calls, karts %s, ranks %s, usePrimary %s" % (
                      len(speeds), sorted({r["kart"] for r in speeds}), sorted({r["rank"] for r in speeds}),
                      sorted({r["use"] for r in speeds})))
    return rep


def check_vs_course(args):
    """The versus course screen moves the agreed course to the middle; its
    page test is this cabinet's own selection > 8, so with course 8 (on the
    second page) chosen the row starts 640 pixels off."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "flow_course.cpp")
    pick = {"name": "pick", "loc": line(f, "    if (selection > 8) {", "inline void clFlowCourse::MovePickToCenter() {"),
            "vals": {"selection": "selection", "selected": "selected", "timer": "timer",
                     "layoutx": "g_courseRowLayouts[selected].x"}}
    runs = versus(args, "vs-course", [B.MENU_PROBE, pick], course=8, limit=5)
    rs = [dict(r, cab=k) for k, run in enumerate(runs) for r in run.records("pick", race_only=False)]
    if not rs:
        rep.unseen("course 8 page test", "the pick did not move")
        return rep
    eight = [r for r in rs if r["selected"] == 8]
    rep.agree("with course 8 agreed and chosen, the test (selection > 8) fails, so the row moves from its first-page place",
              bool(eight) and all(r["selection"] == 8 for r in eight),
              "%d frames of the move; (cabinet, own selection, agreed) %s; row x %s"
              % (len(rs), sorted({(r["cab"], r["selection"], r["selected"]) for r in rs}), sorted({r["layoutx"] for r in rs})))
    return rep


def card_run(args, name, probes, card, cup=None, plays=1, limit=900):  # cup: a CUP_* name
    """One copy under gdb with the card unit on and card in its slot. Each
    play: a coin, the card, the item button through the screens (cup: set
    on the round screen, before the round is decided), and for all but the
    last play the race on autodrive to the title, so the card is written."""
    env = dict(gfx_env(args), MKGP2PC_CARD="1")
    if not args.gfx:
        env["MKGP2PC_FAST"] = "1"
    run = B.Run(args, name, probes, env=env)
    shutil.copy(card, os.path.join(run.work, "card.bin"))
    try:
        run.send("wait 600")
        for play in range(plays):
            last = play == plays - 1
            run.send("coin", "wait 20", "card", "wait 120")
            end, moved, raced = time.time() + limit, False, False
            while time.time() < end:
                d = run.status()
                if d.get("flow") == "4":
                    if last:
                        run.race_from = int(d["retrace"])
                        break
                    if not raced and d.get("race_started") == "1":
                        run.send("autodrive on plain")
                        raced = True
                elif raced and d.get("flow") == "3" and d.get("scene") == "2":
                    break
                if cup and not moved and d.get("scene") == "27":
                    run.mailbox("set var g_cupId = %s" % cup)
                    moved = run.mailbox_done()
                run.send("press item 4", "wait 40")
            else:
                raise RuntimeError("%s: play %d did not get through" % (name, play + 1))
    finally:
        run.stop()
    return run


def check_last_items(args):
    """With a card: the item screen asks whether to take the last items
    again. The test that the player owns them looks three times at the first
    one, and the two answers appear at once (integer fade)."""
    rep = Report("original_bugs.md")
    if not args.card:
        rep.unseen("last items prompt", "needs --card (a card the game wrote, e.g. by card_life.py)")
        return rep
    own = {"name": "own", "loc": "clFlowItem.cpp:%d" % B.line_of("src/game/clFlowItem.cpp", "                ok = player->HasItem(id);"),
           "vals": {"i": "i", "id": "id", "s0": "player->selected[0]", "s1": "player->selected[1]",
                    "s2": "player->selected[2]"}}
    fade = {"name": "fade", "loc": "clFlowItem.cpp:%d" % B.line_of("src/game/clFlowItem.cpp", "        groups[ASK_NEW]->sprite->alpha = alpha;"),
            "vals": {"timer": "timer", "alpha": "alpha"}}
    run = card_run(args, "last-items", [B.MENU_PROBE, own, fade], args.card, cup="CUP_KP", plays=2)  # Koopa cup: items chosen
    rs = run.records("own", race_only=False)
    if not rs:
        rep.unseen("the three checks look at the first item", "the item screen did not check the last items")
    else:
        frames = {}
        for r in rs:
            frames.setdefault(r["f"], []).append(r)
        full = [v for v in frames.values() if len(v) == 3]
        rep.agree("the three passes all look at the first of the last items",
                  bool(full) and all(len({r["id"] for r in v}) == 1 for v in full),
                  "per check: (last items, item ids checked in passes 0-2) %s"
                  % [((v[0]["s0"], v[0]["s1"], v[0]["s2"]), [r["id"] for r in v]) for v in frames.values()])
    fs = run.records("fade", race_only=False)
    if not fs:
        rep.unseen("the answers' fade-in", "the question was not asked")
    else:
        rep.agree("the answers do not fade: alpha 0 until frame 5, then 1",
                  {round(r["alpha"], 3) for r in fs} <= {0.0, 1.0},
                  "(frame of the question, alpha) %s" % sorted({(r["timer"], round(r["alpha"], 3)) for r in fs}))
    return rep


def check_overtake(args):
    """PathManager::UpdateAll: the voice for a gained place never plays,
    because the test compares the player's entry with its own rank - 1."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "PathManager.cpp")
    test = {"name": "gained", "loc": line(f, "                if (entries[i].rank == e->rank - 1) {"),
            "vals": {"i": "i", "j": "j", "rank": "e->rank", "other": "entries[j].rank"}}
    voice = {"name": "voice", "loc": line(f, "                        e->item->PlayOvertakeVoice();")}
    place = {"name": "place", "loc": line(f, "    g_finalRacePosition = own->rank;"), "cond": "g_finalRacePosition != own->rank",
             "vals": {"was": "g_finalRacePosition", "now": "own->rank", "improved": "own->rankImproved"}}
    run = B.Run(args, "overtake", [B.MENU_PROBE, test, voice, place], env=gfx_env(args))
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain")
        B.wait_race_end(run, 600)
    finally:
        run.stop()
    gained = run.records("gained")
    moves = [r for r in run.records("place") if 0 <= r["was"] < r["now"] + 8 and r["now"] < r["was"]]
    if not gained:
        if moves:
            rep.agree("the player gains places, the test never finds the kart passed, and the voice never plays",
                      not run.records("voice"),
                      "%d places gained, but rankImproved was %s then, so the test was never reached" % (
                          len(moves), sorted({r["improved"] for r in moves})))
        else:
            rep.unseen("no voice for a gained place", "the player gained no place")
        return rep
    places = sorted({(r["rank"] + 1, r["rank"]) for r in gained})
    rep.agree("the player gains places, the test never finds the kart passed, and the voice never plays",
              not run.records("voice"),
              "%d frames with a gained place (%s); the voice played %d times" % (
                  len(gained), ", ".join("%d to %d" % (a + 1, b + 1) for a, b in places), len(run.records("voice"))))
    return rep


def check_land_smoke(args):
    """KartFx_LandSmoke_Update: every puff of a landing gets 0.4 or 0.45 as
    its size, whatever size DispatchLandingFx dealt it. Needs --gfx: the
    no-graphics build runs no kart effects."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "DrawEffectKartFx.cpp")
    puff = {"name": "puff", "loc": line(f, "        self->slot.alpha = 3.0f * self->work.landPuff.strength;"),
            "vals": {"scale": "self->scale", "size": "self->work.landPuff.size", "outer": "self->work.landSmoke.outer"}}
    land = {"name": "land", "loc": "DrawEffect::DispatchLandingFx", "cond": "fx->pendingTireStrength >= 0.2f",
            "vals": {"strength": "fx->pendingTireStrength", "active": "active", "t0": "fx->terrain[0]", "t1": "fx->terrain[1]"}}
    run = B.Run(args, "land-smoke", [B.MENU_PROBE, puff, land], env=gfx_env(args))
    try:
        run.to_race()
        run.wait_race_started()
        run.send("autodrive on plain")
        end = time.time() + 300
        while time.time() < end and not B.race_ended(run) and len(run.records("puff")) < 200:
            time.sleep(1)
    finally:
        run.stop()
    rs = run.records("puff")
    if not rs:
        rep.unseen("landing puffs all one size", "no landing puff")
        return rep
    scales = sorted({round(r["scale"], 4) for r in rs})
    sizes = sorted({round(r["size"], 3) for r in rs})
    rep.agree("a puff's size is 0.4 or 0.45, never the size it was dealt", set(scales) <= {0.4, 0.45} and len(sizes) > 1,
              "%d puffs; dealt sizes %s; scales set %s" % (len(rs), sizes, scales))
    return rep


def check_flow_ring(args):
    """FlowTimer_UpdateDigits: the menus' countdown ring never uses its
    first sprite, because the previous second is never below -1."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clFlow.cpp")
    sec = {"name": "second", "loc": line(f, "            g_flowTimerSecond = (signed char)integral;"),
           "vals": {"prev": "g_flowTimerSecond", "now": "(int)integral", "ring": "g_flowTimerRingStyle"}}
    run = B.Run(args, "flow-ring", [B.MENU_PROBE, sec], env=gfx_env(args))
    try:
        run.send("wait 600", "coin", "coin")
        run.send("wait 3000")
    finally:
        run.stop()
    rs = run.records("second", race_only=False)
    if not rs:
        rep.unseen("ring 0 never used", "no countdown shown")
        return rep
    rep.agree("the previous second is never below -1, so ring 0 (RING_START) is never picked",
              min(r["prev"] for r in rs) >= -1 and 0 not in {r["ring"] for r in rs},
              "%d second changes; previous seconds from %d; rings picked %s" % (
                  len(rs), min(r["prev"] for r in rs), sorted({r["ring"] for r in rs})))
    return rep


def check_attract_title(args):
    """clCSPartsTitle::Update: the attract title page never fades in, the
    fade-in alpha is overwritten at once."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clCSSceneAttract.cpp")
    t = {"name": "title", "loc": line(f, "    if (timer >= duration) {", "void clCSPartsTitle::Update() {"),
         "vals": {"timer": "timer", "alpha": "alpha", "duration": "duration"}}
    run = B.Run(args, "attract-title", [t], env=gfx_env(args))
    try:
        end = time.time() + 400
        while time.time() < end and len(run.records("title", race_only=False)) < 60:
            run.send("wait 600")
    finally:
        run.stop()
    rs = run.records("title", race_only=False)
    if not rs:
        rep.unseen("attract title does not fade in", "the attract loop did not reach the title page")
        return rep
    first = [r for r in rs if r["timer"] <= 30]
    rep.agree("the first frames of the title page have alpha 0 (shown in full), no fade-in",
              first and all(r["alpha"] == 0 for r in first),
              "%d title frames; alpha over timer 1-30: %s" % (len(rs), sorted({round(r["alpha"], 3) for r in first})))
    return rep


def probe_items(args, name, items, probes, want=None, limit=300, use_every=1.0):
    """A GP race with items, ended early once want(run) holds."""
    return item_race(args, name, items, probes, use_every=use_every, limit=limit, until=want)


def check_hit_voice(args):
    """HitMessageOverlay_Show: Waluigi (11) and Mametchi (12) read past the
    11 entries of g_hitCharaSE into g_hitMessageScales, whose words
    SoundMgr_PlaySE masks to sounds above its 0x1EA. Read from the build
    (the port keeps the console's data order in .mw_rodata)."""
    rep = Report("original_bugs.md")
    out = subprocess.run(["gdb", "-q", "-batch", "-ex", "p/x ((int*)g_hitCharaSE)[11]", "-ex", "p/x ((int*)g_hitCharaSE)[12]",
                          "-ex", "info symbol (char*)g_hitCharaSE+44", args.exe], capture_output=True, text=True).stdout
    words = [int(w, 16) for w in __import__("re").findall(r"= (0x[0-9a-f]+)", out)]
    sym = out.strip().splitlines()[-1] if out.strip() else ""
    rep.agree("entries 11 and 12 are g_hitMessageScales' 1.3f and 1.0f; masked to 0x07A66666, 0x07800000, no sound",
              words == [0x3FA66666, 0x3F800000] and "g_hitMessageScales" in sym,
              "%s; %s" % (", ".join("0x%08X" % w for w in words), sym))
    return rep


def check_tibikko(args):
    """Item_TibikkoGusuri_HitRebound: the burst sound starts three times,
    once per puff."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_TibikkoGusuri.cpp")
    se = {"name": "se", "loc": line(f, "            SoundMgr_PlaySE_Positional(SE_ITEM_BURST, self->position);",
                                     "void Item_TibikkoGusuri_HitRebound("),
          "vals": {"obj": "(unsigned long)self", "i": "i"}}
    run = probe_items(args, "tibikko", ["ITEM_TIBIKKO_GUSURI"] * 3, [se],
                      want=lambda r: len(by_object(r.records("se"))) >= 3)
    rs = run.records("se")
    if not rs:
        rep.unseen("burst sound three times", "no shrink potion hit a kart")
        return rep
    per = [len(v) for v in by_object(rs).values()]
    rep.agree("each rebound starts SE_ITEM_BURST three times", set(per) == {3}, "%d rebounds; sounds each %s" % (len(per), per))
    return rep


def check_gummi(args):
    """Item_GunyaGummi: SE_ITEM_HIT twice at a wall (Thrown); the bounce's
    size wobble is taken off at 0.2 and put on at 0.1 (BounceInPlace)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_GunyaGummi.cpp")
    wall = {"name": "wall", "loc": line(f, "        SoundMgr_PlaySE_Positional(SE_ITEM_HIT, self->position);",
                                         "        Item_BounceOffWall(0.05f, 2.0f, self, wallResult, SE_ITEM_HIT, HITFX_MEDIUM);"),
            "vals": {"obj": "(unsigned long)self"}}
    a = {"name": "before", "loc": line(f, "    self->scale /= 0.2f * sinf(work->angle) + 1.0f;", "void Item_GunyaGummi_BounceInPlace("),
         "vals": {"obj": "(unsigned long)self", "scale": "self->scale"}}
    b = {"name": "after", "loc": line(f, "    int hit = self->CheckCollision();", "void Item_GunyaGummi_BounceInPlace("),
         "vals": {"obj": "(unsigned long)self", "scale": "self->scale"}}
    run = probe_items(args, "gummi", ["ITEM_GUNYA_GUMMI"] * 3, [wall, a, b],
                      want=lambda r: len(r.records("wall")) >= 2 and len(r.records("after")) >= 100)
    w = run.records("wall")
    if w:
        rep.agree("at a wall SE_ITEM_HIT starts a second time after Item_BounceOffWall", True,
                  "%d wall bounces reached the second start" % len(w))
    else:
        rep.unseen("SE_ITEM_HIT twice at a wall", "no gummy met a wall")
    bef = {(r["obj"], r["f"]): r["scale"] for r in run.records("before")}
    ratios = [r["scale"] / bef[(r["obj"], r["f"])] for r in run.records("after") if bef.get((r["obj"], r["f"]))]
    if len(ratios) >= 18:
        prod = 1.0
        for x in ratios[:18]:
            prod *= x
        rep.agree("the wobble does not cancel over a turn: the size drifts (EaseScale pulls it back)",
                  abs(prod - 1) > 0.01, "%d bouncing frames; one turn (18 frames) multiplies the size by %.3f; per frame %.3f to %.3f"
                  % (len(ratios), prod, min(ratios), max(ratios)))
    else:
        rep.unseen("the bounce's size drifts", "fewer than 18 bouncing frames")
    return rep


def check_egg(args):
    """Item_Tick_NazoNoTamago: outside versus the egg's contents are a
    random 0-15 modulo 3 (the empty egg 6 in 16)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_NazoNoTamago.cpp")
    c = {"name": "egg", "loc": line(f, "        self->SetState(ITEM_STATE_ACTIVE);", "                work->contents = Rand_RangeIntMax(15) % EGG_CONTENTS;"),
         "vals": {"contents": "work->contents"}}
    r15 = {"name": "rand", "loc": line(f, "                work->contents = Rand_RangeIntMax(15) % EGG_CONTENTS;")}
    run = probe_items(args, "egg", ["ITEM_NAZO_NO_TAMAGO"] * 3, [c, r15], want=lambda r: len(r.records("egg")) >= 30, limit=400)
    rs = run.records("egg")
    if not rs:
        rep.unseen("egg contents 6/5/5 in 16", "no egg opened")
        return rep
    n = [sum(1 for r in rs if r["contents"] == k) for k in range(3)]
    rep.agree("contents come from the random line, 0 to 2", len(run.records("rand")) == len(rs) and set(r["contents"] for r in rs) <= {0, 1, 2},
              "%d eggs: contents 0/1/2 = %s (too few to see 6:5:5)" % (len(rs), n))
    return rep


def check_dossun(args):
    """Item_Dossun_HeldOrFly: a deflected Dossun calls CheckCollision a
    second time to see that it was deflected."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "ItemObject_Dossun.cpp")
    second = {"name": "second", "loc": line(f, "            if (self->CheckCollision() == ITEMCOLL_DEFLECTED) {", "void Item_Dossun_HeldOrFly("),
              "vals": {"obj": "(unsigned long)self"}}
    run = probe_items(args, "dossun", ["ITEM_DOSSUN"] * 3, [second], want=lambda r: len(r.records("second")) >= 2)
    rs = run.records("second")
    if not rs:
        rep.unseen("CheckCollision twice when deflected", "no Dossun was deflected or blocked")
        return rep
    rep.agree("a deflected or blocked Dossun runs CheckCollision again the same frame", True, "%d times" % len(rs))
    return rep


def check_uso_alarm(args):
    """ItemObject_Tick_UsoAlarm: the blend is set to 0.05 every frame, not
    raised by 0.05."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "ItemObject_Tick.cpp")
    t = {"name": "t", "loc": line(f, "    Vec restOffset = { 0.0f, 15.0f, 10.0f };", "void ItemObject_Tick_UsoAlarm("),
         "vals": {"t": "work->t"}}
    run = probe_items(args, "uso-alarm", ["ITEM_USO_ALARM"] * 3, [t], want=lambda r: len(r.records("t")) >= 60)
    rs = run.records("t")
    if not rs:
        rep.unseen("blend stays 0.05", "no fake alarm used")
        return rep
    vals = sorted({round(r["t"], 4) for r in rs})
    rep.agree("the blend is 0.05 on every frame", vals == [0.05], "%d frames; blend %s" % (len(rs), vals))
    return rep


def check_banana_train(args):
    """Item_BananaTrain_Trail: a hit by a car of the train asks the announcer
    with the train's own target, which it has none of."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_Tick_BananaTrain.cpp")
    hit = {"name": "hit", "loc": line(f, "            self->SayHit(work->driver);", "void Item_BananaTrain_Trail("),
           "vals": {"obj": "(unsigned long)self"}}
    voice = {"name": "voice", "loc": "RaceVoice_OnItemHitKart", "vals": {"kart": "(unsigned long)kart", "target": "(unsigned long)target", "item": "item"}}
    run = probe_items(args, "banana-train", ["ITEM_BANANA_TRAIN"] * 3, [hit, voice], want=lambda r: len(r.records("hit")) >= 2)
    hs = run.records("hit")
    if not hs:
        rep.unseen("a train hit is never called", "no car of the train hit a kart")
        return rep
    frames = {r["f"] for r in hs}
    vs = [v for v in run.records("voice") if v["f"] in frames]
    rep.agree("each train hit asks the announcer with no target kart", vs and all(v["target"] == 0 for v in vs),
              "%d train hits; announcer targets %s" % (len(hs), sorted({hex(v["target"]) for v in vs})))
    return rep


def check_kakukaku(args):
    """DrawEffect::Kakukaku_FollowItem: the two glows of the kart part items
    get alpha 0 after their fade was worked out. Needs --gfx."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "DrawEffectSmokeFx.cpp")
    g = {"name": "glow", "loc": line(f, "                DrawEffect_PlaceChild(group->children[i]);", "void DrawEffect::Kakukaku_FollowItem("),
         "cond": "i != 0 && this->variant != 0", "vals": {"i": "i", "alpha": "group->children[i]->slot.alpha", "variant": "this->variant"}}
    run = probe_items(args, "kakukaku", ["ITEM_KAKUKAKU_TIYA", "ITEM_DEKATIBI_TIYA", "ITEM_ONBORO_HANDLE"], [g],
                      want=lambda r: len(r.records("glow")) >= 200)
    rs = run.records("glow")
    if not rs:
        rep.unseen("the glows have alpha 0", "no kart part item effect (run with --gfx)")
        return rep
    rep.agree("children 1 and 2 are placed with alpha 0", {r["alpha"] for r in rs} == {0.0},
              "%d glow frames, items %s; alpha %s" % (len(rs), sorted({r["variant"] for r in rs}), sorted({r["alpha"] for r in rs})))
    return rep


def menu_run(args, name, probes, choice=None, before="37", presses=None):
    """Through the menus to a race (GP unless presses say otherwise); the
    records of every frame."""
    run = B.Run(args, name, [B.MENU_PROBE] + probes, env=gfx_env(args))
    try:
        run.to_race(choice, before=before, presses=presses, limit=600 if args.gfx else 300)
        run.send("wait 120")
    finally:
        run.stop()
    return run


def check_screen_fade(args):
    """clFlow::Draw: the black sheet between screens passes 255 where
    SprSlot_SetColor wants 0-1; the byte keeps the low 8 bits, so colour 1
    and alpha 1, 26, 51, ... (console: fctiwz + stb). The port converts the
    same float to a byte on another processor. The sheet is the versus
    "please wait" screen: two linked copies."""
    rep = Report("original_bugs.md")
    cond = "g_sprSlotState.red > 2.0f && handle == g_sprSlotHandles[g_sprSlotCount]"
    rgb = {"name": "rgb", "loc": "SpriteHandle_SetRGB", "cond": cond, "vals": {"r": "r", "g": "g", "b": "b", "level": "g_screenFadeLevel"}}
    a = {"name": "alpha", "loc": "SpriteHandle_SetCornerAlpha", "cond": cond, "vals": {"a": "alpha", "level": "g_screenFadeLevel"}}
    runs = versus(args, "screen-fade", [B.MENU_PROBE, rgb, a], limit=5)
    cols = [r for run in runs for r in run.records("rgb", race_only=False)]
    alphas = [r for run in runs for r in run.records("alpha", race_only=False)]
    if not cols:
        rep.unseen("fade sheet colour 1", "no screen fade drawn")
        return rep
    want = {lv: (255 * (255 - lv * 25)) & 0xFF for lv in range(11)}
    rep.agree("the sheet's colour is 1, 1, 1 and its alpha the low byte of 255 x (255 - level x 25)",
              {(r["r"], r["g"], r["b"]) for r in cols} == {(1, 1, 1)} and all(r["a"] == want.get(r["level"]) for r in alphas),
              "%d fade frames; colours %s; alpha by level %s" % (
                  len(cols), sorted({(r["r"], r["g"], r["b"]) for r in cols}),
                  sorted({(r["level"], r["a"]) for r in alphas})))
    return rep


def check_class_confirm(args):
    """clFlowClass::TickConfirm: the flags selectedSpecial and
    indicatorStarted are released as sprite handles; a flag of 1 hides
    sprite handle 1 (the first pool entry)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clFlowClass.cpp")
    pool = "g_SpriteHandlePool[0]"
    before = {"name": "before", "loc": line(f, "        if (selectedSpecial) {", "int clFlowClass::TickConfirm() {"),
              "vals": {"special": "selectedSpecial", "started": "indicatorStarted", "keep": pool + ".keep",
                       "visible": pool + ".visible", "res": pool + ".resId"}}
    after = {"name": "after", "loc": line(f, "        if (extra) {", "        if (indicatorStarted) {"),
             "vals": {"keep": pool + ".keep", "visible": pool + ".visible", "res": pool + ".resId"}}
    run = menu_run(args, "class-confirm", [before, after])
    b, a = run.records("before", race_only=False), run.records("after", race_only=False)
    if not b or not a:
        rep.unseen("flags released as sprite handles", "the class screen was not confirmed")
        return rep
    b, a = b[0], a[0]
    hit = b["special"] == 1 or b["started"] == 1
    rep.agree("with a flag of 1, sprite handle 1 loses keep and visible",
              hit and a["keep"] == 0 and a["visible"] == 0,
              "selectedSpecial %d, indicatorStarted %d; pool entry 0 (resource %d): keep %d -> %d, visible %d -> %d"
              " (already 0 before: nothing seen changes)" % (
                  b["special"], b["started"], b["res"], b["keep"], a["keep"], b["visible"], a["visible"]))
    return rep


def check_roulette_reels(args):
    """clFlowRoulette::Update: the reels stand at 160 and jump to 205 on
    intro frame 8 (integer division) while their alpha fades smoothly. The
    screen follows the versus course screen without a card: two linked
    copies."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clFlowRoulette.cpp")
    y = {"name": "reel", "loc": line(f, "            float alpha = (float)intro / 8.0f;", "int clFlowRoulette::Update() {"),
         "vals": {"intro": "intro", "y": "y"}}
    runs = versus(args, "roulette-reels", [B.MENU_PROBE, y], limit=5)
    rs = [r for run in runs for r in run.records("reel", race_only=False)]
    if not rs:
        rep.unseen("reels jump on frame 8", "no item roulette screen")
        return rep
    ys = sorted({(r["intro"], r["y"]) for r in rs})
    rep.agree("y is 160 for intro 1-7 and 205 at 8", all(r["y"] == (205.0 if r["intro"] >= 8 else 160.0) for r in rs),
              "intro, y: %s" % ys)
    return rep


def check_cup_panel(args):
    """clFlowRound::clFlowRound: preloads kCupPanelResIds[row][0] by the
    course-select row but shows kCupPanelResIds[g_cupId - 1][level]."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clFlowRound.cpp")
    pre = {"name": "pre", "loc": line(f, "    PreloadResource(kCupPanelResIds[cup][0]);"),
           "vals": {"row": "cup", "cupId": "g_cupId", "res": "kCupPanelResIds[cup][0]"}}
    show = {"name": "show", "loc": line(f, "    cupPanel.Show(1212.0f, 187.0f, 1.0f);"),
            "vals": {"res": "cupPanel.resId", "cupId": "g_cupId"}}
    run = menu_run(args, "cup-panel", [pre, show])
    p, sh = run.records("pre", race_only=False), run.records("show", race_only=False)
    if not p or not sh:
        rep.unseen("cup panel preload", "no round screen")
        return rep
    rep.agree("the preloaded panel is not the one shown", p[0]["res"] != sh[0]["res"],
              "cup %d, row %d: preloaded %d, shown %d" % (p[0]["cupId"], p[0]["row"], p[0]["res"], sh[0]["res"]))
    return rep


def check_pooka(args):
    """Item_Pooka_TickFallFade: follows the ground only when directHit is
    set, which only a kart hit does: a falling or timed-out Pooka keeps to
    its own height."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_Pooka.cpp")
    fall = {"name": "fall", "loc": line(f, "    if (work->directHit != 0) {", "static void Item_Pooka_TickFallFade(ItemObject *self, ItemWorkCommon *work) {"),
            "vals": {"obj": "(unsigned long)self", "direct": "work->directHit", "y": "self->position.y"}}
    run = probe_items(args, "pooka", ["ITEM_POOKA"] * 3, [fall], want=lambda r: len(by_object(r.records("fall"))) >= 4)
    rs = run.records("fall")
    if not rs:
        rep.unseen("falling Pooka keeps its height", "no Pooka fell or timed out")
        return rep
    objs = by_object(rs)
    rep.agree("directHit is 0 in the fall and fade, so the ground is never looked up",
              {r["direct"] for r in rs} == {0}, "%d Pookas, %d frames; directHit %s" % (len(objs), len(rs), sorted({r["direct"] for r in rs})))
    return rep


def check_glow_trail(args):
    """Effect_GlowTrail_Update: a glow farther than its limit lands
    magnitude / limit from the item instead of at the limit (the green
    shell's trail). Needs --gfx."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "DrawEffectHitFx.cpp")
    pull = {"name": "pull", "loc": line(f, "                    Vec3_Scale(1.0f / limit, &delta, &delta);", "void Effect_GlowTrail_Update("),
            "vals": {"mag": "magnitude", "limit": "limit"}}
    run = probe_items(args, "glow-trail", ["ITEM_MIDORI_KOURA"] * 3, [pull], want=lambda r: len(r.records("pull")) >= 200)
    rs = run.records("pull")
    if not rs:
        rep.unseen("glows pulled to magnitude / limit", "no glow past its limit (run with --gfx)")
        return rep
    lands = [r["mag"] / r["limit"] for r in rs]
    far = [(r["limit"], l) for l, r in zip(lands, rs) if l > r["limit"]]
    near = sorted(l for l, r in zip(lands, rs) if l <= r["limit"])
    rep.agree("a glow past its limit lands magnitude / limit away: by the shell, or past the limit while the limit is still small",
              bool(near), "%d pulls; %d landed %.2f to %.2f from the shell (median %.2f), inside the limit; %d with a limit of "
              "%.1f to %.1f landed %.1f to %.1f away, past it" % (
                  len(rs), len(near), near[0], near[-1], near[len(near) // 2], len(far),
                  min(f[0] for f in far) if far else 0, max(f[0] for f in far) if far else 0,
                  min(f[1] for f in far) if far else 0, max(f[1] for f in far) if far else 0))
    return rep


def check_nise_coin(args):
    """Item_NiseMarioCoin (Sway): the wrap adds a turn when the angle is
    below 360 degrees (meant: below 0); the next test takes it off again."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "Item_NiseMarioCoin.cpp")
    w = {"name": "wrap", "loc": line(f, "    if (DEG_TO_RAD(360.0f) <= self->rotation.y) {", "static inline void Sway("),
         "vals": {"y": "self->rotation.y"}}
    run = probe_items(args, "nise-coin", ["ITEM_NISE_MARIO_COIN"] * 3, [w], want=lambda r: len(r.records("wrap")) >= 100)
    rs = run.records("wrap")
    if not rs:
        rep.unseen("the wrap adds a turn and takes it off", "no fake coin swayed")
        return rep
    tau = 2 * math.pi
    final = [r["y"] - tau if r["y"] >= tau else r["y"] for r in rs]
    rep.agree("the first test adds a turn to every angle from 0 up, the second takes it off: the angle ends in 0-360 degrees",
              all(0 <= y < tau for y in final) and any(r["y"] >= tau for r in rs),
              "%d frames; angle before the second test %.2f to %.2f rad, after it %.2f to %.2f" % (
                  len(rs), min(r["y"] for r in rs), max(r["y"] for r in rs), min(final), max(final)))
    return rep


def check_kuppa_shell(args):
    """Item_KuppaShell_Held: rolling, the shell's sideways ground slope is
    worked out and dropped, so rotation.z is not set there."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "ItemObject_KuppaShell.cpp")
    lean = {"name": "lean", "loc": line(f, "                self->TurnWithLean();", "void Item_KuppaShell_Held("),
            "vals": {"obj": "(unsigned long)self", "z": "self->rotation.z", "x": "self->rotation.x"}}
    run = probe_items(args, "kuppa-shell", ["ITEM_KUPPA_NO_KOURA"] * 3, [lean], want=lambda r: len(r.records("lean")) >= 60)
    rs = run.records("lean")
    if not rs:
        rep.unseen("the rolling shell does not lean sideways", "no Bowser shell rolled on the ground")
        return rep
    zs = {}
    for r in rs:
        zs.setdefault(r["obj"], set()).add(round(r["z"], 5))
    rep.agree("rotation.z does not change while the shell rolls (pitch x does)", all(len(v) == 1 for v in zs.values()),
              "%d shells, %d frames; rotation.z values per shell %s; x %.2f to %.2f" % (
                  len(zs), len(rs), [sorted(v) for v in zs.values()], min(r["x"] for r in rs), max(r["x"] for r in rs)))
    return rep


def check_course_preload(args):
    """clFlowCourse::clFlowCourse: preloads the thumbnails of the first 9
    of the 16 courses (time attack's course screen)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "flow_course.cpp")
    pre = {"name": "pre", "loc": line(f, "        PreloadResource(g_courseRowLayouts[i].thumb);", "clFlowCourse::clFlowCourse() {"),
           "vals": {"i": "i", "res": "g_courseRowLayouts[i].thumb"}}
    run = menu_run(args, "course-preload", [pre], presses=B.TA_PRESSES)
    rs = run.records("pre", race_only=False)
    if not rs:
        rep.unseen("9 of 16 thumbnails preloaded", "no course screen")
        return rep
    rep.agree("rows 0-8 are preloaded, 9-15 not", sorted({r["i"] for r in rs}) == list(range(9)),
              "rows preloaded %s" % sorted({r["i"] for r in rs}))
    return rep


def check_tlut(args):
    """TEXGetGXTexObjFromPaletteCI: every colour-indexed texture reads
    GX_TLUT0, while Resource_LoadTexUV loads a palette into the slot's own
    TLUT name and LoadSecondTexture into GX_TLUT1. Counts the loads that
    go elsewhere than TLUT0 (those would show another palette)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "SpriteHandle.cpp")
    own = {"name": "own", "loc": line(f, "        GXLoadTlut(&slot->tlutObjs[idx], kTlutNames[(signed char)slot->tlutNames[idx]]);"),
           "vals": {"name": "(int)slot->tlutNames[idx]", "idx": "idx"}}
    second = {"name": "second", "loc": line(f, "        GXLoadTlut(tlut2, GX_TLUT1);")}
    run = B.Run(args, "tlut", [B.MENU_PROBE, own, second], env=gfx_env(args))
    try:
        run.to_race(limit=600 if args.gfx else 300)
        run.wait_race_started()
        run.send("autodrive on plain")
        time.sleep(60)
    finally:
        run.stop()
    loads, s2 = run.records("own", race_only=False), run.records("second", race_only=False)
    o = [r for r in loads if r["name"] != 0]
    if not loads and not s2:
        rep.unseen("palette loaded elsewhere than TLUT0", "neither path loaded a palette (the colour-indexed textures drawn go through LoadFirstTexture, into TLUT0)")
        return rep
    rep.agree("a colour-indexed texture is loaded into a TLUT other than 0 (so it would read TLUT0's palette)", bool(o or s2),
              "menus and 60 s of a race: %d palette loads, %d into a TLUT other than 0 (names %s), %d second-texture loads into TLUT1"
              % (len(loads), len(o), sorted({r["name"] for r in o}), len(s2)))
    return rep


def attract_run(args, name, probes, enough, limit=900):
    """The attract loop from the boot (no coin), MKGP2PC_FAST on the
    no-graphics build, until enough(run) or limit seconds."""
    env = dict(gfx_env(args))
    if not args.gfx:
        env["MKGP2PC_FAST"] = "1"
    run = B.Run(args, name, probes, env=env)
    try:
        end = time.time() + limit
        while time.time() < end and not enough(run):
            run.send("wait 600")
    finally:
        run.stop()
    return run


def check_ranking(args):
    """clCSPartsRanking::Update: the attract ranking page would draw the
    short course's normal record in its reverse row too. Whether the page
    is ever shown: the steps of the attract loop (g_attractStatusEntries,
    read from the build with gdb)."""
    rep = Report("original_bugs.md")
    out = subprocess.run(["gdb", "-q", "-batch", "-ex", "p g_attractStatusEntries", "-ex", "p (int)ATTRACT_RANKING", args.exe],
                         capture_output=True, text=True).stdout
    kinds = [int(k) for k in __import__("re").findall(r"kind = (\d+)", out)]
    ranking = int(out.strip().splitlines()[-1].split("=")[-1])
    rep.add("short course's reverse row repeats the normal record", "not seen",
            "the attract loop's %d steps are kinds %s; ATTRACT_RANKING (%d) is not among them, so the page is never shown"
            % (len(kinds), kinds, ranking))
    return rep


def check_namco(args):
    """clCSPartsNamco::Draw: ends with a second tex.Save() where the
    Nintendo logo's copy restores."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clCSSceneAttract.cpp")
    src, shift = B._compiled(os.path.relpath(f, ROOT))
    lines = open(src, encoding="utf-8").read().split("\n")
    start = next(i for i, l in enumerate(lines) if l.startswith("inline void clCSPartsNamco::Draw() {"))
    saves = [i for i in range(start, start + 40) if lines[i] == "    tex.Save();"]
    end = {"name": "end", "loc": "clCSSceneAttract.cpp:%d" % (saves[1] + 1 + shift)}
    nin = {"name": "nin", "loc": line(f, "    tex.Restore();", "inline void clCSPartsNintendo::Draw() {")}
    run = attract_run(args, "namco", [end, nin], lambda r: len(r.records("end", race_only=False)) >= 30, limit=300)
    e, n = run.records("end", race_only=False), run.records("nin", race_only=False)
    if not e:
        rep.unseen("Namco logo ends with Save", "the Namco logo was not drawn (run with --gfx)")
        return rep
    rep.agree("the Namco logo's Draw ends in the second Save; the Nintendo logo's ends in Restore", True,
              "%d Namco frames reached the closing Save; %d Nintendo frames reached Restore" % (len(e), len(n)))
    return rep


def check_peer_course(args):
    """PeerCourse (clFlowCourse): a peer's round 127 reads
    g_courseRowLayouts[127], past the 18 rows. On the console x is 0 and y
    the word 0x801D8284 (about -2.7e-39); this reads what the port's build
    holds there (with gdb)."""
    rep = Report("original_bugs.md")
    out = subprocess.run(["gdb", "-q", "-batch", "-ex", "p/x *(int*)&g_courseRowLayouts[127].x",
                          "-ex", "p/x *(int*)&g_courseRowLayouts[127].y", args.exe], capture_output=True, text=True).stdout
    words = [int(w, 16) for w in __import__("re").findall(r"= (0x[0-9a-f]+)", out)]
    rep.agree("the row past the table places the hidden icon at about (0, 0), as on the console",
              len(words) == 2 and words[0] == 0 and (words[1] & 0x7F800000) == 0,
              "x, y words in the port: %s (console: 0x00000000, 0x801D8284); both read as 0 or a denormal" % (
                  ", ".join("0x%08X" % w for w in words)))
    return rep


def check_round_tile(args):
    """clFlowRound::CreateTile: the selected tile's offset is flipped for
    index 2 only (tiles 0-3; `j == 2 || j == 4`). Needs --card with rounds 0
    and 1 cleared (veteran_card.py --preset round-2): the round screen then
    opens on the third tile."""
    rep = Report("original_bugs.md")
    if not args.card:
        rep.unseen("tile 2 flipped", "needs --card (veteran_card.py --preset round-2)")
        return rep
    f = os.path.join(SRC, "clFlowRound.cpp")
    pos = {"name": "tile", "loc": line(f, "    slot->spr->SetPos(pos->x, pos->y + dy);", "void clFlowRound::CreateTile("),
           "cond": "dy != 0.0f", "vals": {"index": "index", "dy": "dy", "y": "pos->y"}}
    run = card_run(args, "round-tile", [B.MENU_PROBE, pos], args.card)
    rs = run.records("tile", race_only=False)
    if not rs:
        rep.unseen("tile 2 flipped", "no tile was selected")
        return rep
    seen = sorted({(r["index"], r["dy"], r["y"]) for r in rs})
    others = [(i, d) for i, d, y in seen if i != 2]
    # the probe sees the selected tile only: the other tiles are judged by
    # those the cursor passed over, if any
    rep.agree("the selected tile 2 moves up (dy < 0) where the others move down",
              any(i == 2 and d < 0 for i, d, y in seen) and all(d > 0 for i, d in others),
              "(tile, offset, row y) %s%s" % (seen, "" if others else "; no other tile was selected"))
    return rep


CHECKS = {
    "last-items": check_last_items,
    "vs-cpu": check_vs_cpu,
    "vs-course": check_vs_course,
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
    "overtake": check_overtake,
    "land-smoke": check_land_smoke,
    "flow-ring": check_flow_ring,
    "attract-title": check_attract_title,
    "hit-voice": check_hit_voice,
    "tibikko": check_tibikko,
    "gummi": check_gummi,
    "egg": check_egg,
    "dossun": check_dossun,
    "uso-alarm": check_uso_alarm,
    "banana-train": check_banana_train,
    "kakukaku": check_kakukaku,
    "screen-fade": check_screen_fade,
    "class-confirm": check_class_confirm,
    "roulette-reels": check_roulette_reels,
    "cup-panel": check_cup_panel,
    "pooka": check_pooka,
    "glow-trail": check_glow_trail,
    "nise-coin": check_nise_coin,
    "kuppa-shell": check_kuppa_shell,
    "course-preload": check_course_preload,
    "tlut": check_tlut,
    "ranking": check_ranking,
    "namco": check_namco,
    "peer-course": check_peer_course,
    "round-tile": check_round_tile,
}


def main():
    # more checks in files of their own (bug_check_hi.py: 0x801D0000 and
    # up), so that threads adding checks at the same time do not meet
    import glob
    import importlib
    for path in sorted(glob.glob(os.path.join(os.path.dirname(os.path.abspath(__file__)), "bug_check_*.py"))):
        CHECKS.update(importlib.import_module(os.path.basename(path)[:-3]).CHECKS)
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=None)
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "bug_check"))
    ap.add_argument("--control", type=int, default=29960)
    ap.add_argument("--card", help="a card file the game wrote (card_life.py makes one), for the card checks")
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
    if not os.path.isfile(args.iso):
        ap.error("the game's disc image is needed: --iso or MKGP2_ISO")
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
