#!/usr/bin/env python3
"""Leaves races through the Esc menu and starts the next one, many times in
one running game (docs/port/census.md section 68).

    python3 port/tools/esc_repeat.py --iso ISO [--exe EXE] [--rounds 40] [--seed 1] [--jobs 1]

A round: start a race one way, stay a while, leave it one way.

- in:  coin (title, coins, every selection screen), list (the developers'
       scene list, "GameMain"), page (its race set-up page, "Game"),
       ta (that page, time attack), mini (that page, a challenge game)
- at:  frames after the race was asked for (loading, course introduction),
       after the start, or after the goal
- out: the rows of the Esc menu: title, class, character, cup, list,
       restart (the same race again, left a second time by one of the others)

The rounds come from --seed. With a window (an executable that is not
*nogfx*) and xdotool and openbox every way out is chosen with the real keys in the real
menu: Esc, Down, Enter. The no-graphics program has no menu; there the
command the row gives is sent (flow=...). Prints one line per copy, with
the free memory between flows (nothing but what stays is loaded then) early
and late in the run: a number that keeps falling is memory never given back.
"""
import argparse
import concurrent.futures
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
# what the rows of port/gfx/port_menu.cpp ask for
OUT = {"restart": "flow=4,-1", "title": "flow=3,0", "class": "flow=3,1", "character": "flow=3,3", "cup": "flow=3,2",
       "list": "flow=-4,-1"}
# presses of Down from "Resume" in a race ("Back one screen" cannot be chosen there)
DOWN = {"restart": 1, "title": 2, "class": 3, "character": 4, "cup": 5, "list": 6}
LIST_ROW = {"page": 8, "list": 10}   # overlay rows of "Game" and "GameMain"


def plan(seed, rounds, ways):
    r = random.Random(seed)
    at = [("load", 2), ("load", 40), ("load", 150), ("load", 400), ("start", 5), ("start", 300), ("start", 1500), ("goal", 60), ("goal", 400)]
    weight = [2, 2, 2, 2, 2, 3, 2, 1, 1]
    out = []
    for _ in range(rounds):
        out.append((r.choice(ways), r.choices(at, weight)[0],
                    r.choice(["title", "title", "title", "class", "character", "cup", "list", "restart"]), r.randrange(1 << 30)))
    return out


COPIES = []


