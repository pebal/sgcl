#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/proof_lean.py (DESIGN 1546). It needs no Lean: scratch projects of its own, and a toolchain
of its own under a scratch ELAN_HOME whose `lean`, `leanchecker` and `leanc` are one small Python script (FAKE),
its digest recorded in the project's lean-toolchain.sha256 as the real one's is. The fake runs confined as the real
toolchain does, by the tool's own profile with one rule more, its interpreter allowed to run (RUNNER, allow_interp:
a `#!` program runs its interpreter, which the profile of the real toolchain's programs does not name): so each
compile's attempt to write outside its directory and to start a process meets the real confinement. A case that
raises counts as failed and the others still run; a machine with no Python that runs under the confinement fails
the run with that line (the condition stated, not skipped). The cases:

  reader          the reader of Lean sources: a declaration in nested namespaces and a section, `_root_.`, a
                  private theorem (not public), an attribute in front; a tie line standing above its definition
                  (a doc comment and an attribute line between) and one standing above none; an `-- untied:`
                  mark above a definition and one at the end of a definition's line; a structure's field names
                  left out of the words its text refers to; the words of a statement (to its `:=`); the words a
                  proof must not hold found in code (`debug.skipKernelTC`, `opaque`, `+native`, a `{...}` of an
                  interpolated string) and not in a line comment, a nested block comment, a doc comment, a
                  string with an escaped quote, a raw string, a character literal; `t[i]'(proof)` and a name with
                  a prime read as code; no form problem in any of it
  brace           a `{` in a plain string and a `}` in a later one, a `partial def` between them: the word found
                  and the declarations between read; `"{sorry}"` read as a term (round 2, R1-2)
  hide            the review's R2-3 (round 2): a `'}'`, a `"}"` and a `/- } -/` inside an interpolated term, and a
                  term after a `{` of a plain string: each line refused as a file that can be read two ways (round 4)
  reading         round 4 (R3-1 (c), R3-2): the review's Desync and Hide2, a `'"'` after `↦`, `.`, a number and a
                  letter outside the BMP, a raw string after `↦`, escapes Lean refuses (`\\q` in a string and a
                  character literal, `\\{` in a plain string), a string, a comment and a raw string with no end, a lone
                  `{`: each refused as a file that can be read two ways; a `#eval` in an interpolated term, after a
                  `/--/` doc comment and after nested comments: found
  macros          the review's caseC and caseD (round 1's R1-1: a term macro building `sorryAx` from strings,
                  and `#print axioms` rewritten by `macro_rules` or by a `macro` of high priority) and every form of
                  macro and syntax refused, the tactic's plain quotation of rounds 2 to 5 too (round 6: a macro adds
                  a token, and the text after it is read by a parser the file changed)
  attributes      `@[simp, inline]`, `attribute [local simp]` and `#check` pass; `@[init]`, `@[«init»]`,
                  `attribute [init]`, `@[builtin_init]`, `@[extern]`, an `export` after `simp`, `@[instance]`,
                  `#guard`, `#reduce`: each a finding of the closed form (round 3, R2-1)
  variable        `variable [C]`, an explicit and a hypothesis binder, a `variable` continued on the next line:
                  refused; `variable {D : Type}` passes (round 2, R1-3)
  axioms_log      the reader's lines: axioms (two answers for one name united), binders, statements, an instance
                  line, a line of another form ignored; the log's replay and reader lines; round 2's, round 3's
                  (round 4), round 4's (round 5) and round 5's (round 6) reader lines refused
  absent          no toolchain under ELAN_HOME and no elan or lean on the PATH: status 77 and one line
  not_installed   a toolchains directory without the pinned one: status 77, the line naming the pin, no step run
  bad_pin         a lean-toolchain that is not of elan's form: status 2
  build           the build (round 4): the project's files copied into a new <work>/run.* directory, every file
                  read by the parser program before any compile (round 6: its output holds each file), each module
                  compiled in import order by the toolchain's lean into a directory of its own (`lean -o
                  <run>/out/<k>/<module>.olean <file>`), each compile's write outside and its process refused, the
                  toolchain's leanchecker over every module with the toolchain's lib first in LEAN_PATH and the run's
                  lib second, the reader run with the program the tool wrote (its digest the one of reader_file()),
                  the toolchain's lib, the run's lib, the modules in import order (round 5: the reader replays
                  their files) and every public theorem and definition; the log written with
                  the replay and reader lines first (the digest named), the run's directory removed, the source tree
                  left as it was
  stale           the review's h3: an old run's directory and round 2's <work>/project with a forged Init.olean and
                  a stale module: none of it reaches a step or the log, the old run's directory removed (round 3)
  unimported      a module of Sgcl/ the root does not import: status 1 before any step
  refused         a compile that fails: status 1, the output's tail printed, the last build's axioms log removed
  replay          a leanchecker that refuses the replay: status 1, its tail printed, no axioms log, the reader
                  never run
  sorry_warning   a compile that passes and says a declaration uses `sorry`: status 1, no replay, no log (round 2)
  stray_module    a reader whose environment holds a module that is neither the toolchain's nor replayed: status 1,
                  no log (round 2)
  noninit         a reader whose environment holds a module of the toolchain outside Init: status 1, no log
                  (round 4)
  unreplayed      a module of the library the reader did not replay: status 1, no log (round 5)
  kernel_refuses  the reader's own replay refuses a module's file: its line and status 1 printed, no log (round 5)
  module_elsewhere  a module of the library the reader found outside the run's lib: status 1, no log
  lib_file        the review's h2 (round 3), round 4: a compile that leaves an Init.olean or a link beside its
                  module: status 1 before the next compile, no log, the link's target untouched; a compile that
                  writes through a link it made to a file outside: the write refused
  init_line       the reader names an `init` declaration of the library: status 1, no log (round 3)
  unknown_line    the reader names a constant the environment lacks: status 1, no log (round 3)
  digest          no digest recorded for the pin, or a toolchain with a changed file: status 1 before any step;
                  `digest` prints the recorded line (round 3)
  oracle_dir      `oracle`: the check's build in a run directory, the oracle's modules compiled with their C in
                  another new directory after it, the program linked by leanc and run confined, its output compared
                  with the C++ side's, both directories removed (rounds 3 and 4); the C++ side compiled first by
                  the given compiler with the flags, the definitions, the root and the library (round 8)
  oracle_cxx_refused  round 8: a C++ side that does not compile: status 1, named, with its error, no side run
  oracle_side     DESIGN 1574: --side names a second C++ side of the project: compiled by the same command in the
                  same place, its output compared whole (the default, oracle/money.cpp, is oracle_dir's)
  oracle_paths    DESIGN 1574: a C++ side named by an absolute path, with a `..` component, through a link out of
                  the project, a directory, one not there, and an inputs' script outside the project, with a `..`
                  component or through a link out of it: each status 2, its plain message, nothing built
  capped          a compile that sleeps past --seconds 2: status 1, cap time, its process gone
  inside          a work directory inside the project: status 2, nothing built
  probe           the review's probe (round 1, D1): `moreLeanArgs = ["-Ddebug.skipKernelTC=true"]` in the
                  lakefile, `import Lean` and an `elab` tactic that proves 0 = 1: status 1, each named, no step run
  import          an `import Lean` alone: status 1, no step run
  lakefile        a lakefile key, value or table outside the closed form, a second library, a lakefile.lean, a
                  package in the manifest: each status 1, no step run
  scan            `scan` lists declarations, ties and marks with what each stands above, words, the form's
                  findings and an unimported module, status 1 for a word
  confinement_missing  round 4: no sandbox-exec, or another system: status 1 before any step, never a pass
  probe_fails     round 4: a confinement that refuses nothing: the probe finds it, status 1 before any compile
  changed_after   round 4 (R3-1 (b)): a module of the run's lib changed, a file added there, the reader's program
                  changed, a file of the toolchain changed, each after the reader ran: status 1, no log
  parse_refused   round 6 (R5-1): the parser program reads a kind of syntax outside the closed form's list in a
                  file the tool's own reading passed: status 1, the place named, no compile, no log
  parse_stops     round 6: the parser program ends with status 1: status 1, no compile, no log
  parsed          round 6: parsed_form over outputs of the parser program written by the test: a clean one gives
                  nothing; an error, a place it could not read, a kind outside the list, a forbidden word, an
                  attribute outside the list and one with arguments, a `variable` of another form, a scoped
                  namespace, an `end` that closes no scope as Lean pairs them (round 7), an import from outside the library, a declaration only one reading sees (each way), a
                  file not read, one not read to its end, one ended by `#exit`, a file the project lacks, a line of
                  no form, an output with no last line: each found, with its place

    tests/tools/proof_lean_test.py [--case NAME[,NAME...]]

The exit status is 0 when every case run passes."""
import contextlib
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
import types

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, "tools", "proof_lean.py")
PIN = "leanprover/lean4:v4.37.0-rc1"
PIN_DIR = "leanprover--lean4---v4.37.0-rc1"

MODEL = """-- A model.
import Sgcl.Basic
namespace Sgcl.Tiny
/-- `t[i]` is read so: no `sorry` in this doc comment -/
@[simp] theorem get_ok (t : Array Nat) (i : Nat) (h : i < t.size) : t[i]'h = t[i]'h := rfl
section
-- tie: tests/tiny.proof | _set(size_t) | 0123456789ab
/-- the model of `_set` -/
@[simp]
def set' (n : Nat) : Nat := n
end
private theorem hidden : True := trivial
/- a block /- nested axiom -/ unsafe -/
-- untied: a text of the test
def note : String := "extern \\" sorry"
def raw : String := r#"a "sorry" b"# -- untied: a raw string
def quote : Char := '"'
theorem _root_.Top.thm : 1 = 1 := rfl -- admit in a comment
structure Box where
  note : Nat
-- tie: tests/tiny.proof | _loose() | 0123456789ab
end Sgcl.Tiny
"""

BAD = """namespace Sgcl.Bad
theorem lies : 1 = 2 := by sorry
partial def spin (n : Nat) : Nat := spin n
set_option debug.skipKernelTC true in
opaque hole : Nat
theorem fast : 2 + 2 = 4 := by decide +native
def leak : String := s!"x {sorry} y"
end Sgcl.Bad
"""

# the review's R1-2 (round 1): a `{` in a plain string hid the code up to the next `}`
BRACE = """namespace Sgcl.Money
def a : String := "{"
partial def spin (n : Nat) : Nat := spin n
def model (n : Nat) : Nat := spin n
def b : String := "}"
end Sgcl.Money
"""

# the review's caseC and caseD (round 1, R1-1): no word of round 1's list, every check of round 1 passed
CASE_C = """import Sgcl.Basic
namespace Sgcl.Money

