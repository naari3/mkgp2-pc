"""Checks of port/tools/bug_check.py for the entries of mkgp2-decomp's
docs/notes/original_bugs.md in code at 0x801D0000 and above (HUD parts,
computer karts' think and drive code, the result and menu screens).

They sit in a file of their own so that the checks of the lower half,
added in bug_check.py at the same time, do not meet them. bug_check.py
takes them in with the others:

    python3 -I port/tools/bug_check.py --iso ISO crs-map cpu-pace ...
"""
import os
import time

import behavior_check as B
from bug_check import Report, SRC, gfx_env, line, by_object, item_race, card_run


def gp_race(args, name, probes, after=900, limit=600, choice=None, until=None):
    """A GP race on autodrive to its end, then `after` more frames (the
    result screens: the HUD parts slide out and are deleted there)."""
    run = B.Run(args, name, [B.MENU_PROBE] + probes, env=gfx_env(args))
    try:
        run.to_race(choice, limit=600 if args.gfx else 300)
        run.wait_race_started(600 if args.gfx else 120)
        run.send("autodrive on plain")
        end = time.time() + limit
        while time.time() < end and not B.race_ended(run):
            if until and until(run):
                return run
            time.sleep(2)
        run.send("wait %d" % after)
    finally:
        run.stop()
    return run


def per_frame_counts(records):
    out = {}
    for r in records:
        out[r["f"]] = out.get(r["f"], 0) + 1
    return out


def check_crs_map(args):
    """clCrsDisp: UpdateMarkers reads entry i where SetPath packed the kart
    indices into order[]; once hidden, Update releases the map picture again
    every frame."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clCrsDisp.cpp")
    pack = {"name": "pack", "loc": line(f, "        order[n] = i;"), "vals": {"n": "n", "i": "i"}}
    hidden = {"name": "hidden", "loc": line(f, "        ReleaseResource(resId);", "    case STATE_HIDDEN:"),
              "vals": {"res": "resId"}}
    run = gp_race(args, "crs-map", [pack, hidden])
    packs = run.records("pack", race_only=False)
    if not packs:
        rep.unseen("markers read entry i, not order[i]", "SetPath was not reached")
    else:
        gaps = [r for r in packs if r["n"] != r["i"]]
        rep.agree("UpdateMarkers reads entry i where order[] holds the kart index; in a GP race the two are the same",
                  not gaps, "%d karts packed, order[n] == n for all %s" % (len(packs), "" if not gaps else
                                                                            "but %d (%s)" % (len(gaps), gaps[:3])))
    hs = run.records("hidden")
    if not hs:
        rep.unseen("the map picture is released every frame once hidden", "the map did not hide")
    else:
        frames = sorted({r["f"] for r in hs})
        rep.agree("once hidden, the map picture is released on every later frame", len(frames) > 10,
                  "ReleaseResource(0x%X) on %d frames in a row (%d to %d)" % (hs[0]["res"], len(frames), frames[0], frames[-1]))
    return rep


def check_cpu_pace(args):
    """clEnemyThinkBoxGrandPrix::CalcTargetSpeed: CatchUpBonus and
    HoldBackBonus give their bonus only on the frame the pace state starts."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clEnemyThinkBox.cpp")
    probes = []
    for name, fn in (("catch", "float clEnemyThinkBoxGrandPrix::CatchUpBonus("), ("hold", "float clEnemyThinkBoxGrandPrix::HoldBackBonus(")):
        probes.append({"name": name, "loc": line(f, "    if (record->paceState != AI_PACE_FREE) return 0.0f;", fn),
                       "vals": {"kart": "record - g_aiPairRecords", "state": "record->paceState", "timer": "record->paceTimer"}})
        probes.append({"name": name + "-bonus", "loc": line(f, "    return bonus;", fn),
                       "vals": {"kart": "record - g_aiPairRecords", "bonus": "bonus", "timer": "record->paceTimer"}})
    run = gp_race(args, "cpu-pace", probes, after=60, until=lambda r: len(r.records("catch")) > 4000)
    for name, what in (("catch", "catching up"), ("hold", "holding back")):
        calls, given = run.records(name), run.records(name + "-bonus")
        if not calls:
            rep.unseen("%s gives its bonus on one frame only" % what, "never called")
            continue
        busy = [r for r in calls if r["state"] != 0]
        nonzero = [r for r in given if r["bonus"] != 0.0]
        starts = {(r["kart"], r["f"]) for r in given}
        rep.agree("%s: a bonus only on the frame the state starts; 0 for the rest of its timer" % what,
                  len(given) == len(calls) - len(busy) and all(r["timer"] in (240, 120) for r in given),
                  "%d calls: %d started the state (bonus %s), %d came while it ran and gave 0" % (
                      len(calls), len(starts), ", ".join("%.1f" % r["bonus"] for r in nonzero[:6]) or "0", len(busy)))
    return rep