class Copy:
    def __init__(self, args, number):
        self.args, self.dir = args, os.path.abspath(os.path.join(args.work, str(number)))
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir)
        self.window = "nogfx" not in os.path.basename(args.exe)
        port = args.control + number
        self.env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0",
                        MKGP2PC_LINK="0", SDL_AUDIO_DRIVER="dummy", MKGP2PC_FAST="1", MKGP2PC_DEBUG="1")
        self.x = None
        if self.window:
            display = f":{port}"   # one of its own for every copy: the keys go to it
            self.x = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL)
            self.env.update(DISPLAY=display)
            self.env.pop("XAUTHORITY", None)
            time.sleep(2)
            # without a window manager no window has the keyboard (wine_gfx.sh starts its own)
            if not args.exe.endswith(".sh"):
                self.wm = subprocess.Popen(["openbox"], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                time.sleep(1)
        self.log = os.path.join(self.dir, "log.txt")
        with open(self.log, "w") as log:
            self.p = subprocess.Popen([os.path.abspath(args.exe)], cwd=self.dir, env=self.env, stdout=log, stderr=subprocess.STDOUT,
                                      start_new_session=True)
        self.c = None
        COPIES.append(self)
        for _ in range(240):
            try:
                self.c = Control(port=port, timeout=300.0)
                break
            except Exception:
                if self.p.poll() is not None:
                    break
                time.sleep(0.5)
        if self.c is None:
            raise RuntimeError("no answer on the control port")

    def end(self):
        for p in (self.p, self.x):
            if p is not None:
                try:
                    os.killpg(p.pid, signal.SIGKILL) if p is self.p else p.kill()
                except OSError:
                    pass

    def send(self, line):
        ok, rows, why = self.c.send(line)
        if not ok:
            raise RuntimeError(f"{line}: {why}")
        return rows

    def status(self):
        return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", " ".join(self.send("status")))}

    def flow(self):
        return int(self.status()["flow"])

    def until(self, test, what, frames, press=None, step=10):
        for _ in range(frames // step):
            if test():
                return
            if press:
                self.send(press)
            self.send(f"wait {step}")
        raise RuntimeError(f"not reached: {what} (flow {self.flow()})")

    def key(self, *names):
        for n in names:
            subprocess.run(["xdotool", "key", "--delay", "60", n], env=self.env, check=True)
            time.sleep(0.15)

    def leave(self, out):
        if not self.window:
            self.send(OUT[out])
            self.send("wait 3")
            return
        # While a flow is being built the rows of the menu are grey and Down
        # passes over them to "Quit the game": wait for the main loop.
        for _ in range(600):
            before = int(self.status()["flow_ticks"])
            self.send("wait 2")
            if int(self.status()["flow_ticks"]) > before:
                break
        # an open menu stops the game: no "wait" until it is closed again
        self.key("Escape")
        for _ in range(100):
            if self.status()["menu"] == "1":
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("the menu did not open")
        # "Restart this race" can be chosen in a race only
        self.key(*["Down"] * (DOWN[out] - (self.flow() != 4)), "Return")
        for _ in range(100):
            if self.status()["menu"] == "0":
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("the menu did not close")
        self.send("wait 3")

    def scene_list(self, row):
        if self.flow() != -4:
            self.send(OUT["list"])
            self.send("wait 40")
        for _ in range(30):   # the list remembers its cursor
            at = [int(m.group(1)) for m in (re.match(r"layer 2 column 1 row (\d+): =>", t) for t in self.send("overlay")) if m]
            if at and at[0] == row:
                break
            self.send("press service 3")
            self.send("wait 6")
        else:
            raise RuntimeError("the row of the scene list was not found")
        self.send("press item")
        self.send("wait 3")

    def setting(self, row, good, times=1):
        """The set-up page: steps the row's number until it is good, `times` times."""
        while self.row != row:
            self.send("press devdown 3")
            self.send("wait 6")
            self.row += 1
        for _ in range(60):
            text = [t for t in self.send("overlay") if re.match(rf"layer 2 column 3 row {row}:", t)]
            m = re.search(r": *(\d+) :", text[0].split(":", 1)[1])
            times -= good(int(m.group(1)))
            if times <= 0:
                return
            self.send("press item 3")
            self.send("wait 6")
        raise RuntimeError(f"row {row} of the set-up page did not reach the wanted number")

    def go_in(self, way):
        """To a race that has just been asked for."""
        now = self.flow()
        if way == "coin" or now == 3 and self.at_selection:
            if now != 3:
                self.send(OUT["title"])
                self.send("wait 60")
            if not self.at_selection:
                self.send("coin")
                self.send("coin")
            self.until(lambda: self.flow() == 4, "a race from the menus", 12000, "press item 4", 40)
        elif way == "list":
            self.scene_list(LIST_ROW["list"])   # without a race set up the port starts the normal flow
            if self.flow() != 4:
                self.at_selection = False
                self.go_in("coin")
        else:
            self.scene_list(LIST_ROW["page"])
            self.send("wait 40")
            if self.flow() != 2:
                raise RuntimeError("the set-up page did not open")
            self.row = 0
            if way == "mini":
                self.setting(0, lambda v: v >= 9, 1 + self.minis % 8)
                self.minis += 1
            elif self.minis:
                self.setting(0, lambda v: 1 <= v <= 8)
            if way != "page":
                self.setting(6, lambda v: v == (1 if way == "ta" else 0))
            elif self.minis or self.tas:
                self.setting(6, lambda v: v == 0)
            self.tas += way == "ta"
            self.send("press devstart 3")
            self.until(lambda: self.flow() in (4, 15), "a race from the set-up page", 600)
        self.at_selection = False

    def stay(self, at):
        kind, frames = at
        if kind != "load":
            self.until(lambda: self.status()["race_started"] == "1" or self.flow() == 15, "the start", 12000)
            if self.flow() == 15:   # a challenge game has no race clock: just stay
                self.send(f"wait {600 + frames}")
                return
            self.send("autodrive on")
        if kind == "goal":
            self.until(lambda: self.status()["race_ended"] == "1" or self.flow() != 4, "the goal", 30000, step=60)
        self.send(f"wait {frames}")

    def round(self, way, at, out, seed):
        self.go_in(way)
        self.stay(at)
        if self.flow() != 3:
            if out == "restart" and self.flow() != 4:
                out = "title"
            self.leave(out)
            if out == "restart":
                r = random.Random(seed)
                self.stay(("load", r.choice([1, 30, 200])))
                out = r.choice(["title", "cup", "list"])
                self.leave(out)
        else:   # the game went on to the title by itself
            out = "title"
            self.send(OUT[out])
        self.at_selection = out in ("class", "character", "cup")
        self.send("wait 60")

    def heap(self):
        """Free KB and the number of blocks each time a flow has been
        deleted and the next is about to be built (HeapStats_DumpForTag's
        lines in the log)."""
        text = open(self.log, errors="replace").read()
        return [(int(a), int(b)) for a, b in re.findall(
            r"construct before ---\s*\n.*\n.*?all\s+(\d+)\[kb\].*\n.*\n.*?block\s+(\d+)", text)]


def one(args, number):
    seed = args.seed + number
    copy = None
    done = 0
    where = "the start"
    try:
        copy = Copy(args, number)
        copy.at_selection = False
        copy.minis = copy.tas = 0   # rounds that changed the set-up page (it remembers its numbers)
        copy.send("wait 200")
        rounds = plan(seed, args.rounds, args.ways.split(","))
        if args.only:
            way, at, out = args.only.split(",")
            kind, frames = at.split("+")
            rounds = [(way, (kind, int(frames)), out, 1)] * args.rounds
        for way, at, out, r in rounds:
            where = f"in {way}, at {at[0]}+{at[1]}, out {out}"
            with open(os.path.join(copy.dir, "rounds.txt"), "a") as f:
                f.write(f"{done + 1} {where}\n")
            copy.round(way, at, out, r)
            done += 1
        copy.send(OUT["title"])   # the last round may have ended in the scene list
        copy.until(lambda: copy.flow() == 3, "the title", 600)
        result = "PASS"
    except Exception as e:
        time.sleep(4)   # the crash report is being written
        dead = copy is None or copy.p.poll() is not None
        result = f"{f'DIED (exit code {copy.p.returncode if copy else None})' if dead else 'FAILED'} in round {done + 1} ({where}): {type(e).__name__}: {e}"[:400]
    finally:
        if copy:
            copy.end()
            h = copy.heap()
            if h:
                n = max(1, len(h) // 4)
                result += "; free between flows, first and last quarter: " + " / ".join(
                    f"{min(a for a, _ in q)}..{max(a for a, _ in q)} KB in {min(b for _, b in q)}..{max(b for _, b in q)} blocks"
                    for q in (h[:n], h[-n:]))
    print(f"seed {seed}: {done} rounds, {result}", flush=True)
    return result == "PASS"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "esc_repeat"))
    ap.add_argument("--control", type=int, default=29950, help="first control port (one per copy)")
    ap.add_argument("--rounds", type=int, default=40)
    ap.add_argument("--seed", type=int, default=1, help="the first copy's; the others count up")
    ap.add_argument("--ways", default="coin,coin,list,page", help="the ways in to draw from")
    ap.add_argument("--only", metavar="IN,KIND+FRAMES,OUT", help="the same round every time, such as coin,goal+400,title")
    ap.add_argument("--jobs", type=int, default=1, help="copies side by side, each with its own seed")
    args = ap.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: [c.end() for c in COPIES] + [os._exit(1)])
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda n: one(args, n), range(args.jobs)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
