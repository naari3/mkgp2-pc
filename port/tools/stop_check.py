#!/usr/bin/env python3
"""Opens and closes the P pause and the Esc menu where the game is busy
with something that takes time, and checks that it goes on afterwards
(docs/port/census.md section 94).

    python3 port/tools/stop_check.py --iso ISO [--exe build/pc-gfx/cmake/mkgp2-gfx]
    python3 port/tools/stop_check.py --iso ISO --exe port/tools/wine_gfx.sh   (MKGP2PC_WINE_EXE=...mkgp2-gfx.exe)

While the game stands still its clock stands still too (os_min.c,
mkgp2pc_os_time_hold), but the Esc menu draws with the game's text code,
which can load from the disc and wait for the clock there: from PR 240 to
PR 248 the first Esc menu of a run hung for good. One copy with graphics,
in network mode with nobody else (it goes on alone), with a card of the
first game (which the game rewrites as it comes in), stops at:

  attract   the attract loop (pause, menu)
  entry     the linked entry screen, whose join timer is measured in time
  card      the card being written: the card unit lets the write command
            go unanswered a few times (the control port's cardfault), so
            the game is sending it again, timed by the clock, when the menu
            opens; in the end the card has to be this game's (version 2)
  select    the character selection
  loading   the first frames of the race scene, while the course loads
  race      the race on autodrive

At each: the pause or menu opens (the control port says so), stays two
seconds, the control port still answers, it closes, and the game moves 20
frames. A hang shows as a control port that does not answer (the log's
"stall:" lines name the stacks in dumps/). About 3 minutes on Linux, more
under Wine. windows_check.py runs it on the Windows executable ("stops").
"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from mkgp2ctl import Control, ControlError  # noqa: E402

WRITE_LOST = 6   # write commands the card unit lets go unanswered


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def gp1_card(path):
    """A card of the first game (version 1): the header and zeros
    (extra_plays.blank_card)."""
    data = bytearray(69)
    data[0:3] = b"MKA"
    data[4] = 1 << 5
    data[3] = sum(data) & 0xFF
    with open(path, "wb") as f:
        f.write(data)


class Failed(Exception):
    pass


class Copy:
    def __init__(self, args):
        self.work = args.work
        shutil.rmtree(self.work, ignore_errors=True)
        os.makedirs(self.work)
        self.card = os.path.join(self.work, "card.bin")
        gp1_card(self.card)
        self.x = None
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(args.control),
                   MKGP2PC_CARD="1", MKGP2PC_CARD_FILE=self.card, MKGP2PC_LINK_MODE="network",
                   MKGP2PC_LINK_PORT=str(args.link_port), SDL_AUDIO_DRIVER="dummy", MKGP2PC_ALLOW_CPU="1",
                   MKGP2PC_BACKEND=os.environ.get("MKGP2PC_BACKEND", "vulkan"), LP_NUM_THREADS="2",
                   XDG_DATA_HOME=os.path.join(self.work, "xdg"))
        env.pop("MKGP2PC_FRAME_CLOCK", None)
        if "wine" in os.path.basename(args.exe):
            env.setdefault("MKGP2PC_WINE_PREFIX", os.path.join(self.work, "wine"))
            env["MKGP2PC_AUDIO_DUMP"] = "NUL"
        if args.display is not None:
            display = ":%d" % args.display
            self.x = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL, start_new_session=True)
            time.sleep(1)
            env.update(DISPLAY=display)
            env.pop("XAUTHORITY", None)
        self.log = os.path.join(self.work, "log.txt")
        with open(self.log, "w") as f:
            self.p = subprocess.Popen([os.path.abspath(args.exe)], cwd=self.work, env=env, stdout=f,
                                      stderr=subprocess.STDOUT, start_new_session=True)
        self.c = None
        for _ in range(1200):
            try:
                self.c = Control(port=args.control, timeout=args.answer)
                break
            except (OSError, ControlError):
                if self.p.poll() is not None:
                    break
                time.sleep(0.25)
        if self.c is None:
            raise Failed("the control port did not open")

    def send(self, line):
        try:
            return self.c.send(line)
        except (OSError, socket.timeout, ControlError) as e:
            raise Failed(f"no answer to {line!r} ({e})")

    def status(self):
        return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(self.send("status")[1])))

    def stop(self, where, kind):
        """Opens the pause or the menu, keeps it 2 s, closes it, moves on."""
        field = "paused" if kind == "pause" else "menu"
        before = self.status()
        self.send(kind)
        start = time.time()
        while self.status().get(field) != "1":
            if time.time() - start > 30:
                raise Failed(f"{where}: the {kind} did not open")
            time.sleep(0.2)
        time.sleep(2)
        held = self.status()
        self.send("resume" if kind == "pause" else "menu")
        start = time.time()
        while self.status().get(field) != "0":
            if time.time() - start > 30:
                raise Failed(f"{where}: the {kind} did not close")
            time.sleep(0.2)
        self.send("wait 20")
        after = self.status()
        say(f"  {where}: {kind} at retrace {before.get('retrace')} (flow {before.get('flow')}/{before.get('scene')}), "
            f"open {held.get(field)}, the game moved on to {after.get('retrace')}")

    def close(self):
        try:
            if self.c is not None and self.p.poll() is None:
                self.c.send("quit")
                self.p.wait(timeout=15)
        except Exception:
            pass
        if self.p.poll() is None:
            os.killpg(self.p.pid, 9)
            self.p.wait()
        if self.x is not None:
            os.killpg(self.x.pid, 9)
            self.x.wait()


def run(args):
    cp = Copy(args)
    done = []
    try:
        cp.send("wait 900")
        cp.stop("attract", "pause")
        cp.stop("attract", "menu")
        done.append("attract")
        cp.send("cardfault 53 mute %d" % WRITE_LOST)
        cp.send("coin")
        cp.send("coin")
        cp.send("wait 30")
        cp.send("card")
        seen, start, raced = set(), time.time(), False
        while time.time() - start < args.secs:
            if cp.p.poll() is not None:
                raise Failed("the game ended")
            d = cp.status()
            flow, scene = d.get("flow"), d.get("scene")
            if flow == "3" and scene == "7" and "entry" not in seen:
                seen.add("entry")
                cp.stop("entry", "menu")
                cp.stop("entry", "pause")
                done.append("entry")
            left = int(cp.send("cardfault")[1][0].split()[-1])
            if 0 < left < WRITE_LOST and "card" not in seen:
                seen.add("card")
                cp.stop("card", "menu")
                cp.stop("card", "pause")
                done.append("card")
            if flow == "3" and scene == "13" and "select" not in seen:
                seen.add("select")
                cp.stop("select", "menu")
                done.append("select")
            if flow == "4" and "loading" not in seen:
                seen.add("loading")
                cp.stop("loading", "menu")
                cp.stop("loading", "pause")
                done.append("loading")
            if flow == "4" and d.get("race_started") == "1" and not raced:
                raced = True
                cp.send("autodrive on")
                cp.send("wait 200")
                cp.stop("race", "pause")
                cp.stop("race", "menu")
                done.append("race")
                break
            if flow == "4":
                cp.send("wait 10")
            else:
                cp.send("press item 4")
                cp.send("wait 10")
        missing = [w for w in ("attract", "entry", "card", "select", "loading", "race") if w not in done]
        with open(cp.card, "rb") as f:
            written = f.read()
        if "card" in done and (len(written) < 5 or written[4] >> 5 != 2):
            missing.append("card (not written as this game's card after the menu)")
        if missing:
            raise Failed("not reached: " + ", ".join(missing))
        return True, "pause and menu opened and closed at " + ", ".join(done)
    except Failed as e:
        time.sleep(1)
        tail = open(cp.log, errors="replace").read().splitlines()
        stalls = [l for l in tail if l.startswith("stall:")]
        return False, f"{e} (after {', '.join(done) or 'nothing'})\n    " + "\n    ".join((stalls[-3:] or tail[-12:]))
    finally:
        cp.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "stop_check"))
    ap.add_argument("--control", type=int, default=29960)
    ap.add_argument("--link-port", type=int, default=29560)
    ap.add_argument("--display", type=int, default=170, help="an Xvfb display of its own (-1: use DISPLAY)")
    ap.add_argument("--answer", type=float, default=120.0, help="seconds the control port may take to answer")
    ap.add_argument("--secs", type=float, default=900.0, help="for the way from the coin to the race")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    if args.display < 0:
        args.display = None
    args.work = os.path.abspath(args.work)
    passed, text = run(args)
    say(("PASS: " if passed else "FAIL: ") + text)
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