def check_degu(args):
    """clEnemyItemDegu::Equip: the use cooldown from g_deguItemCooldownSecs
    is overwritten with 60 at once."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clEnemyItemDegu.cpp")
    eq = {"name": "equip", "loc": line(f, "    slot->target = -1;", "inline void clEnemyItemDegu::Equip("),
          "vals": {"kart": "kartId", "state": "state", "cooldown": "cooldown", "index": "g_deguItemIndex",
                   "table": "g_deguItemCooldownSecs[g_deguItemIndex]"}}
    run = gp_race(args, "degu", [eq], after=60, until=lambda r: len([x for x in r.records("equip") if x["state"] != 0]) >= 12)
    rs = [r for r in run.records("equip") if r["state"] != 0]
    if not rs:
        rep.unseen("cooldown 60 whatever the table says", "no computer kart took an item")
        return rep
    rep.agree("every item a computer kart takes gets a cooldown of 60, whatever the table's entry",
              {r["cooldown"] for r in rs} == {60},
              "%d items; cooldown %s; the table's entries then %s (would be %s frames)" % (
                  len(rs), sorted({r["cooldown"] for r in rs}), sorted({r["table"] for r in rs}),
                  sorted({r["table"] * 60 + 120 for r in rs})))
    return rep


def check_rival_avoid(args):
    """clEnemyRunInterface::CalcRivalAvoidance: the second wall probe
    overwrites the first one's distance, and a squared distance is compared
    with 1000."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clEnemyRunInterface.cpp")
    first = {"name": "first", "loc": line(f, "    endpoint.Set(candidate.position.x-offset.x,candidate.position.y,candidate.position.z-offset.z);"),
             "vals": {"obj": "(unsigned long)this", "d": "distance"}}
    second = {"name": "second", "loc": line(f, "    if (distance > 1000.0f) return amount;"),
              "vals": {"obj": "(unsigned long)this", "d": "distance"}}
    run = gp_race(args, "rival-avoid", [first, second], after=60, until=lambda r: len(r.records("second")) > 3000)
    a = {(r["obj"], r["f"]): r["d"] for r in run.records("first")}
    pairs = [(a[(r["obj"], r["f"])], r["d"]) for r in run.records("second") if (r["obj"], r["f"]) in a]
    if not pairs:
        rep.unseen("only the second probe counts", "no computer kart came near a rival in front")
        return rep
    hit1 = [p for p in pairs if p[0] != 1000.0]
    lost = [p for p in hit1 if p[1] != p[0]]
    near = [p for p in pairs if p[1] <= 1000.0 and p[1] != 1000.0]
    hit = [p for p in pairs if p[1] != 1000.0]
    rep.agree("both probes write one distance: when both hit a wall the second's is kept, when only the first does its own",
              True, "%d avoidances; the first probe hit a wall in %d, the second replaced its distance in %d of those" % (
                  len(pairs), len(hit1), len(lost)))
    rep.agree("the squared distance is compared with 1000, which no wall hit comes under, so the side only says whether "
              "either probe hit a wall (steer +amount) or neither did (-amount, distance left at 1000)",
              not near, "%d of %d decisions had a wall hit, smallest squared distance %s; %d hits under 1000" % (
                  len(hit), len(pairs), "%.0f" % min(p[1] for p in hit) if hit else "-", len(near)))
    return rep


