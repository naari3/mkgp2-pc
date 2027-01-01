#!/usr/bin/env python3
"""Has a change moved the karts? A Grand Prix race by script, compared with
the reference in port/tests/motion/ (docs/port/crash_trail.md, "The motion
check").

    python3 port/tools/motion_check.py --iso <image>                 # Linux build with graphics
    python3 port/tools/motion_check.py --iso <image> --wine          # Windows build under Wine
    python3 port/tools/motion_check.py --iso <image> --update        # a new reference (Linux build)

The game runs with the time base and the sound following the frame counter
(MKGP2PC_FRAME_CLOCK=1, MKGP2PC_AUDIO_DUMP to nowhere: no trail is needed
then), as fast as it can, from a fresh cabinet (no backup memory, no card,
no link) through port/tests/motion/gp.txt: two coins, the menus, the
accelerator held from the countdown, the wheel turned every 45 retraces.
MKGP2PC_FRAME_TRACE writes a line a retrace (flow, screen, the random number
state, the race's TIME, every kart's position, floats as their bits); the
reference keeps a hash of every 60 of those lines, nothing of the game's own
data. A Linux build and the Windows build under Wine gave the same lines on
all retraces (2027-01-01).

A change that should not alter what the game does (names, types, the port's
own code, an upstream sync) must give the reference. One that does on
purpose (a fix of the game's behaviour, a compiler change that moves the
random numbers) gives a new reference with --update, run on Linux and then
checked under Wine (windows_check.py --only motion), and says so in its pull
request.

--play card is a short play with the card instead (port/tests/motion/card.txt,
some 20 640 retraces): two coins, a new card bought, the menus, a Grand Prix
race on the control port's autodrive to the goal, the results, the card
written and taken out, back at the title. Besides the trace, the card the
game wrote has to be the reference's (a hash of it in card.ref). About
three times as long as the Grand Prix, so windows_check.py runs it only
when asked (`--only card`) and in the daily sync.

Exit status 0 when the trace matches. The trace stays in --work.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
TESTS = os.path.join(ROOT, "port", "tests", "motion")
# name: (script, reference, retraces compared, with a card)
PLAYS = {
    "gp": ("gp.txt", "gp.ref", 6000, False),     # the race from the countdown (about 2870) for some 50 s
    "card": ("card.txt", "card.ref", 20640, True),  # to the title after the card is written (20 602)
}
LINUX_GFX = os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx")
WIN_GFX = os.path.join(ROOT, "build", "pc-gfx-win", "dist", "mkgp2-gfx.exe")
WINE_GFX = os.path.join(HERE, "wine_gfx.sh")
BLOCK = 60


def state(line):
    """What a change must not move: without L, T and S (the lock count and the
    trail's sizes, which differ between builds)."""
    return " ".join(w for w in line.split() if w[0] not in "LTS")


def blocks(lines):
    out = []
    for at in range(0, len(lines) - len(lines) % BLOCK, BLOCK):
        h = hashlib.sha1("\n".join(state(x) for x in lines[at:at + BLOCK]).encode()).hexdigest()[:16]
        out.append((int(lines[at].split()[0]), h))
    return out


def run(exe, wine, iso, work, display, timeout, play="gp"):
    name, _, end, card = PLAYS[play]
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    script = os.path.join(work, "script.txt")
    with open(os.path.join(TESTS, name)) as f, open(script, "w") as g:
        g.write(f.read())
        g.write(f"{end} quit\n")
    env = dict(os.environ, DISPLAY=f":{display}", XDG_DATA_HOME=os.path.join(work, "user"),
               MKGP2PC_NOLIMIT="1", MKGP2PC_CARD="1" if card else "0", MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy",
               MKGP2PC_SPIKE_MS="0", MKGP2PC_STALL_MS="0", MKGP2PC_FRAME_CLOCK="1",
               MKGP2PC_SCRIPT_FILE="script.txt", MKGP2PC_FRAME_TRACE="trace.txt", MKGP2PC_ALLOW_CPU="1",
               MKGP2PC_BACKEND="vulkan", LP_NUM_THREADS="2")
    if card:  # none at the start: the play buys one
        env["MKGP2PC_CARD_FILE"] = "card.bin"
    for k in ("MKGP2PC_SCRIPT", "MKGP2PC_BACKUP_FILE", "MKGP2PC_TRAIL_FILE", "MKGP2PC_CARD_FILE" if not card else "", "MKGP2PC_ASPECT", "MKGP2PC_HIRES",
              "MKGP2PC_CONTROL", "MKGP2PC_MSAA"):
        env.pop(k, None)
    if wine:
        env.update(MKGP2_ISO="Z:" + os.path.abspath(iso).replace("/", "\\"), MKGP2PC_AUDIO_DUMP="NUL",
                   MKGP2PC_WINE_EXE=exe, MKGP2PC_WINE_PREFIX=os.path.join(work, "wine"))
        cmd = ["bash", WINE_GFX]
    else:
        env.update(MKGP2_ISO=os.path.abspath(iso), MKGP2PC_AUDIO_DUMP=os.devnull)
        cmd = [exe]
    xvfb = subprocess.Popen(["Xvfb", f":{display}", "-screen", "0", "1280x1024x24"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.0)
    try:
        with open(os.path.join(work, "log.txt"), "w") as log:
            game = subprocess.Popen(cmd, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            try:
                game.wait(timeout)
            except subprocess.TimeoutExpired:
                os.killpg(game.pid, 9)
                game.wait()
    finally:
        xvfb.terminate()
        if wine:
            subprocess.run(["wineserver", "-k"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    path = os.path.join(work, "trace.txt")
    return open(path).read().splitlines() if os.path.exists(path) else []


def card_hash(work):
    path = os.path.join(work, "card.bin")
    return hashlib.sha1(open(path, "rb").read()).hexdigest()[:16] if os.path.exists(path) else "none"


def read_reference(play="gp"):
    out, card = [], None
    for line in open(os.path.join(TESTS, PLAYS[play][1])):
        if line.startswith("card "):
            card = line.split()[1]
        elif line.strip() and not line.startswith("#"):
            r, h = line.split()
            out.append((int(r), h))
    return out, card


def write_reference(lines, work, play="gp"):
    name, ref, end, card = PLAYS[play]
    with open(os.path.join(TESTS, ref), "w") as f:
        f.write(f"# motion_check.py: sha1 (16 digits) of every {BLOCK} lines of MKGP2PC_FRAME_TRACE without L/T/S\n"
                f"# (first retrace of the block, hash), retraces 1 to {end} of port/tests/motion/{name}\n")
        if card:
            f.write(f"card {card_hash(work)}\n")
        for r, h in blocks(lines[:end]):
            f.write(f"{r} {h}\n")


def check(lines, where, play="gp"):
    """(passed, text)"""
    END = PLAYS[play][2]
    if len(lines) < END:
        return False, f"the trace stops at retrace {len(lines)} of {END} ({where}/log.txt)"
    (want, card), got = read_reference(play), blocks(lines[:END])
    for (r, a), (_, b) in zip(got, want):
        if a != b:
            first = "\n      ".join(lines[r - 1:r + 2])
            return False, (f"retraces {r} to {r + BLOCK - 1} differ from the reference ({where}/trace.txt); "
                           f"there:\n      {first}\n    find the first differing retrace with a trace of the build "
                           f"before (this tool with --exe and --work elsewhere, then `cmp` the two trace.txt)")
    if len(got) != len(want):
        return False, f"{len(got)} blocks, the reference has {len(want)}"
    if card is not None and card_hash(where) != card:
        return False, f"the trace is the reference's, the card the game wrote is not ({where}/card.bin)"
    tail = lines[END - 1].split()
    return True, f"{END} retraces as the reference (race TIME bits {tail[4]})" + (", the same card" if card else "")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--wine", action="store_true", help="the Windows build under Wine")
    ap.add_argument("--exe", help="the executable (default: the build's, Linux or Windows)")
    ap.add_argument("--work", default=None, help="folder for the run (default: build/motion_check/<linux|wine>)")
    ap.add_argument("--display", type=int, default=150, help="Xvfb display")
    ap.add_argument("--timeout", type=int, default=900, help="seconds for the run")
    ap.add_argument("--update", action="store_true", help="write the reference from this run")
    ap.add_argument("--play", choices=sorted(PLAYS), default="gp", help="gp (default) or card")
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    exe = os.path.abspath(args.exe or (WIN_GFX if args.wine else LINUX_GFX))
    if not os.path.exists(exe):
        print(f"motion: no {exe}", file=sys.stderr)
        return 1
    work = os.path.abspath(args.work or os.path.join(ROOT, "build", "motion_check",
                                                     ("wine" if args.wine else "linux") + ("" if args.play == "gp" else "-" + args.play)))
    timeout = args.timeout * (4 if args.play == "card" and args.timeout == 900 else 1)
    lines = run(exe, args.wine, args.iso, work, args.display, timeout, args.play)
    END = PLAYS[args.play][2]
    if args.update:
        if len(lines) < END:
            print(f"motion: the trace stops at retrace {len(lines)} of {END} ({work}/log.txt)", file=sys.stderr)
            return 1
        write_reference(lines, work, args.play)
        print(f"motion: a new reference from {END} retraces (port/tests/motion/{PLAYS[args.play][1]})")
        return 0
    passed, text = check(lines, work, args.play)
    print(f"motion: {'PASS' if passed else 'FAIL'}: {text}")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
