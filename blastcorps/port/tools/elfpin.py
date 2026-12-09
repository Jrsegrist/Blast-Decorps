#!/usr/bin/env python3
"""Pin a game object file's data to N64 addresses: coffpin.py for ELF objects (the Android build).

The Android build (port/android/) compiles the game C with clang for aarch64 into ELF64 relocatable
objects (-fdata-sections: one section per variable).  This does to them what coffpin.py does to COFF
objects, with the same records: every data object the NON_MATCHING ELF places in N64 memory (ADDRS; a
function-local static by its D_<address> name, clang's `fn.D_xxxxxxxx`) is taken out of the object:

  initialised   its bytes stay, under a global __native_<name> (the start-up copy table copies them
                into N64 memory); every relocation that pointed at it points at an undefined <name>
  zero (bss)    every relocation that pointed at it points at an undefined <name>

<name> is then defined at its N64 address by the link's symbol script (gensyms.py linkelf), so code in
this file and every other one uses the copy in N64 memory.

Only symbols are added or renamed; no symbol is renumbered (new ones are globals at the end of .symtab),
and the grown .symtab/.strtab are moved to the end of the file.  A relocation against a section symbol
(clang's form for a local static) is moved to the pinned object at its addend.

usage: elfpin.py ADDRS IN.o OUT.o RECORD
       elfpin.py --batch ADDRS OUTDIR LIST
  RECORD: 'cname addr kind size' per pinned object (kind data|bss), as coffpin.py's
"""
import os
import re
import struct
import sys

SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_NOBITS = 8
SHT_REL = 9
SHT_SYMTAB_SHNDX = 18
SHF_EXECINSTR = 0x4
STB_LOCAL, STB_GLOBAL, STB_WEAK = 0, 1, 2
STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_SECTION, STT_FILE = 0, 1, 2, 3, 4
SHN_LORESERVE = 0xFF00
STATIC_NAME = re.compile(r"^(?:.*\.)?(D_([0-9A-F]{8}))(?:\.\d+)?$")
PIN_LIMIT = 0x80800000


