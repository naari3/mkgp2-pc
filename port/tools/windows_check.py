#!/usr/bin/env python3
"""The Windows build under Wine, in a few minutes: run this before a change of
port/, a patch or the build is merged (docs/port/agents.md, "Landing").

    python3 port/tools/windows_check.py --iso /path/to/the.iso --build
    python3 port/tools/windows_check.py --iso /path/to/the.iso [--only selftest,solo]

CI builds for Windows but has no disc image, so it cannot start the game; the
checks on Linux do not go through what the two builds do differently (calling
conventions, structure results, the C library, files, threads, the link's
stubs). From PR 229 to PR 239 every Windows build stopped in the attract loop
and nothing said so.

  stubs     the Windows links fill no name with a do-nothing stub that the
            Linux link gets from somewhere
  selftest  MKGP2PC_SELFTEST=1 of both Windows executables (docs/port/build.md,
            "The self-test"; this part also runs in CI, without Wine)
  attract   the attract loop once round (all demo races), no input
  solo      sync_smoke.py's solo race: coin, menus, race, goal, back
  versus    sync_smoke.py's linked race of two copies
  pictures  the executables with graphics: the start, the attract pages, the
            menus up to a race and the test menu, drawn by the same software
            driver on Linux and under Wine and compared picture by picture
            (screen_check.py). Texts, numbers and models have to be the same
            to the pixel; the mouse pointer (about 200) is all that may differ.
            Two more plays go from the menus into a race with what a player
            may switch on: MSAA 4x, and 16:9, a larger window and enlarged
            textures (made here by mkgp2-hires.exe, some of the menu's and
            the first course at x4). Both fill much of the 4 GB a 32-bit
            program has, which is what went wrong with them on 2026-12-31.
            The last one, under Wine only, is the second with the list of
            pipelines, too much for that driver: enlarged textures have to be
            left out, and the race has to be reached

  stops     stop_check.py on the executable with graphics: the P pause and
            the Esc menu opened and closed in the attract loop, at the
            linked entry, while a card is written, at the character
            selection, while the course loads and in the race; the game has
            to go on after each
  motion    motion_check.py with the Linux build and the Windows build under
            Wine: a Grand Prix race by script, in which the karts' positions
            and the random numbers of every retrace have to be those of the
            reference in port/tests/motion/ (a change that alters them on
            purpose makes a new one: motion_check.py --update, and says so)

  card      only when asked (--only card, or --with card beside the rest),
            and in the daily sync: motion_check.py --play card with both
            builds, a short play with the card (a card bought, a race to the
            goal, the card written); the trace and the card the game wrote
            have to be the reference's. Some 8 minutes more (the
            rest takes some 12)

--build links the four executables first (docs/port/build.md): the two
without graphics, build-linux32.sh and build-win32.sh. The graphics ones need
more packages (and MKGP2PC_DAWN_URL unset: both read it, for two different
archives); without them leave `pictures` out and say so in the pull
request. Packages: heads of wine_nogfx.sh and wine_gfx.sh; python3-pil;
libz-mingw-w64-dev (without it, and before the rendering build has made
Aurora's zlib, the Windows build without graphics stubs inflate and the
attract check never answers).

Wine is not Windows, and Vulkan by software is not Direct3D 12: write "passed
under Wine". Exit status 0 when all passed. The pictures stay on this machine.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import screen_check  # noqa: E402
import motion_check  # noqa: E402
import stub_diff  # noqa: E402
from mkgp2ctl import Control  # noqa: E402

CHECKS = ["stubs", "selftest", "attract", "solo", "versus", "pictures", "stops", "motion"]
ASKED = ["card"]   # only when asked
DIRS = "game sound ui util resource triforce sysdolphin".split()
WINE = os.path.join(HERE, "wine_nogfx.sh")
WINE_GFX = os.path.join(HERE, "wine_gfx.sh")
NOGFX = os.path.join(ROOT, "build", "pc-census-win", "mkgp2-nogfx.exe")
WIN_GFX = os.path.join(ROOT, "build", "pc-gfx-win", "dist", "mkgp2-gfx.exe")
LINUX_GFX = os.path.join(ROOT, "build", "pc-gfx", "cmake", "mkgp2-gfx")
ATTRACT_ROUND = 17000   # retraces until the first demo race comes again (16,583) and a little
POINTER = 600           # pixels: more than the mouse pointer
RACE = {1200: "chara", 1620: "cup", 2300: "intro"}   # the course and its textures are loaded by then
PLAYS = {
    "boot": dict(shots={60: "notice", 700: "logo", 900: "attract1", 1100: "attract2", 1300: "attract3", 1500: "demo1"}),
    "menus": dict(input=screen_check.GP_INPUT, shots=screen_check.GP_SHOTS),
    "test": screen_check.PLAYS["test"],
    "msaa": dict(input=screen_check.GP_INPUT, env={"MKGP2PC_MSAA": "4"}, shots=RACE),
    "hires": dict(input=screen_check.GP_INPUT, env={"MKGP2PC_ASPECT": "16:9", "MKGP2PC_SCALE": "1.25"}, shots=RACE, hires=True),
    # the same with the list of pipelines, which leaves too little room for all of them here
    "tight": dict(input=screen_check.GP_INPUT, env={"MKGP2PC_ASPECT": "16:9", "MKGP2PC_SCALE": "1.25",
                                                       "MKGP2PC_SHADER_ROOM": "400"},  # the list takes all but that
                  shots={2300: "intro"}, hires=True, tight=True),
}
# disc files (parts of their names) whose textures the play "hires" has enlarged
HIRES_FILES = "sprite,sp_sel,sp_title,mntitle,tachometer,yi_land_short,yia_"
HIRES_COURSE = 100   # at least this many are asked for at once when the course (Yoshi Park) loads: 186


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def build():
    nogfx = [sys.executable, os.path.join(HERE, "link_census.py")] + DIRS
    for what, cmd in (("Linux, no graphics", nogfx + ["--link"]),
                      ("Windows, no graphics", nogfx + ["--os", "windows", "--link"]),
                      ("Linux", [os.path.join(ROOT, "port", "docker", "build-linux32.sh")]),
                      ("Windows", [os.path.join(ROOT, "port", "docker", "build-win32.sh")])):
        r = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        say(f"build {what}: {'ok' if r.returncode == 0 else 'FAILED'}")
        if r.returncode != 0:
            print("\n".join(r.stdout.splitlines()[-25:]))
            return False
    return True


def stubs(args):
    bad = []
    for win, linux in (("pc-census-win", "pc-census"), ("pc-gfx-win", "pc-gfx")):
        a, b = (os.path.join(ROOT, "build", d, "stubs.c") for d in (win, linux))
        if not (os.path.exists(a) and os.path.exists(b)):
            if win == "pc-gfx-win" and "pictures" not in args.only:
                continue
            return False, f"no stubs.c in build/{win} or build/{linux}: --build"
        bad += [f"{win}: {n}" for n in sorted(stub_diff.names(a) - stub_diff.names(b))]
    return not bad, "only the Windows link stubs " + ", ".join(bad) if bad else "none of its own"


def selftest(args):
    out, ok = [], True
    d = os.path.join(args.work, "selftest")
    os.makedirs(d, exist_ok=True)
    exes = [(WINE, NOGFX)] + ([(WINE, WIN_GFX)] if "pictures" in args.only else [])
    for script, exe in exes:
        env = dict(os.environ, MKGP2PC_SELFTEST="1", MKGP2PC_WINE_EXE=exe)
        env.pop("MKGP2_ISO", None)  # the disc checks name their own image in a settings file; this would win over it
        if exe == WIN_GFX:
            env["MKGP2PC_WINE_GFX"] = "1"   # its msvcp140.dll in place of Wine's
        env.setdefault("DISPLAY", "")
        env.setdefault("XAUTHORITY", "")
        r = subprocess.run([script], cwd=d, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           errors="replace", timeout=300)
        passed = r.returncode == 0 and "selftest: PASS" in r.stdout
        checked = sum(int(n) for n in re.findall(r": (\d+) checked", r.stdout))
        out.append(f"{os.path.basename(exe)} {checked} checked" + ("" if passed else ", FAILED (status %d)\n    " % r.returncode +
                   "\n    ".join(r.stdout.splitlines()[:30])))
        ok = ok and passed
    return ok, "; ".join(out)


def attract(args):
    d = os.path.join(args.work, "attract")
    os.makedirs(d, exist_ok=True)
    port = args.control
    env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CONTROL=str(port), MKGP2PC_CARD="0", MKGP2PC_LINK="0",
               MKGP2PC_FAST="1", SDL_AUDIO_DRIVER="dummy", MKGP2PC_WINE_EXE=NOGFX)
    log = os.path.join(d, "log.txt")
    with open(log, "w") as f:
        p = subprocess.Popen([WINE], cwd=d, env=env, stdout=f, stderr=subprocess.STDOUT)
    try:
        c = None
        for _ in range(240):
            try:
                c = Control(port=port, timeout=600.0)
                break
            except Exception:
                if p.poll() is not None:
                    break
                time.sleep(0.25)
        if c is None:
            raise RuntimeError("the control port did not open")
        for _ in range(ATTRACT_ROUND // 1000):
            c.send("wait 1000")
        c.send("quit")
        return True, f"{ATTRACT_ROUND} retraces"
    except Exception as e:
        time.sleep(1)
        tail = open(log, errors="replace").read().splitlines()[-15:]
        return False, f"{e}\n    " + "\n    ".join(tail)
    finally:
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()


def smoke(args, name, k):
    env = dict(os.environ, MKGP2PC_WINE_EXE=NOGFX)
    r = subprocess.run([sys.executable, os.path.join(HERE, "sync_smoke.py"), "--iso", args.iso, "--exe", WINE, "--work", args.work,
                        "--control", str(args.control + 10 * k), "--link-port", str(args.control - 400 + 10 * k), name],
                       env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    return r.returncode == 0, "\n    ".join(l[9:] for l in r.stdout.strip().splitlines()[-1:]) if r.returncode == 0 else r.stdout


def make_hires(args):
    """The folder for the play "hires", made once in the work folder."""
    out = os.path.join(args.work, "hires")
    tool = os.path.join(os.path.dirname(WIN_GFX), "mkgp2-hires.exe")
    if not os.path.exists(tool):
        raise RuntimeError(f"no {os.path.relpath(tool, ROOT)}: --build")
    if os.path.exists(os.path.join(out, "sources.txt")) and os.path.getmtime(out) > os.path.getmtime(tool):
        return out
    env = dict(os.environ, DISPLAY="", XAUTHORITY="", MKGP2PC_WINE_GFX="1")
    r = subprocess.run([WINE, tool, "--iso", os.path.abspath(args.iso), "--out", "hires", "--models", "--scale-courses", "4",
                        "--only", HIRES_FILES], cwd=args.work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       errors="replace")
    if r.returncode != 0 or not os.path.exists(os.path.join(out, "sources.txt")):
        raise RuntimeError("mkgp2-hires.exe: " + "\n    ".join(r.stdout.splitlines()[-10:]))
    return out


def without_list(args, system, exe):
    """The executable in a folder of its own without the list of pipelines
    (they are then made when first drawn with). Compiled by the software
    driver the list takes 2 GB of the 4 a 32-bit program has, and with the
    enlarged textures, which that driver keeps there too, Wine ends the game
    for lack of space (docs/port/antialiasing.md)."""
    folder = os.path.join(args.work, "no_list_" + system)
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    for name in os.listdir(os.path.dirname(exe)):
        f = os.path.join(os.path.dirname(exe), name)
        if name == os.path.basename(exe) or name.endswith(".dll"):
            try:
                os.link(f, os.path.join(folder, name))
            except OSError:   # another disk
                shutil.copy2(f, folder)
    return os.path.join(folder, os.path.basename(exe))


def pictures(args):
    for f in (WIN_GFX, LINUX_GFX):
        if not os.path.exists(f):
            return False, f"no {os.path.relpath(f, ROOT)}: --build, or leave `pictures` out (--only) and say so"
    hires = make_hires(args)
    jobs = []
    for k, (name, play) in enumerate(PLAYS.items()):
        for n, (system, exe) in enumerate((("linux", LINUX_GFX), ("wine", WINE_GFX))):
            if play.get("tight") and system == "linux":
                continue
            listed = not play.get("hires") or play.get("tight")
            game = None if listed else without_list(args, system, WIN_GFX if system == "wine" else exe)
            env = dict(play.get("env", {}), MKGP2PC_ALLOW_CPU="1", MKGP2PC_BACKEND="vulkan", LP_NUM_THREADS="2")
            if system == "wine":
                # a Wine folder for each: two displays in one do not go together
                env.update(MKGP2PC_WINE_EXE=game or WIN_GFX, MKGP2PC_WINE_PREFIX=os.path.join(args.work, "wine_" + name),
                           MKGP2PC_AUDIO_DUMP="NUL")
            elif game:
                exe = game
            a = argparse.Namespace(exe=exe, out=os.path.join(args.work, "pictures", system), iso=args.iso, aspect=None,
                                   hires=hires if play.get("hires") else None,
                                   burst=0, settle=0.7, limit=300, display=args.display, control=args.control + 50)
            jobs.append((a, name, dict(play, env=env), 2 * k + n, None))
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda j: screen_check.run_play(*j), jobs))
    bad = [f"{j[0].out.rsplit(os.sep, 1)[1]} {name}: {note}" for j, (name, taken, note) in zip(jobs, results) if taken != len(j[2]["shots"])]
    # (a play without the enlarged textures, or with others, looks right too)
    for j in jobs:
        if j[2].get("hires"):
            log = open(os.path.join(j[0].out, ".run", j[1], "log.txt"), errors="replace").read()
            asked = max([int(n) for n in re.findall(r"hires: (\d+) textures of the opened files", log)], default=0)
            if asked < HIRES_COURSE:
                bad.append(f"{j[0].out.rsplit(os.sep, 1)[1]} {j[1]}: no more than {asked} enlarged textures at once, so none for the course (its log.txt)")
            left_out = "textures without room stay" in log
            if left_out != bool(j[2].get("tight")):
                bad.append(f"{j[0].out.rsplit(os.sep, 1)[1]} {j[1]}: enlarged textures were {'' if left_out else 'not '}left out for lack of room (its log.txt)")
    count = 0
    for name, play in PLAYS.items():
        for at, label in sorted(play["shots"].items()):
            f = os.path.join(name, "%06d_%s.png" % (at, label))
            a, b = (os.path.join(args.work, "pictures", s, f) for s in ("linux", "wine"))
            if os.path.exists(a) and os.path.exists(b):
                count += 1
                n = differing(a, b)
                if n > POINTER:
                    bad.append(f"{f}: {n} pixels differ ({a}, {b})")
    return not bad, "\n    ".join(bad) if bad else f"{count} pictures are the same"


def stops(args):
    if not os.path.exists(WIN_GFX):
        return False, f"no {os.path.relpath(WIN_GFX, ROOT)}: --build, or leave `stops` out (--only) and say so"
    env = dict(os.environ, MKGP2PC_WINE_EXE=WIN_GFX)
    r = subprocess.run([sys.executable, os.path.join(HERE, "stop_check.py"), "--iso", args.iso, "--exe", WINE_GFX,
                        "--work", os.path.join(args.work, "stops"), "--control", str(args.control - 40),
                        "--link-port", str(args.control - 440), "--display", str(args.display + 20)],
                       env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    last = r.stdout.strip().splitlines()
    return r.returncode == 0, (last[-1][9:] if r.returncode == 0 and last else "\n    ".join(last[-15:]))


def motion(args, play="gp"):
    name = "motion" if play == "gp" else play
    for f in (WIN_GFX, LINUX_GFX):
        if not os.path.exists(f):
            return False, f"no {os.path.relpath(f, ROOT)}: --build, or leave `{name}` out (--only) and say so"
    jobs = [(LINUX_GFX, False, "linux", args.display + 30), (WIN_GFX, True, "wine", args.display + 31)]
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        traces = list(pool.map(lambda j: motion_check.run(j[0], j[1], args.iso, os.path.join(args.work, name, j[2]),
                                                          j[3], 900 if play == "gp" else 3600, play), jobs))
    results = [(j[2],) + motion_check.check(t, os.path.join(args.work, name, j[2]), play) for j, t in zip(jobs, traces)]
    bad = [f"{name}: {text}" for name, passed, text in results if not passed]
    return not bad, "\n    ".join(bad) if bad else "Linux and Wine: " + results[0][2]


def differing(a, b):
    """Pixels that differ inside the game's window. Under Wine a window
    manager puts it a pixel or two away from where it is without one."""
    from PIL import Image, ImageChops
    a, b = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    x, y = (a.size[0] - 640) // 2, (a.size[1] - 480) // 2
    a = a.crop((x, y, x + 640, y + 480))
    best = None
    for dy in (-1, 0, 1, -2):
        for dx in (-1, 0, 1):
            d = ImageChops.difference(a, b.crop((x + dx, y + dy, x + dx + 640, y + dy + 480))).convert("L")
            n = sum(d.histogram()[1:])
            best = n if best is None else min(best, n)
    return best


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"), help="disc image (default: MKGP2_ISO)")
    ap.add_argument("--build", action="store_true", help="link the executables first")
    ap.add_argument("--only", default=",".join(CHECKS), help="some of: " + ", ".join(CHECKS + ASKED))
    ap.add_argument("--with", dest="also", default="", help="checks run only when asked, beside the rest: card")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "windows_check"))
    ap.add_argument("--control", type=int, default=30300, help="first of about 60 control ports")
    ap.add_argument("--display", type=int, default=160, help="first of 10 Xvfb displays")
    ap.add_argument("--jobs", type=int, default=max(2, (os.cpu_count() or 4)), help="copies with graphics side by side")
    args = ap.parse_args()
    args.only = args.only.split(",") + [n for n in args.also.split(",") if n]
    if set(args.only) - set(CHECKS + ASKED):
        ap.error("--only and --with take " + ", ".join(CHECKS + ASKED))
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    args.work = os.path.abspath(args.work)
    began = time.time()
    if args.build and not build():
        return 1
    ok = True

    def report(name, run, *more):
        nonlocal ok
        try:
            passed, text = run(args, *more)
        except Exception as e:
            passed, text = False, f"{type(e).__name__}: {e}"
        say(f"{name}: {'PASS' if passed else 'FAIL'}: {text}")
        ok = ok and passed

    # one after the other: the first start under Wine makes the Wine folder
    for name, run in (("stubs", stubs), ("selftest", selftest)):
        if name in args.only:
            report(name, run)
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        if "attract" in args.only:
            pool.submit(report, "attract", attract)
        for k, name in enumerate(("solo", "versus"), 1):
            if name in args.only:
                pool.submit(report, name, smoke, name, k)
    if "pictures" in args.only:
        report("pictures", pictures)
    if "stops" in args.only:
        report("stops", stops)
    if "motion" in args.only:
        report("motion", motion)
    if "card" in args.only:
        report("card", motion, "card")
    left = [n for n in CHECKS if n not in args.only]
    say(f"{'PASS' if ok else 'FAIL'} under Wine after {time.time() - began:.0f} s" + (f"; left out: {', '.join(left)}" if left else ""))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
