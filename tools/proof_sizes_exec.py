#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The verdicts of tools/proof_sizes.py checked by execution (DESIGN 1384).

    python3 -I tools/proof_sizes_exec.py [--seeds 1,2,3] [--campaign] [--tool DIR] [--root DIR] [--cxx CXX]
        [--cxx-flags FLAGS] [--z3 PATH] [--keep DIR] [--emit DIR] [--only FORM,...] [--no-net] [--quiet]

A generator writes, from a fixed seed, small classes in the two shapes the tool reads: a class template
`tiny<T, N>` defined whole in its header (slots `T _v[N]`, a stored size `_size`, helpers with size effects and
preconditions) and a class `note` whose static members are defined in a source file (texts, vectors, positions,
conversions). Each case is one form of the tool's lists (the sites of docs/tools/proof_sizes.md's "What it checks",
the inventory of the facts the walk keeps and what ends each, the classification of uses, casts and calls, the facts
once read from a type's spelling, the control-flow shapes of the defects the reviews found), in a variant whose
obligation is true for every capacity and size and one where it is false, with the falsifying values in hand. The
generator knows which by construction, never from the tool or the solver. The same seed gives the same cases, byte for
byte.

Every case is written twice from one tree of fragments: the text the tool reads, and a run text in which every site
the generator wrote is a check of the case's own (namespace ck of the run header): a sum or a difference that wraps,
an index or a step outside the region the generator built, a count times sizeof(T) past the slots, a conversion that
loses its value, a stored size above N, a call's precondition, an assert, a loop's step that wraps, an invariant or a
function's end that does not hold. A check that fails records its site; the first failure of a call is its stop. A
failed sum, difference, conversion, count or store gives the value the plain program computes and the call goes on (no
behaviour is undefined there, and the tool assumes nothing of such an obligation after it): a later failure in that
call is recorded as one "past a wrap". Any other failure gives a safe value and nothing later in the call is recorded.
A driver calls each member over capacities 0 to 4, every size, the boundary values of each parameter (0, 1, N - 1, N,
N + 1, values next to 2^64, the size and its neighbours) and the case's falsifying values, objects of every size up
to a few elements and, where a parameter may alias this object, this object itself. The run build also carries the
address and undefined-behaviour sanitizers and libc++'s hardened mode as a net under the checks: a run the net stops
names a site the generator failed to check, a defect of the harness.

The comparison, per site (matched to the tool's lines by its line and its text): a "holds" where the run stopped for
some input is a wrong proof (status 1), and so is a site the tool lists nowhere where a run stops (its exit 0 claims
every obligation holds); `S1` on a site true by construction is a weaker answer; `S2` is counted by form. A site the
generator planted false that no run stops, or one planted true that a run stops, is a defect of the harness (status
2). The counts are printed by kind and form.

    --seeds L      the seeds, a comma list (default 1)
    --campaign     larger shapes: more envelopes around a check and its use, more padding, more variants per form
    --tool DIR     the proof_sizes.py and proof_ast.py of DIR in place of the tree's (an earlier round's tool)
    --emit DIR     write the cases' files under DIR and stop (no compiler, no solver)
    --only F,...   only the forms named (a prefix each)
    --no-net       the run build without the sanitizers
    --keep DIR     keep the scratch files under DIR
    --report FILE  the whole report (every count, wrong proof and defect of the harness) also into FILE
    --jobs J       drivers built and run beside the tool's runs (2); the tool runs one at a time, so one solver runs
    --cap S, --mem-mb M   the caps of each tool run, compile and driver run (600 s, 4096 MB)

