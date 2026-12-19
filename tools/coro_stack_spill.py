#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Stack addresses kept in a coroutine frame across a suspension, found in the machine code (DESIGN 819, 823, 824).

The defect it finds is LLVM's (LLVM issue 236815): a coroutine calls an
inline helper that writes into a stack buffer and makes a value from it through
a view; at -O2/-O3 the buffer's address is computed on the first run, spilled
into the coroutine frame, and loaded after a resume, when the coroutine runs on
another stack (another thread, another depth). The value is then made from
foreign stack bytes. Homebrew clang 23.1.2 and Apple clang 21 both do it, in
different shapes; the source is correct, so no source lint can see it.

The check, per coroutine, on the clones CoroSplit makes (`<f>.resume`,
`<f>.destroy`, `<f>.cleanup`) of every arm64 Mach-O object given:

  1. a forward data-flow over the machine code (jump tables of the resume
     switch decoded from the object's sections, landing pads from the call-site
     table of each function's LSDA, branches on known constants decided) tracks
     what registers, stack slots and frame slots hold: the frame's address (x0
     at entry) or a stack address (sp at entry) plus a constant, a constant (the
     suspend index), or a value that may be a stack address of this activation
     or of an earlier one (stale);
  2. the states are kept apart by the value of the suspend index (a byte of the
     frame the clone's first branch tests) and by whether the resume pointer
     (frame+0) is null, so that the paths of two suspensions are not joined at
     the clone's one `ret`; the resume clone runs once per index a suspension
     leaves, the slots that may hold a stack address at that suspension stale
     at its entry, until the sets are stable (the first run: index 0, nothing
     stale); the destroy and cleanup clones run per index too, the final
     suspension's (frame+0 null) apart from the others';
  3. a finding is a USE of a stale value: an address of memory read or written,
     an argument of a call (x0-x7, and x8 unless the code has tested the value
     as data), a call through it, or a store of it outside the frame and the
     stack. A stale value only compared, subtracted or tested is not one: the
     write barrier's stack pointer, read once and kept across a suspension
     (sgcl/core/detail/os.h, stack_pointer: by design, an address of a stack in
     any case), is only a number. --at-load reports every load of a stale slot
     instead, the criterion of DESIGN 819 point 6 as first written.

A slot the function writes again before every read (the smtp `authenticate`
shape of DESIGN 819 point 5, which a linear scan reports), a frame object a
callee builds in place (its address given to the call: the first 24 bytes,
CALLEE_WRITES, taken as written), a slot read only after the final suspension
of a path that rewrote it: none is a finding.

What it does not see: a stack address that leaves the frame register's slots
through memory the analysis cannot place (a store through an unknown pointer
is taken as writing nothing, so a slot stays stale: a report too many, never
one too few, except where a callee copies a stale slot into another one); a
ramp that runs the body before its first suspension (every task, generator and
frame of the library starts suspended: initial_suspend is suspend_always,
sgcl/async/coroutine.h); x86-64 objects (reported as skipped: the pass is
written for arm64, the only target of this machine).

  tools/coro_stack_spill.py BUILD_DIR ...      the library's objects of a build
                                               (BUILD_DIR/CMakeFiles/sgcl.dir)
  tools/coro_stack_spill.py FILE.o ...         those objects
  tools/coro_stack_spill.py --objdump PATH     another llvm-objdump
  tools/coro_stack_spill.py --allow FILE       findings judged harmless: one
                                               `<mangled clone>  <reason>` per
                                               line, `#` comments; a line that
                                               matches nothing is an error
  tools/coro_stack_spill.py --at-load          a finding at the load of a
                                               stale slot, not at its use
  tools/coro_stack_spill.py -j N               objects read at once (processes)

One line per finding, `object: clone: use at 0x.. of a stack address loaded at
0x.. from frame+0x..; stored at 0x..`, the demangled name on the next line.
Exit status: 0 clean, 1 a finding (or an allow line that matched none), 2
nothing to read (no object, an object that is not arm64 Mach-O and no other, no
llvm-objdump, a bad allow file).
"""

import argparse
import concurrent.futures
import os
import re
import shutil
import struct
import subprocess
import sys

OBJDUMP_CANDIDATES = ("/opt/homebrew/opt/llvm/bin/llvm-objdump", "llvm-objdump")
CXXFILT_CANDIDATES = ("/opt/homebrew/opt/llvm/bin/llvm-cxxfilt", "llvm-cxxfilt", "c++filt")
CLONES = (".resume", ".destroy", ".cleanup")
AT_LOAD = os.environ.get("CORO_STACK_SPILL_AT_LOAD") == "1"   # --at-load (the workers read it at import)
CALLEE_WRITES = 24     # bytes of a frame object a call given its address is taken to write (a std::string)
NORETURN = {
    "___stack_chk_fail", "__Unwind_Resume", "___cxa_throw", "___clang_call_terminate", "__ZSt9terminatev",
    "_abort", "___cxa_rethrow", "___cxa_bad_cast", "___cxa_bad_typeid", "__ZSt17__throw_bad_allocv",
}

# ---------------------------------------------------------------------------
# Abstract values: (kind, offset, stale, stack). kind 'F' is the frame's
# address plus offset, 'S' the stack pointer at entry plus offset, 'C' the
# constant offset, None anything else (a must-fact: every path agrees); an
# offset of None is a known kind at an unknown offset. stale: the value may be
# a stack address of an earlier activation; stack: it may be a stack address of
# this one (both may-facts: some path gives it). A stale value read from the
# frame into a register is kind 'L', its offset the origin (frame offset, load
# address) for the report, 'D' once the code has tested it as data.
TOP = (None, None, False, False)
STALE = (None, None, True, False)


def join(a, b):
    if a == b:
        return a
    if a[0] in ("L", "D") or b[0] in ("L", "D"):
        # a stale address read from the frame on one path at least: its kind and origin are kept where the
        # other path brings nothing stale, or the same; read as data on either path, data
        if not b[2]:
            return (a[0], a[1], True, a[3] or b[3])
        if not a[2]:
            return (b[0], b[1], True, a[3] or b[3])
        kinds = {a[0], b[0]} - {None}
        return ("D" if "D" in kinds else "L", a[1] if a[1] == b[1] else None, True, a[3] or b[3])
    kind = a[0] if a[0] == b[0] else None
    off = a[1] if kind is not None and a[1] == b[1] else None
    if kind == "C" and off is None:
        kind = None     # two constants: a value, not a constant at an unknown offset
    return (kind, off, a[2] or b[2], a[3] or b[3])


def origin(v):
    """(frame offset, load addr) a stale value was read from, or None where paths of two origins met."""
    return v[1] if v[0] in ("L", "D") else None


def add_off(v, d):
    if v[0] in ("L", "D"):
        return v        # an address loaded from a stale slot, moved within its object: the same origin
    if v[0] is None or (v[0] == "C" and (v[1] is None or d is None)):
        return (None, None, v[2], v[3])
    return (v[0], None if v[1] is None or d is None else v[1] + d, v[2], v[3])


# ---------------------------------------------------------------------------
# The object file: the sections, for the jump tables of the resume switch.

def macho_sections(path):
    """[(segname, sectname, addr, size, fileoff)] of a 64-bit arm64 Mach-O object, or None for another file."""
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 32:
        return None, data
    magic, cputype = struct.unpack_from("<II", data, 0)
    if magic != 0xFEEDFACF or cputype != 0x0100000C:
        return None, data
    ncmds = struct.unpack_from("<I", data, 16)[0]
    off = 32
    out = []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", data, off)
        if cmd == 0x19:
            nsects = struct.unpack_from("<I", data, off + 64)[0]
            s = off + 72
            for _ in range(nsects):
                sect = data[s:s + 16].split(b"\0")[0].decode()
                seg = data[s + 16:s + 32].split(b"\0")[0].decode()
                addr, ssize, foff = struct.unpack_from("<QQI", data, s + 32)
                out.append((seg, sect, addr, ssize, foff))
                s += 80
        off += size
    return out, data


def read_mem(sections, data, addr, n):
    for _seg, _sect, a, size, foff in sections:
        if a <= addr and addr + n <= a + size and foff:
            return data[foff + addr - a:foff + addr - a + n]
    return None


# ---------------------------------------------------------------------------
# Disassembly

LINE = re.compile(r"^\s*([0-9a-f]+):\s+(\S+)(?:\s+(.*))?$")
RELOC = re.compile(r"^\s+([0-9a-f]+):\s+(ARM64_RELOC_\w+)\s+(\S+)")
FUNC = re.compile(r"^([0-9a-f]+) <(.+)>:$")


class Ins:
    __slots__ = ("addr", "op", "args", "relocs")

    def __init__(self, addr, op, args):
        self.addr, self.op, self.args, self.relocs = addr, op, args, []


def split_args(s):
    s = s.split(";")[0].split("//")[0].strip()
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "[{":
            depth += 1
        elif ch in "]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parse_listing(text):
    """{function name: [Ins]} of an llvm-objdump -d -r listing."""
    funcs = {}
    cur = None
    for line in text.splitlines():
        m = FUNC.match(line)
        if m:
            cur = funcs.setdefault(m.group(2), [])
            continue
        if cur is None:
            continue
        r = RELOC.match(line)
        if r:
            if cur and int(r.group(1), 16) == cur[-1].addr:
                cur[-1].relocs.append((r.group(2), r.group(3)))
            continue
        m = LINE.match(line)
        if m:
            cur.append(Ins(int(m.group(1), 16), m.group(2), split_args(m.group(3) or "")))
    return funcs


def symbols(objdump, path):
    """{name: (addr, section)} of an object's symbol table."""
    out = subprocess.run([objdump, "-t", path], capture_output=True, text=True)
    syms = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 4 and re.fullmatch(r"[0-9a-f]{16}", parts[0]):
            syms[parts[-1]] = (int(parts[0], 16), parts[-2])
    return syms


# ---------------------------------------------------------------------------
# Registers

XREG = re.compile(r"^[xw](\d+)$")
# The large system extensions' read-modify-write atomics (Arm ARM, SWP, CAS, LD<op>, ST<op>), with their
# acquire/release and byte/halfword forms; CASP (a pair) is the generic rule's
LSE = re.compile(r"^(swp|cas|ld(?:add|clr|eor|set|smax|smin|umax|umin)|st(?:add|clr|eor|set|smax|smin|umax|umin))"
                 r"(?:a|l|al)?(?:b|h)?$")
VREG = re.compile(r"^(?:[qdshb](\d+)|v(\d+)(?:\.\w+)?(?:\[\d+\])?)$")


def xreg(name):
    if name in ("sp", "wsp"):
        return "sp"
    if name in ("fp",):
        return "x29"
    if name in ("lr",):
        return "x30"
    m = XREG.match(name)
    if m:
        return "x" + m.group(1)
    return None


def vreg(name):
    m = VREG.match(name)
    if m:
        return "v" + (m.group(1) or m.group(2))
    return None


def width(op, reg):
    """Bytes a load or a store moves for one register."""
    if op.endswith("b") and not op.startswith("ld1") and op not in ("sub",):
        return 1
    if op.endswith("h"):
        return 2
    if op in ("ldrsw", "ldursw"):
        return 4
    if reg.startswith("x"):
        return 8
    if reg.startswith("w") or reg.startswith("s"):
        return 4
    if reg.startswith("d"):
        return 8
    if reg.startswith("q"):
        return 16
    if reg.startswith("h"):
        return 2
    if reg.startswith("b"):
        return 1
    return 8


def imm(s):
    s = s.strip()
    if not s.startswith("#"):
        return None
    try:
        return int(s[1:], 0)
    except ValueError:
        return None


MEM = re.compile(r"^\[(\w+)(?:,\s*(.+?))?\](!?)$")


def uleb(buf, pos):
    v = shift = 0
    while True:
        b = buf[pos]
        pos += 1
        v |= (b & 0x7F) << shift
        shift += 7
        if not b & 0x80:
            return v, pos


def parse_lsda(sections, data, addr):
    """[(start, length, landing pad)] of the call-site table of the LSDA at addr (offsets from the function's
    start, as the Itanium C++ ABI lays it out with an omitted LPStart), or None where it is laid out otherwise."""
    head = read_mem(sections, data, addr, 1)
    if head is None:
        return None
    buf = None
    for _seg, _sect, a, size, foff in sections:
        if a <= addr < a + size and foff:
            buf = data[foff + addr - a:foff + size]
    if buf is None or len(buf) < 3 or buf[0] != 0xFF:
        return None
    pos = 1
    ttype = buf[pos]
    pos += 1
    if ttype != 0xFF:
        _, pos = uleb(buf, pos)
    enc = buf[pos]
    pos += 1
    if enc not in (0x01, 0x03):
        return None
    n, pos = uleb(buf, pos)
    end = pos + n
    out = []
    while pos < end:
        vals = []
        for _ in range(3):
            if enc == 0x01:
                v, pos = uleb(buf, pos)
            else:
                v = struct.unpack_from("<I", buf, pos)[0]
                pos += 4
            vals.append(v)
        _, pos = uleb(buf, pos)
        out.append(tuple(vals))
    return out


def lsda_map(objdump, path):
    """{function start: LSDA address} of an object's __compact_unwind."""
    out = subprocess.run([objdump, "-u", path], capture_output=True, text=True).stdout
    res = {}
    start = None
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("start:"):
            start = int(line.split()[1], 16)
        elif line.startswith("LSDA:") and start is not None:
            res[start] = int(line.split()[1], 16)
    return res


class State:
    __slots__ = ("r", "v", "stk", "frm", "flags")

    def __init__(self):
        self.r = {}         # x register -> value
        self.v = {}         # v register -> (lo, hi)
        self.stk = {}       # stack offset -> value
        self.frm = {}       # frame offset -> value; a missing slot is TOP, or STALE where the run's default says so
        self.flags = None   # (lhs, rhs, bits) of the last cmp of two constants, or None

    def copy(self):
        s = State()
        s.r, s.v, s.stk, s.frm, s.flags = dict(self.r), dict(self.v), dict(self.stk), dict(self.frm), self.flags
        return s


def join_maps(a, b, default):
    out = {}
    for k in set(a) | set(b):
        v = join(a.get(k, default(k)), b.get(k, default(k)))
        if v != default(k):
            out[k] = v
    return out


def const(n):
    return ("C", n, False, False)


FLAG_SETTERS = {"cmn", "tst", "ccmp", "ccmn", "fcmp", "fcmpe", "fccmp", "fccmpe", "adds", "subs", "ands", "bics",
                "negs", "adcs", "sbcs", "ngcs"}
CALLS = {"bl", "blr", "blraa", "blrab", "blraaz", "blrabz"}


def cond_holds(cond, flags):
    """b.<cond> after `cmp lhs, rhs` of two constants, or None."""
    a, b, bits = flags
    mask = (1 << bits) - 1
    ua, ub = a & mask, b & mask
    sa = ua - (1 << bits) if ua >> (bits - 1) else ua
    sb = ub - (1 << bits) if ub >> (bits - 1) else ub
    d = (ua - ub) & mask
    neg = bool(d >> (bits - 1))
    table = {"eq": ua == ub, "ne": ua != ub, "hs": ua >= ub, "cs": ua >= ub, "lo": ua < ub, "cc": ua < ub,
             "hi": ua > ub, "ls": ua <= ub, "ge": sa >= sb, "lt": sa < sb, "gt": sa > sb, "le": sa <= sb,
             "mi": neg, "pl": not neg}
    return table.get(cond)


class Analysis:
    """The data-flow of one clone over its machine code."""

    def __init__(self, name, ins, sections, data, syms, lsda=None):
        self.name, self.ins = name, ins
        self.sections, self.data, self.syms = sections, data, syms
        self.lsda = lsda
        self.index = {x.addr: i for i, x in enumerate(ins)}
        self.succ = [None] * len(ins)
        self.jt = {}
        self._cfg()

    # -- control flow ------------------------------------------------------
    def _target(self, x):
        for a in x.args:
            m = re.match(r"^0x([0-9a-f]+)", a)
            if m:
                return int(m.group(1), 16)
        return None

    def _jump_table(self, i):
        """(index register, targets) of `br xN` closing a jump table: adrp/add of the table, adr of the
        anchor, a load of the entry, an add of the anchor; None when it is not one (a tail call through a
        register)."""
        reg = xreg(self.ins[i].args[0])
        table = anchor = esize = idxreg = tbase = None
        shift = 0
        bound = None
        for j in range(i - 1, max(0, i - 12) - 1, -1):
            x = self.ins[j]
            a = x.args
            if x.op == "add" and len(a) >= 3 and xreg(a[0]) == reg and anchor is None and esize is None:
                if len(a) == 4 and a[3].startswith("lsl"):
                    shift = int(a[3].split("#")[1], 0)
                continue
            if x.op in ("ldrsw", "ldrb", "ldrh", "ldrsb", "ldrsh", "ldr") and esize is None and len(a) == 2:
                esize = {"ldrsw": 4, "ldrb": 1, "ldrh": 2, "ldrsb": 1, "ldrsh": 2}.get(x.op, 4)
                m = MEM.match(a[1])
                if not m or not m.group(2):
                    return None
                tbase = xreg(m.group(1))
                idxreg = xreg(m.group(2).split(",")[0].strip())
                continue
            if x.op == "adr" and anchor is None:
                anchor = self._target(x)
                continue
            if x.op == "add" and table is None and tbase is not None and xreg(a[0]) == tbase:
                for kind, sym in x.relocs:
                    if kind == "ARM64_RELOC_PAGEOFF12" and sym in self.syms:
                        table = self.syms[sym][0] + self._addend(j)
                continue
            if x.op == "cmp" and bound is None and len(a) == 2 and imm(a[1]) is not None \
                    and idxreg is not None and xreg(a[0]) == idxreg:
                bound = imm(a[1]) + 1
        if table is None or anchor is None or esize is None or idxreg is None:
            return None
        fmt = {1: "<B", 2: "<H", 4: "<i"}[esize]
        out = []
        limit = bound if bound is not None else 4096
        while len(out) < limit:
            raw = read_mem(self.sections, self.data, table + len(out) * esize, esize)
            if raw is None:
                break
            t = anchor + (struct.unpack(fmt, raw)[0] << shift)
            if t not in self.index:
                if bound is not None:
                    return None
                break
            out.append(self.index[t])
        return (idxreg, out) if out else None

    def _addend(self, j):
        # ARM64_RELOC_ADDEND stands on the instruction beside the relocation it modifies
        for kind, val in self.ins[j].relocs:
            if kind == "ARM64_RELOC_ADDEND":
                return int(val, 0)
        return 0

    def _cfg(self):
        self.calls = set()
        for i, x in enumerate(self.ins):
            op = x.op
            nxt = [i + 1] if i + 1 < len(self.ins) else []
            ext = any(k == "ARM64_RELOC_BRANCH26" for k, _ in x.relocs)
            t = self._target(x)
            if op == "b":
                self.succ[i] = [self.index[t]] if not ext and t in self.index else "exit"
            elif op.startswith("b.") or op in ("cbz", "cbnz", "tbz", "tbnz"):
                self.succ[i] = nxt + ([self.index[t]] if not ext and t in self.index else [])
            elif op in ("ret", "retaa", "retab", "eret"):
                self.succ[i] = "exit"
            elif op in ("br", "braa", "brab", "braaz", "brabz"):
                jt = self._jump_table(i)
                if jt is None:
                    self.succ[i] = "exit"     # a tail call through a register: a symmetric transfer
                else:
                    self.jt[i] = jt
                    self.succ[i] = sorted(set(jt[1]))
            elif op in ("brk", "udf", "hlt"):
                self.succ[i] = []
            elif op in CALLS:
                callee = next((s for k, s in x.relocs if k == "ARM64_RELOC_BRANCH26"), None)
                self.succ[i] = [] if callee in NORETURN else nxt
                self.calls.add(i)
            else:
                self.succ[i] = nxt
        # code the normal flow does not reach is a landing pad: entered, as the unwinder enters it, from
        # every call, with the callee-saved registers of the call
        seen = {0}
        st = [0]
        while st:
            i = st.pop()
            s = self.succ[i]
            if s == "exit":
                continue
            for j in s:
                if j not in seen:
                    seen.add(j)
                    st.append(j)
        # the landing pad of each call, from the call-site table of the function's LSDA; without one, every
        # region the normal flow does not reach is taken as a pad of every call
        self.pad_of = {}
        sites = parse_lsda(self.sections, self.data, self.lsda) if self.lsda is not None else None
        if sites is not None:
            start = self.ins[0].addr
            for i in self.calls:
                off = self.ins[i].addr - start
                for s0, n, lp in sites:
                    if s0 <= off < s0 + n:
                        if lp and start + lp in self.index:
                            self.pad_of[i] = [self.index[start + lp]]
                        break
            self.pads = sorted({p for v in self.pad_of.values() for p in v})
        else:
            self.pads = [i for i in range(len(self.ins)) if i not in seen and (i == 0 or (i - 1) in seen)]
            self.pad_of = {i: self.pads for i in self.calls}
        lead = set(self.pads)
        for k, s in enumerate(self.succ):
            if isinstance(s, list):
                lead.update(j for j in s if j != k + 1)
        self.leaders = lead

    def index_slot(self):
        """The frame offset of the suspend index: the slot a narrow load reads into the register the first
        branch of the clone tests (cbz, tbz, b.cond after cmp, a jump table), or None."""
        st = State()
        st.r["x0"] = ("F", 0, False, False)
        st.r["sp"] = ("S", 0, False, True)
        loaded = {}
        last_cmp = None
        for i, x in enumerate(self.ins):
            op, a = x.op, x.args
            s = self.succ[i]
            if op in ("cbz", "cbnz", "tbz", "tbnz"):
                return loaded.get(xreg(a[0]))
            if op.startswith("b."):
                return loaded.get(last_cmp)
            if i in self.jt:
                return loaded.get(self.jt[i][0])
            if s == "exit" or s != [i + 1]:
                return None
            if op == "cmp" and a:
                last_cmp = xreg(a[0])
            if op in ("ldrb", "ldrh", "ldurb", "ldurh") or (op in ("ldr", "ldur") and a and a[0].startswith("w")):
                region, off, _b, _w = self.address(st, a[1], None) if len(a) == 2 else (None, None, None, None)
                if region == "frm":
                    loaded[xreg(a[0])] = off
                    continue
            if a and xreg(a[0]) in loaded and op not in ("cmp", "cmn", "tst") and not op.startswith("st"):
                del loaded[xreg(a[0])]
            if op.startswith("ldp") and len(a) > 1 and xreg(a[1]) in loaded:
                del loaded[xreg(a[1])]
            self.step(x, st, lambda k: TOP, {}, {})
        return None

    def decide(self, i, st):
        """The successors of instruction i the state allows."""
        s = self.succ[i]
        x = self.ins[i]
        if i in self.jt:
            v = self.get(st, "x" + self.jt[i][0][1:])
            targets = self.jt[i][1]
            if v[0] == "C" and 0 <= v[1] < len(targets):
                return [targets[v[1]]]
            return s
        if len(s) != 2:
            return s
        fall, taken = s
        op, a = x.op, x.args
        res = None
        if op in ("cbz", "cbnz"):
            v = self.get(st, a[0])
            if v[0] == "C":
                zero = v[1] & ((1 << (32 if a[0].startswith("w") else 64)) - 1) == 0
                res = zero if op == "cbz" else not zero
        elif op in ("tbz", "tbnz"):
            v = self.get(st, a[0])
            bit = imm(a[1])
            if v[0] == "C" and bit is not None:
                clear = not (v[1] >> bit) & 1
                res = clear if op == "tbz" else not clear
        elif op.startswith("b.") and st.flags is not None:
            res = cond_holds(op[2:], st.flags)
        if res is None:
            return s
        return [taken] if res else [fall]

    # -- the run -------------------------------------------------------------
    def run(self, index_slot, entry_index, stale_slots, final=None):
        """(findings, {index at the exit or None: slots that may hold a stack address there}, stores).
        findings: {(load addr, frame offset)}; stores: {frame offset: addrs storing a stack address}."""
        stale_slots = frozenset(stale_slots)
        self.keep = () if index_slot is None else (index_slot,)

        def fdefault(k):
            return STALE if k in stale_slots else TOP

        entry = State()
        entry.r["x0"] = ("F", 0, False, False)
        entry.r["sp"] = ("S", 0, False, True)
        if index_slot is not None and entry_index is not None:
            entry.frm[index_slot] = const(entry_index)
        if final is not None:
            # a destroy clone entered after the final suspension (frame+0 null) or after another one (frame+0
            # the resume function, any address but 0: 1 stands for it in the branches)
            entry.frm[0] = const(0 if final else 1)

        def key_of(st):
            # states are kept apart by the value of the suspend index: the paths of two suspensions that meet
            # at the one `ret` of the clone are not joined there
            # and a path past the final suspension (frame+0 nulled) is kept apart from the regular suspensions
            # it shares the epilogue with
            v = st.frm.get(index_slot, TOP) if index_slot is not None else TOP
            index = v[1] if v[0] == "C" else None
            rf = st.frm.get(0, TOP)
            if rf[0] == "C" and rf[1] == 0:
                return ("final", index)
            return index

        states = {(0, key_of(entry)): entry}
        work = [(0, key_of(entry))]
        findings = set()
        exits = {}
        stores = {}
        while work:
            item = work.pop()
            st = states[item].copy()
            i = item[0]
            while True:
                self.step(self.ins[i], st, fdefault, findings, stores)
                if i in self.pad_of:
                    ps = st.copy()
                    for r in list(ps.r):
                        if r != "sp" and int(r[1:]) <= 18:
                            del ps.r[r]
                    ps.v = {k: (v[0], TOP) for k, v in ps.v.items() if 8 <= int(k[1:]) <= 15}
                    ps.flags = None
                    k = key_of(ps)
                    for p in self.pad_of[i]:
                        if self.merge(states, (p, k), ps, fdefault):
                            work.append((p, k))
                s = self.succ[i]
                if s == "exit":
                    # the final suspension nulls the resume pointer (frame+0) and leaves the index as it was:
                    # nothing resumes from it, only the destroy clone runs after it
                    key = key_of(st)
                    exits[key] = st.frm if key not in exits else join_maps(exits[key], st.frm, fdefault)
                    break
                s = self.decide(i, st)
                k = key_of(st)
                if len(s) == 1 and s[0] == i + 1 and (i + 1, k) not in states and (i + 1) not in self.leaders:
                    i += 1
                    continue
                for j in s:
                    if self.merge(states, (j, k), st, fdefault):
                        work.append((j, k))
                break
        tainted = {}
        for key, frm in exits.items():
            t = set()
            for k in set(frm) | stale_slots:
                v = frm.get(k, fdefault(k))
                if v[2] or v[3]:
                    t.add(k)
            tainted[key] = t
        return findings, tainted, stores

    def same(self, a, b):
        return a.r == b.r and a.v == b.v and a.stk == b.stk and a.frm == b.frm and a.flags == b.flags

    def join_state(self, a, b, fdefault):
        s = State()
        s.r = join_maps(a.r, b.r, lambda k: TOP)
        for k in set(a.v) | set(b.v):
            x = a.v.get(k, (TOP, TOP))
            y = b.v.get(k, (TOP, TOP))
            j = (join(x[0], y[0]), join(x[1], y[1]))
            if j != (TOP, TOP):
                s.v[k] = j
        s.stk = join_maps(a.stk, b.stk, lambda k: TOP)
        s.frm = join_maps(a.frm, b.frm, fdefault)
        s.flags = a.flags if a.flags == b.flags else None
        return s

    def merge(self, states, j, st, fdefault):
        old = states.get(j)
        if old is None:
            states[j] = st.copy()
            return True
        new = self.join_state(old, st, fdefault)
        if self.same(new, old):
            return False
        states[j] = new
        return True

    # -- registers and memory --------------------------------------------------
    def get(self, st, name):
        if name in ("xzr", "wzr"):
            return const(0)
        r = xreg(name)
        if r is None:
            return TOP
        v = st.r.get(r, TOP)
        if name.startswith("w"):
            return const(v[1] & 0xFFFFFFFF) if v[0] == "C" else TOP
        return v

    def put(self, st, name, val):
        r = xreg(name)
        if r is None:
            v = vreg(name)
            if v is not None:
                st.v.pop(v, None)
            return
        if name.startswith("w"):
            val = const(val[1] & 0xFFFFFFFF) if val[0] == "C" else TOP
        if val == TOP:
            st.r.pop(r, None)
        else:
            st.r[r] = val

    def use(self, st, x, mem, findings):
        """A memory operand whose base may be a stale address: a finding."""
        m = MEM.match(mem)
        if m:
            v = self.get(st, m.group(1)) if xreg(m.group(1)) else TOP
            if v[2]:
                findings.add((x.addr, origin(v)))
            if m.group(2):
                r = m.group(2).split(",")[0].strip()
                if xreg(r) and not r.startswith("#"):
                    v = self.get(st, r)
                    if v[2]:
                        findings.add((x.addr, origin(v)))

    def address(self, st, mem, post):
        """(region, offset, base register, new base value or None) of a memory operand."""
        m = MEM.match(mem)
        if not m:
            return None, None, None, None
        base = xreg(m.group(1))
        bval = st.r.get(base, TOP) if base else TOP
        rest = m.group(2)
        off = 0
        if rest:
            off = imm(rest)
            if off is None:
                return None, None, None, None    # a register offset: an unknown slot
        writeback = None
        if m.group(3) == "!":
            writeback = add_off(bval, off)
        elif post is not None:
            writeback = add_off(bval, post)
            off = 0
        if bval[0] in ("F", "S") and bval[1] is not None:
            return ("frm" if bval[0] == "F" else "stk"), bval[1] + off, base, writeback
        return None, None, base, writeback

    def write_mem(self, st, region, off, n, vals, fdefault):
        """Bytes [off, off + n) written with vals, one per 8 bytes; a slot written in part becomes TOP."""
        mem = st.frm if region == "frm" else st.stk
        dflt = fdefault if region == "frm" else (lambda k: TOP)
        for k in range(off - 7, off + n):
            if (k - off) % 8 != 0 or n - (k - off) < 8:
                if k in mem or dflt(k) != TOP:
                    if off <= k < off + n or k + 8 > off:
                        mem[k] = TOP
                        if dflt(k) == TOP:
                            del mem[k]
        for idx in range(0, n - 7, 8):
            v = vals[idx // 8] if idx // 8 < len(vals) else TOP
            if v == dflt(off + idx):
                mem.pop(off + idx, None)
            else:
                mem[off + idx] = v

    def step(self, x, st, fdefault, findings, stores):
        op, a = x.op, x.args
        # -- stores ----------------------------------------------------------
        if op in ("str", "stur", "strb", "strh", "sturb", "sturh", "stp", "stnp", "stlr", "stlrb", "stlrh",
                  "stlur", "stlurb", "stlurh"):
            pair = op in ("stp", "stnp")
            regs = a[:2] if pair else a[:1]
            mi = 2 if pair else 1
            if len(a) <= mi:
                return
            post = imm(a[mi + 1]) if len(a) > mi + 1 else None
            self.use(st, x, a[mi], findings)
            region, off, base, wb = self.address(st, a[mi], post)
            if region is None:
                # a stale address written to memory outside the frame and the stack: it escapes
                for r in regs:
                    v = vreg(r)
                    vals = list(st.v.get(v, (TOP, TOP))) if v is not None and r[0] in "qd" else [self.get(st, r)]
                    for val in vals:
                        if val[2]:
                            findings.add((x.addr, origin(val)))
            if region is not None:
                vals = []
                n = 0
                wide = True
                for r in regs:
                    w = width(op, r)
                    n += w
                    v = vreg(r)
                    if v is not None and r[0] in "qd":
                        lo, hi = st.v.get(v, (TOP, TOP))
                        vals += [lo, hi] if w == 16 else [lo]
                    elif w == 8:
                        vals.append(self.get(st, r))
                    else:
                        wide = False
                        vals.append(self.get(st, r) if xreg(r) else TOP)
                if wide:
                    self.write_mem(st, region, off, n, vals, fdefault)
                    if region == "frm":
                        for k, v in enumerate(vals):
                            if v[3]:
                                stores.setdefault(off + 8 * k, set()).add(x.addr)
                else:
                    self.write_mem(st, region, off, n, [], fdefault)
                    if not pair and vals[0][0] == "C":
                        # a narrow constant (the suspend index) kept at its offset
                        mem = st.frm if region == "frm" else st.stk
                        mem[off] = const(vals[0][1] & ((1 << (8 * n)) - 1))
            if wb is not None and base:
                st.r[base] = wb
            return
        # -- loads -----------------------------------------------------------
        if op in ("ldr", "ldur", "ldp", "ldnp", "ldrb", "ldrh", "ldrsb", "ldrsh", "ldrsw", "ldurb", "ldurh",
                  "ldursb", "ldursh", "ldursw", "ldpsw", "ldar", "ldapr", "ldaxr", "ldxr", "ldarb", "ldarh",
                  "ldaprb", "ldaprh", "ldapur", "ldapurb", "ldapurh"):
            pair = op in ("ldp", "ldnp", "ldpsw")
            regs = a[:2] if pair else a[:1]
            mi = 2 if pair else 1
            if len(a) <= mi or not a[mi].startswith("["):
                for r in regs:
                    self.put(st, r, TOP)
                return
            post = imm(a[mi + 1]) if len(a) > mi + 1 else None
            self.use(st, x, a[mi], findings)
            region, off, base, wb = self.address(st, a[mi], post)
            pos = off
            for r in regs:
                w = width(op, r)
                if region is not None and w >= 8:
                    if region == "frm":
                        vals = [st.frm.get(pos + d, fdefault(pos + d)) for d in range(0, w, 8)]
                        # a stale value read: an address of an earlier activation's stack, until it is used
                        # (an address of memory read or written, an argument, a value stored outside the
                        # frame and the stack) only data; the origin travels with it
                        vals = [("L", (pos + d, x.addr), True, v[3]) if v[2] else v
                                for d, v in zip(range(0, w, 8), vals)]
                        if AT_LOAD:
                            for v in vals:
                                if v[2]:
                                    findings.add((x.addr, v[1]))
                    else:
                        vals = [st.stk.get(pos + d, TOP) for d in range(0, w, 8)]
                    v = vreg(r)
                    if v is not None and r[0] in "qd":
                        st.v[v] = (vals[0], vals[1] if len(vals) > 1 else TOP)
                    else:
                        self.put(st, r, vals[0])
                elif region is not None and not op.startswith("ldrs") and not op.startswith("ldurs") \
                        and xreg(r):
                    mem = st.frm if region == "frm" else st.stk
                    v = mem.get(pos, TOP)
                    self.put(st, r, const(v[1] & ((1 << (8 * w)) - 1)) if v[0] == "C" else TOP)
                else:
                    self.put(st, r, TOP)
                pos = None if pos is None else pos + w
            if wb is not None and base and base not in [xreg(r) for r in regs]:
                st.r[base] = wb
            return
        # -- calls -------------------------------------------------------------
        if op in CALLS:
            # a stale address given to a callee (an argument, the result's address in x8) or called
            target = (xreg(a[0]),) if a and op in ("blr", "br", "blraa", "blrab", "braa", "brab") else ()
            for r in ("x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8") + target:
                v = st.r.get(r, TOP)
                # x8, the address of a result, is a scratch register too: a value the code has tested or
                # masked (a tagged word, kind D) is not taken for one
                if v[2] and not (r == "x8" and v[0] == "D"):
                    findings.add((x.addr, origin(v)))
            # a callee may write any stack object whose address it was given: the stack slots keep only the
            # frame's addresses (spilled frame pointers); a stack address itself is rematerialised, not spilled
            st.stk = {k: v for k, v in st.stk.items() if v[0] == "F" and not v[2] and not v[3]}
            # and the frame object whose address it was given (a result, `this`): its first CALLEE_WRITES
            # bytes are written. A spill slot of CoroSplit, where the defect keeps its address, is never
            # passed by address: the window only spares objects a report too many
            for r in ("x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8"):
                v = st.r.get(r, TOP)
                # the frame's own address is the coroutine's handle, not an object given to be written
                if v[0] == "F" and v[1] is not None and v[1] >= 16:
                    # the suspend index is CoroSplit's, written by no callee
                    keep = {k: st.frm[k] for k in self.keep if k in st.frm}
                    self.write_mem(st, "frm", v[1], CALLEE_WRITES, [TOP] * (CALLEE_WRITES // 8), fdefault)
                    st.frm.update(keep)
            for r in list(st.r):
                if r != "sp" and (int(r[1:]) <= 18 or r == "x30"):
                    del st.r[r]
            st.v = {k: (v[0], TOP) for k, v in st.v.items() if 8 <= int(k[1:]) <= 15 and v[0] != TOP}
            st.flags = None
            return
        # -- the read-modify-write atomics of the large system extensions ---------
        # SWP and LD<op> `Rs, Rt, [Xn]` store (or combine) Rs and load the old value into Rt; CAS `Rs, Rt, [Xn]`
        # compares with Rs, stores Rt and loads the old value into Rs; ST<op> `Rs, [Xn]` combines Rs and loads
        # nothing. The register written is the one loaded, never the first operand alone (SWP's first is
        # only read); the memory operand is an access; a stale value stored outside the frame and the stack
        # escapes, as at a store
        lse = LSE.match(op)
        if lse and len(a) >= 2 and a[-1].startswith("["):
            mem = a[-1]
            kind = lse.group(1)
            if kind == "cas" and len(a) == 3:
                stored, loaded = a[1], a[0]
            elif kind.startswith("st") or len(a) == 2:
                stored, loaded = a[0], None
            else:
                stored, loaded = a[0], a[1]
            self.use(st, x, mem, findings)
            region, off, _, _ = self.address(st, mem, None)
            sv = self.get(st, stored)
            if region is None:
                if sv[2]:
                    findings.add((x.addr, origin(sv)))
            else:
                self.write_mem(st, region, off, width(op, stored), [], fdefault)
            if loaded is not None:
                self.put(st, loaded, TOP)
            return
        if not a:
            return
        if op in ("cbz", "cbnz", "tbz", "tbnz", "cmp", "cmn", "tst", "ccmp", "ccmn"):
            # a stale value read as data: kind D
            for r in a[:1] if op in ("cbz", "cbnz", "tbz", "tbnz") else a[:2]:
                rr = xreg(r)
                if rr and st.r.get(rr, TOP)[0] == "L":
                    v = st.r[rr]
                    st.r[rr] = ("D", v[1], v[2], v[3])
        if op == "cmp" and len(a) == 2:
            lhs = self.get(st, a[0])
            k = imm(a[1])
            rhs = const(k) if k is not None else self.get(st, a[1])
            st.flags = (lhs[1], rhs[1], 32 if a[0].startswith("w") else 64) \
                if lhs[0] == "C" and rhs[0] == "C" else None
            return
        if op in FLAG_SETTERS:
            st.flags = None
        # -- moves and arithmetic --------------------------------------------
        d = a[0]
        if op in ("mov", "movz") and len(a) == 2:
            k = imm(a[1])
            if k is not None and xreg(d):
                self.put(st, d, const(k))
                return
            dv, sv = vreg(d), vreg(a[1])
            if dv is not None and sv is not None and "[" not in d and "[" not in a[1]:
                st.v[dv] = st.v.get(sv, (TOP, TOP))
                return
            if dv is not None and ".d" in d and d.endswith("[1]") and xreg(a[1]):
                st.v[dv] = (st.v.get(dv, (TOP, TOP))[0], self.get(st, a[1]))
                return
            if dv is not None and ".d" in d and d.endswith("[0]") and xreg(a[1]):
                st.v[dv] = (self.get(st, a[1]), st.v.get(dv, (TOP, TOP))[1])
                return
            if xreg(d) and sv is not None and ".d" in a[1]:
                lo, hi = st.v.get(sv, (TOP, TOP))
                self.put(st, d, hi if a[1].endswith("[1]") else lo)
                return
            self.put(st, d, self.get(st, a[1]) if xreg(a[1]) or a[1] in ("xzr", "wzr") else TOP)
            return
        if op == "ins" and len(a) == 2 and vreg(d) is not None and xreg(a[1]):
            lo, hi = st.v.get(vreg(d), (TOP, TOP))
            st.v[vreg(d)] = (lo, self.get(st, a[1])) if d.endswith("[1]") else (self.get(st, a[1]), hi)
            return
        if op == "fmov" and len(a) == 2:
            dv = vreg(d)
            if dv is not None and d.startswith("d") and xreg(a[1]):
                st.v[dv] = (self.get(st, a[1]), TOP)
                return
            if xreg(d) and vreg(a[1]) is not None and a[1].startswith("d"):
                self.put(st, d, st.v.get(vreg(a[1]), (TOP, TOP))[0])
                return
        if op in ("add", "sub") and len(a) >= 3 and xreg(d):
            src = self.get(st, a[1])
            k = imm(a[2])
            if k is not None:
                if len(a) == 4 and "lsl" in a[3]:
                    k <<= int(a[3].split("#")[1], 0)
                self.put(st, d, add_off(src, k if op == "add" else -k))
                return
            other = self.get(st, a[2])
            if op == "add" and src[0] in (None, "C") and other[0] in ("F", "S"):
                src, other = other, src
            stale, stack = src[2] or other[2], src[3] or other[3]
            kind = src[0] if src[0] in ("F", "S") else None
            self.put(st, d, (kind, None, stale, stack))
            return
        if op == "csel" and len(a) == 4 and xreg(d):
            self.put(st, d, join(self.get(st, a[1]), self.get(st, a[2])))
            return
        if op in ("cmn", "tst", "ccmp", "ccmn", "fcmp", "fcmpe", "fccmp", "fccmpe", "prfm", "prfum", "nop",
                  "dmb", "dsb", "isb", "hint", "bti", "pacibsp", "autibsp", "paciasp", "autiasp", "msr", "clrex",
                  "yield", "st1", "st2", "st3", "st4", "stxr", "stlxr", "stxp", "stlxp") or op.startswith("b.") \
                or op in ("b", "cbz", "cbnz", "tbz", "tbnz", "ret", "br"):
            return
        # anything else writes its first operand with an unknown value
        if xreg(d):
            self.put(st, d, TOP)
            if op in ("ldaxp", "ldxp", "casp", "caspa", "caspal", "caspl") and len(a) > 1:
                self.put(st, a[1], TOP)
        elif d.startswith("{"):
            for r in re.findall(r"v\d+", d):
                st.v.pop(r, None)
        else:
            v = vreg(d)
            if v is not None:
                st.v.pop(v, None)


def analyse_coroutine(clones, sections, data, syms, base, lsdas=None):
    """[(clone, load addr, frame offset, store addrs)] of one coroutine's clones.

    The resume clone is run once per value of the suspend index (the first run: index 0, nothing stale;
    every index a suspension leaves: the slots that may hold a stack address at that suspension), the
    branches on the index decided, until the stale sets are stable; the destroy and cleanup clones then once
    per index. A clone whose index the tool cannot find is run once, every stale slot at its entry."""
    resume = clones.get(".resume")
    if resume is None:
        return []
    lsdas = lsdas or {}
    an = Analysis(base + ".resume", resume, sections, data, syms, lsdas.get(resume[0].addr))
    # the whole set first, no index: a superset of what the runs per index find
    tainted = set()
    stores = {}
    for _ in range(16):
        f, t, s = an.run(None, None, tainted)
        new = set().union(*t.values()) if t else set()
        for k, v in s.items():
            stores.setdefault(k, set()).update(v)
        if new <= tainted:
            break
        tainted |= new
    rest = {suf: Analysis(base + suf, clones[suf], sections, data, syms, lsdas.get(clones[suf][0].addr))
            for suf in CLONES[1:] if clones.get(suf)}
    if not f and not any(o.run(None, None, tainted)[0] for o in rest.values()):
        return []
    idx = an.index_slot()
    by_index = {}
    if idx is not None:
        parts = {0}
        for _ in range(64):
            changed = False
            for p in sorted(parts):
                stale = set() if p == 0 else by_index.get(p, set()) | by_index.get(None, set())
                _f, t, _s = an.run(idx, p, stale)
                for key, slots in t.items():
                    if isinstance(key, int) and key not in parts:
                        parts.add(key)
                        changed = True
                    if not slots <= by_index.get(key, set()):
                        by_index.setdefault(key, set()).update(slots)
                        changed = True
            if not changed:
                break
    out = []
    for suf in CLONES:
        ins = clones.get(suf)
        if ins is None:
            continue
        clone = an if suf == ".resume" else rest[suf]
        found = set()
        if suf == ".resume" and idx is not None:
            # each suspension's slots stale where it resumes; an exit whose index is unknown, everywhere
            for p in sorted(k for k in by_index if isinstance(k, int)) or [0]:
                stale = set() if p == 0 else by_index.get(p, set()) | by_index.get(None, set())
                f, _t, _s = clone.run(idx, p, stale)
                found |= f
        elif idx is not None:
            # the destroy and cleanup clones run after any suspension, the final one included, with the index
            # and the resume pointer that suspension left; an exit whose index is unknown joins every index of
            # its kind
            finals = [k for k in by_index if isinstance(k, tuple)]
            others = [k for k in by_index if not isinstance(k, tuple)]
            fin_unknown = by_index.get(("final", None), set())
            unknown = by_index.get(None, set())
            for key in sorted(by_index, key=str):
                if isinstance(key, int):
                    f, _t, _s = clone.run(idx, key, by_index[key] | unknown, False)
                elif key is None:
                    f, _t, _s = clone.run(None, None, set().union(*(by_index[k] for k in others)), False)
                elif key[1] is not None:
                    f, _t, _s = clone.run(idx, key[1], by_index[key] | fin_unknown, True)
                else:
                    f, _t, _s = clone.run(None, None, set().union(*(by_index[k] for k in finals)), True)
                found |= f
        else:
            f, _t, _s = clone.run(None, None, tainted)
            found |= f
        for (addr, org) in sorted(found, key=lambda f: (f[0], f[1] or (-1, -1))):
            if org is None:
                if stores:
                    out.append((base + suf, addr, None, None, sorted(set().union(*stores.values()))))
            elif org[0] in stores:
                out.append((base + suf, addr, org[0], org[1], sorted(stores[org[0]])))
    return out


def analyse_listing(listing, sections, data, syms, lsdas=None):
    """[(clone, load addr, frame offset, store addrs)] of one object's listing."""
    groups = {}
    for name, ins in parse_listing(listing).items():
        for suf in CLONES:
            if name.endswith(suf) and ins:
                groups.setdefault(name[:-len(suf)], {})[suf] = ins
    out = []
    for base, clones in sorted(groups.items()):
        out += analyse_coroutine(clones, sections, data, syms, base, lsdas)
    return out


def scan_object(objdump, path):
    """(path, findings, skipped reason or None, failure or None)."""
    try:
        return scan_one(objdump, path) + (None,)
    except Exception as e:   # a defect of the tool: the run fails, never reads as clean
        return path, [], None, f"{type(e).__name__}: {e}"


def scan_one(objdump, path):
    sections, data = macho_sections(path)
    if sections is None:
        return path, [], "not an arm64 Mach-O object"
    syms = symbols(objdump, path)
    names = [n for n in syms if n.endswith(CLONES)]
    if not names:
        return path, [], None
    out = subprocess.run([objdump, "-d", "-r", "--no-show-raw-insn", "--disassemble-symbols=" + ",".join(names), path],
                         capture_output=True, text=True)
    if out.returncode != 0:
        return path, [], "llvm-objdump failed: " + out.stderr.strip()[:200]
    return path, analyse_listing(out.stdout, sections, data, syms, lsda_map(objdump, path)), None


def find_objects(paths):
    objs = []
    for p in paths:
        if os.path.isdir(p):
            lib = os.path.join(p, "CMakeFiles", "sgcl.dir")
            root = lib if os.path.isdir(lib) else p
            for d, _dirs, files in os.walk(root):
                for f in files:
                    if f.endswith(".o"):
                        objs.append(os.path.join(d, f))
        elif os.path.isfile(p):
            objs.append(p)
        else:
            print(f"coro_stack_spill: no such file or directory: {p}", file=sys.stderr)
            return None
    return sorted(objs)


def find_tool(cands, given=None):
    if given:
        return given if os.path.exists(given) or shutil.which(given) else None
    for c in cands:
        if os.path.isabs(c) and os.path.exists(c):
            return c
        if not os.path.isabs(c) and shutil.which(c):
            return shutil.which(c)
    return None


def demangle(names):
    tool = find_tool(CXXFILT_CANDIDATES)
    if not tool or not names:
        return {n: n for n in names}
    out = subprocess.run([tool, "-_"] if "llvm" in tool else [tool], input="\n".join(names), capture_output=True,
                         text=True).stdout.splitlines()
    return dict(zip(names, out)) if len(out) == len(names) else {n: n for n in names}


def read_allow(path):
    allow = {}
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.split("#")[0].strip()
            if not line:
                continue
            parts = line.split(None, 1)
            if len(parts) < 2:
                print(f"{path}:{n}: an allow line without a reason", file=sys.stderr)
                return None
            allow[parts[0]] = (n, parts[1])
    return allow


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--objdump")
    ap.add_argument("--allow")
    ap.add_argument("--at-load", action="store_true")
    ap.add_argument("-j", type=int, default=os.cpu_count() or 4)
    args = ap.parse_args(argv)
    if args.at_load:
        global AT_LOAD
        AT_LOAD = True
        os.environ["CORO_STACK_SPILL_AT_LOAD"] = "1"   # for the worker processes
    objdump = find_tool(OBJDUMP_CANDIDATES, args.objdump)
    if objdump is None:
        print("coro_stack_spill: no llvm-objdump (brew install llvm, or --objdump)", file=sys.stderr)
        return 2
    objs = find_objects(args.paths)
    if not objs:
        if objs is not None:
            print("coro_stack_spill: no object to read", file=sys.stderr)
        return 2
    allow = read_allow(args.allow) if args.allow else {}
    if allow is None:
        return 2
    results = []
    # the analysis is Python, one process per worker
    with concurrent.futures.ProcessPoolExecutor(max_workers=max(1, args.j)) as ex:
        for r in ex.map(scan_object, [objdump] * len(objs), objs, chunksize=4):
            results.append(r)
    failed = [r for r in results if r[3] is not None]
    for path, _f, _why, fail in failed:
        print(f"coro_stack_spill: {path}: the analysis failed: {fail}", file=sys.stderr)
    if failed:
        return 2
    read = [r for r in results if r[2] is None]
    for path, _f, why, _fail in results:
        if why is not None:
            print(f"coro_stack_spill: {path}: skipped: {why}", file=sys.stderr)
    if not read:
        print("coro_stack_spill: no arm64 Mach-O object among the paths", file=sys.stderr)
        return 2
    findings = [(path, f) for path, fs, _why, _fail in read for f in fs]
    names = demangle(sorted({f[0] for _p, f in findings}))
    used = set()
    status = 0
    nfunc = set()
    for path, (clone, addr, off, load, st) in findings:
        if clone in allow:
            used.add(clone)
            continue
        status = 1
        nfunc.add((path, clone))
        where = ", ".join(f"0x{s:x}" for s in st) or "?"
        what = f"loaded at 0x{load:x} from frame+0x{off:x}" if off is not None else "loaded from the frame"
        shown = os.path.relpath(path)
        if shown.startswith(".."):
            shown = os.path.abspath(path)
        print(f"{shown}: {clone}: use at 0x{addr:x} of a stack address {what}; "
              f"stored at {where}")
        print(f"    {names.get(clone, clone)}")
    for clone, (n, _why) in sorted(allow.items(), key=lambda kv: kv[1][0]):
        if clone not in used:
            print(f"{args.allow}:{n}: allowed {clone} matches no finding", file=sys.stderr)
            status = 1
    print(f"coro_stack_spill: {len(read)} objects, {len(nfunc)} clones with a finding", file=sys.stderr)
    return status


if __name__ == "__main__":
    sys.exit(main())
