#!/usr/bin/env python3
"""Random input for the game, for hours if wanted, that can be played again
(docs/port/fuzz.md).

    python3 port/tools/fuzz.py --iso ISO [--exe EXE] [--seed 1] [--runs 8] [--jobs 3] [--frames 40000]
    python3 port/tools/fuzz.py --iso ISO [--exe EXE] --sweep 2600 --runs 24
    python3 port/tools/fuzz.py --iso ISO [--exe EXE] --again WORK/SEED

--sweep plays one fixed way (title, coins, selection screens, race on
autodrive, results, continue) again and again and leaves each time a little
later, so that every screen is left at every age; the seed moves the wheel
at another screen, and the offsets.

A run is an input script (MKGP2PC_SCRIPT_FILE) made from its seed alone:
coins, the item and cancel buttons, the wheel, the pedals, the card, one
screen back, the ways out of the Esc menu (title, class, character, cup,
restart, the developers' scene list), the service button and at last the
test button. Every input has its frame number, so the same seed plays the
same game: `input.txt` in the run's folder is the whole of it, and --again
plays that file (cut it down by hand to find what matters).

With a window (an executable not named *nogfx*) real keys come on top:
Esc and rows of the menu with its settings, P, O, F8, F9, F10, Tab, and new
window sizes (MKGP2PC_RESIZABLE=1). They fall where the clock puts them;
`keys.txt` says what was sent in which frame, and --again sends it again at
those frames. `quit` rows are left out.

Settings, card and dumps are made new in the run's folder; nothing outside
it is read or written but the disc image.

One line a run: PASS, DIED (with the backtrace's first lines), or STOPPED
(no frame for a minute). Reports of a sanitizer build are listed once each
at the end, those of port/tools/fuzz_known.txt left out.
"""
import argparse
import collections
import concurrent.futures
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
KNOWN = os.path.join(HERE, "fuzz_known.txt")


def script(seed, frames, card):
    """[(frame, command)] of one run."""
    r = random.Random(seed)
    out = []
    now = [400]

    def do(cmd, wait=0):
        out.append((now[0], cmd))
        now[0] += wait

    def button(name, hold):
        do(f"ctl:press_{name}_{hold}", hold)

    def wheel(v):
        do(f"ctl:steer_{v:.2f}")

    def menus():
        for _ in range(r.randrange(1, 4)):
            do("coin", r.randrange(1, 12))
        if card and r.random() < 0.7:
            now[0] += r.randrange(0, 90)
            do("card", r.randrange(1, 60))
        pace = r.choice([8, 25, 40, 40, 90])
        for _ in range(r.randrange(10, 70)):
            what = r.random()
            if what < 0.25:   # another entry
                wheel(r.choice([-1, 1]))
                now[0] += r.randrange(2, 20)
                wheel(0)
            elif what < 0.30:
                do("back")
            elif what < 0.36:
                button("cancel", r.randrange(1, 8))
            elif what < 0.38:
                do("coin")
            button("item", r.randrange(1, 8))
            now[0] += r.randrange(1, 2 * pace)

    def drive():
        until = now[0] + r.choice([200, 1500, 4000, 9000])
        steer = 0.0
        while now[0] < until:
            steer = max(-1.0, min(1.0, steer * 0.7 + r.uniform(-0.8, 0.8)))
            wheel(steer)
            what = r.random()
            if what < 0.08:
                do(f"ctl:accel_{r.choice([0, 0.4, 1, 1])}")
            elif what < 0.12:
                button("brake", r.randrange(1, 60))
            elif what < 0.35:
                button("item", r.choice([1, 2, 4, 30, 90]))
            elif what < 0.37:
                do("ctl:press_cancel_3")
                button("item", 3)
            elif what < 0.375:
                do("coin")
            now[0] += r.randrange(2, 40)

    def autodrive():   # to the goal and through the results
        do("ctl:autodrive_on", r.choice([6000, 9000, 12000]))
        do("ctl:autodrive_off")

    def leave():
        do(r.choice(["flow=3,0", "flow=3,0", "flow=3,1", "flow=3,2", "flow=3,3", "flow=4,-1", "flow=-4,-1"]),
           r.choice([1, 3, 20, 100]))
        if out[-1][1] == "flow=-4,-1":   # the scene list: down some rows, choose
            for _ in range(r.randrange(0, 5)):
                button("service", 3)
                now[0] += 6
            button("item", 3)
            now[0] += r.randrange(20, 200)

    def storm():   # everything at once, as someone leaning on the panel
        for _ in range(r.randrange(20, 200)):
            what = r.randrange(6)
            if what == 0:
                button(r.choice(["item", "cancel", "left", "right", "accel", "brake"]), r.randrange(1, 4))
            elif what == 1:
                wheel(r.uniform(-1, 1))
            elif what == 2:
                do(f"ctl:{r.choice(['accel', 'brake'])}_{r.choice([0, 0.5, 1])}")
            elif what == 3:
                do("coin")
            elif what == 4:
                do("card" if card else "back")
            else:
                button("service", 1)
            now[0] += r.randrange(0, 5)

    while now[0] < frames:
        menus()
        do("ctl:accel_1")
        r.choices([drive, autodrive, storm, lambda: None], [6, 3, 1, 1])[0]()
        do("ctl:accel_0")
        if r.random() < 0.3:
            storm()
        if r.random() < 0.65:
            leave()
    if r.random() < 0.4:   # the test menu; its EXIT starts the program again, so it comes last
        for _ in range(3):
            button("test", 10)
            now[0] += 30
        for _ in range(r.randrange(5, 60)):
            button(r.choice(["service", "service", "test"]), 4)
            now[0] += r.randrange(4, 30)
    do("quit")
    return out