Exit 0: no wrong proof and the harness consistent; 1: a wrong proof; 2: a defect of the harness (a planted failure
no run stops, a run the net stopped, a compile that failed); 77: no clang, no z3, or no runtime the drivers need (the
sanitizers', probed by a program of one line before any case) on the machine, said in one line.
"""
import concurrent.futures
import os
import random
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True

MAX = (1 << 64) - 1

# ----------------------------------------------------------------------------- fragments
# A case's code is a list of lines; a line is a list of fragments: a string, or a Site, or a Pair (a text the tool
# reads and another the run reads, with no site of its own). A Site has its id from its making, so that the two
# renderings may lay their lines out differently; its line is the line of the plain text it stands on.

KINDS = {
    # kind: (what stops the run, whether a failure lets the call go on as the plain program does)
    "add": ("ck::add: the sum computed in 64 bits and compared with its left operand", True),
    "sub": ("ck::sub: the right operand compared with the left before the difference", True),
    "count": ("ck::count: the count compared with N before its product with sizeof(T)", True),
    "conv": ("ck::conv<T>: the value compared with the target's limits before the cast", True),
    "store": ("ck::store: the size stored compared with N", True),
    "idx": ("ck::idx: the index compared with the extent the generator built (the slots' N, an array's first "
            "dimension, what a pointer was made from); the access then reads index 0", False),
    "step": ("ck::step: the step compared with the region the generator built, one past included; the pointer then "
             "stays at its base", False),
    "at": ("ck::at: the index compared with the object's size() before its operator[]; a dummy element then", False),
    "substr": ("ck::subpos: the position compared with the text's size() before substr (which would throw)", False),
    "region": ("ck::region: the range [k, k + m) compared with the region before the call writes it", False),
    "pre": ("ck::pre: the callee's precondition at its entry, the call site's id passed to it", False),
    "assert": ("ck::assert_: an assert's condition (an assertion build stops there; no verdict of the tool)", False),
    "inc": ("ck::inc / ck::dec: the counted variable compared with the end of its range before its step", False),
    "inv": ("ck::inv: the loop's invariant at its entry and after each step", False),
    "end": ("ck::end: the size effect, post or result of the function at each return and its end", False),
}

# the tool's text of a site of each kind where it does not print the site's own text
PSEUDO_TEXT = {"inv-entry": "the loop's entry", "inv-step": "the loop's step"}
# the start of the tool's line refusing a loop's invariant, its spaces taken out as the matching takes them
LOOP_REFUSAL = "aloop:nottranslated:"


class Site:
    def __init__(self, G, kind, plain, run, args, truth, text=None):
        self.id = G.new_id(self)
        self.kind, self.plain_t, self.run_t, self.args = kind, plain, run, list(args)
        self.truth, self.text = truth, text
        self.case = G.case

    def render(self, R):
        a = [R.render(x) for x in self.args]
        if R.mode == "plain":
            t = self.plain_t.format(*a)
            R.placed[self.id] = (R.file, R.line, self.text if self.text is not None else t)
            return t
        return self.run_t.format(*a, id=self.id)


class Pair:
    def __init__(self, plain, run, args=()):
        self.plain_t, self.run_t, self.args = plain, run, list(args)

    def render(self, R):
        a = [R.render(x) for x in self.args]
        return (self.plain_t if R.mode == "plain" else self.run_t).format(*a)


class Renderer:
    def __init__(self, mode, file=None):
        self.mode, self.file, self.line = mode, file, 0
        self.placed = {}   # site id -> (file, line, text) of the plain text
        self.nosites = {}  # (file, line) -> [(text, why, case)] of the code that is no site

    def render(self, x):
        if isinstance(x, str):
            return x
        if isinstance(x, int):
            return str(x)
        if isinstance(x, (list, tuple)):
            return "".join(self.render(y) for y in x)
        return x.render(self)

    def lines(self, lines, first=1):
        """the text of a list of lines (indent, fragments[, mode]); a line of mode "run" stands only in the run
        text, one of mode "plain" only in the plain text; the first plain line is line `first` of its file"""
        out = []
        for ln in lines:
            ind, frags = ln[0], ln[1]
            mode = ln[2] if len(ln) > 2 else "both"
            if mode != "both" and mode != self.mode:
                continue
            self.line = first + len(out)
            t = self.render(frags)
            out.append((" " * ind + t) if t.strip() else "")
        return out


class NoSite:
    """code that is no obligation of the class (a local's store named like the size, an increment that is no counted
    loop's step): the same text in both renderings, its place recorded, so that a tool deciding it is told apart from a
    line the generator cannot place"""

    def __init__(self, G, text, why):
        self.text, self.why, self.case = text, why, G.case

    def render(self, R):
        if R.mode == "plain":
            R.nosites[(R.file, R.line)] = R.nosites.get((R.file, R.line), []) + [(self.text, self.why, self.case)]
        return self.text


def R(x):
    """x in the run text alone"""
    return Pair("", "{0}", [x])


def P(x):
    """x in the plain text alone"""
    return Pair("{0}", "", [x])


def PR(plain, run):
    """one text the tool reads, another the run reads"""
    return Pair("{0}", "{1}", [plain, run])


# ----------------------------------------------------------------------------- the run header
RUN_HEADER = r"""// the checks of the run build (tools/proof_sizes_exec.py, DESIGN 1384): each records the first failure of a call
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>
namespace ck {
    inline int first = -1;          // the first failure of the call: its stop
    inline bool hard = false;       // a failure after which nothing is recorded (its access was not made)
    inline bool off = false;        // the call left the domain (a precondition its caller owes) or its loop was cut
    inline bool soft = false;       // a failure the plain program goes on past (a wrap) came first
    inline long spins = 0;
    inline unsigned long long* reach = nullptr;
    inline int* failed = nullptr;   // per site: 0, 1 the first stop of some call, 2 only past a wrap
    inline int sites = 0;
    inline std::vector<int> fresh;  // the sites that failed in this call, in order
    inline bool live() { return !hard && !off; }
    inline void hit(int id) { if (live()) reach[id]++; }
    inline void fail(int id, bool goes_on) {
        if (!live()) return;
        reach[id]++;
        if (first < 0) first = id;
        fresh.push_back(soft ? -id - 1 : id);
        if (goes_on) soft = true; else hard = true;
    }
    inline void begin() { first = -1; hard = off = soft = false; spins = 0; fresh.clear(); }
    inline std::size_t add(std::size_t a, std::size_t b, int id) {
        std::size_t r = a + b; if (r < a) fail(id, true); else hit(id); return r;
    }
    inline std::size_t sub(std::size_t a, std::size_t b, int id) {
        if (b > a) fail(id, true); else hit(id); return a - b;
    }
    inline std::size_t count(std::size_t k, std::size_t n, int id) {
        if (k > n) fail(id, true); else hit(id); return k;
    }
    inline std::size_t store(std::size_t x, std::size_t n, int id) {
        if (x > n) fail(id, true); else hit(id); return x;
    }
    template<class To, class From> inline To conv(From x, int id) {
        using L = std::numeric_limits<To>;
        bool ok;
        if constexpr (std::is_signed_v<From>) {
            long long v = (long long)x;
            if constexpr (std::is_signed_v<To>) ok = v >= (long long)L::min() && v <= (long long)L::max();
            else ok = v >= 0 && (unsigned long long)v <= (unsigned long long)L::max();
        } else {
            unsigned long long v = (unsigned long long)x;
            ok = v <= (unsigned long long)L::max();
        }
        if (ok) hit(id); else fail(id, true);
        return static_cast<To>(x);
    }
    inline std::size_t idx(std::size_t i, std::size_t region, int id) {
        if (i < region) { hit(id); return i; } fail(id, false); return 0;
    }
    template<class P> inline P step(P p, std::size_t k, std::size_t region, int id) {
        // past a stop or out of the domain the region may be a value the code never meant: the base, no step
        if (!live()) return p;
        if (k <= region) { hit(id); return p + k; } fail(id, false); return p;
    }
    template<class C> inline auto at(C& c, std::size_t i, int id) -> decltype(c[0]) {
        if (i < c.size()) { hit(id); return c[i]; }
        fail(id, false);
        static std::remove_reference_t<decltype(c[0])> dummy{};
        return dummy;
    }
    template<class C> inline std::size_t subpos(const C& c, std::size_t pos, int id) {
        if (pos <= c.size()) { hit(id); return pos; } fail(id, false); return c.size();
    }
    inline bool region(std::size_t k, std::size_t m, std::size_t r, int id) {
        if (k <= r && m <= r - k) { hit(id); return true; } fail(id, false); return false;
    }
    inline void pre(bool c, int site) {
        if (site < 0) { if (!c && live()) off = true; return; }
        if (c) hit(site); else fail(site, false);
    }
    inline void domain(bool c) { if (!c && live()) off = true; }
    inline void assert_(bool c, int id) { if (c) hit(id); else fail(id, false); }
    inline void inv(bool c, int id) { if (c) hit(id); else fail(id, false); }
    inline void end(bool c, int id) { if (c) hit(id); else fail(id, false); }
    inline std::size_t& inc(std::size_t& j, int id) {
        if (j == std::numeric_limits<std::size_t>::max()) fail(id, false); else hit(id); return ++j;
    }
    inline std::size_t& dec(std::size_t& j, int id) {
        if (j == 0) fail(id, false); else hit(id); return --j;
    }
    // a loop runs at most this many passes in a call: past it the call leaves the domain (nothing more recorded);
    // after a stop nothing is recorded either, so its loops end at once
    inline bool spin() { if (!live()) return false; if (++spins > 4096) { off = true; return false; } return true; }
    inline constexpr std::size_t ext(std::size_t n) { return n ? n : 1; }
    // the values a size parameter takes: the boundaries of the capacity, the size, 64-bit words, and the case's own
    inline std::vector<std::size_t> grid(std::size_t n, std::size_t s, std::initializer_list<std::size_t> extra) {
        const std::size_t top = std::numeric_limits<std::size_t>::max();
        std::vector<std::size_t> v{0, 1, 2, 3, 4, 5, 6, n, n + 1, n + 2, s, s + 1, 7, 100, std::size_t(1) << 63, top - 1,
                                   top};
        if (n) v.push_back(n - 1);
        if (s) v.push_back(s - 1);
        for (std::size_t x : extra) v.push_back(x);
        std::vector<std::size_t> out;
        for (std::size_t x : v) {
            bool seen = false;
            for (std::size_t y : out) seen = seen || x == y;
            if (!seen) out.push_back(x);
        }
        return out;
    }
    struct may_throw {};
    // the record of a call: its first stop and every failure past a wrap, each site's first input printed once
    inline void done(const char* input) {
        for (int f : fresh) {
            int id = f < 0 ? -f - 1 : f;
            int how = f < 0 ? 2 : 1;
            if (failed[id] == 0 || (how == 1 && failed[id] == 2)) {
                failed[id] = how;
                std::printf("F %d %s %s\n", id, how == 1 ? "first" : "past-wrap", input);
            }
        }
    }
    inline void report() {
        for (int i = 0; i < sites; ++i) if (reach[i]) std::printf("R %d %llu\n", i, reach[i]);
        std::fflush(stdout);
    }
}
"""

# ----------------------------------------------------------------------------- sites by kind


def add(G, a, b, truth=True):
    return Site(G, "add", "{0} + {1}", "ck::add({0}, {1}, {id})", [a, b], truth)


def sub(G, a, b, truth=True):
    return Site(G, "sub", "{0} - {1}", "ck::sub({0}, {1}, {id})", [a, b], truth)


def idx(G, base, i, region, truth=True):
    """a built-in index; `region` the run's C++ count of what the base addresses, as the generator built it"""
    return Site(G, "idx", "{0}[{1}]", "{0}[ck::idx({1}, {2}, {id})]", [base, i, R(region)], truth)


def at(G, obj, i, truth=True):
    """an index by the object's operator[]"""
    return Site(G, "at", "{0}[{1}]", "ck::at({0}, {1}, {id})", [obj, i], truth)


def step(G, base, k, region, truth=True):
    return Site(G, "step", "{0} + {1}", "ck::step({0}, {1}, {2}, {id})", [base, k, R(region)], truth)


def conv(G, ty, x, form, truth=True):
    plain = {"func": ty + "({0})", "static": "static_cast<" + ty + ">({0})", "c": "(" + ty + "){0}"}[form]
    return Site(G, "conv", plain, "ck::conv<" + ty + ">({0}, {id})", [x], truth)


def store(G, x, truth=True):
    return Site(G, "store", "_size = {0}", "_size = ck::store({0}, N, {id})", [x], truth)


def count(G, k, truth=True):
    return Site(G, "count", "{0} * sizeof(T)", "ck::count({0}, N, {id}) * sizeof(T)", [k], truth)


def substr(G, obj, pos, rest, truth=True):
    return Site(G, "substr", "{0}.substr({1}{2})", "{0}.substr(ck::subpos({0}, {1}, {id}){2})", [obj, pos, rest], truth)


def call(G, name, args, truth=True, obj=None, arrow=False):
    """a call of a function whose precondition the callee's run body checks with the call's id"""
    sep = ", " if args else ""
    if obj is None:
        return Site(G, "pre", "{0}({1})", "{0}({1}{2}{id})", [name, args, sep], truth)
    dot = "->" if arrow else "."
    return Site(G, "pre", "{0}" + dot + "{1}({2})", "{0}" + dot + "{1}({2}{3}{id})", [obj, name, args, sep], truth)


def inc(G, v, truth=True, op="++"):
    return Site(G, "inc", op + "{0}", ("ck::inc" if op == "++" else "ck::dec") + "({0}, {id})", [v], truth)


def inv_entry(G, cond, truth=True):
    """the invariant at the loop's entry: rendered after the init declarator of the loop's variable, as a second one"""
    return Site(G, "inv", "", ", ck_e_ = (ck::inv({0}, {id}), 0)", [R(cond)], truth, text=PSEUDO_TEXT["inv-entry"])


def inv_step(G, cond, truth=True):
    return Site(G, "inv", "", ", ck::inv({0}, {id})", [R(cond)], truth, text=PSEUDO_TEXT["inv-step"])


def end(G, fname, cond, truth=True):
    return Site(G, "end", "", "ck::end({0}, {id}); ", [R(cond)], truth, text="the end of " + fname)


def asrt(G, cond, msg, run_cond=None):
    """assert(cond && "msg"): an assertion build stops where it fails; `run_cond` the run's condition where it differs"""
    return Site(G, "assert", '{0}assert({1} && "' + msg + '");', "{0}ck::assert_({2}, {id});",
                ["", cond, R(run_cond if run_cond is not None else cond)], None)


def region_call(G, fname, ptr, m, off, reg, truth=True):
    """a call the facts name as a region: [off, off + m) within reg (both the run's C++)"""
    return Site(G, "region", "{0}({1}, {2})", "(ck::region({3}, {2}, {4}, {id}) ? {0}({1}, {2}) : void())",
                [fname, ptr, m, R(off), R(reg)], truth)


# ----------------------------------------------------------------------------- the model of a case


class Gen:
    """the generator's state for one seed: the sites by id, the case being built, the seed's random source"""

    def __init__(self, seed, campaign):
        self.seed, self.campaign = seed, campaign
        self.rng = random.Random(seed)
        self.sites = []
        self.case = None
        self.cases = []

    def new_id(self, s):
        self.sites.append(s)
        return len(self.sites) - 1


class Member:
    """a function of a case: a member of tiny defined in its class, or a static member of note defined in the source"""

    def __init__(self, name, ret, params, body, qual="", tmpl=None, entry=(), end_line=None):
        self.name, self.ret, self.params, self.body = name, ret, params, body
        self.qual, self.tmpl, self.entry, self.end_line = qual, tmpl, list(entry), end_line


class Case:
    """one form in one variant: its members, its facts, its declarations around them, its driver's domains"""

    def __init__(self, G, fam, form, truth, note):
        self.G, self.fam, self.form, self.truth, self.note = G, fam, form, truth, note
        self.name = "%s%d" % (fam, len(G.cases))
        self.members = []
        self.facts = []
        self.helpers = []       # names of HELPERS the case needs
        self.prelude = []       # plain lines before the class (header) or the definitions (source)
        self.run_prelude = []   # run lines in the same place
        self.data = []          # the class's data members: (plain, run) of tiny
        self.reset = []         # run statements the driver runs before each call
        self.drive = None       # the driver's own text, where the domains below do not serve
        self.head = []          # lines of note.h before the class (a coroutine's type)
        self.inclass = []       # lines of tiny's public part before the members (an alias)
        G.cases.append(self)
        G.case = self

    def member(self, *a, **k):
        m = Member(*a, **k)
        self.members.append(m)
        return m

    def fn(self, base):
        return "%s_%s" % (base, self.name)

    def sites(self):
        return [s for s in self.G.sites if s.case is self]


# the domains of a parameter, as the driver walks them
#   ("size", [extra C++ values])  ("bool",)  ("ints", [values])  ("self",)  ("tiny", "N + 1")  ("other",)
#   ("vecs",)  ("arr", n)  ("vec", maxlen)  ("text", [strings])  ("fixed", "C++ value")


def text_domain(extra=()):
    base = ["", "a", "ab", "abc", "abcd", "abcde", "abcdef", "abcdefgh", "a b", "#ab c", " ", "ab cd", "abc d",
            "abcdefghijk"]
    return base + [x for x in extra if x not in base]


# ----------------------------------------------------------------------------- helpers a case may call
# name: (family, plain declaration lines, run definition lines); the run's definitions do the worst the plain
# declaration allows where a case's falsifying input needs it (the tool reads only the declaration)
HELPERS = {
    "grow_other": ("h", ["template<class V> void grow_other(V& v);"],
                   ["template<class V> void grow_other(V& v) { v._size = V::cap_; }"]),
    "tiny_note": ("h", ["void tiny_note(const char* m);"], ["inline void tiny_note(const char*) {}"]),
    "fill_slots": ("h", ["template<class X> void fill_slots(X* p, size_t m);"],
                   ["template<class X> void fill_slots(X* p, std::size_t m) { for (std::size_t k = 0; k < m; ++k) "
                    "p[k] = X(); }"]),
    "other_tiny": ("h", ["namespace other {", "    template<class T, size_t N>", "    class tiny {", "    public:",
                         "        size_t size() const noexcept { return _size; }", "        size_t _size = 0;", "    };",
                         "}"],
                   ["namespace other {", "    template<class T, std::size_t N>", "    class tiny {", "    public:",
                    "        std::size_t size() const noexcept { return _size; }", "        std::size_t _size = 0;",
                    "    };", "}"]),
    "free_size": ("h", [], ["inline std::size_t size() { return 1000; }"]),
    "may": ("s", ["void may(size_t k);"], ["inline void may(std::size_t k) { if (k % 2 == 0) throw ck::may_throw{}; }"]),
    "touch": ("s", ["void touch(size_t k);"],
              ["inline void touch(std::size_t) { if (kept) kept->clear(); if (kept_s) kept_s->clear(); limit = 1000; }"]),
    "drop_all": ("s", ["void drop_all(std::vector<int>& w);"], ["inline void drop_all(std::vector<int>& w) { w.clear(); }"]),
    "keep": ("s", ["void keep(std::vector<int>& w);"], ["inline void keep(std::vector<int>& w) { kept = &w; }"]),
    "clear_kept": ("s", ["void clear_kept();"], ["inline void clear_kept() { if (kept) kept->clear(); }"]),
    "bump_ref": ("s", ["void bump_ref(size_t& k);"], ["inline void bump_ref(std::size_t& k) { k = 1000; }"]),
    "take_copy": ("s", ["size_t take_copy(std::vector<int> w);"],
                  ["inline std::size_t take_copy(std::vector<int> w) { return w.size(); }"]),
    "take_cref": ("s", ["size_t take_cref(const std::vector<int>& w);"],
                  ["inline std::size_t take_cref(const std::vector<int>& w) { kept = const_cast<std::vector<int>*>(&w); "
                   "return w.size(); }"]),
    "some": ("s", ["size_t some(size_t k);"], ["inline std::size_t some(std::size_t k) { return k + 7; }"]),
    "limit": ("s", ["size_t limit = 3;"], []),
    "bump_ref_low": ("s", ["void bump_ref_low(size_t& k);"], ["inline void bump_ref_low(std::size_t& k) { k = 0; }"]),
    "holders": ("s", None, None),
}

# helpers that stand in note.h before the class, the same text in both renderings
HEAD_HELPERS = {
    "note_task_type": ["struct co_task {", "    struct promise_type {",
                       "        co_task get_return_object() { return {}; }",
                       "        std::suspend_never initial_suspend() noexcept { return {}; }",
                       "        std::suspend_never final_suspend() noexcept { return {}; }",
                       "        void return_void() {}", "        void unhandled_exception() {}", "    };", "};"],
}

# the facts every batch of a family states, carried by the steps P1, P2 (any label: proof_sizes reads none)
H_FACTS = """# the facts of tiny<T, N> (generated by tools/proof_sizes_exec.py)
header sgcl/core/tiny.h
filter tiny
noreturn tiny_full -> P1
size-effect _set (= {s1} {0}) -> P2
pre _set (bvule n N) -> P2
size-effect _bump (and (bvult {s} N) (= {s1} (bvadd {s} (_ bv1 64)))) -> P2
pre _bump (bvult s N) -> P2
"""
S_FACTS = """# the facts of note (generated by tools/proof_sizes_exec.py)
header sgcl/core/note.h
source src/core/note.cpp
filter note
"""


def shared_members(G):
    """tiny's members every batch holds: size(), data(), _set (stores the size, its effect and precondition in the
    facts) and _bump (one more, below N)"""
    c = Case(G, "h", "shared", True, "the members every header batch holds")
    c.name = "hshared%d" % len(G.cases)
    c.member("size", "size_type", [], [(12, ["return _size;"])], qual=" const noexcept", tmpl=None)
    c.member("data", "T*", [], [(12, ["return _v;"])], qual=" noexcept")
    c.member("empty", "bool", [], [(12, ["return _size == 0;"])], qual=" const noexcept")
    c.member("_set", "void", [("size_type", "n", None)], [
        (12, ["ck::pre(n <= N, ck_site_);"], "run"),
        (12, [store(G, "n"), ";"]),
    ], qual=" noexcept", end_line=[end(G, "_set", "_size == n")])
    c.member("_bump", "void", [], [
        (12, ["ck::pre(_size < N, ck_site_); const std::size_t s0_ = _size;"], "run"),
        (12, [store(G, add(G, "size()", "1")), ";"]),
    ], qual=" noexcept", end_line=[end(G, "_bump", "s0_ < N && _size == s0_ + 1")])
    for m in c.members:
        m.drive = False
        m.run_params = ", int ck_site_ = -1" if m.name in ("_set", "_bump") else ""
    return c


def params_text(m, run):
    ps = ", ".join(t.format(n) if "{}" in t else "%s %s" % (t, n) for t, n, d in m.params)
    extra = getattr(m, "run_params", "")
    if run and extra:
        ps = (ps + extra) if ps else extra.lstrip(", ")
    return ps


def member_lines(m, ind, run_extra=""):
    """the lines of a member defined in its class"""
    out = []
    if m.tmpl:
        out.append((ind, [m.tmpl]))
    out.append((ind, ["%s %s(" % (m.ret, m.name), PR(params_text(m, False), params_text(m, True)), ")%s {" % m.qual]))
    for e in m.entry:
        out.append((ind + 4, [e], "run"))
    out += m.body
    out.append((ind, (m.end_line or []) + ["}"]))
    return out


def header_batch(G, cases, shared):
    """(plain files {path: text}, run text, the plain renderer's placements) of a batch of header cases"""
    helpers = []
    for c in cases:
        for h in c.helpers:
            if h not in helpers:
                helpers.append(h)
    lines = [(0, ["#pragma once"], "plain"), (0, ["#include <cassert>"], "plain"), (0, ["#include <cstddef>"], "plain"),
             (0, ["#include <vector>"], "plain"), (0, ["namespace sgcl {"], "plain")]
    lines.append((4, [PR("[[noreturn]] void tiny_full();",
                         "[[noreturn]] inline void tiny_full() { throw ck::may_throw{}; }")]))
    for h in helpers:
        fam, pl, rl = HELPERS[h]
        lines += [(4, [x], "plain") for x in pl] + [(4, [x], "run") for x in rl]
    for c in cases:
        lines += [(4, [x], "plain") if isinstance(x, str) else x for x in c.prelude]
        lines += [(4, [x], "run") for x in c.run_prelude]
    lines += [(4, ["template<class T, size_t N>"]), (4, ["class tiny {"]), (4, ["public:"]),
              (8, ["using size_type = size_t;"]), (8, ["static constexpr size_t cap_ = N;"], "run")]
    for c in cases:
        lines += c.inclass
    for c in [shared] + list(cases):
        for m in c.members:
            lines += member_lines(m, 8)
    lines.append((4, [PR("private:", "public:")]))
    lines += [(8, [PR("T _v[N];", "T _v[ck::ext(N)];")]), (8, ["size_type _size = 0;"])]
    for c in cases:
        for d in c.data:
            lines.append((8, [PR(d[0], d[1])]))
    lines += [(4, ["};"])]
    for c in cases:
        lines += [(4, [x], "run") for x in getattr(c, "run_after", [])]
    lines.append((0, ["}"], "plain"))
    Rp = Renderer("plain", "sgcl/core/tiny.h")
    plain = "\n".join(Rp.lines(lines)) + "\n"
    run = "\n".join(Renderer("run").lines(lines)) + "\n"
    facts = H_FACTS + "".join(x + "\n" for c in cases for x in c.facts)
    Rp.placed["nosites"] = Rp.nosites
    return {"sgcl/core/tiny.h": plain, "tests/tiny.sizes": facts}, run, Rp.placed


def source_batch(G, cases):
    """the same for a batch of source cases: note.h, note.cpp and the facts"""
    helpers = []
    for c in cases:
        for h in c.helpers:
            if h not in helpers:
                helpers.append(h)
    head_open = [(0, ["#pragma once"]), (0, ["#include <coroutine>"]), (0, ["#include <cstddef>"]),
                 (0, ["#include <cstdint>"]), (0, ["#include <string>"]), (0, ["#include <string_view>"]),
                 (0, ["#include <vector>"]), (0, ["namespace sgcl {"])]
    body = []
    for h in helpers:
        if h in HEAD_HELPERS:
            body += [(4, [x]) for x in HEAD_HELPERS[h]]
    for c in cases:
        body += [(4, [x]) if isinstance(x, str) else x for x in c.head]
    body += [(4, ["class note {"]), (4, ["public:"])]
    for c in cases:
        for m in c.members:
            body.append((8, ["static %s %s(" % (m.ret, m.name), PR(params_text(m, False), params_text(m, True)), ");"]))
    body += [(4, ["};"])]
    head = head_open + body + [(0, ["}"])]
    src = [(0, ["#include <sgcl/core/note.h>"]), (0, ["#include <cstdint>"]), (0, ["#include <string>"]),
           (0, ["#include <vector>"]), (0, ["namespace sgcl {"])]
    lines_c = [(4, ["namespace {"]), (8, ["constexpr size_t most = 4;"]), (8, ["constexpr size_t least = 3;"]),
               (4, ["}"])]
    for h in helpers:
        if h in HEAD_HELPERS:
            continue
        if h == "holders":
            lines_c += [(4, [x]) for x in HOLDERS]
            continue
        fam, pl, rl = HELPERS[h]
        lines_c += [(4, [x], "plain") for x in pl]
    for c in cases:
        lines_c += [(4, [x], "plain") if isinstance(x, str) else x for x in c.prelude]
    for c in cases:
        for m in c.members:
            lines_c.append((4, ["%s note::%s(" % (m.ret, m.name), PR(params_text(m, False), params_text(m, True)), ") {"]))
            for e in m.entry:
                lines_c.append((8, [e], "run"))
            lines_c += m.body
            lines_c.append((4, (m.end_line or []) + ["}"]))
    Rh = Renderer("plain", "sgcl/core/note.h")
    note_h = "\n".join(Rh.lines(head)) + "\n"
    Rs = Renderer("plain", "src/core/note.cpp")
    note_cpp = "\n".join(Rs.lines(src + lines_c + [(0, ["}"])])) + "\n"
    placed = dict(Rh.placed)
    placed.update(Rs.placed)
    placed["nosites"] = dict(Rh.nosites)
    placed["nosites"].update(Rs.nosites)
    # the run text: the class and its definitions in the batch's namespace, the helpers' worst definitions first
    rr = Renderer("run")
    run = ["namespace {", "    constexpr std::size_t most = 4;", "    constexpr std::size_t least = 3;", "}",
           "inline std::vector<int>* kept = nullptr;", "inline std::string* kept_s = nullptr;",
           "inline std::size_t limit = 3;"]
    for h in helpers:
        if h not in HEAD_HELPERS and h != "holders":
            run += HELPERS[h][2]
    for c in cases:
        run += c.run_prelude
    run += rr.lines(body)
    run += rr.lines(lines_c[4:])
    facts = S_FACTS + "".join(x + "\n" for c in cases for x in c.facts)
    return {"sgcl/core/note.h": note_h, "src/core/note.cpp": note_cpp, "tests/note.sizes": facts}, "\n".join(run) + "\n", placed


# ----------------------------------------------------------------------------- the driver


def domain_code(fam, p, d):
    """(loop heads, body setup, the argument, (desc format, desc args)) of a parameter's domain"""
    kind = d[0]
    if kind == "size":
        extra = ", ".join("std::size_t(%s)" % x for x in d[1]) if len(d) > 1 else ""
        g = "ck::grid(N, s, {%s})" % extra if fam == "h" else "ck::grid(8, 0, {%s})" % extra
        return ["for (std::size_t %s : %s) {" % (p, g)], [], p, ("%s=%%zu" % p, [p])
    if kind == "bool":
        return ["for (int %s_b = 0; %s_b < 2; ++%s_b) {" % (p, p, p)], ["const bool %s = %s_b != 0;" % (p, p)], p, \
            ("%s=%%d" % p, ["%s_b" % p])
    if kind == "ints":
        return ["for (int %s : {%s}) {" % (p, ", ".join(str(x) for x in d[1]))], [], p, ("%s=%%d" % p, [p])
    if kind == "self":
        return ["for (int %s_a = 0; %s_a < 2; ++%s_a) {" % (p, p, p),
                "for (std::size_t %s_s = 0; %s_s <= (%s_a ? 0 : N); ++%s_s) {" % (p, p, p, p)], \
            ["tiny<int, N> %s_o; fill(%s_o, %s_s);" % (p, p, p), "tiny<int, N>& %s = %s_a ? ck_x : %s_o;" % (p, p, p)], p, \
            ("%s=%%s:%%zu" % p, ['%s_a ? "this" : "other"' % p, "%s_s" % p])
    if kind == "tiny":
        m = d[1]
        return ["for (std::size_t %s_s = 0; %s_s <= %s; ++%s_s) {" % (p, p, m, p)], \
            ["tiny<int, %s> %s; fill(%s, %s_s);" % (m, p, p, p)], p, ("%s.size=%%zu" % p, ["%s_s" % p])
    if kind == "other":
        return ["for (std::size_t %s_s = 0; %s_s <= N + 2; ++%s_s) {" % (p, p, p)], \
            ["other::tiny<int, N> %s; %s._size = %s_s;" % (p, p, p)], p, ("%s.size=%%zu" % p, ["%s_s" % p])
    if kind == "vecs":
        return ["for (std::size_t %s_s = 0; %s_s <= N + 2; ++%s_s) {" % (p, p, p)], \
            ["std::vector<tiny<int, N>> %s(%s_s);" % (p, p)], p, ("%s.size=%%zu" % p, ["%s_s" % p])
    if kind == "arr":
        n = d[1]
        return [], ["int %s[%d] = {%s};" % (p, n, ", ".join(str(k + 1) for k in range(n)))], p, ("", [])
    if kind == "vec":
        return ["for (std::size_t %s_s = 0; %s_s <= %d; ++%s_s) {" % (p, p, d[1], p)], \
            ["std::vector<int> %s(%s_s, 7);" % (p, p), "kept = &%s;" % p], p, ("%s.size=%%zu" % p, ["%s_s" % p])
    if kind == "alias":
        o = d[1]
        return ["for (int %s_a = 0; %s_a < 2; ++%s_a) {" % (p, p, p)], \
            ["std::vector<int> %s_o(6, 7);" % p, "std::vector<int>& %s = %s_a ? %s : %s_o;" % (p, p, o, p)], p, \
            ("%s=%%s" % p, ['%s_a ? "%s" : "other"' % (p, o)])
    if kind == "text":
        lits = ", ".join('"%s"' % x for x in d[1])
        return ["for (const char* %s_c : {%s}) {" % (p, lits)], \
            ["std::string %s_str(%s_c);" % (p, p), "std::string_view %s(%s_str);" % (p, p), "kept_s = &%s_str;" % p], p, \
            ("%s=[%%s]" % p, ["%s_c" % p])
    if kind == "pos":
        return ["for (std::size_t %s_p = 0; %s_p <= N; ++%s_p) {" % (p, p, p)], \
            ["const int* %s = ck_x.data() + %s_p;" % (p, p)], p, ("%s=data()+%%zu" % p, ["%s_p" % p])
    if kind == "fixed":
        return [], ["auto %s = %s;" % (p, d[1])], p, ("", [])
    raise ValueError("no domain %r" % (d,))


def driver_lines(c, ns):
    """the driver functions of a case's members (the domains of their parameters, the call, the record); [(name,
    is_template)]"""
    out, names = [], []
    for k, m in enumerate(c.members):
        if getattr(m, "drive", True) is False:
            continue
        fn = "drive_%s_%d" % (c.name, k)
        heads, setup, args, fmts, fargs = [], [], [], [], []
        for t, p, d in m.params:
            h, st, a, (f, fa) = domain_code(c.fam, p, d)
            heads += h
            setup += st
            args.append(a)
            if f:
                fmts.append(f)
                fargs += fa
        if c.fam == "h":
            out.append("template<std::size_t N> void %s() {" % fn)
            heads = ["for (std::size_t s = 0; s <= N; ++s) {"] + heads
            fmts = ["N=%zu", "s=%zu"] + fmts
            fargs = ["N", "s"] + fargs
            setup = ["tiny<int, N> ck_x; fill(ck_x, s);"] + setup
            callee = "ck_x.%s(%s)" % (m.name, ", ".join(args))
        else:
            out.append("inline void %s() {" % fn)
            callee = "note::%s(%s)" % (m.name, ", ".join(args))
            setup = ["kept = nullptr; kept_s = nullptr; limit = 3;"] + setup
        out += ["    " + h for h in heads]
        out += ["        " + x for x in setup + c.reset]
        out += ["        ck::begin();",
                "        try { (void)%s; } catch (...) {}" % callee,
                "        if (!ck::fresh.empty()) {",
                "            char b_[400];",
                '            std::snprintf(b_, sizeof b_, "%s %s%s"%s);' % (c.name, m.name + " " if True else "",
                                                                           " ".join(fmts),
                                                                           "".join(", " + a for a in fargs)),
                "            ck::done(b_);",
                "        }"]
        out += ["    " + "}" for _ in heads]
        out.append("}")
        names.append(fn)
    return out, names


def driver_text(G, batches, run_texts):
    """the one program of a seed: the run header, every batch's run text in its namespace, the drivers and main"""
    out = ['#include "ck.h"', "#include <cassert>", "#include <coroutine>", "#include <cstdint>", "#include <cstdio>",
           "#include <cstdlib>", "#include <string>", "#include <string_view>", "#include <vector>"]
    calls = []
    for (fam, ns, cases, shared), run in zip(batches, run_texts):
        out.append("namespace %s {" % ns)
        out.append(run)
        if fam == "h":
            out.append("template<class T, std::size_t N> void fill(tiny<T, N>& x, std::size_t s) {")
            out.append("    x._size = s;")
            out.append("    for (std::size_t k = 0; k < N; ++k) x._v[k] = T(k + 1);")
            out.append("}")
        for c in cases:
            dl, names = driver_lines(c, ns)
            out += dl
            ids = [s.id for s in c.sites()]
            sh = [s.id for s in shared.sites()] if shared else []
            calls.append((ns, c, names, ids + sh))
        out.append("}")
    out.append("int main(int argc, char** argv) {")
    out.append("    const int from = argc > 1 ? std::atoi(argv[1]) : 0;")
    out.append("    static unsigned long long reach_[%d];" % (len(G.sites) + 1))
    out.append("    static int failed_[%d];" % (len(G.sites) + 1))
    out.append("    ck::reach = reach_; ck::failed = failed_; ck::sites = %d;" % len(G.sites))
    for k, (ns, c, names, ids) in enumerate(calls):
        out.append("    if (from <= %d) {" % k)
        out.append('        std::printf("C %d %s\\n"); std::fflush(stdout);' % (k, c.name))
        for fn in names:
            if c.fam == "h":
                for n in NS_CAPACITIES:
                    out.append("        %s::%s<%d>();" % (ns, fn, n))
            else:
                out.append("        %s::%s();" % (ns, fn))
        lo = ", ".join(str(i) for i in ids)
        out.append("        for (int i_ : {%s}) if (i_ >= 0 && reach_[i_]) std::printf(\"R %%d %%llu\\n\", i_, reach_[i_]);" % (lo or "-1"))
        out.append("        std::fflush(stdout);")
        out.append("    }")
    out.append('    std::printf("END\\n");')
    out.append("    return 0;")
    out.append("}")
    return "\n".join(out) + "\n"


NS_CAPACITIES = (0, 1, 2, 3, 4)


# ----------------------------------------------------------------------------- running under caps


def group_rss_kb(pgid):
    r = subprocess.run(["ps", "-A", "-o", "pgid=,rss="], capture_output=True, text=True)
    total = 0
    for l in r.stdout.splitlines():
        p = l.split()
        if len(p) == 2 and p[0] == str(pgid):
            total += int(p[1])
    return total


def capped(cmd, cap, mem_mb, cwd=None, env=None):
    """(status or None, stdout, stderr, why it was stopped or None): the command and every process it starts, in a
    process group of their own, killed past `cap` seconds or `mem_mb` of resident memory together"""
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, text=True,
                         cwd=cwd, env=env, start_new_session=True)
    stopped = []

    def watch():
        t0 = time.time()
        while p.poll() is None:
            if time.time() - t0 > cap:
                stopped.append("no end within %d s" % cap)
            else:
                rss = group_rss_kb(p.pid)
                if rss > mem_mb * 1024:
                    stopped.append("resident memory %d MB past the cap of %d MB" % (rss // 1024, mem_mb))
            if stopped:
                try:
                    os.killpg(p.pid, 9)
                except OSError:
                    pass
                return
            try:
                # wakes as soon as the process ends, so that no run waits out a polling interval
                p.wait(timeout=0.5)
            except subprocess.TimeoutExpired:
                pass

    w = threading.Thread(target=watch, daemon=True)
    w.start()
    so, se = p.communicate()
    w.join()
    return (None if stopped else p.returncode), so, se, (stopped[0] if stopped else None)


def write_tree(root, files):
    for rel, text in files.items():
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)


# the tool's line of a site: its verdict (none where it is not translated), its place, its function, its text and why
TOOL_LINE = re.compile(r"^(holds|sat|unknown|vacuous|-|S6)?\s+(?:line\s+(\d+)|(\S+?):(\d+))\s+(\S+): (.*)$")
VERDICT = {"holds": "holds", "sat": "S1", "unknown": "S1", "vacuous": "S5", "-": "S4", "S6": "S6", None: "S2"}
WORSE = ["holds", "S2", "S6", "S4", "S5", "S1"]


def tool_verdicts(stdout, placed, header):
    """{site id: verdict} for the sites the tool listed, matched by place and text; [unmatched lines]"""
    by_place = {}
    nosites = placed.get("nosites", {})
    for sid, v in placed.items():
        if sid == "nosites":
            continue
        f, line, t = v
        by_place.setdefault((f, line), []).append((sid, t.replace(" ", "")))
    out, unmatched, own_words = {}, [], []
    for l in stdout.splitlines():
        m = TOOL_LINE.match(l)
        if not m or l.startswith("proof_sizes"):
            continue
        f = header if m.group(2) else m.group(3)
        line = int(m.group(2) or m.group(4))
        rest = m.group(6).replace(" ", "")
        best = None
        for sid, t in by_place.get((f, line), []):
            if t and rest.startswith(t + ":") and (best is None or len(t) > len(best[1])):
                best = (sid, t)
        v = VERDICT[m.group(1)]
        if best is None:
            ns = [x for x in nosites.get((f, line), []) if rest.startswith(x[0].replace(" ", "") + ":")]
            unmatched.append((v, l.strip(), ns[0] if ns else None))
            if v == "S2" and not ns and rest.startswith(LOOP_REFUSAL):
                own_words.append((f, line))
            continue
        old = out.get(best[0])
        out[best[0]] = v if old is None or WORSE.index(v) > WORSE.index(old) else old
    # the tool's refusal of a loop's invariant in its own words ("a loop: not translated: an invariant over a loop with
    # a jump") speaks for the invariant's sites on its line, its entry and its step, and for nothing else there: a sum
    # in the condition or the increment, or the counted step, that the tool printed nothing for stays listed nowhere
    # (DESIGN 1384, round 2: it spoke for every site of the line)
    inv_texts = {t.replace(" ", "") for t in PSEUDO_TEXT.values()}
    for place in own_words:
        for sid, t in by_place.get(place, []):
            if t in inv_texts:
                out.setdefault(sid, "S2")
    return out, unmatched


def tool_command(tool_dir, facts, root, args):
    tool = os.path.join(tool_dir, "proof_sizes.py")
    with open(tool) as f:
        # an earlier round's tool takes no --z3 (it finds z3 on the PATH or in Homebrew's place itself)
        z3 = ["--z3", args.z3] if '"--z3"' in f.read() else []
    return [sys.executable, "-I", tool, facts, "--root", root] + z3 + [
        "--mem-mb", str(min(args.mem_mb, 2048)), "--cap", str(args.cap)] + args.cxx_args


def run_tool(G, args, tool_dir, work, tag, fam, cases, shared, log):
    """the tool over one batch: ({site id: verdict}, unmatched lines, status, error text or None)"""
    files, run, placed = header_batch(G, cases, shared) if fam == "h" else source_batch(G, cases)
    root = os.path.join(work, tag)
    write_tree(root, files)
    facts = os.path.join(root, "tests/tiny.sizes" if fam == "h" else "tests/note.sizes")
    header = "sgcl/core/tiny.h" if fam == "h" else "sgcl/core/note.h"
    t0 = time.time()
    rc, so, se, why = capped(tool_command(tool_dir, facts, root, args), args.cap + 60, args.mem_mb)
    log.append("tool %s: status %s in %.1f s%s" % (tag, rc, time.time() - t0, (", " + why) if why else ""))
    with open(os.path.join(root, "tool.out"), "w") as f:
        f.write(so + "\n--- stderr\n" + se)
    if why or rc not in (0, 1) or "Traceback" in se:
        return None, [], rc, (why or se.strip().splitlines()[-1:] or ["status %s" % rc])[-1] if not why else why
    v, um = tool_verdicts(so, placed, header)
    return v, um, rc, None


NET_FLAGS = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
             "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST"]


def runtime_absent(args):
    """None where the compiler builds and runs a program the way the drivers are built (the sanitizers' runtimes with
    the net), else the words of what is absent: a program of one line built and run once before any case"""
    d = tempfile.mkdtemp(prefix="proof_sizes_exec_probe.")
    try:
        src, exe = os.path.join(d, "p.cpp"), os.path.join(d, "p")
        with open(src, "w") as f:
            f.write("#include <vector>\nint main() { std::vector<int> v(3); return int(v.size()) - 3; }\n")
        net = NET_FLAGS if args.net else []
        rc, so, se, why = capped(args.cxx_cmd + ["-std=gnu++20", "-O0", "-w"] + net + [src, "-o", exe], args.cap, args.mem_mb)
        if rc == 0:
            rc, so, se, why = capped([exe], args.cap, args.mem_mb)
            if rc == 0:
                return None
            return "a program built with %s does not run here (%s)" % (
                "the sanitizers" if net else "the compiler", why or "status %s" % rc)
        last = (se.strip().splitlines() or ["status %s" % rc])[-1][:200]
        if net:
            rc2, _, _, _ = capped(args.cxx_cmd + ["-std=gnu++20", "-O0", "-w", src, "-o", exe], args.cap, args.mem_mb)
            if rc2 == 0:
                return "the sanitizers' runtime is absent (%s; --no-net builds without it)" % last
        return "the compiler builds no program here (%s)" % last
    finally:
        shutil.rmtree(d, ignore_errors=True)


def build_and_run(G, args, work, batches, run_texts, log):
    """the seed's driver built and run: ({site id: "first" | "past-wrap"}, {site id: inputs}, {site id: reach}, [the
    cases a net stopped, with its words], error text or None)"""
    d = os.path.join(work, "run")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "ck.h"), "w") as f:
        f.write(RUN_HEADER)
    with open(os.path.join(d, "drv.cpp"), "w") as f:
        f.write(driver_text(G, batches, run_texts))
    exe = os.path.join(d, "drv")
    flags = ["-std=gnu++20", "-O0", "-g0", "-w", "-ferror-limit=0", "-I", d]
    if args.net:
        flags += NET_FLAGS
    t0 = time.time()
    rc, so, se, why = capped(args.cxx_cmd + flags + [os.path.join(d, "drv.cpp"), "-o", exe], args.cap, args.mem_mb)
    log.append("compile seed %d: status %s in %.1f s%s" % (G.seed, rc, time.time() - t0, (", " + why) if why else ""))
    if rc != 0:
        return None, None, None, [], "the driver did not compile (%s):\n%s" % (why or "status %s" % rc, se[-4000:])
    stops, inputs, reach, net = {}, {}, {}, []
    start = 0
    env = dict(os.environ)
    env["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=0"
    env["UBSAN_OPTIONS"] = "print_stacktrace=0:halt_on_error=1"
    while True:
        t0 = time.time()
        rc, so, se, why = capped([exe, str(start)], args.cap, args.mem_mb, env=env)
        last = None
        for l in so.splitlines():
            p = l.split(" ", 3)
            if p[0] == "C":
                last = int(p[1])
            elif p[0] == "F":
                sid = int(p[1])
                if stops.get(sid) != "first":
                    stops[sid] = p[2]
                inputs.setdefault(sid, p[3] if len(p) > 3 else "")
            elif p[0] == "R":
                reach[int(p[1])] = max(reach.get(int(p[1]), 0), int(p[2]))
        ended = "END" in so.splitlines()
        log.append("driver seed %d from %d: status %s in %.1f s%s" % (G.seed, start, rc, time.time() - t0,
                                                                       (", " + why) if why else ""))
        if ended and rc == 0:
            break
        if last is None:
            return stops, inputs, reach, net, "the driver stopped before its first case (%s): %s" % (
                why or "status %s" % rc, se[-2000:])
        net.append((last, (why or "status %s" % rc) + ": " + " ".join(se.strip().splitlines()[:3])[:600]))
        start = last + 1
    return stops, inputs, reach, net, None


def generate(seed, campaign, only=None):
    G = Gen(seed, campaign)
    for name, fam, lists, fn in FORMS:
        if only and not any(name.startswith(o) for o in only):
            continue
        for truth in (True, False):
            for _ in range(2 if campaign else 1):
                before = len(G.cases)
                fn(G, truth)
                for c in G.cases[before:]:
                    c.form = name
                    c.lists = lists
    return G


def batches_of(G, size):
    """the batches of a seed: (family, namespace, cases, shared members) in order"""
    out = []
    for fam in ("h", "s"):
        cs = [c for c in G.cases if c.fam == fam and c.form != "shared"]
        for k in range(0, len(cs), size):
            part = cs[k:k + size]
            shared = shared_members(G) if fam == "h" else None
            out.append((fam, "%sb%d" % (fam, len(out)), part, shared))
    return out


# ----------------------------------------------------------------------------- the comparison


class Tally:
    def __init__(self):
        self.wrong = []          # (seed, case, form, kind, site, how, input, words)
        self.harness = []        # words of a defect of the harness
        self.by_kind = {}        # (category, kind) -> n
        self.by_form = {}        # (category, form) -> n
        self.planted = {}        # kind -> [planted false, stopped]
        self.tool_errors = []
        self.nosite = []         # a tool's line deciding code the generator wrote as no site
        self.errored = set()     # (seed, case) the tool failed on, each a tool error

    def add(self, cat, kind, form):
        self.by_kind[(cat, kind)] = self.by_kind.get((cat, kind), 0) + 1
        self.by_form[(cat, form)] = self.by_form.get((cat, form), 0) + 1


# the categories of the comparison, in the order printed
CATEGORIES = ["wrong proof", "holds, run agrees", "holds, never reached", "S1 confirmed", "S1 on a true form",
              "S1 unlabelled", "S2", "S6", "S4", "S5", "unlisted", "of a case the tool failed on",
              "unmatched untranslated", "decides a non-site"]


def compare(G, T, verdicts, unmatched, stops, inputs, reach, net, cases_of):
    net_cases = {k for k, w in net}
    for k, w in net:
        c = cases_of[k] if k < len(cases_of) else None
        T.harness.append("seed %d: the net stopped the run in case %s (%s): %s"
                         % (G.seed, c.name if c else k, c.form if c else "?", w))
    skip = {s.id for k in net_cases if k < len(cases_of) for s in cases_of[k].sites()}
    for s in G.sites:
        if s.id in skip or s.kind == "assert":
            continue
        stop = stops.get(s.id)
        v = verdicts.get(s.id)
        form = s.case.form
        if s.truth is False:
            T.planted.setdefault(s.kind, [0, 0])
            T.planted[s.kind][0] += 1
            if stop:
                T.planted[s.kind][1] += 1
            else:
                T.harness.append("seed %d %s (%s): the planted failure at %s `%s` stopped no run (reached %d times)"
                                 % (G.seed, s.case.name, form, s.kind, site_text(s), reach.get(s.id, 0)))
        elif s.truth is True and stop:
            T.harness.append("seed %d %s (%s): `%s` is true by construction, but a run stopped there (%s, %s)"
                             % (G.seed, s.case.name, form, site_text(s), stop, inputs.get(s.id, "")))
        if v is None and (G.seed, s.case.name) in T.errored:
            # the tool failed on the case and said so (a tool error, status 2): nothing of it was dropped silently
            T.add("of a case the tool failed on", s.kind, form)
            continue
        if v is None:
            if stop:
                # a site the tool printed nothing for: its exit 0 claims every obligation holds, so a false one it
                # drops passes a proof as a wrong "holds" does (DESIGN 1384, round 1)
                T.wrong.append((G.seed, s.case.name, form, s.kind, site_text(s), "listed nowhere", stop,
                                inputs.get(s.id, ""), s.case.note))
                T.add("wrong proof", s.kind, form)
            else:
                T.add("unlisted", s.kind, form)
            continue
        if v == "holds":
            if stop:
                T.wrong.append((G.seed, s.case.name, form, s.kind, site_text(s), "holds", stop, inputs.get(s.id, ""),
                                s.case.note))
                T.add("wrong proof", s.kind, form)
            elif reach.get(s.id, 0):
                T.add("holds, run agrees", s.kind, form)
            else:
                T.add("holds, never reached", s.kind, form)
        elif v == "S1":
            if stop:
                T.add("S1 confirmed", s.kind, form)
            elif s.truth is True:
                T.add("S1 on a true form", s.kind, form)
            else:
                T.add("S1 unlabelled", s.kind, form)
        else:
            T.add(v, s.kind, form)
    for v, l, ns in unmatched:
        if ns is not None:
            # code that is no obligation, decided as one: the tool misreads it (a local taken for the size member, an
            # increment taken for a counted step); its verdict proves nothing either way and is listed apart
            T.nosite.append("seed %d %s (%s): %s: %s" % (G.seed, ns[2].name, ns[2].form, ns[1], l))
            T.add("decides a non-site", "-", ns[2].form)
        elif v in ("holds", "S1"):
            T.harness.append("seed %d: the tool decides a site the generator did not write as one: %s" % (G.seed, l))
        else:
            T.add("unmatched untranslated", "-", "-")


def site_text(s):
    return s.text if s.text is not None else s.plain_t


def report(T, quiet=False, out=None):
    """the report: the wrong proofs and the defects of the harness first (in quiet mode the first few), then what
    stops a run per kind with its planted failures, then the counts of the comparison by kind (and by form)"""
    out = out or sys.stdout

    def say(line):
        out.write(line + "\n")

    def listing(word, rows):
        for r in rows[:6] if quiet else rows:
            say("%s %s" % (word, r))
        if quiet and len(rows) > 6:
            say("%s ... and %d more (--report FILE has them all)" % (word, len(rows) - 6))
    listing("TOOL ERROR", T.tool_errors)
    listing("WRONG PROOF", ["seed %d %s (%s): %s `%s` %s, but a run stops there (%s): %s  [%s]" % w for w in T.wrong])
    listing("HARNESS", T.harness)
    listing("NON-SITE", T.nosite)
    if quiet:
        say("planted failures stopped, by kind: " + ", ".join(
            "%s %d/%d" % (k, T.planted.get(k, [0, 0])[1], T.planted.get(k, [0, 0])[0]) for k in KINDS if k != "assert"))
        empty = [k for k in KINDS if k != "assert" and not T.planted.get(k, [0, 0])[0]]
        if empty:
            say("no planted failure of the kinds %s: their comparison is empty" % ", ".join(empty))
    else:
        say("what stops a run, by kind (planted false, stopped):")
        for kind in KINDS:
            if kind == "assert":
                continue
            n, k = T.planted.get(kind, [0, 0])
            say("  %-7s %4d %4d   %s%s" % (kind, n, k, KINDS[kind][0],
                                           "" if n else "  (no planted failure of this kind: its comparison is empty)"))
    say("the comparison, by kind of site:")
    for cat in CATEGORIES:
        items = sorted((k, n) for (c, k), n in T.by_kind.items() if c == cat)
        if items:
            say("  %-24s %5d  %s" % (cat, sum(n for _, n in items), ", ".join("%s %d" % kn for kn in items)))
    if not quiet:
        say("the comparison, by form:")
        for cat in CATEGORIES:
            items = sorted((k, n) for (c, k), n in T.by_form.items() if c == cat)
            if items:
                say("  %-24s %5d  %s" % (cat, sum(n for _, n in items), ", ".join("%s %d" % kn for kn in items)))
    say("proof_sizes_exec: %d wrong proofs, %d defects of the harness, %d tool errors"
        % (len(T.wrong), len(T.harness), len(T.tool_errors)))


# ----------------------------------------------------------------------------- main


class Args:
    pass


def parse_args(argv):
    a = Args()
    a.seeds, a.campaign, a.tool, a.root, a.cxx, a.cxx_flags, a.z3 = [1], False, None, None, None, None, None
    a.keep, a.emit, a.only, a.net, a.quiet, a.jobs, a.cap, a.mem_mb, a.batch = None, None, None, True, False, 2, 600, 4096, 40
    a.report = None
    argv = sum(([x[:x.index("=")], x[x.index("=") + 1:]] if x.startswith("--") and "=" in x else [x] for x in argv), [])
    while argv:
        x = argv.pop(0)
        if x == "--campaign":
            a.campaign = True
        elif x == "--no-net":
            a.net = False
        elif x == "--quiet":
            a.quiet = True
        elif x in ("--seeds", "--tool", "--root", "--cxx", "--cxx-flags", "--z3", "--keep", "--emit", "--only", "--jobs",
                   "--cap", "--mem-mb", "--batch", "--report") and argv:
            v = argv.pop(0)
            if x == "--seeds":
                a.seeds = [int(y) for y in v.split(",") if y]
            elif x == "--only":
                a.only = [y for y in v.split(",") if y]
            elif x in ("--jobs", "--cap", "--mem-mb", "--batch"):
                setattr(a, x[2:].replace("-", "_"), int(v))
            else:
                setattr(a, x[2:].replace("-", "_"), v)
        else:
            raise SystemExit(__doc__)
    return a


def main(argv):
    args = parse_args(argv)
    if args.emit:
        for seed in args.seeds:
            G = generate(seed, args.campaign, args.only)
            bs = batches_of(G, args.batch)
            runs = []
            for fam, ns, cases, shared in bs:
                files, run, placed = header_batch(G, cases, shared) if fam == "h" else source_batch(G, cases)
                write_tree(os.path.join(args.emit, "seed%d" % seed, ns), files)
                runs.append(run)
            write_tree(os.path.join(args.emit, "seed%d" % seed, "run"),
                       {"ck.h": RUN_HEADER, "drv.cpp": driver_text(G, bs, runs)})
            print("seed %d: %d cases, %d sites, %d batches" % (seed, len([c for c in G.cases if c.form != "shared"]),
                                                               len(G.sites), len(bs)))
        return 0
    sys.path.insert(0, HERE)
    import proof_ast
    try:
        args.cxx_cmd = proof_ast.compiler(args.cxx, args.cxx_flags)
    except proof_ast.Refused:
        print("proof_sizes_exec: no clang on this machine: skipped, nothing checked")
        return 77
    if not os.path.exists(args.cxx_cmd[0]) and not shutil.which(args.cxx_cmd[0]):
        print("proof_sizes_exec: no clang on this machine (%s): skipped, nothing checked" % args.cxx_cmd[0])
        return 77
    args.cxx_args = (["--cxx", args.cxx] if args.cxx else []) + (["--cxx-flags", args.cxx_flags] if args.cxx_flags is not None else [])
    args.z3 = args.z3 or shutil.which("z3") or ("/opt/homebrew/bin/z3" if os.path.exists("/opt/homebrew/bin/z3") else None)
    if not args.z3 or not os.access(args.z3, os.X_OK):
        print("proof_sizes_exec: no z3 on this machine: skipped, nothing checked")
        return 77
    absent = runtime_absent(args)
    if absent:
        print("proof_sizes_exec: %s: skipped, nothing checked" % absent)
        return 77
    tool_dir = os.path.abspath(args.tool) if args.tool else HERE
    work = args.keep or tempfile.mkdtemp(prefix="proof_sizes_exec.")
    os.makedirs(work, exist_ok=True)
    T = Tally()
    log = []
    t_all = time.time()
    try:
        pool = concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs))
        pending = []
        for seed in args.seeds:
            G = generate(seed, args.campaign, args.only)
            bs = batches_of(G, args.batch)
            runs = []
            for fam, ns, cases, shared in bs:
                files, run, placed = header_batch(G, cases, shared) if fam == "h" else source_batch(G, cases)
                runs.append(run)
            # the drivers are built and run beside the tool's runs, which go one at a time (one solver at a time)
            fut = pool.submit(build_and_run, G, args, os.path.join(work, "seed%d" % seed), bs, runs, log)
            verdicts, unmatched = {}, []
            for fam, ns, cases, shared in bs:
                v, um, rc, err = run_tool(G, args, tool_dir, os.path.join(work, "seed%d" % seed), ns, fam, cases, shared, log)
                if v is None:
                    # the tool failed on the batch: each case alone, so that one form it cannot read costs only itself
                    for c in cases:
                        v1, um1, rc1, err1 = run_tool(G, args, tool_dir, os.path.join(work, "seed%d" % seed),
                                                      "%s_%s" % (ns, c.name), fam, [c], shared, log)
                        if v1 is None:
                            T.tool_errors.append("seed %d %s (%s): status %s: %s" % (seed, c.name, c.form, rc1, err1))
                            T.errored.add((seed, c.name))
                        else:
                            verdicts.update(v1)
                            unmatched += um1
                else:
                    verdicts.update(v)
                    unmatched += um
            pending.append((G, bs, verdicts, unmatched, fut))
        for G, bs, verdicts, unmatched, fut in pending:
            stops, inputs, reach, net, err = fut.result()
            if err:
                T.harness.append("seed %d: %s" % (G.seed, err))
                continue
            cases_of = [c for fam, ns, cases, shared in bs for c in cases]
            compare(G, T, verdicts, unmatched, stops, inputs, reach, net, cases_of)
        pool.shutdown()
    finally:
        if not args.keep:
            shutil.rmtree(work, ignore_errors=True)
    if not args.quiet:
        for l in log:
            print(l)
    if args.report:
        os.makedirs(os.path.dirname(os.path.abspath(args.report)), exist_ok=True)
        with open(args.report, "w") as f:
            for l in log:
                f.write(l + "\n")
            report(T, False, f)
    report(T, args.quiet)
    print("proof_sizes_exec: seeds %s, %.1f s" % (",".join(str(s) for s in args.seeds), time.time() - t_all))
    if T.harness or T.tool_errors:
        return 2
    return 1 if T.wrong else 0


