#!/usr/bin/env python3
"""Borderless full screen of the rendering build, checked on Linux (Xvfb).

    python3 -I port/tools/fullscreen_check.py --iso THE.iso [--exe build/pc-gfx/cmake/mkgp2-gfx]
        [--only 43,wide,aa,start,keys] [--out build/fullscreen_check]

Each case starts the game on its own Xvfb screen of 1920x1080 with openbox
(SDL asks the window manager for full screen, as on a desktop), switches
full screen on and off, and reads:

- the game's own line 90 frames after each switch (video_aurora.c,
  fullscreen_frame): the window's client area, the frame buffer before and
  after, pipelines and textures made in those frames, the longest frame;
- the screen: in full screen the picture is the window's, scaled up, with
  black bars where the screen's shape differs; back in the window it is
  where it was.

Cases:
  43     4:3 at 640x480: on and off twice (script command `fullscreen`)
  wide   16:9 at 854x480 (MKGP2PC_ASPECT=16:9)
  aa     4:3 with MSAA 4x and supersampling 2x (MKGP2PC_MSAA=4, MKGP2PC_SSAA=2)
  start  MKGP2PC_FULLSCREEN=1 (the settings program's 全画面): full screen
         from the first frame; Alt+Enter (xdotool) leaves it, and the
         settings file then says fullscreen=0; the Esc menu opened and moved
         in full screen (pictures); `quit` ends the game from full screen
  keys   Alt+Enter and Alt+keypad Enter while the Esc menu is open: the
         switch is made and the menu's "decide" (Enter) does not see the key;
         the same while paused (P), with the last picture shown again

Pictures and logs go to --out. Needs Xvfb, openbox, xdotool and Pillow.
Direct3D, a real monitor and Windows' own full-screen handling are not
covered (docs/port/fullscreen.md, next_pc_build.md).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkgp2ctl import Control  # noqa: E402
from frame_shots import read_xwd  # noqa: E402

SCREEN = (1920, 1080)
LINE = re.compile(r"fullscreen: (on|off), client area (\d+)x(\d+), frame buffer (\d+)x(\d+) \(before (\d+)x(\d+), changed (\d+) times\); "
                  r"in 90 frames pipelines \+(\d+), textures \+(\d+), longest frame ([\d.]+) ms")


class Run:
    def __init__(self, args, name, env, display):
        self.args = args
        self.work = os.path.abspath(os.path.join(args.out, name))
        shutil.rmtree(self.work, ignore_errors=True)
        self.fb = os.path.join(self.work, "fb")
        os.makedirs(self.fb)
        self.display = f":{display}"
        self.x = subprocess.Popen(["Xvfb", self.display, "-screen", "0", f"{SCREEN[0]}x{SCREEN[1]}x24", "-fbdir", self.fb,
                                   "-nocursor"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.0)
        self.wm = subprocess.Popen(["openbox"], env=dict(os.environ, DISPLAY=self.display), stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL)
        time.sleep(1.0)
        self.port = args.control + display
        self.env = dict(os.environ, DISPLAY=self.display, XDG_DATA_HOME=os.path.join(self.work, "user"),
                        MKGP2_ISO=os.path.abspath(args.iso), MKGP2PC_CARD="0", SDL_AUDIODRIVER="dummy",
                        MKGP2PC_CONTROL=str(self.port), MKGP2PC_BOOT_SKIP="1", **env)
        self.game = None
        self.c = None

    def start(self, extra=None):
        env = dict(self.env, **(extra or {}))
        self.log_path = os.path.join(self.work, f"log{0 if self.game is None else 1}.txt")
        self.log = open(self.log_path, "w")
        self.game = subprocess.Popen([os.path.abspath(self.args.exe)], cwd=self.work, env=env, stdout=self.log,
                                     stderr=subprocess.STDOUT)
        self.c = None
        for _ in range(240):
            try:
                self.c = Control(self.port)
                break
            except Exception:
                time.sleep(0.5)
        if self.c is None:
            raise SystemExit(f"{self.work}: the control port did not answer")

    def status(self):
        answer = self.c.send("status")[1]
        return dict(l.lstrip("= ").split()[:2] for l in answer if len(l.lstrip("= ").split()) >= 2)

    def at(self, retrace, limit=300):
        deadline = time.time() + limit
        while int(self.status().get("retrace", 0)) < retrace:
            if time.time() > deadline or self.game.poll() is not None:
                raise SystemExit(f"{self.work}: retrace {retrace} not reached")
            time.sleep(0.2)
        return int(self.status()["retrace"])

    def send(self, cmd):
        return self.c.send(cmd)

    def keys(self, *keys):
        env = dict(os.environ, DISPLAY=self.display)
        found = subprocess.run(["xdotool", "search", "--onlyvisible", "--pid", str(self.game.pid)], env=env,
                               capture_output=True, text=True, timeout=20).stdout.split()
        if found:
            subprocess.run(["xdotool", "windowactivate", "--sync", found[-1]], env=env, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=20)
            subprocess.run(["xdotool", "windowfocus", "--sync", found[-1]], env=env, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=20)
        for k in keys:
            subprocess.run(["xdotool", "key", "--delay", "120", k], env=dict(os.environ, DISPLAY=self.display), timeout=20)
            time.sleep(0.3)

    def shot(self, name):
        time.sleep(1.5)
        w, h, rows = read_xwd(os.path.join(self.fb, "Xvfb_screen0"))
        from PIL import Image
        img = Image.frombytes("RGB", (w, h), b"".join(rows))
        img.save(os.path.join(self.work, f"{name}.png"))
        return img

    def lines(self):
        self.log.flush()
        return [l for l in open(self.log_path, errors="replace") if "fullscreen:" in l]

    def wait_line(self, count, limit=120):
        deadline = time.time() + limit
        while time.time() < deadline:
            got = [m for m in (LINE.search(l) for l in self.lines()) if m]
            if len(got) >= count:
                return got[count - 1]
            time.sleep(0.5)
        raise SystemExit(f"{self.work}: no report for switch {count}")

    def stop(self):
        if self.game is not None and self.game.poll() is None:
            try:
                self.send("quit")
            except Exception:
                pass
            for _ in range(40):
                if self.game.poll() is not None:
                    break
                time.sleep(0.25)
            if self.game.poll() is None:
                self.game.kill()
            self.game.wait()
        return self.game.returncode if self.game is not None else None

    def close(self):
        self.stop()
        self.wm.kill()
        self.x.kill()
        self.wm.wait()
        self.x.wait()


def picture_box(img):
    """The box of the screen that is not black (the picture with its bars left out)."""
    from PIL import ImageOps
    return ImageOps.grayscale(img).point(lambda v: 255 if v > 12 else 0).getbbox()


class Report:
    def __init__(self):
        self.bad = 0
        self.lines = []

    def check(self, ok, text):
        self.lines.append(("ok   " if ok else "FAIL ") + text)
        print(self.lines[-1], flush=True)
        if not ok:
            self.bad += 1


def switch_report(rep, run, n, want_on, window, fb_before=None, ref=None, counts=True):
    m = run.wait_line(n)
    on, cw, ch, fw, fh, bw, bh, changes, pipes, tex, worst = m.groups()
    cw, ch, fw, fh, bw, bh = map(int, (cw, ch, fw, fh, bw, bh))
    area = SCREEN if want_on else window
    rep.check(on == ("on" if want_on else "off") and (cw, ch) == area,
              f"{run.work.split('/')[-1]} switch {n}: {on}, client area {cw}x{ch} (want {area[0]}x{area[1]})")
    same = (fw, fh) == (bw, bh) and (fb_before is None or (fw, fh) == fb_before) and changes == "0"
    if not same and window[0] != round(window[1] * 16 / 9) and fh == bh and abs(fw - bw) == 1:
        # A wide window whose width is not the height times 16/9 exactly
        # (854x480: 853.3): the library gives the held frame buffer
        # round(height x the screen's shape), one pixel off (fullscreen.md)
        rep.check(True, f"  frame buffer {fw}x{fh}, before {bw}x{bh}: one pixel, the window is not 16:9 exactly (known)")
    else:
        rep.check(same, f"  frame buffer {fw}x{fh}, before {bw}x{bh}, changed {changes} times in between")
    # textures: the game's own texture objects; the same frames without a
    # switch (ref) load as many when the game reads a scene then
    want_tex = 0 if ref is None else int(ref.group(10))
    if not counts:
        # switched at a moment of its own (a key): no run to compare with
        rep.check(True, f"  in 90 frames: pipelines +{pipes}, textures +{tex} (not compared); longest frame {worst} ms")
        return (fw, fh)
    rep.check(int(pipes) == 0 and int(tex) == want_tex,
              f"  made in 90 frames: pipelines +{pipes}, textures +{tex} (without the switch +{want_tex}); longest frame {worst} ms")
    return (fw, fh)


def box_check(rep, img, window, name, full):
    box = picture_box(img)
    if box is None:
        rep.check(False, f"  {name}: the screen is black")
        return
    w, h = box[2] - box[0], box[3] - box[1]
    if full:
        # scaled up to the screen's height, in the middle
        want_w = round(SCREEN[1] * window[0] / window[1])
        ok = abs(h - SCREEN[1]) <= 4 and abs(w - want_w) <= 8 and abs((box[0] + box[2]) / 2 - SCREEN[0] / 2) <= 6
        rep.check(ok, f"  {name}: picture {w}x{h} at {box[0]},{box[1]} (want about {want_w}x{SCREEN[1]} in the middle)")
    else:
        # the window manager's frame is around it
        ok = w <= window[0] + 8 and h <= window[1] + 40 and w >= window[0] * 0.8 and h >= window[1]
        rep.check(ok, f"  {name}: picture {w}x{h} at {box[0]},{box[1]} (the window is {window[0]}x{window[1]})")


SWITCHES = (900, 1150, 1400, 1650)


def reference(args, name, env, display):
    """The same run with `fullscreen=report` in place of each switch."""
    run = Run(args, name + "_ref", dict(env, MKGP2PC_SCRIPT="; ".join(f"{r} fullscreen=report" for r in SWITCHES)), display)
    try:
        run.start()
        return [run.wait_line(i + 1, limit=400) for i in range(len(SWITCHES))]
    finally:
        run.close()


def toggles(rep, args, name, env, window, display):
    ref = reference(args, name, env, display)
    run = Run(args, name, dict(env, MKGP2PC_SCRIPT="; ".join(f"{r} fullscreen" for r in SWITCHES)), display)
    try:
        run.start()
        run.at(SWITCHES[0] - 300)
        box_check(rep, run.shot("window_before"), window, "window", False)
        fb = None
        for i in range(len(SWITCHES)):
            full = i % 2 == 0
            fb = switch_report(rep, run, i + 1, full, window, fb, ref[i])
            box_check(rep, run.shot(f"{'full' if full else 'window'}{i // 2 + 1}"), window,
                      f"{'full screen' if full else 'window'} {i // 2 + 1}", full)
        return run
    except BaseException:
        run.close()
        raise


def case_43(args, rep, display):
    run = toggles(rep, args, "43", {}, (640, 480), display)
    rep.check(run.stop() == 0, "43: quit, exit code 0")
    run.close()


def case_wide(args, rep, display):
    toggles(rep, args, "wide", {"MKGP2PC_ASPECT": "16:9"}, (854, 480), display).close()


def case_aa(args, rep, display):
    run = toggles(rep, args, "aa", {"MKGP2PC_MSAA": "4", "MKGP2PC_SSAA": "2"}, (640, 480), display)
    log = open(run.log_path, errors="replace").read()
    rep.check("anti-aliasing: frame buffer 1280x960" in log, "aa: supersampling's frame buffer 1280x960, as without full screen")
    rep.check(log.count("anti-aliasing: frame buffer") == 1, "aa: the supersampling scale was set once only")
    run.close()


def ini_value(path, key):
    text = open(path, "rb").read()
    s = text.decode("utf-16") if text[:2] in (b"\xff\xfe", b"\xfe\xff") else text.decode("utf-8", "replace")
    for line in s.splitlines():
        if line.strip().startswith(key + "="):
            return line.split("=", 1)[1].strip()
    return None


def case_start(args, rep, display):
    run = Run(args, "start", {}, display)
    ini = os.path.join(run.work, "mkgp2-pc.ini")
    with open(ini, "w") as f:
        f.write("[settings]\nfullscreen=1\n")
    try:
        run.start({"MKGP2PC_FULLSCREEN": "1", "MKGP2PC_INI": ini})
        run.at(600)
        on = [l for l in run.lines() if "fullscreen: on at retrace 0" in l]
        rep.check(len(on) == 1, "start: full screen from the start (" + (on[0].strip() if on else "no line") + ")")
        switch_report(rep, run, 1, True, (640, 480), counts=False)
        box_check(rep, run.shot("start_full"), (640, 480), "full screen from the start", True)
        run.keys("Escape")
        rep.check(run.status().get("menu") == "1", "start: Esc opens the menu in full screen")
        run.shot("menu")
        run.keys("Down", "Down")
        menu_moved = run.shot("menu_down")
        run.keys("Escape")
        rep.check(run.status().get("menu") == "0", "start: Esc closes it again")
        rep.check(picture_box(menu_moved) is not None, "start: the menu is drawn (menu.png, menu_down.png)")
        run.keys("alt+Return")
        switch_report(rep, run, 2, False, (640, 480), counts=False)
        rep.check(ini_value(ini, "fullscreen") == "0", f"start: the settings file says fullscreen={ini_value(ini, 'fullscreen')} after Alt+Enter")
        run.keys("alt+Return")
        switch_report(rep, run, 3, True, (640, 480), counts=False)
        rep.check(ini_value(ini, "fullscreen") == "1", "start: and fullscreen=1 after the next one")
        code = run.stop()
        rep.check(code == 0, f"start: quit from full screen, exit code {code}")
    finally:
        run.close()


def case_keys(args, rep, display):
    run = Run(args, "keys", {}, display)
    try:
        run.start()
        run.at(900)
        run.keys("Escape")
        rep.check(run.status().get("menu") == "1", "keys: Esc opens the menu")
        run.keys("alt+Return")
        switch_report(rep, run, 1, True, (640, 480), counts=False)
        st = run.status()
        rep.check(st.get("menu") == "1", f"keys: the menu stays open after Alt+Enter (menu={st.get('menu')}): Enter did not decide")
        run.keys("alt+KP_Enter")
        switch_report(rep, run, 2, False, (640, 480), counts=False)
        run.keys("Escape")
        rep.check(run.status().get("menu") == "0", "keys: Esc closes the menu afterwards")
        # paused (P): the switch is made and the picture shown again
        run.keys("p")
        rep.check(run.status().get("paused") == "1", "keys: P pauses")
        run.keys("alt+Return")
        switch_report(rep, run, 3, True, (640, 480), counts=False)
        box_check(rep, run.shot("paused_full"), (640, 480), "paused, full screen", True)
        run.keys("alt+Return")
        switch_report(rep, run, 4, False, (640, 480), counts=False)
        run.keys("p")
        rep.check(run.status().get("paused") == "0", "keys: P resumes")
    finally:
        run.close()


CASES = {"43": case_43, "wide": case_wide, "aa": case_aa, "start": case_start, "keys": case_keys}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--exe", default="build/pc-gfx/cmake/mkgp2-gfx")
    ap.add_argument("--only", default=",".join(CASES))
    ap.add_argument("--out", default="build/fullscreen_check")
    ap.add_argument("--control", type=int, default=47300)
    ap.add_argument("--display", type=int, default=171)
    args = ap.parse_args()
    rep = Report()
    for i, name in enumerate(args.only.split(",")):
        CASES[name](args, rep, args.display + i)
    with open(os.path.join(args.out, "report.txt"), "w") as f:
        f.write("\n".join(rep.lines) + "\n")
    print(f"{rep.bad} failed" if rep.bad else "all passed")
    return 1 if rep.bad else 0


if __name__ == "__main__":
    sys.exit(main())
