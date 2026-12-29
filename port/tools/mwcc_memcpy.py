#!/usr/bin/env python3
"""The game's memcpy is a memmove, on LLVM IR text.

The game's own memcpy (decomp src/init/__mem.c) looks at the direction:
when the source lies below the destination it copies from the end, so a
copy between overlapping ranges comes out right either way. The game
relies on that: TCPConn::PollRecv (src/game/PcbConn.cpp) moves the unread
bytes of its receive buffer to the front with memcpy. The host C library's
memcpy promises nothing for overlapping ranges, and glibc's 32-bit one does
corrupt such a move from 33 bytes on (found by the sanitizer build:
memcpy-param-overlap in PollRecv during a linked race, docs/port/sanitize.md).

Every memcpy of a game unit (the llvm.memcpy intrinsic, which is what
clang makes of memcpy calls and of structure copies, and direct calls of
`memcpy`) becomes the same call of memmove.
"""
import re

_DECLARE = re.compile(r"^declare [^\n]*@llvm\.memcpy(?:\.inline)?\.p0\.p0\.(i32|i64)\([^\n]*\n?", re.M)
_CALL = re.compile(r"@llvm\.memcpy(?:\.inline)?\.p0\.p0\.(i32|i64)\(")
_LIBC = re.compile(r"(call [^\n]*?)@memcpy\(")
_LIBC_DECLARE = re.compile(r"^declare ([^\n]*?)@memcpy\(([^\n]*)$", re.M)


def rewrite(text):
    used = set()

    def call(m):
        used.add(m.group(1))
        return "@llvm.memmove.p0.p0.%s(" % m.group(1)

    text = _DECLARE.sub("", text)
    text, n = _CALL.subn(call, text)
    text, k = _LIBC.subn(lambda m: m.group(1) + "@memmove(", text)
    if k:
        if re.search(r"^declare [^\n]*@memmove\(", text, re.M):
            text = _LIBC_DECLARE.sub("", text)
        else:
            text = _LIBC_DECLARE.sub(lambda m: "declare %s@memmove(%s" % (m.group(1), m.group(2)), text)
    for ty in sorted(used):
        if not re.search(r"^declare [^\n]*@llvm\.memmove\.p0\.p0\.%s\(" % ty, text, re.M):
            text += "\ndeclare void @llvm.memmove.p0.p0.%s(ptr nocapture writeonly, ptr nocapture readonly, %s, i1 immarg)\n" % (ty, ty)
    return text, n + k