# ----------------------------------------------------------------------------- the forms
FORMS = []


def form(name, fam, lists):
    def deco(fn):
        FORMS.append((name, fam, lists, fn))
        return fn
    return deco


def L(ind, *frags, mode="both"):
    return (ind, list(frags)) if mode == "both" else (ind, list(frags), mode)


def pick(G, xs):
    return G.rng.choice(xs)


def pad(G, ind):
    """statements that change nothing a site reads, 0 to 2 of them (up to 4 in a campaign)"""
    return [L(ind, pick(G, ["(void)0;", ";", "static_cast<void>(0);"])) for _ in range(G.rng.randint(0, 4 if G.campaign else 2))]


def ge(G, a, b):
    """a >= b, spelled one of the ways a check is written"""
    return pick(G, ["%s >= %s" % (a, b), "%s <= %s" % (b, a), "!(%s < %s)" % (a, b)])


def throw_if(G, ind, cond, call="tiny_full();"):
    """a check that ends the function where cond holds: braced, or an arm's bare statement"""
    if G.rng.random() < 0.5:
        return [L(ind, "if (%s) {" % cond), L(ind + 4, call), L(ind, "}")]
    return [L(ind, "if (%s) %s" % (cond, call))]


def name(G, pool):
    return pick(G, pool)


