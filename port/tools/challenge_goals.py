#!/usr/bin/env python3
"""Goals for the automatic driver in the eight challenge games (cups 9 to 16).

The challenge games (flow 15, MiniGame_CreateByCupId) have no course path,
so the control port's `autodrive path` has nothing to follow there. This
module reads each game's own object through the control port (u32/f32, the
sanitizer build only: port/sanitize/control_host.c) and every tenth of a
second gives the driver a point to head for (`autodrive goto X Z PEDAL`) or,
in RB, the rival's path (`autodrive path ADDR`):

    cup  game  goal                                       driven to the end?
     9   MR    get behind the watermelon, push it to the  no (checkpoint 1 at best)
               next checkpoint, then the goal line
    10   DK    the nearest NokoNoko still standing        no (the turtles run off)
    11   WC    through the goal line (drive with sign -1) yes
    12   PC    waypoints along the course, then the gate  yes
    13   KP    (none: no kart; the game steers the shell) no
    14   RB    the rival's path (PathManager participants) no (the rival is faster)
    15   YI    the nearest coin not yet passed            no (too few coins)
    16   DN    over the ramp to the goal line             yes

Where driving does not win, `assist(c, cup)` writes the game's win state
after the time given (sanitize_play.py ch: 8 to 15 seconds in), so that the
code after a win runs too. Each assist is the smallest write after which the
game itself finishes the round: no NokoNoko to knock out (DK), one coin
(YI), the watermelon put on the goal line (MR), the defeat demo started
(KP), won and finished (RB, whose lap count is recomputed every frame).

Offsets are those of the game's own classes (src/game/clCGame*.cpp), read
with `ptype /o` on the sanitizer build; the PC build keeps the console's
layout (port/tools/mwcc_data_layout.py).
"""
import math
import struct

# the game object of the flow dispatcher (FlowDispatcher::game, +8)
DISPATCHER_GAME = 8
# the byte set once the game is won, by cup
WIN_FLAG = {9: 51, 10: 54, 11: 66, 12: 43, 13: 127, 14: 55, 15: 49, 16: 69}
# autodrive's sign: WC is driven backwards
SIGN = {11: -1}
# PC: the way through the course (x, z), then the goal gate
PC_WAY = [(0, -1700), (0, -3900), (0, -5800), (0, -7400), (0, -8350), (350, -8800),
          (1450, -8837), (2735, -8837), (4035, -8837), (5100, -8837), (6000, -8837)]
# the time after which each cup's assist writes its win state, in seconds
ASSIST_AFTER = {9: 8, 10: 15, 13: 8, 14: 15, 15: 15}