def sweep(seed, frames, card, deep):
    """The same way through the game again and again, each time left for the
    title a little later: every screen on it is left at every age."""
    out, at = [], 400
    step = deep * deep / (2 * frames)   # so that the last round reaches `deep`
    turn = seed // 2 % 12               # the press before which the wheel goes right once: other entries
    depth = step * (0.2 + 0.13 * (seed % 7))
    while depth < deep:
        end = at + int(depth)
        way = [(0, "coin"), (4, "coin"), (30, "card")][:3 if card else 2]
        for i in range(60):
            t = 60 + 40 * i
            if i == turn or i == turn + 1 + seed % 3:
                way += [(t - 14, "ctl:steer_1"), (t - 6, "ctl:steer_0")]
            way.append((t, "ctl:press_item_4"))
        way.append((2470, "ctl:autodrive_on"))
        way += [(t, "ctl:press_item_4") for t in range(8000, deep, 170)]   # results, continue
        if seed % 4 < 2:
            way.append((7000, "coin"))
        out += [(at + t, c) for t, c in sorted(way) if at + t < end]
        out += [(end, "ctl:autodrive_off"), (end, "flow=3,0")]
        at = end + 60
        depth += step
    return out + [(at + 100, "quit")]


KEYS = [("menu", 5), ("F8", 2), ("F9", 1), ("F10", 1), ("p", 2), ("o", 1), ("Tab", 1), ("size", 2)]