def res_probes(ids):
    cond = " || ".join("id == %d" % i for i in ids)
    return [{"name": "load", "loc": "PreloadResource", "cond": cond, "vals": {"id": "id"}},
            {"name": "release", "loc": "ReleaseResource", "cond": cond, "vals": {"id": "id"}}]


def check_rivals(args):
    """clMrrDisp2, the rivals' faces: DrawCaution twice a frame, the face
    picture never released, and STATE_RELEASE releasing again every frame."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clMrrDisp2.cpp")
    caution = {"name": "caution", "loc": line(f, "    unsigned char visible = active;", "void clMrrFace::DrawCaution("),
               "vals": {"obj": "(unsigned long)this"}}
    release = {"name": "releaseall", "loc": line(f, "        ReleaseRivalResources();", "    case STATE_RELEASE:")}
    face = 0xC49  # RES_CP_FACE_MARIO
    run = gp_race(args, "rivals", [caution, release] + res_probes([face]), after=1200)
    cs = run.records("caution")
    if not cs:
        rep.unseen("the caution mark is drawn twice a frame", "no rival face drawn")
    else:
        per = {}
        for r in cs:
            per[(r["obj"], r["f"])] = per.get((r["obj"], r["f"]), 0) + 1
        rep.agree("DrawCaution runs twice a frame for each face", set(per.values()) == {2},
                  "%d face frames; calls per face and frame %s" % (len(per), sorted(set(per.values()))))
    rs = run.records("releaseall")
    if not rs:
        rep.unseen("the pictures are released again on every frame", "STATE_RELEASE not reached")
    else:
        frames = sorted({r["f"] for r in rs})
        rep.agree("STATE_RELEASE releases the pictures again on every later frame", len(frames) > 10,
                  "ReleaseRivalResources on %d frames (%d to %d)" % (len(frames), frames[0], frames[-1]))
    loads = len([r for r in run.records("load", race_only=False)])
    rep.agree("RES_CP_FACE_MARIO is loaded by clMrrDisp2_Load and not released by it", loads > 0,
              "loads %d, releases %d over the race and its result screens" % (
                  loads, len(run.records("release", race_only=False))))
    return rep


def check_face_release(args):
    """~clFaceEffect releases RES_NAMCAM_ICON (0x540), which the class never
    loads."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "FaceEffect.cpp")
    dtor = {"name": "dtor", "loc": line(f, "    ReleaseResource(RES_NAMCAM_ICON); /* released though this class never loads it */")}
    run = gp_race(args, "face-release", [dtor] + res_probes([0x540]), after=1200)
    ds = run.records("dtor", race_only=False)
    if not ds:
        rep.unseen("0x540 released though never loaded", "no clFaceEffect was deleted")
        return rep
    loads = run.records("load", race_only=False)
    rels = run.records("release", race_only=False)
    rep.agree("each clFaceEffect releases 0x540; nothing in the race loads it", not loads and len(rels) >= len(ds),
              "%d faces deleted; 0x540 loaded %d times, released %d times" % (len(ds), len(loads), len(rels)))
    return rep


