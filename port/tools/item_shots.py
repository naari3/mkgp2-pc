#!/usr/bin/env python3
"""Pictures of every item of a race: held, used, and striking the player.

    python3 port/tools/item_shots.py --exe build/pc-gfx/cmake/mkgp2-gfx --iso THE.iso \\
        --out shots/w --items 0x01-0x9E --aspect 16:9
    python3 port/tools/item_shots.py --sheets OUT shots/w [shots/n ...]

A solo race starts at once (MKGP2PC_START_SCENE), the automatic driver drives,
and the game then goes on only by the control port's `resume`, `wait` and `pause`, so
that a frame is the same frame in every run: pictures of two builds, of 4:3 and 16:9, or
with and without the high resolution textures show the same moment. For each
item, one after the other:

  use   the item is put into the player's hand as an item box would
        (extra_plays.py giveitems), and used
  hit   clCarObject::ApplyIncomingItem on the player's kart with a made-up
        ItemObject of that kind: what the item does to the one it strikes

each with a picture at the frames of --at after it. --hops drives with hops
and takes a picture every few frames while the kart is in the air or drifts
behind its shield. --sheets puts the pictures of an item in one row, one row
below the other for each folder.

--what screen starts each of the game's effects over the whole screen (--only
picks some); with --resize 1333x751,700x600 the window's size is changed in the middle
of each (xdotool; give a --size that holds them). --scene FLOW,NAME=VALUE,... sets variables and
goes to a flow (nav.h): `--start 600 --env MKGP2PC_START_SCENE=3 --scene 14,g_cupId=13`
is the demo of Bowser's challenge, `--start 300 --scene
4,g_cupId=3,g_longRoundFlag=1` a race on the long round of Wario's colosseum.

A group of --group items is one process. Linux only (Xvfb). Pictures of the
game stay out of the repository.
"""
import argparse
import os
import socket
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from extra_plays import Hand, NOT_HELD, OWN_ITEMS, TRIPLES  # noqa: E402
from frame_shots import read_xwd  # noqa: E402
from mkgp2ctl import Control  # noqa: E402

DRIFTING = 0xB1  # clCarObject::drifting
HIT = "ApplyIncomingItem__11clCarObjectFP10ItemObjecti"


class Play:
    def __init__(self, args, k, name):
        self.args = args
        self.out = args.out
        work = os.path.abspath(os.path.join(args.out, "run", name))
        self.fb = os.path.join(work, "fb")
        os.makedirs(self.fb, exist_ok=True)
        disp = args.display + k
        try:
            socket.create_connection(("127.0.0.1", args.control + k), 0.5).close()
            sys.exit("control port %d is in use: a copy of an earlier run is still there" % (args.control + k))
        except OSError:
            pass
        self.x = subprocess.Popen(["Xvfb", ":%d" % disp, "-screen", "0", args.size + "x24", "-fbdir", self.fb],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        env = dict(os.environ, DISPLAY=":%d" % disp, XDG_DATA_HOME=os.path.join(work, "user"),
                   MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_FAST="1", MKGP2PC_FAST_SHOW_HZ=str(args.show_hz), MKGP2PC_CARD="0", MKGP2PC_LINK="0",
                   MKGP2PC_BACKUP="0", MKGP2PC_ALLOW_CPU="1", MKGP2PC_DEBUG="1", MKGP2PC_START_SCENE="4",
                   SDL_AUDIODRIVER="dummy", SDL_AUDIO_DRIVER="dummy", MKGP2PC_CONTROL=str(args.control + k),
                   MKGP2PC_SCRIPT="%d pause" % args.start)
        if args.aspect:
            env["MKGP2PC_ASPECT"] = args.aspect
        if args.hires:
            env.update(MKGP2PC_HIRES="1", MKGP2PC_HIRES_DIR=os.path.abspath(args.hires))
        if args.resize:
            env["MKGP2PC_RESIZABLE"] = "1"
        for e in args.env:
            a, b = e.split("=", 1)
            env[a] = b
        self.log = open(os.path.join(work, "log.txt"), "w")
        self.p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=self.log,
                                  stderr=subprocess.STDOUT)
        for _ in range(240):
            try:
                self.c = Control(args.control + k, timeout=120.0)
                break
            except Exception:
                if self.p.poll() is not None:
                    raise SystemExit("the game ended, see %s/log.txt" % work)
                time.sleep(0.5)
        end = time.time() + 300
        while " paused 1" not in " " + " ".join(self.send("status")[1]).replace("=", ""):
            if time.time() > end:
                raise SystemExit("frame %d not reached: %s" % (args.start, self.send("status")))
            time.sleep(0.3)
        self.now = int(status(self)["retrace"])

    def send(self, line):
        r = self.c.send(line)
        if not r[0]:
            raise RuntimeError("%s: %s" % (line, r[1]))
        return r

    def step(self, n):
        """n frames on. The commands of one packet are taken in one frame, so
        the pause comes at the same frame however fast the machine is; the last
        frame is a single step, which is drawn (the others need not be)."""
        if n > 3:
            self.c.sock.sendall(b"resume\nwait %d\npause\n" % (n - 1))
            for _ in range(3):
                ok, lines, why = self.c._answer()
                if not ok:
                    raise RuntimeError(why)
            self.now = int(status(self)["retrace"])
            n = 1
        for _ in range(n):
            self.now += 1
            self.send("step")
            while int(status(self)["retrace"]) < self.now:
                pass

    def shot(self, name):
        time.sleep(self.args.settle)
        from PIL import Image
        w, h, rows = read_xwd(os.path.join(self.fb, "Xvfb_screen0"))
        Image.frombytes("RGB", (w, h), b"".join(rows)).save(os.path.join(self.out, name + ".png"), compress_level=1)

    def shots(self, name):
        now = 0
        for at in self.args.at:
            self.step(at - now)
            now = at
            self.shot("%s_%03d" % (name, at))
            if self.args.log:
                print("%s_%03d" % (name, at), " | ".join(self.send("autodrive")[1]), flush=True)

    def close(self):
        try:
            self.c.send("quit")
        except Exception:
            pass
        try:
            self.p.wait(8)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        self.x.kill()
        self.x.wait()


