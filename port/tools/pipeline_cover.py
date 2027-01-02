#!/usr/bin/env python3
"""Finds pipelines the shipped list lacks by bringing up what a race seldom shows.

    python3 port/tools/pipeline_cover.py --exe build/pc-gfx/cmake/mkgp2-gfx --iso THE.iso \\
        [--sets karts,courses] [--jobs 3] [--merge]

A pipeline is a whole GX state, so the tint a hit gives a kart is a pipeline
of its own for every material of every kart, with and without the course's
fog. Played races meet them one by one (docs/port/long_frames.md). Here the
karts of a race go through all tints of KartVisualState (the blink, the glow,
the shadow, the heavy and the invisible mushroom) every few frames while the
automatic driver drives, and the player's kart is given and struck by one
item after the other:

  karts    every character with each of the three karts (normal, original,
           original with parts), on a course without fog and on one with it
  courses  every course of the Grand Prix, for the seven other karts, the
           course's lights and its fog
  screens  what comes before a race: the attract loop up to its demo race, the
           test menu, and the selection screens, wandered through with every
           character, with and without a card. --mark gives these rows
           first_frame_used 0 in the shipped list: the game waits for them
           before its start, and makes the others behind the title and the
           menus (docs/port/start_time.md)

Every frame is drawn (MKGP2PC_NOLIMIT, not MKGP2PC_FAST, which leaves frames
out), on the graphics library's null backend, which makes no picture and
still names every pipeline; so no graphics card is needed and a play takes
about half a minute. Prints the pipelines not in the list and which play met
them first; --merge writes them into port/gfx/package/initial_pipeline_cache.db.
Linux only (Xvfb).
"""
import argparse
import os
import random
import shutil
import sqlite3
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import pipeline_list  # noqa: E402
import sanitize_play  # noqa: E402
from extra_plays import Hand, NOT_HELD, OWN_ITEMS  # noqa: E402
from mkgp2ctl import Control  # noqa: E402

SHIPPED = os.path.join(ROOT, "port", "gfx", "package", "initial_pipeline_cache.db")
CAR_VISUAL, ENEMY_VISUAL = 0x34, 0x14        # clCarObject::visual, clEnemyThink::visual
CAR_CHARA, CAR_KART = 0x14, 0x1C            # clCarObject::character, kartType
STATE, SECOND, FRAMES, SECOND_FRAMES, COOLDOWN, SHADOW = 0x124, 0x128, 0x130, 0x134, 0x138, 0x140  # KartVisual
# (visualState, secondaryVisualState, shadowAreaFrames): the other tints only differ in their colour
TINTS = [(1, 0, 0), (2, 0, 0), (0, 0, 30), (0, 9, 0), (1, 9, 0), (2, 9, 0), (0, 9, 30), (0, 10, 0), (0, 0, 0)]
HIT = "ApplyIncomingItem__11clCarObjectFP10ItemObjecti"


def plays(sets):
    courses = [(s[2],) + s[4] for s in sanitize_play.plays(["gp"])]
    courses = list(dict.fromkeys(courses))
    out = []
    if "karts" in sets:
        for cup, lng in ((1, 0), (2, 1)):
            course = next(c for c in courses if c[0] == cup and c[1] == lng)
            out += [("kart_%d_%d_cup%d" % (chara, kart, cup), course, chara, kart) for chara in range(13) for kart in range(3)]
    if "courses" in sets:
        out += [("course_%d_%d_%d_%d" % c, c, i % 13, i % 3) for i, c in enumerate(courses)]
    if "screens" in sets:
        out += [(name, None) for name in SCREENS]
    return out


SCREENS = (["attract"] + ["test"] + ["char_%d_%s" % (c, m) for c in range(13) for m in ("gp", "card", "ta")])


