#!/usr/bin/env python3
"""Pictures of chosen frames of the rendering build, the same frame every run.

    python3 port/tools/frame_shots.py --exe build/pc-gfx/cmake/mkgp2-gfx --iso THE.iso \\
        --frames 600,1500,2400 --out shots/before
    python3 port/tools/frame_shots.py --compare shots/before shots/after

Runs the game under its own Xvfb (with -fbdir, so that the screen can be read
from a file) without the frame limit, every frame drawn. The script pauses the
game at each of the given retraces (`MKGP2PC_SCRIPT`, "N pause"); once the
control port says it stands there, the screen is read and the game resumed.
The game's own state does not depend on time at full speed (its memory is the
same from run to run, census.md 89), and every frame is drawn, so the
picture of a retrace is the same in every run: the frame after retrace N,
presented before the pause. --compare says, for each frame, how many pixels
differ and writes a picture of the differences next to the second folder's.

Linux only (Xvfb). The software renderer (llvmpipe) gives the same pixels for
the same commands. The pictures are the whole virtual screen, with the
window on it.
"""
import argparse
import os
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402


def read_xwd(path):
    """(width, height, rows of RGB bytes) of an Xvfb screen file (ZPixmap, 32 bits per pixel)."""
    data = open(path, "rb").read()
    head = struct.unpack(">25I", data[:100])
    header_size, width, height, bpp, bpl, ncolors = head[0], head[4], head[5], head[11], head[12], head[19]
    if bpp != 32:
        raise SystemExit(f"{path}: {bpp} bits per pixel, expected 32")
    pixels = data[header_size + ncolors * 12:]
    rows = []
    for y in range(height):
        line = pixels[y * bpl:y * bpl + width * 4]
        rgb = bytearray(width * 3)
        rgb[0::3] = line[2::4]
        rgb[1::3] = line[1::4]
        rgb[2::3] = line[0::4]
        rows.append(bytes(rgb))
    return width, height, rows


def save_png(path, width, height, rows):
    from PIL import Image
    Image.frombytes("RGB", (width, height), b"".join(rows)).save(path)


def shoot(args):
    os.makedirs(args.out, exist_ok=True)
    work = os.path.abspath(os.path.join(args.out, "run"))
    fb = os.path.join(work, "fb")
    os.makedirs(fb, exist_ok=True)
    frames = sorted(int(f) for f in args.frames.split(","))
    xvfb = subprocess.Popen(["Xvfb", f":{args.display}", "-screen", "0", "1280x1024x24", "-fbdir", fb],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.0)
    env = dict(os.environ, DISPLAY=f":{args.display}", XDG_DATA_HOME=os.path.join(work, "user"),
               MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_NOLIMIT="1", MKGP2PC_CARD="0",
               SDL_AUDIODRIVER="dummy", MKGP2PC_CONTROL=str(args.control),
               MKGP2PC_SCRIPT="; ".join(f"{f} pause" for f in frames))
    log = open(os.path.join(work, "log.txt"), "w")
    game = subprocess.Popen([os.path.abspath(args.exe)], cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT)
    try:
        c = None
        for _ in range(200):
            try:
                c = Control(args.control)
                break
            except Exception:
                time.sleep(0.5)
        if c is None:
            raise SystemExit("the control port did not answer")
        for f in frames:
            deadline = time.time() + args.limit
            while True:
                answer = c.send("status")[1]
                lines = " ".join(answer)
                fields = dict(l.lstrip("= ").split()[:2] for l in answer if len(l.lstrip("= ").split()) >= 2)
                if fields.get("paused") == "1" and int(fields.get("retrace", 0)) >= f:
                    break
                if time.time() > deadline or game.poll() is not None:
                    raise SystemExit(f"retrace {f} not reached (status: {lines})")
                time.sleep(0.2)
            time.sleep(args.settle)
            w, h, rows = read_xwd(os.path.join(fb, "Xvfb_screen0"))
            save_png(os.path.join(args.out, f"f{f}.png"), w, h, rows)
            print(f"f{f}: {w}x{h} (retrace {fields.get('retrace')})", flush=True)
            c.send("resume")
        c.send("quit")
    finally:
        for _ in range(20):
            if game.poll() is not None:
                break
            time.sleep(0.25)
        if game.poll() is None:
            game.kill()
            game.wait()
        xvfb.kill()
        xvfb.wait()


def compare(a, b):
    from PIL import Image, ImageChops
    bad = 0
    for name in sorted(n for n in os.listdir(a) if n.endswith(".png") and not n.endswith("_diff.png")):
        pb = os.path.join(b, name)
        if not os.path.exists(pb):
            print(f"{name}: missing in {b}")
            bad += 1
            continue
        ia, ib = Image.open(os.path.join(a, name)).convert("RGB"), Image.open(pb).convert("RGB")
        if ia.size != ib.size:
            print(f"{name}: sizes {ia.size} and {ib.size}")
            bad += 1
            continue
        diff = ImageChops.difference(ia, ib).convert("L").point(lambda v: 255 if v else 0)
        n = diff.histogram()[255]
        print(f"{name}: {n} of {ia.size[0] * ia.size[1]} pixels differ")
        if n:
            bad += 1
            diff.save(os.path.join(b, name[:-4] + "_diff.png"))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--frames", default="600,1500,2400,3000,3600")
    ap.add_argument("--out")
    ap.add_argument("--display", type=int, default=97)
    ap.add_argument("--control", type=int, default=29890)
    ap.add_argument("--settle", type=float, default=1.5, help="seconds paused before the screen is read")
    ap.add_argument("--limit", type=float, default=900, help="seconds to reach each frame")
    ap.add_argument("--compare", nargs=2, metavar=("A", "B"))
    args = ap.parse_args()
    if args.compare:
        sys.exit(compare(*args.compare))
    if not (args.exe and args.iso and args.out):
        ap.error("--exe, --iso and --out are needed (or --compare A B)")
    shoot(args)


if __name__ == "__main__":
    main()
