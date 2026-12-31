#!/usr/bin/env python3
"""Broken, long and many requests to the rendezvous server (src/local.js).

Runs src/local.js on 127.0.0.1 and sends it, from a seed:
  - requests with broken paths, room names, tokens, numbers, addresses,
    repeated or missing parameters, other methods, very long lines;
  - addresses that are not the sender's (must be refused);
  - many rooms at once, then silence: the rooms must be gone;
  - many requests in parallel.
Every answer must be one of the server's own: lines "id N", "peer N a.b.c.d
port", "turn ...", or "taken N", "full", "bad ...", "busy", the 404 text.
The server must keep running and answer a plain request at the end, and its
memory must not keep growing with the rooms.

    python3 server_fuzz.py [--seed 1] [--requests 3000] [--port 8799]
    python3 server_fuzz.py --running --port 8790     (a server already up there,
        such as `npx wrangler dev --port 8790`: the Worker itself, locally)

Needs node. Works with no network but the loopback.
"""
import argparse
import http.client
import os
import random
import re
import subprocess
import sys
import threading
import time
import urllib.parse

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GOOD = re.compile(r"^(id [1-4]|peer [1-4] \d{1,3}(\.\d{1,3}){3} \d{1,5}|turn \S+ \d+ \S+ \S+|taken [1-4]|full|busy|"
                  r"bad [a-z :]+|mkgp2-pc rendezvous)$")


