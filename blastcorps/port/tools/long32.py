#!/usr/bin/env python3
"""`long` as a 32-bit type in the Android build's copies of the SDK sources and headers.

The N64's `long` is 32 bits, and so is the Windows builds' (LLP64): the SDK headers and sources say
`long` for 32-bit fields (gbi.h's Gsetcolor.color, Mtx_t, abi.h's commands ...) and printf reads %ld
arguments with va_arg(ap, long).  aarch64 Linux/Android is LP64 (`long` is 64 bits) and clang has no
switch for that, so the Android build (port/android/android.mk) compiles generated copies (ultralib's
marked headers and sources, the little-endian edits) in which every `long` that is not part of
`long long` or `long double` says `int` (`long int` -> `int`, `unsigned long` -> `unsigned int`).
Comments and string literals are left alone.  The game's own C uses s32/u32 (port_ultratypes.h) and
needs no copy; layout_check.c and STATIC_ASSERT_SIZE catch a record that a `long` would change.

usage: long32.py FILE|DIR...   (in place; .c and .h files under a DIR)
"""
import os
import re
import sys

TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_]\w*|\s+|.', re.S)


def rewrite(text):
    toks = TOKEN.findall(text)
    out = []
    i = 0
    n = len(toks)

    def next_ident(j):
        while j < n and (toks[j].isspace() or toks[j].startswith(("//", "/*"))):
            j += 1
        return j

    prev_ident = None
    changed = 0
    while i < n:
        t = toks[i]
        if t == "long" and prev_ident != "long":
            j = next_ident(i + 1)
            nxt = toks[j] if j < n else ""
            if nxt in ("long", "double"):
                out.append(t)
                prev_ident = t
                i += 1
                continue
            out.append("int")
            changed += 1
            prev_ident = "int"
            if nxt == "int":
                out.extend(toks[i + 1:j])   # (the whitespace)
                i = j + 1
                continue
            i += 1
            continue
        out.append(t)
        if re.match(r"[A-Za-z_]", t):
            prev_ident = t
        elif not (t.isspace() or t.startswith(("//", "/*"))):
            prev_ident = None
        i += 1
    return "".join(out), changed


def main():
    files = []
    for a in sys.argv[1:]:
        if os.path.isdir(a):
            for root, _, fs in os.walk(a):
                files += [os.path.join(root, f) for f in fs if f.endswith((".c", ".h"))]
        else:
            files.append(a)
    total = 0
    for f in sorted(files):
        text = open(f, encoding="latin-1").read()
        new, changed = rewrite(text)
        if changed:
            open(f, "w", encoding="latin-1").write(new)
            total += changed
    print("long32: %d `long` -> `int` in %d files" % (total, len(files)))


if __name__ == "__main__":
    main()
