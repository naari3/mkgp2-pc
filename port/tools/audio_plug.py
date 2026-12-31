#!/usr/bin/env python3
"""Playback devices coming and going (docs/port/interruptions.md), Linux.

    python3 port/tools/audio_plug.py --sdl SDL_BUILD_FOLDER --include SDL_SOURCE/include

Builds port/gfx/audio_musyx.c with a tone in place of the game's sound
(port/tests/audio/plug.c) and runs it against a PulseAudio server of its own
whose sinks are plugged in and pulled out: none can be opened at the start,
the first one comes, another becomes the default, that one goes, the next
goes too, one comes back. After each the tone has to come out of the device that should play,
and the sound has to be asked for in time throughout (32,000 a second), as
the music counts on it. No disc image and nothing of the game's.

Needs pulseaudio, pulseaudio-utils and a 64-bit static SDL 3 with its
PulseAudio driver (the port's own is 32-bit and has none):
    cmake -S SDL_SOURCE -B SDL_BUILD_FOLDER -G Ninja -DSDL_STATIC=ON -DSDL_SHARED=OFF \\
        -DSDL_VIDEO=OFF -DSDL_GPU=OFF -DSDL_RENDER=OFF -DSDL_CAMERA=OFF -DSDL_UNIX_CONSOLE_BUILD=ON
"""
import argparse
import array
import os
import re
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--sdl", required=True)
    ap.add_argument("--include", required=True)
    args = ap.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory() as work:
        exe, sock = os.path.join(work, "plug"), os.path.join(work, "p.sock")
        subprocess.run(["cc", "-w", "-I", args.include, "-I", os.path.join(ROOT, "port/platform/include"),
                        os.path.join(ROOT, "port/tests/audio/plug.c"), os.path.join(ROOT, "port/gfx/audio_musyx.c"),
                        os.path.join(args.sdl, "libSDL3.a"), "-Wl,--wrap=SDL_OpenAudioDeviceStream", "-lm", "-ldl", "-lpthread", "-o", exe], check=True)
        env = dict(os.environ, HOME=work, XDG_RUNTIME_DIR=work, PULSE_SERVER="unix:" + sock, SDL_AUDIO_DRIVER="pulseaudio")
        env.pop("MKGP2PC_AUDIO_DUMP", None)

        def ctl(*a):
            return subprocess.run(["pactl", *a], env=env, capture_output=True, text=True).stdout.strip()

        def level(sink):
            r = subprocess.run(["timeout", "1.5", "parec", "-d", sink + ".monitor", "--rate=8000", "--channels=1", "--format=s16le"],
                               env=env, capture_output=True)
            a = array.array("h", r.stdout[:len(r.stdout) // 2 * 2])
            return max(map(abs, a), default=0)

        server = subprocess.Popen(["pulseaudio", "-n", "--exit-idle-time=-1", "--use-pid-file=no", "--disable-shm=yes",
                                   "-L", "module-native-protocol-unix auth-anonymous=1 socket=" + sock, "-L", "module-null-sink sink_name=z"],
                                  env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        log = os.path.join(work, "log.txt")
        try:
            time.sleep(1.5)
            with open(log, "wb") as f:
                game = subprocess.Popen([exe, "26"], env=env, stdout=f, stderr=subprocess.STDOUT)

            def want(what, ok):
                nonlocal failed
                failed += not ok
                print("ok   " if ok else "FAIL ", what)

            def said(text):
                return text in open(log, errors="replace").read()

            time.sleep(3.5)
            want("no device at the start: the log says so, the program goes on", said("runs silent until") and game.poll() is None)
            a = ctl("load-module", "module-null-sink", "sink_name=a")
            ctl("set-default-sink", "a")
            time.sleep(1.5)
            want("the first device comes: it plays", level("a") > 300 and said("there is a playback device now"))
            b = ctl("load-module", "module-null-sink", "sink_name=b")
            ctl("set-default-sink", "b")
            time.sleep(1.5)
            want("another becomes the default: that one plays", level("b") > 300 and level("a") < 300)
            ctl("unload-module", b)
            time.sleep(1.5)
            want("it goes away: another one plays", max(level("a"), level("z")) > 300)
            ctl("unload-module", a)
            time.sleep(1.5)
            want("that one goes as well: the last one plays", level("z") > 300)
            ctl("load-module", "module-null-sink", "sink_name=c")
            ctl("set-default-sink", "c")
            time.sleep(1.5)
            want("one comes back: it plays", level("c") > 300)
            game.wait(60)
            pulled = [int(n) for n in re.findall(r"pulled (\d+)", open(log).read())]
            first = next((i for i, n in enumerate(pulled) if n), len(pulled))
            want(f"asked for in time from the first device on ({min(pulled[first + 3:-1], default=0)} to {max(pulled[first + 1:], default=0)} a second)",
                 len(pulled) > first + 5 and min(pulled[first + 3:-1]) > 28000)
        finally:
            server.terminate()
            server.wait()
        if failed:
            print(open(log, errors="replace").read())
    print("FAILED: %d" % failed if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
