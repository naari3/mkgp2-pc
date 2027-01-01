#!/usr/bin/env python3
"""Keys and controllers against the cabinet's wheel and pedals
(docs/port/controller.md, "Measured against the cabinet").

    python3 port/tools/input_check.py --iso ISO [--exe build/pc-gfx/cmake/mkgp2-gfx]

Runs the game with SDL's made-up controllers and reads, for positions over the
whole travel, the raw value on the JVS board's analog channel and what the
game's own clInputJAMMA makes of it; then the keys, frame by frame. Fails
where an end is not reached, left and right differ, the rest is not 0, or a
step of the control is lost. Linux (Xvfb); about 1 min.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control, ControlError  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


class Game:
    def __init__(self, args, name, **env):
        work = os.path.join(args.work, name)
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        e = dict(os.environ, DISPLAY=f":{args.display}", MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(args.control),
                 MKGP2PC_CARD="0", MKGP2PC_LINK="0", MKGP2PC_BACKUP="0", MKGP2PC_ALLOW_CPU="1", MKGP2PC_SCALE="0.5",
                 MKGP2PC_NOLIMIT="1", SDL_AUDIO_DRIVER="dummy", **env)
        self.p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=e, stdout=open(os.path.join(work, "log.txt"), "w"),
                                  stderr=subprocess.STDOUT)
        for _ in range(120):
            try:
                self.c = Control(port=args.control, timeout=300.0)
                break
            except (OSError, ControlError):
                if self.p.poll() is not None:
                    raise SystemExit("ended at the start: " + work)
                time.sleep(0.5)
        self.do("wait 700")
        manager = self.words("u32 g_inputManager 1")[0]
        self.player = self.words(f"u32 0x{manager:x} 1")[0]  # InputManager::inputs[0]

    def words(self, line):
        return [int(w, 16) for w in re.sub(r"[0-9a-f]{8}: ", "", self.do(line)).split()]

    def do(self, line):
        ok, lines, why = self.c.send(line)
        if not ok:
            raise RuntimeError(f"{line}: {why}")
        return " ".join(lines)

    def retrace(self):
        return int(re.search(r"retrace (\d+)", self.do("status")).group(1))

    def read(self):
        """the three raw channels (after JvsButtons) and the game's three floats"""
        raw = self.words("u16 g_jvsOperatorInput+8 3")
        return raw, [struct.unpack("f", struct.pack("I", w))[0] for w in self.words(f"u32 0x{self.player + 0x1c:x} 3")]

    def end(self):
        self.c.send("quit")
        try:
            self.p.wait(20)
        except subprocess.TimeoutExpired:
            self.p.kill()


def near(a, b, by=2 / 0x5000):
    return abs(a - b) <= by


def travel(game, axis, which, expect, name, bad):
    """One control over its travel; `which`: 0 wheel, 1 accelerator, 2 brake."""
    got = []
    for v in sorted({max(-32768, min(32767, k * 2048)) for k in range(-16, 17)} | {-32440, 32440, -3300, 3300, 1, -1}):
        game.do(f"vax{axis}={v}")
        game.do("wait 4")
        raw, value = game.read()
        got.append((v, raw[which], value[which]))
        if not near(value[which], expect(v)):
            bad.append(f"{name}: axis {v} gives {value[which]:.5f}, not {expect(v):.5f}")
    game.do(f"vax{axis}=0")
    print(f"{name}: " + ", ".join(f"{v}:{r:04x}={x:.3f}" for v, r, x in got[::4] + got[-1:]))
    return got


def pedal(part):  # the cabinet's free play: the first 0x800 of 0x4800
    return max(0.0, (part * 0x4800 - 0x800) / 0x4000)