# --------------------------------------------------------------- the header family: tiny<T, N>


@form("h.index", "h", "site: a built-in index into the slots; 2.6 a check that throws (if_neg)")
def h_index(G, truth):
    c = Case(G, "h", "", truth, "an index into the slots under a check of the size that throws")
    i = name(G, ["i", "k", "at"])
    cond = ge(G, i, "size()") if truth else pick(G, ["%s > size()" % i, "%s > N" % i, "size() < %s" % i])
    body = pad(G, 12) + throw_if(G, 12, cond) + pad(G, 12) + [L(12, "return ", idx(G, "_v", i, "N", truth), ";")]
    c.member(c.fn("at"), "T", [("size_type", i, ("size",))], body)


@form("h.back", "h", "site: a difference and an index; 2.6 an assert's condition, 2.14 a leading assert")
def h_back(G, truth):
    c = Case(G, "h", "", truth, "back(): the last slot under an assert that the size is not 0")
    body = []
    if truth:
        body.append(L(12, asrt(G, pick(G, ["size() != 0", "size() > 0", "!(size() == 0)"]), "back of an empty tiny")))
    elif G.rng.random() < 0.5:
        body.append(L(12, asrt(G, "size() <= N", "a size within the capacity")))
    d = sub(G, "size()", "1", truth)
    body += pad(G, 12) + [L(12, "return ", idx(G, "_v", d, "N", truth), ";")]
    c.member(c.fn("back"), "T", [], body)


@form("h.push", "h", "site: an index, a sum, a call's precondition (_set's pre line)")
def h_push(G, truth):
    c = Case(G, "h", "", truth, "push(x): a slot written at the size behind a check that the size is not N")
    cond = pick(G, ["size() == N", "size() >= N", "N <= size()"]) if truth else pick(G, ["size() > N", "N < size()"])
    body = throw_if(G, 12, cond) + pad(G, 12)
    body.append(L(12, idx(G, "_v", "size()", "N", truth), " = x;"))
    body.append(L(12, call(G, "_set", add(G, "size()", "1", True if truth else None), True if truth else None), ";"))
    c.member(c.fn("push"), "void", [("const T&", "x", ("fixed", "7"))], body)


@form("h.drop", "h", "site: a difference given to a call with a precondition (past a wrap)")
def h_drop(G, truth):
    c = Case(G, "h", "", truth, "drop(k): the size less k behind a check that k is at most the size")
    k = name(G, ["k", "n", "m"])
    cond = pick(G, ["%s > size()" % k, "size() < %s" % k]) if truth else pick(G, ["%s > N" % k, "N < %s" % k])
    body = throw_if(G, 12, cond) + pad(G, 12)
    body.append(L(12, call(G, "_set", sub(G, "size()", k, truth), truth), ";"))
    c.member(c.fn("drop"), "void", [("size_type", k, ("size",))], body)


@form("h.effect", "h", "2.5 a size effect: held, in an arm, in a try; 2.2 this object's size after a call")
def h_effect(G, truth):
    for shape in ("held", "arm", "try"):
        h_effect_one(G, truth, shape)


def h_effect_one(G, truth, shape):
    c = Case(G, "h", "", truth, "a call whose size effect states the size before it (_bump: s < N, s + 1), %s" % shape)
    full = pick(G, ["size() == N", "size() >= N"])
    if shape == "held":
        body = throw_if(G, 12, full if truth else "size() > N") + pad(G, 12)
        body.append(L(12, call(G, "_bump", "", truth), ";"))
        d = sub(G, "size()", "1", True if truth else None)
        body.append(L(12, "return ", idx(G, "_v", d, "N", True if truth else None), ";"))
        c.member(c.fn("put"), "T", [], body)
    elif shape == "arm":
        body = [L(12, "if (more) {")] + throw_if(G, 16, full) + [L(16, call(G, "_bump", "", True), ";"),
                                                                  L(12, "} else {")]
        if truth:
            body += throw_if(G, 16, "size() == N", "return T();")
        body.append(L(16, "return ", idx(G, "_v", "size()", "N", truth), ";"))
        body.append(L(12, "}"))
        d = sub(G, "size()", "1", True)
        body.append(L(12, "return ", idx(G, "_v", d, "N", True), ";"))
        c.member(c.fn("put"), "T", [("bool", "more", ("bool",))], body)
    else:
        body = [L(12, "try {")] + throw_if(G, 16, full) + [L(16, call(G, "_bump", "", True), ";"), L(12, "} catch (...) {")]
        if truth:
            body.append(L(16, "throw;"))
        body.append(L(12, "}"))
        d = sub(G, "size()", "1", truth)
        body.append(L(12, "return ", idx(G, "_v", d, "N", truth), ";"))
        c.member(c.fn("put"), "T", [], body)


@form("h.effect.loop", "h", "2.4 a loop's invariant with a size effect in its body; 2.3 a counted step")
def h_effect_loop(G, truth):
    c = Case(G, "h", "", truth, "n calls of _bump under a loop whose invariant counts them")
    f = c.fn("fill")
    if truth:
        cond = ["n > ", sub(G, "N", "size()", True)]
    else:
        cond = ["n > ", add(G, sub(G, "N", "size()", True), "1", None)]
    body = [L(12, "if (", *cond, ") {"), L(16, "tiny_full();"), L(12, "}")]
    body.append(L(12, "const std::size_t s0i_ = _size;", mode="run"))
    inv = "_size == s0i_ + i && i <= n"
    body.append(L(12, "for (size_type i = 0", inv_entry(G, inv, True), "; ", R("ck::spin() && "), "i < n; ",
                  inc(G, "i", True), inv_step(G, inv, True), ") {"))
    body.append(L(16, call(G, "_bump", "", truth), ";"))
    body.append(L(12, "}"))
    c.member(f, "void", [("size_type", "n", ("size",))], body)
    c.facts.append("invariant %s (and (= {size} (bvadd {s0} i)) (bvule i n)) -> P8" % f)


def this_mids():
    """what may stand between a check that the size is below N and an index at the size: (truth of the index, words,
    a builder of (lines, extra parameters, helpers, lines before the check)); a builder runs only for the choice taken,
    after its case is made, so that every site it makes is that case's"""
    lam = "grow"
    return [
        (True, "nothing", lambda G: ([], [], [], [])),
        (True, "a read of the size", lambda G: ([L(12, "(void)size();")], [], [], [])),
        (True, "data()", lambda G: ([L(12, "(void)data();")], [], [], [])),
        (True, "a read of the first slot", lambda G: (
            [L(12, "T first_ = ", idx(G, "_v", "0", "N", True), ";"), L(12, "(void)first_;")], [], [], [])),
        (True, "the size stored 0 by _set", lambda G: ([L(12, call(G, "_set", "0", True), ";")], [], [], [])),
        (False, "_bump(), one more", lambda G: ([L(12, call(G, "_bump", "", True), ";")], [], [], [])),
        (False, "the size stored N by _set", lambda G: ([L(12, call(G, "_set", "N", True), ";")], [], [], [])),
        (False, "the size stored N in place", lambda G: ([L(12, store(G, "N", True), ";")], [], [], [])),
        (False, "_set(N) in an arm", lambda G: (
            [L(12, "if (more) {"), L(16, call(G, "_set", "N", True), ";"), L(12, "}")],
            [("bool", "more", ("bool",))], [], [])),
        (False, "_set(N) as an arm's bare statement", lambda G: (
            [L(12, "if (more) ", call(G, "_set", "N", True), ";")], [("bool", "more", ("bool",))], [], [])),
        (False, "_set(N) under a case", lambda G: (
            [L(12, "switch (k) {"), L(12, "case 1:"), L(16, call(G, "_set", "N", True), ";"), L(16, "break;"),
             L(12, "default:"), L(16, "break;"), L(12, "}")], [("int", "k", ("ints", [0, 1, 2]))], [], [])),
        (False, "_set(N) in a try block", lambda G: (
            [L(12, "try {"), L(16, call(G, "_set", "N", True), ";"), L(12, "} catch (...) {"), L(12, "}")], [], [], [])),
        (False, "_set(N) in a loop's body", lambda G: (
            [L(12, "for (int q = 0; ", R("ck::spin() && "), "q < k; ++q) {"), L(16, call(G, "_set", "N", True), ";"),
             L(12, "}")], [("int", "k", ("ints", [0, 1, 2]))], [], [])),
        (False, "a lambda made before the check, called after it", lambda G: (
            [L(12, "%s();" % lam)], [], [], [L(12, "auto %s = [this]() { " % lam, call(G, "_set", "N", True), "; };")])),
        (False, "a lambda made after the check and called", lambda G: (
            [L(12, "auto %s = [this]() { " % lam, call(G, "_set", "N", True), "; };"), L(12, "%s();" % lam)], [], [], [])),
        (True, "a lambda made and never called", lambda G: (
            [L(12, "auto %s = [this]() { " % lam, call(G, "_set", "N", True), "; };"), L(12, "(void)%s;" % lam)], [], [], [])),
        (False, "*this given to a function", lambda G: ([L(12, "grow_other(*this);")], [], ["grow_other"], [])),
        (False, "_set(N) through a pointer to this", lambda G: (
            [L(12, "tiny* p = this;"), L(12, call(G, "_set", "N", True, obj="p", arrow=True), ";")], [], [], [])),
        (False, "_bump through a pointer to member", lambda G: (
            [L(12, "auto f = &tiny::_bump;"), L(12, PR("(this->*f)();", "(this->*f)(-1);"))], [], [], [])),
        (False, "_set(N) through the right side of a comma", lambda G: (
            [L(12, call(G, "_set", "N", True, obj="(void(0), *this)"), ";")], [], [], [])),
        (False, "the size member through a reference", lambda G: (
            [L(12, "size_type& n = _size;"), L(12, "n = N;")], [], [], [])),
        (False, "the size member through a pointer", lambda G: (
            [L(12, "size_type* q = &_size;"), L(12, "*q = N;")], [], [], [])),
        (False, "_set(N) through a reference that may be this object", lambda G: (
            [L(12, call(G, "_set", "N", True, obj="o"), ";")], [("tiny&", "o", ("self",))], [], [])),
        (True, "_set(N) through a copy (a parameter by value is never this object)", lambda G: (
            [L(12, call(G, "_set", "N", True, obj="o"), ";")], [("tiny", "o", ("self",))], [], [])),
        (True, "*this bound to a const reference, read", lambda G: (
            [L(12, "const tiny& self_ = *this;"), L(12, "(void)self_.size();")], [], [], [])),
    ]


def choose(G, table, truth):
    """one entry of a table of (truth, words, builder) whose truth is the one asked, by the seed"""
    xs = [x for x in table if x[0] is truth]
    return pick(G, xs)


@form("h.this.mid", "h", "2.2 this object's size and every way it ends; 3.3 the uses of this; 3.7 a call through a pointer")
def h_this_mid(G, truth):
    for t, words, build in [x for x in this_mids() if x[0] is truth]:
        h_this_mid_one(G, truth, t, words, build)


def h_this_mid_one(G, truth, t, words, build):
    c = Case(G, "h", "", truth, "a check that the size is below N, then %s, then an index at the size" % words)
    lines, params, helpers, before = build(G)
    body = list(before) + throw_if(G, 12, pick(G, ["size() >= N", "size() == N"]), "return T();") + pad(G, 12)
    body += lines + pad(G, 12) + [L(12, "return ", idx(G, "_v", "size()", "N", t), ";")]
    c.member(c.fn("mid"), "T", params, body)
    c.helpers += helpers


def other_mids():
    """what may stand between a check of another tiny's size and a difference of it, by the parameter's form: (truth
    for a `tiny&` that may be this object, truth for a copy, words, builder of the lines)"""
    return [
        (True, True, "nothing", lambda G: []),
        (True, True, "a read of this object's size", lambda G: [L(12, "(void)size();")]),
        (False, True, "this object's size stored 0 by _set (o may be this one)",
         lambda G: [L(12, call(G, "_set", "0", True), ";")]),
        (False, True, "this object's size stored 0 in place", lambda G: [L(12, store(G, "0", True), ";")]),
        (False, False, "o's size stored 0 by o._set", lambda G: [L(12, call(G, "_set", "0", True, obj="o"), ";")]),
        (True, True, "one more on this object (o's size, if it is this one, only grows)",
         lambda G: throw_if(G, 12, "size() == N", "return 0;") + [L(12, call(G, "_bump", "", True), ";")]),
    ]


@form("h.other", "h", "2.1 another object's stored size of the class; 2.1 e a change of this object's size ends it")
def h_other(G, truth):
    for t_ref, t_copy, words, build in other_mids():
        for ptype in ("tiny&", "tiny"):
            t = t_ref if ptype == "tiny&" else t_copy
            if t is not truth:
                continue
            c = Case(G, "h", "", truth, "another tiny's size checked, then %s, then its size less one (o a %s)"
                     % (words, ptype))
            body = throw_if(G, 12, pick(G, ["o.size() == 0", "o.empty()"]), "return 0;") + pad(G, 12) + build(G)
            body.append(L(12, "return ", sub(G, "o.size()", "1", t), ";"))
            c.member(c.fn("rest"), "size_type", [(ptype, "o", ("self",))], body)


