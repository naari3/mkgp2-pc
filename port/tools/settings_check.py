#!/usr/bin/env python3
"""Changes the test mode settings (mkgp2-decomp docs/behavior/test_mode_settings.md)
in the running game, one at a time and to their edge values, and checks
that each one does what the page says, that it stays after the game is
closed and started again, that the data clear page brings the defaults
back, and that the bookkeeping and best-time pages count what was played
(docs/port/settings_check.md).

    python3 -I port/tools/settings_check.py --iso ISO [check ...] [--work DIR]
    python3 -I port/tools/settings_check.py --list

The no-graphics build under gdb (port/tools/behavior_check.py's Run), the
test menu driven with the TEST and SERVICE buttons of the control port, the
backup memory kept in a file of its own per check (MKGP2PC_BACKUP_FILE) so
that a second start reads what the first one saved.
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import behavior_check as B  # noqa: E402

say = B.say
FLOW_TEST, FLOW_RACE = "12", "4"

# clTestMode (include/game/clTestMode.h)
TM_NEXT, TM_PAGECURSOR, TM_CURSOR, TM_SUB, TM_TIMER, TM_REGION = 0x10, 0x14, 0x18, 0x1C, 0x20, 0x34
# TestPageId (include/game/types/TestPage.h)
PAGE_TOP, PAGE_OPTIONS, PAGE_SOUND, PAGE_CARD_COST, PAGE_CLOSE, PAGE_BOOK, PAGE_CLEAR = 0, 1, 4, 6, 7, 8, 9
# TopLine (clTestMode.cpp)
TOP = {"options": 0, "io": 1, "monitor": 2, "sound": 3, "card": 4, "cost": 5, "close": 6, "book": 7, "clear": 8,
       "others": 9, "exit": 10}

# BackupData (include/game/types/BackupData.h): name -> (offset, struct format)
FIELDS = {
    "version": (0x00, "B"), "invalid": (0x08, "i"), "time": (0x18, "q"),
    "region": (0x20, "b"), "cabinet": (0x21, "b"), "steeringPower": (0x22, "b"), "cardRwAvailable": (0x23, "B"),
    "cardRw": (0x24, "B"), "camera": (0x25, "B"), "speedKmh": (0x26, "B"), "coin": (0x27, "B"), "b28": (0x28, "B"),
    "vsBonus": (0x29, "B"), "debugDisplay": (0x2A, "B"),
    "b2B": (0x2B, "B"), "volume": (0x2C, "B"), "attractVolume": (0x2D, "B"), "soundMode": (0x2E, "B"),
    "seGain": (0x2F, "B"), "soundOption": (0x30, "B"), "streamVolume": (0x31, "B"),
    "steerCalib": (0x34, "i"), "posCalib": (0x38, "i"), "brakeCalib": (0x3C, "i"), "accelCalib": (0x40, "i"),
    "itemButtonBlue": (0x44, "B"), "itemButtonRed": (0x45, "B"), "namCamOffsetY": (0x48, "i"),
    "namCamOffsetX": (0x4C, "i"),
    "freeBuy": (0x50, "B"), "freeRenew": (0x51, "B"), "freeRewrite": (0x52, "B"),
}
for _d in range(7):
    FIELDS["hour%d" % _d] = (0x53 + 2 * _d, "b")
    FIELDS["minute%d" % _d] = (0x54 + 2 * _d, "b")
HEAD = 0x64

DEFAULTS = {"region": 0, "cabinet": 1, "steeringPower": 2, "cardRwAvailable": 1, "cardRw": 1, "camera": 1,
            "speedKmh": 1, "coin": 1, "vsBonus": 0, "debugDisplay": 0, "volume": 12, "attractVolume": 8,
            "soundMode": 0x78, "seGain": 0x55, "soundOption": 0x3F, "itemButtonBlue": 1, "itemButtonRed": 1,
            "freeBuy": 0, "freeRenew": 0, "freeRewrite": 0, **{"hour%d" % d: 0 for d in range(7)},
            **{"minute%d" % d: 0 for d in range(7)}}

# PlayStats (include/game/types/PlayStats.h) inside BackupData at 0x274
STATS = 0x274


class Report(B.Report):
    pass


class Game(B.Run):
    """A copy of the game whose backup memory lives in `backup` (kept
    between starts)."""

    def __init__(self, args, name, backup, probes=(), env=None, port_offset=0, card=False):
        e = {"MKGP2PC_BACKUP_FILE": os.path.abspath(backup)}
        if card:
            e["MKGP2PC_CARD"] = "1"
        e.update(env or {})
        super().__init__(args, name, list(probes), env=e, port_offset=port_offset)
        self._sym = {}
        self.restarts = 0

    def send(self, *cmds):
        """As Run.send; the game starts itself again on a reset (the test
        button, OSResetSystem: the process replaces itself), so the
        connection is made again and the command repeated."""
        out = None
        for cmd in cmds:
            for _ in range(3):
                try:
                    out = self.c.send(cmd)
                    break
                except B.ControlError if hasattr(B, "ControlError") else Exception:
                    self.reconnect()
        return out

    def reconnect(self):
        self.restarts += 1
        self._sym = {}
        for _ in range(240):
            if self.proc.poll() is not None:
                raise RuntimeError("%s: gdb ended (see %s/gdb.txt)" % (self.name, self.work))
            try:
                self.c = B.Control(port=self.port, timeout=900.0)
                return
            except Exception:
                time.sleep(0.5)
        raise RuntimeError("%s: the control port did not answer after a reset" % self.name)

    # -- memory
    def sym(self, name):
        if name not in self._sym:
            self._sym[name] = int(self.send("sym %s" % name)[1][0].split()[-1], 16)
        return self._sym[name]

    def read(self, addr, n):
        out = bytearray()
        while n > 0:
            k = min(n, 4096)
            r = self.send("read %s %d" % (hex(addr), k))
            for ln in r[1]:
                out += bytes.fromhex("".join(ln.split(":", 1)[1].split()))
            addr += k
            n -= k
        return bytes(out)

    def u32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def w8(self, addr, value):
        base = addr & ~3
        w = bytearray(self.read(base, 4))
        w[addr - base] = value & 0xFF
        self.send("w32 %s %d" % (hex(base), struct.unpack("<I", bytes(w))[0]))

    def backup(self, shadow=False):
        raw = self.read(self.sym("g_backupShadowCopy" if shadow else "g_backupData"), HEAD)
        return {k: struct.unpack_from("<" + f, raw, o)[0] for k, (o, f) in FIELDS.items()}

    def set_field(self, name, value):
        o, f = FIELDS[name]
        assert f in "bB"
        self.w8(self.sym("g_backupData") + o, value)

    def stats_raw(self, shadow=False):
        return self.read(self.sym("g_backupShadowCopy" if shadow else "g_backupData") + STATS, 0x4E0 - 0x274)

    # -- the test menu
    def tm(self):
        d = self.u32(self.sym("g_flowDispatcher"))
        return self.u32(d + 8) if d else 0

    def tstate(self):
        t = self.tm()
        raw = self.read(t, 0x38)
        return {"next": struct.unpack_from("<i", raw, TM_NEXT)[0], "top": struct.unpack_from("<i", raw, TM_PAGECURSOR)[0],
                "cursor": struct.unpack_from("<i", raw, TM_CURSOR)[0], "sub": struct.unpack_from("<i", raw, TM_SUB)[0],
                "timer": struct.unpack_from("<i", raw, TM_TIMER)[0], "region": struct.unpack_from("<i", raw, TM_REGION)[0]}

    def enter_test(self):
        for k in range(12):
            if self.status().get("flow") == FLOW_TEST and self.tm():
                self.send("wait 30")
                return True
            self.send("press test 10" if k < 8 else "flow=12,0")
            self.send("wait 200")
        return self.status().get("flow") == FLOW_TEST

    def button(self, b, n=1):
        for _ in range(n):
            self.send("press %s 4" % b, "wait 8")

    def open_page(self, line):
        """From the top menu to the page of TopLine `line`."""
        if self.tstate()["next"] != PAGE_TOP:
            raise RuntimeError("not on the top menu")
        for _ in range(14):
            if self.tstate()["top"] == line:
                break
            self.button("service")
        if self.tstate()["top"] != line:
            return False
        self.button("test")
        self.send("wait 10")
        return True

    def to_line(self, line, limit=16):
        for _ in range(limit):
            if self.tstate()["cursor"] == line:
                return True
            self.button("service")
        return self.tstate()["cursor"] == line

    def quit(self):
        self.stop()

    def kill(self):
        """Ended at once (SIGKILL, as a crash or a closed console would): the
        backup file must already hold what the game saved."""
        try:
            os.killpg(self.proc.pid, 9)
        except Exception:
            pass


def new_backup(args, name):
    path = os.path.abspath(os.path.join(args.work, name + ".bin"))
    for suf in ("", ".bak", ".new", ".broken", ".lock"):
        try:
            os.remove(path + suf)
        except FileNotFoundError:
            pass
    os.makedirs(os.path.dirname(path), exist_ok=True)
    return path


def boot(game, frames=900):
    """Past the boot to the attract loop (or wherever the game settles)."""
    game.send("wait %d" % frames)
    return game.status()


def diff(a, b, keys=None):
    return {k: (a[k], b[k]) for k in (keys or a) if a[k] != b[k]}


# ---------------------------------------------------------------- GAME OPTIONS

# OptionLine (JPN): field(s) and the values TEST steps through from the default
JPN_LINES = [
    ("cardRw", 1, lambda o: o["cardRw"]),
    ("steeringPower", 2, lambda o: o["steeringPower"]),
    ("camera", 3, lambda o: o["camera"]),
    ("coin", 4, lambda o: o["coin"]),
    ("vsBonus", 5, lambda o: o["vsBonus"]),
    ("itemButton", 6, lambda o: (o["itemButtonBlue"], o["itemButtonRed"])),
    ("cabinet", 0, lambda o: o["cabinet"]),
]
JPN_EXPECT = {
    "cabinet": [2, 3, 4, 1, 2],
    "cardRw": [0, 1, 0],
    "steeringPower": [0, 1, 2, 0],
    "camera": [0, 1, 0],
    "coin": [0, 1, 0],
    "vsBonus": [1, 0, 1],
    "itemButton": [(1, 0), (0, 1), (1, 1), (1, 0)],
}


def check_options(args):
    """GAME OPTIONS (JPN): every line stepped through all its values with
    TEST (wrap-around included), saved on EXIT, kept over a restart, applied
    at boot."""
    rep = Report("test_mode_settings.md")
    bk = new_backup(args, "options")
    probes = [
        {"name": "boot", "loc": "BootDispatcher.cpp:%d" % B.line_of("src/game/BootDispatcher.cpp",
                                                                  "    StrPcb_GetInstance()->SetIntensityMode(config->options.steeringPower);"),
         "vals": {"steer": "config->options.steeringPower", "camoff": "g_cameraOff", "cardoff": "g_cardRwOff"}},
        {"name": "bootcheck", "loc": "BootDispatcher.cpp:%d" % B.line_of(
            "src/game/BootDispatcher.cpp", "        g_bootCheckManager = new BootCheckManager(g_backupData.options.steeringPower != 0, card, other);"),
         "vals": {"wheel": "(int)(g_backupData.options.steeringPower != 0)", "card": "(int)card", "other": "(int)other"}},
    ]
    g = Game(args, "options1", bk, probes, card=True)
    try:
        boot(g)
        first = g.backup()
        rep.agree("a new backup memory starts with the defaults", not diff(first, {**first, **DEFAULTS}),
                  "differs: %s" % diff(first, {**first, **DEFAULTS}))
        if not g.enter_test() or not g.open_page(TOP["options"]):
            rep.unseen("GAME OPTIONS", "the page was not reached")
            return rep
        seen = {}
        for name, line, get in JPN_LINES:
            if name == "cabinet":
                # with a PCB ID other than 1 the cursor skips VS BONUS
                g.to_line(0)
                g.button("test")
                skip = []
                for _ in range(8):
                    g.button("service")
                    skip.append(g.tstate()["cursor"])
                g.to_line(0)
                g.button("test", 3)
                rep.agree("PCB ID other than 1: the cursor skips VS BONUS (line 5)", 5 not in skip,
                          "cursor lines with PCB ID 2: %s" % skip)
            if not g.to_line(line):
                seen[name] = "cursor did not reach line %d" % line
                continue
            vals = []
            for _ in range(len(JPN_EXPECT[name])):
                g.button("test")
                vals.append(get(g.backup()))
            seen[name] = vals
        for name, _, _ in JPN_LINES:
            rep.agree("GAME OPTIONS %s: TEST steps %s" % (name, JPN_EXPECT[name]), seen[name] == JPN_EXPECT[name],
                      "stepped %s" % (seen[name],))
        # leave everything on a value that is not the default, then EXIT
        want = {"cabinet": 1, "cardRw": 0, "steeringPower": 0, "camera": 0, "coin": 0, "vsBonus": 1,
                "itemButtonBlue": 0, "itemButtonRed": 1}
        # cabinet 2 (the last step) -> back to 1 takes 3 more presses, etc.
        fix = {"itemButton": (6, 1), "cabinet": (0, 3)}
        for name, (line, n) in fix.items():
            if n:
                g.to_line(line)
                g.button("test", n)
        now = g.backup()
        rep.agree("GAME OPTIONS can be left on %s" % want, not diff(now, {**now, **want}), "now %s" % {k: now[k] for k in want})
        before_exit = g.backup(shadow=True)
        g.to_line(7)
        g.button("test")
        g.send("wait 30")
        st = g.tstate()
        sh = g.backup(shadow=True)
        rep.agree("EXIT saves (published copy) and goes back to the top menu",
                  st["next"] == PAGE_TOP and not diff(sh, {**sh, **want}) and diff(before_exit, {**before_exit, **want}) != {},
                  "page %d; published copy %s" % (st["next"], {k: sh[k] for k in want}))
        time.sleep(0.5)     # the backup file is written 60 ms after the last change
    finally:
        g.kill()
    g2 = Game(args, "options2", bk, probes, card=True)
    try:
        boot(g2, 1500)
        again = g2.backup()
        flow = g2.status().get("flow")
    finally:
        g2.quit()
    rep.agree("after the game is killed half a second later and started again the settings are still there",
              not diff(again, {**again, **want}),
              "read back %s" % {k: again[k] for k in want})
    b = g2.records("boot", race_only=False)
    bc = g2.records("bootcheck", race_only=False)
    rep.agree("boot: CAMERA OFF sets g_cameraOff, CARD R/W OFF sets g_cardRwOff, STEERING POWER OFF skips the wheel check",
              bool(b) and b[0]["camoff"] == 1 and b[0]["cardoff"] == 1 and bool(bc) and bc[0]["wheel"] == 0
              and bc[0]["card"] == 0 and bc[0]["other"] == 0,
              "boot %s; boot check %s; flow after boot %s" % (b[:1], bc[:1], flow))
    return rep


# ---------------------------------------------------------------- SOUND

def boot_sound_probes():
    names = ("setSystemVolume", "setGameVolume", "setAttractVolume")
    return [{"name": n, "loc": "clSound::" + n, "vals": {"v": "volume"}} for n in names] + [
        {"name": "bus" + k, "loc": "clStream::setBus%sVolume" % k, "vals": {"v": "(int)volume"}} for k in "01"]


def check_sound(args):
    """SOUND SETTING: GAME and ATTRACT volume stepped 0..15 with TEST (15
    wraps to 0), saved on EXIT, kept over a restart and applied at boot as
    volume x 128 / 15 (edges 0 and 15)."""
    rep = Report("test_mode_settings.md")
    bk = new_backup(args, "sound")
    g = Game(args, "sound1", bk)
    try:
        boot(g)
        if not g.enter_test() or not g.open_page(TOP["sound"]):
            rep.unseen("SOUND SETTING", "the page was not reached")
            return rep
        steps = {}
        for name, line in (("volume", 0), ("attractVolume", 1)):
            g.to_line(line)
            vals = []
            for _ in range(17):
                g.button("test")
                vals.append(g.backup()[name])
            steps[name] = vals
        rep.agree("GAME volume: TEST steps 13, 14, 15, 0, 1, ... from 12",
                  steps["volume"] == [(12 + k) % 16 for k in range(1, 18)], "stepped %s" % steps["volume"])
        rep.agree("ATTRACT volume: TEST steps 9 ... 15, 0 ... from 8",
                  steps["attractVolume"] == [(8 + k) % 16 for k in range(1, 18)], "stepped %s" % steps["attractVolume"])
        # GAME at 0 (edge), ATTRACT at 15 (edge)
        g.to_line(0)
        g.button("test", (16 - g.backup()["volume"]) % 16)
        g.to_line(1)
        g.button("test", (15 - g.backup()["attractVolume"]) % 16)
        now = g.backup()
        g.to_line(7)
        g.button("test")
        g.send("wait 30")
        sh = g.backup(shadow=True)
        rep.agree("EXIT saves GAME 0 and ATTRACT 15", (now["volume"], now["attractVolume"], sh["volume"], sh["attractVolume"])
                  == (0, 15, 0, 15), "working %d/%d, published %d/%d" % (now["volume"], now["attractVolume"], sh["volume"],
                                                                         sh["attractVolume"]))
    finally:
        g.quit()
    g2 = Game(args, "sound2", bk, boot_sound_probes())
    try:
        boot(g2)
        again = g2.backup()
    finally:
        g2.quit()
    got = {n: [r["v"] for r in g2.records(n, race_only=False)][:1] for n in
           ("setSystemVolume", "setGameVolume", "setAttractVolume", "bus0", "bus1")}
    rep.agree("kept over a restart and applied at boot: system and game volume 0, attract 15 x 128 / 15 = 128; "
              "stream buses soundMode 0x78 and soundOption 0x3F",
              (again["volume"], again["attractVolume"]) == (0, 15) and got["setSystemVolume"] == got["setGameVolume"] == [0]
              and got["setAttractVolume"] == [128] and got["bus0"] == [0x78] and got["bus1"] == [0x3F],
              "read back %d/%d; set %s" % (again["volume"], again["attractVolume"], got))
    return rep


# ---------------------------------------------------------------- CARD COST

def call_i(game, name, *words):
    r = game.send("call %s i %s" % (name, " ".join(str(w) for w in words)))
    try:
        return int(r[1][0].split()[0], 0)
    except Exception:
        return r


def coin_costs(game):
    """What CreditMgr says each credit slot costs and still needs (no credit in)."""
    return {slot: (call_i(game, "CreditMgr_GetCoinsPerStart__Fi", slot), call_i(game, "CreditMgr_GetCoinsNeeded__Fi", slot))
            for slot in range(5)}


def check_cost(args):
    """CARD COST SETTING: BUY A CARD FREE and RENEW A CARD FREE toggled,
    saved, kept over a restart; with them on the card purchase and renewal
    cost and need no coin (CreditMgr), the game and next race still do."""
    rep = Report("test_mode_settings.md")
    bk = new_backup(args, "cost")
    g = Game(args, "cost1", bk, card=True)
    try:
        boot(g)
        before = coin_costs(g)
        if not g.enter_test() or not g.open_page(TOP["cost"]):
            rep.unseen("CARD COST SETTING", "the page was not reached")
            return rep
        seq = []
        for line in (0, 1):
            g.to_line(line)
            for _ in range(3):
                g.button("test")
                b = g.backup()
                seq.append((b["freeBuy"], b["freeRenew"]))
        rep.agree("TEST toggles BUY (line 1) and RENEW (line 2)", seq == [(1, 0), (0, 0), (1, 0), (1, 1), (1, 0), (1, 1)],
                  "(buy, renew) after each press: %s" % seq)
        g.to_line(2)
        g.button("test")
        g.send("wait 30")
        sh = g.backup(shadow=True)
        rep.agree("EXIT saves both on", (sh["freeBuy"], sh["freeRenew"]) == (1, 1), "published %s" % ((sh["freeBuy"], sh["freeRenew"]),))
    finally:
        g.quit()
    g2 = Game(args, "cost2", bk, card=True)
    try:
        boot(g2)
        again = g2.backup()
        after = coin_costs(g2)
    finally:
        g2.quit()
    rep.agree("kept over a restart; slots 2 (buy) and 3 (renew) then cost and need 0 coins, the others as before",
              (again["freeBuy"], again["freeRenew"]) == (1, 1) and after[2] == (0, 0) and after[3] == (0, 0)
              and all(after[k] == before[k] for k in (0, 1, 4)) and before[2] != (0, 0),
              "(per start, needed) by slot before %s, after %s" % (before, after))
    return rep


# ---------------------------------------------------------------- CLOSE SETTING

def calendar(game, wday, hour, minute):
    """An OSCalendarTime in the control port's scratch buffer."""
    at = int(game.send("scratch")[1][0].split()[0], 16)
    for i, v in enumerate((0, minute, hour, 1, 0, 2027, wday, 0, 0, 0)):
        game.send("w32 %s %d" % (hex(at + 4 * i), v))
    return at


