#!/usr/bin/env python3
"""Watch the kart shadow of a running race through the development control
port (docs/port/control.md, docs/port/census.md section 50).

    python3 port/tools/shadow_watch.py [-p 29701] [--seconds 480] [--every 8] [--drive]

Every `--every` frames the game is paused for a moment and read:

- the race's shadow object (`g_raceCamera`, a clShadow): the point its image
  is centred on (`interest`, the player's kart) and the list of shadow
  models, one per kart;
- the matrix of the shadow texture (`tobj_shadows`), world position to
  place in the image.

A line starting with BAD is printed when the player's kart has no shadow
model near it (the game moves the model 100000 up to hide it), when that
model falls outside the image, or when the image's centre is more than 300
units from the kart (the game puts only karts within 300 units of the
centre into the image). The other lines, one in twenty samples, show the
same numbers for a sample that was in order. Karts further than 300 units
from the player have no shadow in the original game either.

`--drive` turns the automatic driver on and presses the item button every
sixth sample. The game needs MKGP2PC_CONTROL=<port>; the rendering
executable only (memory is read by symbol name).

Offsets read (32-bit build, from the debug information of 2026-12-24;
check with gdb `p &((Type*)0)->member` after an upstream sync):
clShadow m_shadow 0x04, interest 0x14; HSD_Shadow objects 0x00 (list node:
next, joint); HSD_JObj mtx 0x44; HSD_TObj mtx 0x74; clCarObject driver
0x2C; KartDriver itemBus 0x304; ItemEffectBus mask 0x10.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkgp2ctl import Control


def words(c, cmd):
    ok, lines, err = c.send(cmd)
    if not ok:
        raise RuntimeError('%s: %s' % (cmd, err))
    return '\n'.join(lines)

def vals(c, kind, where, n):
    t = words(c, '%s %s %d' % (kind, where, n))
    out = []
    for line in t.split('\n'):
        if ':' in line:
            out += line.split(':', 1)[1].split()
    return out

def u32(c, where, n=1):
    return [int(x, 16) for x in vals(c, 'u32', where, n)]

def f32(c, where, n=1):
    return [float(x) for x in vals(c, 'f32', where, n)]

def sample(c):
    st = words(c, 'status')
    kt = words(c, 'karts')
    m = re.search(r'own x (\S+) y (\S+) z (\S+)', kt)
    if not m:
        return None
    own = tuple(float(x) for x in m.groups())
    cam = u32(c, 'g_raceCamera')[0]
    if cam == 0:
        return None
    hs = u32(c, '0x%x' % (cam + 4))[0]
    interest = f32(c, '0x%x' % (cam + 0x14), 3)
    tobj = u32(c, 'tobj_shadows')[0]
    mtx = f32(c, '0x%x' % (tobj + 0x74), 12) if tobj else None
    objs = []
    node = u32(c, '0x%x' % hs)[0]
    while node and len(objs) < 16:
        nxt, j = u32(c, '0x%x' % node, 2)
        p = f32(c, '0x%x' % (j + 0x44), 12)
        objs.append((p[3], p[7], p[11]))
        node = nxt
    car = u32(c, 'g_carObjects')[0]
    drv = u32(c, '0x%x' % (car + 0x2c))[0]
    bus = u32(c, '0x%x' % (drv + 0x304))[0]
    mask = u32(c, '0x%x' % (bus + 0x10), 2)
    coin = u32(c, 'g_finalLapCoinJumpEnabled')[0] & 0xff
    return dict(status=st, own=own, interest=interest, mtx=mtx, objs=objs, mask=(mask[1] << 32) | mask[0], coin=coin)

def uv(mtx, p):
    r = [mtx[i * 4] * p[0] + mtx[i * 4 + 1] * p[1] + mtx[i * 4 + 2] * p[2] + mtx[i * 4 + 3] for i in range(3)]
    q = r[2] if abs(r[2]) > 1e-9 else 1e-9
    return r[0] / q, r[1] / q


def dist(a, b):
    return sum((x - y) ** 2 for x, y in zip(a, b)) ** 0.5


def main():
    ap = argparse.ArgumentParser(description="watch the kart shadow of a running race")
    ap.add_argument("-p", "--port", type=int, default=29701)
    ap.add_argument("--seconds", type=float, default=480.0)
    ap.add_argument("--every", type=int, default=8, help="frames between samples")
    ap.add_argument("--drive", action="store_true", help="automatic driver on, item button now and then")
    args = ap.parse_args()
    c = Control(args.port)
    start = time.time()
    count = bad = 0
    if args.drive:
        c.send("autodrive on")
    while time.time() - start < args.seconds:
        c.send("wait %d" % args.every)
        if args.drive and count % 6 == 0:
            c.send("press item 4")
        c.send("pause")
        try:
            s = sample(c)
        finally:
            c.send("resume")
        count += 1
        if s is None:
            print("no race with a shadow object is running")
            break
        retrace = re.search(r"retrace (\d+)", s["status"]).group(1)
        own = s["own"]
        why = []
        near = sorted(s["objs"], key=lambda p: dist(p, own))
        if not near or dist(near[0], own) > 40:
            why.append("no shadow model at the player's kart (nearest %.0f away)" % (dist(near[0], own) if near else -1))
        else:
            u, v = uv(s["mtx"], near[0])
            if not (0.01 < u < 0.99 and 0.01 < v < 0.99):
                why.append("the player's shadow model is outside the image (%.2f %.2f)" % (u, v))
        centre = dist(own, s["interest"])
        if centre > 300:
            why.append("the image's centre is %.0f from the player's kart" % centre)
        inside = sum(1 for p in s["objs"] if all(0 < x < 1 for x in uv(s["mtx"], p)))
        line = "retrace %s kart %.0f %.0f %.0f centre %.0f away, %d models, %d in the image, effects %016x, view switch %d %s" % (
            retrace, own[0], own[1], own[2], centre, len(s["objs"]), inside, s["mask"], s["coin"], "; ".join(why))
        if why:
            bad += 1
            print("BAD " + line, flush=True)
        elif count % 20 == 0:
            print("ok  " + line, flush=True)
        if "race_ended 1" in s["status"]:
            print("the race ended")
            break
    print("%d samples, %d bad" % (count, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
