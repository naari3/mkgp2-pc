#!/usr/bin/env python3
"""Broken datagrams between two linked copies (docs/port/census.md 83).

    python3 port/tools/link_garble.py --iso ISO [--exe EXE] [--seed 1] [--secs 600] [--rate 0.02] [--modes all]

Two copies of the game in network versus, each told (MKGP2PC_LINK_PEERS)
that the other one is at a port of this script, which passes every datagram
on and spoils some of them on the way: --rate of them, from the moment the
second copy is up. Then games in a row (a coin, the item button until both
are in the race, the automatic driver, back to the attract loop or the link
error screen) until --secs is over. What can happen to a datagram (--modes,
comma-separated, default all):

  flip     random bytes of the game's stream (after the 32-byte header) changed
  value    one 1, 2 or 4-byte place of the stream set to 0, -1, 0x7F.., 0x80..
           or a random number: out-of-range numbers, kart and cabinet
           indexes, courses, items, laps, player counts
  field    one field of a game message set to a value out of its range: the
           stream is followed per connection, so the field is a real one (the
           cabinet's state: character, course, class, kart, items, name,
           title, inputs; the race frame: inputs, positions, item slots and
           results, CPU items and targets, ranks, laps, time; the display
           block's index; the host's snapshot: course, item, positions,
           characters, voice; the sync table; the card), ints to 0, -1, the
           ends of their type or just past the valid ones, floats to NaN,
           infinities and huge numbers
  frame    a game message's length set to 0, 1..3, one more or less, or larger
           than the receive buffer
  header   a header field changed: kind, flags, connection, port, offsets, clocks
  size     cut short or made longer
  order    held back and sent after the next ones, or sent twice
  inject   a datagram of our own as well: announcements and version datagrams
           with wrong numbers or sizes, a header with nothing behind it, random
           bytes, a STUN answer, a relay frame, from this port or from another
  stranger the same kinds of datagram, and the passing one itself, sent from
           127.0.0.2, an address the copies were never told about, claiming
           to be the other cabinet

A run FAILS when a copy ends, stops answering on its control port, or its
log has a sanitizer report (AddressSanitizer, "runtime error:"). Made for the
sanitizer build (build/pc-census-san/mkgp2-nogfx); every copy runs with
ASAN_OPTIONS=halt_on_error=0 so that it goes on after a report. Reports
listed in --known (port/tools/link_garble_known.txt: those a run with
nothing spoilt has too) are not counted. After a game that ended on the link
error screen both copies are started again.

--values (with --rate 0) prints the values every field had instead: what the
game itself sends, for the checks on the receiving side.

Logs: WORK/SEED/cab1, cab2 (log.txt, then log1.txt and on after each restart)
and garble.txt (what was done to which datagram, and when).
"""
import argparse
import os
import random
import re
import select
import socket
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
MODES = ["flip", "value", "field", "frame", "header", "size", "order", "inject", "stranger"]

# The game's messages (u16 type, u16 size with the header, payload; host byte
# order): place in the payload, kind (b/h/i unsigned-ish ints of 1/2/4 bytes,
# f a float). src/game/PCBCheck.cpp, include/game/types/PcbLinkSlot.h,
# CommRing.h, PcbSyncTable.h.
FIELDS = {
    1: [(0, "i"), (0, "b"), (1, "b"), (4, "b"), (5, "b"), (6, "b"), (7, "b"), (0x0C, "f"), (0x10, "h"), (0x12, "h"), (0x14, "h"),
        (0x16, "h"), (0x20, "h"), (0x22, "h"), (0x24, "h"), (0x26, "b"), (0x27, "b"), (0x28, "b"), (0x2C, "f"), (0x30, "f"),
        (0x34, "f"), (0x38, "i"), (0x4E, "b")],
    2: [(k * 0x28 + o, t) for k in range(4) for o, t in ((0, "f"), (4, "f"), (8, "f"), (0x0C, "i"), (0x10, "f"), (0x14, "f"),
                                                           (0x18, "f"), (0x1C, "f"), (0x20, "h"), (0x22, "b"), (0x24, "h"))] +
       [(0xA0 + j * 0x18 + o, t) for j in range(2) for o, t in ((0, "f"), (4, "f"), (8, "f"), (0x0C, "f"), (0x10, "f"),
                                                                (0x14, "h"), (0x16, "b"), (0x17, "b"))] +
       [(0xD0, "f"), (0xD4, "b"), (0xD5, "b"), (0xD6, "b"), (0xD7, "b"), (0xD8, "b"), (0xD9, "b")],
    3: [(0, "i")],
    4: [(0, "h"), (0, "b"), (1, "b"), (2, "b"), (4, "i"), (8, "b"), (9, "b"), (0x0A, "b"), (0x0B, "b"), (0x0C, "b"),
        (0x11, "b"), (0x15, "b"), (0x16, "b"), (0x18, "h"), (0x1A, "b"), (0x1B, "b")],
    5: [(0, "b"), (1, "b"), (4, "b"), (5, "b"), (8, "f"), (0x0C, "f"), (0x18, "b")],
    6: [(o, "b") for o in range(0x45)] + [(o, "h") for o in range(0, 0x44, 2)],
}
SIZES = {1: 0x54, 2: 0xDC, 3: 0x204, 4: 0x1C, 5: 0x1C, 6: 0x45}
HEADER = 32


