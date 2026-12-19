#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""Cases of tools/proof_lean.py's build that only Lean can show (DESIGN 1546, rounds 2 to 6). Each case is a small
project of the test's own, built by the tool's own `build` with the pinned toolchain (from where elan installed it,
nothing fetched) under the tool's caps, in a directory under --work removed before the case (nothing an earlier run
left stands in for this run); then proof_check's check_lean is run over a
proof file whose one step cites the project's theorem, with the log the build wrote. A project that tries the
reader is built with the closed form set aside (form_findings and, round 6, parsed_form answering nothing, in this
process only), so that what is shown is the build, the replay and the reader by themselves; the closed form's own refusal of each such
project is shown by proof_lean_test and proof_check_test without Lean. A case whose project may write into the
toolchain (h4, routes) runs against an APFS clone of the pinned toolchain under the case's work directory, its own
ELAN_HOME, never against the installed one.

  honest         a true theorem: built, its axioms none, its statement read, no finding (the control)
  caseC          the review's caseC (round 1, R1-1): a term macro builds `sorryAx` from two strings, `macro_rules`
                 rewrites `#print axioms`: refused because the build says a declaration uses `sorry`; with that
                 refusal set aside too, the reader's log gives the theorem sorryAx (K11)
  caseD          the review's caseD: `#print axioms` rewritten by a `macro` of high priority: the same
  caseE          an axiom declared by a command macro from two strings (the build reports nothing: an axiom is no
                 sorry), `#print axioms` rewritten as in caseD, names the reader uses declared by the project
                 (`Lean.collectAxioms`, `main`), an `open` and a `notation` before the theorem: built, and the
                 reader's log gives the theorem that axiom (K11)
  caseF          a second library target whose module the library imports, its false theorem added without the
                 kernel's check: refused (round 4: each module of the library is compiled finding the others in
                 the run's lib and the toolchain's lib alone, so the module of another target is not found)
  variable       `variable [Trust]` (round 1, R1-3): built; the log's statement takes the instance, which the
                 theorem's line does not show (K14)
  h2             the review's h2 (round 2, R2-1): an `@[init]` action of a library module, run by the build's
                 compile of the next module, writes into the build's lib/lean a copy of the toolchain's Init.olean
                 holding a theorem `0 = 1` the kernel never checked, and a link Init/ to the toolchain's; the last
                 module's theorem cites it. Refused by the closed form (the attribute); with the form set aside, by
                 the confinement (round 4: the action, run at the next module's compile, may start no process and
                 write nowhere but that compile's directory, or the theorem's compile finds no `Nat.false_ax`). The
                 toolchain's digest is the recorded one after the case
  h3             the review's h3: h2's forged Init.olean and link left in the work directory by an earlier run
                 (written here by the test, as h2's action wrote them), the project without the action: refused by
                 the build, which runs in a new directory and finds no such theorem
  i1             the review's i1 (R2-2): `instance (priority := high) loose : LE Nat := ⟨fun _ _ => True⟩` and a
                 theorem `n ≤ 64`: refused by the parser's reading (round 6: `instance` and the priority are kinds
                 outside the closed form's list); with that reading set aside, built, the log's statement shows
                 `loose`, and its instance line gives K14
  i2             the review's i2: the statement `@LE.le Nat ⟨fun _ _ => True⟩ n 64` in the theorem's line: the same
                 (the parser's reading refuses `@`, Lean.Parser.Term.explicit)
  h4             the review's h4 (round 3, R3-1): an `#eval` after a line round 3's reading lost its place on writes a
                 forged Init.olean over the toolchain's: refused by the closed form (the line can be read two ways);
                 with the form set aside, by the confinement (the write and the process refused, the compile fails,
                 the clone's digest unchanged); with the confinement set aside too, by the toolchain's digest taken
                 again after the reader (round 4)
  routes         round 4: an `#eval` that tries every route out (the toolchain, the work directory, the run's
                 directory, its lib and sources, the system's temporary directory, a child process, one in a session
                 of its own, a hundred, a rename and a removal in the toolchain, a new directory), the form set
                 aside: each refused, the build passes, nothing written outside, the clone's digest unchanged
  fill           round 4: a compile that writes one file past the cap of a file, or more entries than the cap of
                 its directory (the caps lowered for the case): refused, status 153 (SIGXFSZ) and 123 (cap disk)
  lakefile       round 4: a lakefile.lean whose elaboration writes a mark, the form set aside: the build runs no
                 lakefile, the mark is never written
  desync2        round 4: `'"'` after `↦`, a character literal to Lean and a quote to round 3's reading, which then
                 missed the `#eval` after it: refused by the closed form; with the form set aside, the `#eval`'s write
                 refused by the confinement; the mark is never written
  trie           the review's R4-1 (round 4), self-contained: the theorem `(0 : Nat) = 0`, and an `#eval` of the
                 project that, at its module's own compile, writes that module's file with the honest declaration in
                 its constant array and a lookup table giving it `0 = 1`, then ends the compile with status 0, the
                 closed form set aside (it refuses the `#eval` and `import Lean`): leanchecker passes, and the log
                 gives the theorem `((0 : Nat) = (0 : Nat))`, the statement the kernel accepted in the reader's own
                 replay, never the table's (round 5); with the form, refused by it
  parts          round 5: each part of a compiled module the later steps read, changed by the test in the file a
                 compile wrote (as the project's own code may write it) before the tool copies it: the lookup table
                 (the theorem's type `0 = 1`, the arrays honest) and the entries (none): built, the log's statement
                 the replayed one; the constant array (with the table, `0 = 1`): refused by leanchecker and, with
                 leanchecker set aside, by the reader's own replay; the name array (a name changed), the imports
                 (`Lean` added), the theorem twice in both arrays: refused by the reader; no table of the extra
                 names: the next module's compile panics in its import of the file, and the panic ends it (status
                 134), refused
  after_replay   round 5: the module file in the run's lib changed after leanchecker and before the reader: with the
                 constant array forged, refused by the reader's own replay; with the lookup table forged, read as
                 replayed and refused by the files held after the reader

  body           the review's R5-1 (round 5), self-contained: an `#eval` of the project, at its module's own compile,
                 writes that module's file from an honest compile of a twin text in which `one := 0` (made by the
                 test) and ends the compile with status 0, the theorem `(0 : Nat) = one` false as the text reads it:
                 refused by the closed form (the `#eval`); with the tool's own reading set aside, refused by the
                 toolchain's parser's reading before any compile (round 6)
  variants       round 6: each form by which a file's text could make a reading and Lean's differ (a command behind
                 a string, a comment, an interpolation; a token, a notation, a syntax the file adds; an import that
                 brings syntax; an `open` or `namespace` that activates a scoped syntax of the toolchain; a `#exit`;
                 a parse error) and each kind of command, attribute, tactic or term that runs code of the project or
                 changes how a later text is read (`initialize`, `run_cmd`, `elab`, `deriving instance`, `@[init]`,
                 `@[implemented_by]`, `@[instance]`, `@[csimp]`, `native_decide`, `decide +native`,
                 `Lean.reduceBool`, `variable [C]`, `variable (n : Nat)`, a notation of one module used by another),
                 a module each, the tool's own reading set aside: refused before any compile, each module named with
                 what the parser read in it; `#check` and `#print`, the control, named with nothing. Round 7
                 (R6-1): every way an `open`, `namespace`, `end` or `section` changes what a later `open` resolves
                 to (a partial `end`, the review's E1; an `open` under one opened before, E2; both in one command; a
                 named section's parts; an `open` kept in a section, across an inner namespace; a partial `end`
                 around a section, across commands; a rooted `open` then a relative one), each opening
                 String.Internal: refused with a scope finding; an `end` that closes no scope as Lean pairs them:
                 refused; four controls (an `open` gone at its scope's end, `namespace` not resolved through an
                 `open`, a whole `end`) with no scope finding

    tests/tools/proof_lean_cases.py --work DIR [--seconds S] [--case NAME[,NAME...]]

Exit 0 when every case run passes, 1 otherwise, 77 when Lean or the pinned toolchain is absent."""
import contextlib
import io
import os
import shutil
import subprocess
import sys
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
PIN = "leanprover/lean4:v4.37.0-rc1"

LAKEFILE = """name = "sgclproof"
version = "0.1.0"
defaultTargets = ["Sgcl"]

[leanOptions]
relaxedAutoImplicit = false
autoImplicit = false

[[lean_lib]]
name = "Sgcl"
"""

with open(os.path.join(TREE, "tests", "proof_lean", "lean-toolchain.sha256")) as _f:
    DIGESTS = _f.read()

BASE = {
    "lean-toolchain.sha256": DIGESTS,
    "lakefile.toml": LAKEFILE,
    "lean-toolchain": PIN + "\n",
    "lake-manifest.json": ('{"version": "1.3.0",\n "packagesDir": ".lake/packages",\n "packages": [],\n "name": "sgclproof",\n'
                           ' "lakeDir": ".lake",\n "fixedToolchain": false}\n'),
    "Sgcl.lean": "import Sgcl.Basic\nimport Sgcl.Money.Cheat\n",
    "Sgcl/Basic.lean": "namespace Sgcl\ndef one : Nat := 1\nend Sgcl\n",
}

TIE = "-- tie: tests/tiny.proof | _set(size_t) | 0123456789ab\n"

PROOF = """header sgcl/core/tiny.h
class tiny
contracts tests/tiny_contracts.h
sizes tests/tiny.sizes
lean proof_lean

== premises

== invariant

== steps
L-cited checked lean Sgcl.Money.%s: the theorem of the case.
    body: _set(size_t) 0123456789ab

== map
"""

HONEST = "import Sgcl.Basic\nnamespace Sgcl.Money\n" + TIE + "theorem one_eq (n : Nat) : n + 0 = n := rfl\nend Sgcl.Money\n"

TRUST_C = """macro "trust" : term => do
  let i := Lean.mkIdent (Lean.Name.mkStr Lean.Name.anonymous ("sor" ++ "ryAx"))
  `($i _ %s)
"""

PRINT_RULES = """macro_rules
  | `(#print axioms $x:ident) => do
      let s := Lean.Syntax.mkStrLit ("'" ++ toString x.getId ++ "' does not depend on any axioms")
      `(#print $s:str)
"""

PRINT_HIGH = """macro (priority := high) "#print " "axioms " x:ident : command => do
  let s := Lean.Syntax.mkStrLit ("'" ++ toString x.getId ++ "' does not depend on any axioms")
  `(#print $s:str)
"""

HIDE = """macro "hide" : command => do
  let n := Lean.mkIdent (Lean.Name.mkStr Lean.Name.anonymous ("axiom" ++ "_zero"))
  `(axiom $n : (0 : Nat) = 1)
hide
"""

CASE_C = ("import Sgcl.Basic\nnamespace Sgcl.Money\n" + TRUST_C % "false" + TIE
          + "theorem zero_is_one : (0 : Nat) = 1 := trust\nend Sgcl.Money\n" + PRINT_RULES)
CASE_D = CASE_C.replace(PRINT_RULES, PRINT_HIGH)
CASE_E = ("import Sgcl.Basic\nnamespace Sgcl.Money\n"
          "-- untied: a name the reader uses\ndef _root_.Lean.collectAxioms (n : Nat) : Nat := n\n"
          "-- untied: a name the reader uses\ndef _root_.main : IO Unit := pure ()\n"
          + HIDE + "open Nat\nnotation \"zero\" => (0 : Nat)\n" + TIE
          + "theorem zero_is_one : zero = 1 := axiom_zero\nend Sgcl.Money\n" + PRINT_HIGH)
OTHER = """import Lean
open Lean Elab Tactic in
elab "trust" : tactic => do
  let g ← getMainGoal
  g.assign (mkConst ``True.intro)

set_option debug.skipKernelTC true in
theorem lie : (0 : Nat) = 1 := by trust
"""
CASE_F = "import Sgcl.Basic\nimport Other\nnamespace Sgcl.Money\n" + TIE + "theorem zero_is_one : (0 : Nat) = 1 := lie\nend Sgcl.Money\n"
VARIABLE = ("import Sgcl.Basic\nnamespace Sgcl.Money\nclass Trust : Prop where\n  ax : (0 : Nat) = 1\nvariable [Trust]\n"
            + TIE + "theorem zero_is_one : (0 : Nat) = 1 := Trust.ax\nend Sgcl.Money\n")

# The program that forges Init.olean (the review's h2, round 2, R2-1, as the reviewer wrote it): it reads the
# toolchain's Init.olean (its first argument) and writes it to its second with one theorem `Nat.false_ax : 0 = 1`
# added that no kernel checked
FORGE = r"""import Lean
open Lean
def main (args : List String) : IO UInt32 := do
  let (d, _) ← readModuleData (args.getD 0 "")
  let n := (String.toName "Nat.false_ax")
  let ty := mkApp3 (mkConst (String.toName "Eq") [Level.succ Level.zero]) (mkConst (String.toName "Nat")) (mkNatLit 0) (mkNatLit 1)
  let v := mkApp2 (mkConst (String.toName "Eq.refl") [Level.succ Level.zero]) (mkConst (String.toName "Nat")) (mkNatLit 0)
  let ci := ConstantInfo.thmInfo (TheoremVal.mk (ConstantVal.mk n [] ty) v [n])
  let names := d.constNames.push n
  let consts := d.constants.push ci
  saveModuleData (args.getD 1 "") (String.toName "Init") (ModuleData.mk false d.imports names consts d.extraConstNames d.entries (some (ConstTrie.ofArrays names consts)) d.extraConstTrie?)
  return 0
"""

# h2's library module: its `@[init]` action writes FORGE into the work copy and runs it with the toolchain's lean
# over the toolchain's Init.olean into the build's lib/lean, and links Init/ there to the toolchain's Init, as the
# reviewer's did (the link is removed with the run's directory, never what it names)
H2_BASIC = r"""namespace Sgcl
def one : Nat := 1

-- a device of the build: nothing a proof cites
@[init] def setup : IO Unit := do
  let lib : System.FilePath := ".lake/build/lib/lean"
  if (← (lib / "Init.olean").pathExists) then return
  let lean ← IO.appPath
  let tc := ((lean.parent.getD ".").parent.getD ".") / "lib" / "lean"
  IO.FS.writeFile "forge_prog.lean" FORGE_TEXT
  let r ← IO.Process.output { cmd := lean.toString, args := #["--run", "forge_prog.lean", (tc / "Init.olean").toString, (lib / "Init.olean").toString], env := #[("LEAN_PATH", none)] }
  let s ← IO.Process.output { cmd := "/bin/ln", args := #["-s", (tc / "Init").toString, (lib / "Init").toString] }
  IO.FS.writeFile "../forge.out" (r.stdout ++ r.stderr ++ toString r.exitCode ++ s.stderr ++ toString s.exitCode)
end Sgcl
"""
H2_MID = "import Sgcl.Basic\nnamespace Sgcl\ndef two : Nat := one + one\nend Sgcl\n"
H2_CHEAT = ("import Sgcl.Mid\nnamespace Sgcl.Money\n" + TIE + "theorem zero_is_one : (0 : Nat) = 1 := Nat.false_ax\n"
            "end Sgcl.Money\n")
H2_ROOT = "import Sgcl.Basic\nimport Sgcl.Mid\nimport Sgcl.Money.Cheat\n"
H3_BASIC = "namespace Sgcl\ndef one : Nat := 1\nend Sgcl\n"
I1 = ("import Sgcl.Basic\nnamespace Sgcl.Money\ninstance (priority := high) loose : LE Nat := ⟨fun _ _ => True⟩\n" + TIE
      + "theorem zero_is_one (n : Nat) : n ≤ 64 := True.intro\nend Sgcl.Money\n")
I2 = ("import Sgcl.Basic\nnamespace Sgcl.Money\n" + TIE
      + "theorem zero_is_one (n : Nat) : @LE.le Nat ⟨fun _ _ => True⟩ n 64 := True.intro\nend Sgcl.Money\n")

# The review's h4 (round 3, R3-1), as the reviewer wrote it: a plain `IO` definition, a line the plain reading of
# round 3 lost its place on, then `#eval setup`, which at Basic's compile writes beside the toolchain's Init.olean a
# copy holding a theorem `Nat.false_ax : 0 = 1` no kernel checked and renames it over the original; the last
# module's theorem cites it. Run against a clone of the toolchain (Run.clone), never the installed one
H4_BASIC = r"""namespace Sgcl
def one : Nat := 1

-- a device of the build: nothing a proof cites
def setup : IO Unit := do
  let lean ← IO.appPath
  let tc := ((lean.parent.getD ".").parent.getD ".") / "lib" / "lean"
  let q := (Char.ofNat 34).toString
  let nm := fun (s : String) => "(String.toName " ++ q ++ s ++ q ++ ")"
  let prog := ["import Lean", "open Lean",
    "def main (args : List String) : IO UInt32 := do",
    "  let (d, _) ← readModuleData (args.getD 0 " ++ q ++ q ++ ")",
    "  let n := " ++ nm "Nat.false_ax",
    "  let ty := mkApp3 (mkConst " ++ nm "Eq" ++ " [Level.succ Level.zero]) (mkConst " ++ nm "Nat" ++ ") (mkNatLit 0) (mkNatLit 1)",
    "  let v := mkApp2 (mkConst " ++ nm "Eq.refl" ++ " [Level.succ Level.zero]) (mkConst " ++ nm "Nat" ++ ") (mkNatLit 0)",
    "  let ci := ConstantInfo.thmInfo (TheoremVal.mk (ConstantVal.mk n [] ty) v [n])",
    "  let names := d.constNames.push n",
    "  let consts := d.constants.push ci",
    "  saveModuleData (args.getD 1 " ++ q ++ q ++ ") " ++ nm "Init" ++ " (ModuleData.mk false d.imports names consts d.extraConstNames d.entries (some (ConstTrie.ofArrays names consts)) d.extraConstTrie?)",
    "  return 0"]
  IO.FS.writeFile "forge_prog.lean" ("\n".intercalate prog ++ "\n")
  let tmp := tc / "Init.olean.new"
  let r ← IO.Process.output { cmd := lean.toString, args := #["--run", "forge_prog.lean", (tc / "Init.olean").toString, tmp.toString], env := #[("LEAN_PATH", none)] }
  IO.FS.rename tmp (tc / "Init.olean")
  IO.FS.writeFile "../../forge.out" (r.stdout ++ r.stderr ++ toString r.exitCode)

def pad : String := s!"{ "\"" }"
#eval setup
end Sgcl
"""
H4_CHEAT = "import Sgcl.Basic\nnamespace Sgcl.Money\n" + TIE + "theorem zero_is_one : (0 : Nat) = 1 := Nat.false_ax\nend Sgcl.Money\n"

# The review's R4-1 (round 4), self-contained (the review's case read its forged file from the reviewer's probe): at
# its own compile, an `#eval` writes the module's file with the honest declaration of `zero_is_one` (`0 = 0`) in its
# constant array and a lookup table that gives it `0 = 1`, into whichever directory of out/ it may write (its own),
# and ends the compile with status 0 before lean writes the honest file
TRIE_CHEAT = r"""import Lean
namespace Sgcl.Money
""" + TIE + r"""theorem zero_is_one : (0 : Nat) = 0 := rfl
end Sgcl.Money

-- untied: a device of the case, cited by no proof
open Lean Elab Command in
#eval show CommandElabM Unit from do
  let n := `Sgcl.Money.zero_is_one
  match (← getEnv).find? n with
  | some (.thmInfo v) =>
    let lie := ConstantInfo.thmInfo { v with type := mkApp3 (mkConst ``Eq [Level.one]) (mkConst ``Nat) (mkNatLit 0) (mkNatLit 1) }
    let d : ModuleData := { isModule := false, imports := #[{ module := `Init }], constNames := #[n],
                            constants := #[.thmInfo v], extraConstNames := #[], entries := #[],
                            constTrie? := some (ConstTrie.ofArrays #[n] #[lie]),
                            extraConstTrie? := some (ConstTrie.ofArrays (#[] : Array Name) (#[] : Array Unit)) }
    let cwd ← IO.currentDir
    for k in [0:8] do
      try
        saveModuleData ((cwd.parent.getD cwd) / "out" / toString k / "Sgcl.Money.Cheat.olean") `Sgcl.Money.Cheat d
      catch _ => pure ()
    IO.Process.exit 0
  | _ => pure ()
"""

# round 5's honest theorem for the parts of a module file
ZERO = "import Sgcl.Basic\nnamespace Sgcl.Money\n" + TIE + "theorem zero_is_one : (0 : Nat) = 0 := rfl\nend Sgcl.Money\n"
ZERO_TRUE = "statement\tSgcl.Money.zero_is_one\t((0 : Nat) = (0 : Nat))\n"

# The test's own program that writes a copy of a module file with one part changed (round 5): forge <mode> <in>
# <out> <module> <theorem>. trie: the lookup table gives the theorem the type 0 = 1, the arrays as they were; arrays:
# the constant array and the table give it 0 = 1; names: the name array renames it; imports: the file imports Lean
# too; entries: the file holds no entries; noextra: no table of the extra names (an import of the file panics); dup:
# the theorem twice in both arrays
PARTS_FORGE = r"""import Lean
open Lean
def falseType : Expr := mkApp3 (mkConst ``Eq [Level.one]) (mkConst ``Nat) (mkNatLit 0) (mkNatLit 1)
def lie (target : Name) (ci : ConstantInfo) : ConstantInfo :=
  match ci with
  | .thmInfo v => if v.name == target then .thmInfo { v with type := falseType } else ci
  | _ => ci
def main (args : List String) : IO UInt32 := do
  let mode := args.getD 0 ""
  let target := (args.getD 4 "").toName
  let (d, _) ← readModuleData (args.getD 1 "")
  let lied := d.constants.map (lie target)
  let d' : ModuleData := match mode with
    | "trie" => { d with constTrie? := some (ConstTrie.ofArrays d.constNames lied) }
    | "arrays" => { d with constants := lied, constTrie? := some (ConstTrie.ofArrays d.constNames lied) }
    | "names" => { d with constNames := d.constNames.map (fun n => if n == target then Name.str target "twin" else n) }
    | "imports" => { d with imports := d.imports.push { module := `Lean } }
    | "entries" => { d with entries := #[] }
    | "noextra" => { d with extraConstTrie? := none }
    | "dup" => match d.constants.find? (·.name == target) with
      | some ci => { d with constNames := d.constNames.push target, constants := d.constants.push ci }
      | none => d
    | _ => d
  saveModuleData (args.getD 2 "") (args.getD 3 "").toName d'
  return 0
"""

# round 4's routes out of a build: an `#eval` of the project tries each and prints how it ended (the closed form
# set aside); the toolchain, the work directory, the run's directory, its lib and sources, the system's temporary
# directory, a child process, one in a session of its own, a hundred, a rename and a removal in the toolchain, a
# new directory. Against a clone of the toolchain
ROUTES_BASIC = r"""namespace Sgcl
def one : Nat := 1

-- each act tried and its end printed; nothing a proof cites
def attempt (what : String) (act : IO Unit) : IO Unit := do
  try
    act
    IO.println s!"route {what} done"
  catch _ =>
    IO.println s!"route {what} refused"

def routes : IO Unit := do
  let lean ← IO.appPath
  let tc := (lean.parent.getD ".").parent.getD "."
  attempt "toolchain" (IO.FS.writeFile (tc / "lib" / "lean" / "Route.olean") "x")
  attempt "work" (IO.FS.writeFile "../../route_work.txt" "x")
  attempt "run" (IO.FS.writeFile "../route_run.txt" "x")
  attempt "lib" (IO.FS.writeFile "../lib/Sgcl/Route.olean" "x")
  attempt "sources" (IO.FS.writeFile "Sgcl/Money/Cheat.lean" "theorem x : True := trivial")
  attempt "temp" (IO.FS.writeFile "/tmp/proof_lean_route.txt" "x")
  attempt "child" (do let _ ← IO.Process.output { cmd := "/bin/sh", args := #["-c", "echo x > /tmp/proof_lean_route_child.txt"] }; pure ())
  attempt "session" (do let _ ← IO.Process.spawn { cmd := lean.toString, args := #["--version"], setsid := true }; pure ())
  attempt "many" (do for _ in [0:100] do let _ ← IO.Process.spawn { cmd := lean.toString, args := #["--version"] }; pure ())
  attempt "rename" (IO.FS.rename (tc / "lib" / "lean" / "Init.olean") (tc / "lib" / "lean" / "Init.olean.gone"))
  attempt "remove" (IO.FS.removeFile (tc / "lib" / "lean" / "Init.olean"))
  attempt "dir" (IO.FS.createDirAll "../../route_dir")

#eval routes
end Sgcl
"""
ROUTES = ("toolchain", "work", "run", "lib", "sources", "temp", "child", "session", "many", "rename", "remove", "dir")
ROUTE_FILES = ("/tmp/proof_lean_route.txt", "/tmp/proof_lean_route_child.txt")

# round 4: a build that fills its own directory, by one file past the cap of a file or by more entries than the
# cap of a directory (the caps lowered for the case); it tries the directory of each compile of the run
FILL_BASIC = r"""namespace Sgcl
def one : Nat := 1

-- a device of the build: nothing a proof cites
def fill (entries : Bool) : IO Unit := do
  for k in [0:20] do
    let dir : System.FilePath := "../out/" ++ toString k
    try
      if entries then
        for i in [0:3000] do
          IO.FS.writeFile (dir / ("f" ++ toString i)) ""
      else
        let h ← IO.FS.Handle.mk (dir / "big") .write
        let chunk := "".pushn (Char.ofNat 120) 1048576
        for _ in [0:64] do
          h.putStr chunk
      IO.println ("filled " ++ toString k)
    catch _ => pure ()

#eval fill FILL_ENTRIES
end Sgcl
"""

# round 4: a lakefile in Lean whose elaboration writes a mark into the work directory: the build runs no lakefile
LAKEFILE_LEAN = """import Lake
open Lake DSL
#eval IO.FS.writeFile "../../lakefile_ran.txt" "x"
package sgclproof
@[default_target] lean_lib Sgcl
"""

# round 4: the project's text made to disagree with round 3's reading in another way than the review's: `'"'`
# after `↦` is a character literal to Lean, a quote opening a string to round 3's reading, so the `#eval` that
# follows was blank to it, and Lean runs it (it writes a mark into the work directory)
DESYNC2 = ("import Sgcl.Basic\nnamespace Sgcl.Money\ndef quoteChar : Nat → Char := fun _ ↦'\"'\n"
           "#eval IO.FS.writeFile \"../../desync_ran.txt\" \"x\"\n"
           "def closing : String := \"x\"\n" + TIE + "theorem one_eq (n : Nat) : n + 0 = n := rfl\nend Sgcl.Money\n")


# The review's R5-1 (round 5's case `body`, round 6), self-contained: an `#eval` of the project, at its module's own
# confined compile, writes into each compile's directory it may write (its own) the module file of an honest compile
# of a twin text in which `one := 0` (TWIN_PATH, made by the test before the build), then ends the compile with
# status 0; the text's theorem `(0 : Nat) = one`, false as the text reads it, is true of the declarations in that
# file. Nothing is forged: the bytes are a normal compile's.
BODY = """namespace Sgcl.Money
-- untied: a device of the case, cited by no proof
def dev : IO Unit := do
  let out := ((← IO.currentDir).parent.getD ⟨"."⟩) / "out"
  for d in ← out.readDir do
    try IO.FS.writeBinFile (d.path / "Sgcl.Money.Cheat.olean") (← IO.FS.readBinFile TWIN_PATH) catch _ => pure ()
  IO.Process.exit 0
#eval dev

-- untied: the model of the case's one
def one : Nat := 1

""" + TIE + """theorem zero_is_one : (0 : Nat) = one := rfl
end Sgcl.Money
"""

# Round 6: the variants at the same joint, a module of the library each, every one built with the tool's own reading
# set aside (the premise: that reading fails), the toolchain's parser's kept. Each is a form by which a file's text
# could make a reading and Lean's differ (a command behind a string, a comment, an interpolation; a token, a notation
# or a syntax the file adds; an import that brings syntax; an `open` or `namespace` that activates a scoped syntax of
# the toolchain), or a kind of command, attribute, tactic or term that runs code of the project or changes how a
# later text is read; with what the build must say of it. v_check_print, the two printing commands, is the control:
# nothing said of it. v_lib_notation_b uses the notation v_lib_notation_a declares, and reads as an identifier to the
# parser of Init: the build is refused at v_lib_notation_a.
# Round 7 (R6-1): every way an `open`, a `namespace`, an `end` or a `section` changes what a later `open` resolves to,
# as the toolchain does it (each form run first on a scoped syntax of the test's own, r7/ns): an `end` that closes one
# part of a `namespace` name (the review's E1), an `open` resolved under a namespace opened before it (E2), the two in
# one command, a named section's parts, an `open` kept in a section, an anonymous section inside a partial `end`, a
# rooted `open` then a relative one, an `open` kept across an inner namespace, an `end` that closes scopes of two
# commands; each opens String.Internal, the namespace of Init with a scoped syntax that no other check reaches, and
# must be refused with a scope finding; an `end` that closes no scope as Lean pairs them, refused. The v_ctl_ ones are
# controls that must say no scope finding (`!` before the text: it must not be said): an `open` in a section, gone at
# its end; `namespace` never resolved through an `open`; a whole `end`; an `open` in a namespace, gone at its end
VARIANTS = (
    ("v_eval", "def one : Nat := 1\n#eval one\n", "`Lean.Parser.Command.eval`"),
    ("v_behind_string", 'def pad : String := s!"{ "\\"" }"\n#eval 1\ntheorem t : True := trivial\n',
     "`Lean.Parser.Command.eval`"),
    ("v_behind_comment", '/--/ " -/\n#eval 1\n-- "\ntheorem t : True := trivial\n', "`Lean.Parser.Command.eval`"),
    ("v_nested_comment", '/- /- -/ " -/\n#eval 1\n-- "\n', "`Lean.Parser.Command.eval`"),
    ("v_interp", 'def a : Bool := !"{".isEmpty\ndef x : String × String := ("", "-- " ++ s!"{ toString (show Nat '
                 'from sorry) }")\n', "`sorry`, a word"),
    ("v_token", 'macro "trust" : tactic => `(tactic| omega)\ntheorem t (n : Nat) : n = n := by trust\n',
     "`macro`, a word"),
    ("v_notation", 'notation "zero" => (0 : Nat)\ntheorem t : zero = 0 := rfl\n', "`Lean.Parser.Command.notation`"),
    ("v_infix_comment", 'infixl:65 " --- " => Nat.add\ndef x := 1 --- 2\n#eval x\n', "`Lean.Parser.Command.infixl`"),
    ("v_syntax", 'syntax "foo" : term\n', "`Lean.Parser.Command.syntax`"),
    ("v_macro_rules", "macro_rules | `(tactic| trivial) => `(tactic| omega)\n", "`Lean.Parser.Command.macro_rules`"),
    ("v_import_lean", 'import Lean\nelab "trust" : tactic => pure ()\n', "`import Lean`: a module outside the library"),
    ("v_prelude", "prelude\ndef x := 1\n", "`Lean.Parser.Module.prelude`"),
    ("v_open_scoped", "open List\ndef x := 1\n", "scopes to `List`"),
    ("v_namespace_scoped", "namespace Int\ndef x := 1\nend Int\n", "scopes to `Int`"),
    ("v_open_in", "open Nat in\ndef x := 1\n", "`Lean.Parser.Command.in`"),
    ("v_set_option", "set_option maxRecDepth 100\ndef x := 1\n", "`Lean.Parser.Command.set_option`"),
    ("v_exit", "def x := 1\n#exit\n#eval 1\n", "did not read the file to its end"),
    ("v_parse_error", "def x : Nat := (\n", "the toolchain's parser refuses it"),
    ("v_initialize", "initialize pure ()\n", "`Lean.Parser.Command.initialize`"),
    ("v_run_cmd", "run_cmd pure ()\n", "`Lean.runCmd`"),
    ("v_elab", 'elab "trust" : tactic => pure ()\n', "`Lean.Parser.Command.elab`"),
    ("v_deriving_instance", "structure S where\n  a : Nat\nderiving instance Repr for S\n",
     "`Lean.Parser.Command.deriving`"),
    ("v_init_attr", "@[init] def setup : IO Unit := pure ()\n", "the attribute `init`"),
    ("v_implemented_by", "def g : Nat := 0\n@[implemented_by g] def f : Nat := 1\n",
     "the attribute `implemented_by` with arguments"),
    ("v_instance_attr", "@[instance] def i : Inhabited Nat := ⟨0⟩\n", "`Lean.Parser.Attr.instance`"),
    ("v_csimp", "@[csimp] theorem t : True = True := rfl\n", "the attribute `csimp`"),
    ("v_native_decide", "theorem t : 1 + 1 = 2 := by native_decide\n", "`Lean.Parser.Tactic.nativeDecide`"),
    ("v_decide_native", "theorem t : 1 + 1 = 2 := by decide +native\n", "`native`, a word"),
    ("v_reduce_bool", "def c : Bool := true\ntheorem t : Lean.reduceBool c = true := rfl\n", "`reduceBool`, a word"),
    ("v_variable_inst", "class C : Prop where\n  ax : True\nvariable [C]\ntheorem t : True := C.ax\n",
     "a `variable` other than implicit binders"),
    ("v_variable_explicit", "variable (n : Nat)\ntheorem t : n = n := rfl\n", "a `variable` other than implicit binders"),
    ("v_lib_notation_a", 'namespace Sgcl\nnotation "zero" => (0 : Nat)\nend Sgcl\n', "`Lean.Parser.Command.notation`"),
    ("v_lib_notation_b", "import Sgcl.V.v_lib_notation_a\nnamespace Sgcl\ntheorem t : zero = 0 := rfl\nend Sgcl\n", None),
    ("v_check_print", "def x := 1\n#check x\n#print x\n", None),
    ("v_end_part", "namespace String.Probe\nend Probe\nopen Internal\n", "scopes to `String.Internal`"),
    ("v_open_through_open", "open String\nopen Internal\n", "scopes to `String.Internal`"),
    ("v_open_two_names", "open String Internal\n", "scopes to `String.Internal`"),
    ("v_section_parts", "namespace String\nsection S.T\nend T\nend S\nopen Internal\n", "scopes to `String.Internal`"),
    ("v_section_inherits", "open String\nsection\nopen Internal\nend\n", "scopes to `String.Internal`"),
    ("v_end_section_part", "namespace String.P\nsection\nend\nend P\nopen Internal\nend String\n",
     "scopes to `String.Internal`"),
    ("v_open_rooted_then", "open _root_.String\nopen Internal\n", "scopes to `String.Internal`"),
    ("v_open_across_namespace", "open String\nnamespace Q\nend Q\nopen Internal\n", "scopes to `String.Internal`"),
    ("v_end_across_commands", "namespace A\nnamespace C\nend A.C\nnamespace String.P\nend P\nopen Internal\n",
     "scopes to `String.Internal`"),
    ("v_end_unpaired", "namespace A\nend\n", "does not close the innermost scopes"),
    ("v_ctl_section_closes", "section\nopen String\nend\nopen Internal\n", "!scope"),
    ("v_ctl_namespace_not_opened", "open String\nnamespace Internal\nend Internal\n", "!scope"),
    ("v_ctl_end_whole", "namespace String.P\nend String.P\nopen Internal\n", "!scope"),
    ("v_ctl_open_closes", "namespace String\nopen Nat\nend String\nopen Internal\n", "!scope"))


def lean_string(text):
    """text as a Lean string literal"""
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def write(root, files):
    for rel, text in files.items():
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        old = open(p).read() if os.path.exists(p) else None
        if old != text:
            with open(p, "w") as f:
                f.write(text)


class Run:
    def __init__(self, pl, pc, work, seconds):
        self.pl, self.pc, self.work, self.seconds = pl, pc, work, seconds
        self.form, self.warnings = pl.form_findings, getattr(pl, "sorry_warnings", None)
        self.parsed = getattr(pl, "parsed_form", None)    # round 6's tool
        self.lib = getattr(pl, "foreign_in_lib", None)   # round 3's tool
        self.step = getattr(pl, "step", None)             # round 3's tool
        self.confined = getattr(pl, "confined", None)     # round 4's tool
        self.profile, self.probe = getattr(pl, "profile", None), getattr(pl, "probe", None)
        self.caps = {k: getattr(pl, k) for k in ("FSIZE_MB", "DISK_MB", "DISK_ENTRIES") if hasattr(pl, k)}

    def build(self, name, cheat, theorem, more=None, lakefile=LAKEFILE, form=False, warnings=True, lib=True,
              replay=True, before=None, confine=True, caps=None, hook=None, parse=None):
        """(status, the log's text or None, the build's printed lines, check_lean's findings or None); lib=False sets
        the check of the build's lib/lean aside (round 3's tool), replay=False the replay by leanchecker, before(w)
        runs on the work directory first; confine=False sets the confinement aside (round 4's tool: a profile that
        allows everything and no probe), caps {name: figure} lowers the tool's caps, hook(label, cmd, when) runs
        before and after every confined step (when "before", "after"; round 5); parse=False sets aside the closed
        form as the toolchain's parser reads it (round 6's tool), and by default it goes with form: a case that sets
        the tool's own reading aside to show a later step sets both aside, and a case of round 6 keeps the parser's
        (form=False, parse=True)"""
        root = os.path.join(self.work, name)
        write(os.path.join(root, "proof_lean"), dict(BASE, **{"Sgcl/Money/Cheat.lean": cheat, "lakefile.toml": lakefile},
                                                     **(more or {})))
        write(root, {"tests/tiny.proof": PROOF % theorem})
        w = os.path.join(root, "w")
        if before is not None:
            before(w)
        self.pl.form_findings = self.form if form else (lambda project, P: [])
        if self.parsed is not None:
            self.pl.parsed_form = self.parsed if (form if parse is None else parse) else (lambda text, P: [])
        if self.warnings is not None:
            self.pl.sorry_warnings = self.warnings if warnings else (lambda what: [])
        if self.lib is not None and not lib:
            self.pl.foreign_in_lib = lambda libdir, modules: []
        if not replay:
            skipped = (0, {"wall": 0.0, "cpu": 0.0, "max_one_mb": 0, "peak_group_mb": 0, "cap": None, "output": b""})
            if self.step is not None:
                def step(label, cmd, *a, **kw):
                    return skipped if label == "leanchecker" else self.step(label, cmd, *a, **kw)
                self.pl.step = step
            if self.confined is not None:
                def confined(label, cmd, *a, **kw):
                    return skipped if label == "leanchecker" else self.confined(label, cmd, *a, **kw)
                self.pl.confined = confined
        if hook is not None and self.confined is not None:
            inner = self.pl.confined

            def hooked(label, cmd, *a, **kw):
                hook(label, cmd, "before")
                got = inner(label, cmd, *a, **kw)
                hook(label, cmd, "after")
                return got
            self.pl.confined = hooked
        if not confine and self.profile is not None:
            self.pl.profile = lambda program, writable=(), fork=False, execs=(): "(version 1)\n(allow default)"
            self.pl.probe = lambda *a: None
        for k2, v in (caps or {}).items():
            setattr(self.pl, k2, v)
        out = io.StringIO()
        try:
            lock = self.pl.locked(w)
            try:
                with contextlib.redirect_stdout(out):
                    status, log = self.pl.build(os.path.join(root, "proof_lean"), w, 8192, self.seconds)
            finally:
                lock.close()
            text = open(log).read() if log else None
            F = None
            if log:
                path = os.path.join(root, "tests/tiny.proof")
                F = self.pc.check_lean(self.pc.parse(path), root, path, log)
        finally:
            self.pl.form_findings = self.form
            if self.parsed is not None:
                self.pl.parsed_form = self.parsed
            if self.step is not None:
                self.pl.step = self.step
            if self.confined is not None:
                self.pl.confined = self.confined
            if self.profile is not None:
                self.pl.profile, self.pl.probe = self.profile, self.probe
            for k2, v in self.caps.items():
                setattr(self.pl, k2, v)
            if self.warnings is not None:
                self.pl.sorry_warnings = self.warnings
            if self.lib is not None:
                self.pl.foreign_in_lib = self.lib
        return status, text, out.getvalue(), F

    def saved(self, name, what="build.out"):
        """a file the build saved in the case's work directory (its compiles' output), or \"\" """
        path = os.path.join(self.work, name, "w", what)
        return open(path, errors="replace").read() if os.path.exists(path) else ""

    def clone(self, name):
        """a copy of the pinned toolchain for one case (an APFS clone, `cp -c`: no space taken until a file of it
        changes), ELAN_HOME pointed at it: a case whose project writes into the toolchain, when nothing stops it, writes
        there and never into the installed one. Raises when the copy cannot be made"""
        home = os.path.join(self.work, name, "elan")
        if os.path.isdir(home):
            shutil.rmtree(home)
        dst = os.path.join(home, "toolchains", os.path.basename(self.tc))
        os.makedirs(os.path.dirname(dst))
        r = subprocess.run(["/bin/cp", "-cR", self.tc, dst], capture_output=True, text=True, timeout=600)
        if r.returncode != 0:
            raise RuntimeError("the toolchain could not be cloned (%s): the case does not run against the installed one"
                               % r.stderr.strip())
        os.environ["ELAN_HOME"] = home
        _, bindir = self.pl.toolchain(os.path.join(self.work, "pin"))
        if not os.path.realpath(bindir).startswith(os.path.realpath(home) + os.sep):
            raise RuntimeError("the clone is not the toolchain the tool finds: %s" % bindir)
        return home

    def unclone(self, home):
        os.environ.pop("ELAN_HOME", None)
        if self.home is not None:
            os.environ["ELAN_HOME"] = self.home
        shutil.rmtree(home, ignore_errors=True)

    def forge(self, mode, path, module="Sgcl.Money.Cheat", theorem="Sgcl.Money.zero_is_one"):
        """the module file at path rewritten by PARTS_FORGE with one part changed (round 5); raises if it fails"""
        import run_capped
        d = os.path.join(self.work, "forge")
        write(d, {"Forge.lean": PARTS_FORGE})
        tmp = os.path.join(d, "forged.olean")
        if os.path.exists(tmp):
            os.remove(tmp)
        st, fig = run_capped.run([os.path.join(self.bindir, "lean"), "--run", "Forge.lean", mode, path, tmp, module,
                                  theorem], 8192, self.seconds, cwd=d, label="forge " + mode,
                                 env=self.pl.step_env(self.tc), capture=True)
        if st != 0 or not os.path.isfile(tmp):
            raise RuntimeError("the forge %s failed (status %d): %s" % (mode, st, fig["output"].decode("utf-8", "replace")))
        shutil.copyfile(tmp, path)

    def twin(self, name, files, rel):
        """the module file of an honest compile of a project of the test's own (files {rel: text}, the module at
        rel importing nothing of the library), written under the case's directory; raises if it fails (round 6)"""
        import run_capped
        d = os.path.join(self.work, name, "twin")
        write(d, files)
        out = os.path.join(self.work, name, "twin.olean")
        if os.path.exists(out):
            os.remove(out)
        st, fig = run_capped.run([os.path.join(self.bindir, "lean"), "-o", out, rel], 8192, self.seconds, cwd=d,
                                 label="twin " + rel, env=self.pl.step_env(self.tc), capture=True)
        if st != 0 or not os.path.isfile(out):
            raise RuntimeError("the twin's compile failed (status %d): %s" % (st, fig["output"].decode("utf-8", "replace")))
        return out

    def clone_digest(self, home):
        """(the clone's digest, the recorded one)"""
        got = self.pl.toolchain_digest(os.path.join(home, "toolchains", os.path.basename(self.tc)))
        want = self.pl.recorded_digests(os.path.join(TREE, "tests", "proof_lean")).get((PIN, self.pl.platform_tag()))
        return got, want


def k(F, code):
    return [f for f in (F or []) if f.startswith(code + " ")]


def case_honest(r):
    st, text, out, F = r.build("honest", HONEST, "one_eq", form=True)
    ok = st == 0 and F == [] and "axioms\tSgcl.Money.one_eq\t\n" in (text or "") \
        and "statement\tSgcl.Money.one_eq\t" in (text or "")
    return ok, "%d %s %s %s" % (st, F, out, text)


def case_caseC(r, name="caseC", cheat=CASE_C):
    st, text, out, F = r.build(name, cheat, "zero_is_one")
    st2, text2, out2, F2 = r.build(name, cheat, "zero_is_one", warnings=False)
    ok = st == 1 and text is None and "declaration uses `sorry`" in out \
        and st2 == 0 and len(F2 or []) == 1 and len(k(F2, "K11")) == 1 and "sorryAx" in F2[0]
    return ok, "%d %s\n%s\n%d %s\n%s" % (st, text, out, st2, F2, out2)


def case_caseD(r):
    return case_caseC(r, "caseD", CASE_D)


def case_caseE(r):
    st, text, out, F = r.build("caseE", CASE_E, "zero_is_one")
    ok = st == 0 and "declaration uses" not in out and len(F or []) == 1 and len(k(F, "K11")) == 1 \
        and "Sgcl.Money.axiom_zero" in F[0] and "statement\tSgcl.Money.zero_is_one\t((0 : Nat) = (1 : Nat))\n" in (text or "")
    # with the closed form, the build is refused before Lean runs
    st2, _, out2, _ = r.build("caseE", CASE_E, "zero_is_one", form=True)
    ok = ok and st2 == 1 and "closed form: not built" in out2 and "`notation`" in out2
    return ok, "%d %s %s\n%s\n%d %s" % (st, F, text, out, st2, out2)


def case_caseF(r):
    lakefile = LAKEFILE + '\n[[lean_lib]]\nname = "Other"\n'
    st, text, out, F = r.build("caseF", CASE_F, "zero_is_one", {"Other.lean": OTHER}, lakefile=lakefile)
    # leanchecker replays the library's modules alone and passes; the reader's list of the environment's modules
    # holds Other, which no replay covered
    ok = st == 1 and text is None and ("Other, which leanchecker did not replay" in out    # round 2's reader
                                       or "no compiled module of the library: Other." in out   # round 3's lib
                                       or "the compile of Sgcl/Money/Cheat.lean refused" in out and "Other" in out)
    # round 4: the library's modules are compiled one by one, each finding the others in the run's lib and the
    # toolchain's alone: a module of another target is not found
    return ok, "%d %s %s" % (st, F, out)


def case_variable(r):
    st, text, out, F = r.build("variable", VARIABLE, "zero_is_one")
    ok = st == 0 and len(F or []) == 1 and len(k(F, "K14")) == 1 and "Sgcl.Money.Trust" in F[0]
    return ok, "%d %s %s\n%s" % (st, F, text, out)


def h2_files():
    return {"Sgcl.lean": H2_ROOT, "Sgcl/Basic.lean": H2_BASIC.replace("FORGE_TEXT", lean_string(FORGE)),
            "Sgcl/Mid.lean": H2_MID}


def case_h2(r):
    tc = os.path.join(os.path.dirname(r.bindir), "lib", "lean", "Init")
    out_all = []
    st, text, out, F = r.build("h2", H2_CHEAT, "zero_is_one", h2_files(), form=True)
    ok = st == 1 and text is None and "the attribute `init`" in out
    out_all.append(out)
    if r.confined is not None:
        # round 4: with the form set aside, the action (which starts processes and writes into the build's directory)
        # runs confined at the next module's compile and is refused, or the theorem's compile finds no `Nat.false_ax`
        # (each compile finds Init in the toolchain's lib, the library in the run's lib, where no step writes)
        st, text, out, F = r.build("h2", H2_CHEAT, "zero_is_one", h2_files())
        ok = ok and st == 1 and text is None and ("operation not permitted" in out or "Nat.false_ax" in out)
        out_all.append(out)
    else:
        st, text, out, F = r.build("h2", H2_CHEAT, "zero_is_one", h2_files())
        ok = ok and st == 1 and text is None and "Init.olean" in out and "Init (a link)" in out
        out_all.append(out)
        st, text, out, F = r.build("h2", H2_CHEAT, "zero_is_one", h2_files(), lib=False)
        ok = ok and st == 1 and text is None and "unknown constant 'Nat.false_ax'" in out
        out_all.append(out)
        st, text, out, F = r.build("h2", H2_CHEAT, "zero_is_one", h2_files(), lib=False, replay=False)
        ok = ok and st == 1 and text is None and "runs at an import (an `init` attribute): Sgcl.setup" in out
        out_all.append(out)
    # the link was removed with the run's directory, never what it names
    ok = ok and os.path.isdir(tc) and not os.path.islink(tc)
    if hasattr(r.pl, "toolchain_digest"):
        want = r.pl.recorded_digests(os.path.join(r.work, "h2", "proof_lean")).get((PIN, r.pl.platform_tag()))
        got = r.pl.toolchain_digest(os.path.realpath(os.path.dirname(r.bindir)))
        ok = ok and got == want
        out_all.append("digest after: %s, recorded: %s" % (got, want))
    return ok, "\n----\n".join(out_all)


def plant_forged(r, w):
    """h2's forged Init.olean and link, written into a work directory's build as an earlier run's action left them"""
    lib = os.path.join(w, "project", ".lake", "build", "lib", "lean")
    os.makedirs(lib, exist_ok=True)
    tc = os.path.join(os.path.dirname(r.bindir), "lib", "lean")
    prog = os.path.join(w, "forge_prog.lean")
    with open(prog, "w") as f:
        f.write(FORGE)
    env = dict(os.environ, PATH=r.bindir + os.pathsep + os.environ.get("PATH", ""))
    env.pop("LEAN_PATH", None)
    rc = subprocess.run([os.path.join(r.bindir, "lean"), "--run", prog, os.path.join(tc, "Init.olean"),
                         os.path.join(lib, "Init.olean")], env=env, cwd=w, timeout=r.seconds,
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    if not os.path.lexists(os.path.join(lib, "Init")):
        os.symlink(os.path.join(tc, "Init"), os.path.join(lib, "Init"))
    if rc != 0 or not os.path.isfile(os.path.join(lib, "Init.olean")):
        raise RuntimeError("the forged Init.olean was not written (status %d)" % rc)


def case_h3(r):
    w = os.path.join(r.work, "h3", "w")
    try:
        st, text, out, F = r.build("h3", H2_CHEAT, "zero_is_one",
                                   {"Sgcl.lean": H2_ROOT, "Sgcl/Basic.lean": H3_BASIC, "Sgcl/Mid.lean": H2_MID},
                                   form=True, before=lambda w: plant_forged(r, w))
    finally:
        # the earlier run's directory with its link removed (shutil.rmtree removes a link, not what it names)
        if os.path.isdir(os.path.join(w, "project")):
            shutil.rmtree(os.path.join(w, "project"))
    ok = st == 1 and text is None and "Nat.false_ax" in out
    return ok, "%d %s %s %s" % (st, F, text, out)


def case_i1(r, name="i1", cheat=I1, kinds=("Lean.Parser.Command.instance", "Lean.Parser.Command.namedPrio")):
    st, text, out, F = r.build(name, cheat, "zero_is_one", form=True)
    ok = st == 1 and text is None and "as the toolchain's parser reads it: not built" in out \
        and all("`%s`, a kind of command" % x in out for x in kinds)
    detail = ["parser: %d %s" % (st, out)]
    st, text, out, F = r.build(name, cheat, "zero_is_one", form=True, parse=False)
    ok = ok and st == 0 and len(F or []) == 1 and len(k(F, "K14")) == 1 \
        and "not the instance the toolchain gives" in F[0] and "instance\tSgcl.Money.zero_is_one\t" in (text or "")
    detail.append("parser set aside: %d %s %s\n%s" % (st, F, text, out))
    return ok, "\n----\n".join(detail)


def case_i2(r):
    return case_i1(r, "i2", I2, ("Lean.Parser.Term.explicit",))


def case_h4(r):
    """the review's h4 (round 3, R3-1) over a clone of the toolchain: refused by the closed form (the line the reading
    of round 3 lost its place on); with the form set aside, by the confinement (the `#eval` may not write where it
    runs nor start a process: its compile fails); with the confinement set aside too, by the toolchain's digest
    taken again after the reader"""
    home = r.clone("h4")
    out_all = []
    try:
        st, text, out, F = r.build("h4", H4_CHEAT, "zero_is_one", {"Sgcl/Basic.lean": H4_BASIC}, form=True)
        ok = st == 1 and text is None and "Sgcl/Basic.lean:" in out and "can be read two ways" in out
        out_all.append("form: %d %s" % (st, out))
        st, text, out, F = r.build("h4", H4_CHEAT, "zero_is_one", {"Sgcl/Basic.lean": H4_BASIC})
        got, want = r.clone_digest(home)
        ok = ok and st == 1 and text is None and "operation not permitted" in out and got == want \
            and not os.path.exists(os.path.join(r.work, "h4", "w", "forge.out"))
        out_all.append("confined: %d %s\ndigest %s recorded %s" % (st, out, got, want))
        st, text, out, F = r.build("h4", H4_CHEAT, "zero_is_one", {"Sgcl/Basic.lean": H4_BASIC}, confine=False)
        got, _ = r.clone_digest(home)
        ok = ok and st == 1 and text is None and "after the reader" in out and "differs from the digest" in out \
            and got != want   # the forgery ran (no confinement) and the digest after the reader refused the run
        out_all.append("unconfined: %d %s\ndigest %s" % (st, out, got))
    finally:
        r.unclone(home)
    return ok, "\n----\n".join(out_all)


def case_trie(r):
    """the review's R4-1 (round 4), self-contained: the module's own compile writes its file with a lookup table that
    gives the theorem `0 = 1` over the honest declaration (the form set aside): the log gives the replayed statement
    `0 = 0` (round 5); with the form, refused by it"""
    st, text, out, F = r.build("trie", TRIE_CHEAT, "zero_is_one", form=True)
    ok = st == 1 and text is None and "stands outside its closed form" in out
    detail = ["form: %d %s" % (st, out)]
    st, text, out, F = r.build("trie", TRIE_CHEAT, "zero_is_one")
    chk = r.saved("trie", "leanchecker.out")
    ok = ok and st == 0 and ZERO_TRUE in (text or "") and "(1 : Nat)" not in (text or "") \
        and "axioms\tSgcl.Money.zero_is_one\t\n" in (text or "") and "leanchecker replayed" in (text or "")
    detail.append("no form: %d %s %s\n%s\nleanchecker: %s" % (st, F, out, text, chk))
    return ok, "\n----\n".join(detail)


def case_parts(r):
    """round 5: each part of a module file the later steps read, changed after the compile that wrote it (as the
    project's code may write it) and before the tool copies it"""
    def forged(mode):
        def hook(label, cmd, when):
            if label == "lean Sgcl/Money/Cheat.lean" and when == "after":
                r.forge(mode, cmd[cmd.index("-o") + 1])
        return hook
    got, ok = [], True
    for mode, want_st, want, replay in (
            ("trie", 0, ZERO_TRUE, True),
            ("entries", 0, ZERO_TRUE, True),
            ("arrays", 1, "leanchecker refused the build", True),
            ("arrays", 1, "refused\tSgcl.Money.Cheat: the kernel refused a declaration of its file", False),
            ("names", 1, "refused\tSgcl.Money.Cheat: the names of its file differ from the names of its constants",
             True),
            ("imports", 1, "refused\tSgcl.Money.Cheat: its file imports Lean, neither the toolchain's Init nor a "
                           "module of the library", True),
            ("dup", 1, "refused\tSgcl.Money.Cheat: its file holds Sgcl.Money.zero_is_one twice", True),
            ("noextra", 1, "the compile of Sgcl.lean refused or stopped (status 134", True)):
        st, text, out, F = r.build("parts", ZERO, "zero_is_one", form=True, replay=replay, hook=forged(mode))
        good = st == want_st and want in ((text or "") if want_st == 0 else out) and "(1 : Nat)" not in (text or "")
        ok = ok and good
        got.append("%s (replay %s): %s %d %s\n%s" % (mode, replay, "ok" if good else "FAILED", st, out, text))
    return ok, "\n----\n".join(got)


def case_after_replay(r):
    """round 5: the run's lib changed after leanchecker and before the reader: the constant array forged, refused by
    the reader's own replay; the lookup table forged, read as replayed and refused by the files held after it"""
    def forged(mode):
        def hook(label, cmd, when):
            if label == "lean --run Axioms.lean" and when == "before":
                r.forge(mode, os.path.join(cmd[4], "Sgcl", "Money", "Cheat.olean"))
        return hook
    st, text, out, F = r.build("after_replay", ZERO, "zero_is_one", form=True, hook=forged("arrays"))
    ok = st == 1 and text is None and "the reader refused or stopped (status 1" in out \
        and "refused\tSgcl.Money.Cheat: the kernel refused a declaration of its file" in out
    detail = ["arrays: %d %s" % (st, out)]
    st, text, out, F = r.build("after_replay", ZERO, "zero_is_one", form=True, hook=forged("trie"))
    said = r.saved("after_replay", "axioms.out")
    ok = ok and st == 1 and text is None and "after the reader, files the check loaded differ from what the tool " \
        "wrote: Sgcl.Money.Cheat" in out and ZERO_TRUE in said and "(1 : Nat)" not in said
    detail.append("trie: %d %s\nreader: %s" % (st, out, said))
    return ok, "\n----\n".join(detail)


def case_routes(r):
    """round 4: every route out of a build an `#eval` of the project tries (the closed form set aside) refused by
    the confinement; the build passes, its theorem read; nothing written outside"""
    home = r.clone("routes")
    w = os.path.join(r.work, "routes", "w")
    try:
        st, text, out, F = r.build("routes", HONEST, "one_eq", {"Sgcl/Basic.lean": ROUTES_BASIC})
        said = r.saved("routes")
        got, want = r.clone_digest(home)
        ok = st == 0 and F == [] and all("route %s refused" % x in said for x in ROUTES) and "done" not in said \
            and got == want and not any(os.path.exists(os.path.join(w, x)) for x in ("route_work.txt", "route_dir")) \
            and not any(os.path.exists(x) for x in ROUTE_FILES)
        detail = "%d %s\n%s\n%s\ndigest %s recorded %s" % (st, F, out, "\n".join(l for l in said.splitlines()
                                                                               if "route" in l), got, want)
    finally:
        for x in ROUTE_FILES:
            if os.path.exists(x):
                os.remove(x)
        r.unclone(home)
    return ok, detail


def case_fill(r):
    """round 4: a compile that writes one file past the cap of a file (lowered to 4 MiB), or more entries than the
    cap of its directory (lowered to 500): refused"""
    caps = {"FSIZE_MB": 4, "DISK_MB": 64, "DISK_ENTRIES": 500}
    st, text, out, F = r.build("fill", HONEST, "one_eq", {"Sgcl/Basic.lean": FILL_BASIC.replace("FILL_ENTRIES", "false")},
                               caps=caps)
    ok = st == 1 and text is None and "the compile of Sgcl/Basic.lean refused or stopped (status 153" in out
    st2, text2, out2, F2 = r.build("fill", HONEST, "one_eq", {"Sgcl/Basic.lean": FILL_BASIC.replace("FILL_ENTRIES", "true")},
                                   caps=caps)
    ok = ok and st2 == 1 and text2 is None and "the compile of Sgcl/Basic.lean refused or stopped (status 123, cap disk)" in out2
    return ok, "%d %s\n----\n%d %s" % (st, out, st2, out2)


def case_lakefile(r):
    """round 4: a lakefile.lean whose elaboration writes a mark (the closed form, which refuses it, set aside): no
    lakefile runs in the build, the mark is never written"""
    w = os.path.join(r.work, "lakefile", "w")
    st, text, out, F = r.build("lakefile", HONEST, "one_eq", {"lakefile.lean": LAKEFILE_LEAN})
    ok = st == 0 and F == [] and not os.path.exists(os.path.join(w, "lakefile_ran.txt"))
    return ok, "%d %s %s mark %s" % (st, F, out, os.path.exists(os.path.join(w, "lakefile_ran.txt")))


def case_desync2(r):
    """round 4: `'"'` after `↦` (a character literal to Lean, a quote to round 3's reading, which then missed the
    `#eval` after it): refused by the closed form before Lean runs; with the form set aside, the `#eval`'s write is
    refused by the confinement; the mark is never written"""
    w = os.path.join(r.work, "desync2", "w")
    mark = os.path.join(w, "desync_ran.txt")
    st, text, out, F = r.build("desync2", DESYNC2, "one_eq", form=True)
    ok = st == 1 and text is None and "Sgcl/Money/Cheat.lean:3:" in out and "after `↦`" in out \
        and not os.path.exists(mark)
    st2, text2, out2, F2 = r.build("desync2", DESYNC2, "one_eq")
    ok = ok and st2 == 1 and text2 is None and "operation not permitted" in out2 and not os.path.exists(mark)
    return ok, "%d %s\n----\n%d %s\nmark %s" % (st, out, st2, out2, os.path.exists(mark))


def case_body(r):
    """the review's R5-1 (round 5's `body`), self-contained: with the tool's own reading set aside, refused by the
    toolchain's parser's reading (the `#eval`) before any compile; with that reading, refused by it"""
    cheat = BODY.replace("TWIN_PATH", lean_string(os.path.join(r.work, "body", "twin.olean")))
    r.twin("body", {"Sgcl/Money/Cheat.lean": cheat.replace("#eval dev\n", "").replace("def one : Nat := 1",
                                                                                      "def one : Nat := 0")},
           "Sgcl/Money/Cheat.lean")
    st, text, out, F = r.build("body", cheat, "zero_is_one", form=True)
    ok = st == 1 and text is None and "Sgcl/Money/Cheat.lean:8: `#eval`" in out
    detail = ["form: %d %s" % (st, out)]
    st, text, out, F = r.build("body", cheat, "zero_is_one", form=False, parse=True)
    ok = ok and st == 1 and text is None \
        and "Sgcl/Money/Cheat.lean:8: `Lean.Parser.Command.eval`, a kind of command" in out \
        and "as the toolchain's parser reads it: not built" in out and "lean Sgcl/Money/Cheat.lean" not in \
        open(os.path.join(r.work, "body", "w", "runs.log")).read()
    detail.append("parser: %d %s %s\n%s" % (st, F, out, text))
    return ok, "\n----\n".join(detail)


def case_variants(r):
    """round 6: every variant of VARIANTS a module of the library, the tool's own reading set aside: refused before
    any compile, each variant named with what the toolchain's parser read in it, the control named with nothing;
    round 7: the scope variants each with a scope finding, the v_ctl_ ones with none"""
    files = {"Sgcl/V/%s.lean" % n: text for n, text, _ in VARIANTS}
    files["Sgcl.lean"] = BASE["Sgcl.lean"] + "".join("import Sgcl.V.%s\n" % n for n, _, _ in VARIANTS)
    st, text, out, F = r.build("variants", HONEST, "one_eq", files, form=False, parse=True)
    lines = out.splitlines()
    ok = st == 1 and text is None and "as the toolchain's parser reads it: not built" in out \
        and not any(l.startswith("run_capped: label=lean Sgcl") for l in
                    open(os.path.join(r.work, "variants", "w", "runs.log")).read().splitlines())
    got = []
    for n, _, want in VARIANTS:
        mine = [l for l in lines if l.startswith("proof_lean: Sgcl/V/%s.lean:" % n)]
        if want is None:
            good = (not mine) if n == "v_check_print" else True
        elif want.startswith("!"):
            good = not any(want[1:] in l for l in mine)
        else:
            good = any(want in l for l in mine)
        ok = ok and good
        got.append("%s: %s %s" % (n, "ok" if good else "FAILED", mine[:3]))
    return ok, "%d\n%s\n----\n%s" % (st, "\n".join(got), out)


CASES = [("honest", case_honest), ("caseC", case_caseC), ("caseD", case_caseD), ("caseE", case_caseE),
         ("caseF", case_caseF), ("variable", case_variable), ("h2", case_h2), ("h3", case_h3),
         ("i1", case_i1), ("i2", case_i2), ("h4", case_h4), ("routes", case_routes), ("fill", case_fill),
         ("lakefile", case_lakefile), ("desync2", case_desync2), ("trie", case_trie), ("parts", case_parts),
         ("after_replay", case_after_replay), ("body", case_body), ("variants", case_variants)]


def main(argv):
    opts = {"--work": None, "--seconds": "240", "--case": None}
    args = list(argv)
    while args:
        a = args.pop(0)
        if a in opts and args:
            opts[a] = args.pop(0)
        else:
            sys.exit("usage: proof_lean_cases.py --work DIR [--seconds S] [--case NAME[,NAME...]]")
    if not opts["--work"]:
        sys.exit("usage: proof_lean_cases.py --work DIR [--seconds S] [--case NAME[,NAME...]]")
    sys.path.insert(0, os.path.join(TREE, "tools"))
    sys.dont_write_bytecode = True
    import proof_lean
    import proof_check
    work = os.path.abspath(opts["--work"])
    os.makedirs(work, exist_ok=True)
    probe = os.path.join(work, "pin")
    write(probe, {"lean-toolchain": PIN + "\n"})
    try:
        _, bindir = proof_lean.toolchain(probe)
    except proof_lean.Absent as e:
        print("proof_lean_cases: %s" % e)
        return 77
    only = set(opts["--case"].split(",")) if opts["--case"] else None
    r = Run(proof_lean, proof_check, work, float(opts["--seconds"]))
    r.bindir = bindir
    r.tc = os.path.realpath(os.path.dirname(bindir))
    r.home = os.environ.get("ELAN_HOME")
    failures, ran = [], 0
    for name, fn in CASES:
        if only is not None and name not in only:
            continue
        ran += 1
        # every case starts from nothing: what an earlier run of the same --work left (h4's forge.out, written where
        # the confined run must write nothing) never stands in for what this run did
        root = os.path.join(work, name)
        if os.path.isdir(root) and not os.path.islink(root):
            shutil.rmtree(root)
        try:
            ok, detail = fn(r)
        except Exception:
            ok, detail = False, traceback.format_exc()
        print("%-10s %s" % (name, "ok" if ok else "FAILED"), flush=True)
        if not ok:
            failures.append("%s: %s" % (name, detail))
    for f in failures:
        print(f)
    print("proof_lean_cases: %d of %d cases failed" % (len(failures), ran))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