class Run:
    def __init__(self, args, seed, again=None):
        self.args, self.seed = args, seed
        self.dir = os.path.abspath(os.path.join(args.work, str(seed)) + ("_again" if again else ""))
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir)
        self.window = "nogfx" not in os.path.basename(args.exe)
        self.log = os.path.join(self.dir, "log.txt")
        self.replay = None
        card = seed % 2 == 0
        path = os.path.join(self.dir, "input.txt")
        if again:
            shutil.copy(os.path.join(again, "input.txt"), path)
            card = "card 1" in open(os.path.join(again, "run.txt")).read()
            keys = os.path.join(again, "keys.txt")
            if os.path.exists(keys):
                self.replay = [(int(t.split()[0]), t.split()[1:]) for t in open(keys)]
        else:
            with open(path, "w") as f:
                f.write("".join(f"{at} {cmd}\n" for at, cmd in (
                    sweep(seed, args.frames, card, args.sweep) if args.sweep else script(seed, args.frames, card))))
        with open(os.path.join(self.dir, "run.txt"), "w") as f:
            f.write(f"seed {seed} frames {args.frames} card {int(card)} exe {args.exe}\n")
        self.port = args.control + seed % 1000
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("MKGP2PC_") or k in
                    ("MKGP2PC_MSVCP", "MKGP2PC_HEAP_FILL", "MKGP2PC_WINE_PREFIX", "MKGP2PC_WINE_EXE")}
        self.env.update(MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(self.port), MKGP2PC_CARD=str(int(card)),
                        MKGP2PC_CARD_FILE="card.bin", MKGP2PC_LINK="0", MKGP2PC_FAST="1", MKGP2PC_BOOT_SKIP="1",
                        MKGP2PC_SCRIPT_FILE="input.txt", MKGP2PC_INI="mkgp2-pc.ini", MKGP2PC_RESIZABLE="1",
                        SDL_AUDIO_DRIVER="dummy", XDG_DATA_HOME=self.dir)
        self.env.setdefault("ASAN_OPTIONS", "halt_on_error=0:detect_leaks=0")
        self.env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1")
        self.helpers = []

    def status(self):
        return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", " ".join(self.c.send("status")[1]))}

    def key(self, *names):
        subprocess.run(["xdotool", "key", "--delay", "40", *names], env=self.env, stderr=subprocess.DEVNULL)

    def send_key(self, what):
        if what[0] == "menu":
            self.key("Escape")
            time.sleep(0.4)
            if self.status()["menu"] == "1":
                self.key(*what[1:])
                time.sleep(0.2)
            for _ in range(4):   # out again, whatever list is open
                if self.status()["menu"] == "0":
                    break
                self.key("Escape")
                time.sleep(0.3)
        elif what[0] == "p":
            self.key("p")
            time.sleep(0.3)
            if self.status()["paused"] == "1":
                self.key("o")
                self.key("p")
        elif what[0] == "Tab":
            subprocess.run(["xdotool", "keydown", "Tab"], env=self.env)
            time.sleep(0.5)
            subprocess.run(["xdotool", "keyup", "Tab"], env=self.env)
        elif what[0] == "size":
            w = subprocess.run(["xdotool", "search", "--name", "^mkgp2-pc$"], env=self.env, capture_output=True, text=True).stdout.split()
            if w:
                subprocess.run(["xdotool", "windowsize", w[-1], what[1], what[2]], env=self.env, stderr=subprocess.DEVNULL)
        else:
            self.key(what[0])

    def make_key(self, r):
        what = r.choices([k for k, _ in KEYS], [n for _, n in KEYS])[0]
        if what == "menu":
            # Up from "Resume", or a Down too many, is "Quit the game": count the rows that can
            # be chosen (port_menu.cpp). Those that lead away need the main loop, which stands
            # still while a flow loads; "Restart this race" needs a race.
            one = self.status()
            time.sleep(0.15)
            two = self.status()
            runs = one["flow_ticks"] != two["flow_ticks"]
            settings = 1 + (5 + (two["flow"] == "4") if runs else 0)
            down = r.randrange(0, settings + 1)
            more = [r.choice(["Down", "Left", "Right", "Down", "Return"]) for _ in range(r.randrange(0, 14))]
            return ["menu"] + ["Down"] * down + ["Return"] + (more if down == settings else [])
        if what == "size":
            return ["size", str(r.choice([1, 160, 320, 641, 800, 1000, 1200])), str(r.choice([1, 120, 240, 481, 600, 900]))]
        return [what]

    def play(self):
        if self.window:
            display = f":{self.port}"
            self.env["DISPLAY"] = display
            self.env.pop("XAUTHORITY", None)
            quiet = dict(stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.helpers.append(subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], **quiet))
            time.sleep(2)
            if not self.args.exe.endswith(".sh"):
                self.helpers.append(subprocess.Popen(["openbox"], env=self.env, **quiet))
                time.sleep(1)
        with open(self.log, "w") as log:
            self.p = subprocess.Popen([os.path.abspath(self.args.exe)], cwd=self.dir, env=self.env, stdout=log,
                                      stderr=subprocess.STDOUT, start_new_session=True)
        r = random.Random(self.seed + 1)
        self.c = None
        last, moved = -1, time.time()
        keys = open(os.path.join(self.dir, "keys.txt"), "w") if self.window else None
        while True:
            try:
                self.p.wait(1.0 if self.window else 4.0)
                break
            except subprocess.TimeoutExpired:
                pass
            text = tail(self.log)
            if "Unhandled exception" in text or re.search(r"crash: .* complete", text):
                time.sleep(5)
                return self.verdict("DIED")
            try:
                if self.c is None:
                    self.c = Control(port=self.port, timeout=20.0)
                at = int(self.status()["retrace"])
                if at != last:
                    if at < last:   # the test menu's EXIT: the program has started again
                        return self.verdict("PASS (started again)")
                    last, moved = at, time.time()
                if self.window and self.replay is not None:
                    while self.replay and self.replay[0][0] <= at:
                        what = self.replay.pop(0)[1]
                        keys.write(f"{at} {' '.join(what)}\n")
                        keys.flush()
                        self.send_key(what)
                elif self.window and at > 300 and r.random() < 0.3:
                    what = self.make_key(r)
                    keys.write(f"{at} {' '.join(what)}\n")
                    keys.flush()
                    self.send_key(what)
            except Exception:
                self.c = None
            if time.time() - moved > self.args.stall:
                return self.verdict(f"STOPPED after frame {last}")
        if self.p.returncode == 0 and "quit at retrace" not in tail(self.log):
            return f"PASS (ended early, frame {last}: the menu's Quit)"
        return self.verdict("PASS" if self.p.returncode == 0 else f"DIED (exit code {self.p.returncode})")

    def verdict(self, text):
        if text.startswith("DIED"):
            log = open(self.log, errors="replace").read()
            at = max(log.rfind("Unhandled exception"), log.rfind("ERROR: AddressSanitizer"), log.rfind("HSD_Panic"), log.rfind("crash: "))
            if at >= 0:
                text += ": " + " | ".join(log[at:].splitlines()[:3])[:300]
        return text

    def end(self):
        try:
            os.killpg(self.p.pid, signal.SIGKILL)
        except (OSError, AttributeError):
            pass
        for h in self.helpers:
            h.kill()
            h.wait()