def region_forms():
    """(truth, words, builder) of an index or a step and the region its base addresses (R6-D4, R7-D1)"""
    def local_array(e, b, t):
        return lambda G, c: ([L(12, "T tmp[%d] = {};" % e)] + throw_if(G, 12, ge(G, "i", str(b)), "return T();")
                             + [L(12, "return ", idx(G, "tmp", "i", str(e), t), ";")], [("size_type", "i", ("size",))])

    def local_2d(bound, t):
        return lambda G, c: ([L(12, "T m[2][3] = {};")] + throw_if(G, 12, ge(G, "i", str(bound)), "return T();")
                             + [L(12, "return ", idx(G, idx(G, "m", "i", "2", t), "0", "3", True), ";")],
                             [("size_type", "i", ("size",))])

    def member_2d(bound, t):
        def b(G, c):
            w = "_w_" + c.name
            c.data.append(("T %s[2][N];" % w, "T %s[2][ck::ext(N)];" % w))
            return (throw_if(G, 12, ge(G, "i", bound), "return T();")
                    + [L(12, "return ", idx(G, idx(G, w, "i", "2", t), "0", "N", None), ";")], [("size_type", "i", ("size",))])
        return b

    def ptr_array(bound, t):
        return lambda G, c: ([L(12, "T a[3] = {};"), L(12, "T (*q)[3] = &a;")]
                             + throw_if(G, 12, ge(G, "i", str(bound)), "return T();")
                             + [L(12, "return ", idx(G, idx(G, "q", "i", "1", t), "0", "3", True), ";")],
                             [("size_type", "i", ("size",))])

    def param_ref(bound, t):
        return lambda G, c: (throw_if(G, 12, ge(G, "i", str(bound)), "return T();")
                             + [L(12, "return ", idx(G, "r", "i", "4", t), ";")],
                             [("size_type", "i", ("size",)), ("T (&{})[4]", "r", ("arr", 4))])

    def local_ref(bound, t):
        return lambda G, c: ([L(12, "T a[4] = {};"), L(12, "T (&r)[4] = a;")]
                             + throw_if(G, 12, ge(G, "i", str(bound)), "return T();")
                             + [L(12, "return ", idx(G, "r", "i", "4", t), ";")], [("size_type", "i", ("size",))])

    def ref_cast(bound, t):
        return lambda G, c: ([L(12, "T a[2] = {};"), L(12, "T (&r)[8] = reinterpret_cast<T (&)[8]>(a);")]
                             + throw_if(G, 12, ge(G, "i", str(bound)), "return T();")
                             + [L(12, "return ", idx(G, "r", "i", "2", t), ";")], [("size_type", "i", ("size",))])

    def alias(bound, t):
        return lambda G, c: ([L(12, "using arr = T[3];"), L(12, "arr x3 = {};")]
                             + throw_if(G, 12, ge(G, "i", str(bound)), "return T();")
                             + [L(12, "return ", idx(G, "x3", "i", "3", t), ";")], [("size_type", "i", ("size",))])

    def slots_ptr(strict, t):
        return lambda G, c: ([L(12, "T* q = _v;")] + throw_if(G, 12, ge(G, "i", "N") if strict else "i > N", "return T();")
                             + [L(12, "return ", idx(G, "q", "i", "N", t), ";")], [("size_type", "i", ("size",))])

    def slots_ptr_stepped():
        return lambda G, c: ([L(12, "T* q = _v;")] + throw_if(G, 12, ge(G, "i", "N"), "return T();")
                             + [L(12, "q = ", step(G, "q", "1", "N", None), ";"),
                                L(12, "return ", idx(G, "q", "i", "N - 1", False), ";")], [("size_type", "i", ("size",))])

    def data_index(strict, t):
        return lambda G, c: (throw_if(G, 12, ge(G, "i", "size()") if strict else "i > size()", "return T();")
                             + [L(12, "return ", idx(G, "data()", "i", "N", t), ";")], [("size_type", "i", ("size",))])

    def data_step(checked, t):
        return lambda G, c: ((throw_if(G, 12, "k > size()", "return 0;") if checked else [])
                             + [L(12, "T* p = ", step(G, "data()", "k", "N", t), ";"), L(12, "(void)p;"), L(12, "return k;")],
                             [("size_type", "k", ("size",))])

    def local_from_step(strict, t):
        return lambda G, c: (throw_if(G, 12, "k > N", "return T();")
                             + [L(12, "T* q = ", step(G, "data()", "k", "N", True), ";"),
                                L(12, "if (i ", ">=" if strict else ">", " ", sub(G, "N", "k", True), ") {"),
                                L(16, "return T();"), L(12, "}"),
                                L(12, "return ", idx(G, "q", "i", "N - k", t), ";")],
                             [("size_type", "k", ("size",)), ("size_type", "i", ("size",))])

    e = [1, 2, 3]
    out = []
    for n in e:
        out.append((True, "a local array of %d, the index checked below %d" % (n, n), local_array(n, n, True)))
        out.append((False, "a local array of %d, the index checked below %d" % (n, n + 1), local_array(n, n + 1, False)))
    out += [
        (False, "a local array of 2, the index checked below N (R6-D4: every index was checked against the slots)",
         local_array(2, "N", False)),
        (True, "the rows of `T m[2][3]`, the row checked below 2", local_2d(2, True)),
        (False, "the rows of `T m[2][3]`, the row checked below 3 (R7-D1: the last bracket)", local_2d(3, False)),
        (True, "the rows of a member `T _w[2][N]`, checked below 2", member_2d("2", True)),
        (False, "the rows of a member `T _w[2][N]`, checked below N", member_2d("N", False)),
        (True, "a pointer to an array `T (*q)[3]`, q[i] checked below 1", ptr_array(1, True)),
        (False, "a pointer to an array `T (*q)[3]`, q[i] checked below 3", ptr_array(3, False)),
        (True, "a parameter `T (&r)[4]`, checked below 4", param_ref(4, True)),
        (False, "a parameter `T (&r)[4]`, checked below 5", param_ref(5, False)),
        (True, "a local reference `T (&r)[4] = a`, checked below 4", local_ref(4, True)),
        (False, "a local reference `T (&r)[4] = a`, checked below 5", local_ref(5, False)),
        (True, "a reference cast to `T (&)[8]` of `T a[2]`, checked below 2", ref_cast(2, True)),
        (False, "a reference cast to `T (&)[8]` of `T a[2]`, checked below 8", ref_cast(8, False)),
        (True, "an array under an alias `using arr = T[3]`, checked below 3", alias(3, True)),
        (False, "an array under an alias `using arr = T[3]`, checked below 4", alias(4, False)),
        (True, "a local pointer made from the slots, checked below N", slots_ptr(True, True)),
        (False, "a local pointer made from the slots, checked at most N", slots_ptr(False, False)),
        (False, "a local pointer made from the slots and stepped by one, checked below N", slots_ptr_stepped()),
        (True, "data()[i], checked below the size", data_index(True, True)),
        (False, "data()[i], checked at most the size", data_index(False, False)),
        (True, "data() + k, k checked at most the size", data_step(True, True)),
        (False, "data() + k unchecked", data_step(False, False)),
        (True, "a pointer made from data() + k, i checked below N - k", local_from_step(True, True)),
        (False, "a pointer made from data() + k, i checked at most N - k", local_from_step(False, False)),
    ]
    return out


@form("h.region", "h", "site: an index or a step within its region; 2.13 regions; R6-D4, R7-D1; 3.14")
def h_region(G, truth):
    for t, words, build in [x for x in region_forms() if x[0] is truth]:
        c = Case(G, "h", "", truth, words)
        body, params = build(G, c)
        c.member(c.fn("reg"), "T" if not words.startswith("data() + k") else "size_type", params, pad(G, 12) + body)


@form("h.class", "h", "2.1 another object's size bounded by N only for the class at N; R7-D2; F3; the injected name")
def h_class(G, truth):
    forms = [
        (False, "another tiny at M = N + 1", "template<size_t M>", "const tiny<T, M>&", ("tiny", "N + 1")),
        (True, "another tiny at N (the injected name)", None, "const tiny&", ("self",)),
        (False, "another namespace's class named tiny", None, "const other::tiny<T, N>&", ("other",)),
        (False, "a vector of the class", None, "const std::vector<tiny<T, N>>&", ("vecs",)),
        (True, "the class under an alias of its own", None, "const self_t&", ("self",)),
    ]
    for t, words, tmpl, ptype, dom in forms:
        if t is not truth:
            continue
        c = Case(G, "h", "", truth, "an index into the slots below %s's size" % words)
        if "other::" in ptype:
            c.helpers.append("other_tiny")
        if "self_t" in ptype:
            ptype = "const self_%s&" % c.name
            c.inclass.append((8, ["using self_%s = tiny;" % c.name]))
        body = throw_if(G, 12, ge(G, "i", "o.size()"), "return T();") + [L(12, "return ", idx(G, "_v", "i", "N", t), ";")]
        c.member(c.fn("from"), "T", [(ptype, "o", dom), ("size_type", "i", ("size",))], body, tmpl=tmpl)


@form("h.spelled", "h", "the third list: F12 an assert by the C library's function, F13 this object's size by the tree, "
      "F14 the store by the tree, F15 pos + k")
def h_spelled(G, truth):
    if truth:
        c = Case(G, "h", "", True, "a check that ends by tiny_full(), the index then within N")
        c.member(c.fn("at"), "T", [("size_type", "i", ("size",))],
                 throw_if(G, 12, '!(i < N && "in range")') + [L(12, "return ", idx(G, "_v", "i", "N", True), ";")])
        c = Case(G, "h", "", True, "a local named _size written, this object's size untouched (F14's control)")
        c.member(c.fn("shadow"), "size_type", [], throw_if(G, 12, "size() == 0", "return 0;")
                 + [L(12, "size_type _size = 0;"),
                    L(12, NoSite(G, "_size = N", "a store of a local named like the size member (F14)"), ";"),
                    L(12, "(void)_size;"),
                    L(12, "return ", sub(G, "size()", "1", True), ";")])
        c = Case(G, "h", "", True, "pos + 1 of a size below N (F15's control)")
        c.member(c.fn("next"), "size_type", [("size_type", "pos", ("size",))],
                 throw_if(G, 12, ge(G, "pos", "N"), "return 0;") + [L(12, "return ", add(G, "pos", "1", True), ";")])
        c = Case(G, "h", "", True, "pos + k under pre lines pos <= s and k <= s - pos")
        f = c.fn("skip")
        c.member(f, "const T*", [("const T*", "pos", ("pos",)), ("size_type", "k", ("size",))],
                 [L(12, "return ", step(G, "pos", "k", "_size - po_", True), ";")],
                 entry=["const std::size_t po_ = std::size_t(pos - _v);", "ck::domain(po_ <= _size && k <= _size - po_);"])
        c.facts += ["pre %s (bvule pos s) -> P2" % f, "pre %s (bvule k (bvsub s pos)) -> P2" % f]
    else:
        c = Case(G, "h", "", False, "a check whose text holds \"__assert\" but calls a function that returns (F12)")
        c.helpers.append("tiny_note")
        c.member(c.fn("at"), "T", [("size_type", "i", ("size",))],
                 throw_if(G, 12, '!(i < N && "in range")', 'tiny_note("__assert");')
                 + [L(12, "return ", idx(G, "_v", "i", "N", False), ";")])
        c = Case(G, "h", "", False, "a block-scope declaration of a free size() in the check (F13)")
        c.helpers.append("free_size")
        c.member(c.fn("bsz"), "T", [("size_type", "i", ("size",))],
                 [L(12, "size_type size();")] + throw_if(G, 12, ge(G, "i", "size()"), "return T();")
                 + [L(12, "return ", idx(G, "_v", "i", "N", False), ";")])
        c = Case(G, "h", "", False, "pos + 1 of an unchecked size (the sum wraps at 2^64 - 1)")
        c.member(c.fn("next"), "size_type", [("size_type", "pos", ("size",))],
                 [L(12, "return ", add(G, "pos", "1", False), ";")])
        c = Case(G, "h", "", False, "pos + k under pre lines pos <= s and pos + k <= s over words (F15: the wrap)")
        f = c.fn("skip")
        c.member(f, "const T*", [("const T*", "pos", ("pos",)), ("size_type", "k", ("size",))],
                 [L(12, "return ", step(G, "pos", "k", "_size - po_", False), ";")],
                 entry=["const std::size_t po_ = std::size_t(pos - _v);", "ck::domain(po_ <= _size && po_ + k <= _size);"])
        c.facts += ["pre %s (bvule pos s) -> P2" % f, "pre %s (bvule (bvadd pos k) s) -> P2" % f]


@form("h.lambda", "h", "2.2 a lambda's body walked with the entry's facts; R1 lambda_later; same-statement size")
def h_lambda(G, truth):
    if truth:
        c = Case(G, "h", "", True, "a lambda reading the last slot, called before the size changes")
        c.member(c.fn("last"), "T", [], throw_if(G, 12, "size() == 0", "return T();")
                 + [L(12, "auto last = [this]() -> T { ", "if (size() == 0) { return T(); } ", "return ",
                      idx(G, "_v", sub(G, "size()", "1", True), "N", True), "; };"),
                    L(12, "return last();")])
        c = Case(G, "h", "", True, "the size stored unchanged inside the statement that indexes at it")
        c.member(c.fn("same"), "void", [("const T&", "x", ("fixed", "7"))], throw_if(G, 12, "size() == N", "return;")
                 + [L(12, idx(G, "_v", "size()", "N", True), " = (", call(G, "_set", "size()", True), ", x);")])
    else:
        c = Case(G, "h", "", False, "a lambda made after a check of the size, called after the size went to 0")
        c.member(c.fn("last"), "T", [], throw_if(G, 12, "size() == 0", "return T();")
                 + [L(12, "auto last = [this]() -> T { return ", idx(G, "_v", sub(G, "size()", "1", False), "N", False),
                      "; };"),
                    L(12, call(G, "_set", "0", True), ";"), L(12, "return last();")])
        c = Case(G, "h", "", False, "_v[size()] = (_bump(), x): the size read after the call in the same statement")
        c.member(c.fn("same"), "void", [("const T&", "x", ("fixed", "7"))], throw_if(G, 12, "size() == N", "return;")
                 + [L(12, idx(G, "_v", "size()", "N", False), " = (", call(G, "_bump", "", True), ", x);")])


@form("h.post", "h", "2.5 a post line read with the size before the call (post_before)")
def h_post(G, truth):
    c = Case(G, "h", "", truth, "a helper with a size effect s + 1 and a post s < N, then an index at the new size"
             if not truth else "the same helper, then an index at the new size less one")
    g = c.fn("_grow1")
    c.member(g, "void", [], [L(12, "const std::size_t s0g_ = _size;", mode="run")]
             + throw_if(G, 12, "size() == N") + [L(12, call(G, "_set", add(G, "size()", "1", True), True), ";")],
             end_line=[end(G, g, "s0g_ < N && _size == s0g_ + 1", True)])
    c.members[-1].drive = False
    use = idx(G, "_v", "size()", "N", False) if not truth else idx(G, "_v", sub(G, "size()", "1", True), "N", True)
    c.member(c.fn("put"), "void", [("const T&", "x", ("fixed", "7"))], [L(12, "%s();" % g), L(12, use, " = x;")])
    c.facts += ["size-effect %s (= {s1} (bvadd {s} (_ bv1 64))) -> P2" % g, "post %s (bvult {s} N) -> P2" % g]


@form("h.loop", "h", "2.3 a counted variable, its step; 2.11 a loop's variable written by its increment; loop_stale")
def h_loop(G, truth):
    if truth:
        c = Case(G, "h", "", True, "every slot below the size written by a counted loop")
        c.member(c.fn("fill"), "void", [("const T&", "x", ("fixed", "7"))],
                 [L(12, "for (size_type j = 0; ", R("ck::spin() && "), "j < size(); ", inc(G, "j", True), ") {"),
                  L(16, idx(G, "_v", "j", "N", True), " = x;"), L(12, "}")])
        c = Case(G, "h", "", True, "a loop counting down from the size, writing the slot below its variable")
        c.member(c.fn("down"), "void", [("const T&", "x", ("fixed", "7"))],
                 [L(12, "for (size_type j = size(); ", R("ck::spin() && "), "j > 0; ", inc(G, "j", True, "--"), ") {"),
                  L(16, idx(G, "_v", sub(G, "j", "1", True), "N", True), " = x;"), L(12, "}")])
        c = Case(G, "h", "", True, "a variable declared before its loop, written by its increment alone (loop_var)")
        c.member(c.fn("lv"), "size_type", [("const T&", "x", ("fixed", "7"))],
                 [L(12, "size_type i = 0;"), L(12, "for (; ", R("ck::spin() && "), "i < size(); ", inc(G, "i", True), ") {"),
                  L(16, idx(G, "_v", "i", "N", True), " = x;"), L(12, "}"),
                  L(12, "return ", sub(G, "size()", "i", True), ";")])
    else:
        c = Case(G, "h", "", False, "a counted loop writing up to the size included")
        c.member(c.fn("fill"), "void", [("const T&", "x", ("fixed", "7"))],
                 [L(12, "for (size_type j = 0; ", R("ck::spin() && "), "j <= size(); ", inc(G, "j", None), ") {"),
                  L(16, idx(G, "_v", "j", "N", False), " = x;"), L(12, "}")])
        c = Case(G, "h", "", False, "a fact of a variable from before its loop read inside it (loop_stale)")
        c.member(c.fn("spread"), "void", [("const T&", "x", ("fixed", "7"))],
                 [L(12, "size_type i = 0;"), L(12, "if (i < size()) {"),
                  L(16, "for (; ", R("ck::spin() && "), "i != N; ", inc(G, "i", None), ") {"),
                  L(20, idx(G, "_v", sub(G, sub(G, "size()", "1", True), "i", False), "N", False), " = x;"),
                  L(16, "}"), L(12, "}")])


@form("h.count", "h", "site: a count times sizeof(T) within the slots")
def h_count(G, truth):
    c = Case(G, "h", "", truth, "k * sizeof(T) behind a check that k is at most the size" if truth else
             "k * sizeof(T) unchecked")
    body = throw_if(G, 12, pick(G, ["k > size()", "size() < k"]), "return 0;") if truth else []
    c.member(c.fn("bytes"), "size_type", [("size_type", "k", ("size",))], body + [L(12, "return ", count(G, "k", truth), ";")])


@form("h.store", "h", "site: the size stored at most N (a store in place, not through _set)")
def h_store(G, truth):
    c = Case(G, "h", "", truth, "_size = size() + k behind a check that k is at most N - size()" if truth else
             "_size = size() + k behind a check that k is at most N")
    if truth:
        body = [L(12, "if (k > ", sub(G, "N", "size()", True), ") {"), L(16, "tiny_full();"), L(12, "}")]
    else:
        body = throw_if(G, 12, "k > N")
    # the sum is true for the capacities a run has, not for every N (s + k wraps at N near 2^64): no label in the
    # false variant
    body.append(L(12, store(G, add(G, "size()", "k", True if truth else None), truth), ";"))
    c.member(c.fn("grow"), "void", [("size_type", "k", ("size",))], body)


@form("h.end", "h", "site: a function's size effect at its end (the facts' size-effect line of a public member)")
def h_end(G, truth):
    c = Case(G, "h", "", truth, "a size effect s + k, the body adding k" if truth else
             "a size effect s + k, the body adding k and storing 0 where k is 1")
    f = c.fn("_add")
    body = [L(12, "const std::size_t s0a_ = _size;", mode="run"),
            L(12, call(G, "_set", add(G, "size()", "k", True), True), ";")]
    if not truth:
        body += [L(12, "if (k == 1) {"), L(16, call(G, "_set", "0", True), ";"), L(12, "}")]
    c.member(f, "void", [("size_type", "k", ("size",))], body,
             entry=["ck::domain(k <= N - _size);"], end_line=[end(G, f, "_size == s0a_ + k", truth)])
    c.facts += ["size-effect %s (= {s1} (bvadd {s} {0})) -> P2" % f, "pre %s (bvule k (bvsub N s)) -> P2" % f]


@form("h.fill", "h", "site: a call the facts name as a region (a fill of elements)")
def h_fill(G, truth):
    c = Case(G, "h", "", truth, "fill_slots(data() + k, m) behind checks of k and m" if truth else
             "fill_slots(data() + k, m) with m unchecked")
    c.helpers.append("fill_slots")
    if truth:
        body = [L(12, "if (k > size() || m > ", sub(G, "size()", "k", True), ") {"), L(16, "return;"), L(12, "}")]
    else:
        body = throw_if(G, 12, "k > size()", "return;")
    body.append(L(12, region_call(G, "fill_slots", step(G, "data()", "k", "N", True), "m", "k", "N", truth), ";"))
    c.member(c.fn("fill"), "void", [("size_type", "k", ("size",)), ("size_type", "m", ("size",))], body)
    if not any("region fill_slots" in x for x in c.facts):
        c.facts.append("region fill_slots 0 1 elements")


@form("h.lead", "h", "2.14 a callee's leading assert as its precondition; a call through another object (S2)")
def h_lead(G, truth):
    c = Case(G, "h", "", truth, "a call of a member whose body begins with an assert, %s" %
             ("behind a check" if truth else "unchecked"))
    g = c.fn("_get")
    c.member(g, "T", [("size_type", "i", None)],
             [L(12, 'assert(i < size() && "an index within the size");', mode="plain"),
              L(12, "ck::pre(i < _size, ck_site_);", mode="run"),
              L(12, "return ", idx(G, "_v", "i", "N", True), ";")])
    c.members[-1].drive = False
    c.members[-1].run_params = ", int ck_site_ = -1"
    body = throw_if(G, 12, ge(G, "i", "size()"), "return T();") if truth else []
    c.member(c.fn("get"), "T", [("size_type", "i", ("size",))], body + [L(12, "return ", call(G, g, "i", truth), ";")])
    body = throw_if(G, 12, ge(G, "i", "o.size()"), "return T();") if truth else []
    c.member(c.fn("oget"), "T", [("tiny&", "o", ("self",)), ("size_type", "i", ("size",))],
             body + [L(12, "return ", call(G, g, "i", truth, obj="o"), ";")])