def status(pl):
    w = " ".join(pl.send("status")[1]).replace("=", " ").split()
    return dict(zip(w[::2], w[1::2]))


def race(pl, hops):
    """To the first free frame of the race; returns (hand, ItemSelect, clCarObject)."""
    h = Hand(pl.send)
    sel, car = h.player()
    if not sel or not car:
        raise SystemExit("no race at frame %d" % pl.args.start)
    pl.send("autodrive on plain")
    if hops:
        pl.send("autodrive hops on")
    first = None
    while True:  # the race's clock counts down: loading takes more or fewer frames from run to run
        now = status(pl)
        t = float(now.get("time", 0))
        if now.get("race_started") == "1":
            first = first or t
            if first - t >= pl.args.time:
                break
        pl.step(1 if first and first - t > pl.args.time - 1 else 20)
    pl.send("clock hold")
    return h, sel, car


def settle(pl, h, sel, car):
    for _ in range(40):
        if h.free(sel, car):
            return
        pl.send("press item 4")
        pl.step(25)


def items(args, k, group):
    pl = Play(args, k, "%02X" % group[0])
    try:
        h, sel, car = race(pl, False)
        for item in group:
            chara = h.s32(h.u32(car + 4) + 4) if item in OWN_ITEMS else None
            if item not in NOT_HELD and (item not in OWN_ITEMS or chara == OWN_ITEMS[item]) and "use" in args.what:
                settle(pl, h, sel, car)
                h.give_player(sel, item)
                pl.step(40)
                pl.shot("%02X_held" % item)
                pl.send("press item 4")
                pl.shots("%02X_use" % item)
                for _ in range(2 if item in TRIPLES else 0):
                    pl.send("press item 4")
                    pl.step(50)
                pl.step(60)
            if "hit" in args.what:
                scratch = next(w for w in pl.send("scratch")[1][0].split() if w.startswith("0x")).rstrip(",")
                pl.send("w32 0x%x 1" % int(scratch, 16))
                pl.send("w32 0x%x %d" % (int(scratch, 16) + 8, item))
                try:
                    pl.send("call %s i %d %s -1" % (HIT, car, scratch))
                except RuntimeError as e:
                    print("%02X: %s" % (item, e), flush=True)
                pl.shots("%02X_hit" % item)
                pl.step(120)
        return None
    except Exception as e:
        return "group %02X: %s (status %s)" % (group[0], e, pl.p.poll())
    finally:
        pl.close()


def resize(args, size):
    env = dict(os.environ, DISPLAY=":%d" % args.display)
    windows = subprocess.check_output(["xdotool", "search", "--onlyvisible", "--name", "."], env=env, text=True)
    subprocess.check_call(["xdotool", "windowsize", windows.split()[0]] + size.split("x"), env=env)


FX = (("fade", 1, 0.2), ("iris", 2, 0.4), ("flash", 3, 1.0), ("shake", 4, 2.0), ("warp", 6, 2.5))


def scene(args, k):
    """A flow of the game (nav.h) on a course, from the title: --scene FLOW[,NAME=VALUE ...]."""
    flow, *sets = args.scene.split(",")
    pl = Play(args, k, "scene")
    try:
        pl.send("flow=%s,0" % flow)
        again = 10 if status(pl)["flow"] == flow else 0
        while again or status(pl)["flow"] != flow:  # leaving the scene resets the choice: set until the new one is made
            again = max(again - 1, 0)
            for s in sets:
                pl.send("w32 %s" % s.replace("=", " "))
            pl.step(1)
        pl.shots("scene")
        return None
    finally:
        pl.close()


