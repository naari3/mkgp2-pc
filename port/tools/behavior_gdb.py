# Runs inside gdb for port/tools/behavior_check.py: breakpoints that write
# what the game does to a log instead of stopping it.
#
#   BEHAVIOR_PROBES=probes.json BEHAVIOR_LOG=log.jsonl \
#       gdb -q -batch -x port/tools/behavior_gdb.py --args build/pc-census/mkgp2-nogfx
#
# probes.json is a list of
#   {"name": "...", "loc": "clCarObject::LoseHitCoin" or "file.cpp:123",
#    "cond": "gdb expression" (optional, the hit is skipped when it is 0),
#    "vals": {"key": "gdb expression", ...},
#    "every": N (optional: only the frames whose number N divides),
#    "each": {"list": "array expression", "count": N, "if": "member",
#             "vals": {"key": "member.member", ...}} (optional: logged as
#            "each", one entry, with its index "i", per element whose member
#            is not 0),
#    "callers": N (optional: the names of N calling functions),
#    "exec": ["gdb command", ...] (optional: run at every hit that passes cond),
#    "quiet": true (optional: nothing is logged),
#    "mailbox": true (optional: commands the driver leaves in BEHAVIOR_LOG.cmd
#                     are run at this breakpoint, in its frame)}
# Each hit is one JSON line: {"p": name, "f": retrace, ...vals}. An
# expression that cannot be read gives null. The retrace is the control
# port's frame counter (port/platform/debug/control.c, s_at).
import json
import os

import gdb

LOG = open(os.environ["BEHAVIOR_LOG"], "a", buffering=1)
MAILBOX = os.environ["BEHAVIOR_LOG"] + ".cmd"
PROBES = json.load(open(os.environ["BEHAVIOR_PROBES"]))
frame_counter = None


def value(v):
    t = v.type.strip_typedefs()
    code = t.code
    if code == gdb.TYPE_CODE_FLT:
        return round(float(v), 6)
    if code in (gdb.TYPE_CODE_INT, gdb.TYPE_CODE_ENUM, gdb.TYPE_CODE_BOOL, gdb.TYPE_CODE_CHAR):
        return int(v)
    if code == gdb.TYPE_CODE_PTR:
        return int(v.cast(gdb.lookup_type("unsigned long")))
    if code == gdb.TYPE_CODE_ARRAY:
        lo, hi = t.range()
        return [value(v[i]) for i in range(lo, hi + 1)]
    if code == gdb.TYPE_CODE_STRUCT:
        return {f.name: value(v[f.name]) for f in t.fields() if f.name and not f.is_base_class}
    return str(v)


def now():
    global frame_counter
    try:
        if frame_counter is None:
            for sym in gdb.lookup_static_symbols("s_at"):
                if sym.symtab.filename.endswith("debug/control.c"):
                    frame_counter = int(sym.value().address)
        return int(gdb.parse_and_eval("*(unsigned int *)%d" % frame_counter))
    except Exception:
        return -1


PENDING = []


def run_line(line):
    try:
        out = gdb.execute(line, to_string=True)
        LOG.write(json.dumps({"p": "mailbox", "f": now(), "ran": line, "out": out.strip()[:300]}) + "\n")
    except gdb.error as e:
        LOG.write(json.dumps({"p": "mailbox", "f": now(), "ran": line, "error": str(e)}) + "\n")


DUE = []


def take_pending():
    due = []
    for item in list(PENDING):
        try:
            hold = int(gdb.parse_and_eval(item[0]))
        except gdb.error:
            hold = 0
        if hold:
            PENDING.remove(item)
            due.append(item[1])
    return due