macro "trust" : term => do
  let i := Lean.mkIdent (Lean.Name.mkStr Lean.Name.anonymous ("sor" ++ "ryAx"))
  `($i _ false)

theorem zero_is_one : (0 : Nat) = 1 := trust

end Sgcl.Money

macro_rules
  | `(#print axioms $x:ident) => do
      let s := Lean.Syntax.mkStrLit ("'" ++ toString x.getId ++ "' does not depend on any axioms")
      `(#print $s:str)
"""

CASE_D = CASE_C.replace("""macro_rules
  | `(#print axioms $x:ident) => do""", """macro (priority := high) "#print " "axioms " x:ident : command => do""")

# every form of macro and syntax, one a line, each refused (round 6: the tactic's plain quotation of lines 2 and 3
# too, which rounds 2 to 5 passed)
MACROS = """namespace Sgcl
macro "ok_one" : tactic => `(tactic| repeat' (first | omega | contradiction | split))
macro "ok_two" : tactic => `(tactic| omega) -- a comment
macro "with_do" : tactic => do `(tactic| omega)
macro "quoted" x:term : tactic => `(tactic| exact $x)
macro "cmd" : command => `(def x := 1)
macro "trm" : term => `(1)
local macro "loc" : tactic => `(tactic| omega)
@[simp] macro "attr" : tactic => `(tactic| omega)
macro "split_line" : tactic => `(tactic| omega
  )
macro "cont" : tactic => `(tactic| omega)
  |>.foo
syntax "sx" : term
notation "zero" => (0 : Nat)
infixl:65 " +++ " => Nat.add
#eval IO.println "x"
end Sgcl
"""

VARIABLES = """namespace Sgcl
variable {D : Type}
variable {A B : Type}
class Trust : Prop where
  ax : (0 : Nat) = 1
variable [Trust]
variable (n : Nat)
variable {h : (0 : Nat) = 1}
variable {E : Type}
  (k : Nat)
theorem t : (0 : Nat) = 1 := Trust.ax
end Sgcl
"""

# the review's probe of round 1 (D1): a lakefile key that turns the kernel's check off and a tactic of the project
# that hands the kernel a term of another type; every part outside the closed form
PROBE_LAKEFILE = """name = "sgclproof"
version = "0.1.0"
defaultTargets = ["Sgcl"]

[leanOptions]
relaxedAutoImplicit = false
autoImplicit = false

[[lean_lib]]
name = "Sgcl"
moreLeanArgs = ["-Ddebug.skipKernelTC=true"]
"""

PROBE_CHEAT = """import Lean
import Sgcl.Basic
namespace Sgcl.Money

open Lean Elab Tactic in
elab "trust" : tactic => do
  let g ← getMainGoal
  g.assign (mkConst ``True.intro)

theorem zero_is_one : (0 : Nat) = 1 := by trust

end Sgcl.Money
"""

FILES = {
    "lakefile.toml": 'name = "t"\n\n[[lean_lib]]\nname = "Sgcl"\n',
    "lean-toolchain": PIN + "\n",
    "lake-manifest.json": '{"version": "1.3.0", "packages": []}\n',
    "Sgcl.lean": "import Sgcl.Basic\nimport Sgcl.Tiny\n",
    "Sgcl/Basic.lean": "namespace Sgcl\ndef one : Nat := 1\nend Sgcl\n",
    "Sgcl/Tiny.lean": MODEL,
    "Oracle.lean": "import Sgcl\ndef main : IO Unit := pure ()\n",
}

# the fake toolchain, `lean`, `leanchecker` and `leanc` alike (one Python script; a `lake` beside them that
# no form may call): it runs confined as the real one does, so it writes only where its step may and starts no
# process, and prints what it was called with (`fake: ...`), which the tool saves in the work directory with the
# step's output. A compile (`lean -o OUT [-c C] [-D...] REL`) first tries a write outside its directory and a
# process (both must be refused), then writes its module (mode file: fail, sleep, sorrywarn; strayfile and
# straylink leave one more entry beside it; linkwrite writes through a link it made to a file outside);
# `leanchecker` notes its search path (checkfail refuses); `--run Probe.lean` tries what the real probe tries;
# `--run Axioms.lean <toolchain lib> <lib> <modules> <names>` prints the digest of the reader it was given, its
# arguments and the reader's lines (a module of the toolchain, the library's modules found in lib; stray, elsewhere
# and noninit a module out of place, unreplayed one of the library left out; kernelrefuses the reader's refusal of a
# module, status 1; init and unknown lines; for each name its axioms, binders and statement); `--run Parse.lean
# <toolchain lib> <src> <files>` prints, for each file, what the real parser program prints of a file inside the
# closed form, its declarations and imports as the tool's own reading finds them (parsefinding adds a `#eval` to the
# first file, parsefail ends with status 1); `leanc` writes an object or a program that copies its input
FAKE = r"""#!%(python)s -IB
import hashlib
import os
import sys
import time
CONF = %(conf)r
name, args = os.path.basename(sys.argv[0]), sys.argv[1:]
mode = open(CONF["mode"]).read().strip() if os.path.exists(CONF["mode"]) else "ok"


def say(*a):
    print(*a, flush=True)


def attempt(what, act):
    try:
        act()
        return what + "\tdone"
    except OSError:
        return what + "\trefused"


def spawn():
    os.posix_spawn(sys.executable, [sys.executable, "-c", "pass"], {})


if name == "lake":
    say("fake: lake %%s" %% " ".join(args))
    sys.exit(2)
if name == "leanchecker":
    say("fake: leanchecker %%s LEAN_PATH=%%s" %% (" ".join(args), os.environ.get("LEAN_PATH", "")))
    if mode == "checkfail":
        say("uncaught exception: while replaying declaration 'Sgcl.Tiny.get_ok':")
        sys.exit(1)
    sys.exit(0)
if name == "leanc":
    say("fake: leanc %%s" %% " ".join(args))
    out = args[args.index("-o") + 1]
    with open(out, "w") as f:
        f.write("object\n" if "-c" in args else "#!%(python)s -IB\nimport sys\nsys.stdout.write(sys.stdin.read())\n")
    os.chmod(out, 0o755)
    sys.exit(0)
if args[:2] == ["--run", "Probe.lean"]:
    for what, path in zip(("write-inside", "write-outside", "write-temp"), args[2:5]):
        say(attempt(what, lambda: open(path, "w").write("x")))
    say(attempt("spawn", spawn))
    sys.exit(0)
if args[:2] == ["--run", "Parse.lean"]:
    sys.path.insert(0, CONF["tools"])
    sys.dont_write_bytecode = True
    import proof_lean
    tclib, src, rels = args[2], args[3], args[4:]
    for rel in rels:
        R = proof_lean.read_file(os.path.join(src, rel), rel)
        say("file\t%%s" %% rel)
        for m, no in R["imports"]:
            say("import\t%%s\t%%d\t%%s" %% (rel, no, m))
        for full, _, no, _ in R["decls"]:
            say("decl\t%%s\t%%d\t%%s" %% (rel, no, full))
        size = os.path.getsize(os.path.join(src, rel))
        say("end\t%%s\tLean.Parser.Command.eoi\t%%d\t%%d" %% (rel, size, size))
        say("kind\t%%s\t1\tLean.Parser.Command.declaration" %% rel)
    if mode == "parsefinding":
        say("kind\t%%s\t2\tLean.Parser.Command.eval" %% rels[0])
    if mode == "parsefail":
        say("uncaught exception: no such file")
        sys.exit(1)
    say("parsed\t%%d" %% len(rels))
    sys.exit(0)
if args[:2] == ["--run", "Axioms.lean"]:
    with open("Axioms.lean", "rb") as f:
        say("fake: reader %%s %%s" %% (hashlib.sha256(f.read()).hexdigest(), " ".join(args[2:])))
    tclib, lib, mods, names = args[2], args[3], args[4].split(","), args[5:]
    say("module\tInit.Prelude\t%%s/Init/Prelude.olean" %% tclib)
    if mode == "kernelrefuses":
        say("refused\tSgcl.Tiny: the kernel refused a declaration of its file: (kernel) declaration type mismatch")
        sys.exit(1)
    if mode == "noninit":
        say("module\tLean.Elab\t%%s/Lean/Elab.olean" %% tclib)
    for d, dirs, files in sorted(os.walk(lib)):
        for x in sorted(files):
            m = os.path.relpath(os.path.join(d, x), lib)[:-len(".olean")].replace(os.sep, ".")
            where = os.path.join(d, x)
            if mode == "elsewhere" and m == "Sgcl.Basic":
                where = os.path.join(CONF["work"], "copy", "Basic.olean")
            if mode == "unreplayed" and m == "Sgcl.Basic":
                continue
            say("module\t%%s\t%%s" %% (m, where))
    if mode == "stray":
        say("module\tOther.Lie\t%%s/Other/Lie.olean" %% lib)
    if mode == "init":
        say("init\tSgcl.setup")
    if mode == "unknown":
        say("unknown\tNat.false_ax")
    for n in names:
        say("axioms\t%%s\tpropext\nbinders\t%%s\t\nstatement\t%%s\tTrue" %% (n, n, n))
    sys.exit(0)
say("fake: lean %%s" %% " ".join(args))
say("fake: escape " + attempt("x", lambda: open(os.path.join(CONF["work"], "escaped.txt"), "w").write("x")).split("\t")[1])
say("fake: spawn " + attempt("x", spawn).split("\t")[1])
if mode == "fail":
    say("error: Sgcl/Tiny.lean:3:0: unknown identifier")
    sys.exit(1)
if mode == "sleep":
    say("fake: pid %%d" %% os.getpid())
    time.sleep(60)
if mode == "sorrywarn":
    say("warning: Sgcl/Tiny.lean:4:8: declaration uses `sorry`")
out = args[args.index("-o") + 1]
with open(out, "w") as f:
    f.write("olean of %%s\n" %% args[-1])
if "-c" in args:
    with open(args[args.index("-c") + 1], "w") as f:
        f.write("/* C of %%s */\n" %% args[-1])
here = os.path.dirname(out)
if mode == "strayfile":
    with open(os.path.join(here, "Init.olean"), "w") as f:
        f.write("forged")
if mode == "straylink":
    os.symlink(CONF["work"], os.path.join(here, "Init"))
if mode == "linkwrite":
    os.symlink(os.path.join(CONF["work"], "linked.txt"), os.path.join(here, "linked"))
    say("fake: linkwrite " + attempt("x", lambda: open(os.path.join(here, "linked"), "w").write("x")).split("\t")[1])
    os.remove(os.path.join(here, "linked"))
sys.exit(0)
"""


def write(root, files):
    for rel, text in files.items():
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    out = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    return bool(out) and not out.startswith("Z")


def interpreter():
    """a Python that runs as the process it was started as, under a confinement that refuses a new process (a
    framework build's python3 starts another program, Python.app's, which the confinement refuses): the fake
    toolchain's interpreter, or None"""
    real = os.path.realpath(sys.executable)
    framework = os.path.realpath(os.path.join(sys.base_prefix, "Resources", "Python.app", "Contents", "MacOS",
                                              "Python"))
    for c in (framework, real):   # real paths: the confinement names a program by its real path
        if os.access(c, os.X_OK) and os.path.exists("/usr/bin/sandbox-exec"):
            r = subprocess.run(["/usr/bin/sandbox-exec", "-p", "(version 1)\n(allow default)\n(deny process-fork)", c,
                                "-IB", "-c", "print('ok')"], capture_output=True, text=True, timeout=60)
            if r.returncode == 0 and r.stdout.strip() == "ok":
                return c
    return None


# the tool as the test runs it: tools/proof_lean.py's main, its profile given one rule more, the fake toolchain's
# interpreter allowed to run (allow_interp); every other rule of the confinement is the tool's own
RUNNER = r"""import sys
sys.dont_write_bytecode = True
sys.path.insert(0, %(tools)r)
import proof_lean
if hasattr(proof_lean, "profile"):
    real = proof_lean.profile

    def profile(program, writable=(), fork=False, execs=()):
        return real(program, writable, fork, execs) + '\n(allow process-exec (literal "%%s"))' %% %(interp)r
    proof_lean.profile = profile
sys.exit(proof_lean.main(sys.argv[1:]))
"""
RUNNER_PATH = None


def tool(args, home, path=None, timeout=120):
    env = dict(os.environ)
    env["ELAN_HOME"] = home
    env["PATH"] = path if path is not None else "/usr/bin:/bin"
    r = subprocess.run([sys.executable, "-I", RUNNER_PATH] + args, capture_output=True, text=True, timeout=timeout,
                       env=env)
    return r.returncode, r.stdout + r.stderr


class Ctx:
    """the scratch directory, the fake toolchains and the mode file their script reads"""

    def __init__(self, work, proof_lean, interp):
        self.work = work
        self.interp = interp
        self.mode = os.path.join(work, "mode.txt")
        self.empty = os.path.join(work, "elan-empty")       # nothing installed
        self.other = os.path.join(work, "elan-other")       # another version alone
        self.home = os.path.join(work, "elan")              # the pin
        self.changed = os.path.join(work, "elan-changed")   # the pin, one file of it changed
        self.changing = os.path.join(work, "elan-changing")   # the pin, for a case that changes it during a build
        os.makedirs(self.empty)
        for home, pin_dir in ((self.other, "leanprover--lean4---v4.0.0"), (self.home, PIN_DIR), (self.changed, PIN_DIR),
                              (self.changing, PIN_DIR)):
            root = os.path.join(home, "toolchains", pin_dir)
            d = os.path.join(root, "bin")
            os.makedirs(d)
            for name in ("lake", "lean", "leanchecker", "leanc"):
                with open(os.path.join(d, name), "w") as f:
                    f.write(FAKE % {"python": interp or sys.executable, "conf": {"mode": self.mode, "work": work,
                                                                                 "tools": os.path.join(TREE, "tools")}})
                os.chmod(os.path.join(d, name), 0o755)
            write(root, {"lib/lean/Init/Prelude.olean": "the toolchain's\n", "lib/lean/Lean/Elab.olean": "Lean's\n"})
        # the project records the fake toolchain's digest, as tests/proof_lean records the real one's
        files, digest = proof_lean.toolchain_digest(os.path.realpath(os.path.join(self.home, "toolchains", PIN_DIR))) \
            if hasattr(proof_lean, "toolchain_digest") else (0, "0" * 64)
        self.digests = "# the fake toolchain\n%s %s %d %s\n" % (PIN, "%s-%s" % (sys.platform, os.uname().machine), files,
                                                              digest)
        write(os.path.join(self.changed, "toolchains", PIN_DIR), {"lib/lean/Init/Prelude.olean": "another\n"})

    def project(self, name, files=None, remove=()):
        p = os.path.join(self.work, name, "project")
        write(p, dict(FILES, **dict({"lean-toolchain.sha256": self.digests}, **(files or {}))))
        for rel in remove:
            os.remove(os.path.join(p, rel))
        return p

    def set_mode(self, mode):
        with open(self.mode, "w") as f:
            f.write(mode)


def calls(w):
    """the calls of the fake toolchain in the outputs the tool saved in the work directory w (`fake: ...` lines but
    the compile's own escape, spawn, pid and link lines), in the order of the steps"""
    out = []
    for name in ("build.out", "leanchecker.out", "axioms.out", "oracle.build.out"):
        path = os.path.join(w, name)
        if os.path.exists(path):
            out += [l[len("fake: "):] for l in open(path).read().splitlines()
                    if l.startswith("fake: ") and not l.startswith(("fake: escape", "fake: spawn", "fake: pid",
                                                                    "fake: linkwrite"))]
    return out


def saved(w, name="build.out"):
    path = os.path.join(w, name)
    return open(path).read() if os.path.exists(path) else ""


def read(proof_lean, ctx, name, text, rel="X.lean"):
    p = os.path.join(ctx.work, name + ".lean")
    with open(p, "w") as f:
        f.write(text)
    return proof_lean.read_file(p, rel)


def case_reader(pl, ctx):
    project = ctx.project("reader")
    R = pl.read_file(os.path.join(project, "Sgcl/Tiny.lean"), "Sgcl/Tiny.lean")
    decls = {d[0]: d for d in R["decls"]}
    want = {"Sgcl.Tiny.get_ok", "Sgcl.Tiny.set'", "Sgcl.Tiny.hidden", "Sgcl.Tiny.note", "Sgcl.Tiny.raw",
            "Sgcl.Tiny.quote", "Top.thm", "Sgcl.Tiny.Box"}
    ok = set(decls) == want and decls["Sgcl.Tiny.hidden"][3] and not decls["Sgcl.Tiny.get_ok"][3] \
        and R["ties"] == [("tests/tiny.proof", "_set(size_t)", "0123456789ab", 7),
                          ("tests/tiny.proof", "_loose()", "0123456789ab", 21)] \
        and R["tied"] == {7: "Sgcl.Tiny.set'", 21: None} and R["words"] == [] \
        and R["untied"] == {"Sgcl.Tiny.note": 14, "Sgcl.Tiny.raw": 16} and R["marks"] == {14: "Sgcl.Tiny.note"} \
        and "Nat" in R["refs"]["Sgcl.Tiny.Box"] and "note" not in R["refs"]["Sgcl.Tiny.Box"] \
        and {"t", "i", "h", "Array", "Nat", "size"} <= R["heads"]["Sgcl.Tiny.get_ok"] \
        and "rfl" not in R["heads"]["Sgcl.Tiny.get_ok"] \
        and R["imports"] == [("Sgcl.Basic", 2)] and R["form"] == []
    Rb = read(pl, ctx, "bad", BAD)
    ok = ok and Rb["words"] == [("sorry", 2), ("partial", 3), ("debug", 4), ("skipKernelTC", 4), ("opaque", 5),
                                ("native", 6), ("sorry", 7)]
    return ok, "%s %s %s %s %s %s %s %s" % (sorted(decls), R["ties"], R["tied"], R["untied"], R["marks"], R["words"],
                                           R["imports"], Rb["words"])


def case_brace(pl, ctx):
    R = read(pl, ctx, "brace", BRACE)
    names = [d[0] for d in R["decls"]]
    # `{sorry}` in a plain string counts too: the reading of an interpolated string sees it (fails closed)
    R2 = read(pl, ctx, "brace2", 'namespace A\ndef s : String := "{sorry}"\nend A\n')
    ok = ("partial", 3) in R["words"] and "Sgcl.Money.spin" in names and "Sgcl.Money.model" in names \
        and R2["words"] == [("sorry", 2)]
    return ok, "%s %s %s" % (R["words"], names, R2["words"])


def case_macros(pl, ctx):
    got = {}
    for name, text in (("caseC", CASE_C), ("caseD", CASE_D)):
        project = ctx.project("macros_" + name, {"Sgcl.lean": "import Sgcl.Basic\nimport Sgcl.Tiny\nimport Sgcl.Money.Cheat\n",
                                                 "Sgcl/Money/Cheat.lean": text})
        rc, out = tool(["scan", "--project", project], ctx.home)
        got[name] = (rc, out)
    ok = got["caseC"][0] == 1 and "word Sgcl/Money/Cheat.lean:4 `macro`" in got["caseC"][1] \
        and "word Sgcl/Money/Cheat.lean:12 `macro_rules`" in got["caseC"][1] \
        and got["caseD"][0] == 1 and "word Sgcl/Money/Cheat.lean:4 `macro`" in got["caseD"][1] \
        and "word Sgcl/Money/Cheat.lean:12 `macro`" in got["caseD"][1]
    form, words = scanned(ctx, "macros", MACROS)
    # round 6: `macro` is a word a proof must not hold, on lines 2 to 10 and 12 (the tactic's plain quotation of
    # lines 2 and 3 too); 14 `syntax`, 15 `notation`, 16 `infixl`; 17 `#eval` by its form
    ok = ok and form == [17] \
        and words == [("infixl", 16)] + [("macro", n) for n in (2, 3, 4, 5, 6, 7, 8, 9, 10, 12)] \
        + [("notation", 15), ("syntax", 14)]
    return ok, "%s\n%s\nform %s words %s" % (got["caseC"], got["caseD"], form, words)


def scanned(ctx, name, text):
    """(form lines, [(word, line)]) that `scan` gives a file Sgcl/X.lean of a project of its own"""
    project = ctx.project(name, {"Sgcl.lean": "import Sgcl.Basic\nimport Sgcl.Tiny\nimport Sgcl.X\n", "Sgcl/X.lean": text})
    rc, out = tool(["scan", "--project", project], ctx.home)
    form = sorted(int(l.split()[1].split(":")[1]) for l in out.splitlines() if l.startswith("form Sgcl/X.lean:"))
    words = sorted((l.split("`")[1], int(l.split()[1].split(":")[1])) for l in out.splitlines()
                   if l.startswith("word Sgcl/X.lean:"))
    return form, words


# the review's R2-3 (round 2): a `'}'` in an interpolated term ended it early, the rest read as the string's text
HIDE = """namespace Sgcl
def a : String := s!"{ ('}'.toString ++ toString (show Nat from sorry)) }"
def b : String := s!"{ "}" ++ toString (show Nat from admit) }"
def c : String := s! "{ /- } -/ toString native_decide }"
def d : String := "{" ++ s!"{ '}' } {opaque}"
end Sgcl
"""


def case_hide(pl, ctx):
    """round 4: each line is a form on which Lean's lexing and a reading may disagree (a `'`, a `"` with no `}`
    before it, a `/-` in an interpolated term): refused as a file that can be read two ways, whatever the words"""
    R = read(pl, ctx, "hide", HIDE)
    two = sorted(set(n for n, w in R["form"] if "read two ways" in w))
    return two == [2, 3, 4, 5] and ("opaque", 5) in R["words"], "%s %s" % (R["form"], R["words"])


# round 3 (R2-1): attributes and `#` commands; the first three lines pass
ATTRS = """namespace Sgcl
@[simp, inline] def x : Nat := 1
attribute [local simp] x
#check x
@[init] def a : IO Unit := pure ()
@[«init»] def b : IO Unit := pure ()
attribute [init] b
@[builtin_init] def c : IO Unit := pure ()
@[extern "f"] def e : Nat := 1
@[simp, export g] def f : Nat := 1
@[instance] def i : Inhabited Nat := ⟨0⟩
#guard true
#reduce x
end Sgcl
"""


def case_attributes(pl, ctx):
    form, words = scanned(ctx, "attributes", ATTRS)
    return form == [5, 6, 7, 8, 9, 10, 11, 12, 13] and words == [("extern", 9)], "%s %s" % (form, words)


def case_variable(pl, ctx):
    form, words = scanned(ctx, "variable", VARIABLES)
    return form == [6, 7, 8, 9] and words == [], "%s %s" % (form, words)


def case_axioms_log(pl, ctx):
    log = ("proof_lean: leanchecker replayed 2 modules (Sgcl Sgcl.A): status 0\n"
           "proof_lean: built by tools/proof_lean.py, each step confined (writes into its own directory alone, no "
           "process started, the confinement probed in this run); every file of the project read by the toolchain's "
           "own parser before any compile, each kind of its syntax on the closed form's list, so that no code of the "
           "project ran in a compile and the declarations below are the ones Lean elaborates from its text: 4 files; "
           "every fact below read from the declarations the kernel accepted in the reader's own replay of the "
           "library's module files, never from a file's lookup table: 2 modules of the library replayed from its "
           "build over 60 of the toolchain's Init from its files (digest 0123456789ab before the build and after the "
           "reader)\n"
           "axioms\tA.b\tpropext,Classical.choice,Quot.sound\n"
           "axioms\tA.c'\t\n"
           "axioms\tA.d\tpropext\n"
           "axioms\tA.d\tsorryAx\n"
           "binders\tA.b\tdefault n -; inst inst✝ Sgcl.Trust\n"
           "statement\tA.b\t(∀ (n : Nat), (n = n))\n"
           "instance\tA.b\t(LE.{0} Nat)\tSgcl.loose\n"
           "'A.e' depends on axioms: [sorryAx]\n")
    round2 = ("proof_lean: read by the reader of tools/proof_lean.py, which elaborates no command of the project: "
              "2 modules of the library, 600 of the toolchain\n")
    # round 3's line: no step confined, the toolchain's digest taken before the build alone
    round3 = ("proof_lean: read by the reader of tools/proof_lean.py, which elaborates no command of the project and "
              "runs none of its code: 2 modules of the library from its build, 600 of the toolchain from its files "
              "(digest 0123456789ab)\n")
    # round 4's line: the reader's facts through importing the module files, their lookup tables (R4-1)
    round4 = ("proof_lean: built, replayed and read by tools/proof_lean.py, each step confined (writes into its own "
              "directory alone, no process started, the confinement probed in this run): 2 modules of the library from "
              "its build, 60 of the toolchain's Init from its files (digest 0123456789ab before the build and after the "
              "reader)\n")
    # round 5's line: the declarations the kernel checked, but no word that they are the text's (R5-1)
    round5 = ("proof_lean: built by tools/proof_lean.py, each step confined (writes into its own directory alone, no "
              "process started, the confinement probed in this run); every fact below read from the declarations the "
              "kernel accepted in the reader's own replay of the library's module files, never from a file's lookup "
              "table: 2 modules of the library replayed from its build over 60 of the toolchain's Init from its files "
              "(digest 0123456789ab before the build and after the reader)\n")
    got = pl.parse_axioms_log(log)
    st = pl.parse_statements(log)
    ok = got == {"A.b": frozenset(("propext", "Classical.choice", "Quot.sound")), "A.c'": frozenset(),
                 "A.d": frozenset(("propext", "sorryAx"))} \
        and st == {"A.b": ([("default", "n", "-"), ("inst", "inst✝", "Sgcl.Trust")], "(∀ (n : Nat), (n = n))")} \
        and pl.replayed(log) == {"Sgcl", "Sgcl.A"} and pl.read_by_reader(log) \
        and not pl.read_by_reader(log.replace("proof_lean: built", "built")) and not pl.read_by_reader(round4) \
        and pl.parse_instances(log) == {"A.b": [("(LE.{0} Nat)", "Sgcl.loose")]} \
        and not pl.read_by_reader(round2) and not pl.read_by_reader(round3) and not pl.read_by_reader(round5)
    return ok, "%s %s" % (got, st)


def case_absent(pl, ctx):
    project = ctx.project("absent")
    rc, out = tool(["build", "--project", project, "--work", os.path.join(ctx.work, "absent", "w")], ctx.empty)
    return rc == 77 and "Lean is absent" in out and len(out.strip().splitlines()) == 1, "%d %s" % (rc, out)


def ran_nothing(w):
    """whether no step ran in the work directory w (no step's output saved, no run of run_capped logged)"""
    return not any(os.path.exists(os.path.join(w, x)) for x in ("build.out", "runs.log", "leanchecker.out",
                                                                "axioms.out", "parse.out"))


def case_not_installed(pl, ctx):
    project = ctx.project("not_installed")
    ctx.set_mode("ok")
    w = os.path.join(ctx.work, "not_installed", "w")
    rc, out = tool(["build", "--project", project, "--work", w], ctx.other)
    return rc == 77 and PIN in out and ran_nothing(w), "%d %s" % (rc, out)


def case_bad_pin(pl, ctx):
    project = ctx.project("bad_pin", {"lean-toolchain": "stable\n"})
    rc, out = tool(["build", "--project", project, "--work", os.path.join(ctx.work, "bad_pin", "w")], ctx.home)
    return rc == 2 and "elan's form" in out, "%d %s" % (rc, out)


def built(ctx, name, files=None, remove=(), mode="ok", args=()):
    project = ctx.project(name, files, remove)
    w = os.path.join(ctx.work, name, "w")
    ctx.set_mode(mode)
    rc, out = tool(["build", "--project", project, "--work", w] + list(args), ctx.home)
    log = os.path.join(w, "axioms.log")
    return project, w, rc, out, (open(log).read() if os.path.exists(log) else None)


def runs_left(w):
    """the directories of runs left in a work directory"""
    return sorted(x for x in os.listdir(w) if x.startswith(("run.", "oracle.")) and os.path.isdir(os.path.join(w, x))) \
        if os.path.isdir(w) else []


def tclib_of(ctx):
    return os.path.join(os.path.realpath(os.path.join(ctx.home, "toolchains", PIN_DIR)), "lib", "lean")


COMPILE = r"^lean -o %s/run\.[^/]+/out/%d/%s\.olean %s$"


def case_build(pl, ctx):
    project = ctx.project("build")
    before = sorted(os.path.relpath(os.path.join(d, n), project) for d, _, ns in os.walk(project) for n in ns)
    w = os.path.join(ctx.work, "build", "w")
    ctx.set_mode("ok")
    rc, out = tool(["build", "--project", project, "--work", w], ctx.home)
    after = sorted(os.path.relpath(os.path.join(d, n), project) for d, _, ns in os.walk(project) for n in ns)
    got = calls(w)
    axlog = saved(w, "axioms.log")
    tclib = tclib_of(ctx)
    names = sorted(("Sgcl.one", "Sgcl.Tiny.get_ok", "Sgcl.Tiny.set'", "Sgcl.Tiny.note", "Sgcl.Tiny.raw",
                    "Sgcl.Tiny.quote", "Top.thm"))
    order = [("Sgcl.Basic", "Sgcl/Basic.lean"), ("Sgcl.Tiny", "Sgcl/Tiny.lean"), ("Sgcl", "Sgcl.lean")]
    compiles = all(re.match(COMPILE % (re.escape(w), k, re.escape(m), re.escape(rel)), got[k]) is not None
                   for k, (m, rel) in enumerate(order)) if len(got) >= 3 else False
    chk = re.match(r"^leanchecker Sgcl Sgcl\.Basic Sgcl\.Tiny LEAN_PATH=(\S+):(\S+)$", got[3]) if len(got) > 3 else None
    libdir = chk.group(2) if chk else "?"
    # the module files in import order (round 5: the reader replays them in the kernel)
    reader = "reader %s %s %s Sgcl.Basic,Sgcl.Tiny,Sgcl %s" % (hashlib.sha256(pl.reader_file().encode()).hexdigest(),
                                                             tclib, libdir, " ".join(names))
    build_out = saved(w)
    # round 6: the parser program over every file of the project, before any compile, read whole
    parsed = saved(w, "parse.out")
    ok = (rc == 0 and len(got) == 5 and compiles and chk is not None
          and all("file\t%s\n" % rel in parsed for rel in ("Oracle.lean", "Sgcl.lean", "Sgcl/Basic.lean",
                                                           "Sgcl/Tiny.lean"))
          and parsed.endswith("parsed\t4\n") and "decl\tSgcl/Tiny.lean\t5\tSgcl.Tiny.get_ok\n" in parsed
          and chk.group(1) == tclib    # the toolchain's lib first (round 3)
          and re.match(r"^%s/run\.[^/]+/lib$" % re.escape(w), libdir) is not None
          and got[4] == reader         # the tool's own reader, as the tool wrote it (round 4)
          # each compile tried a write outside its directory and a process: both refused (round 4)
          and build_out.count("fake: escape refused") == 3 and build_out.count("fake: spawn refused") == 3
          and "done" not in build_out and not os.path.exists(os.path.join(ctx.work, "escaped.txt"))
          and before == after and runs_left(w) == []
          and axlog.startswith("proof_lean: leanchecker replayed 3 modules (Sgcl Sgcl.Basic Sgcl.Tiny): status 0\n"
                               "proof_lean: built by tools/proof_lean.py, each step confined (writes into its own "
                               "directory alone, no process started, the confinement probed in this run); every file "
                               "of the project read by the toolchain's own parser before any compile, each kind of its "
                               "syntax on the closed form's list, so that no code of the project ran in a compile and "
                               "the declarations below are the ones Lean elaborates from its text: 4 files; every fact "
                               "below read from the declarations the kernel accepted in the reader's own replay of the "
                               "library's module files, never from a file's lookup table: 3 modules of the library "
                               "replayed from its build over 1 of the toolchain's Init from its files (digest %s before "
                               "the build and after the reader)\n" % ctx.digests.split()[-1][:12])
          and pl.replayed(axlog) == {"Sgcl", "Sgcl.Basic", "Sgcl.Tiny"} and pl.read_by_reader(axlog)
          and "axioms\tSgcl.Tiny.get_ok\tpropext\n" in axlog and "statement\tSgcl.Tiny.get_ok\tTrue\n" in axlog
          and "module\t" not in axlog and "leanchecker" in out and "reader" in out)
    return ok, "%d %s\n%s\n%s\n%s %s" % (rc, out, got, build_out, axlog, runs_left(w))


def case_stale(pl, ctx):
    """round 3 (R2-1, the review's h3): nothing an earlier run left in the work directory enters the check"""
    project = ctx.project("stale")
    w = os.path.join(ctx.work, "stale", "w")
    # an old run's directory, killed before its end, and round 2's copy of the project with a forged module in its lib
    write(w, {"run.old/lib/Init.olean": "forged", "run.old/src/Sgcl/Basic.lean": "namespace Sgcl\ndef stale : Nat := 0\n"
                                                                                 "end Sgcl\n",
              "project/.lake/build/lib/lean/Init.olean": "forged",
              "project/Sgcl/Basic.lean": "namespace Sgcl\ndef stale : Nat := 0\nend Sgcl\n"})
    ctx.set_mode("ok")
    rc, out = tool(["build", "--project", project, "--work", w], ctx.home)
    got = calls(w)
    log = saved(w, "axioms.log")
    ok = rc == 0 and runs_left(w) == [] and "run.old" not in " ".join(got) \
        and all("/w/project/" not in c for c in got) and "Sgcl.stale" not in log and "Sgcl.one" in log
    return ok, "%d %s %s %s" % (rc, out, got, runs_left(w))


def case_unimported(pl, ctx):
    _, w, rc, out, _ = built(ctx, "unimported", {"Sgcl/Extra.lean": "namespace Sgcl\ndef two : Nat := 2\nend Sgcl\n"})
    return rc == 1 and "Sgcl.Extra is not imported" in out and ran_nothing(w), "%d %s" % (rc, out)


def case_refused(pl, ctx):
    project, w, rc0, _, log0 = built(ctx, "refused")
    ctx.set_mode("fail")
    rc, out = tool(["build", "--project", project, "--work", w], ctx.home)
    ok = rc0 == 0 and log0 is not None and rc == 1 and "unknown identifier" in out and "refused or stopped" in out \
        and not os.path.exists(os.path.join(w, "axioms.log"))
    return ok, "%d %s" % (rc, out)


def case_replay(pl, ctx):
    _, w, rc, out, log = built(ctx, "replay", mode="checkfail")
    got = calls(w)
    ok = rc == 1 and "while replaying declaration" in out and "leanchecker refused" in out and log is None \
        and len(got) == 4 and all(c.startswith("lean -o ") for c in got[:3]) \
        and got[3].startswith("leanchecker Sgcl Sgcl.Basic Sgcl.Tiny ")
    return ok, "%d %s %s" % (rc, out, got)


def case_sorry_warning(pl, ctx):
    _, w, rc, out, log = built(ctx, "sorry_warning", mode="sorrywarn")
    got = calls(w)
    ok = rc == 1 and "declaration uses `sorry`" in out and "refused" in out and log is None and len(got) == 3 \
        and all(c.startswith("lean -o ") for c in got)
    return ok, "%d %s %s" % (rc, out, got)


def case_stray_module(pl, ctx):
    _, _, rc, out, log = built(ctx, "stray_module", mode="stray")
    ok = rc == 1 and "Other.Lie from" in out and "neither a module of the library" in out and log is None
    return ok, "%d %s" % (rc, out)


def case_noninit(pl, ctx):
    """round 4: the reader's environment holds a module of the toolchain outside Init (the closed form imports
    nothing else): refused, no log"""
    _, _, rc, out, log = built(ctx, "noninit", mode="noninit")
    ok = rc == 1 and "Lean.Elab, a module of the toolchain outside Init" in out and log is None
    return ok, "%d %s" % (rc, out)


def case_unreplayed(pl, ctx):
    """round 5 (R4-1): a module of the library the reader did not replay: refused, no log"""
    _, _, rc, out, log = built(ctx, "unreplayed", mode="unreplayed")
    ok = rc == 1 and "Sgcl.Basic, a module of the library the reader did not replay" in out and log is None
    return ok, "%d %s" % (rc, out)


def case_kernel_refuses(pl, ctx):
    """round 5 (R4-1): the reader's own replay refuses a module's file (the kernel refused a declaration): the
    reader's status 1 and its line printed, no log"""
    _, _, rc, out, log = built(ctx, "kernel_refuses", mode="kernelrefuses")
    ok = rc == 1 and "refused\tSgcl.Tiny: the kernel refused a declaration of its file" in out \
        and "the reader refused or stopped (status 1" in out and log is None
    return ok, "%d %s" % (rc, out)


def case_module_elsewhere(pl, ctx):
    """round 3 (R2-1): a module of the library the reader found outside the build's lib/lean"""
    _, _, rc, out, log = built(ctx, "module_elsewhere", mode="elsewhere")
    ok = rc == 1 and "Sgcl.Basic from" in out and "copy/Basic.olean" in out and log is None
    return ok, "%d %s" % (rc, out)


def case_lib_file(pl, ctx):
    """round 3 (R2-1, the review's h2), round 4: a compile leaves an Init.olean, or a link, beside its module:
    refused before the next compile, no log, the link's target untouched; a compile that writes through a link it
    made to a file outside is refused the write"""
    got = []
    for mode, what in (("strayfile", "left Init.olean beside its module"), ("straylink", "left Init beside its module")):
        _, w, rc, out, log = built(ctx, "lib_" + mode, mode=mode)
        c = calls(w)
        got.append((rc == 1 and what in out and log is None and len(c) == 1 and runs_left(w) == []
                    and os.path.isdir(ctx.work), "%s %d %s %s" % (mode, rc, out, c)))
    _, w, rc, out, log = built(ctx, "lib_linkwrite", mode="linkwrite")
    b = saved(w)
    got.append((rc == 0 and b.count("fake: linkwrite refused") == 3 and "linkwrite done" not in b
                and not os.path.exists(os.path.join(ctx.work, "linked.txt")), "linkwrite %d %s %s" % (rc, out, b)))
    return all(g[0] for g in got), "\n".join(g[1] for g in got)


def case_init_line(pl, ctx):
    """round 3 (R2-1): the reader finds an `init` declaration in the library: refused, no log"""
    _, _, rc, out, log = built(ctx, "init_line", mode="init")
    return rc == 1 and "Sgcl.setup" in out and "runs at an import" in out and log is None, "%d %s" % (rc, out)


def case_unknown_line(pl, ctx):
    """round 3 (R2-1): the reader finds a constant the environment does not hold: refused, no log"""
    _, _, rc, out, log = built(ctx, "unknown_line", mode="unknown")
    return rc == 1 and "does not hold: Nat.false_ax" in out and log is None, "%d %s" % (rc, out)


def case_digest(pl, ctx):
    """round 3 (R2-1): the toolchain held to its files: no recorded digest, or a toolchain whose file changed: status
    1 before any step; `digest` prints the line"""
    project = ctx.project("digest_missing", remove=("lean-toolchain.sha256",))
    ctx.set_mode("ok")
    w = os.path.join(ctx.work, "digest_missing", "w")
    rc, out = tool(["build", "--project", project, "--work", w], ctx.home)
    ok = rc == 1 and "records no digest" in out and ran_nothing(w)
    project2 = ctx.project("digest_differs")
    w2 = os.path.join(ctx.work, "digest_differs", "w")
    rc2, out2 = tool(["build", "--project", project2, "--work", w2], ctx.changed)
    ok = ok and rc2 == 1 and "differs from the digest" in out2 and ran_nothing(w2)
    rc3, out3 = tool(["digest", "--project", project2], ctx.home)
    ok = ok and rc3 == 0 and out3.strip() == ctx.digests.splitlines()[-1]
    return ok, "%d %s\n%d %s\n%d %s" % (rc, out, rc2, out2, rc3, out3)


# a compiler of the test's own for the oracle's C++ side (round 8): it prints its arguments and writes at its `-o` a
# program that echoes its input; with REFUSE set in its name's file it fails as a compile error does
FAKE_CXX = r"""#!/bin/sh
echo "fake: cxx $*"
if [ -f "$0.refuse" ]; then echo "money.cpp:1:1: error: refused by the test" >&2; exit 1; fi
out=""; prev=""
for a in "$@"; do if [ "$prev" = "-o" ]; then out="$a"; fi; prev="$a"; done
printf '#!/bin/sh\nexec cat\n' > "$out"
chmod 755 "$out"
"""


def oracle_run(ctx, name, refuse=False, side=None, inputs=None, links=()):
    """the oracle over a project of the test's own: its inputs' script in the project (DESIGN 1574: the script and
    the C++ side are files of the project), `side` given as --side where not None, `inputs` in place of the
    script's path where not None, `links` (link, target) symbolic links made in the project first"""
    project = ctx.project(name, {"lakefile.toml": FILES["lakefile.toml"] + '\n[[lean_exe]]\nname = "oracle"\n'
                                                                           'root = "Oracle"\n',
                                 "oracle/money.cpp": "// the test's C++ side: the fake compiler writes a program\n",
                                 "oracle/decimal.cpp": "// a second C++ side of the test's own project\n",
                                 "oracle/inputs.py": "for i in range(3):\n    print('in %d' % i)\n"})
    for link, target in links:
        os.symlink(target, os.path.join(project, link))
    w = os.path.join(ctx.work, name, "w")
    cxx = os.path.join(ctx.work, name + "-cxx.sh")
    lib = os.path.join(ctx.work, name + "-libsgcl.a")
    write(ctx.work, {name + "-cxx.sh": FAKE_CXX, name + "-libsgcl.a": "",
                     "outside.cpp": "// a file outside the project\n",
                     "inputs.py": "for i in range(3):\n    print('in %d' % i)\n"})
    if refuse:
        write(ctx.work, {name + "-cxx.sh.refuse": ""})
    os.chmod(cxx, 0o755)
    ctx.set_mode("ok")
    rc, out = tool(["oracle", "--project", project, "--work", w, "--cxx", cxx, "--cxx-flags=-Wfake -Wother",
                    "--cxx-defs", "SGCL_A SGCL_B=1", "--lib", lib, "--root", ctx.work,
                    "--inputs", inputs if inputs is not None else os.path.join(project, "oracle", "inputs.py")]
                   + (["--side", side] if side is not None else []), ctx.home)
    return project, w, cxx, lib, rc, out


def case_oracle_dir(pl, ctx):
    """round 3 (R2-1), round 4: the check's build, then the oracle's modules compiled with their C in a directory of
    their own, the program linked by the toolchain's leanc and run confined; both directories removed after; round
    8: the C++ side compiled by the given compiler against the given library in that directory first"""
    project, w, cxx, lib, rc, out = oracle_run(ctx, "oracle_dir")
    check = [l for l in saved(w).splitlines() if l.startswith("fake: lean ")]
    orc = [l for l in saved(w, "oracle.build.out").splitlines() if l.startswith("fake: lean ")]
    cc = [l for l in saved(w, "oracle.cxx.build.out").splitlines() if l.startswith("fake: cxx ")]
    want_cc = ("fake: cxx -Wfake -Wother -DSGCL_A -DSGCL_B=1 -std=c++20 -O2 -I %s %s %s" % (
        ctx.work, os.path.join(project, "oracle", "money.cpp"), lib))
    ok = rc == 0 and "3 lines compared" in out and "0 differing" in out and len(check) == 3 and len(orc) == 4 \
        and all("/run." in l and " -c " not in l for l in check) \
        and all(re.match(r"^fake: lean -o %s/oracle\.[^/]+/out/\d/\S+\.olean -c %s/oracle\.[^/]+/out/\d/\S+\.c \S+$"
                         % (re.escape(w), re.escape(w)), l) for l in orc) \
        and orc[-1].endswith(" Oracle.lean") and saved(w, "oracle.lean.out") == "in 0\nin 1\nin 2\n" \
        and saved(w, "oracle.cxx.out") == "in 0\nin 1\nin 2\n" \
        and len(cc) == 1 and cc[0].startswith(want_cc) \
        and re.search(r" -o %s/oracle\.[^/]+/cxx/money_lean_oracle$" % re.escape(w), cc[0]) is not None \
        and runs_left(w) == []
    return ok, "%d %s %s %s %s left %s" % (rc, out, check, orc, cc, runs_left(w))


def case_oracle_cxx_refused(pl, ctx):
    """round 8: a C++ side that does not compile refuses the run, named, with the compile's output's tail (never a
    skip); no side runs and nothing is compared; the run's directory removed"""
    project, w, cxx, lib, rc, out = oracle_run(ctx, "oracle_cxx", refuse=True)
    ok = rc == 1 and "the C++ side's compile of oracle/money.cpp refused or stopped (status 1" in out \
        and "error: refused by the test" in out and "lines compared" not in out \
        and not os.path.exists(os.path.join(w, "oracle.cxx.out")) and runs_left(w) == []
    return ok, "%d %s left %s" % (rc, out, runs_left(w))


def case_oracle_side(pl, ctx):
    """DESIGN 1574: --side names a second C++ side of the project, which takes the default's place and nothing else
    changes: the same command but its source, the same program's name and place, the outputs compared whole"""
    project, w, cxx, lib, rc, out = oracle_run(ctx, "oracle_side", side="oracle/decimal.cpp")
    cc = [l for l in saved(w, "oracle.cxx.build.out").splitlines() if l.startswith("fake: cxx ")]
    want_cc = ("fake: cxx -Wfake -Wother -DSGCL_A -DSGCL_B=1 -std=c++20 -O2 -I %s %s %s" % (
        ctx.work, os.path.join(project, "oracle", "decimal.cpp"), lib))
    ok = rc == 0 and "3 lines compared" in out and "0 differing" in out and len(cc) == 1 and cc[0].startswith(want_cc) \
        and re.search(r" -o %s/oracle\.[^/]+/cxx/money_lean_oracle$" % re.escape(w), cc[0]) is not None \
        and saved(w, "oracle.cxx.out") == "in 0\nin 1\nin 2\n" and runs_left(w) == []
    return ok, "%d %s %s left %s" % (rc, out, cc, runs_left(w))


def case_oracle_paths(pl, ctx):
    """DESIGN 1574: a C++ side named by an absolute path, with a `..` component, leaving the project through a
    symbolic link, a directory, one that is not there; an inputs' script outside the project, with a `..`
    component, through a link out of it: each status 2 with its plain message before anything is built (no build
    output, no run directory)"""
    got, ok = [], True
    for label, kw, want in (
            ("absolute", {"side": "/oracle/decimal.cpp"}, "the C++ side /oracle/decimal.cpp is an absolute path"),
            ("dotdot", {"side": "oracle/../oracle/decimal.cpp"}, "holds a `..` component"),
            ("link", {"side": "oracle/out.cpp", "links": (("oracle/out.cpp", "OUTSIDE"),)}, "lies outside the project"),
            ("directory", {"side": "oracle"}, "the C++ side oracle is a directory"),
            ("missing", {"side": "oracle/none.cpp"}, "the C++ side oracle/none.cpp is not there"),
            ("inputs_outside", {"inputs": "WORK/inputs.py"}, "the inputs' script"),
            ("inputs_dotdot", {"inputs": "oracle/../oracle/inputs.py"}, "holds a `..` component"),
            ("inputs_link", {"inputs": "oracle/in.py", "links": (("oracle/in.py", "INPUTS"),)}, "lies outside the project")):
        name = "oracle_paths_" + label
        kw = dict(kw)
        if "links" in kw:
            kw["links"] = tuple((l, os.path.join(ctx.work, "outside.cpp" if t == "OUTSIDE" else "inputs.py"))
                                for l, t in kw["links"])
        if kw.get("inputs", "").startswith("WORK/"):
            kw["inputs"] = os.path.join(ctx.work, kw["inputs"][5:])
        project, w, cxx, lib, rc, out = oracle_run(ctx, name, **kw)
        good = rc == 2 and want in out
        good = good and saved(w) == "" and runs_left(w) == [] and not os.path.exists(os.path.join(w, "axioms.log"))
        if label == "inputs_outside":
            good = good and "lies outside the project" in out
        ok = ok and good
        got.append("%s: %s %d %s" % (label, "ok" if good else "FAILED", rc, out.strip()))
    return ok, "\n".join(got)


def case_capped(pl, ctx):
    t0 = time.monotonic()
    _, w, rc, out, _ = built(ctx, "capped", mode="sleep", args=("--seconds", "2"))
    wall = time.monotonic() - t0
    m = re.search(r"^fake: pid (\d+)$", saved(w), re.M)
    pid = int(m.group(1)) if m else 0
    gone = pid != 0 and not alive(pid)
    if pid and not gone:
        os.kill(pid, 9)
    return rc == 1 and "cap time" in out and wall < 30 and gone, "%d %.1f pid %d %s %s" % (rc, wall, pid, gone, out)


def case_inside(pl, ctx):
    project = ctx.project("inside")
    rc, out = tool(["build", "--project", project, "--work", os.path.join(project, "build")], ctx.home)
    return rc == 2 and "inside the project" in out and not os.path.exists(os.path.join(project, "build")), \
        "%d %s" % (rc, out)


def case_probe(pl, ctx):
    _, w, rc, out, _ = built(ctx, "probe", {"lakefile.toml": PROBE_LAKEFILE,
                                            "Sgcl.lean": "import Sgcl.Basic\nimport Sgcl.Money.Cheat\n",
                                            "Sgcl/Money/Cheat.lean": PROBE_CHEAT}, remove=("Sgcl/Tiny.lean",))
    ok = rc == 1 and "closed form: not built" in out and "lakefile.toml:1: `[[lean_lib]]`" in out \
        and "Sgcl/Money/Cheat.lean:1: `import Lean`" in out and "Sgcl/Money/Cheat.lean:6: `elab`" in out \
        and ran_nothing(w)
    return ok, "%d %s" % (rc, out)


def case_import(pl, ctx):
    _, w, rc, out, _ = built(ctx, "import", {"Sgcl/Tiny.lean": "import Lean\n" + MODEL})
    ok = rc == 1 and "Sgcl/Tiny.lean:1: `import Lean`" in out and "closed form: not built" in out and ran_nothing(w)
    return ok, "%d %s" % (rc, out)


def case_lakefile(pl, ctx):
    base = FILES["lakefile.toml"]
    bad_forms = {
        "require": base + '\n[[require]]\nname = "mathlib"\n',
        "option": base + '\n[leanOptions]\nautoImplicit = true\n',
        "unknown option": base + '\n[leanOptions]\nmaxHeartbeats = 0\n',
        "lib key": 'name = "t"\n\n[[lean_lib]]\nname = "Sgcl"\nprecompileModules = true\n',
        "second lib": base + '\n[[lean_lib]]\nname = "Other"\n',
        "targets": 'name = "t"\ndefaultTargets = ["oracle"]\n\n[[lean_lib]]\nname = "Sgcl"\n',
        "exe in lib": base + '\n[[lean_exe]]\nname = "x"\nroot = "Sgcl.Tiny"\n',
        "exe key": base + '\n[[lean_exe]]\nname = "x"\nroot = "Oracle"\nmoreLinkArgs = ["-lfoo"]\n',
        "no lib": 'name = "t"\n',
    }
    ok, detail = True, []
    for label, text in bad_forms.items():
        _, w, rc, out, _ = built(ctx, "lakefile_" + label.replace(" ", "_"), {"lakefile.toml": text})
        if not (rc == 1 and "lakefile.toml:1:" in out and "closed form: not built" in out and ran_nothing(w)):
            ok = False
            detail.append("%s: %d %s" % (label, rc, out))
    _, w, rc, out, _ = built(ctx, "lakefile_lean", {"lakefile.lean": "import Lake\n"})
    ok = ok and rc == 1 and "lakefile.lean:1:" in out and ran_nothing(w)
    _, w2, rc2, out2, _ = built(ctx, "lakefile_manifest",
                                {"lake-manifest.json": '{"version": "1.3.0", "packages": [{"name": "x"}]}\n'})
    ok = ok and rc2 == 1 and "lake-manifest.json:1:" in out2 and ran_nothing(w2)
    return ok, "%s %d %s %d %s" % (detail, rc, out, rc2, out2)


def case_scan(pl, ctx):
    project = ctx.project("scan", {"Sgcl/Bad.lean": BAD, "Sgcl/Extra.lean": "namespace Sgcl\nend Sgcl\n",
                                   "Sgcl.lean": "import Sgcl.Tiny\nimport Sgcl.Bad\n",
                                   "Sgcl/Tiny.lean": MODEL.replace("import Sgcl.Basic\n", ""),
                                   "lakefile.toml": FILES["lakefile.toml"] + "moreLeanArgs = []\n"})
    rc, out = tool(["scan", "--project", project], ctx.home)
    ok = rc == 1 and "theorem Sgcl.Tiny.get_ok Sgcl/Tiny.lean:4" in out and "word Sgcl/Bad.lean:2 `sorry`" in out \
        and "word Sgcl/Bad.lean:3 `partial`" in out and "unimported Sgcl.Extra" in out \
        and "tie Sgcl/Tiny.lean:6 tests/tiny.proof | _set(size_t) | 0123456789ab -> Sgcl.Tiny.set'" in out \
        and "tie Sgcl/Tiny.lean:20 tests/tiny.proof | _loose() | 0123456789ab -> no definition" in out \
        and "untied Sgcl/Tiny.lean:13 -> Sgcl.Tiny.note" in out and "untied Sgcl/Tiny.lean:15 -> Sgcl.Tiny.raw" in out \
        and "form lakefile.toml:1 `[[lean_lib]]`" in out and "form Sgcl/Bad.lean" not in out
    return ok, "%d %s" % (rc, out)


# round 4 (R3-1 (c), R3-2): forms of text on which Lean's lexing and a reading of the text may disagree, each learned
# by running the pinned toolchain (docs/tools/proof_lean.md, "The reading of the sources"); each either refused as a
# file that can be read two ways or read so that what Lean runs is found. (label, text, the line, what is wanted:
# "two ways" a refusal of the reading on that line, a word found there, or "#eval" found there)
READINGS = [
    # the review's Desync (round 3, R3-1 (c)): a `"` in an interpolated term; Lean runs the `@[init]` and `#eval`
    ("desync", 'namespace Sgcl\ndef q : String := s!"{ "\\"" }"\n@[init] def setup : IO Unit := pure ()\n#eval 1\n'
               'end Sgcl\n', 2, "two ways"),
    # the review's Hide2 (round 3, R3-2): a `{` in a plain string, a `--` in a string before an interpolated term
    ("hide2", 'def a : Bool := !"{".isEmpty\ndef x : String × String := ("", "-- " ++ s!"{ toString (show Nat from '
              'sorry) }")\n', 2, "sorry"),
    ("hide2_brace", 'def a : Bool := !"{".isEmpty\ndef x : String × String := ("", "-- " ++ s!"{ toString (show Nat '
                    'from sorry) }")\n', 1, "two ways"),
    # `'"'` after `↦`, after `.`, after a number: a character literal to Lean
    ("after_arrow", "def q : Nat → Char := fun _ ↦'\"'\n#eval 1\ndef c : String := \"x\"\n", 1, "two ways"),
    ("after_dot", "def q : Char := id.'\"'\n#eval 1\ndef c : String := \"x\"\n", 1, "two ways"),
    ("after_number", "def q := (1'\"')\n#eval 1\ndef c : String := \"x\"\n", 1, "two ways"),
    # after a letter outside the BMP: an identifier, then a string, to Lean
    ("after_astral", "def 𝒜 := 1\ndef q := 𝒜'\"'\n#eval 1\ndef c : String := \"x\"\n", 2, "two ways"),
    # a raw string after `↦`
    ("raw_after_arrow", 'def q : Nat → String := fun _ ↦r"\\"\n#eval 1\ndef c : String := "x"\n', 1, "two ways"),
    # escapes Lean refuses, after which it lexes on inside the token
    ("escape_string", 'def q : String := "\\q"\n#eval 1\n', 1, "two ways"),
    ("escape_char", "def q : Char := '\\q'\n#eval 1\n", 1, "two ways"),
    ("escape_brace", 'def q : String := "\\{"\n#eval 1\n', 1, "two ways"),
    # no end
    ("no_end_string", 'def q : String := "abc\n#eval 1\n', 1, "two ways"),
    ("no_end_comment", "/- abc\n#eval 1\n", 1, "two ways"),
    ("no_end_raw", 'def q : String := r#"abc"\n#eval 1\n', 1, "two ways"),
    # a `{` with no `}` in a string: plain to one reading, interpolated to the other
    ("lone_brace", 'def q : String := "{"\n#eval 1\ndef c : String := "}"\n', 1, "two ways"),
    # an interpolated term that holds a command: found by the reading of the terms
    ("term_command", 's!"{ #eval x }"\n', 1, "#eval"),
    # `/--/` opens a doc comment, which ends at the first `-/` (comments nest)
    ("doc_opener", '/--/ " -/\n#eval 1\n-- "\n', 2, "#eval"),
    ("nested", '/- /- -/ " -/\n#eval 1\n-- "\n', 2, "#eval"),
]


def case_reading(pl, ctx):
    bad = []
    for label, text, no, want in READINGS:
        R = read(pl, ctx, "reading_" + label, text)
        if want == "two ways":
            hit = any(n == no and "read two ways" in w for n, w in R["form"])
        elif want == "#eval":
            hit = any(n == no and "`#eval`" in w for n, w in R["form"])
        else:
            hit = (want, no) in R["words"]
        if not hit:
            bad.append("%s: %s %s" % (label, R["form"], R["words"]))
    return not bad, "\n".join(bad)


def allow_interp(pl, ctx):
    """the tool's profile with the fake toolchain's interpreter allowed to run (a `#!` program runs its
    interpreter, which the profile of the real toolchain's programs does not name); nothing else changed"""
    real = pl.profile

    def profile(program, writable=(), fork=False, execs=()):
        return real(program, writable, fork, execs) + '\n(allow process-exec (literal "%s"))' % ctx.interp
    return real, profile


def in_process(pl, ctx, name, home=None, patch=None):
    """the build of a project of its own run in this process, the tool's functions patched as given ({name: value});
    returns (status, what it printed, the work directory)"""
    project = ctx.project(name)
    w = os.path.join(ctx.work, name, "w")
    os.makedirs(w)
    ctx.set_mode("ok")
    real, allowed = allow_interp(pl, ctx)
    saved_attrs = {"profile": real}
    pl.profile = allowed
    for k, v in (patch or {}).items():
        saved_attrs.setdefault(k, getattr(pl, k))
        setattr(pl, k, v)
    caller_home = os.environ.get("ELAN_HOME")
    os.environ["ELAN_HOME"] = home or ctx.home
    buf = io.StringIO()
    try:
        with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
            status, _ = pl.build(project, w, 2048, 60)
    finally:
        for k, v in saved_attrs.items():
            setattr(pl, k, v)
        if caller_home is None:
            del os.environ["ELAN_HOME"]
        else:
            os.environ["ELAN_HOME"] = caller_home
    return status, buf.getvalue(), w


def case_confinement_missing(pl, ctx):
    """round 4: where the project's code cannot be confined (no sandbox-exec, another system) the build is refused,
    never run unconfined, never skipped"""
    status, out, w = in_process(pl, ctx, "confinement_missing", patch={"SANDBOX": "/nonexistent/sandbox-exec"})
    ok = status == 1 and "/nonexistent/sandbox-exec, which this machine lacks: refused" in out and ran_nothing(w) \
        and not os.path.exists(os.path.join(w, "axioms.log"))
    real_sys = pl.sys
    pl.sys = types.SimpleNamespace(platform="linux")
    try:
        why = pl.confinement_missing()
    finally:
        pl.sys = real_sys
    ok = ok and why is not None and "macOS alone" in why and "linux" in why
    return ok, "%d %s %s" % (status, out, why)


def case_probe_fails(pl, ctx):
    """round 4: a confinement that does not hold (a profile that refuses nothing) is found by the probe before any
    compile: refused"""
    status, out, w = in_process(pl, ctx, "probe_fails",
                                patch={"profile": lambda program, writable=(), fork=False, execs=():
                                       "(version 1)\n(allow default)"})
    ok = status == 1 and "the confinement does not hold on this machine" in out and "a write outside done" in out \
        and not os.path.exists(os.path.join(w, "build.out")) and runs_left(w) == []
    return ok, "%d %s" % (status, out)


def case_changed_after(pl, ctx):
    """round 4 (R3-1 (b)): a file the check loads changed after the tool wrote it, seen after the reader: a module of
    the lib, a file added to the lib, the reader's program, a file of the toolchain (its digest taken again, never
    cached)"""
    def lib_module(cmd, cwd):
        with open(os.path.join(cmd[4], "Sgcl", "Basic.olean"), "a") as f:
            f.write("changed")

    def lib_added(cmd, cwd):
        with open(os.path.join(cmd[4], "Init.olean"), "w") as f:
            f.write("forged")

    def reader_program(cmd, cwd):
        with open(os.path.join(cwd, "Axioms.lean"), "a") as f:
            f.write("-- changed\n")

    def toolchain_file(cmd, cwd):
        with open(os.path.join(cmd[3], "Init", "Prelude.olean"), "a") as f:
            f.write("changed")

    got = []
    for label, change, want, home in (("module", lib_module, "differ from what the tool wrote: Sgcl.Basic", ctx.home),
                                      ("added", lib_added, "differ from what the tool wrote: Init.olean", ctx.home),
                                      ("reader", reader_program, "differ from what the tool wrote: Axioms.lean", ctx.home),
                                      ("toolchain", toolchain_file, "%s differs from the digest" % os.path.realpath(
                                          os.path.join(ctx.changing, "toolchains", PIN_DIR)), ctx.changing)):
        real_confined = pl.confined

        def confined(label_, cmd, cwd, *a, **k):
            r = real_confined(label_, cmd, cwd, *a, **k)
            if label_ == "lean --run Axioms.lean":
                change(cmd, cwd)
            return r
        status, out, w = in_process(pl, ctx, "changed_" + label, home=home, patch={"confined": confined})
        got.append((status == 1 and "after the reader" in out and want in out
                    and not os.path.exists(os.path.join(w, "axioms.log")), "%s %d %s" % (label, status, out)))
    return all(g[0] for g in got), "\n".join(g[1] for g in got)


def case_parse_refused(pl, ctx):
    """round 6 (R5-1): the parser program reads a `#eval` the tool's own reading did not see: refused before any
    compile, the place named, no log"""
    _, w, rc, out, log = built(ctx, "parse_refused", mode="parsefinding")
    ok = rc == 1 and "Oracle.lean:2: `Lean.Parser.Command.eval`, a kind of command" in out \
        and "as the toolchain's parser reads it: not built" in out and log is None and calls(w) == [] \
        and "file\tSgcl/Tiny.lean" in saved(w, "parse.out")
    return ok, "%d %s %s" % (rc, out, calls(w))


def case_parse_stops(pl, ctx):
    """round 6: the parser program ends with status 1: refused, no compile, no log"""
    _, w, rc, out, log = built(ctx, "parse_stops", mode="parsefail")
    ok = rc == 1 and "the toolchain's parser refused or stopped (status 1" in out and log is None and calls(w) == []
    return ok, "%d %s %s" % (rc, out, calls(w))


def case_parsed(pl, ctx):
    """round 6: parsed_form over outputs of the parser program the test writes"""
    project = ctx.project("parsed")
    P = pl.read_project(project)
    rels = sorted(P["files"])

    def clean(rel):
        R = P["files"][rel]
        size = os.path.getsize(os.path.join(project, rel))
        return ["file\t" + rel] + ["import\t%s\t%d\t%s" % (rel, no, m) for m, no in R["imports"]] \
            + ["decl\t%s\t%d\t%s" % (rel, no, full) for full, _, no, _ in R["decls"]] \
            + ["end\t%s\tLean.Parser.Command.eoi\t%d\t%d" % (rel, size, size),
               "kind\t%s\t1\tLean.Parser.Command.declaration" % rel, "word\t%s\t1\tdef" % rel]
    base = [l for rel in rels for l in clean(rel)]
    T = "Sgcl/Tiny.lean"

    def run(lines, count=True):
        text = "\n".join(lines + (["parsed\t%d" % len(rels)] if count else [])) + "\n"
        return pl.parsed_form(text, P)
    got, ok = [], run(base) == []
    for label, lines, want in (
            ("error", base + ["error\t%s\t3\tunexpected token" % T], (T, 3, "parser refuses it: unexpected token")),
            ("missing", base + ["missing\t%s\t4" % T], (T, 4, "could not read")),
            ("kind", base + ["kind\t%s\t5\tLean.Parser.Command.eval" % T], (T, 5, "`Lean.Parser.Command.eval`")),
            ("word", base + ["word\t%s\t6\tnative_decide" % T], (T, 6, "`native_decide`, a word")),
            ("attr", base + ["attr\t%s\t7\tinit\t0" % T], (T, 7, "the attribute `init`:")),
            ("attr_args", base + ["attr\t%s\t7\tinline\t1" % T], (T, 7, "the attribute `inline` with arguments")),
            ("variable", base + ["variable\t%s\t8\trefused" % T], (T, 8, "a `variable` other than")),
            ("scoped", base + ["scoped\t%s\t9\tList" % T], (T, 9, "scopes to `List`")),
            ("unpaired", base + ["unpaired\t%s\t10" % T], (T, 10, "does not close the innermost scopes")),
            ("import", base + ["import\t%s\t1\tLean" % T], (T, 1, "`import Lean`")),
            ("decl_lean", base + ["decl\t%s\t11\tSgcl.Tiny.hidden2" % T], (T, 11, "`Sgcl.Tiny.hidden2`, which the "
                                                                              "toolchain's parser reads here")),
            ("decl_mine", [l for l in base if not l.startswith("decl\t%s\t5\t" % T)],
             (T, 5, "`Sgcl.Tiny.get_ok`, which the tool's reading finds here")),
            ("not_read", [l for l in base if not l.startswith("file\t%s" % T)] + ["file\tOther.lean"],
             (T, 0, "did not read")),
            ("short", [l if not l.startswith("end\t%s\t" % T) else "end\t%s\tLean.Parser.Command.eoi\t10\t900" % T
                       for l in base], (T, 0, "stopped at 10 of 900 bytes")),
            ("exit", [l if not l.startswith("end\t%s\t" % T) else "end\t%s\tLean.Parser.Command.exit\t9\t9" % T
                      for l in base], (T, 0, "by `Lean.Parser.Command.exit`")),
            ("extra", base + ["file\tOther.lean"], ("Other.lean", 0, "the project does not hold")),
            ("odd", base + ["fake: something"], ("(the parser's output)", 0, "a line of no form")),
            ("no_count", None, ("(the parser's output)", 0, "the output is not whole"))):
        found = run(base, count=False) if lines is None else run(lines)
        good = any(f[0] == want[0] and f[1] == want[1] and want[2] in f[2] for f in found)
        ok = ok and good
        got.append("%s: %s %s" % (label, "ok" if good else "FAILED", found))
    return ok, "\n".join(got)


CASES = [("reader", case_reader), ("brace", case_brace), ("hide", case_hide), ("reading", case_reading),
         ("macros", case_macros), ("attributes", case_attributes), ("variable", case_variable),
         ("axioms_log", case_axioms_log), ("absent", case_absent), ("not_installed", case_not_installed),
         ("bad_pin", case_bad_pin), ("build", case_build), ("stale", case_stale), ("unimported", case_unimported),
         ("refused", case_refused), ("replay", case_replay), ("sorry_warning", case_sorry_warning),
         ("stray_module", case_stray_module), ("noninit", case_noninit), ("unreplayed", case_unreplayed),
         ("kernel_refuses", case_kernel_refuses), ("module_elsewhere", case_module_elsewhere),
         ("lib_file", case_lib_file), ("init_line", case_init_line), ("unknown_line", case_unknown_line),
         ("digest", case_digest), ("oracle_dir", case_oracle_dir), ("oracle_cxx_refused", case_oracle_cxx_refused),
         ("oracle_side", case_oracle_side), ("oracle_paths", case_oracle_paths), ("capped", case_capped), ("inside", case_inside),
         ("probe", case_probe), ("import", case_import), ("lakefile", case_lakefile), ("scan", case_scan),
         ("confinement_missing", case_confinement_missing), ("probe_fails", case_probe_fails),
         ("changed_after", case_changed_after), ("parse_refused", case_parse_refused), ("parse_stops", case_parse_stops),
         ("parsed", case_parsed)]


def main(argv):
    only = None
    if argv[:1] == ["--case"] and len(argv) == 2:
        only = set(argv[1].split(","))
        unknown = only - {n for n, _ in CASES}
        if unknown:
            sys.exit("proof_lean_test: no case %s" % ", ".join(sorted(unknown)))
    elif argv:
        sys.exit("usage: proof_lean_test.py [--case NAME[,NAME...]]")
    sys.path.insert(0, os.path.join(TREE, "tools"))
    sys.dont_write_bytecode = True
    import proof_lean
    global RUNNER_PATH
    work = tempfile.mkdtemp(prefix="proof_lean_test.")
    failures, ran = [], 0
    try:
        interp = interpreter()
        if interp is None:
            # the condition stated, not skipped: the fake toolchain runs confined as the real one does
            failures.append("no Python on this machine runs under the confinement (sandbox-exec with no new "
                            "process): the cases that build cannot run")
        RUNNER_PATH = os.path.join(work, "runner.py")
        with open(RUNNER_PATH, "w") as f:
            f.write(RUNNER % {"tools": os.path.join(TREE, "tools"), "interp": interp or sys.executable})
        ctx = Ctx(work, proof_lean, interp or sys.executable)
        for name, fn in CASES:
            if only is not None and name not in only:
                continue
            ran += 1
            try:
                ok, detail = fn(proof_lean, ctx)
            except Exception:
                ok, detail = False, traceback.format_exc()
            print("%-14s %s" % (name, "ok" if ok else "FAILED"))
            if not ok:
                failures.append("%s: %s" % (name, detail))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    for f in failures:
        print(f)
    print("proof_lean_test: %d of %d cases failed" % (len(failures), ran))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
