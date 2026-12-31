#!/usr/bin/env python3
"""Sound and controllers on Windows, with and without a device.

    python port\\tools\\device_check.py --sdl FOLDER_WITH_SDL3_HEADERS_AND_LIBRARIES [...]
    python3 port/tools/device_check.py --wine --sdl SDL3-devel-*-mingw/i686-w64-mingw32

Builds port/gfx/audio_musyx.c with a tone in place of the game's sound
(port/tests/audio/plug.c) and port/gfx/input_pad.c with SDL's test
controllers (port/tests/pad/plug.c), and runs them with SDL's Windows code.
No disc image and nothing of the game's. --sdl may be given several times;
the folders are searched for include/SDL3, an import library and SDL3.dll.
About 10 s. CI's Windows has no sound device and no controller, so there
this shows that the game goes on without them; a PC that has them shows
that they work.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import win_toolchain as tc  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))


def look(folders, wanted):
    for top in folders:
        for base, dirs, names in os.walk(top):
            if wanted(base, names):
                return base
    raise SystemExit("not found below " + ", ".join(folders))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--sdl", action="append", required=True)
    ap.add_argument("--wine", action="store_true")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "device_check"))
    args = ap.parse_args()
    work = os.path.abspath(args.work)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    include = os.path.dirname(look(args.sdl, lambda b, n: os.path.basename(b) == "SDL3" and "SDL_audio.h" in n))
    lib = look(args.sdl, lambda b, n: "libSDL3.dll.a" in n)
    shutil.copy(os.path.join(look(args.sdl, lambda b, n: "SDL3.dll" in n), "SDL3.dll"), work)
    for name, source, more in (("sound", "audio_musyx.c", ["-Wl,--wrap=SDL_OpenAudioDeviceStream"]), ("pads", "input_pad.c", [])):
        subprocess.check_call([tc.tool("gcc"), "-w", "-O1", "-msse2", "-I" + include, "-I" + os.path.join(ROOT, "port", "platform", "include"),
                               os.path.join(ROOT, "port", "tests", {"sound": "audio", "pads": "pad"}[name], "plug.c"),
                               os.path.join(ROOT, "port", "gfx", source), os.path.join(lib, "libSDL3.dll.a"), *more, "-static", "-o",
                               os.path.join(work, name + ".exe")])
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MKGP2", "SDL_"))}
    first = []
    if args.wine:
        first = ["wine"]
        env = {k: v for k, v in env.items() if k in ("PATH", "HOME")}  # (Wine 9 dies with a large environment)
        env.update(WINEDEBUG="-all", WINEPREFIX=os.path.join(work, "wine"), WINEDLLOVERRIDES="mscoree,mshtml=")
        subprocess.call(["wine", "wineboot", "-i"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def run(name, exe, arguments, more):
        log = os.path.join(work, name + ".log")
        try:
            with open(log, "wb") as f:
                code = subprocess.run(first + [os.path.join(work, exe + ".exe")] + arguments, cwd=work, env={**env, **more},
                                      stdout=f, stderr=subprocess.STDOUT, timeout=60).returncode
        except subprocess.TimeoutExpired:
            code = "none, still running"
        return code, open(log, encoding="utf-8", errors="replace").read()

    def pulled(text):
        """samples asked for in each whole second but the first"""
        return [int(n) for n in re.findall(r"pulled (\d+)", text)][1:]

    def sound(text):  # whatever this computer has
        p = pulled(text)
        if "runs silent" in text or "no audio subsystem" in text:
            return len(p) >= 5 and not any(p)
        return len(p) >= 5 and min(p) > 28000 and max(p) < 36000

    runs = {
        "sound with this computer's devices": ("sound", ["8", "now"], {}, sound),
        "sound on a device that is always there": ("sound", ["8", "now"], {"SDL_AUDIO_DRIVER": "dummy"},
                                                   lambda t: len(pulled(t)) >= 5 and min(pulled(t)) > 28000 and max(pulled(t)) < 36000),
        "sound without any driver": ("sound", ["4", "now"], {"SDL_AUDIO_DRIVER": "none such"}, lambda t: "runs silent" in t and "end" in t),
        "controllers pulled out and put back": ("pads", [], {"MKGP2PC_PAD_TEST": "wheel,gamepad", "MKGP2PC_PAD": "item=b0"}, lambda t: "PASS" in t),
        "this computer's controllers": ("pads", ["none"], {}, lambda t: "PASS" in t),
    }
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(len(runs)) as pool:
        for (name, (_, _, _, good)), (code, text) in zip(runs.items(), pool.map(
                lambda x: run(x[0].replace(" ", "_").replace("'", ""), *x[1][:3]), runs.items())):
            ok = code == 0 and good(text)
            failed += not ok
            lines = [l for l in text.splitlines() if l.strip()]
            print(("ok    " if ok else "FAIL  ") + name + ("" if ok else f": exit code {code}"))
            for l in lines if not ok else [l for l in lines if l.startswith(("driver", "audio:", "pulled")) or "controllers," in l][:5]:
                print("        " + l)
    print("FAILED: %d" % failed if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