def tail(path, n=3000):
    with open(path, "rb") as f:
        f.seek(0, 2)
        f.seek(max(0, f.tell() - n))
        return f.read().decode("utf-8", "replace")


def reports(path):
    """The sanitizers' findings of a log: one line each, without addresses."""
    out = collections.Counter()
    text = open(path, errors="replace").read()
    for m in re.finditer(r"([\w/.+-]+:\d+):\d+: runtime error: (.*)", text):
        out[os.path.relpath(m.group(1), ROOT) if m.group(1).startswith("/") else m.group(1)] += 1
    for m in re.finditer(r"ERROR: AddressSanitizer: ([\w-]+)(.*?)\n\n", text, re.S):
        frames = re.findall(r"#\d+ 0x[0-9a-f]+ in (.+?) (/\S+?):(\d+)", m.group(2))
        frames = [f for f in frames if "/src/" in f[1] or "/port/platform" in f[1]][:3]
        out[m.group(1) + " " + " < ".join(f"{f[0]} {os.path.basename(f[1])}:{f[2]}" for f in frames)] += 1
    for m in re.finditer(r"==heap_redzones== (.*?): heap", text):
        out["heap: " + m.group(1)] += 1
    return out


LEFT = collections.Counter()   # (flow, selection screen) left on request: how often
STOP = threading.Event()


def one(args, seed, again=None):
    if STOP.is_set():
        return True, {}
    run = Run(args, seed, again)
    began = time.time()
    try:
        result = run.play()
    finally:
        run.end()
    text = open(run.log, errors="replace").read()
    scenes = len(re.findall(r"nav: (?:flow|screen)", text))
    screen = 0
    for a, b, flow, to in re.findall(r"nav: (?:(?:back, )?screen (\d+) -> (\d+)|flow (-?\d+) -> (-?\d+) )", text):
        if b:
            screen = int(b)
        else:
            LEFT[(int(flow), screen if flow == "3" else 0)] += 1
            screen = 2 if to == "3" else 0
    print(f"seed {seed}: {result}; {scenes} changes of screen, {time.time() - began:.0f} s", flush=True)
    return result.startswith("PASS"), reports(run.log)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "fuzz"))
    ap.add_argument("--control", type=int, default=35000, help="control ports from here on")
    ap.add_argument("--seed", type=int, default=1, help="the first run's; even seeds play with the card unit")
    ap.add_argument("--runs", type=int, default=8)
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--frames", type=int, default=40000, help="length of a run")
    ap.add_argument("--sweep", type=int, metavar="DEPTH",
                    help="no random input: the way from the title through the game, left for the title later and later, up to this frame")
    ap.add_argument("--stall", type=float, default=60, help="seconds without a frame that count as stopped")
    ap.add_argument("--again", metavar="DIR", help="play a run's folder again")
    args = ap.parse_args()
    if args.again:
        good, found = one(args, int(open(os.path.join(args.again, "run.txt")).read().split()[1]), args.again)
        results = [(good, found)]
    else:
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            results = list(pool.map(lambda s: one(args, s), range(args.seed, args.seed + args.runs)))
    known = [k.split("#")[0].strip() for k in open(KNOWN)] if os.path.exists(KNOWN) else []
    known = [k for k in known if k]
    total = collections.Counter()
    for _, found in results:
        total.update(found)
    for what, n in total.most_common():
        if not any(k in what for k in known):
            print(f"new report, {n} times: {what}")
    print("left by the menu's ways out: " + ", ".join(f"flow {a}" + (f" screen {b}" if b else "") + f" {n}x" for (a, b), n in sorted(LEFT.items())))
    print(f"{sum(g for g, _ in results)} of {len(results)} runs passed")
    return 0 if all(g for g, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())
