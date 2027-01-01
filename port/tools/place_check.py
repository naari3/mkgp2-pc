#!/usr/bin/env python3
"""The settings program and the game in awkward places: a long path, a
read-only settings file, a folder nothing can be written to, a full disk,
a disk with little room, two starts at once.

    python3 port/tools/place_check.py                  # the settings program under Wine
    python3 port/tools/place_check.py --game build/pc-gfx/cmake/mkgp2-gfx --iso game.iso
                                                       # and the game itself in those places
    python port\\tools\\place_check.py                  # Windows (CI, windows_ci.py)

Like launcher_check.py, whose pieces it uses: the settings program's window
is worked by port/tests/launcher/drive.c and a stand-in takes the place of
mkgp2-gfx.exe. A read-only folder and a small disk take root on Linux (a
read-only bind mount, tmpfs) and an administrator on Windows (icacls, a
virtual disk); without them those cases are skipped and say so. With --game
the game itself runs in a long folder with Japanese and emoji, a read-only
folder and on a full disk: a dump (F9) and a setting of the menu saved
through the control port, and the log must say what was kept and what was
not. docs/port/launcher.md "Awkward places", docs/port/backup_memory.md.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import launcher_check as lc  # noqa: E402

WINDOWS = os.name == "nt"
# A folder of its own, so that it can run beside launcher_check.py (windows_ci.py).
WORK = lc.WORK = os.path.join(os.path.dirname(lc.WORK), "place_check")
GOOD = lc.u16("[settings]\niso=disc.iso\ncard=1\nwide=1\nscale=1.5\n")
MAX_PATH = 260
DEEPEST_FILE = 80  # port/launcher/launcher.c
WIDEST = MAX_PATH - 1 - DEEPEST_FILE  # the longest folder the settings program takes, with its last backslash


def win_len(path):
    """Length of the folder as Windows sees it, in UTF-16 units, with the last backslash."""
    p = path if WINDOWS else "Z:" + path.replace("/", "\\")
    return len(p.encode("utf-16-le", "surrogatepass")) // 2 + 1


def long_folder(name, length):
    """A folder under WORK/name whose Windows path has `length` characters."""
    base = os.path.join(WORK, name)
    parts, d = [], base
    piece = "長い フォルダ 😀 é"
    while win_len(d) < length - 24:
        d = os.path.join(d, piece)
    d += os.sep + "x" * (length - win_len(d) - 1)
    return d


def place(name, ini=GOOD, where=None):
    """The settings program and the stand-in in a folder of their own."""
    d = where or os.path.join(WORK, name)
    if os.path.exists(d):
        shutil.rmtree(d, ignore_errors=True)
    tmp = lc.folder(name + "_tmp", ini)
    os.makedirs(os.path.dirname(d), exist_ok=True)
    if where is not None and os.path.isdir(where):
        for n in os.listdir(tmp):
            shutil.move(os.path.join(tmp, n), d)
        os.rmdir(tmp)
    else:
        shutil.move(tmp, d)
    return d


def ini_bytes(d):
    p = os.path.join(d, "mkgp2-pc.ini")
    return open(p, "rb").read() if os.path.exists(p) else None


def started(out):
    return "\nend" in "\n" + out and "exit code 0" in out


class Mount:
    """A read-only bind mount or a tmpfs on Linux (root); on Windows a folder
    closed by icacls or a small virtual disk (administrator). .ok: made."""
    def __init__(self, kind, d, size_kb=0):
        self.kind, self.d, self.ok, self.why = kind, d, False, ""
        if WINDOWS:
            if kind == "ro":
                r = subprocess.run(["icacls", d, "/deny", "*S-1-1-0:(WD,AD,DC)"], capture_output=True, text=True, errors="replace")
                self.ok, self.why = r.returncode == 0, r.stdout + r.stderr
            else:
                import windows_ci
                self.disk = windows_ci.SmallDisk()
                self.ok = self.disk.ok
                if self.ok:
                    self.d = self.disk.at
            return
        if os.geteuid() != 0:
            self.why = "not root"
            return
        os.makedirs(d, exist_ok=True)
        if kind == "ro":
            r = subprocess.run(f"mount --bind '{d}' '{d}' && mount -o remount,ro,bind '{d}'", shell=True, capture_output=True, text=True)
        else:
            r = subprocess.run(["mount", "-t", "tmpfs", "-o", f"size={size_kb}k", "tmpfs", d], capture_output=True, text=True)
        self.ok, self.why = r.returncode == 0, r.stderr.strip()

    def fill(self, leave_kb):
        """Leaves about `leave_kb` free."""
        st = shutil.disk_usage(self.d)
        with open(os.path.join(self.d, "filler"), "wb") as f:
            left = max(0, st.free - leave_kb * 1024)
            while left > 0:
                n = min(left, 1 << 20)
                f.write(b"\0" * n)
                left -= n

    def end(self):
        if not self.ok:
            return
        if WINDOWS:
            if self.kind == "ro":
                # On the folder only (no new files, no deleting): denied on the files
                # too, or "W" with its SYNCHRONIZE, nothing in it could be started.
                subprocess.run(["icacls", self.d, "/remove:d", "*S-1-1-0"], capture_output=True)
            else:
                self.disk.end()
        else:
            if subprocess.run(["umount", self.d], capture_output=True).returncode != 0:
                subprocess.run(["umount", "-l", self.d], capture_output=True)   # still busy: let go once free


def window_out(w, d):
    """w.window for a folder where drive.exe cannot leave its drive.txt: it
    writes it beside the folder and is read from there."""
    if WINDOWS:
        p = w.start(d, os.path.join(d, "mkgp2-launcher.exe"))
        path = os.path.join(WORK, os.path.basename(d) + "_drive.txt")
        with open(path, "wb") as f:
            w.start(d, os.path.join(lc.WORK, "drive.exe"), "gfx.log", "0", out=f,
                    env={**w.env, "DRIVE_PID": str(p.pid)}).wait(timeout=200)
    else:
        p = w.start(d, os.path.join(d, "mkgp2-launcher.exe"))
        path = os.path.join(WORK, os.path.basename(d) + "_drive.txt")
        with open(path, "wb") as f:
            w.start(d, os.path.join(lc.WORK, "drive.exe"), "gfx.log", "0", out=f).wait(timeout=200)
    try:
        code = p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
        code = None
    return open(path, encoding="utf-8", errors="replace").read(), code


def check(results, name, good, detail):
    results.append(good)
    print(f"{name}: {'PASS' if good else 'FAILED'}; " + " ".join(detail.split())[:600], flush=True)


def launcher_cases(w, results):
    # A folder just short enough, with Japanese, emoji and spaces: starts, settings saved.
    d = place("long_ok", where=long_folder("long_ok", WIDEST))
    out, code = w.window(d, 0)
    ini = ini_bytes(d) or b""
    check(results, f"long_ok ({win_len(d)} characters)", started(out) and b"s\0c\0a\0l\0e\0=\0001\0.\0005\0" in ini and
          "link_mode".encode("utf-16-le") in ini and not os.path.exists(os.path.join(d, "mkgp2-pc.ini.new")), out[-300:])

    # One character more: refused, with the reason.
    d = place("long_refused", where=long_folder("long_refused", WIDEST + 1))
    out = w.run(d)
    check(results, f"long_refused ({win_len(d)} characters)", "長すぎます" in out and not os.path.exists(os.path.join(d, "gfx.log")), out[-300:])

    # A read-only settings file: not started, the file as it was, the reason.
    d = place("ini_read_only")
    p = os.path.join(d, "mkgp2-pc.ini")
    if WINDOWS:
        subprocess.run(["attrib", "+R", p], check=True)
    else:
        os.chmod(p, 0o444)
    out, code = w.window(d, 0)
    check(results, "ini_read_only", "読み取り専用" in out and not started(out) and ini_bytes(d) == GOOD, out[-300:])
    if WINDOWS:
        subprocess.run(["attrib", "-R", p])
    else:
        os.chmod(p, 0o644)

    # A folder nothing can be written into.
    d = place("folder_read_only")
    m = Mount("ro", d)
    if not m.ok:
        print(f"folder_read_only: skipped ({m.why})", flush=True)
    else:
        try:
            out, code = window_out(w, d)
            check(results, "folder_read_only", "書き込めない" in out and not started(out) and ini_bytes(d) == GOOD, out[-300:])
        finally:
            m.end()

    # A full disk: the settings as they were, the reason.
    d = os.path.join(WORK, "disk_full")
    shutil.rmtree(d, ignore_errors=True)
    m = Mount("disk", d, 4096)
    if not m.ok:
        print(f"disk_full: skipped ({m.why})", flush=True)
    else:
        try:
            place("disk_full", where=m.d)
            m.fill(0)
            before = ini_bytes(m.d)
            out, code = window_out(w, m.d)
            same, left = ini_bytes(m.d) == before, os.path.exists(os.path.join(m.d, "mkgp2-pc.ini.new"))
            check(results, "disk_full", "空きがありません" in out and not started(out) and same and not left,
                  f"settings file as it was: {same}, .new left: {left}; " + out[-300:])
            # Some room, under 64 MB: saved, then asked; "no" keeps the game from starting.
            os.remove(os.path.join(m.d, "filler"))
            m.fill(1024)
            out, code = window_out(w, m.d)
            check(results, "disk_low", "空きが少なくなっています" in out and not started(out) and "link_mode".encode("utf-16-le") in (ini_bytes(m.d) or b""),
                  out[-300:])
        finally:
            m.end()

    # Two starts at once from one folder: both run, each with a log of its own.
    # Wine does not keep a file that a started program inherited from being
    # opened again, so the second start empties the first one's log there.
    if not WINDOWS:
        print("two_at_once: skipped (Wine lets the second start take gfx.log; Windows only)", flush=True)
        return
    d = place("two_at_once")
    w.env["STANDIN_SLEEP"] = "4000"
    try:
        a = w.start(d, os.path.join(d, "mkgp2-launcher.exe"), "--run")
        time.sleep(1.5)
        b = w.start(d, os.path.join(d, "mkgp2-launcher.exe"), "--run")
        a.wait(timeout=60)
        b.wait(timeout=60)
        time.sleep(5)
    finally:
        w.env.pop("STANDIN_SLEEP")
    logs = [os.path.join(d, n) for n in ("gfx.log", "gfx.2.log")]
    texts = [open(p, encoding="utf-8", errors="replace").read() if os.path.exists(p) else "" for p in logs]
    check(results, "two_at_once", all("\nend" in "\n" + t for t in texts), " | ".join(t[-80:] for t in texts))


def game_case(args, name, d, expect, port):
    """The game in `d`: a dump at retrace 300, the menu's setting `wide`
    saved through the control port, the log checked for each of `expect`."""
    env = {k: v for k, v in os.environ.items() if not k.startswith("MKGP2") or k in ("MKGP2PC_MSVCP",)}
    env.update(MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_INI="mkgp2-pc.ini", MKGP2PC_CONTROL=str(port), SDL_AUDIO_DRIVER="dummy",
               MKGP2PC_SCRIPT="300 dump; 1500 quit", MKGP2PC_ALLOW_CPU="1")
    if not WINDOWS:
        env.setdefault("MKGP2PC_BACKEND", "vulkan")
    log = os.path.join(WORK, f"game_{name}.log")
    cmd = [os.path.abspath(args.game)]
    if not WINDOWS and "DISPLAY" not in env:
        cmd = ["xvfb-run", "-a", "-s", "-screen 0 1280x960x24"] + cmd
    with open(log, "w") as f:
        p = subprocess.Popen(cmd, cwd=d, env=env, stdout=f, stderr=subprocess.STDOUT)
        ctl = [sys.executable, os.path.join(HERE, "mkgp2ctl.py"), "-p", str(port)]
        for _ in range(120):
            time.sleep(1)
            if subprocess.run(ctl + ["status"], capture_output=True).returncode == 0 or p.poll() is not None:
                break
        time.sleep(8)
        r = subprocess.run(ctl + ["scratch"], capture_output=True, text=True).stdout
        at = next((int(t, 16) for t in r.split() if t.startswith("0x")), None)
        if at is not None:   # "wide" and a zero, then mkgp2pc_settings_save_int("wide", 1)
            subprocess.run(ctl + [f"w32 {at} 0x65646977", f"w32 {at + 4} 0", "call mkgp2pc_settings_save_int v @0 1"], capture_output=True)
        try:
            code = p.wait(timeout=args.limit)
        except subprocess.TimeoutExpired:
            p.kill()
            code = "none, still running"
    text = open(log, errors="replace").read()
    missing = [e for e in expect if e not in text]
    lines = [l for l in text.splitlines() if l.startswith(("dump:", "backup:", "settings:", "card:"))]
    return code == 0 and not missing, f"exit code {code}; missing {missing}; " + " | ".join(lines)


def game_cases(args, results):
    src = lc.u16("[settings]\nwide=0\n")
    # a long folder with Japanese and emoji (as long as the settings program allows)
    d = long_folder("game_long", WIDEST)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "mkgp2-pc.ini"), "wb") as f:
        f.write(src)
    good, text = game_case(args, "long", d, ["inputs, state, stacks and memory written", "settings: [settings] wide=1 saved"], 29841)
    check(results, "game in a long folder", good and b"w\0i\0d\0e\0=\0001" in ini_bytes(d), text)

    d = os.path.join(WORK, "game_read_only")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    with open(os.path.join(d, "mkgp2-pc.ini"), "wb") as f:
        f.write(src)
    m = Mount("ro", d)
    if not m.ok:
        print(f"game in a read-only folder: skipped ({m.why})", flush=True)
    else:
        try:
            good, text = game_case(args, "read_only", d, ["NOT written", "nothing can be written to backup_ram.bin", "settings: cannot write"], 29842)
            check(results, "game in a read-only folder", good, text)
        finally:
            m.end()

    d = os.path.join(WORK, "game_disk_full")
    shutil.rmtree(d, ignore_errors=True)
    m = Mount("disk", d, 4096)
    if not m.ok:
        print(f"game on a full disk: skipped ({m.why})", flush=True)
    else:
        try:
            with open(os.path.join(m.d, "mkgp2-pc.ini"), "wb") as f:
                f.write(src)
            m.fill(48)
            good, text = game_case(args, "disk_full", m.d, ["INCOMPLETE", "the disk is full", "settings: cannot write"], 29843)
            check(results, "game on a full disk", good and ini_bytes(m.d) == src, text)
        finally:
            m.end()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--game", help="the game's executable: also run the game itself in the places (needs --iso)")
    ap.add_argument("--iso")
    ap.add_argument("--limit", type=float, default=300)
    args = ap.parse_args()
    lc.build()
    results = []
    w = lc.Here(0) if WINDOWS else lc.Wine(0)
    try:
        launcher_cases(w, results)
    finally:
        w.end()
    if args.game:
        game_cases(args, results)
    print(f"place_check: {sum(results)} of {len(results)} passed")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
