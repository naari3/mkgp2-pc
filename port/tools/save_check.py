#!/usr/bin/env python3
"""The player's files (card.bin, backup_ram.bin) under rough treatment.

    python3 port/tools/save_check.py            # Linux
    python3 port/tools/save_check.py --wine     # the Windows code under Wine
    python port\\tools\\save_check.py            # Windows (gcc on PATH; CI runs it)

Builds port/tests/save/drive.c with the port's own backup memory, card unit
and save_file.c (no game, no disc image) and plays: killed while writing,
damaged, short, empty, long and unreadable files, a read-only file, no room
on the disk, two copies on the same files; on Windows also another program
that has the files open. About a minute.
docs/port/backup_memory.md, "What can go wrong".
"""
import argparse
import os
import random
import shutil
import signal
import stat
import subprocess
import tempfile
import sys
import threading
import time

WINDOWS = os.name == "nt"
if WINDOWS:
    import ctypes
    import ctypes.wintypes
else:
    import resource

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = ["port/tests/save/drive.c", "port/platform/triforce/baseboard.c", "port/platform/triforce/card_reader.c",
       "port/platform/runtime/save_file.c"]
BAK = "backup_ram.bin"


class Check:
    def __init__(self, args):
        self.args, self.failed, self.n, self.runs = args, 0, 0, 0
        self.work = os.path.abspath(args.work)
        shutil.rmtree(self.work, ignore_errors=True)
        os.makedirs(self.work)
        inc = "-I" + os.path.join(ROOT, "port", "platform", "include")
        src = [os.path.join(ROOT, s) for s in SRC]
        if args.wine:
            self.exe = os.path.join(self.work, "drive.exe")
            subprocess.check_call(["i686-w64-mingw32-gcc", "-O1", "-D_WIN32_WINNT=0x0A00", "-static", inc] + src + ["-o", self.exe])
            self.env = {k: v for k, v in os.environ.items() if k in ("PATH", "HOME")}
            # a UTF-8 locale, or Wine cannot open a folder with Japanese or emoji in it (--work)
            self.env.update(LANG="C.UTF-8", WINEDEBUG="-all", WINEPREFIX=os.path.join(self.work, "wine"), WINEDLLOVERRIDES="mscoree,mshtml=")
            self.cmd = [args.wine_bin, self.exe]
            subprocess.call([args.wine_bin, "wineboot", "-i"], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        elif WINDOWS:
            # built in a plain folder and copied: the linker cannot write into a
            # folder with Japanese or emoji in its name (--work)
            self.exe = os.path.join(self.work, "drive.exe")
            built = os.path.join(tempfile.mkdtemp(), "drive.exe")
            subprocess.check_call([shutil.which("i686-w64-mingw32-gcc") or "gcc", "-O1", "-D_WIN32_WINNT=0x0A00", "-static", inc] + src + ["-o", built])
            shutil.copy(built, self.exe)
            self.env, self.cmd = dict(os.environ), [self.exe]
        else:
            self.exe = os.path.join(self.work, "drive")
            subprocess.check_call(["cc", "-O1", "-D_GNU_SOURCE", "-pthread", inc] + src + ["-o", self.exe])
            self.env, self.cmd = dict(os.environ), [self.exe]
        for k in ("MKGP2PC_BACKUP", "MKGP2PC_BACKUP_FILE", "MKGP2PC_CARD_FILE", "MKGP2PC_CARD_FAULT"):
            self.env.pop(k, None)
        self.dir = None

    def fresh(self, what):
        self.n += 1
        self.what = what
        self.dir = os.path.join(self.work, "%02d" % self.n)
        os.makedirs(self.dir)

    def path(self, name):
        return os.path.join(self.dir, name)

    def start(self, *a, limit=None):
        def child():
            if limit is not None:
                signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
        # A file, not a pipe: Wine's own processes would keep a pipe open. The
        # limit on file sizes would cut the file short, so there a pipe, of
        # which run() takes what is in it.
        self.runs += 1
        said = os.path.join(self.work, "said.%d" % self.runs)
        with open(said, "wb") as f:
            p = subprocess.Popen(self.cmd + [str(x) for x in a], cwd=self.dir, env=self.env, stdin=subprocess.PIPE,
                                 stdout=f if limit is None else subprocess.PIPE, stderr=subprocess.STDOUT, preexec_fn=None if WINDOWS else child)
        p.said = said
        return p

    def said(self, p):
        with open(p.said, "rb") as f:
            return f.read().decode(errors="replace").replace("\r", "")

    def run(self, *a, limit=None):
        """What it said, or "ended with N"."""
        p = self.start(*a, limit=limit)
        p.stdin.close()
        p.wait(timeout=60)
        if limit is None:
            out = self.said(p)
        else:
            out = os.read(p.stdout.fileno(), 65536).decode(errors="replace").replace("\r", "")
            p.stdout.close()
        return out if p.returncode == 0 else out + "ended with %d" % p.returncode

    def want(self, ok, *seen):
        if not ok:
            self.failed += 1
        print("%s  %s" % ("ok  " if ok else "FAIL", self.what))
        if not ok or self.args.verbose:
            for s in seen:
                print("        " + str(s).strip().replace("\n", "\n        "))

    def data(self, name):
        with open(self.path(name), "rb") as f:
            return f.read()

    def put(self, name, data):
        with open(self.path(name), "wb") as f:
            f.write(data)


def killed(c, kind, times):
    """Killed at a random moment of a loop that only writes."""
    c.fresh("%s: killed %d times while writing, the file is whole every time" % (kind, times))
    c.run(kind + "-new" if kind == "card" else "backup-put", 1)
    r = random.Random(1)
    seen, bad = set(), []
    for _ in range(times):
        p = c.start(kind + "-loop")
        time.sleep(r.uniform(0.02, 0.25) + (0.6 if c.args.wine else 0))
        p.kill()
        p.communicate()
        if c.args.wine or WINDOWS:
            time.sleep(0.1)
        if kind == "card":
            d = c.data("card.bin")
            if len(d) != 69 or len(set(d)) != 1:
                bad.append("%d bytes, %d values" % (len(d), len(set(d))))
            seen.add(d[:1])
        else:
            d = c.data(BAK)
            # the two halves are written apart, so a save may hold two values
            if len(d) != 65552 or "damaged" in c.run("backup-get"):
                bad.append(len(d))
            seen.add(d[-1:])
    c.want(not bad and len(seen) > times // 4, "bad: %s" % bad, "%d different contents" % len(seen))


class Held:
    """The file is open in another program (this one), which lets the others
    do what `share` says (1 read, 2 write, 4 delete), for `seconds`."""
    def __init__(self, path, share, seconds=None):
        self.k = ctypes.WinDLL("kernel32", use_last_error=True)
        self.k.CreateFileW.restype = ctypes.wintypes.HANDLE
        self.k.CreateFileW.argtypes = [ctypes.wintypes.LPCWSTR, ctypes.wintypes.DWORD, ctypes.wintypes.DWORD, ctypes.c_void_p,
                                       ctypes.wintypes.DWORD, ctypes.wintypes.DWORD, ctypes.wintypes.HANDLE]
        self.k.CloseHandle.argtypes = [ctypes.wintypes.HANDLE]
        self.h = self.k.CreateFileW(path, 0x80000000, share, None, 3, 0x80, None)
        self.ok = self.h != ctypes.wintypes.HANDLE(-1).value
        if self.ok and seconds is not None:
            threading.Timer(seconds, self.free).start()

    def free(self):
        self.k.CloseHandle(self.h)


def held(c):
    """Another program (a backup, a virus scanner, a viewer) has the files open."""
    for what, share in (("read and write", 3), ("read only", 1), ("nothing", 0)):
        c.fresh("card: another program has it open and allows %s: an error, the file stays" % what)
        c.put("card.bin", b"\1" * 69)
        h = Held(c.path("card.bin"), share)
        a = c.run("card-put", 9)
        h.free()
        b = c.data("card.bin")
        c.want(h.ok and ("card error" in a or "card none" in a) and b == b"\1" * 69 and not os.path.exists(c.path("card.bin.new")), a, b[:4])
        c.what = "card: afterwards it is saved again"
        a = c.run("card-put", 9)
        c.want("error" not in a and "problem" not in a and c.data("card.bin") == b"\t" * 69, a)
    c.fresh("card: another program has it open and allows everything: saved")
    c.put("card.bin", b"\1" * 69)
    h = Held(c.path("card.bin"), 7)
    a = c.run("card-put", 9)
    h.free()
    c.want("error" not in a and "problem" not in a and c.data("card.bin") == b"\t" * 69, a)
    c.fresh("backup: another program has it open: not saved, and the run says so")
    c.run("backup-put", 3)
    h = Held(c.path(BAK), 3)
    a = c.run("backup-put", 9)
    h.free()
    b = c.run("backup-get")
    c.want("problem" in a and "backup 3" in b, a, b)

    # A scanner opens every new file once, as fast as it can see it
    for kind, name in (("card", "card.bin"), ("backup", BAK)):
        c.fresh("%s: a scanner opens each new file for 60 ms: every save arrives" % kind)
        c.run(kind + "-new" if kind == "card" else "backup-put", 1)
        stop, seen = threading.Event(), [0]

        def scan():
            while not stop.is_set():
                h = Held(c.path(name + ".new"), 3)
                if h.ok:
                    seen[0] += 1
                    time.sleep(0.06)
                    h.free()
                    while os.path.exists(c.path(name + ".new")) and not stop.is_set():
                        pass
        t = threading.Thread(target=scan)
        t.start()
        out = [c.run(kind + "-put", v) for v in range(2, 12)]
        stop.set()
        t.join()
        bad = [o for o in out if "error" in o or "problem" in o]
        a = c.run(kind + "-get")
        c.want(not bad and seen[0] > 0 and kind + " 11" in a, "%d opened by the scanner, %d of 10 not saved" % (seen[0], len(bad)), a, *bad[:1])


def full_disk(c, folder):
    """The same on a small disk with no room left (Windows: a real one)."""
    c.fresh("card and backup: a disk with no room left: both files stay, the run says so")
    c.dir = os.path.join(folder, "full")
    os.makedirs(c.dir)
    c.run("backup-put", 3)
    c.put("card.bin", b"\1" * 69)
    with open(c.path("filler"), "wb", buffering=0) as f:
        for size in (1 << 20, 1 << 14, 1 << 9):
            try:
                while f.write(b"x" * size) == size:
                    pass
            except OSError:
                pass
    whole = c.data(BAK)
    a, b = c.run("card-put", 9), c.run("backup-put", 9)
    c.want("card error" in a and "problem" in a and "problem" in b and c.data("card.bin") == b"\1" * 69 and c.data(BAK) == whole
           and not any(n.endswith(".new") for n in os.listdir(c.dir)), a, b, os.listdir(c.dir))
    os.remove(c.path("filler"))
    c.what = "card and backup: with room again both are saved"
    a, b, d = c.run("card-put", 9), c.run("backup-put", 9), c.run("backup-get")
    c.want("error" not in a and "problem" not in b and c.data("card.bin") == b"\t" * 69 and "backup 9" in d, a, b, d)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--wine", action="store_true")
    ap.add_argument("--wine-bin", default="wine")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "save_check"))
    ap.add_argument("--small-disk", help="an empty folder on a disk of a few MB, to be filled up")
    ap.add_argument("--kills", type=int, default=40)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    c = Check(args)

    killed(c, "card", args.kills)
    killed(c, "backup", args.kills)

    # ---- the card
    for name, data in (("empty", b""), ("short", b"\7" * 30), ("longer than a card", b"\7" * 300)):
        c.fresh("card: %s file is not used and not touched" % name)
        c.put("card.bin", data)
        a, b = c.run("card-put", 9), c.data("card.bin")
        c.want("card none" in a and b == data, a)
        c.what = "card: a new card over the %s file keeps that as .bak1" % name
        a = c.run("card-new", 9)
        c.want("error" not in a and c.data("card.bin") == b"\t" * 69 and c.data("card.bin.bak1") == data, a)
    c.fresh("card: a longer file (207 bytes) keeps its other bytes")
    c.put("card.bin", b"\1" * 207)
    a = c.run("card-put", 9)
    c.want(c.data("card.bin") == b"\t" * 69 + b"\1" * 138, a)
    c.fresh("card: read-only: the unit reports an error, the file stays")
    c.put("card.bin", b"\1" * 69)
    os.chmod(c.path("card.bin"), 0o444)
    a = c.run("card-put", 9)
    c.want("card error" in a and "problem" in a and c.data("card.bin") == b"\1" * 69 and
           not os.stat(c.path("card.bin")).st_mode & stat.S_IWUSR, a)
    c.what = "card: a new card over a read-only one: the same"
    a = c.run("card-new", 9)
    c.want("card error" in a and c.data("card.bin") == b"\1" * 69 and not os.path.exists(c.path("card.bin.bak1")), a)
    if not WINDOWS:  # (no limit on file sizes there)
        c.fresh("card: no room on the disk: the unit reports an error, the file stays")
        c.put("card.bin", b"\1" * 69)
        a = c.run("card-put", 9, limit=40)
        c.want("card error" in a and "problem" in a and c.data("card.bin") == b"\1" * 69 and not os.path.exists(c.path("card.bin.new")), a)
        c.what = "card: a new card with no room: the same"
        a = c.run("card-new", 9, limit=40)
        c.want("card error" in a and c.data("card.bin") == b"\1" * 69 and not os.path.exists(c.path("card.bin.bak1")), a)
    c.fresh("card: something unreadable under the name is not used")
    os.mkdir(c.path("card.bin"))
    a = c.run("card-put", 9)
    c.want("card none" in a and os.path.isdir(c.path("card.bin")), a)
    c.fresh("card: two copies: the second does not get the card the first has")
    c.put("card.bin", b"\1" * 69)
    p = c.start("card-hold", 5)
    while "held\n" not in c.said(p).replace("card.bin held at", "") and p.poll() is None:
        time.sleep(0.02)
    a = c.run("card-put", 6)
    b = c.run("card-new", 7)
    p.communicate(b"\n")
    c.want("card none" in a and "error" not in b and c.data("card.bin") == b"\5" * 69 and c.data("card.bin.2") == b"\7" * 69, a, b)
    c.what = "card: afterwards the card is free again"
    a = c.run("card-get")
    c.want("card 5" in a, a)

    # ---- the backup memory
    whole = None
    for name in ("empty", "short", "one byte changed", "longer"):
        c.fresh("backup: %s: set aside, the last good start is used" % name)
        c.run("backup-put", 3)
        c.run("backup-get")            # a good start: .bak
        whole = c.data(BAK)
        bad = {"empty": b"", "short": whole[:5000], "one byte changed": whole[:9000] + b"X" + whole[9001:],
               "longer": whole + b"X"}[name]
        c.put(BAK, bad)
        a = c.run("backup-get")
        c.want("backup 3" in a and c.data(BAK + ".broken") == bad, a)
        c.what = "backup: %s a second time: the first one set aside is still there" % name
        c.put(BAK, bad + b"2")
        a = c.run("backup-get")
        c.want("backup 3" in a and c.data(BAK + ".broken") == bad and c.data(BAK + ".broken2") == bad + b"2", a)
    c.fresh("backup: damaged, and the .bak too: starts empty")
    c.put(BAK, b"x")
    c.put(BAK + ".bak", b"y")
    a = c.run("backup-get")
    c.want("backup 0" in a and c.data(BAK + ".broken") == b"x", a)
    c.fresh("backup: something unreadable under the name is left alone, the run says it is not saved")
    os.mkdir(c.path(BAK))
    a = c.run("backup-put", 9)
    c.want("problem" in a and os.path.isdir(c.path(BAK)) and "ended" not in a, a)
    c.fresh("backup: read-only: the file stays, the run says it is not saved")
    c.put(BAK, whole)
    os.chmod(c.path(BAK), 0o444)
    a = c.run("backup-put", 9)
    c.want("problem" in a and c.data(BAK) == whole, a)
    if not WINDOWS:  # (no limit on file sizes there)
        c.fresh("backup: no room on the disk: the same, and .bak stays")
        c.run("backup-put", 3)
        c.run("backup-get")
        a = c.run("backup-put", 9, limit=5000)
        b = c.run("backup-get")
        c.want("problem" in a and "backup 3" in b and c.data(BAK + ".bak") == whole and not os.path.exists(c.path(BAK + ".new")), a, b)
    if not args.wine and not WINDOWS and os.getuid() == 0:
        c.fresh("backup and card: a folder that cannot be written to: both are read, nothing is saved")
        c.put(BAK, whole)
        c.put("card.bin", b"\5" * 69)
        for d in (c.work, c.dir):
            os.chmod(d, 0o755)
        nobody = "setpriv --reuid 65534 --regid 65534 --clear-groups"
        reach = subprocess.call(nobody.split() + ["test", "-x", c.exe]) == 0
        old, c.cmd = c.cmd, nobody.split() + c.cmd
        a, b, d = c.run("backup-get"), c.run("backup-put", 9), c.run("card-put", 9)
        c.cmd = old
        if reach:
            c.want("backup 3" in a and "problem" in b and "card error" in d and c.data(BAK) == whole and
                   c.data("card.bin") == b"\5" * 69, a, b, d)
        else:
            print("skip  " + c.what + " (this folder is closed to other users)")
    c.fresh("backup: two copies: the second has a file of its own")
    p = c.start("backup-loop")
    while not os.path.exists(c.path(BAK)):
        time.sleep(0.02)
    a = c.run("backup-put", 251)   # backup-loop puts 1 to 250
    p.kill()
    p.communicate()
    b = c.run("backup-get")
    c.want("error" not in a and os.path.exists(c.path(BAK + ".2")) and "backup 251" not in b, a, b)
    if WINDOWS:
        held(c)
    if args.small_disk:
        full_disk(c, args.small_disk)
    print("FAILED: %d" % c.failed if c.failed else "PASS")
    return 1 if c.failed else 0


if __name__ == "__main__":
    sys.exit(main())