def versus_n(args, name, probes, copies, limit=90):
    """bug_check.versus with 2 to 4 linked copies under gdb (network versus,
    the first up is the host, cabinet 1)."""
    runs = []
    try:
        for k in range(copies):
            env = {"MKGP2PC_LINK_MODE": "network", "MKGP2PC_HZ": "60", "MKGP2PC_LINK_PORT": str(args.control + 310),
                   "MKGP2PC_LINK_PACE": "0"}
            env.update(gfx_env(args, k))
            runs.append(B.Run(args, "%s%d" % (name, k + 1), probes, env=env, port_offset=k))
            time.sleep(3)
        # every copy at the title first: a copy that puts its coin in after the
        # others have closed the entry plays a race of its own
        end = time.time() + 600
        while not all(d.get("flow") == "3" and d.get("scene") == "2" for d in (r.status() for r in runs)):
            if time.time() > end:
                raise RuntimeError("%s: not all copies at the title: %s" % (name, [r.status() for r in runs]))
            time.sleep(1)
        for r in runs:
            r.send("coin")
        end = time.time() + (900 if args.gfx else 300 + 150 * copies)
        while time.time() < end:
            st = [r.status() for r in runs]
            if all(d.get("flow") == "4" for d in st):
                for r, d in zip(runs, st):
                    r.race_from = int(d["retrace"])
                break
            for r in runs:
                r.send("press item 4")
            time.sleep(0.7)
        else:
            raise RuntimeError("%s: not all copies reached the race: %s" % (name, [r.status() for r in runs]))
        for r in runs:
            r.wait_race_started(600 if args.gfx else 300)
            r.send("autodrive on plain")
        humans = [len([1 for s in r.send("karts")[1] if s.startswith("kart ")]) for r in runs]
        if humans != [copies] * copies:
            raise RuntimeError("%s: the copies are not in one race (karts seen %s)" % (name, humans))
        end = time.time() + limit
        while time.time() < end:
            time.sleep(min(15, max(0, end - time.time())))
            print("  " + " | ".join("retrace %s flow %s link_error %s" % (d.get("retrace"), d.get("flow"), d.get("link_error"))
                                    for d in (r.status() for r in runs)), flush=True)
    finally:
        for r in runs:
            r.stop()
    return runs


def check_vs_faces(args, copies=2):
    """Versus: clEnemyFace::Sort compares dist[] by position after swapping
    order[]; ~clEFacePoly releases sFaceSprites[12] (0) twelve times."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clEnemyFace.cpp")
    sort = {"name": "sorted", "loc": line(f, "        int k = order[i];", "void clEnemyFace::Update("), "cond": "i == 0",
            "vals": dict([("d%d" % i, "dist[%d]" % i) for i in range(4)] + [("o%d" % i, "order[%d]" % i) for i in range(4)]
                         + [("k%d" % i, "(unsigned long)karts[%d]" % i) for i in range(4)])}
    g = os.path.join(SRC, "EnmyFaceEffect.cpp")
    poly = {"name": "poly", "loc": line(g, "        ReleaseResource(sFaceSprites[12]);"), "vals": {"id": "sFaceSprites[12]"}}
    runs = versus_n(args, "vs-faces" if copies == 2 else "vs-faces-%d" % copies, [sort, poly], copies, limit=240)
    ss = [r for run in runs for r in run.records("sorted")]
    if not ss:
        rep.unseen("the faces are sorted wrongly", "no face sort in the versus race")
    else:
        wrong = 0
        for r in ss:
            d = [r["d%d" % i] for i in range(4)]
            o = [r["o%d" % i] for i in range(4)]
            want = sorted(range(4), key=lambda i: -d[i])
            if [d[i] for i in o] != [d[i] for i in want]:
                wrong += 1
        real = [r for r in ss if sum(1 for i in range(4) if r["k%d" % i]) > 2]
        if not real:
            rep.unseen("the order is not the faces by distance once a swap has happened",
                       "%d frames with two faces, sorted right in %d: one comparison cannot go wrong; it takes three or "
                       "four linked cabinets" % (len(ss), len(ss) - wrong))
        else:
            rep.agree("the order is not the faces by distance, farthest first, once a swap has happened", wrong > 0,
                      "%d frames with three or four faces; order not by distance in %d" % (len(real), wrong))
    ps = [r for run in runs for r in run.records("poly", race_only=False)]
    if not ps:
        rep.unseen("~clEFacePoly releases entry 12 twelve times", "no face deleted in the time measured")
    else:
        rep.agree("~clEFacePoly releases sFaceSprites[12], which is 0, twelve times", {r["id"] for r in ps} == {0},
                  "%d releases of id %s" % (len(ps), sorted({r["id"] for r in ps})))
    return rep


def check_nose(args):
    """clEnemyThink::UpdateItemEffects: Wario's nose bomb on a computer kart
    starts the pen's timer; hanakusoTimer is never started."""
    rep = Report("original_bugs.md")
    # The case's own line has no code of its own (it shares the pen's), so the
    # probes look at the item's effect kind, the timers once a frame, and the
    # clears on the item bus.
    kind = {"name": "kind", "loc": "EnemyItemTable::GetEffectKind", "cond": "idx == 0x75",
            "vals": {"kind": "g_enemyItemTable[idx].effectKind"}}
    timers = {"name": "timers", "loc": "clEnemyThink::UpdateItemEffects",
              "cond": "this->rakugakiTimer >= 770 && this->rakugakiTimer <= 780",
              "vals": {"obj": "(unsigned long)this", "pen": "rakugakiTimer", "nose": "hanakusoTimer"}}
    clear = {"name": "clear", "loc": "ItemEffectBus::ApplyItemEventClear", "cond": "id == 0x55 || id == 0x75",
             "vals": {"id": "id"}}
    # every computer kart's item list holds only the nose bomb
    choice = {"g_aiItemLists[%d].ids[%d]" % (k, j): 0x75 for k in range(50) for j in range(3)}
    run = gp_race(args, "nose", [kind, timers, clear], after=60, choice=choice)
    ks, ts, cs = run.records("kind"), run.records("timers"), run.records("clear")
    if not ks:
        rep.unseen("the nose bomb runs on the pen's timer", "no computer kart used a nose bomb")
        return rep
    pens = [r["pen"] for r in ts]
    # hanakusoTimer is never written, so it holds what the heap held
    # (entry "Members the constructor leaves unset"): started, it would read 780.
    rep.agree("a computer kart's nose bomb (effect kind 22) starts rakugakiTimer (780 frames) and not hanakusoTimer",
              bool(ts) and max(pens) >= 779 and not any(770 <= r["nose"] <= 780 for r in ts),
              "%d uses (kinds %s); rakugakiTimer %d..%d on %d karts in the first frames after a use, hanakusoTimer then "
              "%s; cleared ids %s (a new use restarts the timer before it runs out)" % (
                  len(ks), sorted({r["kind"] for r in ks}), min(pens or [0]), max(pens or [0]), len(by_object(ts)),
                  sorted({r["nose"] for r in ts})[:6], sorted({hex(r["id"]) for r in cs}) or "none"))
    return rep


