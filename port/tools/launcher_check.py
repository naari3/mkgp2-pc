#!/usr/bin/env python3
"""The settings program (docs/port/launcher.md) under Wine: every control of
its window, and settings files that are missing, damaged or full of nonsense.

    python3 port/tools/launcher_check.py [--out FILE]
    python port\\tools\\launcher_check.py --real DIST     (Windows itself; CI runs it)

On Linux it needs what port/tools/wine_nogfx.sh needs, and Xvfb. No disc image and no
game: port/tests/launcher/drive.c works the window and takes the place of
mkgp2-gfx.exe, which writes the variables it got. Everything happens in new
folders under build/launcher_check. About a minute.

1. Every list entry, check box, text field (6000 letters, a huge number) and
   button, the game started after each. Printed: which variables each change
   gave. Afterwards the same file must give the same start again.
2. `--run` with each file of BAD: the game must start (or a message must
   come up) with values it can read; then the window opens with that file,
   starts the game and closes.
   The same in folders whose names have spaces and characters of several
   languages (PLACES), the disc image in another such folder.
3. With --real, a folder with the built mkgp2-gfx.exe and its DLLs: the
   settings program starts that one in such a folder, with the self-test
   switched on in the [env] part (docs/port/build.md): it has to find the
   disc image named to it, pass, and its exit code has to be in gfx.log.
4. With --iso and --game (mkgp2-gfx or wine_gfx.sh): the game itself, started
   with the variables of 2 and with every single value of 1 that is not
   plain text, must run 500 frames and end.
"""
import argparse
import concurrent.futures
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
WORK = os.path.join(ROOT, "build", "launcher_check")
WINE = os.path.join(HERE, "wine_nogfx.sh")
CC = "i686-w64-mingw32-gcc"
WINDOWS = os.name == "nt"


def u16(text):
    return b"\xff\xfe" + text.replace("\n", "\r\n").encode("utf-16-le", "surrogatepass")


GOOD = "[settings]\niso=disc.iso\ncard=1\nscale=1.5\nwide=1\naa=3\nbackend=vulkan\nlink_mode=ask\npcb_id=2\n[keys]\nleft=80,4\n[pad]\non=1\nitem=b3\n[env]\nA=1\n"
NUMBERS = ("card close_on_start boot_skip wide resizable shadow_smooth fast async_pipelines goods_disc hires aa pcb_id scale port "
           "backend link_mode wide_hud camera peers room server card_file").split()
KEYS = "left right accel brake item cancel coin card test service pause step fast fasthold dump hires menu back debug".split()


def every(value, but=()):
    return ("[settings]\niso=disc.iso\n" + "".join(f"{n}={value}\n" for n in NUMBERS if n not in but) + "[keys]\n" +
            "".join(f"{n}={value}\n" for n in KEYS) + "[pad]\non=1\nrumble=" + value + "\ndevice=" + value + "\ndeadzone=" + value + "\nrange=" + value +
            "\ncurve=" + value + "\npedalcurve=" + value + "\npedalrange=" + value + "\n" + "".join(f"{n}={value}\n" for n in ["steer"] + KEYS) + "[env]\n" + value +
            "=" + value + "\n")


