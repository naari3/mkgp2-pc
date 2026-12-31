#!/usr/bin/env python3
"""The console's sound against this version's, sample by sample.

    python3 port/tools/sound_check.py --iso THE.iso             # about a minute
    python3 port/tools/sound_check.py --iso THE.iso --effects   # each of the 488 effects too, 4 minutes
    python3 port/tools/sound_check.py --iso THE.iso --library   # without port/gfx/sound_console.c

port/tests/audio/console_sound.c gives the same calls to the MusyX in
main.dol, run in the PowerPC interpreter with the sound DSP's own program in
port/tests/audio/dsp.c, and to the library the game is linked with. What is
known to differ and why: docs/port/census.md section 99. The sound data, the
DSP's program and everything played stay in build/sound_check.

Needs clang for 32-bit x86, numpy, and build/musyx32/libmusyxRD.a (a 32-bit
build of port/extern/musyx, docs/port/build.md).
"""
import argparse
import os
import random
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from byte_order_census import disc_files  # noqa: E402
from gekko_math_check import read_dol  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK = os.path.join(ROOT, "build", "sound_check")
TESTS = os.path.join(ROOT, "port", "tests", "audio")
CYCLE = 160  # samples in 5 ms
LOUD = 60  # a long effect that starts at full volume
ENGINE, GRIP, DRIFT = 0x50, 0x51, 0x52  # include/game/SoundIds.h


def sound_defs():
    """(effect, volume) of each entry of g_soundDefs."""
    text = open(os.path.join(ROOT, "src/game/clsound/ClSound.cpp")).read()
    body = re.search(r"g_soundDefs\[CLSOUND_DEFS\] = \{(.*?)\n\};", text, re.S).group(1)
    rows = [r.split(",") for r in re.findall(r"\{\s*([^{}]*?)\s*\}", body)]
    return [(int(r[0], 0), int(r[5], 0)) for r in rows]


def extract(iso):
    read_dol(iso, os.path.join(WORK, "main.dol"))
    with open(iso, "rb") as f:
        for path, off, size in disc_files(iso):
            name = os.path.basename(path)
            if name.startswith("sounddata."):
                f.seek(off)
                open(os.path.join(WORK, name), "wb").write(f.read(size))
            elif name in ("bgm01_demoL.dsp", "bgm01_demoR.dsp"):
                f.seek(off)
                d = f.read(0x60 + 4 * 0x35A0)  # the stream's four buffers
                open(os.path.join(WORK, "music_" + name[-5]), "wb").write(d[0x1C:0x3C] + d[0x60:])


def build(library):
    cc = ["clang", "-m32", "-O2", "-msse2", "-mfpmath=sse", "-mstackrealign", "-ffp-contract=off", "-frounding-math",
          "-Wall", "-Wno-unused-function", "-Wno-unknown-pragmas"]
    exe = os.path.join(WORK, "console_sound")
    subprocess.check_call(cc + [os.path.join(TESTS, "console_sound.c"), os.path.join(TESTS, "dsp.c"),
                                os.path.join(ROOT, "port/gfx/sound_console.c"), library,
                                "-Wl,--wrap=sndSetAuxProcessingCallbacks", "-lm", "-lpthread", "-o", exe])
    return exe


def sweep(effect, volume, control, values, cycles=2, wide=False):
    out = ["run 2", "fx 0 %d %d 255" % (effect, volume), "run 5"]
    for v in values:
        out += ["%s 0 %d %d" % ("ctrl14" if wide else "ctrl", control, v), "run %d" % cycles]
    return out


def together(defs, seed, count, streams):
    """As many effects at once as the game has slots for (32), over the music."""
    rnd = random.Random(seed)
    out = ["run 2"]
    for k in range(streams):
        out.append("stream %d 44100 100 %d %s/music_%s" % (60 + k, 127 * (k & 1), WORK, "LR"[k & 1]))
    for i in range(count):
        out += ["fx %d %d 100 255" % (i, defs[rnd.randrange(5, len(defs))][0]), "ctrl %d 91 127" % i,
                "ctrl %d 10 %d" % (i, rnd.randrange(128)), "ctrl14 %d 128 %d" % (i, rnd.randrange(0x2000, 0x3F80))]
        if i % 8 == 7:
            out.append("run 4")
    return out + ["run 100"]


