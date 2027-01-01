#!/usr/bin/env python3
"""Client of the development control port of mkgp2-pc (docs/port/control.md).

The game listens only when it was started with MKGP2PC_CONTROL=<port>, and
only on 127.0.0.1, so this runs on the PC the game runs on.

Command line: every argument is one command, sent in order; the answers are
printed. The exit code is 1 when a command was answered with an error.

    python3 port/tools/mkgp2ctl.py -p 29701 status
    python3 port/tools/mkgp2ctl.py -p 29701 "press item" "wait 180" "shot C:/tmp/a.jpg"
    python3 port/tools/mkgp2ctl.py -p 29701 -p 29702 karts      # the same to two copies

As an MCP server (stdio), for a coding agent:

    python3 port/tools/mkgp2ctl.py --mcp

with the tools mkgp2_send (commands to one copy) and mkgp2_screenshot (the
picture of one copy, returned as an image). Only the standard library is
used.
"""
import argparse
import base64
import json
import os
import socket
import sys
import tempfile

DEFAULT_PORT = 29701


class ControlError(Exception):
    pass


class Control:
    def __init__(self, port=DEFAULT_PORT, host="127.0.0.1", timeout=120.0):
        try:
            self.sock = socket.create_connection((host, port), timeout=5)
        except OSError as e:
            raise ControlError(f"no game answers on {host}:{port} ({e}); was it started with MKGP2PC_CONTROL={port}?")
        self.sock.settimeout(timeout)
        self.buf = b""
        self.sock.sendall(b"mkgp2ctl\n")
        ok, _, why = self._answer()
        if not ok:
            raise ControlError(f"{host}:{port} is not a mkgp2-pc control port ({why})")

    def close(self):
        self.sock.close()

    def _line(self):
        while b"\n" not in self.buf:
            try:
                part = self.sock.recv(65536)
            except socket.timeout:
                raise ControlError("no answer in time (is the game paused, or in a long load?)")
            if not part:
                raise ControlError("the game closed the connection")
            self.buf += part
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode("utf-8", "replace").rstrip("\r")

    def _answer(self):
        lines = []
        while True:
            line = self._line()
            if line.startswith("= "):
                lines.append(line[2:])
            elif line == "ok" or line.startswith("ok "):
                return True, lines, line[3:]
            elif line.startswith("error"):
                return False, lines, line[6:]
            else:
                lines.append(line)

    def send(self, command):
        """One command. Returns (ok, lines, error text)."""
        if "\n" in command or "\r" in command:
            raise ControlError("a command is one line")
        self.sock.sendall(command.encode("utf-8") + b"\n")
        return self._answer()


def run_commands(port, commands, host="127.0.0.1", timeout=120.0):
    """Sends the commands to one copy; stops at the first error. Returns (text, ok)."""
    out = []
    ok = True
    c = Control(port, host, timeout)
    try:
        for command in commands:
            out.append(f"> {command}")
            try:
                good, lines, why = c.send(command)
            except ControlError as e:
                good, lines, why = False, [], str(e)
            out.extend(lines)
            if not good:
                out.append(f"error: {why}")
                ok = False
                break
    finally:
        c.close()
    return "\n".join(out), ok


def screenshot(port, host="127.0.0.1", timeout=120.0):
    """The picture of one copy as JPEG bytes."""
    fd, path = tempfile.mkstemp(prefix="mkgp2ctl_", suffix=".jpg")
    os.close(fd)
    try:
        c = Control(port, host, timeout)
        try:
            good, _, why = c.send("shot " + path.replace("\\", "/"))
        finally:
            c.close()
        if not good:
            raise ControlError(why)
        with open(path, "rb") as f:
            data = f.read()
        if not data:
            raise ControlError("the game wrote an empty picture")
        return data
    finally:
        try:
            os.remove(path)
        except OSError:
            pass


# ---- MCP (stdio, one JSON-RPC message per line) -----------------------------
PORT_SCHEMA = {"type": "integer", "description": "Control port of the copy to talk to: the number given in MKGP2PC_CONTROL "
                                                "when that copy was started (for example 29701 for the first copy, 29702 for the second)."}
