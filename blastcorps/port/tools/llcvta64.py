#!/usr/bin/env python3
"""Give every float-to-integer conversion in an LLVM IR module the x86-64 result, for aarch64
(android/android.mk; run on the front end's IR, before any optimisation).

C leaves a conversion whose value doesn't fit the type undefined, and the game does some:
cont_stick_to_steer's `(s16) (angle * 65536.0 / 360.0 + 32768.0 + ...)` is often 32768..98303.
The N64 (trunc.w.d, then the low 16 bits) and the Windows builds (cvttsd2si, then the low 16
bits) wrap; aarch64 clang converts with fcvtzs (32 bits, saturating) and, the result being an
s16 by the rules, leaves out the sign extension, so the value stays 41421 where the others have
-24115 (found by android.mk's trace-a64: level 58's steering went another way).

So, as x86-64's cvttss2si / cvttsd2si (the out-of-range result is the "integer indefinite",
the lowest value of the width) and the x86-64 compilers' use of them:
  fptosi to i8/i16      -> 32-bit conversion, then the low bits
  fptosi to i32 / i64   -> the conversion when the value fits, else INT_MIN / INT64_MIN (NaN too)
  fptoui to i8/i16      -> 32-bit signed conversion, then the low bits
  fptoui to i32         -> 64-bit signed conversion, then the low 32 bits
In-range values convert as before.  This must see the front end's IR: once optimised,
`sext (fptosi x to i16)` has become `fptosi x to i32` and the wrap is lost.  fptoui to i64
(x86's two-step sequence) is left alone; vector conversions stop the build.

usage: llcvta64.py IN.ll OUT.ll
"""
import re
import sys

CVT = re.compile(r"^(\s*)(%[-\w.$]+|%\"[^\"]+\") = (fptosi|fptoui) (float|double) (.+?) to (i\d+)(.*)$")
# -2^31, 2^31, -2^63, 2^63 as LLVM writes float/double constants
LIM = {32: ("0xC1E0000000000000", "0x41E0000000000000"), 64: ("0xC3E0000000000000", "0x43E0000000000000")}


def main():
    src, dst = sys.argv[1:3]
    out = []
    n = 0
    k = 0

    def tmp():
        nonlocal k
        k += 1
        return "%%llcvt.%d" % k

    for lineno, line in enumerate(open(src), 1):
        if " fpto" not in line:
            out.append(line)
            continue
        m = CVT.match(line.rstrip("\n"))
        if m is None:
            if re.search(r"= fpto[su]i ", line):
                sys.stderr.write("llcvta64: %s:%d: a conversion this can't parse:\n  %s" % (src, lineno, line))
                sys.exit(1)
            out.append(line)
            continue
        ind, res, op, fty, val, ity, rest = m.groups()
        w = int(ity[1:])
        if op == "fptoui" and w == 64:
            out.append(line)
            continue
        if w not in (8, 16, 32, 64):
            sys.stderr.write("llcvta64: %s:%d: a conversion to %s:\n  %s" % (src, lineno, ity, line))
            sys.exit(1)
        # the width x86 converts at (cvtt*2si to 32 or 64 bits)
        cw = 64 if (w == 64 or (op == "fptoui" and w == 32)) else 32
        lo, hi = LIM[cw]
        c1, c2, ok, t, r = tmp(), tmp(), tmp(), tmp(), tmp()
        out.append("%s%s = fcmp oge %s %s, %s\n" % (ind, c1, fty, val, lo))
        out.append("%s%s = fcmp olt %s %s, %s\n" % (ind, c2, fty, val, hi))
        out.append("%s%s = and i1 %s, %s\n" % (ind, ok, c1, c2))
        out.append("%s%s = fptosi %s %s to i%d\n" % (ind, t, fty, val, cw))
        if cw == w:
            out.append("%s%s = select i1 %s, i%d %s, i%d %d%s\n" % (ind, res, ok, cw, t, cw, -(1 << (cw - 1)), rest))
        else:
            out.append("%s%s = select i1 %s, i%d %s, i%d %d\n" % (ind, r, ok, cw, t, cw, -(1 << (cw - 1))))
            out.append("%s%s = trunc i%d %s to %s%s\n" % (ind, res, cw, r, ity, rest))
        n += 1
    open(dst, "w").write("".join(out))


if __name__ == "__main__":
    main()
