#!/usr/bin/env python3
"""Float to integer the way MWCC compiles it, on LLVM IR text.

MWCC converts a float or double to a 32-bit unsigned integer by calling the
runtime's `__cvt_fp2unsigned` (src/Runtime.PPCEABI.H/runtime.c): a negative
value gives 0, 2^32 and up (and a NaN) give 0xFFFFFFFF, the rest is
truncated. clang's `fptoui` on x86 gives the two's complement of a negative
value (-28.3 becomes 0xFFFFFFE4) and wraps from 2^32 on. The sanitizer build
found both in the game (docs/port/sanitize.md): the alpha at the end of the
iris wipe (TransitionIris::Tick) and the time attack password's seed.

Every `fptoui float|double ... to i32` becomes a call to the port's
`__cvt_fp2unsigned` (port/platform/runtime/mwcc_runtime.c).

Every other conversion (int, short, char, unsigned short and unsigned char)
is fctiwz on the console, whose low bits are kept: a value past the ends of
int gives 0x7FFFFFFF or 0x80000000, a NaN 0x80000000. x86 gives 0x80000000
for all three, and clang's x87 code for the 8 and 16 bit types goes through a
16-bit integer, so 40000.0f as an unsigned char differs too. Those become a
call to the port's mkgp2pc_fctiwz.
"""
import re

_OP = re.compile(r"^(\s*)(%[\w.]+) = fpto(ui|si) (float|double) ([^,\s]+) to i(8|16|32)((?:, !\w+ !\d+)*)$", re.M)
_UNSIGNED = "__cvt_fp2unsigned"
_SIGNED = "mkgp2pc_fctiwz"


def rewrite(text):
    used = set()

    def one(m):
        ind, res, sign, ty, val, bits, tail = m.groups()
        name = _UNSIGNED if sign == "ui" and bits == "32" else _SIGNED
        used.add(name)
        out = ""
        if ty == "float":
            wide = "%mwd." + res[1:]  # (a numbered value cannot take a suffix)
            out += "%s%s = fpext float %s to double%s\n" % (ind, wide, val, tail)
            val = wide
        word = res if bits == "32" else "%mwi." + res[1:]
        out += "%s%s = call i32 @%s(double %s)%s" % (ind, word, name, val, tail)
        if word != res:
            out += "\n%s%s = trunc i32 %s to i%s%s" % (ind, res, word, bits, tail)
        return out

    text, n = _OP.subn(one, text)
    for name in sorted(used):
        if not re.search(r"^(declare|define) .*@%s\(" % name, text, re.M):
            text += "\ndeclare i32 @%s(double)\n" % name
    return text, n
