#!/usr/bin/env python3
"""Plays a recorded reach_check case back, as often as asked, and holds each
playback against the recording.

    python3 -I port/tools/reach_check.py --lockstep --record --cases jpn_hit_by --out build/replay_rec
    python3 -I port/tools/replay_check.py build/replay_rec/jpn_hit_by --runs 3 [--lockstep]

The recording (`reach_check.py --record`, MKGP2PC_RECORD) leaves in
<case>/record what a playback starts from (`input.txt`, `trail.bin`,
`backup_start.bin`: docs/port/crash_trail.md, Step 3), `writes.txt` (its memory writes as script lines at the retraces
they were made) and `frames.txt` (MKGP2PC_FRAME_TRACE). A playback runs the
dump's inputs plus those lines with the trail, to the dump's retrace, and
writes its own frames.txt: the first line that differs from the recording's
is printed. With --lockstep each playback runs under the checker against
main.dol (docs/port/float_math.md); its notes are copied to
<case>/replay_<n>/notes, and the functions that differed are listed.
Linux only.
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
LOCKSTEP = os.path.join(ROOT, "build", "lockstep")


def dump_of(case):
    """The recording's folder (MKGP2PC_RECORD, or a dump) and its last retrace."""
    d = os.path.join(case, "record")
    if os.path.exists(os.path.join(d, "trail.bin")):
        return d, int(re.search(r"retrace (\d+)", open(os.path.join(d, "state.txt")).read()).group(1))
    dumps = sorted(glob.glob(os.path.join(case, "dumps", "*_f*")), key=os.path.getmtime)
    if not dumps:
        sys.exit("no recording in %s: record with reach_check.py --record" % case)
    d = dumps[-1]
    return d, int(re.search(r"_f(\d+)$", d).group(1))


def state_env(dump):
    """The settings the recording ran with (state.txt's env lines), without paths."""
    env = {}
    path = os.path.join(dump, "state.txt")
    for ln in open(path, errors="replace") if os.path.exists(path) else ():
        m = re.match(r"\s*env\s+(MKGP2\w+)=(.*)$", ln)
        if m and m.group(1) not in ("MKGP2_ISO", "MKGP2PC_CONTROL", "MKGP2PC_RECORD", "MKGP2PC_LOCKSTEP", "MKGP2PC_FRAME_TRACE",
                                    "MKGP2PC_SCRIPT", "MKGP2PC_SCRIPT_FILE", "MKGP2PC_BACKUP_FILE",
                                    "MKGP2PC_CARD_FILE", "MKGP2PC_TRAIL_FILE", "MKGP2PC_DUMP_DIR"):
            env[m.group(1)] = m.group(2).strip()
    return env


def first_difference(a, b):
    """The first line whose game state differs: everything before L (the lock
    takings, T and S), because a recording driven through the control port
    takes the lock for each command, which its playback does not."""
    with open(a) as fa, open(b) as fb:
        for n, (x, y) in enumerate(zip(fa, fb), 1):
            if x.split(" L")[0] != y.split(" L")[0]:
                return n, x.strip(), y.strip()
    return None


def differing(notes_dir):
    """Functions whose comparison differed by itself in these notes."""
    out = {}
    for path in glob.glob(os.path.join(notes_dir, "notes.*.sum")):
        for ln in open(path):
            w = ln.split()
            if len(w) > 9 and w[0] == "F" and int(w[9]) > 0:
                out[w[1]] = out.get(w[1], 0) + int(w[9])
    return out


def play(args, case, k):
    dump, frame = dump_of(case)
    run = os.path.join(case, "replay_%d" % k)
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    lines = open(os.path.join(dump, "input.txt")).read().split("\n")
    if os.path.exists(os.path.join(case, "writes.txt")):
        lines += open(os.path.join(case, "writes.txt")).read().split("\n")
    if args.until:
        frame = min(frame, args.until)
    lines = [ln for ln in lines if ln.strip()] + ["%d quit" % frame]
    with open(os.path.join(run, "replay.txt"), "w") as f:
        # a script file is run in its order (input_script.c): by retrace,
        # the recording's own order kept within one
        f.write("\n".join(sorted(lines, key=lambda ln: int(ln.split()[0]))) + "\n")
    shutil.copy(os.path.join(dump, "backup_start.bin"), os.path.join(run, "backup.bin"))
    shutil.copy(os.path.join(dump, "trail.bin"), os.path.join(run, "trail.bin"))
    env = dict(os.environ)
    for k2 in [k2 for k2 in env if k2.startswith("MKGP2")]:
        del env[k2]
    env.update(state_env(dump))
    env.update(MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_SCRIPT_FILE="replay.txt", MKGP2PC_BACKUP_FILE="backup.bin",
               MKGP2PC_TRAIL_FILE="trail.bin", MKGP2PC_FRAME_TRACE="frames.txt", MKGP2PC_NOLIMIT="1",
               MKGP2PC_CONTROL=str(args.control + k), MKGP2PC_CARD="0", MKGP2PC_LINK="0", SDL_AUDIODRIVER="dummy")
    if args.lockstep:
        env["MKGP2PC_LOCKSTEP"] = os.path.join(LOCKSTEP, "table")
    t0 = time.time()
    with open(os.path.join(run, "log.txt"), "w") as log:
        p = subprocess.Popen([os.path.abspath(args.exe)], cwd=run, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            p.wait(timeout=args.limit)
        except subprocess.TimeoutExpired:
            p.kill()
    secs = time.time() - t0
    result = {"run": run, "secs": round(secs), "status": p.returncode}
    rec, mine = os.path.join(case, "frames.txt"), os.path.join(run, "frames.txt")
    if os.path.exists(rec) and os.path.exists(mine):
        diff = first_difference(rec, mine)
        result["frames"] = "the same on %d retraces" % min(sum(1 for _ in open(rec)), sum(1 for _ in open(mine))) \
            if diff is None else "first difference at line %d:\n    recorded %s\n    played   %s" % diff
    out_of_step = [ln.strip() for ln in open(os.path.join(run, "log.txt"), errors="replace") if "out of step" in ln]
    result["trail"] = out_of_step[0] if out_of_step else "in step"
    if args.lockstep:
        notes = os.path.join(run, "notes")
        os.makedirs(notes)
        for path in glob.glob(os.path.join(LOCKSTEP, "notes.%d*" % p.pid)):
            shutil.move(path, notes)
        result["differ"] = differing(notes)
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("case", help="a case folder of reach_check.py --record")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--runs", type=int, default=2)
    ap.add_argument("--lockstep", action="store_true")
    ap.add_argument("--exe")
    ap.add_argument("--control", type=int, default=36100)
    ap.add_argument("--limit", type=int, default=3600, help="seconds for a playback")
    ap.add_argument("--until", type=int, help="end the playbacks at this retrace (the recording's last by default)")
    args = ap.parse_args()
    if not args.exe:
        args.exe = os.path.join(ROOT, "build", "pc-census-lockstep" if args.lockstep else "pc-census", "mkgp2-nogfx")
    for k in range(1, args.runs + 1):
        r = play(args, args.case, k)
        print("playback %d: %s s, status %s, trail %s" % (k, r["secs"], r["status"], r["trail"]))
        if "frames" in r:
            print("  frames:", r["frames"])
        if "differ" in r:
            print("  differ by themselves:", ", ".join("%s (%d)" % kv for kv in sorted(r["differ"].items())) or "none")
        sys.stdout.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
