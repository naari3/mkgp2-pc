#!/usr/bin/env python3
"""The game against disc images that are not the one it is made for.

    python3 port/tools/disc_check.py --iso GAME.iso [--exe build/pc-census/mkgp2-nogfx] [--work DIR] [--only NAMES]

Makes the images from the right one, in --work (default build/disc_check,
outside git; they are the game's data and never go into the repository or
CI), and starts the no-graphics game on each:

  right            plays; the background pass finds the files as they should be
  cut              the first half of the image: refused, "途中で切れています"
  broken_file      0x4000 bytes of one file changed: plays, the background
                   pass says the files differ (and the window after a crash would)
  other_version    main.dol's head and the header's version byte changed: refused
  other_game       another game's file table (one name changed) and title: refused
  rvz, gcz, ciso, wia, wbfs   the first bytes of those formats: refused, "圧縮"
  wii              a Wii disc's header: refused
  noise, short, empty, missing: refused
  read_fails       the right image, whose reads fail for 6 s while the game
                   runs (MKGP2PC_DISC_FAULT): the game waits, says so and goes on

The checks themselves are port/launcher/disc_check.h; the settings program
runs the same ones before it starts the game (launcher_check.py, disc_*).
"""
import argparse, os, shutil, struct, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def make(iso, work):
    d = open(iso, "rb").read()
    fst_off, fst_len = struct.unpack(">II", d[0x424:0x42C])
    dol = struct.unpack(">I", d[0x420:0x424])[0]
    fst = d[fst_off:fst_off + fst_len]
    n = struct.unpack(">I", fst[8:12])[0]
    files = sorted((struct.unpack(">I", fst[i * 12 + 4:i * 12 + 8])[0], i) for i in range(1, n) if fst[i * 12] == 0)
    out = {}

    def put(name, data):
        path = os.path.join(work, name + ".iso")
        if not os.path.exists(path) or os.path.getsize(path) != len(data):
            with open(path, "wb") as f:
                f.write(data)
        out[name] = path

    out["right"] = os.path.abspath(iso)
    put("cut", d[:len(d) // 2])
    b = bytearray(d)
    at = files[len(files) // 2][0]
    for k in range(at, at + 0x4000):
        b[k] ^= 0x5A
    put("broken_file", bytes(b))
    b = bytearray(d)
    b[7] ^= 1
    b[dol + 0x90] ^= 0x20   # a section size in main.dol's head
    put("other_version", bytes(b))
    b = bytearray(d)
    b[0:6] = b"GXYZ01"
    b[0x20:0x60] = b"Another Game".ljust(0x40, b"\0")
    names = fst_off + n * 12
    b[names] ^= 0x01        # the first name of the file table
    put("other_game", bytes(b))
    put("rvz", b"RVZ\x01" + bytes(0x10000))
    put("wia", b"WIA\x01" + bytes(0x10000))
    put("gcz", bytes.fromhex("01c00bb1") + bytes(0x10000))
    put("ciso", b"CISO" + struct.pack("<I", 0x200000) + bytes(0x8000))
    put("wbfs", b"WBFS" + bytes(0x10000))
    b = bytearray(0x10000)
    b[0:6] = b"RMCJ01"
    b[0x18:0x1C] = bytes.fromhex("5d1c9ea3")
    put("wii", bytes(b))
    put("noise", bytes((i * 7919 + i // 13 * 31) & 255 for i in range(0x200000)))
    put("short", d[:0x100])
    put("empty", b"")
    out["missing"] = os.path.join(work, "missing.iso")
    out["read_fails"] = out["right"]
    return out


# name: (exit code, a line of the log that must be there)
EXPECT = {
    "right": (None, "disc: the files are those of the original image"),
    "cut": (2, "途中で切れています"),
    "broken_file": (None, "disc: the files differ from those of the original image"),
    "other_version": (2, "別の版"),
    "other_game": (2, "別のゲーム"),
    "rvz": (2, "（RVZ）"), "wia": (2, "（WIA）"), "gcz": (2, "（GCZ）"), "ciso": (2, "（CISO）"), "wbfs": (2, "（WBFS）"),
    "wii": (2, "Wii のディスクイメージ"),
    "noise": (2, "ディスクイメージではありません"),
    "short": (2, "短すぎます"),
    "empty": (2, "短すぎます"),
    "missing": (2, "開けません"),
    "read_fails": (None, "disc: the image can be read again"),
}


def run(exe, path, name, work, seconds):
    d = os.path.join(work, "run_" + name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    env = {k: v for k, v in os.environ.items() if not k.startswith("MKGP2")}
    env.update(MKGP2_ISO=path, MKGP2PC_NO_SUPERVISOR="1", SDL_AUDIO_DRIVER="dummy")
    flag = os.path.join(d, "fault")
    if name == "read_fails":
        env["MKGP2PC_DISC_FAULT"] = flag

        def fault():
            time.sleep(8)
            open(flag, "w").close()
            time.sleep(6)
            os.remove(flag)
        threading.Thread(target=fault, daemon=True).start()
    began = time.monotonic()
    with open(os.path.join(d, "log.txt"), "wb") as log:
        try:
            code = subprocess.run([exe], cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=seconds).returncode
        except subprocess.TimeoutExpired:
            code = None   # still playing
    took = time.monotonic() - began
    text = open(os.path.join(d, "log.txt"), encoding="utf-8", errors="replace").read()
    want_code, want_line = EXPECT[name]
    lines = [l for l in text.splitlines() if l.startswith("disc:")]
    good = code == want_code and want_line in text
    return good, f"{name:14} {'ok' if good else 'FAULT'}: exit {code if code is not None else 'none (still playing)'} after {took:.1f} s; " + \
        (" | ".join(lines)[:260] or text[-200:])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "disc_check"))
    ap.add_argument("--only")
    ap.add_argument("--seconds", type=float, default=25)
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    images = make(args.iso, args.work)
    names = args.only.split(",") if args.only else list(EXPECT)
    bad = 0
    for name in names:
        good, line = run(os.path.abspath(args.exe), images[name], name, args.work, args.seconds)
        print(time.strftime("%H:%M:%S"), line, flush=True)
        bad += not good
    print(f"{bad} case(s) with a fault")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
