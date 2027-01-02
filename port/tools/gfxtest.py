#!/usr/bin/env python3
"""Draws made-up scenes with the graphics executable and compares them.

    python3 port/tools/gfxtest.py --exe build/pc-gfx/cmake/mkgp2-gfx --out build/gfxtest
    python port\\tools\\gfxtest.py --exe build\\pc-gfx-win\\dist\\mkgp2-gfx.exe --out build\\gfxtest --backend d3d12

No disc image and nothing of the game's (port/gfx/gfxtest.c,
docs/port/gfxtest.md). Each set below is one run of the executable. A
picture is judged twice: by the colours the console's formula gives
(expect.txt, written by the executable) and against the reference pictures
in port/tests/gfx/reference, which Vulkan by software drew on Linux. On
Windows the window's own picture is compared with the frame buffer's too,
which is what was really shown.

--write-reference replaces the references by the pictures just drawn (Linux,
llvmpipe; look at them first). --list prints every comparison. Runs in CI on
Windows with Direct3D 12 by software (WARP). Python's own library only.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REFERENCE = os.path.join(ROOT, "port", "tests", "gfx", "reference")
NONE = "none"
# name: (environment, what it is for)
SETS = {
    "plain": {},
    "msaa": {"MKGP2PC_MSAA": "4", "MKGP2PC_GFXTEST_ONLY": "edges,depth,alpha,copies,flare"},
    "ssaa": {"MKGP2PC_SSAA": "2", "MKGP2PC_GFXTEST_ONLY": "edges,flare"},
    "scale": {"MKGP2PC_SCALE": "2.25", "MKGP2PC_GFXTEST_ONLY": "edges,copies,flare"},
    "sizes": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_SIZES": "800x600,640x480", "MKGP2PC_RESIZABLE": "1"},
    # minimized, hidden, moved off the screen, the display's mode changed (docs/port/interruptions.md)
    "window": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_WINDOW": "1"},
    # the game's own speed, as in play: 59.94 frames a second, the clocks
    "pace": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_PACE": "600", "MKGP2PC_NOLIMIT": None, "MKGP2PC_WHOLE_LIST": "1"},
    # the same at a first start, while the list is made behind the picture (start_time.md): no frame may hang
    "behind": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_PACE": "600", "MKGP2PC_NOLIMIT": None, "MKGP2PC_GFXTEST_BEHIND": "1", "MKGP2PC_LINK": "0"},
    "behind_plain": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_PACE": "600", "MKGP2PC_NOLIMIT": None, "MKGP2PC_GFXTEST_BEHIND": "1", "MKGP2PC_LINK": "0", "MKGP2PC_SHADER_LOW": "0"},
    # the graphics device is taken away: the program ends and says why
    "lost": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_LOSE": "1"},
    # no memory left on the card: the same (--only full; Linux's llvmpipe promises any amount and dies of it)
    "full": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_GPU_FULL": "1"},
    # the crash report stands in a part (as it did for 10 minutes on CI's Windows with no graphics memory left):
    # the time limit ends the program all the same, and says where (diag.c, "A time limit for the crash report")
    "stand": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_GFXTEST_LOSE": "1", "MKGP2PC_REPORT_STAND": "memory",
              "MKGP2PC_REPORT_PART_S": "10"},
    # every pipeline of the shipped list (GX states only, already public)
    "pipelines": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_WHOLE_LIST": "1"},
    # and no more than that: with MSAA Aurora made each twice (CMakeLists.txt of port/gfx)
    "msaa_pipelines": {"MKGP2PC_GFXTEST_ONLY": NONE, "MKGP2PC_MSAA": "4", "MKGP2PC_WHOLE_LIST": "1"},
}
STEP = 3          # of 255 in a channel: rounding, not a difference
STEPS = {"mips": 16}  # how two levels are mixed is the graphics driver's own
FEW = 0.0005      # part of the pixels that may differ by more: edges a pixel over


def read_png(path):
    """(width, height, bytes of RGB) of a PNG written by the port or by save_png."""
    data = open(path, "rb").read()
    at, idat, w, h = 8, b"", 0, 0
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        if kind == b"IHDR":
            w, h = struct.unpack(">II", data[at + 8:at + 16])
        elif kind == b"IDAT":
            idat += data[at + 8:at + 8 + n]
        at += 12 + n
    raw, row = zlib.decompress(idat), 1 + 3 * w
    rows, up = [], bytes(3 * w)
    for y in range(h):
        kind, line = raw[y * row], raw[y * row + 1:(y + 1) * row]
        if kind == 1:  # difference from the pixel to the left
            line = bytearray(line)
            for i in range(3, len(line)):
                line[i] = (line[i] + line[i - 3]) & 255
            line = bytes(line)
        elif kind == 2:  # from the row above
            line = bytes([(p + q) & 255 for p, q in zip(line, up)])
        elif kind != 0:
            raise SystemExit(f"{path}: written by another program")
        rows.append(line)
        up = line
    return w, h, b"".join(rows)


def save_png(path, w, h, rgb):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    n, raw, up = 3 * w, [b"", b"", b""], bytes(3 * w)
    for y in range(h):
        line = rgb[y * n:(y + 1) * n]
        raw[0] += b"\0" + line
        raw[1] += b"\1" + line[:3] + bytes([(p - q) & 255 for p, q in zip(line[3:], line)])
        raw[2] += b"\2" + bytes([(p - q) & 255 for p, q in zip(line, up)])
        up = line
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", min((zlib.compress(r, 9) for r in raw), key=len)) + chunk(b"IEND", b""))


def halved(p):
    """Each pixel the mean of 2x2: what the window shows of a picture drawn twice as large."""
    w, h, rgb = p
    rows = []
    for y in range(0, h, 2):
        a, b = rgb[y * 3 * w:(y + 1) * 3 * w], rgb[(y + 1) * 3 * w:(y + 2) * 3 * w]
        s = [p + q for p, q in zip(a, b)]
        rows.append(bytes([(s[i + c] + s[i + c + 3] + 2) // 4 for i in range(0, len(s), 6) for c in range(3)]))
    return w // 2, h // 2, b"".join(rows)


def differing(a, b, step):
    """(largest step in a channel, pixels off by more than `step`, their box); None: another size."""
    if a[:2] != b[:2]:
        return None
    w, h = a[:2]
    most, count, box = 0, 0, [w, h, 0, 0]
    for y in range(h):
        ra, rb = a[2][y * 3 * w:(y + 1) * 3 * w], b[2][y * 3 * w:(y + 1) * 3 * w]
        if ra == rb:
            continue
        d = [abs(p - q) for p, q in zip(ra, rb)]
        top = max(d)
        most = max(most, top)
        if top > step:
            xs = {i // 3 for i, v in enumerate(d) if v > step}
            count += len(xs)
            box = [min(box[0], min(xs)), min(box[1], y), max(box[2], max(xs)), y]
    return most, count, box


def window_picture(out, name):
    """What Xvfb shows in the window (640x480, in the middle: no window manager)."""
    from frame_shots import read_xwd
    time.sleep(0.3)
    width, height, rows = read_xwd(os.path.join(out, "Xvfb_screen0"))
    x, y = (width - 640) // 2, (height - 480) // 2
    save_png(os.path.join(out, f"window_{name}.png"), 640, 480, b"".join(r[3 * x:3 * (x + 640)] for r in rows[y:y + 480]))
    os.remove(os.path.join(out, name + ".hold"))


def run(args, name, env, out):
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    full = dict(os.environ, MKGP2PC_GFXTEST=out, MKGP2PC_ALLOW_CPU="1", MKGP2PC_BACKEND=args.backend, MKGP2PC_NOLIMIT="1",
                MKGP2PC_NO_SUPERVISOR="1", MKGP2PC_CARD="0", MKGP2PC_BACKUP="0", SDL_AUDIO_DRIVER="dummy", SDL_AUDIODRIVER="dummy",
                XDG_DATA_HOME=os.path.join(out, "user"))
    full.update(env)
    full = {k: v for k, v in full.items() if v is not None and k != "MKGP2_ISO"}
    if "pipelines" not in name and name != "pace" and "behind" not in name:  # pace: as in a race, which starts when the list is made
        full["MKGP2PC_NO_SHADER_WAIT"] = "1"
    elif (name == "pipelines" or "behind" in name) and os.name == "nt" and os.environ.get("GITHUB_ACTIONS"):
        # a first start: without the compiled shaders the sets before have left (on CI's computer only;
        # on another one they may be the player's). docs/port/start_time.md has the times.
        home = os.path.join(os.environ["APPDATA"], "mkgp2-pc")
        gone = [n for n in os.listdir(home) if n.startswith("dawn_cache.db")] if os.path.isdir(home) else []
        for n in gone:
            os.remove(os.path.join(home, n))
        print(f"{len(gone)} files of compiled shaders removed for a first start")
    screen = None
    if os.name != "nt":
        screen = subprocess.Popen(["Xvfb", f":{args.display}", "-screen", "0", "1920x1200x24", "-fbdir", out, "-nocursor"], stderr=subprocess.DEVNULL)
        full["DISPLAY"] = f":{args.display}"
        time.sleep(1)
    began = time.time()
    with open(os.path.join(out, "log.txt"), "wb") as f:
        p = subprocess.Popen([os.path.abspath(args.exe)], cwd=out, env=full, stdout=f, stderr=subprocess.STDOUT)
        while p.poll() is None and time.time() - began < args.limit:
            for n in os.listdir(out):
                if screen and n.endswith(".hold"):  # the scene stays until its picture is taken
                    window_picture(out, n[:-5])
            time.sleep(0.05)
        status = p.poll()
        if status is None:
            p.kill()
            p.wait()
            status = f"still running after {args.limit} s"
    if screen:
        screen.terminate()
        screen.wait()
    log = open(os.path.join(out, "log.txt"), encoding="utf-8", errors="replace").read()
    bad = []
    if name == "stand":
        if status == 0 or "still running" in str(status) or "gfxtest: done" in log:
            bad.append(f"ended with {status}")
        if not re.search(r'^crash: the report stood \d+ s in "', log, re.M):
            bad.append("the log does not say where the report stood")
        if time.time() - began > 60:
            bad.append(f"took {time.time() - began:.0f} s (the report's limit was 10 s a part)")
        bad += ["  " + l for l in log.splitlines()[-12:]] if bad else []
    elif name in ("lost", "full"):
        if status == 0 or "still running" in str(status) or "gfxtest: done" in log:
            bad.append(f"ended with {status}")
        for said in ("the graphics device is lost" if name == "lost" else "the graphics card has no memory left", "crash: "):
            if said not in log:
                bad.append(f"the log does not say '{said}'")
        if not re.search("^crash: .* complete", log, re.M):
            bad.append("the report was not completed")
        bad += ["  " + l for l in log.splitlines()[-12:]] if bad else []
    elif status != 0 or "gfxtest: done" not in log:
        bad.append(f"ended with {status}")
        tail = [l for l in log.splitlines() if re.search("FATAL|ERROR|WRONG|NOT WRITTEN|crash:|WARN", l)][:20] or log.splitlines()[-20:]
        bad += ["  " + l for l in tail]
    device = re.search(r"API: (\S+)\s+Device: (.*)", log)
    said = [l for l in log.splitlines() if l.startswith(("gfxtest: window", "gfxtest: pace", "shaders:", "test: Direct3D", "test: graphics", "display: ", "ui: ")) or "depth arrived" in l]
    print(f"{name}: {time.time() - began:.0f} s, {device.group(1) + ', ' + device.group(2) if device else 'no device'}")
    for l in said:
        print("   ", l)
    return bad, log


def judge(args, name, out):
    bad, shown = [], 0
    pictures = {f[:-4]: read_png(os.path.join(out, f)) for f in sorted(os.listdir(out)) if f.endswith(".png")}
    if any(p.startswith("window_") for p in pictures) and "MKGP2PC_MSAA" in SETS[name]:
        # Aurora cannot read that frame buffer: only the window's are what was drawn
        pictures = {n: p for n, p in pictures.items() if n.startswith("window_")}
    points = 0
    with open(os.path.join(out, "expect.txt")) as f:
        for line in f:
            pic, x, y, *want = line.split()
            if pic not in pictures:
                pic = "window_" + pic
            if pic not in pictures:
                continue
            w, h, rgb = pictures[pic]
            at = 3 * (int(float(y) * h / 480) * w + int(float(x) * w / 640))
            *want, tolerance = map(int, want)
            points += 1
            if max(abs(p - q) for p, q in zip(rgb[at:at + 3], want)) > tolerance:
                bad.append(f"{pic} at ({x}, {y}): {tuple(rgb[at:at + 3])}, the formula gives {tuple(want)}")
    for pic, mine in pictures.items():
        window = pic.startswith("window_") and pic[7:] in pictures  # (with MSAA the window's is the only one)
        ref_path = os.path.join(REFERENCE, name, pic + ".png")
        if pic.endswith("_640x480"):  # back at the first size: as if nothing had been
            ref_path = os.path.join(REFERENCE, "plain", pic[:-8] + ".png")
        if window:
            other = pictures.get(pic[7:])
            if "MKGP2PC_SSAA" in SETS[name]:
                other = halved(other)
        elif args.write_reference and not pic.endswith("_640x480"):
            os.makedirs(os.path.dirname(ref_path), exist_ok=True)
            save_png(ref_path, *mine)
            continue
        else:
            other = read_png(ref_path) if os.path.exists(ref_path) else None
        if other is None:
            bad.append(f"{pic}: nothing to compare with")
            continue
        step = STEPS.get(pic, STEP)
        d = differing(mine, other, step)
        shown += 1
        what = "the frame buffer" if window else "the reference"
        if d is None:
            bad.append(f"{pic}: {mine[0]}x{mine[1]}, {what} is {other[0]}x{other[1]}")
            continue
        text = f"{pic}: at most {d[0]} of 255 from {what}, {d[1]} pixels by more than {step}" + (f" in {d[2]}" if d[1] else "")
        if d[1] > FEW * mine[0] * mine[1]:
            bad.append(text)
        elif args.list:
            print("   ", text)
    print(f"    {points} colours by the formula, {shown} pictures compared, {len(bad)} wrong")
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "gfxtest"))
    ap.add_argument("--backend", default="d3d12" if os.name == "nt" else "vulkan")
    ap.add_argument("--only", default=",".join(n for n in SETS if n != "full" or os.name == "nt"), help="some of: " + ", ".join(SETS))
    ap.add_argument("--limit", type=int, default=600, help="seconds for one run")
    ap.add_argument("--display", type=int, default=155, help="number for Xvfb (Linux)")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--write-reference", action="store_true")
    args = ap.parse_args()
    args.out = os.path.abspath(args.out)
    failed = 0
    for name in args.only.split(","):
        out = os.path.join(args.out, name)
        bad, log = run(args, name, SETS[name], out)
        if "pipelines" in name:
            made = re.search(r"gfxtest: (\d+) pipelines made", log)
            rows = re.search(r"\((\d+) rows merged", log)
            space = re.search(r"gfxtest: (address space .*)", log)
            print(f"    {rows.group(1) if rows else '?'} in the list, {made.group(1) if made else 0} made; {space.group(1) if space else '?'}")
            if not made or not rows or int(made.group(1)) < int(rows.group(1)):
                bad.append("not every pipeline of the list was made")
            # (on Windows the scenes of the sets before are in the user's list by now: 178 more)
            elif int(made.group(1)) > int(rows.group(1)) * 1.5:
                bad.append("many more pipelines were made than the list has")
            first = re.search(r"shaders: (\d+) pipelines prepared before the game .*; (\d+) left to the title", log)
            if name == "pipelines" and not (first and int(first.group(1)) < int(first.group(2))):  # start_time.md
                bad.append("the title did not get its part of the list first")
        elif "behind" not in name and name not in ("lost", "full", "stand"):
            bad += judge(args, name, out)
        for line in bad:
            print("  WRONG", line)
        failed += bool(bad)
    print("gfxtest:", "FAIL" if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