def play_screens(args, k, name):
    """One play of the set `screens`; it ends where a race begins to load."""
    work = os.path.abspath(os.path.join(args.work, name))
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    exe = os.path.join(work, "mkgp2-gfx")  # a folder without the shipped list: what is recorded is what was drawn with
    shutil.copy(args.exe, exe)
    disp, port = args.display + k, args.control + k
    kind = name.split("_")
    rnd = random.Random(name)
    env = dict(os.environ, DISPLAY=":%d" % disp, XDG_DATA_HOME=os.path.join(work, "user"), HOME=work,
               MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_BACKEND="null", MKGP2PC_ALLOW_CPU="1", MKGP2PC_NOLIMIT="1",
               MKGP2PC_CARD="1" if kind[-1] == "card" else "0", MKGP2PC_LINK="0", MKGP2PC_BACKUP="0", MKGP2PC_SCALE="0.25",
               MKGP2PC_ASPECT="16:9" if k % 2 else "4:3", SDL_AUDIODRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               MKGP2PC_CONTROL=str(port))
    x = subprocess.Popen(["Xvfb", ":%d" % disp, "-screen", "0", "640x480x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    p = subprocess.Popen([exe], cwd=work, env=env, stdout=open(os.path.join(work, "log.txt"), "w"), stderr=subprocess.STDOUT)
    seen = set()
    try:
        def connect():
            end = time.time() + 60
            while p.poll() is None and time.time() < end:
                try:
                    return Control(port=port, timeout=60.0)
                except Exception:
                    time.sleep(0.2)
            raise RuntimeError("no control port")

        c = connect()

        def status():
            w = " ".join(c.send("status")[1]).replace("=", " ").split()
            return dict(zip(w[::2], w[1::2]))

        if kind[0] == "attract":
            c.send("wait 1350")  # its demo race loads at about 1,400
            seen.add("pages")
        elif kind[0] == "test":
            i, end = 0, time.time() + args.limit
            while time.time() < end:
                try:
                    if status().get("flow") == "3":
                        c.send("press test 6")  # the switch starts the program again, into the test menu
                    c.send("wait %d" % rnd.randint(20, 60))
                    c.send("press %s 6" % ("service" if i % 7 == 3 or rnd.random() < .6 else "test"))
                    i += 1
                except Exception:  # so does the menu's way out
                    time.sleep(1)
                    c = connect()
            seen.add("flow %s" % status().get("flow"))
        else:
            chara = int(kind[1])
            end = time.time() + 30
            while status().get("scene") != "2" and time.time() < end:  # the title; later with the card reader on
                c.send("wait 20")
            c.send("wait 30")
            c.send("coin")
            c.send("coin")
            if kind[-1] == "card" and chara % 2:
                c.send("card")
            c.send("wait 60")
            end = time.time() + args.limit
            entries, last = iter((1, 2, 3, 1, 3)), None
            while time.time() < end and p.poll() is None:
                d = status()
                if d.get("flow") != "3":
                    break
                scene = d.get("scene")
                seen.add(scene)
                if int(scene) > 2:
                    c.send("w32 g_characterId %d" % chara)
                    if scene == "15":
                        c.send("w32 g_kartVariant %d" % rnd.randrange(3))
                if scene == "11":  # a card's mileage: the kart and view choices
                    c.send("w32 g_playerData+0x1B4 %d" % rnd.choice((0, 99999)))
                if scene == "27":  # the Koopa cup lets the items be chosen
                    c.send("w32 g_cupId %d" % rnd.choice((1, 5)))
                if rnd.random() < .1:  # the port's own menu, drawn by the game
                    c.send("menu")
                    time.sleep(0.3)  # the game's frames stand still meanwhile
                    c.send("menu")
                if scene in ("37", "38"):  # the last screen before the race: again from another place
                    entry = next(entries, None)
                    if entry is not None:
                        c.send("wait 20")
                        c.send("flow=3,%d" % entry)
                        c.send("wait 60")
                        continue
                if scene != last and scene == "11" and kind[-1] == "ta":
                    c.send("hold cancel")
                    c.send("wait 30")
                    c.send("press item 4")
                    c.send("wait 20")
                    c.send("release cancel")
                last = scene
                for _ in range(rnd.randint(0, 3)):
                    c.send("steer %s" % rnd.choice(("-1", "1")))
                    c.send("wait %d" % rnd.randint(8, 30))
                    c.send("steer 0")
                    c.send("wait 6")
                c.send("press item 4")
                c.send("wait %d" % rnd.randint(15, 60))
        result = "screens " + " ".join(sorted(seen))
    except Exception as e:
        result = "FAILED: %s (status %s)" % (e, p.poll())
    finally:
        p.terminate()
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
        x.terminate()
        x.wait()
        if os.path.exists(exe):
            os.remove(exe)
    return name, result


def mark(rows):
    """first_frame_used 0 for these of the shipped list, 1 and up for the others."""
    have = pipeline_list.read(SHIPPED)[1]
    db = sqlite3.connect(SHIPPED)
    others = [r for r in sorted(have, key=lambda r: r[5]) if (r[0], r[1]) not in rows]
    db.executemany("UPDATE pipeline_cache SET first_frame_used = ? WHERE type = ? AND hash = ?",
                   [(0,) + k for k in rows] + [(i + 1, r[0], r[1]) for i, r in enumerate(others)])
    db.commit()
    db.execute("VACUUM")
    db.close()
    print("marked %d of %d rows of %s" % (len(have) - len(others), len(have), SHIPPED))


def play(args, k, spec):
    if args.reuse:
        return spec[0], "played before"
    if spec[1] is None:
        return play_screens(args, k, spec[0])
    name, (cup, lng, variant, reverse), chara, kart = spec
    work = os.path.abspath(os.path.join(args.work, name))
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    disp, port = args.display + k, args.control + k
    env = dict(os.environ, DISPLAY=":%d" % disp, XDG_DATA_HOME=os.path.join(work, "user"), HOME=work,
               MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_BACKEND="null", MKGP2PC_ALLOW_CPU="1", MKGP2PC_NOLIMIT="1",
               MKGP2PC_CARD="0", MKGP2PC_LINK="0", MKGP2PC_BACKUP="0", MKGP2PC_SCALE="0.25", MKGP2PC_HITCH_LOG="1",
               MKGP2PC_SPIKE_MS=str(args.spike), SDL_AUDIODRIVER="dummy", SDL_AUDIO_DRIVER="dummy", MKGP2PC_CONTROL=str(port))
    x = subprocess.Popen(["Xvfb", ":%d" % disp, "-screen", "0", "640x480x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=open(os.path.join(work, "log.txt"), "w"),
                         stderr=subprocess.STDOUT)
    result = "no control port"
    try:
        c = None
        end = time.time() + 120
        while c is None and p.poll() is None and time.time() < end:
            try:
                c = Control(port=port, timeout=120.0)
            except Exception:
                time.sleep(0.5)

        def send(line, must=True):
            r = c.send(line)
            if must and not r[0]:
                raise RuntimeError("%s: %s" % (line, r[2] if len(r) > 2 else r[1]))
            return r

        def status():
            w = " ".join(send("status")[1]).replace("=", " ").split()
            return dict(zip(w[::2], w[1::2]))

        send("wait 600")
        send("pause")
        send("flow=4,0")
        choice = {"g_cupId": cup, "g_longRoundFlag": lng, "g_courseVariantIdx": variant, "g_reverseRoundFlag": reverse,
                  "g_characterId": chara, "g_kartVariant": kart}
        slots = int(send("sym g_raceKartSlots")[1][0].split()[-1], 16)
        for i in range(8):  # RaceKartSlot::charId; the player starts from the last place
            choice["0x%x" % (slots + 24 * i + 4)] = (chara + 7 - i) % 13
        again, tries, end = 10, 0, time.time() + 60
        while again or status().get("flow") != "4":  # leaving the scene resets the choice: set until the new one is made
            again = max(again - 1, 0)
            for n, v in choice.items():
                send("w32 %s %d" % (n, v))
            now = int(status()["retrace"])
            tries += 1
            if tries % 60 == 0 and status().get("flow") != "4":  # not taken in some frames of the attract loop
                send("flow=4,0")
            send("step")
            while int(status()["retrace"]) <= now:
                pass
            if time.time() > end:
                raise RuntimeError("the race did not start")
        send("resume")
        send("wait 240")
        send("autodrive on")
        send("clock hold")
        h = Hand(send)
        sel, car = h.player()
        if (h.s32(car + CAR_CHARA), h.s32(car + CAR_KART)) != (chara, kart):
            raise RuntimeError("another character or kart")
        visuals = [h.u32(car + CAR_VISUAL)] + [h.u32(e + ENEMY_VISUAL) for e in (h.u32(h.a_et + 4 * i) for i in range(8)) if e]
        visuals = [v for v in visuals if v]
        mine = [i for i in range(1, 0x9F) if i not in NOT_HELD and OWN_ITEMS.get(i, chara) == chara]
        step, item, hit = 0, 7 * k, 11 * k
        start = int(status()["retrace"])
        end = time.time() + args.limit
        while int(status()["retrace"]) < start + args.frames and time.time() < end:
            tint = TINTS[step % len(TINTS)]
            lines = ["w32 0x%x %d" % (v + off, value) for v in visuals
                     for off, value in ((STATE, tint[0]), (SECOND, tint[1]), (FRAMES, 4), (SECOND_FRAMES, 4), (COOLDOWN, 0),
                                        (SHADOW, tint[2]))]
            c.sock.sendall("".join(x + "\n" for x in lines + ["wait 4"]).encode())  # one packet: one frame
            for _ in range(len(lines) + 1):
                c._answer()
            step += 1
            if step % 24 == 0:
                scratch = int(next(w for w in send("scratch")[1][0].split() if w.startswith("0x")).rstrip(","), 16)
                send("w32 0x%x 1" % scratch)
                send("w32 0x%x %d" % (scratch + 8, hit % 0x9E + 1))
                send("call %s i %d 0x%x -1" % (HIT, car, scratch), False)
                hit += 1
            elif step % 24 == 12 and h.free(sel, car):
                h.give_player(sel, mine[item % len(mine)])
                item += 1
                send("wait 3")
                send("press item 4", False)
            if status().get("flow") != "4":
                break
        result = "%d frames, %d tints, %d items, %d hits, %d karts" % (
            int(status()["retrace"]) - start, step, item - 7 * k, hit - 11 * k, len(visuals))
        send("quit", False)
        p.wait(20)
    except Exception as e:
        result = "FAILED: %s (status %s)" % (e, p.poll())
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
        x.terminate()
        x.wait()
    return name, result


def merge(new):
    """Adds the rows behind those of the shipped list: Aurora makes them in the
    order of first_frame_used, and a machine short of address space leaves the
    last ones out (mkgp2pc_shader_room)."""
    last = max(r[5] for r in pipeline_list.read(SHIPPED)[1])
    db = sqlite3.connect(SHIPPED)
    rows = sorted(new.values(), key=lambda r: r[5])
    db.executemany("INSERT INTO pipeline_cache VALUES (?, ?, ?, ?, ?, ?)", [r[:5] + (last + 1 + i,) for i, r in enumerate(rows)])
    db.commit()
    db.execute("VACUUM")
    db.close()
    print("wrote %s" % SHIPPED)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "pipeline_cover"))
    ap.add_argument("--sets", default="karts,courses")
    ap.add_argument("--only", default="", help="plays whose name contains this")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--frames", type=int, default=4000, help="of each race")
    ap.add_argument("--limit", type=float, default=90, help="seconds of a race at most")
    ap.add_argument("--spike", default="25", help="MKGP2PC_SPIKE_MS of the plays")
    ap.add_argument("--display", type=int, default=420)
    ap.add_argument("--control", type=int, default=8420)
    ap.add_argument("--merge", action="store_true", help="write the new ones into the shipped list")
    ap.add_argument("--reuse", action="store_true", help="no plays: what those in --work recorded")
    ap.add_argument("--mark", action="store_true", help="with --sets screens: give what was met first_frame_used 0")
    args = ap.parse_args()
    todo = [p for p in plays(args.sets.split(",")) if args.only in p[0]]
    print("%d plays, %d at a time" % (len(todo), args.jobs), flush=True)
    free = list(range(args.jobs))

    def one(spec):
        k = free.pop()
        try:
            return play(args, k, spec)
        finally:
            free.append(k)

    have = {(r[0], r[1]) for r in pipeline_list.read(SHIPPED)[1]}
    new, bad, met = {}, 0, {}
    with ThreadPoolExecutor(args.jobs) as ex:
        for name, result in ex.map(one, todo):
            db = os.path.join(args.work, name, "user", "mkgp2-pc", "pipeline_cache.db")
            rows = pipeline_list.read(db)[1] if os.path.exists(db) else []
            met.update({(r[0], r[1]): len(met) for r in rows if (r[0], r[1]) not in met})
            first = [r for r in rows if (r[0], r[1]) not in have and (r[0], r[1]) not in new]
            new.update({(r[0], r[1]): r for r in first})
            bad += result.startswith("FAILED") or not rows
            print("%s: %s; %d pipelines first met here" % (name, result, len(first)), flush=True)
    print("%d pipelines not in the list, %d plays failed" % (len(new), bad))
    if args.merge and new:
        merge(new)
    if args.sets == "screens":
        print("%d pipelines met in all" % len(met))
        if args.mark and not bad:
            mark(set(met))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