class Goals:
    def __init__(self, c, cup):
        self.c, self.cup = c, cup
        self.way = 0
        self.coins = []
        self.passed = set()

    # memory through the control port
    def u32(self, a):
        return int(self.c.send("u32 %s" % (hex(a) if isinstance(a, int) else a))[1][0].split()[-1], 16)

    def f32(self, a):
        return float(self.c.send("f32 %s" % (hex(a) if isinstance(a, int) else a))[1][0].split()[-1])

    def vec(self, a):
        return [self.f32(a), self.f32(a + 4), self.f32(a + 8)]

    def w32(self, a, v):
        self.c.send("w32 %s %s" % (hex(a), hex(v & 0xFFFFFFFF)))

    def wf(self, a, f):
        self.w32(a, struct.unpack("<I", struct.pack("<f", f))[0])

    def wbyte(self, a, v):
        al, sh = a - a % 4, 8 * (a % 4)
        self.w32(al, (self.u32(al) & ~(0xFF << sh)) | (v << sh))

    def byte(self, a):
        return (self.u32(a - a % 4) >> (8 * (a % 4))) & 0xFF

    def game(self):
        return self.u32(self.u32("g_flowDispatcher") + DISPATCHER_GAME)

    def won(self):
        return self.byte(self.game() + WIN_FLAG[self.cup])

    # goals: (x, z, pedal) for `autodrive goto`, and a note
    def through(self, a, b, kart, beyond=150.0):
        """the middle of the line a-b, aimed past it so that the kart crosses it"""
        mx, mz = (a[0] + b[0]) / 2, (a[2] + b[2]) / 2
        dx, dz = mx - kart[0], mz - kart[1]
        n = math.hypot(dx, dz) or 1
        return (mx + dx / n * beyond, mz + dz / n * beyond, 1.0), "line %.0f %.0f, %.0f away" % (mx, mz, n)

    def line_at(self, off, kart, beyond=150.0):
        seg = self.u32(self.game() + off)
        return self.through(self.vec(seg), self.vec(seg + 12), kart, beyond)

    def mr(self, kart, behind=160.0):
        g = self.game()
        ball = self.vec(self.u32(g + 60) + 0x38)              # SuikaBall position
        cps = self.u32(g + 100)                               # GoalLineSet: lines[4], next
        nxt = self.u32(cps + 16)
        seg = self.u32(cps + 4 * nxt) if nxt < 4 else self.u32(g + 64)
        a, b = self.vec(seg), self.vec(seg + 12)
        tx, tz = (a[0] + b[0]) / 2, (a[2] + b[2]) / 2
        bx, bz = ball[0], ball[2]
        ux, uz = tx - bx, tz - bz
        n = math.hypot(ux, uz) or 1
        ux, uz = ux / n, uz / n
        kx, kz = kart
        along = (kx - bx) * ux + (kz - bz) * uz               # behind the ball is negative
        across = (kx - bx) * uz - (kz - bz) * ux
        if along > -30 or abs(across) > 0.25 * -along + 15:
            ax, az = bx - ux * behind, bz - uz * behind         # get behind the ball
            if along > -60 and abs(across) < 90:                # beside or in front of it: go round
                s = 1 if across > 0 else -1
                ax, az = ax + s * uz * 120, az - s * ux * 120
            pedal = 1.0 if math.hypot(ax - kx, az - kz) > 250 else 0.5
        else:
            ax, az, pedal = bx + ux * 40, bz + uz * 40, 1.0     # push it on
        return (ax, az, pedal), "checkpoint %d, ball %.0f %.0f" % (nxt, bx, bz)

    def dk(self, kart):
        best, n, k = None, self.u32("g_nokonokoHead"), 0
        while n and k < 64:
            if self.u32(n + 12) < 4:                            # not KNOCKED
                p = self.vec(n + 28)
                d = math.hypot(p[0] - kart[0], p[2] - kart[1])
                if best is None or d < best[0]:
                    best = (d, p)
            n, k = self.u32(n), k + 1
        if best is None:
            return (kart[0], kart[1] - 100, 0.0), "no NokoNoko standing"
        return (best[1][0], best[1][2], 1.0), "NokoNoko %.0f away" % best[0]

    def pc(self, kart):
        while self.way < len(PC_WAY) and math.hypot(PC_WAY[self.way][0] - kart[0], PC_WAY[self.way][1] - kart[1]) < 250:
            self.way += 1
        if self.way >= len(PC_WAY):
            return self.line_at(52, kart)                       # BLGoalLine
        x, z = PC_WAY[self.way]
        return (x, z, 1.0), "waypoint %d" % self.way

    def yi(self, kart):
        if not self.coins:
            table = "g_coinChallengeCoinsClass%d" % self.u32("g_ccClass")
            for i in range(76):                                 # SpawnRow {x, y, z, flags}
                self.coins.append((self.f32("%s+%d" % (table, 16 * i)), self.f32("%s+%d" % (table, 16 * i + 8))))
        for i, (x, z) in enumerate(self.coins):
            if math.hypot(x - kart[0], z - kart[1]) < 35:
                self.passed.add(i)
        left = [i for i, (x, z) in enumerate(self.coins)
                if i not in self.passed and (x, z) != (0.0, 0.0) and z < kart[1] + 300]
        if not left:
            self.passed.clear()
            left = list(range(len(self.coins)))
        i = min(left, key=lambda i: math.hypot(self.coins[i][0] - kart[0], self.coins[i][1] - kart[1]))
        return (self.coins[i][0], self.coins[i][1], 1.0), "coin %d, %d passed" % (i, len(self.passed))

    def dn(self, kart):
        pts = self.u32(self.u32(self.game() + 48))             # lines[0].pts
        return self.through(self.vec(pts), self.vec(pts + 12), kart, 400.0)

    def steer(self, kart):
        """One step of the driver: the command sent, and a note (None when the cup has no goal)."""
        if self.cup == 14:
            path = self.u32(self.game() + 36)                    # PathManager participants
            self.c.send("autodrive path %s" % hex(path))
            return "rival's path"
        f = {9: self.mr, 10: self.dk, 11: lambda k: self.line_at(40, k), 12: self.pc,
             15: self.yi, 16: self.dn}.get(self.cup)
        if f is None or kart is None:
            return None
        (x, z, pedal), note = f(kart)
        self.c.send("autodrive goto %.1f %.1f %.2f" % (x, z, pedal))
        return note

    def assist(self):
        """Writes the cup's win state (see the module's notes); a note of what was written."""
        g = self.game()
        if self.cup == 9:
            seg = self.u32(g + 64)                               # GoalSegment p0, p1, normal +36
            a, b, n = self.vec(seg), self.vec(seg + 12), self.vec(seg + 36)
            ball = self.u32(g + 60)
            for side in (1, -1):
                self.wf(ball + 0x38, (a[0] + b[0]) / 2 + side * n[0] * 60)
                self.wf(ball + 0x40, (a[2] + b[2]) / 2 + side * n[2] * 60)
                self.wf(ball + 0x44, 0.0)
                self.wf(ball + 0x4C, 0.0)
                self.c.send("wait 20")
                if self.byte(g + 51) or self.byte(g + 50):        # goalReached / finished
                    break
            return "watermelon put on the goal line"
        if self.cup == 10:
            self.w32(g + 64, 0)                                  # count: defeated >= 0 wins
            return "NokoNokos to knock out: 0"
        if self.cup == 13:
            self.w32(g + 128, 0)                                 # demoFrame
            self.wbyte(g + 127, 1)                               # defeated
            self.wbyte(g + 126, 1)                               # demoMode
            return "Koopa defeated"
        if self.cup == 14:
            self.wbyte(g + 55, 1)                                # won
            self.wbyte(g + 54, 1)                                # finished
            return "won against the rival"
        if self.cup == 15:
            self.w32(g + 60, 1)
            return "coins to collect: 1"
        return None