def screen(args, k):
    """The effects over the whole screen (clScreenEffect.cpp), one by one."""
    pl = Play(args, k, "screen")
    try:
        race(pl, False)
        for name, mode, seconds in FX:
            if args.only and name not in args.only.split(","):
                continue
            pl.send("call Start__14clScreenEffectFfi i [ms_instance__29teSingleton<14clScreenEffect>] f:%g %d" % (seconds, mode))
            pl.shots(name)
            for size in args.resize.split(",") if args.resize else ():
                resize(args, size)
                pl.step(1)
                pl.shot("%s_%s" % (name, size))
            pl.step(170)
        return None
    finally:
        pl.close()


def hops(args, k):
    pl = Play(args, k, "hops")
    try:
        h, sel, car = race(pl, True)
        n = last = 0
        for f in range(args.hops):
            pl.step(1)
            if (h.u32(car + DRIFTING - 1) >> 8 & 0xFF) and f - last >= args.every:
                pl.shot("hop_%05d" % f)
                last, n = f, n + 1
        print("%d pictures of hops" % n, flush=True)
    finally:
        pl.close()


def sheets(out, folders, columns, width, per=7):
    from PIL import Image, ImageDraw
    os.makedirs(out, exist_ok=True)
    rows = []
    for key in sorted({n.split("_")[0] for n in os.listdir(folders[0]) if n.endswith(".png")}):
        for f in folders:
            names = sorted(n for n in os.listdir(f) if n.endswith(".png") and n.startswith(key + "_"))
            names.sort(key=lambda n: ("held", "use", "hit").index(n.split("_")[1][:4].rstrip(".")) if "hop" not in n else 0)
            for i in range(0, len(names), columns):
                rows.append([os.path.join(f, n) for n in names[i:i + columns]])
    done, box = 0, {}
    while rows:
        ims = []
        for row in rows[:per]:
            line = []
            for p in row:
                im = Image.open(p)
                d = os.path.dirname(p)
                if d not in box:  # the window on the virtual screen
                    box[d] = im.convert("L").point(lambda v: 255 if v > 8 else 0).getbbox()
                im = im.crop(box[d])
                im = im.resize((width, im.height * width // im.width))
                ImageDraw.Draw(im).text((3, 3), os.path.basename(p)[:-4], fill=(255, 255, 0))
                line.append(im)
            ims.append(line)
        rows = rows[per:]
        hgt = sum(line[0].height for line in ims)
        sheet = Image.new("RGB", (width * max(len(x) for x in ims), hgt))
        y = 0
        for line in ims:
            for i, im in enumerate(line):
                sheet.paste(im, (i * width, y))
            y += line[0].height
        sheet.save(os.path.join(out, "sheet_%03d.jpg" % done), quality=88)
        done += 1
    print("%d sheets in %s" % (done, out))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--out")
    ap.add_argument("--items", default="0x01-0x9E", help="first-last, or single ones with commas")
    ap.add_argument("--what", default="use,hit")
    ap.add_argument("--at", default="12,40,90,150", type=lambda s: [int(x) for x in s.split(",")])
    ap.add_argument("--only", help="with --what screen: fade, iris, flash, shake, warp, with commas")
    ap.add_argument("--scene", metavar="FLOW,NAME=VALUE", help="instead: a flow of the game with these variables set")
    ap.add_argument("--resize", metavar="WxH,...", help="with --what screen: the window's sizes in the middle of each effect")
    ap.add_argument("--hops", type=int, default=0, metavar="FRAMES")
    ap.add_argument("--every", type=int, default=6)
    ap.add_argument("--aspect")
    ap.add_argument("--hires", metavar="FOLDER")
    ap.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    ap.add_argument("--size", default="960x720")
    ap.add_argument("--start", type=int, default=1100, help="the retrace the steps begin at, before the race's start")
    ap.add_argument("--time", type=float, default=3, help="seconds of the race to let pass first")
    ap.add_argument("--group", type=int, default=14)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--show-hz", type=float, default=8, help="frames a second drawn between the pictures (too few fill the memory with textures not yet given back)")
    ap.add_argument("--log", action="store_true", help="a line of the kart's state at each picture")
    ap.add_argument("--settle", type=float, default=0.25)
    ap.add_argument("--control", type=int, default=7800)
    ap.add_argument("--display", type=int, default=170)
    ap.add_argument("--sheets", nargs="+", metavar="FOLDER")
    ap.add_argument("--columns", type=int, default=9)
    ap.add_argument("--width", type=int, default=210)
    args = ap.parse_args()
    if args.sheets:
        return sheets(args.sheets[0], args.sheets[1:], args.columns, args.width)
    os.makedirs(args.out, exist_ok=True)
    if args.scene:
        return scene(args, 0)
    if args.what == "screen":
        return screen(args, 0)
    if args.hops:
        return hops(args, 0)
    ids = []
    for part in args.items.split(","):
        lo, _, hi = part.partition("-")
        ids += range(int(lo, 0), int(hi or lo, 0) + 1)
    groups = [ids[i:i + args.group] for i in range(0, len(ids), args.group)]
    with ThreadPoolExecutor(args.jobs) as ex:
        bad = [r for r in ex.map(lambda g: items(args, g[0], g[1]), enumerate(groups)) if r]
    for r in bad:
        print(r)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