TOOLS = [
    {
        "name": "mkgp2_send",
        "description": "Send commands to one running copy of mkgp2-pc through its development control port and return the answers. "
                       "Commands (one string each): status | karts | overlay | press <button> [frames] | hold <button> | release <button|all> | "
                       "steer <-1..1> | accel <0..1> | brake <0..1> | autodrive on|off (the kart follows the course by itself during a race, uses its items and hops in the turns; 'autodrive on plain': wheel and accelerator only) | clock hold|run (stop the race's TIME for a test) | path [first count] | wait <frames> | pause | resume | step | coin | card | back | menu | dump | "
                       "debug | sym <name> | read|u32|u16|f32 <symbol[+offset]|address> [count] | quit. "
                       "Buttons: item (also 'decide' in menus), cancel, left, right, accel, brake, test, service, devup, devdown, devstart, devsub. "
                       "The game runs at 60 frames a second; 'wait' holds the following commands back until that many frames have passed.",
        "inputSchema": {
            "type": "object",
            "properties": {"port": PORT_SCHEMA, "commands": {"type": "array", "items": {"type": "string"}, "minItems": 1}},
            "required": ["port", "commands"],
        },
    },
    {
        "name": "mkgp2_screenshot",
        "description": "The picture one running copy of mkgp2-pc shows now, as a JPEG image (at most 1280 wide). "
                       "Works without the window having the focus.",
        "inputSchema": {"type": "object", "properties": {"port": PORT_SCHEMA}, "required": ["port"]},
    },
]


def mcp_call(name, args):
    try:
        port = int(args.get("port", DEFAULT_PORT))
        if name == "mkgp2_send":
            text, ok = run_commands(port, [str(c) for c in args.get("commands", [])])
            return {"content": [{"type": "text", "text": text}], "isError": not ok}
        if name == "mkgp2_screenshot":
            data = screenshot(port)
            return {"content": [{"type": "image", "data": base64.b64encode(data).decode("ascii"), "mimeType": "image/jpeg"}]}
        return {"content": [{"type": "text", "text": f"unknown tool {name}"}], "isError": True}
    except (ControlError, OSError, ValueError) as e:
        return {"content": [{"type": "text", "text": str(e)}], "isError": True}


def mcp_serve():
    for raw in sys.stdin.buffer:
        raw = raw.strip()
        if not raw:
            continue
        try:
            msg = json.loads(raw)
        except ValueError:
            continue
        method, ident = msg.get("method"), msg.get("id")
        if ident is None:
            continue  # a notification: nothing to answer
        if method == "initialize":
            version = (msg.get("params") or {}).get("protocolVersion", "2024-11-05")
            result = {"protocolVersion": version, "capabilities": {"tools": {}},
                      "serverInfo": {"name": "mkgp2ctl", "version": "1"}}
        elif method == "tools/list":
            result = {"tools": TOOLS}
        elif method == "tools/call":
            params = msg.get("params") or {}
            result = mcp_call(params.get("name"), params.get("arguments") or {})
        elif method == "ping":
            result = {}
        else:
            reply = {"jsonrpc": "2.0", "id": ident, "error": {"code": -32601, "message": f"unknown method {method}"}}
            sys.stdout.write(json.dumps(reply) + "\n")
            sys.stdout.flush()
            continue
        sys.stdout.write(json.dumps({"jsonrpc": "2.0", "id": ident, "result": result}) + "\n")
        sys.stdout.flush()


def main():
    ap = argparse.ArgumentParser(description="Client of the development control port of mkgp2-pc (docs/port/control.md).")
    ap.add_argument("-p", "--port", type=int, action="append",
                    help=f"control port of the copy (MKGP2PC_CONTROL); several -p send the same commands to each (default {DEFAULT_PORT})")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--timeout", type=float, default=120.0, help="seconds to wait for one answer")
    ap.add_argument("--mcp", action="store_true", help="serve MCP on stdin/stdout instead")
    ap.add_argument("commands", nargs="*", help='commands, one per argument: status "press item" "wait 60"')
    a = ap.parse_args()
    if a.mcp:
        mcp_serve()
        return 0
    if not a.commands:
        ap.error("no command (try: help)")
    code = 0
    ports = a.port or [DEFAULT_PORT]
    for port in ports:
        try:
            text, ok = run_commands(port, a.commands, a.host, a.timeout)
        except ControlError as e:
            text, ok = f"error: {e}", False
        if len(ports) > 1:
            print(f"[{port}]")
        print(text)
        code |= 0 if ok else 1
    return code


if __name__ == "__main__":
    sys.exit(main())
