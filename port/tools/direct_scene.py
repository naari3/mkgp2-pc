#!/usr/bin/env python3
"""Makes objects no play makes, runs them for a while and compares every call
with main.dol's under the lockstep checker (docs/port/checker_reach.md).

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link --lockstep
    python3 port/tools/lockstep_check.py table --iso THE.iso
    python3 port/tools/direct_scene.py --iso THE.iso [--only REGEX] [--list never.txt] [FILE ...]

FILE (default port/lockstep/scenes_*.txt) holds scenes:

    scene NAME [STATE]
      p = new __ct__10clFlowCCGPFi 1      makes one: memory from the game's own
                                          `new`, then the constructor
      rep 120
        w32 g_someTimer 30
        Update__10clFlowCCGPFv $p         a call; its result letter comes from
        Draw__10clFlowCCGPFv $p           the checker's table
      end
      __dt__10clFlowCCGPFv $p

The steps of a scene called `setup` go in front of every later scene of the
file. `let NAME WORD` gives a word a short name for the rest of the file;
`def NAME`, steps, `enddef` gives steps one (%1 to %9 are the words behind the
name where it is used; `def` stands in front of the first scene). The other
steps and the words are those of the control port's `call`
(port/platform/debug/control.c). `new:SIZE` for more than 0x4000 bytes, `x =`
in front of a call names what it returns. STATE is what the game does when
the scene starts: title (default), race. Every scene runs in a copy of the
game made by fork(), so that none sees what another did. Linux only.

--list, the --out file of never_called.py, adds which of its functions the
scenes compared.
"""
import argparse, collections, glob, os, re, shutil, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
WORK = os.path.join(ROOT, "build", "lockstep")
sys.path.insert(0, HERE)


def read_scenes(paths):
    out = []
    for path in paths:
        short, first, macros, macro = {}, [], {}, None

        def full(w):
            head, plus, off = w.partition("+")
            return short.get(head, head) + plus + off

        def expand(line):
            if line[0] not in macros:
                return [line]
            return [[re.sub(r"%(\d)", lambda m: line[int(m.group(1))], w) for w in l] for l in macros[line[0]]]

        for no, line in enumerate(open(path, encoding="utf-8"), 1):
            line = line.partition("#")[0].split()
            if not line:
                continue
            if line[0] == "def":
                macro = macros[line[1]] = []
            elif line[0] == "enddef":
                macro = None
            elif macro is not None:
                macro += expand(line)
            elif line[0] == "let":
                short[line[1]] = full(line[2])
            elif line[0] == "scene":
                steps = list(first)
                if line[1] == "setup":
                    steps = first = []
                out.append((line[1], line[2] if len(line) > 2 else "title", steps))
            elif not out:
                raise SystemExit("%s:%d: a step before the first scene" % (path, no))
            else:
                out[-1][2].extend(("%s:%d" % (os.path.basename(path), no), l[:1] + [full(w) for w in l[1:]]) for l in expand(line))
    return [s for s in out if s[0] != "setup"]


class Table:
    """What the checker's table says of functions and objects."""

    def __init__(self):
        self.sig, self.host, self.data = {}, {}, {}
        for l in open(os.path.join(WORK, "table"), encoding="utf-8"):
            q = l.split()
            if q[:1] == ["F"] and len(q) >= 6:
                self.sig[q[5]], self.host[q[5]] = q[4], q[2]
            elif q[:1] == ["D"] and int(q[3], 16) > 2:
                self.data[q[4]] = q[3]


def command(steps, table):
    """The control port's line for a scene, and the source of each of its steps."""
    names, calls, out, said = {}, 0, [], []

    def word(w):
        for m in re.findall(r"[A-Za-z_][\w<>]*", w):
            at = table.data.get(m) or table.host.get(m)
            if at:
                w = re.sub(r"(?<![\w<>$])" + re.escape(m) + r"(?![\w<>])", "0x" + at, w)
        return re.sub(r"\$([A-Za-z_]\w*)", lambda m: "$%d" % names[m.group(1)], w)

    for at, s in steps:
        line, name = " ".join([at] + s), None
        if len(s) > 2 and s[1] == "=":
            name, s = s[0], s[2:]
        try:
            if s[0].split(":")[0] == "new":
                out.append("0x%s i %s @16380 0" % (table.host["__nw__FUlPCci"], s[0].split(":")[1] if ":" in s[0] else "0x4000"))
                said.append(line + " (new)")
                calls += 1
                names[name or "it"] = calls
                name, s = None, s[1:2] + ["$%d" % calls] + s[2:]
            said.append(line)
            if s[0] in ("w8", "w16", "w32", "rep", "end", "stop", "skip"):
                out.append(" ".join([s[0]] + [word(w) for w in s[1:]]))
                continue
            if s[0] not in table.sig:
                raise SystemExit("%s: %s is not in the checker's table" % (at, s[0]))
            out.append(" ".join(["0x" + table.host[s[0]], {"f": "f", "d": "d", "v": "v"}.get(table.sig[s[0]][0], "i")] + [word(w) for w in s[1:]]))
            calls += 1
            if name:
                names[name] = calls
        except KeyError as e:
            raise SystemExit("%s: no name %s so far" % (at, e))
    return " ; ".join(out), said


