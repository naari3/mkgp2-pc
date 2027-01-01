#!/usr/bin/env python3
"""A game left running for days, without the days (docs/port/uptime.md).

Everything that only ever counts up (uptime_census.py finds it) is set just
short of its limit in a running copy, through gdb, and the plays then go
over the limit: 2^31 and 2^32 for 32-bit counts, 2^32 for the low half of a
64-bit one.

    python3 port/tools/uptime_check.py plays --iso ISO [--plays 12]
        two linked copies: races, races with a card, versus, the attract loop
        (soak.py's plays). Before each play the counts are moved to between
        400 and 4,000 frames before 2^31 or 2^32, so that the limit falls
        somewhere into the play; --exe build/pc-gfx/cmake/mkgp2-gfx --copies 1
        does the same with pictures and sound

    python3 port/tools/uptime_check.py old EXE [ARGS...]
        starts EXE with everything but the frame counts short of 2^32 (for
        screen_check.py --exe, whose scripts go by the frame count)

    python3 port/tools/uptime_check.py midnight --iso ISO
        a play from 23:59:30 to after midnight, and the same at noon: the test
        menu's play time (a fault of the original, docs/notes/original_bugs.md)

Linux, gdb; the executables need their debug information.
"""
import argparse
import os
import random
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import soak  # noqa: E402
from sync_smoke import crashed, say  # noqa: E402

# one a frame, moved by the same step so that they keep their distance
FRAMES = ["'%(video)s'::s_retrace", "mkgp2pc_os_retrace", "'control.c'::s_at", "'nav.c'::s_flowTicks", "'nav.c'::s_sceneTick",
          "'nav.c'::s_errorTick", "'drive_board.c'::s_packets", "g_frameCounter"]
# name, distance to the limit when set
COUNTS = [("g_amNet.txCount", 3000), ("g_amNet.rxCount", 3000), ("g_texPaletteTotalLoadedSize", 1 << 20),
          ("mkgp2pc_data_generation", 200), ("SDL_last_event_id", 3000),
          ("'(anonymous namespace)::sNextTlutObjId'", 5000),
          ("'(anonymous namespace)::sTexEpoch'", 500),
          ("'aurora::gfx::(anonymous namespace)::g_frameIndex'", 600)]
# 64 bits wide, the low half set
WIDE = [("'synthmacros.c'::macRealTime", 256 * 20000), ("synthRealTime", 256 * 20000), ("'hw_pc.c'::cycleTick", 200 * 20),
        ("'aurora::gx::(anonymous namespace)::s_bindGeneration'", 5000),
        ("'aurora::gx::(anonymous namespace)::s_frameCount'", 600), ("'aurora::gfx::(anonymous namespace)::g_nextFrameId'", 600)]
# only ever added to, for the developers' displays
FLOATS = [("g_spriteProfileTimes[0]", 16777216.0), ("g_spriteProfileTimes[1]", 16777216.0)]


def gdb(args):
    return subprocess.run(["gdb", "-q", "-batch", "-nx"] + args, capture_output=True, text=True, stdin=subprocess.DEVNULL)


def setting(frames, limit, distance, video):
    """gdb commands; each on its own, so that a name this build does not have stops nothing"""
    out = []
    if frames:
        out.append("set $d = (unsigned)%uu - (unsigned)'%s'::s_retrace" % ((limit - distance) & 0xFFFFFFFF, video))
        for name in FRAMES:
            n = name % {"video": video} if "%(" in name else name
            out.append("set var %s = (unsigned)%s + $d" % (n, n))
    for name, d in COUNTS:
        out.append("set var %s = %uu" % (name, (limit - d) & 0xFFFFFFFF))
    for name, d in WIDE:
        out.append("set var %s = %dull" % (name, (1 << 32) - d))
    for i in range(8):
        out.append("set var g_spriteHandleTypeCounts[%d] = -2147483000" % i)
    for name, v in FLOATS:
        out.append("set var %s = %f" % (name, v))
    return out


def video_of(exe):
    return "video_aurora.c" if "gfx" in os.path.basename(exe).replace("nogfx", "") else "video_min.c"


