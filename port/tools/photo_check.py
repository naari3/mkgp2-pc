#!/usr/bin/env python3
"""The players' photos in a linked game (docs/port/camera.md): two copies
with different stand-in pictures play into a race, and the photos both hold
in memory are compared.

    python3 port/tools/photo_check.py --iso THE.iso [--exe build/pc-gfx/cmake/mkgp2-gfx] [--work build/photo_check]

Needs the rendering executable (the control port's `read` is not in the
plain one without graphics) and Xvfb; Pillow writes the photos as pictures
into --work.
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SIZE = 0x8000


def bmp(path):
    """A 320x240 picture no test picture looks like: diagonals of four colours."""
    colours = [(255, 40, 40), (40, 200, 60), (60, 90, 255), (250, 230, 60)]
    rows = b"".join(bytes(v for x in range(320) for v in colours[((x + y) // 20) % 4][::-1]) for y in range(240))
    with open(path, "wb") as f:
        f.write(b"BM" + struct.pack("<IHHI", 54 + len(rows), 0, 0, 54) +
                struct.pack("<IiiHHIIiiII", 40, 320, 240, 1, 24, 0, len(rows), 0, 0, 0, 0) + rows)


def save(data, path):
    from PIL import Image
    im = Image.new("RGB", (128, 128))
    for i in range(SIZE // 2):
        v = data[i * 2] << 8 | data[i * 2 + 1]
        block, at = divmod(i, 16)
        x, y = block % 32 * 4 + at % 4, block // 32 * 4 + at // 4
        im.putpixel((x, y), ((v >> 11) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31))
    im.save(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "photo_check"))
    ap.add_argument("--link-port", type=int, default=29560)
    ap.add_argument("--control", type=int, default=29740)
    ap.add_argument("--display", type=int, default=140)
    ap.add_argument("--watch", type=int, default=0, help="also drive on and take this many pictures of the race on each copy")
    ap.add_argument("--limit", type=float, default=200)
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    picture = os.path.abspath(os.path.join(args.work, "stripes.bmp"))
    bmp(picture)
    procs = [subprocess.Popen(["Xvfb", f":{args.display}", "-screen", "0", "1280x1024x24"], stderr=subprocess.DEVNULL)]
    try:
        cs = []
        for k, camera in enumerate(("test", "file:" + picture)):
            d = os.path.join(args.work, f"cab{k + 1}")
            os.makedirs(d, exist_ok=True)
            env = dict(os.environ, DISPLAY=f":{args.display}", MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_LINK_MODE="network",
                       MKGP2PC_CONTROL=str(args.control + k), MKGP2PC_LINK_PORT=str(args.link_port), MKGP2PC_CAMERA=camera,
                       MKGP2PC_TRACE_CAMERA="1", MKGP2PC_BACKUP="0", MKGP2PC_ALLOW_CPU="1", SDL_AUDIODRIVER="dummy",
                       SDL_AUDIO_DRIVER="dummy")
            procs.append(subprocess.Popen([os.path.abspath(args.exe)], cwd=d, env=env, stdout=open(os.path.join(d, "log.txt"), "w"),
                                          stderr=subprocess.STDOUT))
        for k in range(2):
            while True:
                try:
                    cs.append(Control(port=args.control + k, timeout=300.0))
                    break
                except Exception:
                    if procs[k + 1].poll() is not None:
                        raise SystemExit(f"copy {k + 1} ended")
                    time.sleep(0.5)

        def flow(c):
            return dict(re.findall(r"(\w+) (-?[\d.]+)", " ".join(c.send("status")[1])))

        for c in cs:
            c.send("wait 600")
        for c in cs:
            c.send("coin")
        cs[0].send("wait 300")
        start, seen = time.time(), set()
        while any(flow(c).get("flow") != "4" for c in cs):
            if time.time() - start > args.limit:
                raise SystemExit("the race did not start on both copies: %s" % [flow(c) for c in cs])
            scene = flow(cs[0]).get("scene")
            if scene not in seen:
                seen.add(scene)
                if scene == "19":  # the photo: the camera's first picture takes a moment
                    cs[0].send("wait 240")
                cs[0].send("shot %s" % os.path.abspath(os.path.join(args.work, f"scene{scene}.png")))
            for c in cs:
                c.send("press item 4")
            cs[0].send("wait 60")
        cs[0].send("wait 400")
        photos = []
        for k, c in enumerate(cs):
            c.send("shot %s" % os.path.abspath(os.path.join(args.work, f"race{k + 1}.png")))
            for i in range(2):
                data = b""
                while len(data) < SIZE:
                    ok, lines, why = c.send(f"read g_displayContextBanks+{hex(i * SIZE + len(data))} 4096")
                    if not ok:
                        raise SystemExit(why)
                    data += bytes.fromhex("".join(l.split(":", 1)[-1] for l in lines).replace(" ", ""))
                photos.append(data[:SIZE])
                save(photos[-1], os.path.join(args.work, f"copy{k + 1}_photo{i + 1}.png"))
        if args.watch:  # the race itself, to look at: a hit or a rival's icon shows the photo
            for c in cs:
                c.send("autodrive on")
            for n in range(args.watch):
                for k, c in enumerate(cs):
                    c.send("wait 90")
                    c.send("shot %s" % os.path.abspath(os.path.join(args.work, f"watch{n:02}_{k + 1}.png")))
        bad = 0
        for i in range(2):
            a, b = photos[i], photos[2 + i]
            flat = len(set(a)) < 3 or len(set(b)) < 3
            print(f"photo of cabinet {i + 1}: {'the same on both copies' if a == b else 'DIFFERENT'}{', EMPTY' if flat else ''}")
            bad += a != b or flat
        return 1 if bad else 0
    finally:
        for p in procs[::-1]:
            p.kill()
            p.wait()


if __name__ == "__main__":
    sys.exit(main())
