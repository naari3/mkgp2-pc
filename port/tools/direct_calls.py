#!/usr/bin/env python3
"""Game functions no play reaches, called directly and compared with main.dol.

    python3 -I port/tools/direct_calls.py --iso /path/to/the.iso [--only NAME,...]
    python3 -I port/tools/lockstep_check.py report --only <function>

Runs one copy of the checker's build (build/pc-census-lockstep, see
docs/port/float_math.md) to the attract loop and calls each function of
CALLS through the control port (`call fork`, port/platform/debug/control.c):
the call happens in a copy of the process on the game's thread, the checker
runs main.dol's code for it with the same arguments and compares, and the
copy writes its own notes to build/lockstep. The game itself is not
changed, and a crash ends only the copy.

Only functions that depend on nothing but their arguments and tables, or on
state a line of calls can set up first (the time attack password, a card's
bytes): what a function of CALLS cannot be given is said in
docs/port/reach_check.md. Arguments that are pointers go to the scratch
buffer of the control port (@N is byte N of it). Linux only.
"""
import argparse
import os
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from extra_plays import Copy  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def card_words(path, at):
    """w32 steps that lay the card's bytes at scratch byte `at`."""
    raw = open(path, "rb").read()
    raw += b"\0" * (-len(raw) % 4)
    return " ; ".join("w32 @%d %d" % (at + i, struct.unpack("<I", raw[i:i + 4])[0]) for i in range(0, len(raw), 4))


def name_words(at, text):
    """w32 steps for a 16-bit string (the TA password's name) at scratch byte at."""
    u = [ord(ch) for ch in text] + [0]
    u += [0] * (len(u) % 2)
    return " ; ".join("w32 @%d %d" % (at + 2 * i, u[i] | u[i + 1] << 16) for i in range(0, len(u), 2))


EFFECTS = [fn + "__FP10DrawEffect" for fn in (
    "Effect_Feather_Update", "Effect_WaterRing_Update", "Effect_WaterSplash_Update", "Effect_WaterTip_Update",
    "Effect_YellowAura_Update", "Effect_MudOrWaterDrop_Update", "Effect_MudOrWater_Update",
    "Effect_WaterRingTimed_Update", "Effect_FlameTip_Init", "Effect_KoopaFire_Update", "Effect_ChangeSmoke_Update",
    "Effect_OilSplash_Update", "KartFx_DriftBlur_Update", "KartFx_KlaxonNoteSpawner_Update", "KartFx_KlaxonNote_Update",
    "KartFx_KlaxonSpark_Update", "KartFx_Mud_Update", "Effect_WarioGas_Update", "Effect_BikuriPopupAndBurst_Spawn",
    "Effect_FadeToBlackB_Update", "Effect_ParticleBurst_Update", "Effect_ToonSmoke_SpawnAll", "Effect_ToonSmoke_Update")]

KART_EFFECTS = [fn + "__FP10DrawEffect" for fn in (
    "Effect_KoopaFire_Update", "Effect_ChangeSmoke_Update", "Effect_OilSplash_Update", "KartFx_DriftBlur_Update",
    "KartFx_KlaxonNote_Update", "KartFx_KlaxonSpark_Update", "KartFx_Mud_Update")]


