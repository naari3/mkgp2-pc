#!/usr/bin/env python3
"""The overseas settings (ENG(A), ENG) played on one cabinet: backup memory
files that say so, then the usual plays with them, under the checker
against main.dol and with pictures.

    python3 -I port/tools/region_check.py backups --iso ISO [--out build/region_check]
    python3 -I port/tools/region_check.py boot --iso ISO
    python3 -I port/tools/region_check.py plays --iso ISO [--only NAME,...] [--print]

No test menu line sets the region and this disc's game always makes a JPN
record (Backup_LoadFromMemoryOrInit sets REGION_JPN before it asks which
region's defaults to use), so `backups` starts the no-graphics build with a
new record, writes the region and the defaults the init would give that
region (ENG(A): SetRegionOptions(1, 0, 1), card play, prices in coins,
km/h; ENG: no card, coins, mph, b28 1) into g_backupData, has the game save
it and quits: build/region_check/backup_enga.bin and backup_eng.bin. The
plays copy one into their folder as backup_ram.bin (--backup of
sanitize_play.py, extra_plays.py and screen_check.py).

`boot` starts each overseas record, and a JPN one with CARD R/W OFF, with
the card reader on (MKGP2PC_CARD=1), which runs the power-on device check
without the reader and so with the camera check, and wants the attract
loop within 60 s (the camera check of a PC with no picture source used to
wait there and then stop on its error screen).

`plays` runs, once per region, the usual plays under the checker against
main.dol (build the checker first, docs/port/float_math.md): three GP
races, a time attack, a continue, the test menu, the attract loop, the
challenge games and (ENG(A)) a GP race with a card. Then
`lockstep_check.py report`. --print only prints the commands. The pictures
are screen_check.py's plays with --backup. Results:
docs/port/region_check.md.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import behavior_check as B  # noqa: E402
import settings_check as S  # noqa: E402

say = B.say
ROOT = B.ROOT
REGIONS = {
    "enga": (1, {"cardRw": 1, "cardRwAvailable": 1, "coin": 0, "speedKmh": 1}),
    "eng": (2, {"cardRw": 0, "cardRwAvailable": 0, "coin": 0, "speedKmh": 0}),
}
B28 = 0x28   # BackupOptions.b28 at g_backupData + 0x20 + 8


def make_backups(args):
    os.makedirs(args.out, exist_ok=True)
    out = {}
    for name, (region, fields) in REGIONS.items():
        path = os.path.join(os.path.abspath(args.out), "backup_%s.bin" % name)
        for f in (path, path + ".lock"):
            if os.path.exists(f):
                os.remove(f)
        g = S.Game(args, "make_" + name, path)
        try:
            S.boot(g, 300)
            for _ in range(30):
                g.set_field("region", region)
                for k, v in fields.items():
                    g.set_field(k, v)
                if name == "eng":
                    g.w8(g.sym("g_backupData") + B28, 1)
                S.call_i(g, "Backup_PublishShadowCopy__Fv")   # refused while the library is busy
                sh = g.backup(shadow=True)
                if sh["region"] == region and all(sh[k] == v for k, v in fields.items()):
                    break
                g.send("wait 10")
            g.send("wait 30")
        finally:
            g.quit()
        g = S.Game(args, "read_" + name, path)
        try:
            S.boot(g, 300)
            got = g.backup()
        finally:
            g.quit()
        out[name] = (path, {k: got[k] for k in ["region"] + list(fields)})
        say(name, path, out[name][1])
    return out


def boot_check(args):
    """The power-on check without the card reader reaches the attract loop."""
    cases = [(n, os.path.join(os.path.abspath(args.out), "backup_%s.bin" % n)) for n in REGIONS]
    bad = 0
    for name, src in cases + [("jpn_rw_off", None)]:
        if src is None:
            path = S.new_backup(args, name)
            g = S.Game(args, name + "_set", path)
            try:
                S.boot(g, 300)
                for _ in range(20):
                    g.set_field("cardRw", 0)
                    S.call_i(g, "Backup_PublishShadowCopy__Fv")
                    if g.backup(shadow=True)["cardRw"] == 0:
                        break
                    g.send("wait 10")
                g.send("wait 30")
            finally:
                g.quit()
        else:
            if not os.path.exists(src):
                say("no", src, "(run `backups` first)")
                return 1
            os.makedirs(os.path.join(args.work, name), exist_ok=True)
            path = os.path.join(args.work, name, "backup_ram.bin")
            shutil.copyfile(src, path)
        g = S.Game(args, name, path, card=True)
        try:
            t0 = time.time()
            d = {}
            while time.time() - t0 < 60:
                d = g.status()
                if d.get("flow") == "3":
                    break
                time.sleep(1)
            ok = d.get("flow") == "3"
            bad += not ok
            say(name, "card reader on:", "attract loop after %d s" % (time.time() - t0) if ok
                else "NOT IN THE ATTRACT LOOP after 60 s (flow %s)" % d.get("flow"))
        finally:
            g.quit()
    return 1 if bad else 0


def plays(args):
    iso = args.iso
    t = os.path.join(ROOT, "port", "tools")
    exe = os.path.join(ROOT, "build", "pc-census-lockstep", "mkgp2-nogfx")
    table = os.path.join(ROOT, "build", "lockstep", "table")
    cmds = []
    for i, name in enumerate(REGIONS):
        mine = []
        bk = os.path.join(os.path.abspath(args.out), "backup_%s.bin" % name)
        w = os.path.join(os.path.abspath(args.out), "play_" + name)
        c = args.control + 100 * (i + 1)
        base = ["--iso", iso, "--exe", exe, "--backup", bk]
        sp = [sys.executable, "-I", os.path.join(t, "sanitize_play.py")] + base
        ep = [sys.executable, "-I", os.path.join(t, "extra_plays.py")] + base
        lim = ["--limit", "1500"]
        for cup in ("cup1_round2", "cup5_round0", "cup3_round6"):
            mine.append(("gp_" + cup, sp + ["--work", w + "/gp_" + cup, "--control", str(c)] + lim
                         + ["--jobs", "1", "--only", cup, "gp"]))
        mine.append(("ta", sp + ["--work", w + "/ta", "--control", str(c + 5)] + lim
                     + ["--jobs", "1", "--only", "cup2_round0", "ta"]))
        mine.append(("continue", ep + ["--work", w + "/extra", "--control", str(c + 10), "continue"]))
        mine.append(("testmode", ep + ["--work", w + "/extra", "--control", str(c + 12), "--rounds", "1", "testmode"]))
        mine.append(("attract", ep + ["--work", w + "/extra", "--control", str(c + 14), "--secs", "900", "attractparts"]))
        mine.append(("ch", sp + ["--work", w + "/ch", "--control", str(c + 20)] + lim + ["--jobs", "2", "ch"]))
        if name == "enga" and args.card:
            mine.append(("gpcard", sp + ["--card", args.card, "--work", w + "/gpcard", "--control", str(c + 30)]
                         + lim + ["--jobs", "1", "--only", "cup1_round0", "gp"]))
        cmds += [(name + ":" + n, cmd) for n, cmd in mine]
    if args.only:
        want = args.only.split(",")
        cmds = [x for x in cmds if x[0] in want or x[0].split(":")[1] in want]
    env = dict(os.environ, MKGP2PC_LOCKSTEP=table)
    bad = 0
    for name, cmd in cmds:
        say(name, " ".join(cmd))
        if not args.print:
            bad += subprocess.call(cmd, cwd=ROOT, env=env) != 0
    if not args.print:
        subprocess.call([sys.executable, "-I", os.path.join(t, "lockstep_check.py"), "report"], cwd=ROOT)
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("what", choices=["backups", "boot", "plays"])
    ap.add_argument("--only", default="")
    ap.add_argument("--card", default="", help="plays: a card file for the ENG(A) GP race with a card")
    ap.add_argument("--print", action="store_true")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "region_check"))
    ap.add_argument("--control", type=int, default=34950)
    args = ap.parse_args()
    args.work = os.path.join(args.out, "work")
    args.gfx = False
    if args.what == "backups":
        make_backups(args)
        return 0
    if args.what == "boot":
        return boot_check(args)
    return plays(args)


if __name__ == "__main__":
    sys.exit(main())