def old(argv):
    """EXE under gdb up to its 150th frame (the sound is set up by then), the counts set, gdb gone."""
    with tempfile.NamedTemporaryFile("w", suffix=".gdb", delete=False) as f:
        f.write("set confirm off\nset breakpoint pending on\nset startup-with-shell off\n"
                "handle SIGSEGV SIGPIPE SIGUSR1 SIGUSR2 nostop noprint pass\n"
                "break VIWaitForRetrace\nignore 1 150\nrun\ndelete\ninfo inferiors\n")
        for cmd in setting(False, 1 << 32, 0, video_of(argv[0])):
            f.write("python\ntry:\n  gdb.execute(%r)\nexcept gdb.error as e:\n  print('uptime_check: not set: %%s' %% e)\nend\n" % cmd)
        f.write("detach\n")
    r = gdb(["-x", f.name, "--args"] + argv)
    os.unlink(f.name)
    sys.stderr.write(r.stdout[-3000:] + r.stderr[-2000:])
    pid = re.search(r"process (\d+)", r.stdout)
    if not pid:
        return 1
    while os.path.exists("/proc/" + pid[1]):
        time.sleep(0.2)
    return 0


class Old(soak.Soak):
    """soak.py's plays, the counts moved before each."""
    def game(self, k):
        exe = os.path.basename(self.args.exe)
        out = subprocess.run(["ps", "-eo", "pid,pgid,args"], capture_output=True, text=True).stdout
        for line in out.splitlines()[1:]:
            pid, pgid, args = line.split(None, 2)
            if pgid == str(self.c.procs[k].pid) and os.path.basename(args.split()[0]) == exe:
                return pid
        raise RuntimeError("copy %d is gone" % (k + 1))

    def retrace(self, k):
        return int(self.state(k)["retrace"])

    def play(self, what, k, r):
        limit = (1 << 31) if self.count % 2 == 0 else (1 << 32)
        self.count += 1
        distance = r.randrange(400, 4000)
        video = video_of(self.args.exe)
        for i in range(self.n):
            args = ["-p", self.game(i), "-ex", "set confirm off"]
            for cmd in setting(True, limit, distance, video):
                args += ["-ex", cmd]
            got = gdb(args + ["-ex", "detach"])
            if self.count == 1 and i == 0:
                say("not in this build: " + ", ".join(sorted(set(re.findall(r'No symbol "([^"]*)"', got.stderr)))))
            at = self.retrace(i)
            if not 0 <= (limit - distance + 600 - at) & 0xFFFFFFFF < 1200:
                raise RuntimeError("the counts were not set: retrace %d; %s" % (at, got.stderr[-300:]))
        super().play(what, k, r)
        for i in range(self.n):
            past = (self.retrace(i) - limit) & 0xFFFFFFFF
            if past > 1 << 30:
                self.send(i, "wait %d" % ((-past & 0xFFFFFFFF) + 60))    # a short play: the limit in the attract loop
            self.over += 1
            say("    copy %d over 2^%d, %d frames after the start of the play" % (i + 1, 31 if limit == 1 << 31 else 32, distance))


def midnight(args):
    for clock in ("2026-06-01 12:59:30", "2026-06-01 23:59:30"):
        os.environ["MKGP2PC_CLOCK"] = clock
        args.copies = 1
        s = soak.Soak(args)
        try:
            s.random = random.Random(1)
            s.send(0, "wait 300")
            began = time.time()
            s.play("race", 0, s.random)
            s.send(0, "flow=3,0", "wait 200")
            played, gp = (int(" ".join(s.c.cs[0].send("u32 g_playStats+%d" % o)[1]).split()[-1], 16) for o in (4, 0x4C))
            say("from %s, %.0f s: TOTAL PLAY TIME %d s, grand prix %d s" % (clock, time.time() - began, played, gp))
        finally:
            s.c.close()
    return 0


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "old":
        return old(sys.argv[2:])
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["plays", "midnight"])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default=os.path.join(soak.ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(soak.ROOT, "build", "uptime"))
    ap.add_argument("--copies", type=int, default=2)
    ap.add_argument("--plays", type=int, default=12)
    ap.add_argument("--what", default="race,card,versus,wait")
    ap.add_argument("--varied", action="store_true")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--limit", type=float, default=300)
    ap.add_argument("--control", type=int, default=28300)
    ap.add_argument("--link-port", type=int, default=31100)
    ap.add_argument("--realtime", action="store_true")
    args = ap.parse_args()
    args.work = os.path.abspath(args.work)
    if args.mode == "midnight":
        return midnight(args)
    s = Old(args)
    s.count = s.over = 0
    result = "PASS"
    try:
        s.run()
    except Exception as e:
        time.sleep(2)
        result = "FAILED after %d plays: %s" % (len(s.plays), crashed(s.c) or e)
    finally:
        s.c.close()
    say("%s: %d plays, %d times over a limit" % (result, len(s.plays), s.over))
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
