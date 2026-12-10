#!/usr/bin/env python3
"""Test of android.mk's IR passes for aarch64 (ptrcheck-a64): tools/llcvta64.py (float-to-integer
conversions as on x86-64) and tools/llptr32a64.py (stores through N64 pointers), on a small
module compiled the way the game is (cca_ir) and straight.

Through the passes: every 8- and 16-bit store through an N64P is strb / strh, an s16 conversion
is sign-extended from 16 bits (sxth), an s32 one picks INT_MIN when out of range (a select).
Straight, the compiler's own result is reported (NDK r30: str w and no sxth, the reasons for
the passes; once a compiler gets the stores right, llptr32a64 could go).

usage: test_lla64.py CC...   (the aarch64 clang command, e.g. clang --target=aarch64-linux-android29)
"""
import os
import re
import subprocess
import sys
import tempfile

SRC = r"""
typedef unsigned char u8;
typedef short s16;
extern u8 *__ptr32 __uptr gp8;
extern s16 *__ptr32 __uptr gp16;
void st8(int v) { *gp8 = v; }
void st8inc(int v) { *gp8++ = v; }
void st16(int v) { *gp16 = v; }
void st8arg(u8 *__ptr32 __uptr p, int v) { *p = v; }
void st8idx(u8 *__ptr32 __uptr p, int i, int v) { p[i] = v; }
void st16idx(s16 *__ptr32 __uptr p, int i, int v) { p[i] = v; }
void cp2(u8 *__ptr32 __uptr d, const u8 *s) { __builtin_memcpy(d, s, 2); }
void set3(u8 *__ptr32 __uptr d) { __builtin_memset(d, 0, 3); }
int cvt16(double x) { s16 a = x; return a / 16; }
int cvt32(float x) { return (int) x; }
"""
STORES = {"st8": "strb", "st8inc": "strb", "st16": "strh", "st8arg": "strb", "st8idx": "strb", "st16idx": "strh"}
HERE = os.path.dirname(os.path.abspath(__file__))


def funcs(asm):
    """{function: [instruction mnemonic + first operand's register class]}"""
    out, cur = {}, None
    for line in asm.splitlines():
        m = re.match(r"^(\w+):", line)
        if m:
            cur = m.group(1)
            out[cur] = []
        elif cur:
            m = re.match(r"^\s+([a-z]\w*)\s*(\w*)", line)
            if m:
                out[cur].append(m.group(1) + " " + m.group(2)[:1])
    return out


def main():
    cc = sys.argv[1:] + ["-fms-extensions", "-O2"]
    run = dict(check=True, capture_output=True, text=True)
    with tempfile.TemporaryDirectory() as d:
        c, l0, l1, l2, l3 = (os.path.join(d, x) for x in ("t.c", "0.ll", "1.ll", "2.ll", "3.ll"))
        open(c, "w").write(SRC)
        raw = subprocess.run(cc + ["-S", "-o", "-", c], **run).stdout
        subprocess.run(cc + ["-Xclang", "-disable-llvm-passes", "-S", "-emit-llvm", "-o", l0, c], check=True)
        subprocess.run([sys.executable, os.path.join(HERE, "llcvta64.py"), l0, l1], check=True)
        subprocess.run(cc + ["-S", "-emit-llvm", "-o", l2, l1], check=True)
        subprocess.run([sys.executable, os.path.join(HERE, "llptr32a64.py"), l2, l3], check=True)
        fixed = subprocess.run(cc + ["-Xclang", "-disable-llvm-optzns", "-S", "-o", "-", l3], **run).stdout
    r, f = funcs(raw), funcs(fixed)
    bad = []
    for fn, want in STORES.items():
        ins = f.get(fn, [])
        wide = [s for s in ins if s == "str w"][1 if fn == "st8inc" else 0:]   # (st8inc also stores gp8)
        if want + " w" not in ins or wide:
            bad.append("%s: %s, want %s" % (fn, ins, want))
    for fn in ("cp2", "set3"):
        if any(s in ("str w", "str x") for s in f.get(fn, [])):
            bad.append("%s: %s" % (fn, f.get(fn)))
    if "sxth w" not in f.get("cvt16", []):
        bad.append("cvt16: %s, want sxth" % f.get("cvt16"))
    if not any(s.startswith(("csel", "csinc", "csinv", "csneg")) for s in f.get("cvt32", [])):
        bad.append("cvt32: %s, want a select" % f.get("cvt32"))
    for b in bad:
        print("test_lla64: BAD %s" % b)
    still = [fn for fn, want in STORES.items() if want + " w" not in r.get(fn, [])]
    print("test_lla64: %s; the compiler alone: %s, s16 conversion %s" % (
        "OK" if not bad else "%d BAD" % len(bad),
        "narrow N64P stores wrong in %d of %d" % (len(still), len(STORES)) if still else "narrow N64P stores right",
        "sign-extended" if "sxth w" in r.get("cvt16", []) else "not sign-extended"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