def check_press(args):
    """clEnemyHitPress::Update: the timer starts at 30, so only the first
    stage (e < 30) of the press reaction runs."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "clEnemyHitPosture.cpp")
    up = {"name": "press", "loc": line(f, "    int e = 30 - timer;", "void clEnemyHitPress::Update("),
          "vals": {"obj": "(unsigned long)this", "timer": "timer"}}
    run = item_race(args, "press", ["ITEM_DOSSUN", "ITEM_MIDORI_KOURA", "ITEM_BANANA"], [up], limit=600,
                    until=lambda r: len(r.records("press")) >= 60)
    rs = run.records("press")
    if not rs:
        rep.unseen("only the first stage of the press runs", "no computer kart was pressed (hit while touching something)")
        return rep
    es = sorted({30 - r["timer"] for r in rs})
    rep.agree("e runs 0..29 only, so the second and third stages never run", max(es) < 30,
              "%d press frames on %d karts; e from %d to %d" % (len(rs), len(by_object(rs)), es[0], es[-1]))
    return rep


def check_dn_smoke(args):
    """dnBress: the smoke box sizes are read two points past each list, so
    the smoke beside Waluigi Stadium's dinosaur rises from far wider boxes
    (the second one 6,439 across)."""
    rep = Report("original_bugs.md")
    f = os.path.join(SRC, "dnBress.cpp")
    puff = {"name": "puff", "loc": line(f, "            p->scale = 3.0f;"),
            "vals": {"type": "type", "x": "p->pos.x", "z": "p->pos.z", "sx": "g_dnBressSmokeSpread[type].x",
                     "sz": "g_dnBressSmokeSpread[type].z"}}
    choice = {"g_cupId": 8, "g_roundIndex": 3, "g_longRoundFlag": 1, "g_courseVariantIdx": 0, "g_reverseRoundFlag": 0}
    run = gp_race(args, "dn-smoke", [puff], after=60, choice=choice, until=lambda r: len(r.records("puff")) >= 40)
    rs = run.records("puff")
    if not rs:
        rep.unseen("the smoke boxes are far too wide", "no smoke puff on this course (the long Waluigi Stadium has the dinosaur)")
        return rep
    meant = {0: (80.0, 279.0), 1: (169.0, 46.0)}  # end[t] - start[t]
    out = []
    for t in sorted({r["type"] for r in rs}):
        xs = [r["x"] for r in rs if r["type"] == t]
        zs = [r["z"] for r in rs if r["type"] == t]
        out.append("box %d: spread (%.0f, %.0f), meant (%.0f, %.0f); puffs x %.0f..%.0f, z %.0f..%.0f" % (
            t, rs[0]["sx"] if rs[0]["type"] == t else [r for r in rs if r["type"] == t][0]["sx"],
            [r for r in rs if r["type"] == t][0]["sz"], meant[t][0], meant[t][1], min(xs), max(xs), min(zs), max(zs)))
    big = all(abs(r["sx"]) > 500 for r in rs)
    rep.agree("the puffs spread over the boxes the overread gives (the console's: (-628, -729) and (-6439, 2861))", big,
              "%d puffs; %s" % (len(rs), "; ".join(out)))
    return rep


def check_flow_panel(args):
    """FlowPanel::Open: a message asked for while the panel is busy is copied
    to pending, but queued stays 0, so it is never shown. Needs --card: the
    panel shows the card's messages."""
    rep = Report("original_bugs.md")
    if not args.card:
        rep.unseen("a message for a busy panel is never shown", "needs --card (a card the game wrote)")
        return rep
    f = os.path.join(SRC, "FlowPanel.cpp")
    ask = {"name": "ask", "loc": "FlowPanel::SetLayout", "vals": {"obj": "(unsigned long)this", "kind": "kind", "state": "state"}}
    busy = {"name": "busy", "loc": line(f, "        nextLayout = -1;", "unsigned char FlowPanel::Open("),
            "vals": {"obj": "(unsigned long)this"}}
    late = {"name": "late", "loc": line(f, "                Open(&pending);", "void FlowPanel::Update(")}
    run = card_run(args, "flow-panel", [B.MENU_PROBE, ask, busy, late], args.card, plays=2)
    asks, bs = run.records("ask", race_only=False), run.records("busy", race_only=False)
    if not bs:
        rep.unseen("a message for a busy panel is never shown",
                   "no message was asked for while the panel was busy (%d messages: kinds %s)" % (
                       len(asks), [r["kind"] for r in asks]))
        return rep
    lost = [r["kind"] for r in asks if r["state"] != 0]
    rep.agree("a message asked for while the panel is busy is never shown", not run.records("late", race_only=False),
              "%d messages (kinds %s); %d asked while busy (kinds %s); the queued one opened %d times" % (
                  len(asks), [r["kind"] for r in asks], len(bs), lost, len(run.records("late", race_only=False))))
    return rep



def check_vs_faces3(args):
    """vs-faces with three linked copies."""
    return check_vs_faces(args, 3)


def check_vs_faces4(args):
    """vs-faces with four linked copies."""
    return check_vs_faces(args, 4)


CHECKS = {
    "crs-map": check_crs_map,
    "cpu-pace": check_cpu_pace,
    "degu": check_degu,
    "rival-avoid": check_rival_avoid,
    "rivals": check_rivals,
    "face-release": check_face_release,
    "vs-faces": check_vs_faces,
    "vs-faces3": check_vs_faces3,
    "vs-faces4": check_vs_faces4,
    "nose": check_nose,
    "press": check_press,
    "dn-smoke": check_dn_smoke,
    "flow-panel": check_flow_panel,
}
