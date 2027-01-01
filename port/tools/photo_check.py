#!/usr/bin/env python3
"""The players' photos in a linked game (docs/port/camera.md): two to four
copies with different stand-in pictures play into a race, and the photos
each holds in memory are compared.

    python3 port/tools/photo_check.py --iso THE.iso [--copies 2..4] [--exe build/pc-gfx/cmake/mkgp2-gfx] [--work build/photo_check]

Copy 1 takes the camera's test picture, the others diagonal stripes, each
copy its own colours. Every copy must hold the same photo for each
cabinet, and no two cabinets' photos may be the same.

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


STRIPES = [
    [(255, 40, 40), (40, 200, 60), (60, 90, 255), (250, 230, 60)],
    [(255, 255, 255), (20, 20, 20), (255, 120, 0), (0, 200, 200)],
    [(150, 0, 200), (200, 200, 0), (0, 0, 120), (255, 150, 200)],
]


def bmp(path, colours=STRIPES[0]):
    """A 320x240 picture no test picture looks like: diagonals of four colours."""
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
    ap.add_argument("--copies", type=int, default=2, choices=[2, 3, 4])
    ap.add_argument("--hz", default="", help="frame rates of the copies, e.g. 60,60,20 (MKGP2PC_HZ): one slower copy")
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    cameras = ["test"]
    for k in range(1, args.copies):
        picture = os.path.abspath(os.path.join(args.work, "stripes%d.bmp" % k))
        bmp(picture, STRIPES[k - 1])
        cameras.append("file:" + picture)
    procs = [subprocess.Popen(["Xvfb", f":{args.display}", "-screen", "0", "1280x1024x24"], stderr=subprocess.DEVNULL)]
    try:
        cs = []
        for k, camera in enumerate(cameras):
            d = os.path.join(args.work, f"cab{k + 1}")
            os.makedirs(d, exist_ok=True)
            env = dict(os.environ, DISPLAY=f":{args.display}", MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_LINK_MODE="network",
                       MKGP2PC_CONTROL=str(args.control + k), MKGP2PC_LINK_PORT=str(args.link_port), MKGP2PC_CAMERA=camera,
                       MKGP2PC_TRACE_CAMERA="1", MKGP2PC_BACKUP="0", MKGP2PC_ALLOW_CPU="1", SDL_AUDIODRIVER="dummy",
                       SDL_AUDIO_DRIVER="dummy")
            rates = [r for r in args.hz.split(",") if r]
            if k < len(rates):
                env["MKGP2PC_HZ"] = rates[k]
            if k:
                time.sleep(3)  # the first one up becomes cabinet 1
            procs.append(subprocess.Popen([os.path.abspath(args.exe)], cwd=d, env=env, stdout=open(os.path.join(d, "log.txt"), "w"),
                                          stderr=subprocess.STDOUT))
        for k in range(args.copies):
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
            time.sleep(1)  # a second apart, as players do: copies on one PC that take their numbers at once may miss each other
        cs[0].send("wait 300")
        # bring every copy into the entry screen (scene 7; the title waits for
        # the start button after the coin) before going on: a slow copy (the
        # graphics build on the processor) that comes in after the others
        # closed the entry plays a game of its own
        start = time.time()
        while True:
            scenes = [flow(c).get("scene") for c in cs]
            if all(s == "7" for s in scenes):
                break
            if time.time() - start > args.limit:
                raise SystemExit("not every copy reached the entry screen: %s" % [flow(c) for c in cs])
            for c, s in zip(cs, scenes):
                if s != "7":  # the title waits for the start button
                    c.send("press item 4")
            time.sleep(1)
        start, seen = time.time(), set()
        while any(flow(c).get("flow") != "4" for c in cs):
            if time.time() - start > args.limit:
                raise SystemExit("the race did not start on every copy: %s" % [flow(c) for c in cs])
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
        together = [len([1 for s in c.send("karts")[1] if s.startswith("kart ")]) for c in cs]
        print("karts each copy sees in the race: %s" % together)
        photos = []
        for k, c in enumerate(cs):
            c.send("shot %s" % os.path.abspath(os.path.join(args.work, f"race{k + 1}.png")))
            for i in range(args.copies):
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
        n, bad = args.copies, 0
        for i in range(n):
            held = [photos[k * n + i] for k in range(n)]
            flat = any(len(set(p)) < 3 for p in held)
            same = all(p == held[0] for p in held)
            others = [j + 1 for j in range(n) if j != i and photos[j] == held[0]]
            print(f"photo of cabinet {i + 1}: {'the same on every copy' if same else 'DIFFERENT between copies'}"
                  f"{', EMPTY' if flat else ''}{', equal to cabinet %s' % others if others else ''}")
            bad += not same or flat or bool(others)
        if together != [n] * n:
            print("NOT all copies in one race")
            bad += 1
        return 1 if bad else 0
    finally:
        for p in procs[::-1]:
            p.kill()
            p.wait()


if __name__ == "__main__":
    sys.exit(main())