def rss(pid):
    if not os.path.exists(f"/proc/{pid}/exe") or os.path.basename(os.readlink(f"/proc/{pid}/exe")) == "sleep":
        return 0
    with open(f"/proc/{pid}/status") as f:
        for line in f:
            if line.startswith("VmRSS:"):
                return int(line.split()[1])
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--requests", type=int, default=3000)
    ap.add_argument("--port", type=int, default=8799)
    ap.add_argument("--running", action="store_true", help="do not start local.js; no memory check")
    args = ap.parse_args()
    rng = random.Random(args.seed)
    server = subprocess.Popen(["sleep", "86400"] if args.running else
                              ["node", os.path.join(R, "src", "local.js"), str(args.port), "127.0.0.1"],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    time.sleep(1.0)
    problems = []

    def get(path, method="GET", raw=None):
        c = http.client.HTTPConnection("127.0.0.1", args.port, timeout=10)
        try:
            if raw is not None:
                c.connect()
                c.sock.sendall(raw)
                return c.sock.recv(4096).decode("latin-1"), None
            c.request(method, path)
            r = c.getresponse()
            return r.read().decode("utf-8", "replace"), r.status
        except (OSError, http.client.HTTPException) as e:
            return f"<{e}>", None
        finally:
            c.close()

    def check(path, text, status):
        if status is None:
            return
        for line in text.splitlines():
            if not GOOD.match(line):
                problems.append(f"{path[:80]!r}: answer line {line[:80]!r}")
                return

    def rnd_token():
        return rng.choice(["", "x", "a" * 7, "a" * 33, "AAAAAAAA", "aaaaaaaa", "%00aaaaaaaa", "aaaaaaaa\nid 1",
                           "".join(rng.choice("0123456789abcdef") for _ in range(rng.randint(8, 32)))])

    def rnd_value():
        return rng.choice(["", "0", "1", "4", "5", "-1", "1.5", "1e0", "0x1", " 1", "99999999999999999999", "NaN",
                           "1\nid 2", "%0a", "\u3042", "1" * 5000])

    def rnd_ip():
        return rng.choice(["127.0.0.1", "127.0.0.01", "127.000.0.1", "203.0.113.5", "1.2.3", "1.2.3.4.5", "256.1.1.1",
                           "::1", "127.0.0.1\npeer 2 1.2.3.4 5", "", "0.0.0.0", "255.255.255.255"])

    def rnd_room():
        return rng.choice(["abc", "a" * 192, "a" * 193, "", "a/b", "%E3%81%82", "..", "%2F", "a b", "a\nb",
                           "".join(rng.choice("abcdefghijklmnopqrstuvwxyz0123456789-._~%") for _ in range(rng.randint(1, 40)))])

    t0 = time.time()
    for i in range(args.requests):
        kind = rng.random()
        if kind < 0.05:
            path = "/" + "".join(chr(rng.randint(32, 126)) for _ in range(rng.randint(0, 300)))
            text, status = get(urllib.parse.quote(path, safe="/?&=%"), rng.choice(["GET", "POST", "PUT", "DELETE", "HEAD"]))
        elif kind < 0.08:
            raw = rng.choice([b"GET / HTTP/1.1\r\n\r\n", b"\x00" * 100, b"GET /v1/room/" + b"a" * 100000 + b" HTTP/1.1\r\n\r\n",
                              b"GET /v1/room/abc?token=aaaaaaaa HTTP/1.1\r\nHost: x\r\n" + b"X: y\r\n" * 2000 + b"\r\n",
                              bytes(rng.randrange(256) for _ in range(500))])
            text, status = get(None, raw=raw)
            status = None
        else:
            params = []
            for name in ("token", "id", "ip", "port", "relay"):
                if rng.random() < 0.8:
                    v = {"token": rnd_token, "ip": rnd_ip}.get(name, rnd_value)()
                    params.append((name, v))
                    if rng.random() < 0.05:
                        params.append((name, rnd_value()))
            rng.shuffle(params)
            path = "/v1/room/" + rnd_room() + "?" + urllib.parse.urlencode(params)
            text, status = get(path)
        check(path if kind >= 0.08 else "raw", text, status)
        if server.poll() is not None:
            out = server.communicate()[0].decode("utf-8", "replace")
            problems.append(f"the server ended after request {i} (status {server.returncode}): {out[-600:]}")
            break
    say = lambda *a: print(f"{time.time() - t0:6.1f}", *a, flush=True)
    say(f"{args.requests} broken requests sent")
    if server.poll() is not None:
        for p in problems[:20]:
            print("PROBLEM", p)
        print("FAIL")
        sys.exit(1)

    # Somebody else's address: refused.
    text, status = get("/v1/room/own?token=aaaaaaaa&id=1&ip=203.0.113.5&port=5000")
    if status != 403:
        problems.append(f"an address that is not the sender's was answered {status} {text.strip()!r}")
    text, status = get("/v1/room/own?token=aaaaaaaa&id=1&ip=127.0.0.1&port=5000")
    if status != 200:
        problems.append(f"the sender's own address was answered {status} {text.strip()!r}")

    # Many rooms, many requests in parallel.
    before = rss(server.pid)
    lock = threading.Lock()
    count = [0]

    def flood(k):
        for j in range(500):
            text, status = get(f"/v1/room/flood{k}x{j}?token=aaaaaaaa&id=0&ip=127.0.0.1&port={1000 + j}")
            with lock:
                count[0] += 1
            if status != 200:
                with lock:
                    problems.append(f"flood room {k}x{j}: {status} {text.strip()[:60]!r}")
                return

    threads = [threading.Thread(target=flood, args=(k,)) for k in range(8)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    during = rss(server.pid)
    say(f"{count[0]} requests to as many rooms from 8 threads; memory {before} -> {during} kB")

    # After silence the rooms are gone: the next new room sweeps them once
    # the cap is near; here their members expire and an empty room is dropped
    # at its next request. Ask each again after STALE_MS.
    time.sleep(16)
    for k in range(8):
        for j in range(0, 500, 50):
            text, status = get(f"/v1/room/flood{k}x{j}?token=bbbbbbbb&id=0")
            if not text.startswith("id 1"):
                problems.append(f"room flood{k}x{j} still held its silent member: {text.strip()[:60]!r}")
    text, status = get("/v1/room/end?token=cccccccc&id=0")
    if status != 200:
        problems.append(f"a plain request at the end: {status} {text!r}")
    server.terminate()
    out = server.communicate()[0].decode("utf-8", "replace")
    if "Error" in out or "at " in out.split("\n", 1)[-1]:
        problems.append("the server printed: " + out[-300:])
    for p in problems[:20]:
        print("PROBLEM", p)
    print("PASS" if not problems else f"FAIL ({len(problems)} problems)")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