class Elf:
    def __init__(self, data):
        self.d = bytearray(data)
        if self.d[:4] != b"\x7fELF" or self.d[4] != 2 or self.d[5] != 1:
            raise SystemExit("elfpin: not a little-endian ELF64 object")
        (self.e_type,) = struct.unpack_from("<H", self.d, 16)
        if self.e_type != 1:
            raise SystemExit("elfpin: not a relocatable object")
        self.shoff, = struct.unpack_from("<Q", self.d, 0x28)
        self.shentsize, self.shnum, self.shstrndx = struct.unpack_from("<HHH", self.d, 0x3A)
        if self.shnum == 0:
            raise SystemExit("elfpin: extended section numbering is not supported")
        self.secs = []
        for i in range(self.shnum):
            off = self.shoff + i * self.shentsize
            name, typ, flags, addr, offset, size, link, info, align, entsize = \
                struct.unpack_from("<IIQQQQIIQQ", self.d, off)
            self.secs.append({"name_off": name, "type": typ, "flags": flags, "offset": offset, "size": size,
                              "link": link, "info": info, "entsize": entsize, "hdr": off})
        shstr = self.secs[self.shstrndx]
        for s in self.secs:
            s["name"] = self.cstr(shstr["offset"] + s["name_off"])
        if any(s["type"] == SHT_SYMTAB_SHNDX for s in self.secs):
            raise SystemExit("elfpin: SHT_SYMTAB_SHNDX (over 65280 sections) is not supported")
        symtabs = [i for i, s in enumerate(self.secs) if s["type"] == SHT_SYMTAB]
        if len(symtabs) != 1:
            raise SystemExit("elfpin: expected one .symtab")
        self.symtab_i = symtabs[0]
        st = self.secs[self.symtab_i]
        self.strtab_i = st["link"]
        sts = self.secs[self.strtab_i]
        self.strtab = bytearray(self.d[sts["offset"]:sts["offset"] + sts["size"]])
        self.syms = []   # [name, info, other, shndx, value, size]
        for k in range(st["size"] // 24):
            n, info, other, shndx, value, size = struct.unpack_from("<IBBHQQ", self.d, st["offset"] + k * 24)
            self.syms.append([self.strtab_str(n), info, other, shndx, value, size, n])
        self.new_syms = []

    def cstr(self, off):
        end = self.d.index(b"\0", off)
        return self.d[off:end].decode()

    def strtab_str(self, off):
        end = self.strtab.index(b"\0", off)
        return self.strtab[off:end].decode()

    def add_str(self, s):
        off = len(self.strtab)
        self.strtab += s.encode() + b"\0"
        return off

    def add_sym(self, name, info, shndx, value, size):
        idx = len(self.syms)
        self.syms.append([name, info, 0, shndx, value, size, self.add_str(name)])
        return idx

    def relas(self):
        """(section index, file offset of the entry) of every RELA entry"""
        for si, s in enumerate(self.secs):
            if s["type"] == SHT_REL:
                raise SystemExit("elfpin: SHT_REL sections are not supported")
            if s["type"] != SHT_RELA or s["link"] != self.symtab_i:
                continue
            for k in range(s["size"] // 24):
                yield si, s["offset"] + k * 24

    def write(self):
        out = bytearray(self.d)
        while len(out) % 8:
            out.append(0)
        sym_off = len(out)
        for name, info, other, shndx, value, size, n in self.syms:
            out += struct.pack("<IBBHQQ", n, info, other, shndx, value, size)
        str_off = len(out)
        out += self.strtab
        st = self.secs[self.symtab_i]
        struct.pack_into("<QQ", out, st["hdr"] + 0x18, sym_off, len(self.syms) * 24)
        sts = self.secs[self.strtab_i]
        struct.pack_into("<QQ", out, sts["hdr"] + 0x18, str_off, len(self.strtab))
        return bytes(out)


def load_addrs(addrs_path):
    addrs = {}
    for line in open(addrs_path):
        p = line.split()
        if len(p) >= 2:
            addrs[p[0]] = int(p[1], 16)
    return addrs


def pin(addrs, inp, outp, rec_path):
    addrs = dict(addrs)
    e = Elf(open(inp, "rb").read())
    nsyms0 = len(e.syms)
    # objects per section (sorted by value), for sizes and section-symbol relocations
    per_sec = {}
    for k, s in enumerate(e.syms):
        name, info, other, shndx, value, size = s[:6]
        typ = info & 15
        if 0 < shndx < SHN_LORESERVE and typ in (STT_NOTYPE, STT_OBJECT) and name and not name.startswith(".L") \
                and not name.startswith("$"):
            per_sec.setdefault(shndx, []).append((value, k))
    for v in per_sec.values():
        v.sort()
    pinned = {}   # symbol index -> (key, kind, size, shndx, value)
    for k, s in enumerate(e.syms):
        name, info, other, shndx, value, size = s[:6]
        bind, typ = info >> 4, info & 15
        if not (0 < shndx < SHN_LORESERVE) or typ not in (STT_NOTYPE, STT_OBJECT) or not name:
            continue
        sec = e.secs[shndx]
        if sec["flags"] & SHF_EXECINSTR:
            continue
        if name in addrs and bind != STB_LOCAL:
            key = name
        else:
            m = STATIC_NAME.match(name)
            if not m:
                continue
            key, hexa = m.group(1), m.group(2)
            if not (0x80000000 <= int(hexa, 16) < PIN_LIMIT):
                continue
            if key not in addrs:
                addrs[key] = int(hexa, 16)
        if size == 0:
            objs = per_sec[shndx]
            pos = [o[1] for o in objs].index(k)
            size = (objs[pos + 1][0] if pos + 1 < len(objs) else sec["size"]) - value
        kind = "bss" if sec["type"] == SHT_NOBITS else "data"
        pinned[k] = (key, kind, size, shndx, value)
    keys = [p[0] for p in pinned.values()]
    if len(keys) != len(set(keys)):
        raise SystemExit("elfpin: %s: an N64 address is defined twice: %s" %
                         (inp, sorted(k for k in keys if keys.count(k) > 1)))
    undef = {}    # key -> index of the undefined global <key>

    def undef_index(key):
        if key not in undef:
            # an undefined global of that name may exist already (another file's definition used here too)
            for i in range(nsyms0):
                s = e.syms[i]
                if s[0] == key and s[3] == 0 and (s[1] >> 4) != STB_LOCAL:
                    undef[key] = i
                    break
            else:
                undef[key] = e.add_sym(key, (STB_GLOBAL << 4) | STT_NOTYPE, 0, 0, 0)
        return undef[key]

    recs = []
    redirect = {}   # old symbol index -> new symbol index (relocations move)
    for k, (key, kind, size, shndx, value) in sorted(pinned.items()):
        s = e.syms[k]
        bind = s[1] >> 4
        if kind == "data":
            if bind != STB_LOCAL:
                s[0] = "__native_" + key
                s[6] = e.add_str(s[0])
            else:
                e.add_sym("__native_" + key, (STB_GLOBAL << 4) | STT_OBJECT, shndx, value, size)
            redirect[k] = undef_index(key)
        else:
            if bind != STB_LOCAL:
                # the global itself becomes the undefined reference
                s[3], s[4], s[5] = 0, 0, 0
                s[1] = (bind << 4) | STT_NOTYPE
                undef[key] = k
            else:
                redirect[k] = undef_index(key)
        recs.append("%s %08X %s %d" % (key, addrs[key], kind, size))
    # section symbols of sections that hold pinned objects
    sec_sym = {}
    for k, s in enumerate(e.syms[:nsyms0]):
        if (s[1] & 15) == STT_SECTION and 0 < s[3] < SHN_LORESERVE:
            sec_sym[k] = s[3]
    pinned_by_sec = {}
    for k, (key, kind, size, shndx, value) in pinned.items():
        pinned_by_sec.setdefault(shndx, []).append((value, size, k))
    moved = 0
    for si, off in e.relas():
        r_offset, r_info, r_addend = struct.unpack_from("<QQq", e.d, off)
        symi, rtype = r_info >> 32, r_info & 0xFFFFFFFF
        if symi in redirect:
            struct.pack_into("<Q", e.d, off + 8, (redirect[symi] << 32) | rtype)
            moved += 1
            continue
        if symi in sec_sym and sec_sym[symi] in pinned_by_sec:
            shndx = sec_sym[symi]
            objs = per_sec.get(shndx, [])
            pins = pinned_by_sec[shndx]
            hit = None
            if len(objs) == 1 and len(pins) == 1:
                hit = pins[0]
            else:
                for value, size, k in pins:
                    if value <= r_addend < value + max(size, 1):
                        hit = (value, size, k)
                        break
                if hit is None:
                    others = [o for o in objs if o[1] not in pinned]
                    if any(v <= r_addend for v, _ in others):
                        continue   # (a native object's bytes in the same section)
                    raise SystemExit("elfpin: %s: relocation against section %s+0x%X, which holds pinned objects "
                                     "(build with -fdata-sections)" % (inp, e.secs[shndx]["name"], r_addend))
            value, size, k = hit
            key = pinned[k][0]
            struct.pack_into("<Qq", e.d, off + 8, (undef_index(key) << 32) | rtype, r_addend - value)
            moved += 1
    open(outp, "wb").write(e.write())
    with open(rec_path, "w") as f:
        f.write("".join(r + "\n" for r in recs))


def main():
    args = sys.argv[1:]
    if args and args[0] == "--batch":
        addrs_path, outdir, listfile = args[1:4]
        addrs = load_addrs(addrs_path)
        os.makedirs(outdir, exist_ok=True)
        seen = set()
        for line in open(listfile):
            obj = line.strip()
            if not obj:
                continue
            stem = os.path.basename(obj).split(".")[0]
            if stem in seen:
                raise SystemExit("elfpin: two objects named %s in %s" % (stem, listfile))
            seen.add(stem)
            pin(addrs, obj, os.path.join(outdir, stem + ".o"), os.path.join(outdir, stem + ".rec"))
        return
    if len(args) != 4:
        raise SystemExit(__doc__)
    addrs_path, inp, outp, rec_path = args
    pin(load_addrs(addrs_path), inp, outp, rec_path)


if __name__ == "__main__":
    main()
