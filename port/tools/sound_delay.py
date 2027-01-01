#!/usr/bin/env python3
"""How late the sound is and whether it breaks off while a play goes on
(docs/port/sound_delay.md).

    python3 port/tools/sound_delay.py --iso ISO [--exe build/pc-gfx/cmake/mkgp2-gfx]
    python3 port/tools/sound_delay.py --iso ISO --exe port/tools/wine_gfx.sh --pulse

Plays in real time: attract loop, coin and menus, a race's loading, the
race, full speed for a while and back, the P pause, the port's menu, and
prints after each part what audio_musyx.c counted (`sound` on the control
port). With --pulse the program plays on a PulseAudio server of its own (a
sink without a device; libpulse0:i386) and what comes out is recorded and
searched for holes in the middle of sound: the Windows program under Wine
too, whose WASAPI ends there. Without it SDL's dummy device. Linux only
(Xvfb, xdotool); MKGP2PC_SCALE=0.5 keeps the picture small so that drawing by
the processor keeps up. --load N runs N busy loops beside it.
"""
import argparse
import array
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control, ControlError  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RATE = 48000


def holes(raw, RATE=RATE, least=0.002):
    """[(second, length in ms)] of silence between two loud places, both
    channels exactly zero (a mixed sound passes zero for a sample or two)."""
    data = array.array("h")
    data.frombytes(raw[:len(raw) // 4 * 4])
    both = [a | b for a, b in zip(data[::2], data[1::2])]
    out, i, n, loud = [], 0, len(both), int(RATE * 0.02)
    while True:
        try:
            i = both.index(0, i)
        except ValueError:
            break
        j = i
        while j < n and both[j] == 0:
            j += 1
        if j - i >= RATE * least and i > loud and j + loud < n:
            before = max(abs(v) for v in data[2 * (i - 48):2 * i])
            after = max(abs(v) for v in data[2 * j:2 * (j + 48)])
            if before > 60 or after > 60:  # broken off or on at once, not faded
                out.append((i / RATE, (j - i) * 1000.0 / RATE))
        i = j + 1
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), required="MKGP2_ISO" not in os.environ)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build/pc-gfx/cmake/mkgp2-gfx"))
    ap.add_argument("--pulse", action="store_true")
    ap.add_argument("--dump", action="store_true", help="a frame's sound a frame into a file instead of a device (the game's own pauses)")
    ap.add_argument("--disc-slow", type=int, default=0, metavar="MS", help="each read from the disc image takes so much longer")
    ap.add_argument("--load", type=int, default=0)
    ap.add_argument("--race", type=float, default=20.0, help="seconds of each part in the race")
    ap.add_argument("--work", default=os.path.join(ROOT, "build/sound_delay"))
    ap.add_argument("--control", type=int, default=29860)
    ap.add_argument("--display", type=int, default=160)
    args = ap.parse_args()
    work = os.path.abspath(args.work)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    display = f":{args.display}"
    env = dict(os.environ, DISPLAY=display, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(args.control),
               MKGP2PC_CARD="0", MKGP2PC_LINK="0", MKGP2PC_BACKUP="0", MKGP2PC_ALLOW_CPU="1", SDL_AUDIO_DRIVER="dummy")
    env.setdefault("MKGP2PC_SCALE", "0.5")
    if args.disc_slow:
        env["MKGP2PC_DISC_SLOW"] = str(args.disc_slow)
    own = [subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x1024x24"], stderr=subprocess.DEVNULL)]
    record = None
    if args.pulse:
        sock = os.path.join(work, "p.sock")
        env.update(PULSE_SERVER="unix:" + sock, SDL_AUDIO_DRIVER="wasapi" if "wine" in args.exe else "pulseaudio")
        own.append(subprocess.Popen(
            ["pulseaudio", "-n", "--daemonize=no", "--exit-idle-time=-1", "--disallow-exit", "--use-pid-file=no",
             "-L", f"module-native-protocol-unix socket={sock} auth-anonymous=1",
             "-L", f"module-null-sink sink_name=out rate={RATE}"],
            env=dict(env, HOME=work, XDG_RUNTIME_DIR=work), stderr=open(os.path.join(work, "pulse.txt"), "w")))
        for _ in range(50):
            if os.path.exists(sock):
                break
            time.sleep(0.1)
        record = os.path.join(work, "out.raw")
        own.append(subprocess.Popen(["parec", "-d", "out.monitor", "--format=s16le", f"--rate={RATE}", "--channels=2",
                                     "--latency-msec=20"], env=env, stdout=open(record, "wb")))
    if args.dump:
        record = os.path.join(work, "out.raw")
        env["MKGP2PC_AUDIO_DUMP"] = record
    rate = 32000 if args.dump else RATE
    own += [subprocess.Popen([sys.executable, "-c", "while True: pass"]) for _ in range(args.load)]
    log = os.path.join(work, "log.txt")
    p = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    parts = []
    try:
        c = None
        for _ in range(240):
            try:
                c = Control(port=args.control, timeout=600.0)
                break
            except (OSError, ControlError):
                if p.poll() is not None:
                    raise SystemExit("ended before the control port answered: " + log)
                time.sleep(0.5)

        def do(line):
            ok, lines, why = c.send(line)
            if not ok:
                raise RuntimeError(f"{line}: {why}")
            return " ".join(lines)

        def state():
            return dict(re.findall(r"(\w+) (-?[\d.]+)", do("status")))

        def key(name):  # full speed has no command of its own
            windows = subprocess.run(["xdotool", "search", "--name", "."], env=env, capture_output=True, text=True).stdout.split()
            for w in windows:
                subprocess.run(["xdotool", "windowfocus", w], env=env, stderr=subprocess.DEVNULL)
            subprocess.run(["xdotool", "key", "--delay", "60", name], env=env, check=True)

        def part(name, seconds=0.0):
            time.sleep(seconds)
            if not args.dump:
                do(f"sound {name.replace(' ', '_')}")
            at = os.path.getsize(record) / (4 * rate) if record else 0.0
            parts.append((name, at))

        do("wait 700")
        part("start")
        part("attract", args.race)
        do("coin")
        do("coin")
        do("wait 200")
        for _ in range(200):
            if state().get("flow") == "4":
                break
            do("press item 4")
            do("wait 40")
        else:
            raise RuntimeError("the race did not start")
        part("menus and loading")
        do("autodrive on plain")
        part("race", args.race)
        key("F10")
        time.sleep(args.race / 2)
        part("full speed")
        key("F10")
        part("back from full speed", args.race / 2)
        for k in range(3):
            do("pause")
            time.sleep(1.5)
            do("resume")
            time.sleep(1.5)
        part("pauses")
        for k in range(3):
            do("menu")
            time.sleep(1.0)
            do("menu")
            time.sleep(1.5)
        part("menu")
        for k in range(2):  # the game's thread kept from outside, as by a dragged window
            do("stand=4000")
            do("wait 120")
        part("stands still twice 4 s")
        c.send("quit")
        p.wait(20)
    finally:
        for q in [p] + own[::-1]:
            if q.poll() is None:
                q.terminate()
                try:
                    q.wait(5)
                except subprocess.TimeoutExpired:
                    q.kill()
    for line in open(log, errors="replace"):
        if line.startswith("audio:"):
            print(line.rstrip())
    if record:
        found, last = holes(open(record, "rb").read(), rate), 0.0
        for name, end in parts:
            here = [(at, n) for at, n in found if last <= at < end]
            print(f"recorded, {name} ({last:.1f} to {end:.1f} s): {len(here)} holes",
                  ", ".join(f"{at:.2f} s: {n:.1f} ms" for at, n in here[:8]))
            last = end


main()