def status(c):
    lines = c.send("status")[1]
    return {m.group(1): m.group(2) for m in re.finditer(r"(\w+) (-?[\d.]+)", " ".join(lines))}


class Garbler:
    """Two UDP ports on 127.0.0.1: `a` is where copy 1 sends for cabinet 2,
    `b` where copy 2 sends for cabinet 1. A datagram that comes to one
    leaves from the other towards the copy last heard there."""

    def __init__(self, rng, rate, modes, log):
        self.rng, self.rate, self.modes, self.log = rng, rate, modes, log
        self.a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.x = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)  # the stranger
        for s in (self.a, self.b):
            s.bind(("127.0.0.1", 0))
        self.x.bind(("127.0.0.2", 0))  # another address than the one the copies were given
        self.seen = {self.a: None, self.b: None}  # where copy 1 / copy 2 send from
        self.held = []
        self.streams = {}  # (socket, connection, opener) -> [bytes so far, next message at]
        self.values = {}   # (type, place, kind) -> values seen in unspoilt messages (--values)
        self.armed = False
        self.stop = False
        self.counts = {}
        self.passed = 0
        self.t0 = time.time()

    def note(self, what):
        self.counts[what] = self.counts.get(what, 0) + 1
        self.log.write(f"{time.time() - self.t0:9.3f} {what}\n")

    def other(self, s):
        return self.b if s is self.a else self.a

    def send(self, out, d):
        to = self.seen[out]  # the copy that sends to `out` is the one it speaks to
        if to is not None:
            try:
                out.sendto(d, to)
            except OSError:
                pass

    def value(self):
        r = self.rng
        w = r.choice([1, 2, 4])
        v = r.choice([0, (1 << (8 * w)) - 1, (1 << (8 * w - 1)) - 1, 1 << (8 * w - 1), r.getrandbits(8 * w), r.randrange(4, 64)])
        return v.to_bytes(w, r.choice(["little", "big"])), w

    def injected(self, d):
        """A datagram of our own, given one that just passed (for its header)."""
        r = self.rng
        kind = r.randrange(9)
        if kind == 0:   # an announcement with any cabinet address
            return "announce", b"MKGP2PC1" + bytes([192, 168, 29, r.choice([150, 151, 152, 153, 154, 255, 0, r.getrandbits(8)])])
        if kind == 1:   # an announcement of the wrong size
            return "announce-size", b"MKGP2PC1" + r.randbytes(r.choice([0, 1, 3, 5, 20]))
        if kind == 2:   # a version datagram, garbage or of the wrong size
            n = r.choice([32, 32, 31, 33, 12, 64])
            return "version", (b"MKGP2PCV" + bytes([192, 168, 29, r.choice([150, 151, 152, 153, 160])]) + r.randbytes(64))[:n]
        if kind == 3:   # a stream header with nothing or too much behind it
            if len(d) >= HEADER and d[:4] == b"MKL2":
                h = bytearray(d[:HEADER])
                struct.pack_into("<H", h, 14, r.choice([0, 1, 1200, 1201, 0xFFFF]))
                return "bare-header", bytes(h) + r.randbytes(r.choice([0, 0, 5, 40]))
            return "bare-header", b"MKL2" + r.randbytes(HEADER - 4)
        if kind == 4:
            return "random", r.randbytes(r.randrange(0, 1500))
        if kind == 5:   # a STUN binding answer with a garbled body
            return "stun", bytes([1, 1]) + struct.pack(">H", r.choice([0, 8, 12, 400, 0xFFFF])) + bytes([0x21, 0x12, 0xA4, 0x42]) + b"MK2" + r.randbytes(9 + r.randrange(0, 60))
        if kind == 6:   # a TURN channel frame (only the relay server's are read)
            return "turn-channel", struct.pack(">HH", 0x4000 + r.randrange(0, 8), r.choice([0, 4, 1400, 0xFFFF])) + r.randbytes(r.randrange(0, 64))
        if kind == 7:   # a TURN data indication
            return "turn-data", struct.pack(">HH", 0x0017, r.choice([0, 12, 200, 0xFFFF])) + bytes([0x21, 0x12, 0xA4, 0x42]) + r.randbytes(12 + r.randrange(0, 60))
        return "old-stream", b"MKL1" + r.randbytes(r.randrange(0, 80))  # another kind of stream

    def follow(self, out, d):
        """The messages that start in the new bytes of stream datagram d and
        end in it: [(place in d, type, size)]."""
        if len(d) <= HEADER or d[:4] != b"MKL2" or d[4] != 3:
            return []
        length, = struct.unpack_from("<H", d, 14)
        offset, = struct.unpack_from("<I", d, 16)
        if HEADER + length != len(d) or length == 0:
            return []
        key = (out, d[6:8], d[5] & 8)
        st = self.streams.setdefault(key, [bytearray(), 0])
        data, have = st[0], len(st[0])
        if offset > have or offset + length <= have:
            return []
        data += d[HEADER + have - offset:]
        found = []
        while st[1] + 4 <= len(data):
            kind, size = struct.unpack_from("<HH", data, st[1])
            if size < 4:
                st[1] = 1 << 40   # lost the thread (only after a spoilt length)
                break
            if st[1] >= have and st[1] + size <= offset + length:
                found.append((HEADER + st[1] - offset, kind, size))
                if kind in FIELDS and size == SIZES[kind] + 4:
                    for place, t in FIELDS[kind]:
                        v = struct.unpack_from({"b": "<B", "h": "<H", "i": "<I", "f": "<f"}[t], data, st[1] + 4 + place)[0]
                        seen = self.values.setdefault((kind, place, t), set())
                        if len(seen) < 64:
                            seen.add(v)
            if st[1] + size > len(data):
                break
            st[1] += size
        return found

    def spoil_message(self, d, mode, found):
        r = self.rng
        b = bytearray(d)
        at, kind, size = r.choice(found)
        if mode == "frame":
            v = r.choice([0, 1, 2, 3, size - 1, size + 1, size + 4, 0xA000, 0xFFFF])
            struct.pack_into("<H", b, at + 2, v & 0xFFFF)
            return bytes(b), f"frame type {kind} size {v}"
        if kind not in FIELDS or size != SIZES[kind] + 4:
            return None, None
        place, t = r.choice(FIELDS[kind])
        if t == "f":
            v = struct.pack("<f", r.choice([float("nan"), float("inf"), float("-inf"), 1e30, -1e30, 3e9, -3e9]))
        else:
            w = {"b": 1, "h": 2, "i": 4}[t]
            v = r.choice([0, (1 << 8 * w) - 1, (1 << 8 * w - 1) - 1, 1 << 8 * w - 1, r.randrange(4, 64), r.randrange(0, 1 << 8 * w)])
            v = v.to_bytes(w, "little")
        b[at + 4 + place:at + 4 + place + len(v)] = v
        return bytes(b), f"field type {kind} +{place:#x} = {v.hex()}"

    def spoil(self, d, mode):
        """The datagram as it goes on, and a name (None: passed unchanged)."""
        r = self.rng
        b = bytearray(d)
        stream = len(b) > HEADER and b[:4] == b"MKL2"
        if mode == "flip" and stream:
            for _ in range(r.choice([1, 1, 2, 4, 16])):
                b[r.randrange(HEADER, len(b))] = r.getrandbits(8)
            return bytes(b), "flip"
        if mode == "value" and stream:
            v, w = self.value()
            if len(b) - HEADER >= w:
                at = r.randrange(HEADER, len(b) - w + 1)
                b[at:at + w] = v
            return bytes(b), "value"
        if mode == "header" and len(b) >= HEADER:
            at = r.choice([4, 5, 6, 8, 11, 12, 14, 16, 20, 24, 28])
            v, w = self.value()
            b[at:at + w] = v
            return bytes(b[:len(d)]), f"header@{at}"
        if mode == "size":
            if r.random() < 0.5 and len(b) > 1:
                return bytes(b[:r.randrange(0, len(b))]), "cut"
            return bytes(b) + r.randbytes(r.randrange(1, 200)), "longer"
        if mode == "order":
            if r.random() < 0.5:
                return d + b"", "twice"
            return None, "held"
        return d, None

    def loop(self):
        socks = [self.a, self.b, self.x]
        while not self.stop:
            ready, _, _ = select.select(socks, [], [], 0.05)
            for s in ready:
                try:
                    d, src = s.recvfrom(4096)
                except OSError:
                    continue
                if s is self.x:
                    continue
                if self.seen[s] != src:
                    self.note(f"copy {1 if s is self.a else 2} sends from port {src[1]}")
                    self.counts.pop(f"copy {1 if s is self.a else 2} sends from port {src[1]}")
                self.seen[s] = src
                self.passed += 1
                out = self.other(s)
                found = self.follow(out, d)
                if not self.armed or self.rng.random() >= self.rate:
                    self.send(out, d)
                    self.release(out)
                    continue
                mode = self.rng.choice(self.modes)
                if mode in ("inject", "stranger"):
                    what, extra = self.injected(d)
                    self.send(out, d)
                    if mode == "inject":
                        self.send(out, extra)
                    else:
                        to = self.seen[out]
                        if to is not None:
                            try:
                                self.x.sendto(extra, to)
                                self.x.sendto(self.spoil(d, self.rng.choice(["flip", "value", "header"]))[0], to)
                            except OSError:
                                pass
                    self.note(f"{mode} {what}")
                    continue
                if mode in ("field", "frame"):
                    spoiled, what = self.spoil_message(d, mode, found) if found else (None, None)
                else:
                    spoiled, what = self.spoil(d, mode)
                if what is None:
                    self.send(out, d)
                    continue
                self.note(what)
                if what == "twice":
                    self.send(out, d)
                    self.send(out, d)
                elif what == "held":
                    self.held.append((out, d, self.rng.randrange(1, 6)))
                else:
                    self.send(out, spoiled)
                self.release(out)

    def release(self, out):
        keep = []
        for o, d, n in self.held:
            if o is out:
                n -= 1
                if n <= 0:
                    self.send(o, d)
                    continue
            keep.append((o, d, n))
        self.held = keep


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "pc-census-san", "mkgp2-nogfx"))
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--secs", type=float, default=600)
    ap.add_argument("--rate", type=float, default=0.02, help="share of the datagrams spoilt")
    ap.add_argument("--modes", default="all")
    ap.add_argument("--values", action="store_true", help="print the values every field of the game's messages had")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "link_garble"))
    ap.add_argument("--known", default=os.path.join(HERE, "link_garble_known.txt"),
                    help="reports the game makes without any spoilt datagram (file:line, or 'kind in function')")
    ap.add_argument("--link-port", type=int, default=29600)
    ap.add_argument("--control", type=int, default=29861)
    args = ap.parse_args()
    if not args.iso:
        ap.error("no disc image: --iso or MKGP2_ISO")
    modes = MODES if args.modes == "all" else args.modes.split(",")
    for m in modes:
        if m not in MODES:
            ap.error(f"no mode {m}")
    work = os.path.join(args.work, str(args.seed))
    os.makedirs(work, exist_ok=True)
    rng = random.Random(args.seed)
    glog = open(os.path.join(work, "garble.txt"), "w", buffering=1)
    g = Garbler(rng, args.rate, modes, glog)
    th = threading.Thread(target=g.loop, daemon=True)
    th.start()
    procs, cs, logs = [], [], []

    def start(k, run=0):
        d = os.path.join(work, f"cab{k + 1}")
        os.makedirs(d, exist_ok=True)
        via = (g.a if k == 0 else g.b).getsockname()[1]
        env = dict(os.environ, MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_LINK_MODE="network", MKGP2PC_PCB_ID=str(k + 1), MKGP2PC_TRACE_LINK="1",
                   MKGP2PC_LINK_PORT=str(args.link_port), MKGP2PC_LINK_PEERS=f"{2 - k}=127.0.0.1:{via}",
                   MKGP2PC_CONTROL=str(args.control + k), MKGP2PC_CARD="0", MKGP2PC_HZ="60", SDL_AUDIO_DRIVER="dummy",
                   XDG_DATA_HOME=d, ASAN_OPTIONS="halt_on_error=0:detect_leaks=0", UBSAN_OPTIONS="print_stacktrace=1")
        logs.append(os.path.join(d, f"log{run or ''}.txt"))
        p = subprocess.Popen([os.path.abspath(args.exe)], cwd=d, env=env, stdout=open(logs[-1], "w"),
                             stderr=subprocess.STDOUT)
        if run:
            procs[k] = p
        else:
            procs.append(p)
        for _ in range(240):
            try:
                c = Control(port=args.control + k, timeout=120.0)
                if run:
                    cs[k] = c
                else:
                    cs.append(c)
                return
            except Exception:
                if p.poll() is not None:
                    raise SystemExit(f"copy {k + 1} ended at start")
                time.sleep(0.5)
        raise SystemExit(f"copy {k + 1}: no control port")

    def restart(run):
        """Both copies again from the start after a link error screen, so that
        the next game is not one that never links for another reason."""
        g.armed = False
        for k, p in enumerate(procs):
            if p.poll() is not None:
                return  # reported below
            p.terminate()
        for p in procs:
            try:
                p.wait(timeout=30)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        g.seen = {g.a: None, g.b: None}
        g.streams = {}
        for k in range(2):
            start(k, run)
            cs[k].send("wait 600")
        g.armed = True

    known = set()
    if os.path.exists(args.known):
        known = {l.split("#")[0].strip() for l in open(args.known)} - {""}

    def reports():
        """Sanitizer reports not in --known, one line each: 'file:line message'
        or 'AddressSanitizer: kind in function'."""
        out = []
        for k, f in enumerate(logs):
            lines = open(f, errors="replace").read().splitlines()
            for i, line in enumerate(lines):
                m = re.search(r"([\w./-]+):(\d+):\d+: runtime error: (.*)", line)
                if m:
                    key = f"{os.path.basename(m.group(1))}:{m.group(2)}"
                    what = m.group(3)
                elif "ERROR: AddressSanitizer:" in line:
                    kind = line.split("AddressSanitizer: ")[1].split(" ")[0]
                    fn = "?"
                    for frame in lines[i + 1:i + 30]:
                        fm = re.match(r"\s+#\d+ 0x[0-9a-f]+ in (\S+)", frame)
                        if fm and not re.match(r"(__asan|__interceptor|mem(cpy|move|set)|str)", fm.group(1)):
                            fn = fm.group(1)
                            break
                    key = f"{kind} in {fn}"
                    what = ""
                else:
                    continue
                if key not in known:
                    out.append(f"copy {k % 2 + 1}: {key} {what}".rstrip())
        return out

    fail = None
    games = linked = errors = 0
    t0 = time.time()
    try:
        start(0)
        cs[0].send("wait 600")
        start(1)
        cs[1].send("wait 600")
        g.armed = True
        while time.time() - t0 < args.secs and fail is None:
            games += 1
            errored = False
            for c in cs:
                c.send("coin")
            for c in cs:
                c.send("wait 300")
            t1 = time.time()
            while time.time() - t1 < 120:
                sts = [status(c) for c in cs]
                if all(s.get("flow") == "4" for s in sts) or any(s.get("link_error") == "1" for s in sts):
                    break
                for c in cs:
                    c.send("press item 4")
                cs[0].send("wait 30")
            sts = [status(c) for c in cs]
            if all(s.get("flow") == "4" for s in sts):
                linked += 1
                for c in cs:
                    c.send("autodrive on")
            t1 = time.time()
            while time.time() - t1 < 400 and time.time() - t0 < args.secs:
                time.sleep(2)
                if any(p.poll() is not None for p in procs):
                    break
                sts = [status(c) for c in cs]
                if any(s.get("link_error") == "1" for s in sts):
                    errors += 1
                    errored = True
                    break
                for c in cs:
                    c.send("press item 4")
                if all(s.get("flow") == "3" and s.get("scene") == "2" for s in sts):
                    break
            for k, p in enumerate(procs):
                if p.poll() is not None:
                    fail = f"copy {k + 1} ENDED (status {p.returncode})"
            if reports():
                fail = "sanitizer report"
            if fail is None and errored:
                restart(games)
            print(f"{time.time() - t0:6.0f} s: game {games}, {linked} in the race together, {errors} link error screens, "
                  f"{sum(g.counts.values())} of {g.passed} datagrams spoilt", flush=True)
    except (OSError, ConnectionError, TimeoutError) as e:
        fail = f"a copy stopped answering ({e})"
    finally:
        g.stop = True
        for p in procs:
            p.kill()
        for p in procs:
            p.wait()
    rep = reports()
    for line in sorted(set(rep))[:20]:
        print(line)
    if args.values:
        for (kind, place, t), seen in sorted(g.values.items()):
            vs = sorted(seen, key=lambda v: (v != v, v))
            print(f"type {kind} +{place:#04x} {t}: {len(vs)}{'+' if len(vs) >= 64 else ''} values, {vs[:12]}{' ...' if len(vs) > 12 else ''}")
    print("spoilt:", ", ".join(f"{k} {v}" for k, v in sorted(g.counts.items())))
    if fail is None and rep:
        fail = "sanitizer report"
    print(f"seed {args.seed}: " + ("PASS" if fail is None else "FAIL: " + fail) + f" ({games} games, {linked} raced linked)")
    return 0 if fail is None else 1


if __name__ == "__main__":
    sys.exit(main())
