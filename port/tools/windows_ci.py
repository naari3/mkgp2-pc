#!/usr/bin/env python3
"""What only Windows itself can answer and needs no disc image, in one go.

    python port\\tools\\windows_ci.py [--dist build\\pc-gfx-win\\dist] [--only save,save_place,place,net,launcher,devices]

After port\\windows\\build.ps1 (its toolchain is used, and SDL from its tree).
Side by side: save_check.py (with a full disk where a small one can be made,
which takes an administrator), net_check.py (with Node), launcher_check.py
(with the built game), device_check.py, place_check.py (the settings
program in awkward places) and save_check.py once more in a long folder
with Japanese, spaces and emoji. Two minutes. Runs in CI
(.github/workflows/port.yml; docs/port/build.md, "What CI runs on Windows").
Nothing of the game's, and nothing leaves the computer.
"""
import argparse
import concurrent.futures
import glob
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


class SmallDisk:
    """A disk of 16 MB in a file, or None where that is not allowed."""
    def __init__(self):
        self.folder = tempfile.mkdtemp()
        self.file, self.at = os.path.join(self.folder, "small.vhd"), os.path.join(self.folder, "disk")
        os.mkdir(self.at)
        r = self.diskpart(f'create vdisk file="{self.file}" maximum=16 type=fixed\nselect vdisk file="{self.file}"\nattach vdisk\n'
                          f'create partition primary\nformat fs=fat quick\nassign mount="{self.at}"\n')
        self.ok = r.returncode == 0
        if not self.ok:
            print("no small disk for the full-disk check: " + " ".join(r.stdout.split())[-300:])

    def diskpart(self, text):
        script = os.path.join(self.folder, "script.txt")
        with open(script, "w") as f:
            f.write(text)
        return subprocess.run(["diskpart", "/s", script], capture_output=True, text=True, errors="replace")

    def end(self):
        self.diskpart(f'select vdisk file="{self.file}"\ndetach vdisk\n')


def long_folder(length):
    d = os.path.join(ROOT, "build", "save_place")
    while len(d) < length - 24:
        d = os.path.join(d, "セーブ 😀 é")
    return os.path.join(d, "x" * max(1, length - len(d) - 1))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dist", default=os.path.join(ROOT, "build", "pc-gfx-win", "dist"))
    ap.add_argument("--only", default="save,save_place,place,net,launcher,devices")
    ap.add_argument("--limit", type=int, default=400, help="seconds for each")
    args = ap.parse_args()
    only = args.only.split(",")
    env = dict(os.environ, PYTHONUTF8="1", PYTHONUNBUFFERED="1")
    tools = sorted(glob.glob(os.path.join(ROOT, "build", "toolchain", "*", "mingw32", "bin")))
    if tools:
        env["PATH"] = tools[-1] + os.pathsep + env["PATH"]
    disk = SmallDisk() if "save" in only else None
    parts = {
        "save": ["save_check.py", "--kills", "25"] + (["--small-disk", disk.at] if disk and disk.ok else []),
        # the card and the backup memory in a folder of 170 characters with Japanese, spaces and emoji
        "save_place": ["save_check.py", "--kills", "5", "--work", long_folder(170)],
        "place": ["place_check.py"],
        "net": ["net_check.py"],
        "launcher": ["launcher_check.py", "--real", args.dist, "--jobs", "4"],
        "devices": ["device_check.py", "--sdl", os.path.join(ROOT, "build", "pc-gfx-win", "cmake", "_deps"), "--sdl", args.dist],
    }

    def run(name):
        began = time.monotonic()
        p = subprocess.Popen([sys.executable, os.path.join(HERE, parts[name][0])] + parts[name][1:], env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
        try:
            out, code = p.communicate(timeout=args.limit)[0], p.returncode
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(p.pid)], capture_output=True)
            out, code = p.communicate()[0], f"none after {args.limit} s"
        return name, code, out, time.monotonic() - began

    failed = []
    with concurrent.futures.ThreadPoolExecutor(len(parts)) as pool:
        for job in concurrent.futures.as_completed([pool.submit(run, n) for n in only]):
            name, code, out, seconds = job.result()
            print(f"\n==== {name}: {'PASS' if code == 0 else f'FAILED, exit code {code}'} ({seconds:.0f} s)\n{out}", flush=True)
            failed += [name] * (code != 0)
    if disk:
        disk.end()
    print("windows_ci: " + ("FAILED: " + ", ".join(failed) if failed else "PASS"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
