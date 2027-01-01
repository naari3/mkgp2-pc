#!/usr/bin/env python3
"""What counts on and on: every value in a running game that only ever grows.

    python3 port/tools/uptime_census.py --pid PID --exe EXE [--shots 14] [--every 6]

Copies all writable memory of a running copy (Linux only, /proc/PID/mem) some
times and lists the places whose value rose (or fell) from every copy to the
next: bytes, 16-, 32- and 64-bit integers, floats and doubles. A value that goes
up and down with the attract loop or with a race is not listed. For each:
the variable, its rate a second of game time (60 frames), and how long until
it passes its top (2^31 for 32 bits), or, as a float, the sum at which a step
a frame is lost.

docs/port/uptime.md has the list and what was done with each.
"""
import argparse, bisect, re, subprocess, sys, time
import numpy as np


def maps(pid):
    out = []
    for line in open(f"/proc/{pid}/maps"):
        m = re.match(r"([0-9a-f]+)-([0-9a-f]+) (\S+) \S+ \S+ \S+\s*(.*)", line)
        a, b = int(m[1], 16), int(m[2], 16)
        if m[3].startswith("rw") and b - a < 32 << 20:
            out.append((a, b, m[4]))
    return out


def symbols(pid, exe):
    base = None
    for line in open(f"/proc/{pid}/maps"):
        if line.rstrip().endswith("/" + exe.rsplit("/", 1)[-1]):
            base = int(line.split("-")[0], 16)
            break
    pie = b"DYN" in subprocess.run(["readelf", "-h", exe], capture_output=True).stdout
    syms = []
    for line in subprocess.run(["nm", "-C", "--defined-only", exe], capture_output=True, text=True).stdout.splitlines():
        f = line.split(" ", 2)
        if len(f) == 3 and f[1] in "aAbBdDvVuCg":
            syms.append((int(f[0], 16) + (base if pie else 0), f[2]))
    syms.sort()
    return syms


def copy(pid, regions):
    got = {}
    with open(f"/proc/{pid}/mem", "rb", 0) as mem:
        for a, b, name in regions:
            try:
                mem.seek(a)
                data = mem.read(b - a)
            except OSError:
                continue
            if len(data) == b - a:
                got[a] = np.frombuffer(data, dtype=np.uint8)
    return got


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--pid", type=int, required=True)
    p.add_argument("--exe", required=True)
    p.add_argument("--shots", type=int, default=14)
    p.add_argument("--every", type=float, default=6)
    a = p.parse_args()
    syms = symbols(a.pid, a.exe)
    names = {n: x for x, n in syms}
    retrace = names.get("mkgp2pc_os_retrace")
    regions = maps(a.pid)
    kinds = {"u8": ("u1", 1), "u16": ("<u2", 2), "i32": ("<i4", 4), "i64": ("<i8", 8), "f32": ("<f4", 4), "f64": ("<f8", 8)}
    up, frames = {}, []    # (region, kind, +1 or -1) -> places still rising or falling, first value, last value
    last = None
    for shot in range(a.shots):
        if shot:
            time.sleep(a.every)
        now = copy(a.pid, regions)
        for s in now:
            if retrace is not None and s <= retrace < s + len(now[s]):
                frames.append(int(now[s][retrace - s:retrace - s + 4].view("<u4")[0]))
        for s in now:
            for k, (t, size) in kinds.items():
                w = now[s][:len(now[s]) // size * size].view(t)
                with np.errstate(all="ignore"):
                    if shot == 1 and s in last:
                        o = last[s][:len(w) * size].view(t)
                        for way, at in ((1, np.nonzero(w > o)[0]), (-1, np.nonzero(w < o)[0])):
                            up[s, k, way] = (at, o[at].copy(), w[at].copy())
                    elif shot > 1:
                        for way in (1, -1):
                            if (s, k, way) in up:
                                at, o, v = up[s, k, way]
                                keep = (w[at] > v) if way > 0 else (w[at] < v)
                                up[s, k, way] = (at[keep], o[keep], w[at][keep])
        last = now if shot == 0 else None
    print(f"{a.shots} copies, retrace {frames[0] if frames else '?'} to {frames[-1] if frames else '?'}")
    stands = not frames or frames[-1] == frames[0]    # paused: by the clock on the wall
    secs = (a.shots - 1) * a.every if stands else (frames[-1] - frames[0]) / 60
    at = [x for x, _ in syms]
    where = {s: n for s, _, n in regions}
    wide = {s + int(i) * 4 for (s, k, _), (i32, _, _) in up.items() if k == "i32" for i in i32}
    for (s, k, _), places in sorted(up.items(), key=lambda e: (e[0][1], e[0][0])):
        size = kinds[k][1]
        for i, o, w in zip(*places):
            rate = (float(w) - float(o)) / secs
            if k[0] == "f":
                if not (1e-6 < abs(w) < 1e30) or not (1e-12 < abs(rate) < 1e20):
                    continue
                # a step each frame is lost once the sum is 2^24 (2^53) steps: this many days whatever the step
                note = f"a step a frame is lost at {abs(rate) / 60 * 2.0 ** (24 if k == 'f32' else 53):.4g}"
            else:
                if k == "i64" and abs(float(w)) < 2 ** 32:
                    continue
                if k in ("u8", "u16") and (s + int(i) * size) // 4 * 4 in wide:    # part of a listed 32-bit value
                    continue
                bits = {"u8": 8, "u16": 16, "i32": 31, "i64": 63}[k]
                left = (2.0 ** bits - float(w)) if rate > 0 else (2.0 ** bits + float(w))
                note = f"2^{bits} after {left / max(abs(rate), 1e-30) / 86400:.3g} days"
            x = s + int(i) * size
            j = bisect.bisect(at, x) - 1
            name = f"{syms[j][1]}+0x{x - syms[j][0]:x}" if j >= 0 and x - syms[j][0] < 1 << 16 else f"[{where[s] or 'mmap'}]"
            print(f"{k} {x:08x} {name[:70]:70} {o:.9g} -> {w:.9g}  {rate:.6g}/s  {note}")


if __name__ == "__main__":
    sys.exit(main())