# folders of the settings program and of the disc image
PLACES = {
    "place_spaces": ("a folder (1) & more", "disc images"),
    "place_japanese": ("マリオ カート ソ表", "ディスク 能"),
    "place_mixed": ("é ü 한국어 😀", "Ω диск"),
}
KEEP = ("close_on_start",)
BAD = {   # what stands in mkgp2-pc.ini; None: no file
    "missing": None,
    "empty": b"",
    "mark_only": b"\xff\xfe",
    "good": u16(GOOD),
    "close_after": u16(GOOD.replace("card=1", "card=1\nclose_on_start=1")),
    "good_ansi": GOOD.encode(),
    "utf8_mark": b"\xef\xbb\xbf" + GOOD.encode(),
    "big_endian": b"\xfe\xff" + GOOD.encode("utf-16-be"),
    "cut": u16(GOOD)[:101],
    "zeros": b"\0" * 4096,
    "noise": bytes((i * 7919 + i // 13 * 31) & 255 for i in range(20000)),
    "no_iso": u16(GOOD.replace("iso=disc.iso", "iso=")),
    "iso_is_a_folder": u16(GOOD.replace("iso=disc.iso", "iso=.")),
    "no_values": u16(every("", KEEP)),
    "words": u16(every("abc", KEEP)),
    "minus": u16(every("-1", KEEP)),
    "huge": u16(every("99999999999999999999", KEEP)),
    "nan": u16(every("nan", KEEP)),
    "percent": u16(every("%s%n;=,", KEEP)),
    "long": u16(every("x" * 5000, KEEP)),
    "many_lines": u16(GOOD + "".join(f"V{i}={i}\n" for i in range(5000))),
    "twice": u16(GOOD + GOOD.replace("1.5", "3")),
    "read_only": u16(GOOD),
    "folder": "folder",
}


def disc_name(name):
    return PLACES.get(name, PLACES["place_mixed"])[1] + ".iso"


def disc_of(d, name):
    """The image's name as the settings program must hold it: a Windows path."""
    path = os.path.join(os.path.dirname(d), PLACES.get(name, PLACES["place_mixed"])[1], disc_name(name))
    return path if WINDOWS else "Z:" + path.replace("/", "\\")


STARTS = {}   # the variables the settings program gave: for the game

# The folders' disc images are made up: the settings program's check of the
# image (port/launcher/disc_check.h) is off, except for these, where it must
# say what is wrong (the start of the file, the words its message must hold).
NO_DISC_CHECK = {"MKGP2PC_DISC_CHECK": "0"}
DISCS = {
    "disc_rvz": (b"RVZ\x01" + bytes(4096), "圧縮"),
    "disc_gcz": (bytes.fromhex("01c00bb1") + bytes(4096), "GCZ"),
    "disc_not_image": (bytes((i * 7919 + i // 13 * 31) & 255 for i in range(20000)), "ディスクイメージではありません"),
    "disc_short": (b"GNLJ82" + bytes(100), "短すぎ"),
}


def disc_case(wine, name):
    d = folder(name, u16("[settings]\niso=disc.iso\n"))
    with open(os.path.join(d, "disc.iso"), "wb") as f:
        f.write(DISCS[name][0])
    wine.env.pop("MKGP2PC_DISC_CHECK")
    try:
        log = wine.run(d)
    finally:
        wine.env.update(NO_DISC_CHECK)
    good = log.startswith("message") and DISCS[name][1] in log and not os.path.exists(os.path.join(d, "gfx.log"))
    return good, f"{name}: {'PASS' if good else 'FAILED'}; {log[:300]}"


# The game's files (mkgp2-files.txt, docs/port/dist_files.md) and the folder
# hires: (what the file list says, or None for none; the settings file; the
# words the message must hold, or None: the game must start). "SIZE" stands
# for the size of the stand-in game in the folder.
FILES = {
    "files_missing": ("# mkgp2-pc files 1\r\nSIZE mkgp2-gfx.exe\r\n123 webgpu_dawn.dll\r\n", GOOD, "ゲームに要るファイルがありません"),
    "files_other": ("# mkgp2-pc files 1\r\n7 mkgp2-gfx.exe\r\n", GOOD, "ほかのビルド"),
    "files_same": ("# mkgp2-pc files 1\r\nSIZE mkgp2-gfx.exe\r\n", GOOD, None),
    # a file of another size that the player has said yes to (files_accepted)
    "files_accepted": ("# mkgp2-pc files 1\r\n7 mkgp2-gfx.exe\r\n", GOOD.replace("card=1", "card=1\nfiles_accepted=ACCEPTED"), None),
    # the shader list of the first lists: merged when copied, not compared
    "files_seed": ("# mkgp2-pc files 1\r\nSIZE mkgp2-gfx.exe\r\n9 initial_pipeline_cache.db\r\n", GOOD, None),
    "hires_missing": (None, GOOD.replace("card=1", "card=1\nhires=1"), "hires フォルダがありません"),
}


def files_case(wine, name):
    listed, ini, words = FILES[name]
    size = os.path.getsize(os.path.join(WORK, "standin.exe"))
    accepted = 2166136261
    for c in f"mkgp2-gfx.exe:{size}\n".encode():
        accepted = ((accepted ^ c) * 16777619) & 0xFFFFFFFF
    d = folder(name, u16(ini.replace("ACCEPTED", f"{accepted:08x}")))
    if listed is not None:
        with open(os.path.join(d, "mkgp2-files.txt"), "w", newline="") as f:
            f.write(listed.replace("SIZE", str(size)))
    log = wine.run(d)
    if words is None:
        good = not log.startswith(("message", "FAIL"))
    else:
        good = log.startswith("message") and words in log and not os.path.exists(os.path.join(d, "gfx.log"))
    return good, f"{name}: {'PASS' if good else 'FAILED'}; {log[:300]}"


def dll_case(wine, name):
    """The built game without its DLLs (build/pc-gfx-win/dist/mkgp2-gfx.exe,
    skipped without one): Windows ends it with 0xC0000135 before any of it
    runs, and the settings program must say what that means."""
    exe = os.path.join(ROOT, "build", "pc-gfx-win", "dist", "mkgp2-gfx.exe")
    if not os.path.exists(exe):
        return True, f"{name}: skipped, no {os.path.relpath(exe, ROOT)}"
    d = folder(name, u16("[settings]\niso=disc.iso\n"))
    shutil.copy(exe, d)
    out, code = wine.window(d, 0)
    good = code == 0 and "0xC0000135" in out and ".dll ファイルが見つかりませんでした" in out
    return good, f"{name}: {'PASS' if good else 'FAILED'}; " + " | ".join(out.splitlines()[-3:])[:300]


def game(args, name, env, number):
    d = os.path.join(WORK, "game", "".join(c if c.isalnum() else "_" for c in name)[:60])
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    display = f":{480 + number}"
    x = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x960x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    full = {**{k: v for k, v in os.environ.items() if not k.startswith("MKGP2") or k in ("MKGP2PC_MSVCP", "MKGP2PC_ALLOW_CPU")},
            **{k: v for k, v in env.items() if "WINE" not in k and k != "MKGP2PC_LINK_SERVER"},   # no request goes out
            "MKGP2_ISO": os.path.abspath(args.iso), "DISPLAY": display, "SDL_AUDIO_DRIVER": "dummy", "MKGP2PC_FAST": "1",
            "MKGP2PC_SCRIPT": "300 coin;500 quit"}
    full.pop("XAUTHORITY", None)
    try:
        with open(os.path.join(d, "log.txt"), "w") as log:
            code = subprocess.run([os.path.abspath(args.game)], cwd=d, env=full, stdout=log, stderr=subprocess.STDOUT, timeout=args.limit).returncode
    except subprocess.TimeoutExpired:
        code = "none, still running"
    finally:
        x.kill()
        x.wait()
    text = open(os.path.join(d, "log.txt"), errors="replace").read()
    good = code == 0 and "quit at retrace" in text
    print(f"game, {name}: " + ("PASS" if good else f"FAILED, exit code {code}: " + " | ".join(text.splitlines()[-3:])[:400]), flush=True)
    return good


def build():
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(WORK)
    subprocess.run([sys.executable, os.path.join(HERE, "build_win32.py"), "--only", "launcher", WORK], check=True, stdout=subprocess.DEVNULL)
    src = os.path.join(ROOT, "port", "tests", "launcher", "drive.c")
    for out, flags in (("standin.exe", ["-DSTANDIN"]), ("drive.exe", [])):
        subprocess.run([shutil.which(CC) or "gcc", "-O1", "-Wall", "-finput-charset=UTF-8", *flags, "-o", os.path.join(WORK, out), src, "-static"], check=True)


def folder(name, ini):
    d = os.path.join(WORK, name)
    if name in PLACES or name == "real":
        d, disc = (os.path.join(WORK, name, n) for n in PLACES.get(name, PLACES["place_mixed"]))
        os.makedirs(disc)
        with open(os.path.join(disc, disc_name(name)), "w") as f:
            f.write("GNLJ82 made up")
    os.makedirs(d)
    shutil.copy(os.path.join(WORK, "mkgp2-launcher.exe"), d)
    shutil.copy(os.path.join(WORK, "standin.exe"), os.path.join(d, "mkgp2-gfx.exe"))
    open(os.path.join(d, "disc.iso"), "w").close()
    if name != "hires_missing":
        os.mkdir(os.path.join(d, "hires"))   # or the settings that switch it on ask about it
    path = os.path.join(d, "mkgp2-pc.ini")
    if ini == "folder":
        os.mkdir(path)
    elif ini is not None:
        with open(path, "wb") as f:
            f.write(ini)
        if name == "read_only":
            os.chmod(path, 0o444)
    return d


class Here:
    """Windows itself: the windows come up on the desktop there is. Several
    settings programs may be open; drive.exe is told which one is meant."""
    def __init__(self, number):
        self.env = {**{k: v for k, v in os.environ.items() if not k.startswith("MKGP2")}, **NO_DISC_CHECK}

    def start(self, d, *args, out=subprocess.DEVNULL, env=None):
        return subprocess.Popen(args, cwd=d, env=env or self.env, stdout=out, stderr=subprocess.STDOUT)

    def drive(self, d, *args, of=None):
        path = os.path.join(d, "drive.txt")
        with open(path, "wb") as f:
            code = self.start(d, os.path.join(WORK, "drive.exe"), *args, out=f, env={**self.env, "DRIVE_PID": str(of.pid) if of else "0"}).wait(timeout=200)
        return open(path, encoding="utf-8", errors="replace").read(), code

    def window(self, d, seconds):
        p = self.start(d, os.path.join(d, "mkgp2-launcher.exe"))
        try:
            self.drive(d, "gfx.log", str(seconds), of=p)
            code = p.wait(timeout=10)
            end = ""
        except subprocess.TimeoutExpired:
            code, end = None, "FAIL no end"
        finally:
            if p.poll() is None:
                p.kill()
        return open(os.path.join(d, "drive.txt"), encoding="utf-8", errors="replace").read() + end, code

    def run(self, d, seconds=10):
        log = os.path.join(d, "gfx.log")
        p = self.start(d, os.path.join(d, "mkgp2-launcher.exe"), "--run")
        for _ in range(int(seconds * 10)):
            if p.poll() == 0 and os.path.exists(log) and "\nend" in "\n" + open(log, encoding="utf-8", errors="replace").read():
                return open(log, encoding="utf-8", errors="replace").read()
            text, code = self.drive(d, of=p) if p.poll() is None else ("", 1)
            if code == 0 and p.wait(timeout=10) == 1:
                return "message: " + " ".join(text.split())
            time.sleep(0.1)
        p.kill()
        return "FAIL neither the game nor a message " + text

    def end(self):
        pass


def real(dist):
    """The built game, started by its settings program."""
    wine = Here(0)
    d = folder("real", None)
    for n in os.listdir(dist):
        if n.lower().endswith((".dll", ".exe")) or n in ("mkgp2-files.txt", "initial_pipeline_cache.db"):
            shutil.copy(os.path.join(dist, n), d)
    with open(os.path.join(d, "mkgp2-pc.ini"), "wb") as f:
        f.write(u16(f"[settings]\niso={disc_of(d, 'real')}\n[env]\nMKGP2PC_SELFTEST=1\nMKGP2PC_NO_SUPERVISOR=1\n"))
    began = time.monotonic()
    out, code = wine.window(d, 0)
    log = open(os.path.join(d, "gfx.log"), encoding="utf-8", errors="replace").read() if os.path.exists(os.path.join(d, "gfx.log")) else ""
    good = "selftest: PASS" in log and "exit code 0" in log and out.rstrip().endswith("OK") and code == 0
    print(f"the built game in {os.path.relpath(d, WORK)}: " + (f"PASS, started, ended and logged in {time.monotonic() - began:.0f} s" if good else
          f"FAILED, exit code {code}\n  log:\n    " + "\n    ".join(log.splitlines()[-25:]) + "\n  window:\n    " + "\n    ".join(out.splitlines()[-10:])), flush=True)
    return good


class Wine:
    """One screen and one Wine folder; the copies in it run one after the other."""
    def __init__(self, number):
        self.display = f":{470 + number}"
        self.x = subprocess.Popen(["Xvfb", self.display, "-screen", "0", "1024x768x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        prefix = os.path.join(WORK, f"wine{number}")
        # wine_nogfx.sh passes the screen on only for the graphics program
        self.env = {**{k: v for k, v in os.environ.items() if not k.startswith("MKGP2")}, "DISPLAY": self.display,
                    "XAUTHORITY": "", "MKGP2PC_WINE_GFX": "1", "MKGP2PC_WINE_PREFIX": prefix, **NO_DISC_CHECK}
        time.sleep(1)
        self.start(WORK, os.path.join(WORK, "standin.exe")).wait()   # makes the Wine folder

    def start(self, d, *args, out=subprocess.DEVNULL):
        return subprocess.Popen([WINE, *args], cwd=d, env=self.env, stdout=out, stderr=subprocess.STDOUT)

    def drive(self, d, *args):
        """drive.exe: (what it printed, its exit code). Into a file: Wine's own
        programs, started with the first one, would keep a pipe open."""
        path = os.path.join(d, "drive.txt")
        with open(path, "wb") as f:
            code = self.start(d, os.path.join(WORK, "drive.exe"), *args, out=f).wait(timeout=200)
        return open(path, encoding="utf-8", errors="replace").read(), code

    def window(self, d, seconds):
        """The launcher's window worked by drive.exe: (what it printed, the launcher's exit code)"""
        p = self.start(d, os.path.join(d, "mkgp2-launcher.exe"))
        try:
            out = self.drive(d, "gfx.log", str(seconds))[0]
            code = p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            out, code = "FAIL no end", None
        finally:
            if p.poll() is None:
                p.kill()
        return out, code

    def run(self, d):
        """--run: the log of the game, or "message: ..." when only that came up."""
        log = os.path.join(d, "gfx.log")
        p = self.start(d, os.path.join(d, "mkgp2-launcher.exe"), "--run")
        for _ in range(100):
            if os.path.exists(log) and "\nend" in "\n" + open(log, errors="replace").read():
                p.wait(timeout=10)
                return open(log, encoding="utf-8", errors="replace").read()
            text, code = self.drive(d)
            if code == 0 and p.wait(timeout=10) == 1:
                return "message: " + " ".join(text.split())
            time.sleep(0.1)
        p.kill()
        return "FAIL neither the game nor a message"

    def end(self):
        subprocess.run(["wineserver", "-k"], env={"PATH": "/usr/bin:/bin", "WINEPREFIX": self.env["MKGP2PC_WINE_PREFIX"]}, stderr=subprocess.DEVNULL)
        self.x.kill()
        self.x.wait()


def variables(lines):
    return dict(line.split("=", 1) for line in lines if line.startswith("MKGP2") and "=" in line)


def controls(wine):
    d = folder("controls", u16("[settings]\niso=disc.iso\n"))
    out, code = wine.window(d, 150)
    rows, first, before = [], None, {}
    for part in out.split("== ")[1:]:
        lines = part.splitlines()
        now = variables(lines)
        if first is None:
            first = before = now
        if now and "text 1" not in lines[0]:
            STARTS.setdefault(" ".join(f"{k[8:]}={v}" for k, v in sorted(now.items()) if first.get(k) != v) or "as it comes", now)
        change = [f"{k}={now[k][:40]}" if k in now else f"no {k}" for k in sorted(set(now) | set(before)) if now.get(k) != before.get(k)]
        rows.append(f"{lines[0]}: " + (", ".join(change) or "nothing") + "".join("; " + l.strip() for l in lines if "window:" in l))
        before = now
    again, _ = wine.window(d, 0)
    same = variables(again.splitlines()) == before
    good = out.rstrip().endswith("OK") and code == 0 and same
    text = f"controls: {'PASS' if good else 'FAILED'}, {len(rows)} starts, exit code {code}, the file gives the same start again: {same}"
    if not good:
        text += "\n  " + "\n  ".join(out.splitlines()[-5:])
    return good, text, rows


def bad(wine, name):
    d = folder(name, BAD.get(name))
    if name in PLACES:
        with open(os.path.join(d, "mkgp2-pc.ini"), "wb") as f:
            f.write(u16(f"[settings]\niso={disc_of(d, name)}\n"))
    log = wine.run(d)
    got = variables(log.splitlines())
    for _ in range(50):   # the stand-in may still be closing it (Windows)
        try:
            if os.path.exists(os.path.join(d, "gfx.log")):
                os.remove(os.path.join(d, "gfx.log"))
            break
        except PermissionError:
            time.sleep(0.1)
    out, code = wine.window(d, 0)
    if got:
        STARTS[name] = got
    if name == "close_after" and "closed" not in out:
        out += " the window stayed FAIL"
    if name in PLACES and got.get("MKGP2_ISO") != disc_of(d, name):
        out += " another disc image FAIL"
    good = "FAIL" not in log and out.rstrip().endswith("OK") and code == 0
    return good, f"{name}: {'PASS' if good else 'FAILED'}; " + (log if log.startswith("message") else ", ".join(
        f"{k[6:]}={v[:30]}" for k, v in sorted(got.items()))) + ("" if good else f" | {log[:200]} | window: {out[-300:]} exit code {code}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--only", help="names of BAD, or controls")
    ap.add_argument("--out", help="write what each control changed into this file")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--iso")
    ap.add_argument("--real", help="a folder with the built game (Windows only)")
    ap.add_argument("--game", help="the game's executable")
    ap.add_argument("--starts", help="only 3, with the build/launcher_check/starts.json of an earlier run")
    ap.add_argument("--limit", type=float, default=300, help="seconds for one start of the game")
    args = ap.parse_args()
    names = args.only.split(",") if args.only else ["controls", *BAD, *PLACES, *DISCS, *FILES, "dll_missing"]
    if args.starts:
        names = []
    else:
        build()

    def lane(n):
        wine = Here(n) if WINDOWS else Wine(n)
        out = []
        try:
            for name in ([x for x in names if x == "controls"] if n == 0 else [x for x in names if x != "controls"][n - 1::max(1, args.jobs - 1)]):
                if name == "controls":
                    good, text, rows = controls(wine)
                    if args.out:
                        with open(args.out, "w") as f:
                            f.write("\n".join(rows) + "\n")
                elif name in DISCS:
                    good, text = disc_case(wine, name)
                elif name in FILES:
                    good, text = files_case(wine, name)
                elif name == "dll_missing":
                    good, text = dll_case(wine, name)
                else:
                    good, text = bad(wine, name)
                print(text, flush=True)
                out.append(good)
        finally:
            wine.end()
        return out

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = [g for r in pool.map(lane, range(max(2, args.jobs))) for g in r] if names else []
    if args.real:
        results.append(real(args.real))
    if args.game:
        if args.starts:
            STARTS.update(json.load(open(args.starts)))
        else:
            with open(os.path.join(WORK, "starts.json"), "w") as f:
                json.dump(STARTS, f)
        once = {}
        for name, env in STARTS.items():
            once.setdefault(json.dumps(env, sort_keys=True), (name, env))
        lanes = [list(once.values())[n::args.jobs] for n in range(args.jobs)]
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            results += [g for r in pool.map(lambda n: [game(args, name, env, n) for name, env in lanes[n]], range(args.jobs)) for g in r]
    print(f"{sum(results)} of {len(results)} passed")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