class Inject(gdb.Command):
    """bh-inject ITEM [AHEAD]: an item reaches the kart of the current frame
    (`this`, a clCarObject): ApplyIncomingItem with a made-up ItemObject of
    that kind AHEAD units in front of the kart (default 10), coming at it."""

    def __init__(self):
        super().__init__("bh-inject", gdb.COMMAND_USER)

    def invoke(self, arg, from_tty):
        parts = arg.split()
        item, ahead = parts[0], float(parts[1]) if len(parts) > 1 else 10.0
        ex = lambda e: gdb.parse_and_eval(e)
        if str(ex("$bh_obj").type) == "void":
            gdb.execute("set $bh_obj = (ItemObject *)calloc(1, sizeof(ItemObject))", to_string=True)
        gdb.execute("call (void *)memset($bh_obj, 0, sizeof(ItemObject))", to_string=True)
        mv = "((clCarObject *)this)->movement.ptr_"
        vx, vz = float(ex(mv + "->velocity.x")), float(ex(mv + "->velocity.z"))
        n = max((vx * vx + vz * vz) ** 0.5, 1e-3)
        for k, v in (("inUse", "1"), ("kind", item),
                     ("position.x", "%s->posXYZ.x + %f" % (mv, ahead * vx / n)),
                     ("position.y", "%s->posXYZ.y" % mv),
                     ("position.z", "%s->posXYZ.z + %f" % (mv, ahead * vz / n)),
                     ("velocity.x", "%f" % (-vx / n * 5)), ("velocity.z", "%f" % (-vz / n * 5))):
            gdb.execute("set var $bh_obj->%s = %s" % (k, v), to_string=True)
        # by its symbol: gdb's own member call picks the wrong one here
        r = int(ex("((unsigned char (*)(clCarObject *, ItemObject *, int))ApplyIncomingItem__11clCarObjectFP10ItemObjecti)"
                   "((clCarObject *)this, $bh_obj, %s)" % item)) & 0xFF
        LOG.write(json.dumps({"p": "inject", "f": now(), "item": item, "id": int(ex(item)), "result": r}) + "\n")


Inject()


class Probe(gdb.Breakpoint):
    def __init__(self, spec):
        super().__init__(spec["loc"], internal=True)
        self.spec = spec
        self.silent = True

    def stop(self):
        s = self.spec
        try:
            if s.get("cond") and not int(gdb.parse_and_eval(s["cond"])):
                return False
        except gdb.error:
            return False
        if s.get("every") and now() % s["every"]:
            return False
        for line in s.get("exec", ()):
            try:
                gdb.execute(line, to_string=True)
            except gdb.error:
                pass
        rec = {"p": s["name"], "f": now()}
        for k, e in s.get("vals", {}).items():
            try:
                rec[k] = value(gdb.parse_and_eval(e))
            except (gdb.error, RuntimeError, ValueError):
                rec[k] = None
        if s.get("each"):
            e, rec["each"] = s["each"], []
            try:
                # an unreadable element (the list not set up yet, a bad
                # pointer) must not stop the game: the entry is left out
                array = gdb.parse_and_eval(e["list"])
                for i in range(e["count"]):
                    try:
                        if int(array[i][e["if"]]):
                            entry = {"i": i}
                            for k, path in e["vals"].items():
                                v = array[i]
                                for member in path.split("."):
                                    v = v[member]
                                entry[k] = value(v)
                            rec["each"].append(entry)
                    except (gdb.error, RuntimeError, ValueError):
                        continue
            except (gdb.error, RuntimeError, ValueError):
                rec["each"] = None
        if s.get("callers"):
            names, fr = [], gdb.selected_frame().older()
            while fr is not None and len(names) < s["callers"]:
                names.append(fr.name())
                fr = fr.older()
            rec["callers"] = names
        if not s.get("quiet"):
            LOG.write(json.dumps(rec) + "\n")
        if s.get("mailbox"):
            # Commands are not run here: gdb must not run the inferior (a
            # call) inside a breakpoint's stop(). The breakpoint stops the
            # game instead and the loop at the end runs them in this frame.
            gdb.set_convenience_variable("now", now())
            due = take_pending()
            if os.path.exists(MAILBOX):
                lines = open(MAILBOX).read().splitlines()
                os.remove(MAILBOX)
                for line in lines:
                    if line.startswith("when "):
                        # "when <condition> ; <command>": run once, at the first
                        # hit of a mailbox probe where the condition holds
                        cond, _, cmd = line[5:].partition(" ; ")
                        PENDING.append((cond, cmd))
                    else:
                        due.append(line)
            if due:
                DUE.extend(due)
                return True
        return False


gdb.execute("set pagination off")
gdb.execute("set confirm off")
gdb.execute("set debuginfod enabled off")
gdb.execute("set breakpoint pending on")
gdb.execute("handle SIGPIPE SIGUSR1 SIGUSR2 SIG32 SIG33 SIG34 SIG35 SIG36 SIG37 SIG38 SIG39 SIG40 SIG41 SIG42 SIG43 SIG44 SIG45 SIG46 SIG47 SIG48 SIG49 SIG50 nostop noprint pass")
gdb.execute("starti", to_string=True)
for p in PROBES:
    Probe(p)
LOG.write(json.dumps({"p": "begin", "probes": [p["name"] for p in PROBES]}) + "\n")
while True:
    gdb.execute("continue")
    if not DUE:
        break  # the game ended or stopped on a signal
    while DUE:
        run_line(DUE.pop(0))
LOG.write(json.dumps({"p": "end"}) + "\n")
try:
    gdb.execute("bt 20")
except gdb.error:
    pass