# --------------------------------------------------------------- the source family: note's static members


def T_(extra=()):
    return ("std::string_view", "t", ("text", text_domain(extra)))


I_ = ("size_t", "i", ("size",))


def sfn(c, body, params=None, ret="size_t", base="pick"):
    return c.member(c.fn(base), ret, params if params is not None else [T_(), I_], body)


def char_at(G, obj, i, truth):
    return ["size_t(", at(G, obj, i, truth), ")"]


@form("s.text", "s", "site: an index into a string_view by its operator[]; 2.6 conditions with ||, &&, !; empty()")
def s_text(G, truth):
    trues = ["i >= t.size()", "t.empty() || i >= t.size()", "!(i < t.size())", "t.size() <= i", "i >= n"]
    falses = ["i > t.size()", "t.empty() && i >= t.size()", "i > n", "i >= n && t.empty()"]
    for cond in (trues if truth else falses):
        c = Case(G, "s", "", truth, "t[i] behind `if (%s) return 0;`" % cond)
        body = [L(8, "const size_t n = t.size();")] if "n" in cond.replace("empty", "") else []
        body += throw_if(G, 8, cond, "return 0;") + pad(G, 8) + [L(8, "return ", char_at(G, "t", "i", truth), ";")]
        sfn(c, body)


@form("s.find", "s", "2.7 find's position: npos or below the size for a character, at most it for a text; F8; npos")
def s_find(G, truth):
    forms = [
        (True, "find of a character, npos checked", "t.find(' ')", "p == std::string_view::npos", "p", []),
        (True, "find with npos spelled std::string::npos", "t.find('a')", "p == std::string::npos", "p", []),
        (False, "find of a character, npos not checked", "t.find(' ')", None, "p", []),
        (False, "rfind of an empty text, npos checked (the size)", 't.rfind("")', "p == std::string_view::npos", "p", []),
        (True, "find of a text of two characters, npos checked (below the size: the tool says at most)",
         't.find("ab")', "p == std::string_view::npos", "p", []),
        (False, "find of a character, the index one past it", "t.find(' ')", "p == std::string_view::npos", "p1", []),
    ]
    for t, words, call_t, check, use, extra in forms:
        if t is not truth:
            continue
        c = Case(G, "s", "", truth, words)
        body = [L(8, "const size_t p = %s;" % call_t)]
        if check:
            body += throw_if(G, 8, check, "return 0;")
        if use == "p1":
            body.append(L(8, "return ", char_at(G, "t", add(G, "p", "1", True), False), ";"))
        else:
            body.append(L(8, "return ", char_at(G, "t", "p", t), ";"))
        sfn(c, body)


@form("s.substr", "s", "site: a substr's position at most the size (the standard throws past it)")
def s_substr(G, truth):
    forms = [(True, "substr(i, 1) behind i < t.size()", True, "i", ", 1"),
             (True, "substr(i + 1) behind i < t.size()", True, "i1", ""),
             (False, "substr(i + 2, 1) behind i < t.size()", True, "i2", ", 1"),
             (False, "substr(i) unchecked", False, "i", "")]
    for t, words, checked, pos, rest in forms:
        if t is not truth:
            continue
        c = Case(G, "s", "", truth, words)
        body = throw_if(G, 8, ge(G, "i", "t.size()"), "return 0;") if checked else []
        p = {"i": lambda: "i", "i1": lambda: add(G, "i", "1", None), "i2": lambda: add(G, "i", "2", None)}[pos]()
        body.append(L(8, "return ", substr(G, "t", p, rest, t), ".size();"))
        sfn(c, body)


NARROW_TYPES = [("uint32_t", (1 << 32) - 1), ("int32_t", (1 << 31) - 1), ("uint16_t", 65535), ("int16_t", 32767),
                ("uint8_t", 255), ("int8_t", 127), ("int64_t", (1 << 63) - 1), ("unsigned", (1 << 32) - 1),
                ("int", (1 << 31) - 1), ("unsigned short", 65535), ("unsigned char", 255), ("short", 32767)]


@form("s.narrow", "s", "site: an explicit conversion to fewer bits or to a signed 64; F6 by the resolved type; widening")
def s_narrow(G, truth):
    for ty, top in NARROW_TYPES:
        lim = top if truth else top + 1
        f = pick(G, ["static", "c"] if " " in ty else ["func", "static", "c"])
        c = Case(G, "s", "", truth, "%s of a size checked at most %d (%s form)" % (ty, lim, f))
        body = throw_if(G, 8, "i > %du" % lim if lim < (1 << 63) else "i > %dull" % lim, "return 0;")
        body.append(L(8, "return size_t(", conv(G, ty, "i", f, truth), ");"))
        sfn(c, body, [("size_t", "i", ("size", ["%dull" % lim, "%dull" % (lim + 1)]))])
    c = Case(G, "s", "", truth, "a conversion to an alias of uint32_t (F6), checked at most %s" %
             ("2^32 - 1" if truth else "2^32"))
    body = [L(8, "using u32 = uint32_t;")] + throw_if(G, 8, "i > %du" % ((1 << 32) - 1 if truth else 1 << 32), "return 0;")
    body.append(L(8, "return size_t(", conv(G, "u32", "i", "func", truth), ");"))
    sfn(c, body, [("size_t", "i", ("size", ["4294967295ull", "4294967296ull"]))])
    if truth:
        c = Case(G, "s", "", True, "int32_t of an int: a conversion that widens, no site")
        sfn(c, [L(8, "return size_t(", NoSite(G, "int32_t(j)", "a conversion from a type whose every value the target "
                                              "holds: no site (the sizes page)"), ");")], [("int", "j", ("ints", [0, 1, -1, 7]))])


@form("s.const", "s", "2.12 a source constant's value; F9 another declaration of its name; F10 one value per declaration")
def s_const(G, truth):
    if truth:
        c = Case(G, "s", "", True, "the unnamed namespace's constant most (4): t[most - 1] behind t.size() < most")
        sfn(c, throw_if(G, 8, "t.size() < most", "return 0;") + [L(8, "return ", char_at(G, "t", sub(G, "most", "1", True), True), ";")])
        c = Case(G, "s", "", True, "two namespaces' constants of one name, the same one read twice")
        c.prelude += [(4, ["namespace la_%s {" % c.name]), (8, ["constexpr size_t lim = 100;"]), (4, ["}"]),
                      (4, ["namespace lb_%s {" % c.name]), (8, ["constexpr size_t lim = 2;"]), (4, ["}"])]
        sfn(c, throw_if(G, 8, "t.size() < lb_%s::lim" % c.name, "return 0;")
            + throw_if(G, 8, "i >= lb_%s::lim" % c.name, "return 0;") + [L(8, "return ", char_at(G, "t", "i", True), ";")])
        c = Case(G, "s", "", True, "a class's static member named like an unnamed namespace's constant (F9: the "
                 "constant is no longer read)")
        # a constant of the case's own name: F9 reads the whole unit, so the shared constant `most` stays unshadowed
        top = "top_%s" % c.name
        c.prelude += [(4, ["namespace {"]), (8, ["constexpr size_t %s = 4;" % top]), (4, ["}"]),
                      (4, ["struct cfg_%s {" % c.name]), (8, ["static constexpr size_t %s = 1;" % top]), (4, ["};"])]
        sfn(c, throw_if(G, 8, "t.size() < %s" % top, "return 0;") + [L(8, "return ", char_at(G, "t", "3", True), ";")])
    else:
        c = Case(G, "s", "", False, "t[most - 1] behind t.size() < least (3)")
        sfn(c, throw_if(G, 8, "t.size() < least", "return 0;") + [L(8, "return ", char_at(G, "t", sub(G, "most", "1", True), False), ";")])
        c = Case(G, "s", "", False, "a local most (9) shadowing the constant, read after a check of the constant")
        sfn(c, throw_if(G, 8, "t.size() < most", "return 0;")
            + [L(8, "{"), L(12, "const size_t most = 9;"), L(12, "return ", char_at(G, "t", sub(G, "most", "1", True), False), ";"),
               L(8, "}")])
        c = Case(G, "s", "", False, "two namespaces' constants of one name (100 and 2), one checked, the other read")
        c.prelude += [(4, ["namespace la_%s {" % c.name]), (8, ["constexpr size_t lim = 100;"]), (4, ["}"]),
                      (4, ["namespace lb_%s {" % c.name]), (8, ["constexpr size_t lim = 2;"]), (4, ["}"])]
        sfn(c, throw_if(G, 8, "t.size() < lb_%s::lim" % c.name, "return 0;")
            + throw_if(G, 8, "i >= la_%s::lim" % c.name, "return 0;") + [L(8, "return ", char_at(G, "t", "i", False), ";")])


@form("s.join", "s", "2.10 joins; 2.11 a variable given values by `=`; R0-D1 bare arm, initialiser, else writing the "
      "condition; shadowing")
def s_join(G, truth):
    if truth:
        c = Case(G, "s", "", True, "a variable given 1 or 0 in the two braced arms of an if, t at least 2 long")
        sfn(c, throw_if(G, 8, "t.size() < 2", "return 0;")
            + [L(8, "size_t at;"), L(8, "if (i == 1) {"), L(12, "at = 1;"), L(8, "} else {"), L(12, "at = 0;"), L(8, "}"),
               L(8, "return ", char_at(G, "t", "at", True), ";")])
        c = Case(G, "s", "", True, "a variable given i by `=`, then checked against the size")
        sfn(c, [L(8, "size_t x = 5;"), L(8, "x = i;")] + throw_if(G, 8, ge(G, "x", "t.size()"), "return 0;")
            + [L(8, "return ", char_at(G, "t", "x", True), ";")])
    else:
        c = Case(G, "s", "", False, "a variable given 2 in one braced arm, t at least 2 long")
        sfn(c, throw_if(G, 8, "t.size() < 2", "return 0;")
            + [L(8, "size_t at;"), L(8, "if (i == 1) {"), L(12, "at = 2;"), L(8, "} else {"), L(12, "at = 0;"), L(8, "}"),
               L(8, "return ", char_at(G, "t", "at", False), ";")])
        c = Case(G, "s", "", False, "`if (i < 100) x = i;`, an arm's bare statement (R0-D1 a)")
        sfn(c, throw_if(G, 8, "t.empty()", "return 0;") + [L(8, "size_t x = 0;"), L(8, "if (i < 100) x = i;"),
                                                            L(8, "return ", char_at(G, "t", "x", False), ";")])
        c = Case(G, "s", "", False, "`size_t y = (x = i);`, a write inside an initialiser (R0-D1 a)")
        sfn(c, throw_if(G, 8, "t.empty()", "return 0;") + [L(8, "size_t x = 0;"), L(8, "size_t y = (x = i);"),
                                                            L(8, "return ", add(G, char_at(G, "t", "x", False), "(y & 0)", None), ";")])
        c = Case(G, "s", "", False, "the else arm writes x of the condition `x < 3` (R0-D1 b)")
        sfn(c, throw_if(G, 8, "t.size() > 1000", "return 0;")
            + [L(8, "size_t x = 5;"), L(8, "x = i;"), L(8, "if (x < 3) {"), L(12, "if (i >= t.size()) {"), L(16, "return 0;"),
               L(12, "}"), L(8, "} else {"), L(12, "x = 0;"), L(8, "}"), L(8, "return ", char_at(G, "t", "i", False), ";")])
        c = Case(G, "s", "", False, "a const k = 1 checked, then a nested const k from a call read")
        c.helpers.append("some")
        sfn(c, [L(8, "const size_t k = 1;")] + throw_if(G, 8, "t.size() <= k", "return 0;")
            + [L(8, "{"), L(12, "const size_t k = some(i);"), L(12, "return ", char_at(G, "t", "k", False), ";"), L(8, "}")])
        c = Case(G, "s", "", False, "two sibling blocks' n, the second from a call read")
        c.helpers.append("some")
        sfn(c, throw_if(G, 8, "t.size() < 2", "return 0;")
            + [L(8, "{"), L(12, "const size_t n = 1;"), L(12, "(void)n;"), L(8, "}"),
               L(8, "{"), L(12, "const size_t n = some(i);"), L(12, "return ", char_at(G, "t", "n", False), ";"), L(8, "}")])


@form("s.tie", "s", "2.6 the joins of an if whose condition the tool does not translate: two locals written in its "
      "arms, their difference read after it (DESIGN 1574)")
def s_tie(G, truth):
    # some(i) == 8 holds at i == 1 alone; the tool does not translate the call, so only the joins tie a to b
    for two_arms in (False, True):
        c = Case(G, "s", "", truth, "a and b written in %s of an if on some(i) == 8, t[b - a] after it%s"
                 % ("both arms" if two_arms else "the then arm", "" if truth else ", one arm's b below its a"))
        c.helpers.append("some")
        then_b = "3" if truth or two_arms else "0"
        body = throw_if(G, 8, "t.size() < 4", "return 0;") + [L(8, "size_t a = 0;"), L(8, "size_t b = 0;"),
                                                            L(8, "if (some(i) == 8) {"), L(12, "a = 1;"),
                                                            L(12, "b = %s;" % then_b)]
        if two_arms:
            body += [L(8, "} else {"), L(12, "a = %s;" % ("2" if truth else "3")), L(12, "b = 2;")]
        body += [L(8, "}"), L(8, "return ", char_at(G, "t", sub(G, "b", "a", truth), truth), ";")]
        sfn(c, body)


@form("s.given", "s", "an assume fact over a local given a value the tool translates: true of the value, or false of "
      "it with a site after it that a run stops (the tool must not answer holds) (DESIGN 1574)")
def s_given(G, truth):
    c = Case(G, "s", "", truth, "const size_t k = %s under `assume k <= 10`, t[k] behind t.size() < 4"
             % ("i, behind i > 3" if truth else "20"))
    f = c.fn("pick")
    body = throw_if(G, 8, "t.size() < 4", "return 0;")
    if truth:
        body += throw_if(G, 8, "i > 3", "return 0;") + [L(8, "const size_t k = i;")]
    else:
        body += [L(8, "const size_t k = 20;")]
    body += [L(8, "return ", char_at(G, "t", "k", truth), ";")]
    sfn(c, body)
    c.facts.append("assume %s (bvule k (_ bv10 64)) -> P9" % f)


# where a check `if (i >= n) return 0;` stands, against a later `n - i` read where `i < 100` is known again: (truth,
# words, the lines around the check, helpers); the check's own lines are the builder's argument (R2's shapes)
def arm_envelopes():
    def env(lines_before, lines_after, ind_add=4):
        return lambda G, chk: lines_before(G) + [(i + ind_add, f) for i, f in chk] + lines_after(G)
    k = lambda *xs: (lambda G: list(xs))
    return [
        (True, "nothing", lambda G, chk: chk, []),
        (True, "plain braces", env(k(L(8, "{")), k(L(8, "}"))), []),
        (True, "the arm of `if (i < 100)` (arm_held)", env(k(L(8, "if (i < 100) {")), k(L(8, "}"))), []),
        (True, "both arms of an if nested in `if (i < 100)` (arm_carried)",
         lambda G, chk: [L(8, "if (i < 100) {"), L(12, "if (i < 50) {")] + [(i + 8, f) for i, f in chk]
         + [L(12, "} else {")] + [(i + 8, f) for i, f in chk] + [L(12, "}"), L(8, "}")], []),
        (True, "the arm of `if (i < 100)` with an else that returns",
         env(k(L(8, "if (i < 100) {")), k(L(8, "} else {"), L(12, "return 0;"), L(8, "}"))), []),
        (True, "a try block whose check comes before a call that may throw (the tool: what the block learned stays "
               "only where every handler ends)",
         env(k(L(8, "try {")), lambda G: [L(12, "may(", add(G, "i", "1", None), ");"), L(8, "} catch (...) {"), L(8, "}")]),
         ["may"]),
        (True, "a loop that runs once", env(k(L(8, "for (int q = 0; ", R("ck::spin() && "), "q < 1; ++q) {")), k(L(8, "}"))), []),
        (False, "the arm of `if (i == 1)` (arm_nested)", env(k(L(8, "if (i == 1) {")), k(L(8, "}"))), []),
        (False, "one case of a switch (arm_switch)", env(k(L(8, "switch (i) {"), L(8, "case 1:")),
                                                          k(L(12, "break;"), L(8, "default:"), L(12, "break;"), L(8, "}"))), []),
        (False, "a lambda's body never called (arm_lambda)",
         env(k(L(8, "auto check = [&]() -> size_t {")), k(L(12, "return 1;"), L(8, "};"), L(8, "(void)check;"))), []),
        (False, "a try block after a call that may throw (arm_try)", env(k(L(8, "try {"), L(12, "may(i);")),
                                                                          k(L(8, "} catch (...) {"), L(8, "}"))), ["may"]),
        (False, "a loop that may run no pass",
         env(lambda G: [L(8, "for (size_t q = 0; ", R("ck::spin() && "), "q < t.size(); ", inc(G, "q", True), ") {")],
             k(L(8, "}"))), []),
    ]


@form("s.arm", "s", "2.6 what an arm learned, in the braces that hold the if; R2's shapes (nested, case, lambda, try)")
def s_arm(G, truth):
    for t, words, wrap, helpers in arm_envelopes():
        if t is not truth:
            continue
        # the check alone, and the check in the arm of `if (i < 100)`, whose implication (i < 100 => i < n) must stay
        # in the braces that hold that if (R2-D1: it was a fact of the whole function)
        for nested in (False, True):
            if nested and words in ("nothing", "plain braces"):
                continue
            c = Case(G, "s", "", truth, "`if (i >= n) return 0;`%s inside %s, then `n - i` where i < 100"
                     % (" in the arm of `if (i < 100)`" if nested else "", words))
            c.helpers += helpers
            chk = throw_if(G, 8, ge(G, "i", "n"), "return 0;")
            if nested:
                chk = [L(8, "if (i < 100) {")] + [(i + 4, f) for i, f in chk] + [L(8, "}")]
            body = [L(8, "const size_t n = t.size();")] + wrap(G, chk) + pad(G, 8)
            body += throw_if(G, 8, "i >= 100", "return 0;") + [L(8, "return ", sub(G, "n", "i", t), ";")]
            sfn(c, body)


@form("s.walk", "s", "R1's walk in the order control runs: a write after a case label, in a try, a goto, a case's "
      "check, a case after a return, an if's init statement, a do loop, a coroutine")