def read_sum(path):
    out = {}
    if os.path.exists(path):
        for l in open(path, encoding="utf-8", errors="replace"):
            m = re.match(r"F (\S+) calls (\d+) checked (\d+) differ (\d+) own (\d+) stopped (\d+) (.*)", l)
            if m:
                out[m.group(1)] = [int(x) for x in m.groups()[1:6]] + [m.group(7)]
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="*")
    ap.add_argument("--iso", default=os.environ.get("MKGP2_ISO"))
    ap.add_argument("--only", help="scenes whose name matches this regular expression")
    ap.add_argument("--list", help="never_called.py --out file")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "direct_scene"))
    ap.add_argument("--control", type=int, default=39720)
    ap.add_argument("--seconds", type=int, default=100, help="the longest a scene may take")
    ap.add_argument("--jobs", type=int, default=4, help="games side by side")
    ap.add_argument("--stopped", action="store_true", help="also why called functions were not compared")
    args = ap.parse_args()
    import direct_call
    table = Table()
    known = {l.split()[0] for l in open(os.path.join(HERE, "lockstep_known.txt"), encoding="utf-8") if l.strip() and l[0] != "#"}
    scenes = read_scenes(args.files or sorted(glob.glob(os.path.join(ROOT, "port", "lockstep", "scenes_*.txt"))))
    scenes = [(n, st) + command(steps, table) for n, st, steps in scenes if not args.only or re.search(args.only, n)]
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(args.work)
    args.iso = os.path.abspath(args.iso)
    os.environ["MKGP2PC_LOCKSTEP_COPIES"] = "1"
    total, bad, lock = {}, [], threading.Lock()

    def play(no, state, todo):
        """One game, which runs scenes of `todo` until there is none left."""
        mine = argparse.Namespace(**dict(vars(args), exe=None, gdb=False, work=os.path.join(args.work, "%s%d" % (state, no))))
        g = direct_call.Game(mine, args.control + no)
        g.c.sock.settimeout(args.seconds + 60)
        try:
            if state == "race":
                g.to_race()
            else:
                g.send("wait 1200")
            while True:
                with lock:
                    if not todo:
                        return
                    name, _, line, said = todo.pop(0)
                start = time.time()
                for again in (1, 0):
                    g.send("scratch")
                    ok, out, why = g.send("call fork=%d %s" % (args.seconds, line))
                    # (now and then a copy is made while another thread of the
                    # game holds a lock, and waits for it: once more, later)
                    if ok or not again or "hung in" not in str(why):
                        break
                    with lock:
                        print("     %-28s hung, once more" % name, flush=True)
                    g.send("wait 30")
                pid = re.search(r"pid (\d+)", " ".join(out) if ok else str(why))
                notes = os.path.join(WORK, "notes.%s" % (pid.group(1) if pid else "none"))
                rows = read_sum(notes + ".sum")
                own = {k: v for k, v in rows.items() if v[3] and k not in known}
                text = "%s %-28s %4.1f s  %4d called, %4d compared%s" % (
                    "ok  " if ok and not own else "FAIL", name, time.time() - start, len(rows), sum(1 for v in rows.values() if v[1]),
                    "" if ok else ": " + str(why))
                step = re.search(r"in step (\d+)", str(why))
                if not ok and step:
                    text += "\n       that is %s" % said[int(step.group(1)) - 1]
                for k, v in own.items():
                    text += "\n       %d of %d differ: %s (%s)" % (v[3], v[1], k, os.path.relpath(notes, ROOT))
                with lock:
                    print(text, flush=True)
                    if not ok or own:
                        bad.append(name)
                    for k, v in rows.items():
                        t = total.setdefault(k, [0] * 5 + ["-"])
                        total[k] = [a + b for a, b in zip(t[:5], v)] + [v[5] if t[5] == "-" else t[5]]
        finally:
            g.quit()

    for state in ("title", "race"):
        todo = [s for s in scenes if s[1] == state]
        ran = len(todo)
        games = [threading.Thread(target=play, args=(k, state, todo)) for k in range(min(args.jobs, ran))]
        for t in games:
            t.start()
        for t in games:
            t.join()
        if todo:
            bad += [s[0] for s in todo]
            print("FAIL %d scenes did not run" % len(todo))
    if args.list:
        want = [l.rstrip("\n").split("\t") for l in open(args.list)]
        groups = collections.defaultdict(lambda: [0, 0, 0])
        with open(os.path.join(args.work, "left.txt"), "w") as o:
            for w in want:
                t = total.get(w[1])
                k = groups[w[2]]
                k[0] += 1
                k[1] += bool(t)
                k[2] += bool(t and t[1])
                if not (t and t[1]):
                    o.write("%s\t%s\n" % ("\t".join(w[:3]), "stopped: " + t[5] if t else "not called"))
        for g, (n, c, d) in sorted(groups.items()):
            print("%-45s %4d, called %4d, compared %4d" % (g, n, c, d))
    if args.stopped:
        why = collections.Counter(v[5] for v in total.values() if v[4] and not v[1])
        for w, n in why.most_common(20):
            print("  stopped %4d  %s" % (n, w))
    print("%d scenes, %d with a difference or a crash" % (len(scenes), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
