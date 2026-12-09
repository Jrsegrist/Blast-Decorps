#!/usr/bin/env python3
"""Checks of the Android build's libraries and APK that need no device (android.mk `checks`).

usage: libcheck.py [--n64 ABS_SYMS NM LIBBCGAME.so] READELF LIB.so... -- APP.apk

--n64: every N64 data symbol (gensyms.py linkelf's abs_syms.txt) is at its N64 address in the linked
library (the unstripped one: its .symtab), i.e. where it is when the loader puts the library at its
link address.

Each library: ELF64 aarch64 shared object; no text relocations (DT_TEXTREL / DF_TEXTREL); every PT_LOAD
aligned to 16 KB (Android 15+ devices may use 16 KB pages); its DT_NEEDED.
libbcgame.so in particular: linked at 0x80800000 (the loader reserves exactly that), its whole image
below 4 GB, only the dynamic relocation types of position-independent code (relative ones, which the
NDK may pack into .relr.dyn, imports, TLS descriptors of RT64's thread_locals), exports only
bc_android_main.
The APK: the entries, the libraries stored uncompressed at 16 KB-aligned offsets, and nothing that
looks like game data (no ROM image, nothing over 64 MB, no .z64/.v64/.n64/.bin file).
"""
import re
import subprocess
import sys
import zipfile

BASE = 0x80800000
bad = []


def readelf(tool, args, lib):
    return subprocess.run([tool] + args + [lib], capture_output=True, text=True, check=True).stdout


def check_lib(tool, lib):
    name = lib.split("/")[-1]
    hdr = readelf(tool, ["-h"], lib)
    if "AArch64" not in hdr or "DYN" not in hdr:
        bad.append("%s: not an aarch64 shared object" % name)
    dyn = readelf(tool, ["-d"], lib)
    if "TEXTREL" in dyn:
        bad.append("%s: text relocations" % name)
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", dyn)
    ph = readelf(tool, ["-lW"], lib)
    loads = [l.split() for l in ph.splitlines() if l.strip().startswith("LOAD")]
    lo, hi = None, 0
    for f in loads:
        vaddr, memsz, align = int(f[2], 16), int(f[5], 16), int(f[-1], 16)
        if align < 0x4000:
            bad.append("%s: PT_LOAD at 0x%x aligned 0x%x (< 16 KB)" % (name, vaddr, align))
        lo = vaddr if lo is None else min(lo, vaddr)
        hi = max(hi, vaddr + memsz)
    print("libcheck: %s: %d PT_LOAD 0x%x-0x%x, needs %s" % (name, len(loads), lo or 0, hi, ", ".join(needed)))
    if name == "libbcgame.so":
        if lo != BASE:
            bad.append("%s: linked at 0x%x, not 0x%x" % (name, lo or 0, BASE))
        if hi > 1 << 32:
            bad.append("%s: image ends at 0x%x, above 4 GB" % (name, hi))
        rel = readelf(tool, ["-rW"], lib)
        kinds = {}
        for l in rel.splitlines():
            m = re.match(r"^[0-9a-f]+\s+[0-9a-f]+\s+(R_AARCH64_\w+)", l.strip())
            if m:
                kinds[m.group(1)] = kinds.get(m.group(1), 0) + 1
        print("libcheck: %s: dynamic relocations %s" % (name, kinds))
        for k in kinds:
            if k not in ("R_AARCH64_RELATIVE", "R_AARCH64_GLOB_DAT", "R_AARCH64_JUMP_SLOT", "R_AARCH64_ABS64",
                         "R_AARCH64_TLSDESC"):
                bad.append("%s: dynamic relocation type %s" % (name, k))
        syms = readelf(tool, ["--dyn-syms", "-W"], lib)
        exported = [l.split()[-1] for l in syms.splitlines()
                    if re.match(r"^\s*\d+:", l) and " UND " not in l and ("GLOBAL" in l or "WEAK" in l)]
        print("libcheck: %s: exports %s" % (name, ", ".join(exported)))
        if exported != ["bc_android_main"]:
            bad.append("%s: exports %s (only bc_android_main expected)" % (name, exported))


def check_apk(apk):
    with zipfile.ZipFile(apk) as z:
        for i in z.infolist():
            print("libcheck: apk %-45s %9d bytes %s" % (i.filename, i.file_size,
                                                        "stored" if i.compress_type == 0 else "deflated"))
            if i.file_size > 64 << 20:
                bad.append("apk: %s is %d bytes (game data?)" % (i.filename, i.file_size))
            if re.search(r"\.(z64|v64|n64|bin|rom)$", i.filename, re.I):
                bad.append("apk: %s looks like a ROM" % i.filename)
            if i.filename.endswith(".so"):
                if i.compress_type != 0:
                    bad.append("apk: %s is compressed" % i.filename)
                # the data starts after the local header: 30 bytes + name + extra
                with open(apk, "rb") as f:
                    f.seek(i.header_offset)
                    h = f.read(30)
                    n, e = int.from_bytes(h[26:28], "little"), int.from_bytes(h[28:30], "little")
                    data = i.header_offset + 30 + n + e
                if data % 0x4000:
                    bad.append("apk: %s data at 0x%x, not 16 KB aligned" % (i.filename, data))


def check_n64(abs_syms, nm, lib):
    """every N64 data symbol (gensyms.py linkelf's list) at its N64 address in the linked library"""
    want = {}
    for line in open(abs_syms):
        p = line.split()
        if len(p) == 2:
            want[p[0]] = int(p[1], 16)
    have = {}
    out = subprocess.run([nm, lib], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3:
            have[p[2]] = int(p[0], 16)
    wrong = [n for n, v in want.items() if have.get(n) != v]
    print("libcheck: %s: %d of %d N64 data symbols at their N64 addresses" %
          (lib.split("/")[-1], len(want) - len(wrong), len(want)))
    for n in wrong[:20]:
        bad.append("%s: %s at %s, not 0x%08X" % (lib.split("/")[-1], n,
                                                  "0x%X" % have[n] if n in have else "nowhere", want[n]))


def main():
    a = sys.argv[1:]
    if a[0] == "--n64":
        check_n64(a[1], a[2], a[3])
        a = a[4:]
    tool = a[0]
    j = a.index("--")
    for lib in a[1:j]:
        check_lib(tool, lib)
    for apk in a[j + 1:]:
        check_apk(apk)
    for b in bad:
        print("libcheck: BAD " + b)
    print("libcheck: %s" % ("OK" if not bad else "%d problems" % len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