def calls(card):
    """(label, line of steps): each line is one `call fork`."""
    out = []
    for i in (-1, 0, 0xC3F, 0xC40, 0xC43, 0xC44, 0xC49, 0xC4A):
        out.append(("FaceEffect_WigIndex %d" % i, "FaceEffect_WigIndex__Fi i %d" % i))
    for i in (0, 1, 3, 7):
        out.append(("FaceEffect_GetWigRes %d" % i, "FaceEffect_GetWigRes__Fi i %d" % i))
    for i in (0, 1, 0x0B, 0x2A, 0x77, 0x9E, 0x200):
        out.append(("ItemUnlock_FindColumn %#x" % i, "ItemUnlock_FindColumn__Fi i %d" % i))
    for i in (0, 1, 2):
        out.append(("DisplayBuffer_GetByIndex %d" % i, "DisplayBuffer_GetByIndex__Fi i %d" % i))
    for i in (1, 2, 4, 8, 0):
        out.append(("PcbIdToIpString %d" % i, "PcbIdToIpString__Fi i %d" % i))
        out.append(("PcbIdToIp_GetCached %d" % i, "PcbIdToIp_GetCached__Fi i %d" % i))
        out.append(("PcbIdToIpAndModify %d" % i, "PcbIdToIpAndModify__Fi i %d" % i))
    for h in (0, 1, 24, 1000000):
        out.append(("Backup_HoursSinceSaveAtLeast %d" % h, "Backup_HoursSinceSaveAtLeast__FUi i %d" % h))
    for i in range(0, 8):
        out.append(("Sci2Card_BuildTestCardFaceLine %d" % i, "Sci2Card_BuildTestCardFaceLine__Fi i %d" % i))
    for s in range(-1, 12):
        out.append(("PcbSyncTable_LookupValueByState %d" % s, "PcbSyncTable_LookupValueByState__Fi f %d" % s))
    for i in range(0, 5):
        for fn in ("PcbSlot_GetByIndex__Fi", "PcbSlot_GetSceneByIndex__Fi", "PcbSlot_IsReadyByIndex__Fi"):
            out.append(("%s %d" % (fn.split("__")[0], i), "%s i %d" % (fn, i)))
    for fn in ("PcbSyncTable_GetMyTimeLeft__Fv f", "PcbSyncTable_Ptr__Fv i", "PcbSync_AllKartsInValidSelectState__Fv i",
               "PcbSync_AnyJoinedInEntry__Fv i", "PcbSync_AnyPeerConfirmed__Fv i", "PcbSync_CountJoinedPcbs__Fv i",
               "PcbSync_CountJoinedPcbsAdvancedKarts__Fv i", "PcbSync_CountConfirmedAtEntryOrBattle__Fv i",
               "PcbSync_CountConfirmedAtEntryOrFigure__Fv i", "CountPeersInBattleWithRole__Fi i 0",
               "CountPeersInBattleWithRole__Fi i 1", "TitleCheck_FirstResult__Fv i",
               "TitleCheck_UpgradedKartVsWin__Fv i", "Backup_GetRegion__Fv i", "Backup_IsCardRwAvailable__Fv i"):
        out.append((fn.split("__")[0] + " " + fn.split()[-1], fn))
    # the title statistics of a long drift and of a shield that took an item
    # while drifting (no play drives a drift of 5 s: reach_check.md)
    for slot in (0, 1, 3, 4):
        for t in ("4.99", "5", "7.5"):
            out.append(("clRankLog::OnDriftEnd %d %s" % (slot, t),
                        "OnDriftEnd__9clRankLogFif v @0 %d f:%s" % (slot, t)))
        for cat in (0, 2, 5):
            out.append(("clRankLog::OnShieldBlock %d %d" % (slot, cat), "OnShieldBlock__9clRankLogFii v @0 %d %d" % (slot, cat)))
    # setters on a made-up object whose part is missing
    out.append(("VfxSlot::SetRotationXYZ", "SetRotationXYZ__7VfxSlotFfff v @0 f:1 f:2 f:3"))
    out.append(("Item_PullIntoTeresaJoint no item", "Item_PullIntoTeresaJoint__FfffP10ItemObjectPf i f:1 f:0.5 f:0.25 0 @0"))
    # the time attack password: built, then read back (what clCSSceneAccoladeTA
    # does while a password is valid)
    for chara, kart, cc, cup, long_, rev, coins, t in ((0, 0, 0, 0, 0, 0, 0, 61.25), (7, 3, 2, 5, 1, 1, 999, 123.456),
                                                        (11, 2, 1, 8, 0, 1, 50, 599.99)):
        build = ("%s ; TaPassword_Build__FPCUsiiiiiiUiUcUcUcUcf v @0 %d %d %d %d %d %d %d 0 0 0 0 f:%s"
                 % (name_words(0, "MARIO"), chara, kart, cc, cup, long_, rev, coins, t))
        for get, ret in (("TaPassword_GetChara__Fv", "i"), ("TaPassword_GetClass__Fv", "i"), ("TaPassword_GetStage__Fv", "i"),
                         ("TaPassword_GetType__Fv", "i"), ("TaPassword_GetDir__Fv", "i"), ("TaPassword_GetRecord__Fv", "f")):
            out.append(("%s after %d/%d/%d" % (get.split("__")[0], chara, cup, coins), "%s ; %s %s" % (build, get, ret)))
        out.append(("TaPassword_GetName after %d" % chara, "%s ; TaPassword_GetName__FPUs v @512" % build))
    # the steering wheel's effects (force feedback) on the first kart of the
    # attract race, each run for a few frames: the delay, shake and split
    # kinds no item of a play starts (reach_check.md)
    steer = "[[g_carObjects]+68]"
    for init in ("InitForDelay__16clEffectSteeringFif i %s 3 f:0.5", "InitForDelay__16clEffectSteeringFif i %s 20 f:0.5",
                 "InitForShake__16clEffectSteeringFffff i %s f:1 f:0.3 f:0.1 f:0.6",
                 "InitForSplit__16clEffectSteeringFif i %s 3 f:1", "InitForSplit__16clEffectSteeringFif i %s 0 f:0.25"):
        line = init % steer
        out.append(("clEffectSteering::%s" % " ".join([line.split("__")[0]] + line.split()[3:]),
                    "%s ; rep 40 ; TickAndGet__16clEffectSteeringFv f %s ; end" % (line, steer)))
    # effects no play spawns, spawned into the effect pool during the
    # attract race and run for 60 frames by their own update (what
    # DrawEffectPool_Update does for each active slot)
    for fx in EFFECTS:
        # the kart the kart effects follow (work.kart at +0xCC, work.driver
        # at +0x11C): the first kart's driver
        owner = "w32 $1+204 [[g_carObjects]+44] ; w32 $1+284 [[g_carObjects]+44] ; " if fx in KART_EFFECTS else ""
        out.append(("effect %s" % fx.split("__")[0], "DrawEffect_SpawnDirect__FPFP10DrawEffect_v i %s ; "
                    "%srep 60 ; %s v $1 ; end" % (fx, owner, fx)))
    # the checker itself: a kart's 64-bit item flags read by another class's
    # function (KartDriver::GetItemCollision) right after a method of the
    # bus, and after so many other calls without one
    drv, bus = "[[g_carObjects]+44]", "[[[g_carObjects]+44]+772]"
    for burn in (0, 20000, 40000):
        line = "w32 %s+16 64 ; w32 %s+20 0 ; ClearMask__13ItemEffectBusFUx v %s 0 0 ; " % (bus, bus, bus)
        if burn:
            line += "rep %d ; WrapInRange__Fiii i 1 0 5 ; end ; " % burn
        out.append(("checker: kart shield read after %d calls" % burn, line + "GetItemCollision__10KartDriverCFv i %s" % drv))
    # the menus' sounds of the name entry and the cursor (their callers are
    # screens a card brings, reach_check.md)
    for fn in ("UiSE_Backspace__Fv", "UiSE_CursorMove__Fv", "UiSE_NameRejected__Fv", "PlayCursorMoveSE__Fv",
               "PlaySelectChangeSE__Fv"):
        out.append((fn.split("__")[0], "%s v" % fn))
    for i in (0, 1, 0x40):
        out.append(("PlaySoundDSP %#x" % i, "PlaySoundDSP__Fi i %d" % i))
    for ch in (0, 1, 0x21, 0x41, 0x5A, 0x7F, 0x100, 0xFFFF):
        out.append(("CardChar_ToSjis %#x" % ch, "CardChar_ToSjis__FUs i %d" % ch))
    # small members on made-up objects
    out.append(("ItemEffectBus::SnapshotAndClearSpawnFlags",
                "w32 @16 -1 ; w32 @20 -1 ; SnapshotAndClearSpawnFlags__13ItemEffectBusFv v @0"))
    for states in ((0, 0, 0, 0), (1, 2, 3, 0), (2, 2, 2, 2), (4, 1, 5, 3)):
        w = " ; ".join("w32 @%d %d" % (44 + 4 * i, v) for i, v in enumerate(states))
        out.append(("clCSPartsContPlayerBT::CountPreparing %s" % "".join(map(str, states)),
                    "%s ; CountPreparing__21clCSPartsContPlayerBTFv i @0" % w))
    out.append(("clEnemyRunInterface::GetPath no path", "GetPath__19clEnemyRunInterfaceFv i @0"))
    out.append(("clRankLog::OnRaceStart", "OnRaceStart__9clRankLogFv v @0"))
    out.append(("EffectHandle::Reset", "w32 @0 @64 ; w32 @64 2 ; Reset__12EffectHandleFv v @0"))
    out.append(("clCarObject::GetVelocity", "w32 @40 @256 ; w32 @636 1065353216 ; w32 @640 -1073741824 ; "
                "w32 @644 1056964608 ; GetVelocity__11clCarObjectFP3Vec v @0 @1024"))
    out.append(("PlayerData::MarkCourseVisited", "MarkCourseVisited__10PlayerDataFv v @0"))
    out.append(("clCSKartModel::SetViewOffset", "SetViewOffset__13clCSKartModelFff v @0 f:12 f:-3.5"))
    for fn in ("SetScale__13clCSKartModelFfff v @0 f:1 f:2 f:3", "SetRotationX__13clCSKartModelFf v @0 f:1",
               "SetRotationY__13clCSKartModelFf v @0 f:1", "SetColor__13clCSKartModelFffff v @0 f:1 f:0.5 f:0.25 f:1"):
        out.append(("clCSKartModel::%s no model" % fn.split("__")[0], fn))
    out.append(("G2DSprite::SetPos Vec2", "w32 @512 1101004800 ; w32 @516 1092616192 ; SetPos__9G2DSpriteFP5Vec2ff v @0 @512 f:0.5"))
    out.append(("G2DSprite::SetCenter", "w32 @512 1101004800 ; w32 @516 1092616192 ; SetCenter__9G2DSpriteFP5Vec2ff v @0 @512 f:0.5"))
    # a card's bytes as the old format's reader takes them
    if card:
        lay = card_words(card, 0)
        out.append(("Card_VerifyChecksum", "%s ; Card_VerifyChecksum__FPvPUc i 0 @0" % lay))
        for pub in (0, 1):
            out.append(("LegacyCardData::Unpack %d" % pub, "%s ; Unpack__14LegacyCardDataFPCvUc i @1024 @0 %d" % (lay, pub)))
        for apply in (0, 1):
            out.append(("LegacyCardData::InitDefaults %d" % apply, "InitDefaults__14LegacyCardDataFUc v @1024 %d" % apply))
        for wanted in (0x0B, 0x2A, 0x77):
            for mode in (0, 1):
                out.append(("LegacyCardData::OwnsAnyAlias %#x %d" % (wanted, mode),
                            "InitDefaults__14LegacyCardDataFUc v @1024 0 ; OwnsAnyAlias__14LegacyCardDataFiUc i @1024 %d %d" % (wanted, mode)))
        for slot in (0, 1, 5):
            out.append(("LegacyCardData::ResolveOwnedAlias %d" % slot,
                        "InitDefaults__14LegacyCardDataFUc v @1024 0 ; ResolveOwnedAlias__14LegacyCardDataFi i @1024 %d" % slot))
        # the old card into this version's player data
        out.append(("PlayerData::FromLegacyCard", "%s ; Unpack__14LegacyCardDataFPCvUc i @1024 @0 0 ; "
                    "FromLegacyCard__10PlayerDataFP14LegacyCardData i @4096 @1024" % lay))
        out.append(("PlayerData::FromLegacyCard defaults", "InitDefaults__14LegacyCardDataFUc v @1024 1 ; "
                    "FromLegacyCard__10PlayerDataFP14LegacyCardData i @4096 @1024"))
    return out