def keys(game, name, hold, back, bad):
    """A key held, let go, and the other way at once; the wheel after each frame."""
    def frames(n):
        out = []
        for _ in range(n):
            at = game.retrace()
            game.do("step")
            while game.retrace() == at:
                time.sleep(0.002)
            out.append(game.read()[1][0])
        return out

    def first(values, test):
        return next((i + 1 for i, v in enumerate(values) if test(v)), None)
    game.do("pause")
    time.sleep(0.2)
    game.do(f"hold {hold}")
    down = frames(14)
    game.do(f"release {hold}")
    up = frames(14)
    game.do(f"hold {hold}")
    frames(14)
    game.do(f"release {hold}")
    game.do(f"hold {back}")
    over = frames(20)
    game.do(f"release {back}")
    frames(14)
    game.do("resume")
    sign = 1 if down[-1] > 0 else -1
    print(f"{name}: held " + " ".join(f"{v:.2f}" for v in down) + "; let go " + " ".join(f"{v:.2f}" for v in up)
          + "; to the other side " + " ".join(f"{v:.2f}" for v in over))
    times = (first(down, lambda v: abs(v) > 1e-3), first(down, lambda v: v * sign >= 1), first(up, lambda v: v * sign < 1),
             first(up, lambda v: abs(v) < 1e-3), first(over, lambda v: v * sign < 1), first(over, lambda v: v * sign <= -1))
    print(f"{name}: frames until it moves {times[0]}, full lock {times[1]}; let go: leaves full lock {times[2]}, "
          f"centre {times[3]}; other key: leaves full lock {times[4]}, other lock {times[5]}")
    if None in times:
        bad.append(f"{name}: an end or the centre was not reached")
    elif times[2] > times[0] + 1:
        bad.append(f"{name}: the wheel stays at full lock for {times[2]} frames after the key is let go")
    return [abs(v) for v in down + up + over], times


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), required="MKGP2_ISO" not in os.environ)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build/pc-gfx/cmake/mkgp2-gfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build/input_check"))
    ap.add_argument("--control", type=int, default=29880)
    ap.add_argument("--display", type=int, default=171)
    args = ap.parse_args()
    args.work = os.path.abspath(args.work)
    bad = []
    xvfb = subprocess.Popen(["Xvfb", f":{args.display}", "-screen", "0", "1280x1024x24"], stderr=subprocess.DEVNULL)
    time.sleep(1)
    try:
        g = Game(args, "keys")
        start = g.read()
        print("nothing touched:", start)
        left, lt = keys(g, "left key", "left", "right", bad)
        right, rt = keys(g, "right key", "right", "left", bad)
        if lt != rt or any(not near(a, b) for a, b in zip(left, right)):
            bad.append("left and right key differ")
        for which, name in ((1, "accel"), (2, "brake")):
            g.do(f"hold {name}")
            g.do("wait 3")
            down = g.read()[1][which]
            g.do(f"release {name}")
            g.do("wait 3")
            raw, value = g.read()
            print(f"{name} key: {down:.3f}, let go {value[which]:.3f}; wheel {raw[0]:04x} = {value[0]:.6f}")
            if down != 1 or value[which] != 0 or value[0] != 0:
                bad.append(f"{name} key: {down} down, {value[which]} up, wheel {value[0]}")
        g.end()

        g = Game(args, "gamepad", MKGP2PC_PAD_TEST="gamepad")
        g.do("vbt5=1")
        g.do("vbt5=0")

        def stick(v):
            a = abs(v) / (32768 if v < 0 else 32767)
            a = max(0.0, (a - 0.1) / 0.9)
            return -a if v < 0 else a
        got = travel(g, 0, 0, stick, "stick", bad)
        half = {v: x for v, _, x in got}
        for v in half:
            if v > 0 and -v in half and not near(half[v], -half[-v]):
                bad.append(f"stick: {v} left {half[-v]:.5f} and right {half[v]:.5f} differ")
        for axis, which, name in ((5, 1, "right trigger"), (4, 2, "left trigger")):
            travel(g, axis, which, lambda v: pedal((v + 32768) / 65535), name, bad)
            g.do(f"vax{axis}=-32768")
        g.end()

        g = Game(args, "wheel", MKGP2PC_PAD_TEST="wheel", MKGP2PC_PAD="steer=a0;accel=a2~;brake=a3")
        g.do("vax0=32767")
        g.do("wait 4")
        raw, value = g.read()
        print(f"wheel turned, pedals never reported: {value}")
        if value[1] != 0 or value[2] != 0:
            bad.append(f"a pedal that has not reported yet counts as pressed: {value[1]:.3f}, {value[2]:.3f}")
        travel(g, 0, 0, lambda v: v / (32768 if v < 0 else 32767), "wheel", bad)
        travel(g, 2, 1, lambda v: pedal((32767 - v) / 65535), "pedal, reversed", bad)
        travel(g, 3, 2, lambda v: pedal((v + 32768) / 65535), "pedal", bad)
        g.end()

        g = Game(args, "worn", MKGP2PC_PAD_TEST="wheel", MKGP2PC_PAD="steer=a0;accel=a2;range=50;pedalrange=80;curve=2;pedalcurve=2")
        travel(g, 0, 0, lambda v: (1 if v > 0 else -1) * min(1, abs(v) / (32768 if v < 0 else 32767) * 2) ** 2, "wheel, range 50, curve 2", bad)
        travel(g, 2, 1, lambda v: pedal(min(1, (v + 32768) / 65535 / 0.8) ** 2), "pedal, range 80, curve 2", bad)
        g.end()
    finally:
        xvfb.terminate()
    for line in bad:
        print("FAIL", line)
    print("FAIL" if bad else "PASS")
    return bool(bad)


sys.stdout.reconfigure(line_buffering=True)
sys.exit(main())
