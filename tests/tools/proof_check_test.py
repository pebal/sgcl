#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/proof_check.py (DESIGN 1298, part 5).

A scratch tree holds a small class template `tiny<T, N>` (sgcl/core/tiny.h),
its contracts (tests/tiny_contracts.h), a domain test (tests/tiny/domain.cpp),
its size facts (tests/tiny.sizes) and its proof (tests/tiny.proof). --write
fills the proof's body stamps; then, each in a fresh copy of that tree, one
change, and the findings the tool must give, exactly:

  clean          nothing changed: status 0
  label_missing  the sizes file cites a label the proof lacks: K1
  unmarked       a step neither argued nor checked: K2
  bad_cite       a step cites a label that does not exist: K3
  test_missing   a premise's check names a test the tree lacks: K4
  clause_gone    an invariant clause whose text the contracts lost: K5
  body_changed   a body a step reads changed: K6 on each step that reads it (L-set, and the lean step L-lean)
  map_bad        a map row whose reference does not resolve: K7
  dead_step      a step nothing cites: K8
  comment_map    a map row whose contract reference names a comment of the contracts: K7 (a reference resolves
                 only against a clause of their code; DESIGN 1298, fix round 1)
  comment_inv    an invariant clause whose check names a comment of the contracts: K5
  name_map       a map row whose reference names a string of the code that is no clause (a member's name): K7
  argued_checked an argued line of the sizes file citing a step another part checks: K9
  argued_premise an argued line of the sizes file citing a premise: status 0
  assume_checked an assume line of the sizes file citing a step another part checks: K9 (DESIGN 1337)
  rewritten      the body changed, then --write and the model's tie line renewed: status 0
  refused        a proof without its header line: status 2

The proof also names a Lean project (tests/lean: a lakefile, a root and a model file whose tie line carries
the step's body stamp, DESIGN 1546) and a step `checked lean Sgcl.Tiny.set_eq`; the axioms log is a file of
the test's own (the form tools/proof_lean.py's reader writes: the replay's and the reader's lines, then each
name's axioms, binders and statement), given to every run with --lean-axioms. The cases:

  lean_clean         nothing changed: status 0
  lean_undeclared    the step names a theorem the project does not declare: K10, and K12 for the tie no cited
                     name now rests on
  lean_private       the step names a private theorem: K10 and K12, as lean_undeclared
  lean_not_logged    the log does not hold the theorem: K10
  lean_no_project    the proof without its `lean` line: K10
  lean_axiom         the log gives the theorem sorryAx beside the three: K11
  lean_no_tie        the model file without its tie line: K12 (no model the cited names rest on ties the body)
  lean_other_stamp   the tie line with another stamp: K12
  lean_other_proof   the tie line naming another proof file: K12, as lean_no_tie
  lean_no_body       the step without its body line: K12 twice (no body; the model it rests on ties one it lacks)
  lean_rests_stale   the theorem rests on a model of a second file whose tie has another stamp: K12 (round 1, D2)
  lean_rests_other   that model ties a body the step does not read: K12
  lean_tie_unread    a tie above a definition no cited name rests on: K12
  lean_tie_loose     a tie line standing above no definition: K12
  lean_no_replay     the log without the line that leanchecker replayed the build: K10 (round 1, D1)
  lean_not_replayed  the replay line without the theorem's module: K10
  lean_import        `import Lean`, a module outside the library: K13
  lean_lakefile      a lakefile key outside the closed form (`moreLeanArgs`): K13
  lean_probe         the review's probe: that key, `import Lean` and an `elab` tactic proving 0 = 1: K13 each
  lean_body_changed  the body changed (its stamp now differs from the step's and the tie line's): K6 alone
  lean_sorry         a theorem closed by `sorry`: K13; the same word in a comment and a string: nothing
  lean_words         `partial def`, `native_decide`, `@[implemented_by]`, `set_option debug.skipKernelTC`: K13 each
                     (`debug` and `skipKernelTC` both; `implemented_by` as a word and as an attribute)
  lean_in_comment    every such word only in comments, doc comments, nested comments and strings: status 0
                     (these three in a file of their own, Sgcl/Extra/Words.lean, outside the models' directory)
  lean_no_reader     the log without the line that tools/proof_lean.py's reader wrote it: K10 (round 2, R1-1)
  lean_no_statement  the log without the theorem's statement: K10
  lean_macro_rules   the review's caseC: a term macro building `sorryAx` from strings and `#print axioms`
                     rewritten by `macro_rules`: K13 for each word (round 2, R1-1; round 6: `macro` a word)
  lean_macro_high    the review's caseD: `#print axioms` rewritten by a `macro` of high priority: K13 twice
  lean_brace         a `partial def` between a plain string holding `{` and one holding `}`: K13 (round 2, R1-2);
                     the lone `{` a K13 of its own, the file read two ways (round 4)
  lean_variable      `variable [Trust]`: K13 (round 2, R1-3)
  lean_hidden_inst   the log's statement takes an instance its source statement does not name: K14
  lean_hidden_named  the log's statement takes a named binder its source statement does not hold: K14
  lean_untied        a definition in the file of models with no tie and no mark: K12 (round 2, R1-4)
  lean_untied_marked the same with an `-- untied:` mark above it, and one at the end of its line: status 0
  lean_rests_untied  the theorem rests on a second model of the step's body in another file of the models'
                     directory, its tie removed (the review's R1-4): K12
  lean_mark_loose    an `-- untied:` mark above no definition: K12
  lean_mark_and_tie  a definition with a tie and a mark: K12
  lean_old_reader    the log with round 2's reader line, which held no module to its file: K10 (round 3, R2-1)
  lean_round3_reader the log with round 3's reader line, its steps not confined: K10 (round 4, R3-1)
  lean_round4_reader the log with round 4's reader line, its facts through the module files' lookup tables: K10
                     (round 5, R4-1)
  lean_round5_reader the log with round 5's reader line, which says nothing of the files read by the toolchain's
                     parser: K10 (round 6, R5-1)
  lean_attribute     `@[init]`, a program run at every import of its module: K13; `@[simp]` beside it: nothing
  lean_hash_command  `#guard`: K13; `#check` beside it: nothing
  lean_interp_char   a `'}'` in an interpolated term, `sorry` after it: K13, the file read two ways (round 4)
  lean_instance      the log's instance line: the statement takes another `LE Nat` than the toolchain's: K14
                     (round 3, R2-2)
  lean_argued        an argued line of the sizes file citing the `checked lean` step: status 0 (K9 takes it)
  lean_no_log        the run without --lean-axioms: status 0, the summary saying the axioms were not read

A second scratch tree holds a class `pouch` whose members are defined in a
source file (sgcl/core/pouch.h, src/core/pouch.cpp, DESIGN 1337) and its
proof, whose steps read a member defined there and a helper of the source's
unnamed namespace:

  src_clean            nothing changed: status 0
  src_member_changed   the member's definition in the source changed: K6 for it
  src_helper_changed   the helper's body changed: K6 for it
  src_decl_changed     the member's declaration in the header changed: K6 for it
  src_unnamed          the proof without its source line: K6 for the member (its text is its declaration
                       alone) and for the helper (not found: no file holds it)

A third tree is the first with a second proof file, tests/other.proof, and a premise P-other of tiny's proof carried
by its step R-one (`check: proof tests/other.proof R-one`, its `step: R-one <stamp>` line filled by --write; DESIGN
1574):

  ref_clean            nothing changed: status 0
  ref_sentence         R-one's sentence changed under the unchanged stamp: K4 (the review's first case; red on the
                       tool before the form, which knew no `proof` check)
  ref_more             a continued line of R-one changed: K4
  ref_mark             R-one's mark changed from `checked lean` to `argued`: K4
  ref_body             R-one's body stamp changed (the other proof's own reading of its code): status 0
  ref_premise          the check cites Q-caller, a premise of the other file: K4 (it carries nothing here)
  ref_gone             the check cites a label the other file lacks: K4
  ref_no_line          the cited step without its `step:` line: K4
  ref_extra_line       a `step:` line for a label the check does not cite: K4
  ref_no_file          the check names a file that is not there: K4
  ref_ring2            the other file cites tiny's proof back: K4 (a ring)
  ref_ring3            the other file cites a third, which cites tiny's proof: K4
  ref_ring_apart       the other file and a third cite each other, tiny's proof outside their ring: status 0
  ref_rewrite          R-one's sentence changed, then --write: the stamp renewed, status 0

  tests/tools/proof_check_test.py [--cxx CXX] [--cxx-flags FLAGS] [--keep DIR]

The exit status is 0 when every case passes, 77 (skipped) without a clang."""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, "tools", "proof_check.py")

HEADER = """#pragma once
#include <cstddef>
namespace sgcl {
    template<class T, size_t N>
    class tiny {
    public:
        size_t size() const noexcept { return _size; }
        void drop(size_t k) noexcept { _set(_size - k); }
    private:
        void _set(size_t n) noexcept { _size = n; }
        T _v[N];
        size_t _size = 0;
    };
}
"""

CONTRACTS = """#pragma once
namespace tc {
    inline void check(bool ok, const char* what) { if (!ok) { throw what; } }
    // I1 n <= N, the invariant of tiny
    template<class V> void invariant(const V& v, size_t n) { const char* m = "invariant(v)"; check(v.size() <= n, "I1: size() <= N"); (void)m; }
}
"""

DOMAIN = """#include <gtest/gtest.h>
TEST(TinyProof, Domain) {}
"""

SIZES = """header sgcl/core/tiny.h
filter tiny
size-effect _set (= {s1} {0}) -> L-set
"""

PROOF = """header sgcl/core/tiny.h
class tiny
contracts tests/tiny_contracts.h
domain tests/tiny
sizes tests/tiny.sizes
lean tests/lean

== premises
P-caller [the caller]: drop's count is at most the size.
    check: test TinyProof.Domain

== invariant
I1: n <= N.
    check: contract `"I1: size() <= N"`

== steps
L-set argued: _set stores its argument. [by P-caller]
    body: _set(size_t) -
L-size checked part 4: the size stays within N. [by L-set]
L-lean checked lean Sgcl.Tiny.set_eq: _set's model stores its argument. [by P-caller]
    body: _set(size_t) -

== map
old-1 | 5 | step L-set
old-5 | 5 | step L-lean
old-2 | 1 | contract `"I1: size() <= N"`
old-3 | 2 | domain Domain
old-4 | 4 | step L-size

== open
"""

READER_LINE = ("proof_lean: built by tools/proof_lean.py, each step confined (writes into its own directory alone, no "
               "process started, the confinement probed in this run); every file of the project read by the "
               "toolchain's own parser before any compile, each kind of its syntax on the closed form's list, so that "
               "no code of the project ran in a compile and the declarations below are the ones Lean elaborates from "
               "its text: 4 files; every fact below read from the declarations the kernel accepted in the reader's "
               "own replay of the library's module files, never from a file's lookup table: 2 modules of the library "
               "replayed from its build over 60 of the toolchain's Init from its files (digest 0123456789ab before the "
               "build and after the reader)\n")
# round 5's line: the declarations the kernel accepted, no word that they are the text's (round 6, R5-1)
ROUND5_READER_LINE = ("proof_lean: built by tools/proof_lean.py, each step confined (writes into its own directory "
                      "alone, no process started, the confinement probed in this run); every fact below read from the "
                      "declarations the kernel accepted in the reader's own replay of the library's module files, "
                      "never from a file's lookup table: 2 modules of the library replayed from its build over 60 of "
                      "the toolchain's Init from its files (digest 0123456789ab before the build and after the "
                      "reader)\n")
# round 4's line: the reader's facts through importing the module files, their lookup tables (round 5, R4-1)
ROUND4_READER_LINE = ("proof_lean: built, replayed and read by tools/proof_lean.py, each step confined (writes into "
                      "its own directory alone, no process started, the confinement probed in this run): 2 modules of "
                      "the library from its build, 60 of the toolchain's Init from its files (digest 0123456789ab "
                      "before the build and after the reader)\n")
# round 3's line: no step confined, the toolchain's digest taken before the build alone (round 4, R3-1)
ROUND3_READER_LINE = ("proof_lean: read by the reader of tools/proof_lean.py, which elaborates no command of the "
                      "project and runs none of its code: 2 modules of the library from its build, 600 of the "
                      "toolchain from its files (digest 0123456789ab)\n")
# round 2's line: the modules found by their names alone (round 3, R2-1)
OLD_READER_LINE = ("proof_lean: read by the reader of tools/proof_lean.py, which elaborates no command of the project: "
                   "2 modules of the library, 600 of the toolchain\n")
LEAN_FILES = (
    ("tests/lean/lakefile.toml", 'name = "tiny"\n\n[[lean_lib]]\nname = "Sgcl"\n'),
    ("tests/lean/lean-toolchain", "leanprover/lean4:v4.37.0-rc1\n"),
    ("tests/lean/Sgcl.lean", "import Sgcl.Tiny\n"),
    ("tests/lean/Sgcl/Tiny.lean", """-- The model of tiny::_set.
namespace Sgcl.Tiny

-- tie: tests/tiny.proof | _set(size_t) | 000000000000
/-- `_set(n)`: the size becomes n. -/
def set (n : Nat) : Nat := n

theorem set_eq (n : Nat) : set n = n := rfl

private theorem hidden (n : Nat) : set n = n := rfl

end Sgcl.Tiny
"""),
    ("tests/lean/axioms.log", "proof_lean: leanchecker replayed 2 modules (Sgcl Sgcl.Tiny): status 0\n" + READER_LINE +
                              "axioms\tSgcl.Tiny.set_eq\t\n"
                              "binders\tSgcl.Tiny.set_eq\tdefault n -\n"
                              "statement\tSgcl.Tiny.set_eq\t(\u2200 (n : Nat), ((Sgcl.Tiny.set n) = n))\n"
                              "axioms\tSgcl.Tiny.set\t\n"
                              "binders\tSgcl.Tiny.set\tdefault n -\n"
                              "statement\tSgcl.Tiny.set\t(Nat \u2192 Nat)\n"),
)
WORDS = "tests/lean/Sgcl/Extra/Words.lean"
# the review's caseC and caseD (round 1, R1-1), after the model's namespace
CASE_C = """
macro "trust" : term => do
  let i := Lean.mkIdent (Lean.Name.mkStr Lean.Name.anonymous ("sor" ++ "ryAx"))
  `($i _ false)

theorem zero_is_one : (0 : Nat) = 1 := trust

macro_rules
  | `(#print axioms $x:ident) => do
      let s := Lean.Syntax.mkStrLit ("'" ++ toString x.getId ++ "' does not depend on any axioms")
      `(#print $s:str)
"""
CASE_D = CASE_C.replace("""macro_rules
  | `(#print axioms $x:ident) => do""", """macro (priority := high) "#print " "axioms " x:ident : command => do""")
MODEL = "tests/lean/Sgcl/Tiny.lean"

P_HEADER = """#pragma once
#include <cstddef>
namespace sgcl {
    class pouch {
    public:
        size_t room() const noexcept;
    private:
        size_t _size = 0;
    };
}
"""

P_SOURCE = """#include <sgcl/core/pouch.h>
namespace sgcl {
    namespace {
        constexpr size_t cap(size_t n) noexcept {
            return n < 8 ? 8 - n : 0;
        }
    }

    size_t pouch::room() const noexcept {
        return cap(_size);
    }
}
"""

P_PROOF = """header sgcl/core/pouch.h
source src/core/pouch.cpp
class pouch
contracts tests/tiny_contracts.h
domain tests/tiny
sizes tests/pouch.sizes

== premises
P-caller [the caller]: nothing.
    check: test TinyProof.Domain

== invariant
I1: n <= N.
    check: contract `"I1: size() <= N"`

== steps
L-room argued: room is what is left below 8. [by P-caller, L-cap]
    body: room() const -
L-cap argued: cap does not wrap.
    body: cap(size_t) -

== map
old-1 | 5 | step L-room

== open
"""

P_SIZES = """header sgcl/core/pouch.h
filter pouch
"""

P_FILES = (("sgcl/core/pouch.h", P_HEADER), ("src/core/pouch.cpp", P_SOURCE), ("tests/pouch.proof", P_PROOF),
           ("tests/pouch.sizes", P_SIZES))

SOURCE_CASES = [
    ("src_clean", [], 0, []),
    ("src_member_changed", [("src/core/pouch.cpp", "return cap(_size);", "return cap(_size + 0);")], 1, [("K6", "room() const")]),
    ("src_helper_changed", [("src/core/pouch.cpp", "8 - n : 0", "8 - n : 1")], 1, [("K6", "cap(size_t)")]),
    ("src_decl_changed", [("sgcl/core/pouch.h", "size_t room() const noexcept;", "[[nodiscard]] size_t room() const noexcept;")], 1,
     [("K6", "room() const")]),
    ("src_unnamed", [("tests/pouch.proof", "source src/core/pouch.cpp\n", "")], 1, [("K6", "room() const"), ("K6", "cap(size_t)")]),
]

# steps of another class's proof carrying a premise (`check: proof`, DESIGN 1574): the other file read as text alone
R_OTHER = """header sgcl/core/tiny.h
class tiny
contracts tests/tiny_contracts.h
sizes tests/tiny.sizes

== premises
Q-caller [the caller]: nothing.
    check: named the caller

== steps
R-one checked lean Sgcl.Other.one: one is one,
    whatever the caller gives. [by Q-caller]
    body: _set(size_t) 0123456789ab
R-two argued: two is two.
"""
R_THIRD = R_OTHER.replace("Q-caller [the caller]: nothing.\n    check: named the caller",
                          "Q-caller [the caller]: nothing.\n    check: proof tests/tiny.proof L-set\n    step: L-set -")
R_CITE = ("P-caller [the caller]", "P-other [another class]: the other proof's R-one.\n"
          "    check: proof tests/other.proof R-one\n    step: R-one -\nP-caller [the caller]")
R_FILES = (("tests/other.proof", R_OTHER),)
REF_CASES = [
    ("ref_clean", [], 0, []),
    # the review's first case: the cited step's sentence changed under an unchanged stamp
    ("ref_sentence", [("tests/other.proof", "one is one,", "one is two,")], 1, [("K4", "the step R-one of tests/other.proof")]),
    ("ref_more", [("tests/other.proof", "whatever the caller gives.", "whatever the caller gives, but zero.")], 1,
     [("K4", "the step R-one of tests/other.proof")]),
    ("ref_mark", [("tests/other.proof", "R-one checked lean Sgcl.Other.one:", "R-one argued:")], 1,
     [("K4", "the step R-one of tests/other.proof")]),
    ("ref_body", [("tests/other.proof", "0123456789ab", "ba9876543210")], 0, []),
    ("ref_premise", [("tests/tiny.proof", "other.proof R-one\n    step: R-one", "other.proof Q-caller\n    step: Q-caller")], 1,
     [("K4", "Q-caller, a premise of tests/other.proof")]),
    ("ref_gone", [("tests/tiny.proof", "other.proof R-one\n    step: R-one", "other.proof R-gone\n    step: R-gone")], 1,
     [("K4", "R-gone, which is no step of tests/other.proof")]),
    ("ref_no_line", [("tests/tiny.proof", "    step: R-one", "    # step: R-one")], 1, [("K4", "with no `step: R-one <stamp>`")]),
    ("ref_extra_line", [("tests/tiny.proof", "    step: R-one", "    step: R-two -\n    step: R-one")], 1,
     [("K4", "`step: R-two` line for a label its check does not cite")]),
    ("ref_no_file", [("tests/tiny.proof", "proof tests/other.proof", "proof tests/gone.proof")], 1,
     [("K4", "names tests/gone.proof, which is not there")]),
    ("ref_ring2", [("tests/other.proof", "    check: named the caller", "    check: proof tests/tiny.proof L-set\n    step: L-set -")],
     1, [("K4", "reaches this proof again")]),
    ("ref_ring3", [("tests/other.proof", "    check: named the caller", "    check: proof tests/third.proof R-one\n    step: R-one -"),
                   ("tests/third.proof", None, R_THIRD)], 1, [("K4", "reaches this proof again")]),
    # a ring the cited files make among themselves is theirs to report, not this proof's
    ("ref_ring_apart", [("tests/other.proof", "    check: named the caller", "    check: proof tests/third.proof R-one\n    step: R-one -"),
                        ("tests/third.proof", None, R_OTHER.replace("    check: named the caller",
                                                                     "    check: proof tests/other.proof R-two\n    step: R-two -"))],
     0, []),
]

FILES = (("sgcl/core/tiny.h", HEADER), ("tests/tiny_contracts.h", CONTRACTS), ("tests/tiny/domain.cpp", DOMAIN),
         ("tests/tiny.sizes", SIZES), ("tests/tiny.proof", PROOF)) + LEAN_FILES


def write_tree(root):
    for rel, text in FILES:
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)


def edit(root, rel, old, new):
    p = os.path.join(root, rel)
    if old is None and not os.path.exists(p):
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "w").close()
    with open(p) as f:
        s = f.read()
    if old is None:
        s += new
    elif old not in s:
        raise AssertionError("the fixture has no `%s` in %s" % (old, rel))
    else:
        s = s.replace(old, new, 1)
    with open(p, "w") as f:
        f.write(s)


def run(root, more, extra, proof="tests/tiny.proof", log=True):
    log_path = os.path.join(root, "tests/lean/axioms.log")
    lean = ["--lean-axioms", log_path] if log and os.path.exists(log_path) else []
    r = subprocess.run([sys.executable, "-I", TOOL, os.path.join(root, proof), "--root", root] + more + extra + lean,
                       capture_output=True, text=True, timeout=600)
    return r.returncode, [l for l in r.stdout.splitlines() if re.match(r"^K\d+ ", l)], r.stdout + r.stderr


CASES = [
    # name, the changes (file, old, new; old None appends), status, the findings: (code, a text the line holds)
    ("clean", [], 0, []),
    ("label_missing", [("tests/tiny.sizes", None, "pre _set (bvule n N) -> L-gone\n")], 1, [("K1", "L-gone")]),
    ("unmarked", [("tests/tiny.proof", "L-set argued:", "L-set:")], 1, [("K2", "L-set")]),
    ("bad_cite", [("tests/tiny.proof", "[by P-caller]", "[by P-caller, P-nowhere]")], 1, [("K3", "P-nowhere")]),
    ("test_missing", [("tests/tiny.proof", "check: test TinyProof.Domain", "check: test TinyProof.Gone")], 1,
     [("K4", "TinyProof.Gone")]),
    ("clause_gone", [("tests/tiny_contracts.h", '"I1: size() <= N"', '"I1: within the capacity"')], 1,
     [("K5", "I1"), ("K7", "old-2")]),
    ("body_changed", [("sgcl/core/tiny.h", "{ _size = n; }", "{ _size = n + 0; }")], 1,
     [("K6", "since L-set read it"), ("K6", "since L-lean read it")]),
    ("map_bad", [("tests/tiny.proof", "old-3 | 2 | domain Domain", "old-3 | 2 | domain Elsewhere")], 1, [("K7", "old-3")]),
    ("comment_map", [("tests/tiny.proof", "old-3 | 2 | domain Domain", "old-3 | 1 | contract `I1 n <= N, the invariant of tiny`")], 1,
     [("K7", "old-3")]),
    ("comment_inv", [("tests/tiny.proof", 'check: contract `"I1: size() <= N"`', "check: contract `the invariant of tiny`")], 1,
     [("K5", "I1")]),
    ("name_map", [("tests/tiny.proof", "old-3 | 2 | domain Domain", 'old-3 | 1 | contract `"invariant(v)"`')], 1, [("K7", "old-3")]),
    ("argued_checked", [("tests/tiny.sizes", None, "argued drop: _size - k -> L-size\n")], 1, [("K9", "L-size")]),
    ("argued_premise", [("tests/tiny.sizes", None, "argued drop: _size - k -> P-caller\n")], 0, []),
    ("assume_checked", [("tests/tiny.sizes", None, "assume drop (bvule k s) -> L-size\n")], 1, [("K9", "L-size")]),
    ("dead_step", [("tests/tiny.proof", "== map", "L-extra argued: nothing cites this.\n\n== map")], 1,
     [("K8", "L-extra")]),
    # the steps Lean checks (DESIGN 1546)
    ("lean_clean", [], 0, []),
    ("lean_undeclared", [("tests/tiny.proof", "checked lean Sgcl.Tiny.set_eq:", "checked lean Sgcl.Tiny.gone:")], 1,
     [("K10", "Sgcl.Tiny.gone"), ("K12", "is read by no `checked lean` step")]),
    ("lean_private", [("tests/tiny.proof", "checked lean Sgcl.Tiny.set_eq:", "checked lean Sgcl.Tiny.hidden:")], 1,
     [("K10", "Sgcl.Tiny.hidden"), ("K12", "is read by no `checked lean` step")]),
    ("lean_not_logged", [("tests/lean/axioms.log", "axioms\tSgcl.Tiny.set_eq\t\n", "")], 1,
     [("K10", "not in the axioms log")]),
    ("lean_no_project", [("tests/tiny.proof", "lean tests/lean\n", "")], 1, [("K10", "no `lean` project")]),
    ("lean_axiom", [("tests/lean/axioms.log", "axioms\tSgcl.Tiny.set_eq\t\n",
                     "axioms\tSgcl.Tiny.set_eq\tpropext,sorryAx\n")], 1, [("K11", "sorryAx")]),
    ("lean_no_tie", [(MODEL, "-- tie: tests/tiny.proof | _set(size_t) | ", "-- untied: ")], 1,
     [("K12", "no model its names rest on is tied to the body `_set(size_t)`")]),
    ("lean_other_stamp", [(MODEL, "| {stamp}", "| 000000000000")],
     1, [("K12", "read the model against the body again")]),
    ("lean_other_proof", [(MODEL, "-- tie: tests/tiny.proof |", "-- tie: tests/other.proof |")], 1,
     [("K12", "no model its names rest on is tied to the body `_set(size_t)`")]),
    ("lean_no_body", [("tests/tiny.proof", "_set's model stores its argument. [by P-caller]\n    body: _set(size_t) ",
                       "_set's model stores its argument. [by P-caller]\n    # was ")], 1,
     [("K12", "names no `body:`"), ("K12", "rests on `Sgcl.Tiny.set`, the model of `_set(size_t)`")]),
    # round 1 (D2): every model a cited theorem rests on, in whatever file, carries its tie and is read
    ("lean_rests_stale", [(MODEL, "theorem set_eq (n : Nat) : set n = n := rfl", "theorem set_eq (n : Nat) : set n = shown n := rfl"),
                          (MODEL, "namespace Sgcl.Tiny\n", "import Sgcl.Text\nnamespace Sgcl.Tiny\n"),
                          ("tests/lean/Sgcl.lean", None, "import Sgcl.Text\n"),
                          ("tests/lean/Sgcl/Text.lean", None, "namespace Sgcl.Tiny\n-- tie: tests/tiny.proof | _set(size_t) | "
                           "111111111111\ndef shown (n : Nat) : Nat := n\nend Sgcl.Tiny\n"),
                          ("tests/lean/axioms.log", "(Sgcl Sgcl.Tiny)", "(Sgcl Sgcl.Text Sgcl.Tiny)")], 1,
     [("K12", "Sgcl/Text.lean:2 ties `_set(size_t)` to 111111111111")]),
    ("lean_rests_other", [(MODEL, "theorem set_eq (n : Nat) : set n = n := rfl", "theorem set_eq (n : Nat) : set n = shown n := rfl"),
                          (MODEL, "namespace Sgcl.Tiny\n", "import Sgcl.Text\nnamespace Sgcl.Tiny\n"),
                          ("tests/lean/Sgcl.lean", None, "import Sgcl.Text\n"),
                          ("tests/lean/Sgcl/Text.lean", None, "namespace Sgcl.Tiny\n-- tie: tests/tiny.proof | _get() const | "
                           "111111111111\ndef shown (n : Nat) : Nat := n\nend Sgcl.Tiny\n"),
                          ("tests/lean/axioms.log", "(Sgcl Sgcl.Tiny)", "(Sgcl Sgcl.Text Sgcl.Tiny)")], 1,
     [("K12", "rests on `Sgcl.Tiny.shown`, the model of `_get() const`")]),
    ("lean_tie_unread", [(MODEL, "private theorem", "-- tie: tests/tiny.proof | _set(size_t) | {stamp}\n"
                          "def unused (n : Nat) : Nat := n\n\nprivate theorem")], 1,
     [("K12", "the tie of `_set(size_t)` above `Sgcl.Tiny.unused` is read by no `checked lean` step")]),
    ("lean_tie_loose", [(MODEL, "end Sgcl.Tiny", "-- tie: tests/tiny.proof | _set(size_t) | {stamp}\nend Sgcl.Tiny")], 1,
     [("K12", "stands above no definition")]),
    # round 1 (D1): the replay and the closed form
    ("lean_no_replay", [("tests/lean/axioms.log", "proof_lean: leanchecker replayed 2 modules (Sgcl Sgcl.Tiny): status 0\n", "")],
     1, [("K10", "does not say that leanchecker replayed")]),
    ("lean_not_replayed", [("tests/lean/axioms.log", "2 modules (Sgcl Sgcl.Tiny)", "1 modules (Sgcl)")], 1,
     [("K10", "lies in Sgcl.Tiny, which leanchecker did not replay")]),
    ("lean_import", [(MODEL, "namespace Sgcl.Tiny\n", "import Lean\nnamespace Sgcl.Tiny\n")], 1,
     [("K13", "Sgcl/Tiny.lean:2: `import Lean`")]),
    ("lean_lakefile", [("tests/lean/lakefile.toml", None, 'moreLeanArgs = ["-Ddebug.skipKernelTC=true"]\n')], 1,
     [("K13", "lakefile.toml:1: `[[lean_lib]]`")]),
    ("lean_probe", [("tests/lean/lakefile.toml", None, 'moreLeanArgs = ["-Ddebug.skipKernelTC=true"]\n'),
                    (MODEL, "namespace Sgcl.Tiny\n", "import Lean\nnamespace Sgcl.Tiny\n"),
                    (MODEL, "private theorem", "open Lean Elab Tactic in\nelab \"trust\" : tactic => do\n"
                     "  let g ← getMainGoal\n  g.assign (mkConst ``True.intro)\n\n"
                     "theorem zero_is_one : (0 : Nat) = 1 := by trust\n\nprivate theorem")], 1,
     [("K13", "`[[lean_lib]]`"), ("K13", "`import Lean`"), ("K13", "`elab`")]),
    ("lean_body_changed", [("sgcl/core/tiny.h", "{ _size = n; }", "{ _size = n + 0; }")], 1,
     [("K6", "_set(size_t)"), ("K6", "_set(size_t)")]),
    ("lean_sorry", [(WORDS, None, "namespace Sgcl.Extra\n-- sorry here is a comment\ndef note : String := \"sorry\"\n"
                     "theorem bad (n : Nat) : n = n + 0 := by sorry\nend Sgcl.Extra\n")], 1, [("K13", "`sorry`")]),
    ("lean_words", [(WORDS, None, "namespace Sgcl.Extra\npartial def spin (n : Nat) : Nat := spin n\n"
                     "theorem nd : 2 + 2 = 4 := by native_decide\n@[implemented_by spin] def other (n : Nat) : Nat := n\n"
                     "set_option debug.skipKernelTC true in\ntheorem s2 : 1 = 1 := rfl\nend Sgcl.Extra\n")], 1,
     [("K13", "`partial`"), ("K13", "`native_decide`"), ("K13", "`implemented_by`"), ("K13", "`debug`"),
      ("K13", "`skipKernelTC`"), ("K13", "the attribute `implemented_by spin`")]),
    ("lean_in_comment", [(WORDS, None, "namespace Sgcl.Extra\n/- axiom unsafe /- nested extern -/ admit -/\n"
                          "/-- a doc comment: sorry, partial -/\ndef s : String := \"native_decide \\\" axiom\"\n"
                          "def c : Char := '\"'\ndef d : String := \"unsafe\" -- extern\nend Sgcl.Extra\n")], 0, []),
    # round 2 (R1-1): the reader's log; the macros of caseC and caseD
    ("lean_no_reader", [("tests/lean/axioms.log", READER_LINE, "")], 1, [("K10", "reader wrote it")]),
    ("lean_no_statement", [("tests/lean/axioms.log", "statement\tSgcl.Tiny.set_eq\t", "statement-\tSgcl.Tiny.set_eq\t")],
     1, [("K10", "gives no statement of `Sgcl.Tiny.set_eq`")]),
    ("lean_macro_rules", [(MODEL, None, CASE_C)], 1,
     [("K13", "Sgcl/Tiny.lean:14: `macro`, a word"), ("K13", "Sgcl/Tiny.lean:20: `macro_rules`")]),
    ("lean_macro_high", [(MODEL, None, CASE_D)], 1,
     [("K13", "Sgcl/Tiny.lean:14: `macro`, a word"), ("K13", "Sgcl/Tiny.lean:20: `macro`, a word")]),
    # round 2 (R1-2): a `{` in a plain string hides nothing
    ("lean_brace", [(WORDS, None, "namespace Sgcl.Extra\ndef a : String := \"{\"\npartial def spin (n : Nat) : Nat := spin n\n"
                     "def b : String := \"}\"\nend Sgcl.Extra\n")], 1,
     [("K13", "Words.lean:3: `partial`"), ("K13", "Words.lean:2: a `{` in a string with no `}`")]),
    # round 2 (R1-3): a hypothesis the theorem's line does not show
    ("lean_variable", [(MODEL, "theorem set_eq", "class Trust : Prop where\n  ax : (0 : Nat) = 0\nvariable [Trust]\n\n"
                        "theorem set_eq")], 1, [("K13", "a `variable` other than")]),
    ("lean_hidden_inst", [("tests/lean/axioms.log", "binders\tSgcl.Tiny.set_eq\tdefault n -",
                           "binders\tSgcl.Tiny.set_eq\tinst inst\u271d Sgcl.Tiny.Trust; default n -")], 1,
     [("K14", "takes the instance `[inst\u271d : Sgcl.Tiny.Trust]`")]),
    ("lean_hidden_named", [("tests/lean/axioms.log", "binders\tSgcl.Tiny.set_eq\tdefault n -",
                            "binders\tSgcl.Tiny.set_eq\timplicit h -; default n -")], 1,
     [("K14", "takes the implicit binder `h`")]),
    # round 2 (R1-4): every definition of a file of models tied or marked
    ("lean_untied", [(MODEL, "theorem set_eq", "def helper (n : Nat) : Nat := n\n\ntheorem set_eq")], 1,
     [("K12", "`Sgcl.Tiny.helper`, a definition in a file of models, carries no tie")]),
    ("lean_untied_marked", [(MODEL, "theorem set_eq", "-- untied: a helper of the test\ndef helper (n : Nat) : Nat := n\n"
                             "def helper2 (n : Nat) : Nat := n -- untied: another\n\ntheorem set_eq")], 0, []),
    ("lean_rests_untied", [(MODEL, "theorem set_eq (n : Nat) : set n = n := rfl", "theorem set_eq (n : Nat) : set n = shown n := rfl"),
                           (MODEL, "namespace Sgcl.Tiny\n", "import Sgcl.Text\nnamespace Sgcl.Tiny\n"),
                           ("tests/lean/Sgcl.lean", None, "import Sgcl.Text\n"),
                           ("tests/lean/Sgcl/Text.lean", None, "namespace Sgcl.Tiny\ndef shown (n : Nat) : Nat := n\nend Sgcl.Tiny\n"),
                           ("tests/lean/axioms.log", "(Sgcl Sgcl.Tiny)", "(Sgcl Sgcl.Text Sgcl.Tiny)")], 1,
     [("K12", "Sgcl/Text.lean:2: `Sgcl.Tiny.shown`, a definition in a file of models, carries no tie")]),
    ("lean_mark_loose", [(MODEL, "end Sgcl.Tiny", "-- untied: nothing below\nend Sgcl.Tiny")], 1,
     [("K12", "an `-- untied:` mark that stands above no definition")]),
    ("lean_mark_and_tie", [(MODEL, "def set (n : Nat) : Nat := n", "def set (n : Nat) : Nat := n -- untied: and tied")], 1,
     [("K12", "carries a tie and an `-- untied:` mark")]),
    # round 3 (R2-1): the reader's line of round 2; an attribute that runs a program at an import; a `#` command
    # that evaluates
    ("lean_old_reader", [("tests/lean/axioms.log", READER_LINE, OLD_READER_LINE)], 1, [("K10", "reader wrote it")]),
    ("lean_round3_reader", [("tests/lean/axioms.log", READER_LINE, ROUND3_READER_LINE)], 1,
     [("K10", "reader wrote it")]),
    ("lean_round4_reader", [("tests/lean/axioms.log", READER_LINE, ROUND4_READER_LINE)], 1,
     [("K10", "reader wrote it")]),
    # round 6 (R5-1): the reader's line of round 5, which says nothing of the parser's reading
    ("lean_round5_reader", [("tests/lean/axioms.log", READER_LINE, ROUND5_READER_LINE)], 1,
     [("K10", "reader wrote it")]),
    ("lean_attribute", [(WORDS, None, "namespace Sgcl.Extra\n@[init] def setup : IO Unit := pure ()\n"
                         "@[simp] theorem s (n : Nat) : n + 0 = n := rfl\nend Sgcl.Extra\n")], 1,
     [("K13", "Words.lean:2: the attribute `init`")]),
    ("lean_hash_command", [(WORDS, None, "namespace Sgcl.Extra\n#check Nat\n#guard true\nend Sgcl.Extra\n")], 1,
     [("K13", "Words.lean:3: `#guard`")]),
    # round 3 (R2-3): a `'}'` in an interpolated term; round 4: a file that can be read two ways
    ("lean_interp_char", [(WORDS, None, "namespace Sgcl.Extra\ndef a : String := s!\"{ ('}'.toString ++ toString "
                           "(show Nat from sorry)) }\"\nend Sgcl.Extra\n")], 1,
     [("K13", "Words.lean:2: a `{...}` in a string holding `'`")]),
    # round 3 (R2-2): the statement takes another instance than the toolchain's for its notation
    ("lean_instance", [("tests/lean/axioms.log", "axioms\tSgcl.Tiny.set\t\n",
                        "instance\tSgcl.Tiny.set_eq\t(LE.{0} Nat)\tSgcl.Tiny.loose\naxioms\tSgcl.Tiny.set\t\n")], 1,
     [("K14", "`Sgcl.Tiny.set_eq` takes `Sgcl.Tiny.loose` for `(LE.{0} Nat)`, not the instance the toolchain gives")]),
    ("lean_argued", [("tests/tiny.sizes", None, "argued drop: _size - k -> L-lean\n")], 0, []),
]


def matches(found, want):
    left = list(found)
    for code, text in want:
        hit = next((l for l in left if l.startswith(code + " ") and text in l), None)
        if hit is None:
            return False
        left.remove(hit)
    return not left


def main():
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in sys.argv[1:]), [])
    extra, keep = [], None
    while args:
        a = args.pop(0)
        if a in ("--cxx", "--cxx-flags") and args:
            extra += [a, args.pop(0)]
        elif a == "--keep" and args:
            keep = os.path.abspath(args.pop(0))
        else:
            sys.exit("usage: proof_check_test.py [--cxx CXX] [--cxx-flags FLAGS] [--keep DIR]")
    sys.path.insert(0, os.path.join(TREE, "tools"))
    sys.dont_write_bytecode = True
    import proof_ast
    try:
        proof_ast.compiler(extra[extra.index("--cxx") + 1] if "--cxx" in extra else None, None)
    except proof_ast.Refused:
        print("proof_check_test: no clang: skipped")
        return 77
    work = keep or tempfile.mkdtemp(prefix="proof_check_test.")
    base = os.path.join(work, "base")
    write_tree(base)
    failures = []
    rc, found, out = run(base, ["--write"], extra)
    if rc != 0:
        failures.append("write: status %d\n%s" % (rc, out))
    # the model's tie line takes the stamp --write gave the step's body: its author has read the model against it
    with open(os.path.join(base, "tests/tiny.proof")) as f:
        stamp = re.search(r"L-lean checked lean[^\n]*\n\s*body: _set\(size_t\) ([0-9a-f]{12})", f.read()).group(1)
    edit(base, MODEL, "| 000000000000", "| " + stamp)
    for name, changes, want_rc, want in CASES:
        root = os.path.join(work, name)
        shutil.copytree(base, root)
        for rel, old, new in changes:
            edit(root, rel, old.replace("{stamp}", stamp) if old else old, new.replace("{stamp}", stamp))
        rc, found, out = run(root, [], extra)
        ok = rc == want_rc and matches(found, want)
        print("%-14s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: status %d (want %d), findings:\n  %s\nwant %s\n%s" % (name, rc, want_rc, "\n  ".join(found), want, out))
    root = os.path.join(work, "rewritten")
    shutil.copytree(base, root)
    edit(root, "sgcl/core/tiny.h", "{ _size = n; }", "{ _size = n + 0; }")
    run(root, ["--write"], extra)
    with open(os.path.join(root, "tests/tiny.proof")) as f:
        new = re.search(r"L-lean checked lean[^\n]*\n\s*body: _set\(size_t\) ([0-9a-f]{12})", f.read()).group(1)
    edit(root, MODEL, "| " + stamp, "| " + new)   # the model read against the changed body again
    rc, found, out = run(root, [], extra)
    print("%-14s %s" % ("rewritten", "ok" if rc == 0 and not found else "FAILED"))
    if rc != 0 or found:
        failures.append("rewritten: status %d\n%s" % (rc, out))
    root = os.path.join(work, "lean_no_log")
    shutil.copytree(base, root)
    rc, found, out = run(root, [], extra, log=False)
    ok = rc == 0 and not found and "axioms not read: no --lean-axioms" in out
    print("%-14s %s" % ("lean_no_log", "ok" if ok else "FAILED"))
    if not ok:
        failures.append("lean_no_log: status %d\n%s" % (rc, out))
    root = os.path.join(work, "refused")
    shutil.copytree(base, root)
    edit(root, "tests/tiny.proof", "header sgcl/core/tiny.h\n", "")
    rc, found, out = run(root, [], extra)
    print("%-14s %s" % ("refused", "ok" if rc == 2 else "FAILED"))
    if rc != 2:
        failures.append("refused: status %d (want 2)\n%s" % (rc, out))
    # steps of another proof carrying a premise (DESIGN 1574)
    rbase = os.path.join(work, "ref_base")
    shutil.copytree(base, rbase)
    for rel, text in R_FILES:
        with open(os.path.join(rbase, rel), "w") as f:
            f.write(text)
    edit(rbase, "tests/tiny.proof", R_CITE[0], R_CITE[1])
    edit(rbase, "tests/tiny.proof", "L-set argued: _set stores its argument. [by P-caller]",
         "L-set argued: _set stores its argument. [by P-caller, P-other]")
    rc, found, out = run(rbase, ["--write"], extra)
    if rc != 0:
        failures.append("ref write: status %d\n%s" % (rc, out))
    for name, changes, want_rc, want in REF_CASES:
        root = os.path.join(work, name)
        shutil.copytree(rbase, root)
        for rel, old, new in changes:
            edit(root, rel, old, new)
        rc, found, out = run(root, [], extra)
        ok = rc == want_rc and matches(found, want)
        print("%-18s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: status %d (want %d), findings:\n  %s\nwant %s\n%s" % (name, rc, want_rc, "\n  ".join(found), want, out))
    # --write renews a cited step's stamp: the author has read the changed step again
    root = os.path.join(work, "ref_rewrite")
    shutil.copytree(rbase, root)
    edit(root, "tests/other.proof", "one is one,", "one is two,")
    def step_line():
        with open(os.path.join(root, "tests/tiny.proof")) as f:
            m = re.search(r"step: R-one ([0-9a-f]{12})", f.read())
        return m.group(1) if m else None   # None: no stamp was written
    before = step_line()
    run(root, ["--write"], extra)
    after = step_line()
    rc, found, out = run(root, [], extra)
    ok = rc == 0 and not found and before is not None and after is not None and before != after
    print("%-18s %s" % ("ref_rewrite", "ok" if ok else "FAILED"))
    if not ok:
        failures.append("ref_rewrite: status %d, stamp %s -> %s\n%s" % (rc, before, after, out))
    # a class defined in a source file (DESIGN 1337)
    sbase = os.path.join(work, "src_base")
    shutil.copytree(base, sbase)
    for rel, text in P_FILES:
        os.makedirs(os.path.dirname(os.path.join(sbase, rel)), exist_ok=True)
        with open(os.path.join(sbase, rel), "w") as f:
            f.write(text)
    rc, found, out = run(sbase, ["--write"], extra, "tests/pouch.proof")
    if rc != 0:
        failures.append("src write: status %d\n%s" % (rc, out))
    for name, changes, want_rc, want in SOURCE_CASES:
        root = os.path.join(work, name)
        shutil.copytree(sbase, root)
        for rel, old, new in changes:
            edit(root, rel, old, new)
        rc, found, out = run(root, [], extra, "tests/pouch.proof")
        ok = rc == want_rc and matches(found, want)
        print("%-18s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: status %d (want %d), findings:\n  %s\nwant %s\n%s" % (name, rc, want_rc, "\n  ".join(found), want, out))
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    for f in failures:
        print(f)
    print("proof_check_test: %d of %d cases failed" % (len(failures), len(CASES) + 4 + len(SOURCE_CASES) + len(REF_CASES)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