def scripts(defs):
    s = {
        "one effect": ["run 2", "fx 0 %d 127 255" % LOUD, "run 100"],
        "reverb and its tail": ["run 2", "fx 0 %d 127 255" % LOUD, "ctrl 0 91 127", "run 40", "off 0", "run 300"],
        "every volume": sweep(LOUD, 127, 7, range(127, -1, -1)),
        "every pan": sweep(LOUD, 127, 10, range(128)),
        "every front to back": sweep(LOUD, 127, 0x83, range(128)),
    }
    for name, k in (("engine", ENGINE), ("grip", GRIP), ("drift", DRIFT)):
        s[name + ", every pitch"] = sweep(*defs[k], 0x80, range(0x2000, 0x3F81, 64), 2, True)
        s[name + ", playback speed"] = sweep(*defs[k], 0x84, range(0x1000, 0x3000, 256), 4, True)
    music = ["stream 0 44100 100 0 %s/music_L" % WORK, "stream 1 44100 100 127 %s/music_R" % WORK]
    s["music"] = ["run 2"] + music + ["run 200"]
    s["music, fading"] = ["run 2"] + music + ["run 50"] + [
        x for v in range(100, -1, -2) for x in ("smix 0 %d 0" % v, "smix 1 %d 127" % v, "run 3")]
    for seed in range(4):
        s["32 effects, 4 streams, reverb (%d)" % seed] = together(defs, seed, 32, 4)
    return s


BANDS = ((0, 1000), (1000, 4000), (4000, 8000), (8000, 16000))


def compare(exe, name, lines, library_alone):
    base = os.path.join(WORK, re.sub(r"\W+", "_", name))
    with open(base + ".txt", "w") as f:
        f.write("\n".join(lines) + "\n")
    env = dict(os.environ, **({"LIBRARY_ALONE": "1"} if library_alone else {}))
    r = subprocess.run([exe, os.path.join(WORK, "main.dol"), WORK, base + ".txt", base + ".console", base + ".pc"],
                       capture_output=True, text=True, env=env)
    said = (r.stdout + r.stderr).strip()
    console, pc = (np.fromfile(base + e, "<i2").reshape(-1, 2).astype(float) for e in (".console", ".pc"))
    if r.returncode or len(console) != len(pc) or not len(console):
        return name, False, "did not run: %s" % said[-300:]
    rms = np.sqrt((console ** 2).mean())
    off = np.abs(console - pc)
    error = np.sqrt((off ** 2).mean())
    a, b = (np.abs(np.fft.rfft(x.sum(1))) ** 2 for x in (console, pc))
    freq = np.fft.rfftfreq(len(console), 1 / 32000)
    bands = " ".join("%+.2f" % (10 * np.log10((b[s].sum() + 1) / (a[s].sum() + 1)))
                     for s in ((freq >= lo) & (freq < hi) for lo, hi in BANDS))
    for e in (".console", ".pc"):
        os.remove(base + e)
    # what is known: volume steps, and the last two samples of a sound that ends
    good = rms > 0 and error <= max(3, rms * (0.02 if name.startswith("effect ") else 0.01)) and not said
    return name, good, "level %7.1f  difference %6.2f (%.2f %%), at most %5d  bands %s dB %s" % (
        rms, error, 100 * error / max(rms, 1e-9), off.max(), bands, said)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--effects", action="store_true", help="each effect of the sound table alone, with reverb")
    ap.add_argument("--library", action="store_true", help="the library alone, without port/gfx/sound_console.c")
    ap.add_argument("--only", default="", help="regular expression on the names")
    ap.add_argument("--musyx", default=os.path.join(ROOT, "build/musyx32/libmusyxRD.a"))
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    args = ap.parse_args()
    if not os.path.exists(args.musyx):
        sys.exit("%s is missing: docs/port/build.md" % args.musyx)
    os.makedirs(WORK, exist_ok=True)
    extract(args.iso)
    exe = build(args.musyx)
    defs = sound_defs()
    todo = scripts(defs)
    if args.effects:
        for e in sorted({d[0] for d in defs}):
            todo["effect %d" % e] = ["run 2", "fx 0 %d 127 255" % e, "ctrl 0 91 127", "run 200", "off 0", "run 60"]
    todo = {k: v for k, v in todo.items() if re.search(args.only, k)}
    print("bands: this version against the console, %s Hz" % ", ".join("%d-%d" % b for b in BANDS))
    bad = quiet = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        for name, good, text in pool.map(lambda kv: compare(exe, *kv, args.library), todo.items()):
            bad += not good
            if good and name.startswith("effect "):
                quiet += 1
                continue
            print("%-4s %-38s %s" % ("ok" if good else "BAD", name, text), flush=True)
    if quiet:
        print("ok   %d effects one by one" % quiet)
    print("sound_check: %s" % ("%d of %d differ" % (bad, len(todo)) if bad else "%d sounds, the console's" % len(todo)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
