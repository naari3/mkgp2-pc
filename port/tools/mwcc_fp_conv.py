#!/usr/bin/env python3
"""Float to unsigned int the way MWCC compiles it, on LLVM IR text.

MWCC converts a float or double to a 32-bit unsigned integer by calling the
runtime's `__cvt_fp2unsigned` (src/Runtime.PPCEABI.H/runtime.c): a negative
value gives 0, 2^32 and up (and a NaN) give 0xFFFFFFFF, the rest is
truncated. clang's `fptoui` on x86 gives the two's complement of a negative
value (-28.3 becomes 0xFFFFFFE4) and wraps from 2^32 on. The sanitizer build
found both in the game (docs/port/sanitize.md): the alpha at the end of the
iris wipe (TransitionIris::Tick) and the time attack password's seed.

Every `fptoui float|double ... to i32` becomes a call to the port's
`__cvt_fp2unsigned` (port/platform/runtime/mwcc_runtime.c). Conversions to 8
and 16 bits are left alone: MWCC converts those with fctiwz to a 32-bit
signed integer and keeps the low bits, which is what x86 does too.
"""
import re

_OP = re.compile(r"^(\s*)(%[\w.]+) = fptoui (float|double) ([^,\s]+) to i32((?:, !\w+ !\d+)*)$", re.M)
_NAME = "__cvt_fp2unsigned"


def rewrite(text):
    def one(m):
        ind, res, ty, val, tail = m.groups()
        if ty == "float":
            wide = "%mwd." + res[1:]  # (a numbered value cannot take a suffix)
            return "%s%s = fpext float %s to double%s\n%s%s = call i32 @%s(double %s)%s" % (
                ind, wide, val, tail, ind, res, _NAME, wide, tail)
        return "%s%s = call i32 @%s(double %s)%s" % (ind, res, _NAME, val, tail)

    text, n = _OP.subn(one, text)
    if n and not re.search(r"^(declare|define) .*@%s\(" % _NAME, text, re.M):
        text += "\ndeclare i32 @%s(double)\n" % _NAME
    return text, n