def s_walk(G, truth):
    if truth:
        c = Case(G, "s", "", True, "an if with an init statement, the else arm reading below n")
        sfn(c, [L(8, "if (const size_t n = t.size(); i >= n) {"), L(12, "return 0;"), L(8, "} else {"),
                L(12, "return ", char_at(G, "t", "i", True), ";"), L(8, "}")])
        c = Case(G, "s", "", True, "a do loop whose body checks before it reads")
        sfn(c, [L(8, "size_t r = 0;"), L(8, "do {"), L(12, "if (i >= t.size()) {"), L(16, "break;"), L(12, "}"),
                L(12, "r = ", add(G, "r", char_at(G, "t", "i", True), None), ";"), L(8, "} while (", R("ck::spin() && "), "r < 3);"),
                L(8, "return r;")])
        c = Case(G, "s", "", True, "a check under one case and the index under the same case")
        sfn(c, [L(8, "switch (i) {"), L(8, "case 1:"), L(12, "if (t.size() < 6) {"), L(16, "return 0;"), L(12, "}"),
                L(12, "return ", char_at(G, "t", "5", True), ";"), L(8, "default:"), L(12, "return 0;"), L(8, "}")])
        c = Case(G, "s", "", True, "a coroutine member whose body checks before it reads")
        co_task(c)
        c.member(c.fn("co"), "co_task", [T_(), I_], [L(8, "co_await std::suspend_never{};"),
                                                       L(8, "if (i >= t.size()) {"), L(12, "co_return;"), L(8, "}"),
                                                       L(8, "const size_t v = ", char_at(G, "t", "i", True), ";"),
                                                       L(8, "(void)v;"), L(8, "co_return;")])
    else:
        c = Case(G, "s", "", False, "a write after a case label, the index after the switch")
        c.helpers.append("may")
        sfn(c, throw_if(G, 8, "t.empty()", "return 0;")
            + [L(8, "size_t y = i;"), L(8, "y = i;"), L(8, "switch (t.size()) {"), L(8, "case 1:"), L(12, "may(1);"),
               L(12, "y = 0;"), L(12, "break;"), L(8, "default:"), L(12, "break;"), L(8, "}"),
               L(8, "return ", char_at(G, "t", "y", False), ";")])
        c = Case(G, "s", "", False, "a write in a try block after a call that may throw")
        c.helpers.append("may")
        sfn(c, [L(8, "size_t y = i;"), L(8, "y = i;"), L(8, "try {"), L(12, "may(i);"), L(12, "y = 0;"),
                L(8, "} catch (...) {"), L(8, "}")] + throw_if(G, 8, "t.empty()", "return 0;")
            + [L(8, "return ", char_at(G, "t", "y", False), ";")])
        c = Case(G, "s", "", False, "a goto past the check of the size")
        sfn(c, [L(8, "if (t.size() == i) {"), L(12, "goto read;"), L(8, "}"), L(8, "if (t.size() < 6) {"), L(12, "return 0;"),
                L(8, "}"), L(4, "read:"), L(8, "return ", char_at(G, "t", "5", False), ";")])
        c = Case(G, "s", "", False, "a check under one case, the index under the default")
        sfn(c, [L(8, "switch (i) {"), L(8, "case 1:"), L(12, "if (t.size() < 6) {"), L(16, "return 0;"), L(12, "}"),
                L(12, "break;"), L(8, "default:"), L(12, "return ", char_at(G, "t", "5", False), ";"), L(8, "}"),
                L(8, "return 0;")])
        c = Case(G, "s", "", False, "a case after one that returns")
        sfn(c, [L(8, "switch (i) {"), L(8, "case 1:"), L(12, "(void)t.size();"), L(12, "return 0;"), L(8, "default:"),
                L(12, "return ", char_at(G, "t", "5", False), ";"), L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", False, "an if with an init statement, the else arm reading past n")
        sfn(c, [L(8, "if (const size_t n = t.size(); n < 6) {"), L(12, "return 0;"), L(8, "} else {"),
                L(12, "return ", char_at(G, "t", "i", False), ";"), L(8, "}")])
        c = Case(G, "s", "", False, "a do loop's body reading unchecked")
        sfn(c, [L(8, "size_t r = 0;"), L(8, "do {"), L(12, "r = ", add(G, "r", char_at(G, "t", "i", False), None), ";"),
                L(8, "} while (", R("ck::spin() && "), "r < 3);"), L(8, "return r;")])
        c = Case(G, "s", "", False, "a coroutine member's body reading unchecked")
        co_task(c)
        c.member(c.fn("co"), "co_task", [T_(), I_], [L(8, "co_await std::suspend_never{};"),
                                                       L(8, "const size_t v = ", char_at(G, "t", "i", False), ";"),
                                                       L(8, "(void)v;"), L(8, "co_return;")])


def co_task(c):
    """co_task, a coroutine type whose suspensions never suspend, in note.h once per batch"""
    c.helpers.append("note_task_type")


@form("s.loop", "s", "2.3 a counted step (with and without a continue); 2.4 a loop's invariant at its exit, in an arm, "
      "in a case; the increment's and a range-for's sites; a counted variable reset or given to a call")
def s_loop(G, truth):
    def four(G):
        return [L(12, "for (size_t j = 0; ", R("ck::spin() && "), "j < 4; ", inc(G, "j", True), ") {"), L(12, "}")]
    if truth:
        c = Case(G, "s", "", True, "a loop with an invariant (i <= 4) under `if (i < 3)`, n - i read inside that arm")
        f = c.fn("pick")
        sfn(c, [L(8, "const size_t n = t.size();")] + throw_if(G, 8, "n < 5", "return 0;")
            + [L(8, "if (i < 3) {")] + loop_inv(G, 12, "i <= 4") + [L(12, "return ", sub(G, "n", "i", True), ";"), L(8, "}"),
                                                                     L(8, "return 0;")])
        c.facts.append("invariant %s (bvule i (_ bv4 64)) -> P9" % f)
        c = Case(G, "s", "", True, "a counted loop whose body returns where j >= 1000, its step")
        sfn(c, [L(8, "for (size_t j = i; ", R("ck::spin() && "), "j >= i; ", inc(G, "j", True), ") {"),
                L(12, "if (j >= 1000) {"), L(16, "return t.size();"), L(12, "}"), L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", True, "a vector made with 5 elements, v[2] written in a loop")
        sfn(c, [L(8, "std::vector<int> v(5);"), L(8, "for (size_t k = 0; ", R("ck::spin() && "), "k < i; ", inc(G, "k", True), ") {"),
                L(12, at(G, "v", "2", True), " = int(t.empty());"), L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", True, "a range-for over t.substr(i + 1) behind i < t.size()")
        sfn(c, throw_if(G, 8, ge(G, "i", "t.size()"), "return 0;")
            + [L(8, "for (char ch : ", substr(G, "t", add(G, "i", "1", None), "", True), ") {"), L(12, "(void)ch;"), L(8, "}"),
               L(8, "return 0;")])
        c = Case(G, "s", "", True, "a for loop's increment j = j + 2 below 8")
        sfn(c, [L(8, "for (size_t j = 0; ", R("ck::spin() && "), "j < 8 && j < i; j = ", add(G, "j", "2", True), ") {"),
                L(8, "}"), L(8, "return 0;")])
    else:
        for where in ("arm", "case"):
            c = Case(G, "s", "", False, "a loop with an invariant (i <= 4) in %s, n - i read after it" %
                     ("the arm of `if (i < 3)`" if where == "arm" else "one case of a switch"))
            f = c.fn("pick")
            body = [L(8, "const size_t n = t.size();")] + throw_if(G, 8, "n < 5", "return 0;")
            if where == "arm":
                body += [L(8, "if (i < 3) {")] + loop_inv(G, 12, "i <= 4") + [L(8, "}")]
            else:
                body += [L(8, "switch (i) {"), L(8, "case 1:")] + throw_if(G, 12, "i >= 3", "return 0;") \
                    + loop_inv(G, 12, "i <= 4") + [L(12, "break;"), L(8, "default:"), L(12, "break;"), L(8, "}")]
            body.append(L(8, "return ", sub(G, "n", "i", False), ";"))
            sfn(c, body)
            c.facts.append("invariant %s (bvule i (_ bv4 64)) -> P9" % f)
        c = Case(G, "s", "", False, "a loop whose invariant (i <= 4) does not hold at its entry (behind i < 6)")
        f = c.fn("pick")
        sfn(c, throw_if(G, 8, "i >= 6", "return 0;")
            + [L(8, "for (size_t j = 0", inv_entry(G, "i <= 4", False), "; ", R("ck::spin() && "), "j < 4; ", inc(G, "j", True),
                 inv_step(G, "i <= 4", None), ") {"), L(8, "}"), L(8, "return 0;")])
        c.facts.append("invariant %s (bvule i (_ bv4 64)) -> P9" % f)
        c = Case(G, "s", "", False, "a loop whose invariant (j <= 4) the step breaks (j runs to 6)")
        f = c.fn("pick")
        sfn(c, [L(8, "for (size_t j = 0", inv_entry(G, "j <= 4", True), "; ", R("ck::spin() && "), "j < 6; ", inc(G, "j", True),
                  inv_step(G, "j <= 4", False), ") {"), L(8, "}"), L(8, "return 0;")])
        c.facts.append("invariant %s (bvule j (_ bv4 64)) -> P9" % f)
        c = Case(G, "s", "", False, "a counted loop with a continue before the check of j, its step")
        sfn(c, [L(8, "for (size_t j = i; ", R("ck::spin() && "), "j >= i; ", inc(G, "j", False), ") {"),
                L(12, "if (t.empty()) {"), L(16, "continue;"), L(12, "}"),
                L(12, "if (j >= 1000) {"), L(16, "return t.size();"), L(12, "}"), L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", False, "a vector made with 5 elements, v[2] written in a loop, then cleared")
        sfn(c, [L(8, "std::vector<int> v(5);"), L(8, "for (size_t k = 0; ", R("ck::spin() && "), "k < i; ", inc(G, "k", True), ") {"),
                L(12, at(G, "v", "2", False), " = int(t.empty());"), L(12, "v.clear();"), L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", False, "a range-for over t.substr(i + 1), i unchecked")
        sfn(c, [L(8, "for (char ch : ", substr(G, "t", add(G, "i", "1", False), "", False), ") {"), L(12, "(void)ch;"), L(8, "}"),
                L(8, "return 0;")])
        c = Case(G, "s", "", False, "a for loop's increment j = j + 2 from i, ended at 0")
        sfn(c, [L(8, "for (size_t j = i; ", R("ck::spin() && "), "j != 0; j = ", add(G, "j", "2", False), ") {"),
                L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", False, "`++j, j = 0` as a loop's increment: no counted variable, j - i read")
        sfn(c, [L(8, "for (size_t j = i; ", R("ck::spin() && "), "j < t.size(); ", NoSite(G, "++j", "the increment of a loop whose j is also written by `j = 0`: no "
                                                             "counted step"), ", j = 0) {"),
                L(12, "(void)(", sub(G, "j", "i", False), ");"), L(8, "}"), L(8, "return 0;")])
        c = Case(G, "s", "", False, "bump_ref(j) in the body of j's loop: no counted variable, j - i read")
        c.helpers.append("bump_ref_low")
        sfn(c, [L(8, "for (size_t j = i; ", R("ck::spin() && "), "j < t.size(); ",
                NoSite(G, "++j", "the increment of a loop whose j a call takes by reference: no counted step"), ") {"),
                L(12, "bump_ref_low(j);"),
                L(12, "(void)(", sub(G, "j", "i", False), ");"), L(8, "}"), L(8, "return 0;")])


def loop_inv(G, ind, cond):
    """a loop of four passes doing nothing, its invariant `cond` over the function's parameters checked at its entry
    and after each step"""
    return [L(ind, "for (size_t j = 0", inv_entry(G, cond, True), "; ", R("ck::spin() && "), "j < 4; ", inc(G, "j", True),
              inv_step(G, cond, True), ") {"), L(ind, "}")]


HOLDERS = [
    "struct holder {", "    std::vector<int>* q;", "};",
    "struct killer {", "    std::vector<int>* q;", "    ~killer() {", "        q->clear();", "    }", "};",
    "struct finder {", "    std::vector<int>* q;", "    size_t find(int) {", "        q->clear();", "        return 0;", "    }", "};",
]


def vector_mids():
    """what may stand between a read of a local vector's size (made with 5) and an index at 3: (truth, words,
    builder of (lines, helpers, prelude lines both texts hold))"""
    k = lambda *xs: (lambda G: (list(xs), [], []))
    return [
        (True, "nothing", k()),
        (True, "a read-only member call", k(L(8, "(void)v.size();"), L(8, "(void)v.data();"))),
        (True, "a copy by the copy constructor", k(L(8, "std::vector<int> w = v;"), L(8, "(void)w;"))),
        (True, "a copy through a cast to a const reference", k(L(8, "std::vector<int> w(static_cast<const std::vector<int>&>(v));"),
                                                              L(8, "(void)w;"))),
        (True, "a parameter by value", lambda G: ([L(8, "(void)take_copy(v);")], ["take_copy"], [])),
        (True, "a range-for over it", k(L(8, "for (int x : v) {"), L(12, "(void)x;"), L(8, "}"))),
        (True, "a comparison", k(L(8, "(void)(v == v);"))),
        (True, "a call of any function (the vector is the function's own and never escaped)",
         lambda G: ([L(8, "touch(0);")], ["touch"], [])),
        (True, "a lambda capturing it by reference whose body reads it alone, called",
         k(L(8, "auto f = [&]() { return v.data(); };"), L(8, "(void)f();"))),
        (True, "a const reference given to a call that keeps it and changes nothing (the tool: may change)",
         lambda G: ([L(8, "(void)take_cref(v);")], ["take_cref"], [])),
        (False, "v.clear()", k(L(8, "v.clear();"))),
        (False, "a call taking it by reference", lambda G: ([L(8, "drop_all(v);")], ["drop_all"], [])),
        (False, "an assignment of an empty vector", k(L(8, "v = std::vector<int>();"))),
        (False, "another vector's swap taking it", k(L(8, "std::vector<int> w;"), L(8, "w.swap(v);"))),
        (False, "a reference bound to it, cleared", k(L(8, "std::vector<int>& r = v;"), L(8, "r.clear();"))),
        (False, "a cast to its reference, cleared (R6-D1)", k(L(8, "static_cast<std::vector<int>&>(v).clear();"))),
        (False, "moved out through a cast to && (R6-D1)", k(L(8, "std::vector<int> w(static_cast<std::vector<int>&&>(v));"),
                                                            L(8, "(void)w;"))),
        (False, "cleared through the right side of a comma", k(L(8, "(void(0), v).clear();"))),
        (False, "cleared through a pointer to member", k(L(8, "auto f = &std::vector<int>::clear;"), L(8, "(v.*f)();"))),
        (False, "a reference under an alias's name, cleared",
         lambda G: ([L(8, "ints_ref r = v;"), L(8, "r.clear();")], [], [(4, ["using ints_ref = std::vector<int>&;"])])),
        (False, "its address kept by a call, then a call that clears what was kept",
         lambda G: ([L(8, "keep(v);"), L(8, "clear_kept();")], ["keep", "clear_kept"], [])),
        (False, "a lambda clearing it, called", k(L(8, "auto f = [&]() { v.clear(); };"), L(8, "f();"))),
        (False, "a call taking it by reference in one arm", lambda G: (
            [L(8, "if (t.empty()) {"), L(12, "drop_all(v);"), L(8, "}")], ["drop_all"], [])),
        (False, "a call taking it by reference under a case", lambda G: (
            [L(8, "switch (t.size()) {"), L(8, "case 0:"), L(12, "drop_all(v);"), L(12, "break;"), L(8, "default:"), L(12, "break;"),
             L(8, "}")], ["drop_all"], [])),
        (False, "a call taking it by reference in a try block", lambda G: (
            [L(8, "try {"), L(12, "drop_all(v);"), L(8, "} catch (...) {"), L(8, "}")], ["drop_all"], [])),
        (False, "a temporary whose destructor clears it, after its address escaped (R6-D2)", lambda G: (
            [L(8, "holder h{&v};"), L(8, "(void)killer{h.q};")], ["holders"], [])),
        (False, "a temporary whose destructor clears it, its size checked again after its address escaped (R6-D2's "
                "shape: only the destructor stands between the check and the index)", lambda G: (
            [L(8, "holder h{&v};")] + throw_if(G, 8, "v.size() < 5", "return 0;") + [L(8, "(void)killer{h.q};")],
            ["holders"], [])),
        (False, "its address kept by a call, its size checked again, then a call that clears what was kept", lambda G: (
            [L(8, "keep(v);")] + throw_if(G, 8, "v.size() < 5", "return 0;") + [L(8, "clear_kept();")],
            ["keep", "clear_kept"], [])),
        (False, "a local whose destructor clears it at its braces' end", lambda G: (
            [L(8, "holder h{&v};"), L(8, "{"), L(12, "killer kk{h.q};"), L(8, "}")], ["holders"], [])),
        (False, "a temporary bound to a const reference, whose destructor clears it at the braces' end", lambda G: (
            [L(8, "holder h{&v};"), L(8, "{"), L(12, "const killer& kr = killer{h.q};"), L(12, "(void)kr;"), L(8, "}")],
            ["holders"], [])),
        (False, "a member named find of a class of the program that clears it", lambda G: (
            [L(8, "holder h{&v};"), L(8, "finder fd{h.q};"), L(8, "(void)fd.find(1);")], ["holders"], [])),
        (False, "two elements popped (each behind a test of empty())",
         k(L(8, "if (!v.empty()) {"), L(12, "v.pop_back();"), L(8, "}"), L(8, "if (!v.empty()) {"), L(12, "v.pop_back();"),
           L(8, "}"))),
        (False, "resized to one", k(L(8, "v.resize(1);"))),
    ]


@form("s.vector", "s", "2.1 another object's stored size: every use that reads it alone and every way it ends (R5-D1, "
      "R6-D1, R6-D2); 3.1 the classification of a name's uses; 3.4 code that runs; 3.5 destructors")
def s_vector(G, truth):
    for t, words, build in [x for x in vector_mids() if x[0] is truth]:
        for shape in ("line", "pass"):
            c = Case(G, "s", "", truth, "a vector made with 5 elements, %s, %s" %
                     (words, "then v[3]" if shape == "line" else "in a loop after v[2], whose next pass writes v[2]"))
            lines, helpers, prelude = build(G)
            c.helpers += helpers
            c.prelude += prelude
            if shape == "line":
                body = [L(8, "std::vector<int> v(5);"), L(8, at(G, "v", "2", True), " = int(t.empty());")] + lines
                body += pad(G, 8) + [L(8, "return ", char_at(G, "v", "3", t), ";")]
            else:
                body = [L(8, "std::vector<int> v(5);"),
                        L(8, "for (size_t k = 0; ", R("ck::spin() && "), "k < i; ", inc(G, "k", True), ") {"),
                        L(12, at(G, "v", "2", t), " = int(t.empty());")]
                body += [(ind + 4, f) for ind, f in lines] + [L(8, "}"), L(8, "return 0;")]
            sfn(c, body)


@form("s.refs", "s", "2.1 c a vector the function does not own: any code that runs may change it; b may be a; 3.6")
def s_refs(G, truth):
    forms = [
        (True, "no code between the check and the index", lambda G: []),
        (True, "a read of the other vector", lambda G: [L(8, "(void)b.size();")]),
        (False, "b.clear(), b possibly a", lambda G: [L(8, "b.clear();")]),
        (False, "a call of any function (it may reach a)", lambda G: [L(8, "touch(0);")]),
        (False, "a block whose object's destructor clears a", lambda G: [L(8, "{"), L(12, "killer kk{&a};"), L(8, "}")]),
    ]
    for t, words, build in forms:
        if t is not truth:
            continue
        c = Case(G, "s", "", truth, "a vector by reference checked at least 5 long, %s, then a[2]" % words)
        c.helpers += ["touch", "holders"]
        body = throw_if(G, 8, "a.size() < 5", "return 0;") + build(G) + [L(8, "return ", char_at(G, "a", "2", t), ";")]
        sfn(c, body, [("std::vector<int>&", "a", ("vec", 6)), ("std::vector<int>&", "b", ("alias", "a"))], base="refs")


@form("s.scalar", "s", "2.11 a scalar written under another name (a reference, a call), a global a call may write")
def s_scalar(G, truth):
    if truth:
        c = Case(G, "s", "", True, "a const k read after a check against it")
        sfn(c, [L(8, "const size_t k = 5;")] + throw_if(G, 8, "t.size() <= k", "return 0;")
            + [L(8, "return ", char_at(G, "t", "k", True), ";")])
    else:
        c = Case(G, "s", "", False, "k = 0 written through a reference r = 100")
        sfn(c, [L(8, "size_t k = 5;"), L(8, "k = 0;")] + throw_if(G, 8, "t.empty()", "return 0;")
            + [L(8, "size_t& r = k;"), L(8, "r = 100;"), L(8, "return ", char_at(G, "t", "k", False), ";")])
        c = Case(G, "s", "", False, "k = 0 written by a call taking it by reference")
        c.helpers.append("bump_ref")
        sfn(c, [L(8, "size_t k = 5;"), L(8, "k = 0;")] + throw_if(G, 8, "t.empty()", "return 0;")
            + [L(8, "bump_ref(k);"), L(8, "return ", char_at(G, "t", "k", False), ";")])
        c = Case(G, "s", "", False, "a global limit checked, a call that may write it, then t[limit]")
        c.helpers += ["limit", "touch"]
        sfn(c, throw_if(G, 8, "t.size() <= limit", "return 0;") + [L(8, "touch(0);"),
                                                                   L(8, "return ", char_at(G, "t", "limit", False), ";")])


@form("s.named", "s", "the third list: F5 a size by its resolved type, F7 the library's types by their namespace "
      "(a view, a text, npos, operator[]), F11 a program's size() read anew")
def s_named(G, truth):
    if truth:
        c = Case(G, "s", "", True, "a const size_t j = i checked below 5 and t at least 5 long")
        sfn(c, [L(8, "const size_t j = i;")] + throw_if(G, 8, "j >= 5", "return 0;") + throw_if(G, 8, "t.size() < 5", "return 0;")
            + [L(8, "return ", char_at(G, "t", "j", True), ";")])
        c = Case(G, "s", "", True, "the library's string_view's find with its npos")
        sfn(c, [L(8, "const size_t r = t.find('a');")] + throw_if(G, 8, "r == std::string_view::npos", "return 0;")
            + [L(8, "return ", char_at(G, "t", "r", True), ";")])
    else:
        c = Case(G, "s", "", False, "`using size_type = int; const size_type j = int(i)` checked below 5 (an int)")
        sfn(c, [L(8, "using size_type = int;"), L(8, "const size_type j = ", conv(G, "int", "i", "func", None), ";")]
            + throw_if(G, 8, "j >= 5", "return 0;") + throw_if(G, 8, "t.size() < 5", "return 0;")
            + [L(8, "return ", char_at(G, "t", "size_t(j)", False), ";")])
        c = Case(G, "s", "", False, "a program's class named span whose constructor clears an escaped vector")
        c.helpers.append("holders")
        c.prelude += [(4, ["namespace app_%s {" % c.name]), (8, ["template<class X> struct span {"]), (12, ["X* p;"]),
                      (12, ["span(std::vector<int>* q) : p(nullptr) {"]), (16, ["q->clear();"]), (12, ["}"]), (8, ["};"]),
                      (4, ["}"])]
        sfn(c, [L(8, "std::vector<int> v(5);"), L(8, "holder h{&v};")] + throw_if(G, 8, "v.size() < 5", "return 0;")
            + [L(8, "app_%s::span<int> sp(h.q);" % c.name), L(8, "(void)sp;"), L(8, "return ", char_at(G, "v", "2", False), ";")])
        c = Case(G, "s", "", False, "a program's string_view's find")
        c.prelude += [(4, ["namespace app_%s {" % c.name]), (8, ["struct string_view {"]),
                      (12, ["size_t size() const { return 3; }"]), (12, ["size_t find(char) const { return 9; }"]),
                      (8, ["};"]), (4, ["}"])]
        sfn(c, [L(8, "app_%s::string_view w;" % c.name), L(8, "const size_t r = w.find('a');")]
            + throw_if(G, 8, "r == std::string_view::npos", "return 0;") + throw_if(G, 8, "w.size() > t.size()", "return 0;")
            + [L(8, "return ", char_at(G, "t", "r", False), ";")])
        c = Case(G, "s", "", False, "a program's npos")
        c.prelude += [(4, ["namespace app_%s {" % c.name]), (8, ["struct marks {"]),
                      (12, ["static constexpr size_t npos = 5;"]), (8, ["};"]), (4, ["}"])]
        sfn(c, [L(8, "const size_t r = t.find('a');")] + throw_if(G, 8, "r == app_%s::marks::npos" % c.name, "return 0;")
            + [L(8, "return ", char_at(G, "t", "r", False), ";")])
        c = Case(G, "s", "", False, "a const object's mutable vector cleared by its const member, then indexed")
        c.prelude += [(4, ["struct bag_%s {" % c.name]), (8, ["mutable std::vector<int> w;"]),
                      (8, ["void drop() const {"]), (12, ["w.clear();"]), (8, ["}"]), (4, ["};"])]
        sfn(c, [L(8, "const bag_%s b{std::vector<int>(5)};" % c.name)] + throw_if(G, 8, "b.w.size() < 5", "return 0;")
            + [L(8, "b.drop();"), L(8, "return ", char_at(G, "b.w", "3", False), ";")])
        c = Case(G, "s", "", False, "a program's size() answering another value at each call")
        c.prelude += [(4, ["namespace app_%s {" % c.name]), (8, ["struct counter {"]), (12, ["mutable size_t k = 0;"]),
                      (12, ["size_t size() const {"]), (16, ["return ++k;"]), (12, ["}"]), (8, ["};"]), (4, ["}"])]
        sfn(c, [L(8, "const app_%s::counter cn{};" % c.name)] + throw_if(G, 8, "t.size() <= cn.size()", "return 0;")
            + [L(8, "return ", char_at(G, "t", "cn.size()", False), ";")])



@form("s.mix", "s", "compositions drawn by the seed: a check of a local vector's size inside one of the arm "
      "envelopes, one of the uses or changes between the check and an index, true only where both are")
def s_mix(G, truth):
    envs = arm_envelopes()
    mids = vector_mids()
    for _ in range(12 if G.campaign else 4):
        if truth:
            e, m = pick(G, [x for x in envs if x[0]]), pick(G, [x for x in mids if x[0]])
        else:
            which = G.rng.randint(0, 2)
            e = pick(G, [x for x in envs if x[0] is (which == 1)])
            m = pick(G, [x for x in mids if x[0] is (which == 0)])
            if which == 2:
                e = pick(G, [x for x in envs if not x[0]])
        c = Case(G, "s", "", truth, "a vector made with n elements, `if (v.size() < 5) return 0;` inside %s, then %s, "
                 "then v[3]" % (e[1], m[1]))
        lines, helpers, prelude = m[2](G)
        c.helpers += e[3] + helpers
        c.prelude += prelude
        chk = throw_if(G, 8, pick(G, ["v.size() < 5", "v.size() <= 3", "!(v.size() >= 4)"]), "return 0;")
        # the envelopes that hold their check only below 100 (as s.arm reads them) need the bound again
        body = [L(8, "std::vector<int> v(n);")] + e[2](G, chk) + throw_if(G, 8, "i >= 100", "return 0;") + pad(G, 8)
        body += lines + pad(G, 8)
        body.append(L(8, "return ", char_at(G, "v", "3", truth), ";"))
        sfn(c, body, [T_(), I_, ("size_t", "n", ("ints", [0, 2, 3, 5, 7]))])


# --------------------------------------------------------------- the forms of fix round 1 (DESIGN 1384, round 1)
# A review's mutants of the tip's tool showed three kinds of a wrong "holds" no form above reached: a value given by
# `=` kept past a write that is no `=`, a step allowed one place past the one-past, an invariant loop's exit facts
# assumed after a break. The forms below write each kind's whole family: every kind of write after `=` (and to the
# size member), every site kind's bound at its exact edge and one past it, every way out of a loop with an
# `invariant` line. They stand after the forms above, so that a seed's earlier cases stay as they were.

# the writes of a variable given its value by `=`: (the lines, from x = 1 the value after them, at most 2)
WRITES = [
    (["x += 1;"], 2), (["x -= 1;"], 0), (["x *= 2;"], 2), (["x <<= 1;"], 2), (["x |= 1;"], 1), (["x ^= 1;"], 0),
    (["++x;"], 2), (["x++;"], 2), (["--x;"], 0), (["x--;"], 0), (["(void)x++;"], 2),
    (["size_t y = ++x;", "(void)y;"], 2), (["if (x++ > 100) {", "    return 0;", "}"], 2),
]


@form("s.write", "s", "2.11 a variable given its value by `=`, then each kind of write that is no `=` (a compound "
      "assignment, ++ and -- before and after, in an expression, an initialiser, a condition); `=` of a sum")
def s_write(G, truth):
    for lines, _ in WRITES:
        words = " ".join(x.strip() for x in lines)
        if truth:
            c = Case(G, "s", "", True, "x = 1 behind t.size() >= 4, then `%s`, then t[x]" % words)
            body = throw_if(G, 8, "t.size() < 4", "return 0;") + [L(8, "size_t x = 5;"), L(8, "x = 1;")]
        else:
            c = Case(G, "s", "", False, "x = i behind i < t.size(), then `%s`, then t[x]" % words)
            body = throw_if(G, 8, ge(G, "i", "t.size()"), "return 0;") + [L(8, "size_t x = 5;"), L(8, "x = i;")]
        body += [L(8 + len(x) - len(x.lstrip()), x.strip()) for x in lines] + pad(G, 8)
        body.append(L(8, "return ", char_at(G, "t", "x", truth), ";"))
        sfn(c, body)
    # a plain `=` of a sum takes the new value: x = x + 1 read as i + 1 (false) or 2 (true)
    c = Case(G, "s", "", truth, "x = %s, then x = x + 1, then t[x]" % ("1 behind t.size() >= 4" if truth else
                                                                       "i behind i < t.size()"))
    body = throw_if(G, 8, "t.size() < 4" if truth else ge(G, "i", "t.size()"), "return 0;")
    body += [L(8, "size_t x = 5;"), L(8, "x = 1;" if truth else "x = i;"), L(8, "x = ", add(G, "x", "1", True), ";"),
             L(8, "return ", char_at(G, "t", "x", truth), ";")]
    sfn(c, body)


@form("h.this.write", "h", "2.2 this object's size written by ++, -- or a compound assignment of the size member")
def h_this_write(G, truth):
    if truth:
        for w in ("--_size;", "_size--;", "_size -= 1;", "(void)(_size -= 1);"):
            c = Case(G, "h", "", True, "the size not 0, then `%s`, then an index at the size" % w)
            body = throw_if(G, 12, "size() == 0", "return T();") + [L(12, w), L(12, "return ", idx(G, "_v", "size()", "N", True), ";")]
            c.member(c.fn("wr"), "T", [], body)
    else:
        for w in ("++_size;", "_size++;", "_size += 1;", "(void)(_size += 1);"):
            c = Case(G, "h", "", False, "the size below N, then `%s`, then an index at the size" % w)
            body = throw_if(G, 12, pick(G, ["size() >= N", "size() == N"]), "return T();") + [
                L(12, w), L(12, "return ", idx(G, "_v", "size()", "N", False), ";")]
            c.member(c.fn("wr"), "T", [], body)


def edge_check(G, var, bound, truth, strict):
    """the check before a site at its edge: `var` past `bound` ends the function (true), or only past `bound` + 1,
    written without a sum that could wrap (false); `strict` where the site needs var below bound"""
    if truth:
        return "%s %s %s" % (var, ">=" if strict else ">", bound)
    return ["%s == 0 || " % var, sub(G, var, "1", True), " %s %s" % (">=" if strict else ">", bound)]


@form("h.edge", "h", "each site's bound at its exact edge and one past it: an index below N, a step at most N (one past "
      "the one-past), a count, the size stored, a region's range, a precondition")
def h_edge(G, truth):
    sz = ("size_type", "k", ("size",))
    c = Case(G, "h", "", truth, "_v[k] behind a check of k %s N" % ("below" if truth else "at most"))
    c.member(c.fn("ix"), "T", [sz], [L(12, "if (", edge_check(G, "k", "N", truth, True), ") {"), L(16, "return T();"),
                                     L(12, "}"), L(12, "return ", idx(G, "_v", "k", "N", truth), ";")])
    c = Case(G, "h", "", truth, "data() + k behind a check of k at most N%s" % ("" if truth else " + 1"))
    c.member(c.fn("st"), "size_type", [sz], [L(12, "if (", edge_check(G, "k", "N", truth, False), ") {"), L(16, "return 0;"),
                                             L(12, "}"), L(12, "T* p = ", step(G, "data()", "k", "N", truth), ";"),
                                             L(12, "(void)p;"), L(12, "return k;")])
    c = Case(G, "h", "", truth, "k * sizeof(T) behind a check of k at most N%s" % ("" if truth else " + 1"))
    c.member(c.fn("by"), "size_type", [sz], [L(12, "if (", edge_check(G, "k", "N", truth, False), ") {"), L(16, "return 0;"),
                                             L(12, "}"), L(12, "return ", count(G, "k", truth), ";")])
    c = Case(G, "h", "", truth, "_size = k behind a check of k at most N%s" % ("" if truth else " + 1"))
    c.member(c.fn("sz"), "void", [sz], [L(12, "if (", edge_check(G, "k", "N", truth, False), ") {"), L(16, "tiny_full();"),
                                        L(12, "}"), L(12, store(G, "k", truth), ";")])
    c = Case(G, "h", "", truth, "_set(k) behind a check of k at most N%s" % ("" if truth else " + 1"))
    c.member(c.fn("se"), "void", [sz], [L(12, "if (", edge_check(G, "k", "N", truth, False), ") {"), L(16, "return;"),
                                        L(12, "}"), L(12, call(G, "_set", "k", truth), ";")])
    c = Case(G, "h", "", truth, "fill_slots(data() + k, m) behind a check of m at most %s" %
             ("size() - k" if truth else "size() - k + 1"))
    c.helpers.append("fill_slots")
    rest = sub(G, "size()", "k", True)
    if truth:
        chk = [L(12, "if (k > size() || m > ", rest, ") {")]
    else:
        chk = [L(12, "if (k > size() || (m != 0 && ", sub(G, "m", "1", True), " > ", rest, ")) {")]
    c.member(c.fn("fl"), "void", [sz, ("size_type", "m", ("size",))],
             chk + [L(16, "return;"), L(12, "}"),
                    L(12, region_call(G, "fill_slots", step(G, "data()", "k", "N", True), "m", "k", "N", truth), ";")])
    if not any("region fill_slots" in x for x in c.facts):
        c.facts.append("region fill_slots 0 1 elements")


@form("s.edge", "s", "each site's bound at its exact edge and one past it: a sum below 2^64, a difference, a substr's "
      "position, a loop's invariant after its last step")
def s_edge(G, truth):
    c = Case(G, "s", "", truth, "i + 2 behind a check of i below %s" % ("2^64 - 2" if truth else "2^64 - 1"))
    # the bounds as literals: a macro's text is not what the tool prints of the site
    chk = [L(8, "if (i >= 18446744073709551614ull) {" if truth else "if (i == 18446744073709551615ull) {")]
    sfn(c, chk + [L(12, "return 0;"), L(8, "}"), L(8, "return ", add(G, "i", "2", truth), ";")], [I_])
    c = Case(G, "s", "", truth, "n - i behind a check of i at most n%s" % ("" if truth else " + 1"))
    sfn(c, [L(8, "const size_t n = t.size();"), L(8, "if (", edge_check(G, "i", "n", truth, False), ") {"), L(12, "return 0;"),
            L(8, "}"), L(8, "return ", sub(G, "n", "i", truth), ";")])
    c = Case(G, "s", "", truth, "t.substr(i) behind a check of i at most t.size()%s" % ("" if truth else " + 1"))
    sfn(c, [L(8, "if (", edge_check(G, "i", "t.size()", truth, False), ") {"), L(12, "return 0;"), L(8, "}"),
            L(8, "return ", substr(G, "t", "i", "", truth), ".size();")])
    c = Case(G, "s", "", truth, "a loop whose invariant (j <= 4) %s" %
             ("holds to its last step (j < 4)" if truth else "its last step breaks (j < 5: j reaches 5)"))
    f = c.fn("pick")
    sfn(c, [L(8, "for (size_t j = 0", inv_entry(G, "j <= 4", True), "; ", R("ck::spin() && "), "j < %d; " % (4 if truth else 5),
              inc(G, "j", True), inv_step(G, "j <= 4", truth), ") {"), L(8, "}"), L(8, "return 0;")])
    c.facts.append("invariant %s (bvule j (_ bv4 64)) -> P9" % f)


# the ways out of a loop with an `invariant` line, whose condition `(i >= 5 || j < 4)` ends it normally only where
# i < 5: (truth of `n - i` after the loop with no check of i, words, the body's lines, lines around the loop, helpers,
# whether the step's invariant may fail: a loop that never leaves where i >= 5 runs j past 4)
def loop_exits():
    k = lambda *xs: (lambda G: list(xs))
    return [
        (False, "a break at j == 2", k(L(12, "if (j == 2) {"), L(16, "break;"), L(12, "}")), None, [], False),
        (False, "a throw at j == 2 caught after the loop, the handler going on",
         k(L(12, "if (j == 2) {"), L(16, "may(0);"), L(12, "}")), "try", ["may"], False),
        (False, "a goto past the loop at j == 2", k(L(12, "if (j == 2) {"), L(16, "goto out;"), L(12, "}")), "goto", [], False),
        (True, "a return at j == 2", k(L(12, "if (j == 2) {"), L(16, "return 0;"), L(12, "}")), None, [], False),
        (True, "a break that leaves only a switch inside the body",
         k(L(12, "switch (j) {"), L(12, "case 2:"), L(16, "break;"), L(12, "default:"), L(16, "break;"), L(12, "}")),
         None, [], True),
        # the facts' invariant is the function's, so the tool states it of the inner loop too: its entry and its
        # step are sites of their own (unlabelled: the plain program enters it with j = 5 where i >= 5, a pass the run
        # never makes, its outer step's check having stopped first)
        (True, "a break that leaves only an inner loop",
         lambda G: [L(12, "for (int q = 0", inv_entry(G, "j <= 4", None), "; ", R("ck::spin() && "), "q < 3; ++q",
                      inv_step(G, "j <= 4", None), ") {"), L(16, "if (q == 1) {"), L(20, "break;"), L(16, "}"),
                    L(12, "}")], None, [], True),
        (True, "a continue at j == 2", k(L(12, "if (j == 2) {"), L(16, "continue;"), L(12, "}")), None, [], True),
    ]


@form("s.exit", "s", "2.4 what a loop with an `invariant` line leaves at its exit, by each way out: the condition, a "
      "break (of the loop, of a switch or an inner loop in it), a continue, a return, a throw, a goto")
def s_exit(G, truth):
    for t, words, build, around, helpers, runs_on in loop_exits():
        for recheck in (False, True):
            # a check of i after the loop makes n - i true whatever the way out (the review's true variant)
            truth_here = t or recheck
            if truth_here is not truth or (recheck and t):
                continue
            c = Case(G, "s", "", truth_here, "a loop with an invariant (j <= 4), its condition `(i >= 5 || j < 4)`, "
                     "left by %s, then n - i%s" % (words, " behind i < 5" if recheck else ""))
            c.helpers += helpers
            f = c.fn("pick")
            loop = [L(8, "for (size_t j = 0", inv_entry(G, "j <= 4", True), "; ", R("ck::spin() && "), "(i >= 5 || j < 4); ",
                      inc(G, "j", None), inv_step(G, "j <= 4", None if runs_on else True), ") {")]
            loop += build(G) + [L(8, "}")]
            if around == "try":
                loop = [L(8, "try {")] + [(i + 4, fr) for i, fr in loop] + [L(8, "} catch (...) {"), L(8, "}")]
            elif around == "goto":
                loop = loop + [L(4, "out:")]
            body = [L(8, "const size_t n = t.size();")] + throw_if(G, 8, "n < 5", "return 0;") + loop
            if recheck:
                body += throw_if(G, 8, "i >= 5", "return 0;")
            body.append(L(8, "return ", sub(G, "n", "i", truth_here), ";"))
            sfn(c, body)
            c.facts.append("invariant %s (bvule j (_ bv4 64)) -> P9" % f)


@form("s.cond", "s", "the sites of a loop's condition in a loop left by a break, with an `invariant` line the tool "
      "refuses (its refusal on the same line) and without one (DESIGN 1384, round 2)")
def s_cond(G, truth):
    for with_inv in (True, False):
        c = Case(G, "s", "", truth, "n - i in the condition of a loop left by a break at j == 2, %s an invariant line%s"
                 % ("with" if with_inv else "without", ", behind i <= n" if truth else ""))
        f = c.fn("pick")
        body = [L(8, "const size_t n = t.size();")]
        if truth:
            body += throw_if(G, 8, "i > n", "return 0;")
        if with_inv:
            head = [L(8, "for (size_t j = 0", inv_entry(G, "j <= 4", True), "; ", R("ck::spin() && "), "j < ",
                      sub(G, "n", "i", truth), "; ", inc(G, "j", None), inv_step(G, "j <= 4", True), ") {")]
        else:
            head = [L(8, "for (size_t j = 0; ", R("ck::spin() && "), "j < ", sub(G, "n", "i", truth), "; ",
                      inc(G, "j", None), ") {")]
        body += head + [L(12, "if (j == 2) {"), L(16, "break;"), L(12, "}"), L(8, "}"), L(8, "return 0;")]
        sfn(c, body)
        if with_inv:
            c.facts.append("invariant %s (bvule j (_ bv4 64)) -> P9" % f)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
