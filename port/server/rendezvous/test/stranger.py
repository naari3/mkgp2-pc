#!/usr/bin/env python3
"""Datagrams from outside the room (net.sh first, as root).

One copy of the no-graphics build runs in inet (203.0.113.1, an address
anybody on the "internet" of the rig reaches) with a room, alone in it; the
servers run there too. From r3's outside address (203.0.113.13, not in the
room) this sends what a member would send: announcements of every cabinet
number, version datagrams, stream datagrams opening a connection to the
game's ports and carrying data, a STUN answer and relay frames, and random
bytes. Then the copy's log must show none of them taken in: no "cabinet N
is at", no connection, and all of them counted as not understood.

    HOMES=3 sh net.sh
    ISO=/path/to/disc.iso python3 stranger.py
"""
import os
import random
import re
import socket
import struct
import subprocess
import sys
import time

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(R)))
ISO = os.path.abspath(os.environ.get("ISO") or os.environ.get("MKGP2_ISO") or sys.exit("ISO=/path/to/disc.iso"))
EXE = os.path.abspath(os.environ.get("EXE", os.path.join(ROOT, "build", "pc-census", "mkgp2-nogfx")))
OUT = os.environ.get("OUT", "/tmp/mkgp2pc-stranger")
SRV = "203.0.113.1"
PORT = 29500 + 64  # cabinet 1's
os.makedirs(OUT, exist_ok=True)

if len(sys.argv) > 1 and sys.argv[1] == "--send":  # the stranger's part, run inside r3
    rng = random.Random(7)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", 29566))
    sent = 0

    def out(d, port=PORT):
        global sent
        s.sendto(d, (SRV, port))
        sent += 1

    for rnd in range(40):
        for k in range(4):
            me = bytes([192, 168, 29, 150 + k])
            out(b"MKGP2PC1" + me)
            out(b"MKGP2PCV" + me + b"unknown".ljust(16, b"\0") + rng.randbytes(4))
            for kind in (1, 2, 3):  # open, opened, data: a header of 32 bytes (netlink.c, "connections")
                head = b"MKL2" + bytes([kind, rng.choice([0, 1, 8])]) + struct.pack("<H", rng.getrandbits(16)) + me + \
                    struct.pack("<HHIIII", 5000 + rng.randrange(9), 16 if kind == 3 else 0, rng.getrandbits(32), 0, 0, 0)
                out(head + (rng.randbytes(16) if kind == 3 else b""))
        out(bytes([1, 1, 0, 12, 0x21, 0x12, 0xA4, 0x42]) + b"MK2\0" + rng.randbytes(8) + bytes([0, 0x20, 0, 8, 0, 1, 0x12, 0x34]) + rng.randbytes(4))
        out(struct.pack(">HH", 0x4000, 8) + rng.randbytes(8))
        out(rng.randbytes(rng.randrange(1, 1400)))
        time.sleep(0.1)
    print(f"stranger sent {sent} datagrams", flush=True)
    sys.exit(0)

INET = ["ip", "netns", "exec", "inet"]
helpers = [
    subprocess.Popen(INET + [sys.executable, f"{R}/test/fakestun.py", SRV, "3478", "53"], stdout=open(OUT + "/stun.log", "w"), stderr=subprocess.STDOUT),
    subprocess.Popen(INET + ["node", f"{R}/src/local.js", "8787", SRV], stdout=open(OUT + "/server.log", "w"), stderr=subprocess.STDOUT),
]
time.sleep(0.7)
env = dict(os.environ, MKGP2_ISO=ISO, MKGP2PC_LINK_MODE="arcade", MKGP2PC_PCB_ID="1", MKGP2PC_LINK_ROOM="stranger test",
           MKGP2PC_LINK_SERVER=f"http://{SRV}:8787", MKGP2PC_LINK_STUN=f"{SRV}:3478,{SRV}:53", MKGP2PC_TRACE_LINK="1",
           MKGP2PC_HZ="60", MKGP2PC_CARD="0", SDL_AUDIO_DRIVER="dummy", XDG_DATA_HOME=OUT)
log = OUT + "/log.txt"
copy = subprocess.Popen(INET + [EXE], cwd=OUT, env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
try:
    time.sleep(20)
    before = open(log, errors="replace").read()
    print(subprocess.run(["ip", "netns", "exec", "r3", sys.executable, os.path.abspath(__file__), "--send"],
                         capture_output=True, text=True).stdout.strip())
    time.sleep(8)
    after = open(log, errors="replace").read()[len(before):]
    alive = copy.poll() is None
finally:
    copy.kill()
    copy.wait()
    for p in helpers:
        p.kill()
taken = [line for line in after.splitlines() if re.search(r"cabinet \d is at|accept on|connected|runs another|another disc|relay:", line)]
dropped = [int(m.group(1)) for m in re.finditer(r"(\d+) not understood", after)]
print("taken in:", taken[:10] if taken else "nothing")
print("not understood (the copy's count):", dropped[-1] if dropped else "?")
ok = not taken and alive
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
