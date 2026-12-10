#!/usr/bin/env python3
"""Make every memory access through an N64 pointer (N64P) go through a 64-bit pointer, in an
LLVM IR module for aarch64 (android/android.mk).

N64P is `__ptr32 __uptr` (include/port_n64ptr.h): clang keeps such a pointer in address space
271 and dereferences it there (a load or store on `ptr addrspace(271)`).  The aarch64 back end
of NDK r30's clang (21.0.0, r574158c) loses a narrow store's width on those: `*p = v` with
p a `u8 * N64P` and v an int becomes a 32-bit store (str w, not strb), which also overwrites
the three bytes after the target; a 16-bit store, likewise (found by android.mk's trace-a64:
veh_contacts_add's `*gContactsEnd++ = value` cleared the next byte of gContacts, and level 58
went another way).  The IR is right (store i8); only the code generation of the address space
is wrong.  x86-64 is not affected (port64.mk).

So the game code is compiled to optimised IR, every load, store, atomicrmw and cmpxchg whose
address is a `ptr addrspace(270/271/272)` value gets an explicit `addrspacecast` of the
address to a plain `ptr` (zero-extension for 271, __uptr, as clang's own conversion of an
N64P to a host pointer) right before it, the llvm.memcpy/memmove/memset calls likewise
(their p27x variants renamed to p0), and only then is code generated (no further IR
optimisation, which could fold the casts back).  Pointer values in address space 271 that are
only passed, stored or compared stay as they are.  Anything this can't parse (a constant
expression as the address) stops the build.

usage: llptr32a64.py IN.ll OUT.ll
"""
import re
import sys

AS = r"27[0-2]"
OPND = r"(%[-\w.$]+|%\"[^\"]+\"|@[-\w.$]+|@\"[^\"]+\")"
# the address of a load: the first `ptr addrspace(27x) X` after the type
LOAD = re.compile(r"^(\s*)(%[-\w.$]+|%\"[^\"]+\") = load (atomic )?(volatile )?")
STORE = re.compile(r"^(\s*)store (atomic )?(volatile )?")
RMW = re.compile(r"^(\s*)(%[-\w.$]+|%\"[^\"]+\") = (atomicrmw|cmpxchg) ")
MEMCALL = re.compile(r"@llvm\.(memcpy|memmove|memset)(\.inline)?((?:\.p\d+)+)\.(i\d+)\b")
PTR = re.compile(r"ptr addrspace\((%s)\) ((?:(?:align \d+|noalias|nocapture|readonly|writeonly|noundef|nonnull|"
                 r"captures\(\w+\)|dereferenceable\(\d+\)) )*)%s" % (AS, OPND))


class Rewriter:
    def __init__(self):
        self.n = 0
        self.stats = {"load": 0, "store": 0, "atomic": 0, "mem": 0}

    def cast(self, indent, space, opnd, pre):
        self.n += 1
        name = "%%llp32.%d" % self.n
        pre.append("%s%s = addrspacecast ptr addrspace(%s) %s to ptr\n" % (indent, name, space, opnd))
        return name


def second_operand(line, i):
    """the index of the second top-level operand of an instruction whose operands start at i (None: none)"""
    depth = 0
    quote = False
    while i < len(line):
        c = line[i]
        if quote:
            quote = c != '"'
        elif c == '"':
            quote = True
        elif c in "(<[{":
            depth += 1
        elif c in ")>]}":
            depth -= 1
        elif c == "," and depth == 0:
            return i + 2 if line.startswith(", ", i) else None
        i += 1
    return None


def fail(path, lineno, line, why):
    sys.stderr.write("llptr32a64: %s:%d: %s:\n  %s" % (path, lineno, why, line))
    sys.exit(1)


def main():
    src, dst = sys.argv[1:3]
    rw = Rewriter()
    out = []
    declares = {}
    renamed = {}
    for lineno, line in enumerate(open(src), 1):
        if line.startswith("declare "):
            m = re.search(r"@(llvm\.[\w.]+)\(", line)
            if m:
                declares[m.group(1)] = line
            out.append(line)
            continue
        if "addrspace(27" not in line or line.lstrip().startswith(("!", ";", "attributes ")):
            out.append(line)
            continue
        pre = []
        m = LOAD.match(line) or STORE.match(line)
        if m:
            # load [atomic] [volatile] TYPE, ADDR[, ...] / store [atomic] [volatile] TYPE VALUE, ADDR[, ...]:
            # ADDR is the second operand at the top level
            k = second_operand(line, m.end())
            if k is None:
                fail(src, lineno, line, "a load or store this can't parse")
            if line.startswith("ptr addrspace(27", k):
                p = PTR.match(line, k)
                if p is None:
                    fail(src, lineno, line, "a load or store whose address this can't parse")
                name = rw.cast(m.group(1), p.group(1), p.group(3), pre)
                line = line[:p.start()] + "ptr " + p.group(2) + name + line[p.end():]
                rw.stats["load" if " = load " in line else "store"] += 1
        elif RMW.match(line):
            m = RMW.match(line)
            p = PTR.search(line, m.end())
            if p is None or line[m.end():p.start()].count(",") or "(" in line[m.end():p.start()]:
                fail(src, lineno, line, "an atomic whose address this can't parse")
            name = rw.cast(m.group(1), p.group(1), p.group(3), pre)
            line = line[:p.start()] + "ptr " + p.group(2) + name + line[p.end():]
            rw.stats["atomic"] += 1
        elif MEMCALL.search(line) and re.search(r"\bcall\b", line):
            m = MEMCALL.search(line)
            if not re.search(r"\.p" + AS + r"\b", m.group(3)):
                out.append(line)
                continue
            indent = re.match(r"^(\s*)", line).group(1)

            def sub(p):
                return "ptr " + p.group(2) + rw.cast(indent, p.group(1), p.group(3), pre)

            new = PTR.sub(sub, line)
            old = m.group(0)
            name = "@llvm.%s%s%s.%s" % (m.group(1), m.group(2) or "", re.sub(r"\.p" + AS + r"\b", ".p0", m.group(3)),
                                        m.group(4))
            renamed[name[1:]] = old[1:]
            line = new.replace(old, name)
            if "addrspace(27" in line:
                fail(src, lineno, line, "a memory intrinsic this can't parse")
            rw.stats["mem"] += 1
        elif re.search(r"\bcall\b.*@llvm\.[\w.]*\.p" + AS + r"\b", line):
            fail(src, lineno, line, "an intrinsic on an N64 pointer this doesn't know")
        out.extend(pre)
        out.append(line)
    for new, old in sorted(renamed.items()):
        if new not in declares:
            d = declares.get(old)
            if d is None:
                fail(src, 0, old + "\n", "no declaration of the intrinsic")
            d = d.replace("@" + old + "(", "@" + new + "(")
            out.append(re.sub(r"ptr addrspace\(" + AS + r"\)", "ptr", d))
    open(dst, "w").write("".join(out))


if __name__ == "__main__":
    main()
