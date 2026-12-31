#!/usr/bin/env python3
"""Sums up what helgrind wrote (port/tools/threadcheck.sh, docs/port/threads.md).

    python3 port/tools/threadcheck_report.py hg.*.txt [--all]

Prints every pair of places that touch the same memory without a lock both
hold, and every lock taken in two orders, once, with its count. Left out,
unless --all is given, is what helgrind cannot know (docs/port/threads.md,
"What helgrind reports without cause"): std::atomic itself, the inside of
mutexes, the graphics driver, and the places in KNOWN below, each with the
reason why it is none.
"""
import argparse
import collections
import re
import sys

FOREIGN = re.compile(r"libvulkan|libLLVM|libgallium|libdrm|libX11|libxcb|libwebgpu_dawn")
ATOMIC = re.compile(r"^(load|store|exchange|fetch_\w+|operator[^ ]*|compare\w*|test|notify_\w+|~?__gthread\w*)\b.*(atomic|gthr)")
LIBRARY = re.compile(r"pthread_|/include/c\+\+|\(std_|\(atomic|\(gthr|clone\.S|invoke\.h|bits/|\(in ")

# (expression over "address | first places of one side | of the other", reason)
KNOWN = [
    (r"\|.*fifo::.*worker_main|\|.*gx/fifo\.cpp",
     "graphics commands: written before sPublished is stored (release), read after it is loaded (acquire)"),
    (r"\| Net_HandleIrqImpl .*\| NetChan_HasReply|\| NetChan_HasReply .*\| Net_HandleIrqImpl",
     "flags of a board's reply: stored with release, loaded with acquire"),
    (r"\| Net(Reply|(Sys|Sock)_\w+) .*\| Net_HandleIrqImpl", "body of a board's reply: read after its flags"),
    (r"\| Net_(WaitIrq|HandleIrqImpl) .*\| Net_SendChannelImpl|\| Net_SendChannelImpl .*\| Net_(WaitIrq|HandleIrqImpl)",
     "the network library's debug log, which nothing reads"),
    (r"\| __libc_do_syscall .*__futex_abstimed_wait", "inside a condition variable"),
    (r"g_resources.*hitch_log", "numbers for the log line of a long frame"),
    (r"g_workerThreadId", "written once by its own thread; every other thread sees a number that is not its own"),
]


def frames(block):
    return re.findall(r"(?:at|by) 0x[0-9A-F]+: (.*)", block)


def places(block, count):
    out = []
    for f in frames(block):
        if LIBRARY.search(f):
            continue
        m = re.match(r"(.*) \(([^()]*:\d+)\)$", f)
        if m:
            name = re.sub(r"\(.*", "", m.group(1).replace("(anonymous namespace)", "{}"))[-60:]
            out.append(f"{name} ({m.group(2)})")
    return out[:count]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("files", nargs="+")
    ap.add_argument("--all", action="store_true", help="also what is known to be none")
    ap.add_argument("--depth", type=int, default=4, help="callers shown per side")
    args = ap.parse_args()
    seen, shown, left_out = collections.Counter(), {}, collections.Counter()
    for name in args.files:
        with open(name, errors="replace") as f:
            text = re.sub(r"^==\d+== ?", "", f.read(), flags=re.M)
        for block in re.split(r"\n-{20,}\n", text):
            what = re.search(r"(Possible data race during (?:read|write)|lock order \"|still holding \d+ lock|unlocked)", block)
            if not what:
                continue
            sides = re.split(r"This conflicts with|Required order was", block)
            top = [" ".join(frames(s)[:4]) for s in sides]
            where = re.search(r"data symbol \"([^\"]*)\"|declared at ([^\n]*)|(\d+ bytes inside a block of size [\d,]+)|"
                              r"(on thread #\d+'s stack)", block)
            address = next((g for g in where.groups() if g), "") if where else ""
            a = places(sides[0], args.depth)
            b = places(sides[1], args.depth) if len(sides) > 1 else []
            if not args.all:
                why = None
                if any(FOREIGN.search(t) or re.match(r"\?\?\? *\?\?\?", t) for t in top):
                    why = "graphics driver, Dawn"
                elif any(ATOMIC.match(t) for t in top):
                    why = "std::atomic"
                elif "race" in what.group(1) and re.search(r"Mutex|s_lock$|[lL]ock$", address):
                    why = "inside a mutex"
                else:
                    line = " | ".join([address, " < ".join(a), " < ".join(b)])
                    why = next((r for e, r in KNOWN if re.search(e, line)), None)
                if why:
                    left_out[why] += 1
                    continue
            key = tuple(re.sub(r":\d+\)", ")", " < ".join(s[:2])) for s in (a, b))
            seen[key] += 1
            shown.setdefault(key, (what.group(1), address, a, b))
    for key, n in seen.most_common():
        what, address, a, b = shown[key]
        print(f"{n} x {what} {address}\n    {' < '.join(a) or '?'}\n    {' < '.join(b) or '?'}")
    print(f"{len(seen)} places; left out: " + (", ".join(f"{n} {w}" for w, n in left_out.most_common()) or "nothing"))
    return 1 if seen else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BrokenPipeError:
        sys.exit(1)