def window_rule(sched, wday, hour, minute):
    """test_mode_settings.md: off from 10 minutes before to 10 minutes after
    the day's time (hour 0: none), also just after midnight for the previous
    day's."""
    now = hour * 60 + minute
    h, m = sched[wday]
    if h and h * 60 + m - 10 <= now <= h * 60 + m + 10:
        return 1
    if hour == 0:
        h, m = sched[(wday - 1) % 7]
        if h and h * 60 + m - 10 <= now + 1440 <= h * 60 + m + 10:
            return 1
    return 0


def check_close(args):
    """CLOSE SETTING: each day's hour stepped 0..24 (24 wraps to 0), minutes
    in steps of 15; saved and kept; the reader's window (in_window) for every
    minute of the week with times at the edges (0:15, 23:45, 24:00) against
    the rule on the page; in the attract loop the reader goes off inside the
    window."""
    rep = Report("test_mode_settings.md")
    bk = new_backup(args, "close")
    g = Game(args, "close1", bk, card=True)
    try:
        boot(g)
        if not g.enter_test() or not g.open_page(TOP["close"]):
            rep.unseen("CLOSE SETTING", "the page was not reached")
            return rep
        g.to_line(0)
        g.button("test")           # SUN: hour
        hours = []
        for _ in range(26):
            g.button("service")
            hours.append(g.backup()["hour0"])
        rep.agree("SERVICE steps the hour 1 ... 24 then OFF (0)", hours == [k % 25 for k in range(1, 27)], "hours %s" % hours)
        g.button("test")           # hour 1 -> minutes
        mins = []
        for _ in range(5):
            g.button("service")
            mins.append(g.backup()["minute0"])
        rep.agree("SERVICE steps the minutes 15, 30, 45, 0", mins == [15, 30, 45, 0, 15], "minutes %s" % mins)
        g.button("test")           # back to the day list
        # SUN 24:00, MON 0:15 (edge: just after midnight, the hour 0 means OFF,
        # so an hour of 0 with minutes is kept as OFF), TUE 23:45, SAT 12:30
        want = {0: (24, 0), 2: (23, 45), 6: (12, 30)}
        for day, (h, m) in want.items():
            g.to_line(day)
            g.button("test")
            cur = g.backup()["hour%d" % day]
            g.button("service", (h - cur) % 25)
            g.button("test")
            if h:
                cur = g.backup()["minute%d" % day]
                g.button("service", ((m - cur) // 15) % 4)
                g.button("test")
        b = g.backup()
        sched = [(b["hour%d" % d], b["minute%d" % d]) for d in range(7)]
        g.to_line(7)
        g.button("test")
        g.send("wait 30")
        sh = g.backup(shadow=True)
        rep.agree("set SUN 24:00, TUE 23:45, SAT 12:30 and EXIT saves them",
                  all(sched[d] == want[d] for d in want) and all(sched[d][0] == 0 for d in range(7) if d not in want)
                  and [(sh["hour%d" % d], sh["minute%d" % d]) for d in range(7)] == sched, "schedule %s" % sched)
    finally:
        g.quit()
    g2 = Game(args, "close2", bk, card=True)
    try:
        boot(g2)
        again = g2.backup()
        kept = [(again["hour%d" % d], again["minute%d" % d]) for d in range(7)]
        wrong = []
        n = 0
        for wday in range(7):
            for hour in range(24):
                for minute in range(0, 60, 1 if hour in (0, 11, 12, 13, 23) else 5):
                    at = calendar(g2, wday, hour, minute)
                    got = call_i(g2, "_ZL9in_windowP14OSCalendarTime", hex(at))
                    n += 1
                    if got != window_rule(kept, wday, hour, minute):
                        wrong.append((wday, hour, minute, got))
        gate = [g2.read(g2.sym(x), 1)[0] for x in ("g_cardRwOff", "g_scheduleGateValue")]
        # every day's time set to now (to the quarter hour): the attract loop
        # switches the reader off, and on again when the times are taken away
        t = time.localtime(time.time() + 450)
        h, m = t.tm_hour or 24, t.tm_min // 15 * 15
        for d in range(7):
            g2.set_field("hour%d" % d, h)
            g2.set_field("minute%d" % d, m)
        g2.send("wait 600")
        inside = g2.read(g2.sym("g_cardRwOff"), 1)[0]
        for d in range(7):
            g2.set_field("hour%d" % d, 0)
        g2.send("wait 600")
        outside = g2.read(g2.sym("g_cardRwOff"), 1)[0]
    finally:
        g2.quit()
    rep.agree("kept over a restart", kept == sched, "read back %s" % kept)
    rep.agree("the reader's window: 10 minutes either side of the day's time, past midnight for the day before",
              not wrong and n > 1000, "%d times tried, %d differ from the rule: %s" % (n, len(wrong), wrong[:12]))
    rep.agree("attract loop: the reader is on outside the windows, off inside one (every day set to %d:%02d), on again "
              "when the times are taken away" % (h, m), (gate[0], inside, outside) == (0, 1, 0),
              "g_cardRwOff at start %d (gate value %d), inside %d, after %d" % (gate[0], gate[1], inside, outside))
    return rep


# ---------------------------------------------------------------- DATA CLEAR

def fill_records(game):
    """Made-up bookkeeping, best times and names, so that a clear shows."""
    game.send("pause")
    base = game.sym("g_backupData")
    live = game.sym("g_playStats")   # the working copy that the game copies over the record's
    for off in range(0, 0x26C, 4):
        game.send("w32 %s %d" % (hex(live + off), 7))
    call_i(game, "PlayStats_PublishStatsBlockShadow__Fv")   # g_playStats into the record, as after a race
    for k in range(0, 2 * 9 * 2 * 2 * 50, 37):
        game.send("w32 %s %d" % (hex(base + 0x31E0 + 4 * k), struct.unpack("<I", struct.pack("<f", 61.25))[0]))
    for k in range(0, 0x31E0 - 0x4E0, 0x40):
        game.send("w32 %s %d" % (hex(base + 0x4E0 + k), 0x41414141))
    game.send("resume")


def no_clock(raw):
    """The play stats without totalPlaySeconds (the operation clock, which
    moves on its own while the game runs)."""
    return raw[4:]


def records_raw(game, shadow=False):
    base = game.sym("g_backupShadowCopy" if shadow else "g_backupData")
    return game.read(base + 0x4E0, 0x6A20 - 0x4E0)


def check_clear(args):
    """DATA CLEAR: HI-SCORE, BOOKKEEPING and BACKUP MEMORY INITIALIZE, each
    after NO first (nothing changes) and then YES; what each clears, that
    the rest stays, and that the result is kept over a restart."""
    rep = Report("test_mode_settings.md")
    fresh = Game(args, "clear0", new_backup(args, "clear0"))
    try:
        boot(fresh)
        default_records = records_raw(fresh)
        default_stats = no_clock(fresh.stats_raw())
        default_opts = fresh.backup()
    finally:
        fresh.quit()
    results = {}
    for line, what in ((0, "hiscore"), (1, "bookkeeping"), (2, "all")):
        bk = new_backup(args, "clear_" + what)
        g = Game(args, "clear_" + what, bk)
        try:
            boot(g)
            if not g.enter_test():
                rep.unseen("DATA CLEAR", "test menu not reached")
                return rep
            fill_records(g)
            g.set_field("volume", 3)
            g.set_field("cabinet", 3)
            g.send("wait 5")
            filled = (records_raw(g), no_clock(g.stats_raw()), g.backup())
            for _ in range(5):
                again = (records_raw(g), no_clock(g.stats_raw()), g.backup())
                if again[:2] == filled[:2]:
                    break
                say("  the filled records moved: stats words %s" % [(hex(i + 4), struct.unpack_from("<I", filled[1], i)[0],
                    struct.unpack_from("<I", again[1], i)[0]) for i in range(0, len(again[1]), 4) if again[1][i:i + 4] != filled[1][i:i + 4]][:8])
                filled = again
            g.open_page(TOP["clear"])
            g.to_line(line)
            g.button("test")           # the question, NO
            g.button("test")           # NO: nothing happens
            now = (records_raw(g), no_clock(g.stats_raw()))
            same = now == filled[:2]
            if not same:
                say("  NO changed: records %s, stats words %s" % (now[0] == filled[0], [
                    (hex(i + 4), struct.unpack_from("<I", now[1], i)[0]) for i in range(0, len(now[1]), 4)
                    if now[1][i:i + 4] != filled[1][i:i + 4]][:8]))
            g.button("test")           # the question again
            g.button("service")        # YES
            g.button("test")
            g.send("wait 120")
            after = (records_raw(g), no_clock(g.stats_raw()), g.backup())
            sub = g.tstate()["sub"]
            g.to_line(3)
            g.button("test")
            g.send("wait 30")
        finally:
            g.quit()
        g2 = Game(args, "clear_%s2" % what, bk)
        try:
            boot(g2)
            kept = (records_raw(g2), no_clock(g2.stats_raw()), g2.backup())
        finally:
            g2.quit()
        results[what] = (same, filled, after, kept, sub)
    same, filled, after, kept, sub = results["hiscore"]
    rep.agree("HI-SCORE INITIALIZE: NO leaves everything; YES puts the best times and names back to the defaults, "
              "bookkeeping and settings stay; kept over a restart",
              same and after[0] == default_records and after[1] == filled[1] and after[2]["volume"] == 3 and kept[:2] == after[:2],
              "NO changed nothing: %s; times/names default: %s; bookkeeping kept: %s (changed words at %s: %s); after restart same: %s" % (
                  same, after[0] == default_records, after[1] == filled[1],
                  [hex(i + 4) for i in range(0, len(after[1]), 4) if after[1][i:i + 4] != filled[1][i:i + 4]][:10],
                  [struct.unpack_from("<I", after[1], i)[0] for i in range(0, len(after[1]), 4) if after[1][i:i + 4] != filled[1][i:i + 4]][:10],
                  kept[:2] == after[:2]))
    same, filled, after, kept, sub = results["bookkeeping"]
    rep.agree("BOOKKEEPING INITIALIZE: YES clears the bookkeeping, best times and settings stay; kept over a restart",
              same and after[1] == default_stats and after[0] == filled[0] and after[2]["volume"] == 3
              and kept[1] == default_stats,
              "NO changed nothing: %s; stats default: %s (non-zero words %s); records kept: %s; after restart: %s" % (
                  same, after[1] == default_stats, [i for i in range(0, len(after[1]), 4) if after[1][i:i + 4] != default_stats[i:i + 4]][:10],
                  after[0] == filled[0], kept[1] == default_stats))
    same, filled, after, kept, sub = results["all"]
    od = {k: (after[2][k], default_opts[k]) for k in DEFAULTS if after[2][k] != default_opts[k]}
    rep.agree("BACKUP MEMORY INITIALIZE: YES puts settings, best times and bookkeeping back to the defaults; kept over a restart",
              same and after[0] == default_records and after[1] == default_stats and not od
              and kept[0] == default_records and kept[1] == default_stats and kept[2]["volume"] == 12,
              "settings not default %s; records default %s; stats default %s; after restart volume %d cabinet %d" % (
                  od, after[0] == default_records, after[1] == default_stats, kept[2]["volume"], kept[2]["cabinet"]))
    return rep


# ---------------------------------------------------------------- BOOKKEEPING AND BEST TIMES

STAT_NAMES = ["totalPlaySeconds", "playSeconds", "playCount", "coinsInserted", "serviceCredits", "nonCardPlays",
              "cardPlays", "cardBuys", "cardOuts", "freeCardServices", "cardRewrites", "gp50", "gp100", "gp150",
              "vs50", "vs100", "vs150", "ta100", "ta150", "grandPrixSeconds", "gpCardPlays", "allCups3rd50",
              "allCups3rd100", "allCups3rd150", "allCupsFinal50", "allCupsFinal100", "allCupsFinal150", "vsCardPlays",
              "vsPeers2", "vsPeers3", "vsPeers4", "pad"]
CUPS = ["Mr", "Dk", "Wc", "Pc", "Kp", "Rb", "Yi", "Dn"]
CHARS = ["Mario", "Luigi", "Peach", "Bowser", "Toad", "Wario", "Dk", "Yoshi", "Pacman", "MsPacman", "Blinky",
         "Mametch", "Waluigi"]


def stats_dict(raw):
    w = struct.unpack("<%dI" % (len(raw) // 4), raw)
    d = dict(zip(STAT_NAMES, w[:32]))
    for c, cup in enumerate(CUPS):
        for k in range(4):
            d["vs%s%d" % (cup, k)] = w[0x80 // 4 + 4 * c + k]
    d["taCardPlays"] = w[0x100 // 4]
    for c, cup in enumerate(CUPS):
        for k in range(4):
            d["ta%s%d.plays" % (cup, k)] = w[0x104 // 4 + 8 * c + 2 * k]
            d["ta%s%d.best" % (cup, k)] = w[0x104 // 4 + 8 * c + 2 * k + 1]
    for c, ch in enumerate(CHARS):
        d["char%s.card" % ch] = w[0x204 // 4 + 2 * c]
        d["char%s.nocard" % ch] = w[0x204 // 4 + 2 * c + 1]
    d.pop("pad")
    return d


def delta(a, b):
    return {k: b[k] - a[k] for k in a if b[k] != a[k]}


def live_stats(game):
    return stats_dict(game.read(game.sym("g_playStats"), 0x26C))


def race_ids(game):
    r = {}
    for n in ("g_gameMode", "g_ccClass", "g_cupId", "g_longRoundFlag", "g_reverseRoundFlag", "g_characterId"):
        r[n] = struct.unpack("<i", game.read(game.sym(n), 4))[0]
    return r


def play_until_attract(game, limit=600, presses=None, races=1, coin_at_continue=False):
    """From the attract loop: the coins are in; through the menus (item
    button, presses by scene), each race on autodrive, then on through the
    results until the attract loop is back. Returns the ids of each race."""
    end = time.time() + limit
    seen, in_race, ids = 0, False, []
    while time.time() < end:
        d = game.status()
        flow = d.get("flow")
        if flow == FLOW_RACE:
            if not in_race:
                in_race = True
                seen += 1
                game.send("wait 200", "autodrive on plain")
                ids.append(race_ids(game))
            time.sleep(1)
            continue
        if in_race:
            in_race = False
            if coin_at_continue and seen < races:
                game.send("coin")
        if flow == "3" and d.get("scene") == "2" and seen >= 1:
            return ids
        for cmd in (presses or {}).get(d.get("scene"), ["press item 4"]):
            game.send(cmd)
        game.send("wait 40")
    raise RuntimeError("%s: the attract loop did not come back" % game.name)


def check_book(args):
    """Bookkeeping and best times against what was played: a Grand Prix of
    two races (two coins, the second paid at the continue), then a time
    attack; each counter's change, the record of the time attack among the
    best times, all kept over a restart."""
    rep = Report("test_mode_settings.md")
    bk = new_backup(args, "book")
    ins = {"name": "insert", "loc": "TaRecord_InsertResult", "vals": {"time": "time", "cls": "g_ccClass", "cup": "g_cupId",
                                                                     "long": "g_longRoundFlag", "rev": "g_reverseRoundFlag",
                                                                     "kart": "kart"}}
    g = Game(args, "book1", bk, [B.MENU_PROBE, ins])
    try:
        boot(g)
        s0 = live_stats(g)
        g.send("coin", "coin", "wait 60")
        gp = play_until_attract(g, races=2)
        s1 = live_stats(g)
        g.send("coin", "wait 60")
        ta = play_until_attract(g, presses=B.TA_PRESSES)
        s2 = live_stats(g)
        g.send("wait 120")
        rec = g.backup(shadow=True)
        published = stats_dict(g.stats_raw(shadow=True))
        times = g.read(g.sym("g_backupData") + 0x31E0, 0x6A20 - 0x31E0)
        names = g.read(g.sym("g_backupData") + 0x4E0, 0x31E0 - 0x4E0)
    finally:
        g.quit()
    g2 = Game(args, "book2", bk)
    try:
        boot(g2, 300)
        kept = stats_dict(g2.stats_raw())
        times2 = g2.read(g2.sym("g_backupData") + 0x31E0, 0x6A20 - 0x31E0)
        names2 = g2.read(g2.sym("g_backupData") + 0x4E0, 0x31E0 - 0x4E0)
    finally:
        g2.quit()
    d1, d2 = delta(s0, s1), delta(s1, s2)
    cc = {0: "50", 1: "100", 2: "150"}
    rep.add("Grand Prix of %d races %s" % (len(gp), [(r["g_ccClass"], r["g_cupId"], r["g_characterId"]) for r in gp]), "measured",
            "changes: %s" % d1)
    if gp:
        r = gp[0]
        ch = CHARS[r["g_characterId"]] if 0 <= r["g_characterId"] < len(CHARS) else "?"
        rep.agree("Grand Prix: PLAY COUNT +1 per race paid (2), TOTAL COIN +2, GP %scc +1, NON CARD PLAY +1 and %s "
                  "non-card +1 at the game over, play time and GP time counted" % (cc.get(r["g_ccClass"]), ch),
                  d1.get("playCount") == 2 and d1.get("coinsInserted") == 2 and d1.get("gp" + cc.get(r["g_ccClass"], "?")) in (1, 2)
                  and d1.get("nonCardPlays") == 1 and d1.get("char%s.nocard" % ch) == 1 and d1.get("playSeconds", 0) > 0
                  and d1.get("grandPrixSeconds", 0) > 0, "as above")
    rep.add("time attack %s" % [(r["g_ccClass"], r["g_cupId"], r["g_longRoundFlag"], r["g_reverseRoundFlag"]) for r in ta],
            "measured", "changes: %s" % d2)
    if ta:
        r = ta[0]
        key = "ta%s%d.plays" % (CUPS[r["g_cupId"] - 1], r["g_longRoundFlag"] + 2 * r["g_reverseRoundFlag"]) if 1 <= r["g_cupId"] <= 8 else "?"
        rep.agree("time attack: PLAY COUNT +1, TA %scc +1, the round's plays +1 (%s)" % (cc.get(r["g_ccClass"]), key),
                  d2.get("playCount") == 1 and d2.get("ta" + cc.get(r["g_ccClass"], "?")) == 1 and d2.get(key) == 1, "as above")
    ins_r = g.records("insert", race_only=False)
    if ins_r:
        i = ins_r[-1]
        slot = (((i["cls"] - 1) * 9 + i["cup"]) * 2 + i["long"]) * 2 + i["rev"]
        row = struct.unpack_from("<50f", times, slot * 200)
        nrow = names[slot * 10 * 16:(slot + 1) * 10 * 16]
        pos = [k for k, t in enumerate(row) if abs(t - i["time"]) < 1e-3]
        name0 = nrow[16 * pos[0]:16 * pos[0] + 12].decode("utf-16-le", "replace").rstrip("\0") if pos and pos[0] < 10 else None
        rep.agree("the time attack's time (%.3f s) is in the round's 50 best times, in order, with its name among the first ten"
                  % i["time"], bool(pos) and list(row) == sorted(row) and name0 is not None,
                  "place %s; first times %s; name %r kart %s" % (pos, [round(t, 3) for t in row[:4]], name0,
                                                                  nrow[16 * pos[0] + 12] if pos and pos[0] < 10 else None))
    else:
        rep.unseen("time attack record", "TaRecord_InsertResult was not called")
    rep.agree("the bookkeeping reached the record and is kept over a restart (operation clock aside)",
              {k: v for k, v in published.items() if k != "totalPlaySeconds"} == {k: v for k, v in s2.items() if k != "totalPlaySeconds"}
              and {k: v for k, v in kept.items() if k != "totalPlaySeconds"} == {k: v for k, v in s2.items() if k != "totalPlaySeconds"},
              "record vs live %s; after restart %s" % (delta(s2, published), delta(s2, kept)))
    rep.agree("the best times and names are kept over a restart", times2 == times and names2 == names,
              "times same %s, names same %s" % (times2 == times, names2 == names))
    return rep


# ---------------------------------------------------------------- PCB ID AND THE PORT'S NETWORK VERSUS

def linked_pair(args, name, backups, env=None, probes=()):
    games = []
    for k in range(2):
        e = {"MKGP2PC_LINK_MODE": "network", "MKGP2PC_LINK_PORT": str(args.control + 310), "MKGP2PC_LINK_PACE": "0"}
        e.update(env or {})
        games.append(Game(args, "%s%d" % (name, k + 1), backups[k], probes, env=e, port_offset=k))
        time.sleep(3)
    return games


def versus_to_attract(games, limit=500):
    """Both copies: a coin, the entry screen, the menus, one versus race on
    autodrive, the results, until both are back in the attract loop."""
    for g in games:
        g.send("wait 600", "coin")
    end = time.time() + limit
    raced = [False, False]
    for g in games:
        g.cabinets = set()
    while time.time() < end:
        st = [g.status() for g in games]
        for g, d in zip(games, st):
            g.cabinets.add(int(d.get("cabinet", 0)))
        for k, (g, d) in enumerate(zip(games, st)):
            if d.get("flow") == FLOW_RACE:
                if not raced[k]:
                    raced[k] = True
                    g.send("autodrive on plain")
                continue
            if raced[k] and d.get("flow") == "3" and d.get("scene") == "2":
                continue
            g.send("press item 4")
        if all(raced) and all(d.get("flow") == "3" and d.get("scene") == "2" for d in st):
            return True
        time.sleep(0.7)
    return False


def check_netcab(args):
    """PCB ID and the PC version's network versus (port/patches/parts/clFlowTitle.inc
    gives the copy a free cabinet number): does the number it took stay in
    the saved settings after the game, and what does the test menu then
    allow?"""
    rep = Report("test_mode_settings.md")
    bks = [new_backup(args, "netcab%d" % k) for k in (1, 2)]
    games = linked_pair(args, "netcab", bks)
    try:
        for g in games:
            boot(g)
        before = [g.backup()["cabinet"] for g in games]
        done = versus_to_attract(games)
        during = [sorted(g.cabinets) for g in games]
        after = [(g.backup()["cabinet"], g.backup(shadow=True)["cabinet"]) for g in games]
        done2 = versus_to_attract(games)     # a second network game in the same run
        during2 = [sorted(g.cabinets) for g in games]
        after2 = [(g.backup()["cabinet"], g.backup(shadow=True)["cabinet"]) for g in games]
        for g in games:
            g.send("wait 120")
    finally:
        for g in games:
            g.quit()
    k2 = [k for k, a in enumerate(after + after2) if a[0] != 1]
    rep.add("two network versus games of two copies in a row (saved PCB ID 1 on both)", "measured",
            "races done %s, %s; PCB ID before %s; cabinet numbers seen %s, %s; after each game (working, saved copy) %s, %s" % (
                done, done2, before, during, during2, after, after2))
    if not k2:
        rep.agree("the copy that took cabinet 2 for the network games keeps its saved PCB ID", done and done2
                  and any(2 in c for c in during) and any(2 in c for c in during2), "no copy changed")
        return rep
    k = k2[0]
    g = Game(args, "netcab_after", bks[k])
    try:
        boot(g)
        cab = g.backup()["cabinet"]
        skip = None
        if g.enter_test() and g.open_page(TOP["options"]):
            skip = []
            for _ in range(8):
                g.button("service")
                skip.append(g.tstate()["cursor"])
    finally:
        g.quit()
    rep.agree("after the network game and a restart the copy is back to its own PCB ID (1)", cab == 1,
              "PCB ID read at the next start %d; GAME OPTIONS cursor lines %s (5 = VS BONUS)" % (cab, skip))
    return rep


# ---------------------------------------------------------------- ITEM BUTTON

def check_items(args):
    """ITEM BUTTON: BLUE&RED, BLUE, RED. In a race the item button (blue,
    the control port's `item`) and the cancel button (red) are pressed in
    turn; an item is used only with the buttons the setting names."""
    rep = Report("test_mode_settings.md")
    use = {"name": "use", "loc": "ItemSelect.cpp:%d" % B.line_of("src/game/ItemSelect.cpp",
                                                                "            if (UseItem(car, slot, value) == 1) {"),
           "vals": {"buttons": "buttons"}}
    choice = {"g_roundItemChoices[%d]" % i: "ITEM_DASH_KINOKO" for i in range(3)}
    results = {}
    for name, blue, red in (("both", 1, 1), ("blue", 1, 0), ("red", 0, 1)):
        g = Game(args, "items_" + name, new_backup(args, "items_" + name), [B.MENU_PROBE, use])
        phases = []
        try:
            boot(g, 300)
            g.set_field("itemButtonBlue", blue)
            g.set_field("itemButtonRed", red)
            g.to_race(choice)
            g.wait_race_started()
            g.send("autodrive on plain", "wait 120")
            for button in ("item", "cancel", "item", "cancel"):
                f0 = int(g.status()["retrace"])
                for _ in range(8):
                    g.send("press %s 4" % button, "wait 50")
                phases.append((button, f0, int(g.status()["retrace"])))
        finally:
            g.quit()
        recs = g.records("use")
        results[name] = {b: sum(1 for r in recs for (bb, f0, f1) in phases if bb == b and f0 <= r["f"] < f1) for b in ("item", "cancel")}
    want = {"both": (True, True), "blue": (True, False), "red": (False, True)}
    for name, (i_ok, c_ok) in want.items():
        got = results[name]
        rep.agree("ITEM BUTTON %s: items used with the blue button %s, with the red (cancel) button %s" % (
            name.upper(), "yes" if i_ok else "no", "yes" if c_ok else "no"),
            (got["item"] > 0) == i_ok and (got["cancel"] > 0) == c_ok, "uses while pressing blue %d, red %d" % (got["item"], got["cancel"]))
    return rep


# ---------------------------------------------------------------- CAMERA

def check_camera(args):
    """CAMERA: a network versus (the NamCam photo is offered in versus
    without a card) of a copy with CAMERA ON and one with CAMERA OFF; the
    photo screen (clFlowNamcam) is skipped only on the copy with it off."""
    rep = Report("test_mode_settings.md")
    src = "src/game/clFlowNamcam.cpp"
    probes = [{"name": "namcam", "loc": "clFlowNamcam.cpp:%d" % B.line_of(src, "    if (!allow || !CameraAvailable_Get() || CameraOff_Get() == 1) {"),
               "vals": {"allow": "allow", "available": "g_cameraAvailable", "off": "g_cameraOff", "mode": "g_gameMode"}}]
    bks = [new_backup(args, "camera%d" % k) for k in (1, 2)]
    games = linked_pair(args, "camera", bks, probes=probes, env={"MKGP2PC_CARD": "1", "MKGP2PC_CAMERA": "test"})
    try:
        for g in games:
            boot(g, 300)
        games[1].set_field("camera", 0)
        games[1].send("call CameraOff_Set__Fi v 1")   # what the test menu's EXIT does
        done = versus_to_attract(games)
    finally:
        for g in games:
            g.quit()
    got = [g.records("namcam", race_only=False) for g in games]
    rep.agree("versus: the photo screen is offered with CAMERA ON and skipped with CAMERA OFF",
              done and bool(got[0]) and bool(got[1]) and got[0][0]["off"] == 0 and got[0][0]["available"] == 1
              and got[1][0]["off"] == 1,
              "race done %s; at the photo screen: ON copy %s, OFF copy %s" % (done, got[0][:1], got[1][:1]))
    return rep


# ---------------------------------------------------------------- VS BONUS

def check_vsbonus(args):
    """VS BONUS with two linked copies: cabinet 1 on and cabinet 2 off, then
    the other way round. The winner of the versus race gets the next race
    free (clCSSceneAccolade) only when cabinet 1's setting is on."""
    rep = Report("test_mode_settings.md")
    src = "src/game/clCSSceneAccolade.cpp"
    probes = [{"name": "bonus", "loc": "clCSSceneAccolade.cpp:%d" % B.line_of(src, "                if (winnerIsLocal == 1 && VsBonus_IsEnabled() == 1) {"),
               "vals": {"winner": "winnerIsLocal", "own": "g_backupData.options.vsBonus", "cabinet": "g_backupData.options.cabinet"}},
              {"name": "free", "loc": "clCSSceneAccolade.cpp:%d" % B.line_of(src, "        g_continueChosen = 1;"),
               "vals": {"mode": "g_gameMode"}}]
    for name, (b1, b2) in (("host_on", (1, 0)), ("host_off", (0, 1))):
        bks = [new_backup(args, "vsbonus_%s%d" % (name, k)) for k in (1, 2)]
        games = linked_pair(args, "vsbonus_" + name, bks, probes=probes)
        try:
            for g in games:
                boot(g, 300)
            games[0].set_field("vsBonus", b1)
            games[1].set_field("vsBonus", b2)
            done = versus_to_attract(games, limit=420)
        finally:
            for g in games:
                g.quit()
        seen = [(g.records("bonus", race_only=False)[:1], len(g.records("free", race_only=False))) for g in games]
        winners = [k for k, (b, n) in enumerate(seen) if b and b[0]["winner"] == 1]
        free = [n for b, n in seen]
        want = [1 if (b1 and k in winners) else 0 for k in range(2)]
        rep.agree("VS BONUS cabinet 1 %s, cabinet 2 %s: the winner plays on free %s" % (
            "ON" if b1 else "OFF", "ON" if b2 else "OFF", "yes" if b1 else "no"),
            bool(winners) and [min(n, 1) for n in free] == want,
            "game back to attract %s; accolade %s; free continues by copy %s" % (done, [b for b, n in seen], free))
    return rep


# ---------------------------------------------------------------- COIN (prices in yen or coins) with the card costs

def gfx_env(args, k=0):
    import bug_check
    return bug_check.gfx_env(args, k)


def check_prices(args):
    """COIN (JPN: 100 YEN or 1 COIN) with BUY A CARD FREE off and on: the
    attract loop's coin line and the card screen's prices, as pictures
    (--gfx --shots DIR; without --gfx only the values the screens read)."""
    rep = Report("test_mode_settings.md")
    src = "src/game/clMnYesNoWindow.cpp"
    probes = [{"name": "needed", "loc": "CreditMgr_GetCoinsNeeded", "vals": {"slot": "slot", "coin": "g_backupData.options.coin",
                                                                          "free": "g_backupData.freeCard.buy"}, "every": 30}]
    shots = {}
    for coin in (1, 0):
        for free in (0, 1):
            name = "prices_%s_%s" % ("yen" if coin else "coin", "free" if free else "paid")
            g = Game(args, name, new_backup(args, name), [B.MENU_PROBE] + probes, env=dict(gfx_env(args), MKGP2PC_CARD="1"))
            try:
                def pic(tag, wait=0):
                    if wait:
                        g.send("wait %d" % wait)
                    if args.gfx and args.shots:
                        os.makedirs(args.shots, exist_ok=True)
                        p = os.path.abspath(os.path.join(args.shots, "%s_%s.png" % (name, tag)))
                        g.send("shot " + p)
                        shots["%s_%s" % (name, tag)] = p
                for _ in range(300):
                    d = g.status()
                    if d.get("flow") == "3" and d.get("scene") == "2":
                        break
                    g.send("wait 30")
                g.set_field("coin", coin)
                g.set_field("freeBuy", free)
                pic("attract1", 200)
                pic("attract2", 45)
                g.send("coin")
                pic("coin1", 60)
                pic("coin2", 45)
                for _ in range(60):
                    d = g.status()
                    if d.get("scene") == "9":
                        break
                    g.send("press item 4", "wait 40")
                pic("card", 240)
                g.send("press item 4")      # NO (no card): the card can be bought
                pic("buy1", 120)
                pic("buy2", 60)
                costs = coin_costs(g)
            finally:
                g.quit()
            rep.add("COIN %s, BUY A CARD FREE %s" % ("100 YEN" if coin else "1 COIN", "ON" if free else "OFF"), "measured",
                    "card screen reached %s; (per start, needed) by slot %s" % (d.get("scene") == "9", costs))
    if shots:
        rep.add("pictures", "measured", ", ".join(sorted(shots.values())))
    return rep


# ---------------------------------------------------------------- PCB ID AND THE NUMBER OF CABINETS

def check_cabinets(args):
    """PCB ID with the number of cabinets, as the arcade program links them
    (MKGP2PC_LINK_MODE=arcade, the number from the settings): 1 and 3 (a
    gap), 2 alone, and two copies both set to 1. Each copy gets a coin and
    the item button; seen is who links, who plays alone, and that every copy
    comes back to the attract loop."""
    rep = Report("test_mode_settings.md")
    cases = (("1+3", [1, 3]), ("2 alone", [2]), ("1+1", [1, 1]))
    for name, ids in cases:
        games = []
        try:
            for k, pcb in enumerate(ids):
                bk = new_backup(args, "cab_%s_%d" % (name.replace("+", "_").replace(" ", "_"), k))
                g = Game(args, "cab_%s_%d" % (name.replace("+", "_").replace(" ", "_"), k), bk,
                         env={"MKGP2PC_LINK_MODE": "arcade", "MKGP2PC_LINK_PORT": str(args.control + 320),
                              "MKGP2PC_LINK_PACE": "0", "MKGP2PC_PCB_ID": str(pcb)}, port_offset=k)
                games.append(g)
                time.sleep(2)
            for g in games:
                boot(g, 300)
            for g in games:
                g.send("wait 300", "coin")
            end = time.time() + 420
            raced = [False] * len(games)
            scenes = [set() for _ in games]
            back = [False] * len(games)
            while time.time() < end and not all(back):
                for k, g in enumerate(games):
                    d = g.status()
                    scenes[k].add(int(d.get("scene", -1)))
                    if d.get("flow") == FLOW_RACE:
                        if not raced[k]:
                            raced[k] = True
                            g.send("autodrive on plain")
                        continue
                    if d.get("link_error") == "1":
                        back[k] = "link error"
                        continue
                    if raced[k] and d.get("flow") == "3" and d.get("scene") == "2":
                        back[k] = True
                        continue
                    g.send("press item 4")
                time.sleep(0.7)
        finally:
            for g in games:
                g.quit()
        linked = [bool(s & {7, 25, 39}) for s in scenes]   # the entry screen, the versus course select, BT_PLEASE
        logs = []
        for g in games:
            with open(os.path.join(g.work, "gdb.txt"), errors="replace") as f:
                logs.append([ln.strip() for ln in f if ln.startswith("link:") and ("in use" in ln or "cabinet" in ln)][:3])
        rep.add("PCB ID %s" % name, "measured", "raced %s; versus screens %s; back in the attract loop %s; log %s" % (
            raced, linked, back, logs))
        if name == "1+3":
            rep.agree("PCB ID 1 and 3: the two link and race each other, both come back", all(raced) and all(linked)
                      and all(b is True for b in back), "see above")
        elif name == "2 alone":
            rep.agree("PCB ID 2 with no cabinet 1: plays alone and comes back", raced == [True] and back == [True], "see above")
        else:
            rep.agree("two copies both PCB ID 1: nothing hangs (each plays, alone or linked, and comes back)",
                      all(raced) and all(b is True for b in back), "see above")
    return rep


# ---------------------------------------------------------------- REGION

def check_region(args):
    """The region (no test menu line sets it, and a new backup is always
    JPN: Backup_LoadFromMemoryOrInit): a record saying ENG(A) or ENG, kept
    over a restart. The top menu and GAME OPTIONS of that region stepped
    through; a Grand Prix race with the card reader fitted: is the card
    screen shown, which speed unit, the play counted as a card-less play."""
    rep = Report("test_mode_settings.md")
    tach = {"name": "tach", "loc": "Tachometer.cpp:%d" % B.line_of("src/game/Tachometer.cpp",
                                                                  "    g_tachUnit = g_backupData.options.speedKmh;"),
            "vals": {"kmh": "g_backupData.options.speedKmh"}}
    for region, label in ((1, "ENG(A)"), (2, "ENG")):
        bk = new_backup(args, "region%d" % region)
        g = Game(args, "region%d_set" % region, bk, card=True)
        try:
            boot(g, 300)
            for _ in range(20):
                g.set_field("region", region)
                call_i(g, "Backup_PublishShadowCopy__Fv")   # refused while the library is busy
                if g.backup(shadow=True)["region"] == region:
                    break
                g.send("wait 10")
            g.send("wait 30")
        finally:
            g.quit()
        g = Game(args, "region%d" % region, bk, [B.MENU_PROBE, tach], card=True)
        try:
            boot(g)
            kept = g.backup()["region"]
            card_play = call_i(g, "IsCardPlayAvailable__Fv")
            top, opts, steps = [], [], {}
            if g.enter_test():
                for _ in range(12):
                    g.button("service")
                    top.append(g.tstate()["top"])
                g.to_line_top = None
                while g.tstate()["top"] != 0:
                    g.button("service")
                g.button("test")
                g.send("wait 10")
                for _ in range(10):
                    g.button("service")
                    opts.append(g.tstate()["cursor"])
                last = 8 if region == 1 else 6
                names = ["PCB ID", "GAME MODE", "CARD R/W", "STEERING POWER", "CAMERA", "SPEEDOMETER", "VS BONUS",
                         "ITEM BUTTON"] if region == 1 else ["PCB ID", "STEERING POWER", "CAMERA", "SPEEDOMETER", "VS BONUS",
                                                             "ITEM BUTTON"]
                for line, n in enumerate(names):
                    if n == "PCB ID":
                        continue
                    if not g.to_line(line):
                        steps[n] = "not reachable"
                        continue
                    seq = []
                    for _ in range(2):
                        b0 = g.backup()
                        g.button("test")
                        b1 = g.backup()
                        seq.append({k: (b0[k], b1[k]) for k in DEFAULTS if b0[k] != b1[k]})
                    steps[n] = seq
                g.to_line(last)
                g.button("test")
                g.send("wait 30")
            # leave test mode (top menu EXIT) and play
            while g.tstate()["top"] != TOP["exit"] and g.status().get("flow") == FLOW_TEST:
                g.button("service")
            g.button("test")
            g.send("wait 300")
            for _ in range(100):
                d = g.status()
                if d.get("flow") == "3" and d.get("scene") == "2":
                    break
                g.send("wait 60")
            s0 = live_stats(g)
            g.send("coin", "wait 60")
            play_until_attract(g)
            s1 = live_stats(g)
        finally:
            g.quit()
        scenes = []
        with open(os.path.join(g.work, "gdb.txt"), errors="replace") as f:
            for ln in f:
                if ln.startswith("nav: screen"):
                    scenes.append(ln.split()[-1])
        t = [r["kmh"] for r in g.records("tach", race_only=False)]
        rep.add("region %s" % label, "measured", "kept %s; IsCardPlayAvailable %s; top menu cursor %s; GAME OPTIONS cursor %s; "
                "TEST on each line %s; screens %s; speed unit km/h %s; stats change %s" % (
                    kept, card_play, top, opts, steps, scenes[-12:], t[:1], delta(s0, s1)))
        if region == 2:
            rep.agree("ENG: kept; no card play; the top menu skips the three card lines (4-6); GAME OPTIONS of ENG; the race "
                      "counts as a play without card", kept == 2 and card_play == 0 and not ({4, 5, 6} & set(top))
                      and delta(s0, s1).get("nonCardPlays") == 1, "see above (the card screen, 9, still comes when the "
                      "record has CARD R/W on, which only a record written as JPN has)")
        else:
            rep.agree("ENG(A): kept; card play with GAME MODE and CARD R/W on; the card screen comes", kept == 1
                      and card_play == 1 and "9" in scenes[-12:], "see above")
    return rep


# ---------------------------------------------------------------- CREDITS OVER A RESTART

def check_credits(args):
    """Coins put in and not yet played: the system record of the backup
    memory keeps them (amsys), but the game's boot asks AmSys_Init to clear
    them (BootDispatcher: clearCoin), so a restart loses them, as on the
    cabinet. The first coin starts a game at once; two are left over."""
    rep = Report("backup_memory.md")
    bk = new_backup(args, "credits")
    g = Game(args, "credits1", bk)
    try:
        boot(g)
        g.send("coin", "coin", "coin", "wait 120")
        before = call_i(g, "CreditMgr_GetCoinCount__Fbi", 1, 0)
        book = live_stats(g)["coinsInserted"]
        time.sleep(0.5)
    finally:
        g.quit()
    g = Game(args, "credits2", bk)
    try:
        boot(g)
        after = call_i(g, "CreditMgr_GetCoinCount__Fbi", 1, 0)
        book2 = stats_dict(g.stats_raw())["coinsInserted"]
    finally:
        g.quit()
    rep.agree("three coins: one starts the game, two are left; after a restart none (cleared at boot), TOTAL COIN 3 kept",
              before == 2 and after == 0 and book == 3 and book2 == 3,
              "coins before %s, after the restart %s; TOTAL COIN %s, after %s" % (before, after, book, book2))
    return rep


CHECKS = {
    "options": check_options,
    "sound": check_sound,
    "cost": check_cost,
    "close": check_close,
    "clear": check_clear,
    "book": check_book,
    "netcab": check_netcab,
    "items": check_items,
    "camera": check_camera,
    "vsbonus": check_vsbonus,
    "prices": check_prices,
    "cabinets": check_cabinets,
    "region": check_region,
    "credits": check_credits,
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("checks", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO", ""))
    ap.add_argument("--exe", default=os.path.join(B.ROOT, "build", "pc-census", "mkgp2-nogfx"))
    ap.add_argument("--work", default=os.path.join(B.ROOT, "build", "settings_check"))
    ap.add_argument("--control", type=int, default=31950)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--gfx", action="store_true", help="the graphics build (--exe) on an Xvfb display")
    ap.add_argument("--shots", help="pictures of the screens a check names (with --gfx)")
    ap.add_argument("--display", type=int, default=77)
    args = ap.parse_args()
    if args.list or not args.checks:
        for k, f in CHECKS.items():
            print(f"{k:12} {f.__doc__.splitlines()[0]}")
        return 0
    bad = 0
    try:
        for k in args.checks:
            say(k)
            rep = CHECKS[k](args)
            bad += sum(1 for r in rep.lines if r[1] == "DIFFERS")
    finally:
        for x in getattr(args, "_xvfb", []):
            try:
                os.killpg(x.pid, 9)
            except Exception:
                pass
    say("%d lines differ" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