def race_on(copy, seconds=240):
    """Waits until the attract loop's demo race has its karts (g_carObjects[0])."""
    end = time.time() + seconds
    while time.time() < end:
        if copy.u32("g_carObjects"):
            time.sleep(2)  # past the karts' construction
            return True
        time.sleep(1)
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-lockstep", "mkgp2-nogfx"))
    ap.add_argument("--table", default=os.path.join(ROOT, "build", "lockstep", "table"))
    ap.add_argument("--card", default=os.path.join(ROOT, "build", "region_check", "card.bin"),
                    help="a card the game wrote (never the user's)")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "direct_calls"))
    ap.add_argument("--control", type=int, default=35900)
    ap.add_argument("--only", help="labels starting with one of these words (comma-separated)")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    todo = calls(args.card if os.path.exists(args.card) else None)
    if args.only:
        keys = args.only.split(",")
        todo = [t for t in todo if any(t[0].startswith(k) for k in keys)]
    if args.list:
        for label, line in todo:
            print(label)
        return 0
    os.environ["MKGP2PC_LOCKSTEP"] = os.path.abspath(args.table)
    args.backup = None
    copy = Copy(args, "attract")
    pids = []
    try:
        bad = 0
        for label, line in todo:
            if ("g_carObjects" in line or label.startswith("effect ")) and not race_on(copy):
                print("%-48s ERR no kart: the attract race did not start" % label, flush=True)
                bad += 1
                continue
            r = copy.send("call fork " + line)
            ans = " ".join(r[1]) if r and r[0] else (r[2] if r else "no answer")
            ok = bool(r and r[0])
            bad += not ok
            pids += [w for w in ans.split() if w.isdigit()][-1:]
            print("%-48s %s %s" % (label, "ok " if ok else "ERR", ans), flush=True)
        print("%d calls, %d refused or crashed" % (len(todo), bad))
    finally:
        copy.close()
    # what the copies compared (their notes, build/lockstep/notes.<pid>.sum)
    seen = {}
    for pid in pids:
        path = os.path.join(os.path.dirname(os.path.abspath(args.table)), "notes.%s.sum" % pid)
        if not os.path.exists(path):
            continue
        for ln in open(path):
            w = ln.split()
            if len(w) > 9 and w[0] == "F":
                t = seen.setdefault(w[1], [0, 0, 0])
                t[0] += int(w[5]); t[1] += int(w[7]); t[2] += int(w[9])
    called = {step.split()[0] for _, line in todo for step in line.split(" ; ")
              if step.split()[0] not in ("w8", "w16", "w32", "rep", "end", "stop", "skip")}
    print("function                                              checked differ own")
    for fn in sorted(called):
        t = seen.get(fn)
        print("%-52s %s" % (fn, "%7d %6d %3d" % tuple(t) if t else "  not compared (no hook: --skip of lockstep_check.py table, or folded into its callers)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
