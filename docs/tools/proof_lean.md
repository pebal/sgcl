# The Lean models of a class's proof

`tests/proof_lean/` is a Lean 4 project (DESIGN 1545, 1546). It holds models of the library's C++ bodies, written by
hand from the code, and the theorems about them that carry the steps of a proof file marked `checked lean`. Today the
only such file is `math::money`'s, `tests/math/proof/money.proof`. Two tools of `tools/` run it. `tools/proof_lean.py`
builds the project and runs it: every file read by the toolchain's own parser and held to a closed form before
anything is compiled, each module compiled by the toolchain's own `lean`, the replay of the build by Lean's own kernel
checker, the axioms and statement of every theorem read by a program of the tool's own from its own
replay of the build in the kernel, `proof_check` over
the proof file, and the models as a program held against the C++ members. Every one of those steps that runs a
program over the project's code runs confined by the system, so that it can write nowhere but a directory of its own
and start no process. `tools/run_capped.py` is the watchdog every one of those runs goes through.

## What a proof of a model establishes

A model is a Lean definition written by hand from one C++ body. Models are of two kinds, and each file's head
comment says which kind its models are and what of the code they leave out:

- **Statement by statement.** `parse` (the body of `_parse`) and `formatValueC` (`format_value`) follow the body
  line by line: the same loops, the same tests, the same positions. Their arithmetic goes through the operations of
  `Sgcl/Basic.lean`. `sub a b h` is a `size_t` difference that needs a proof `h` that it does not wrap. `add` is a
  sum that needs a proof that it stays below 2^64. `subI` is an `int64_t` difference that needs a proof that it does
  not overflow, and `negI` a negation with the same proof. `toSize x h` is the conversion of an `int64_t` to
  `size_t`, which needs a proof that `x` is not below zero. Lean's own `t[i]` needs a proof that `i` is below the
  array's size, and `substrL`, a `substr`, one that its position is at most the size. Such a model elaborates only
  when every one of those proofs is given. Each proof is checked by Lean's kernel, so "the model elaborates" means:
  no index of the model reads past its object, and no sum, difference or conversion of sizes wraps.
- **What the body computes.** The other models state the body's result at the level a step needs and do not follow
  its lines. `moneyToString` and `formatValue` are texts over natural numbers. `moneyLen` and `decLen`
  (`Written.lean`) are the length of `to_string`'s text, not its writing; the theorem `moneyToString_length` holds
  them equal to the length of `moneyToString`'s text. `Currency.lean`'s `M` holds an amount as an integer, of
  which the theorems use only whether it is zero. `Allocate.lean` brings the ratios to one scale and lets the sort
  be any permutation of the positions. What such a reduction leaves out is the transcription below, read and not
  checked.

The theorems state what a step needs about the model, for example that the count `written` equals the length of the
text `to_string` writes. Some steps are closed by the model elaborating; the proof file then cites the model by its
own name (`checked lean Sgcl.Money.parse`). That works because the definition's value holds every proof in its body,
and the axioms collected from the definition reach each of them. A theorem is cited by its name. Either way, the
citation holds only when the name's axioms are among Lean's three standard ones (`propext`, `Classical.choice`,
`Quot.sound`), as the build's log states.

The log is written by the reader, a program of `proof_lean.py`'s own and no file of the project. It is elaborated
with `import Lean` alone, so no command, macro or notation of the project takes part in its elaboration. It imports
the toolchain's modules the library imports (Lean's core library, `Init`, alone) from the toolchain's `lib/lean`
alone, and lists each with the file it came from. The library's modules it never imports. It reads each module's
compiled file once, as data, in the order of the imports, and holds the file's parts to each other: its list of
names to the names of its declarations, its imports to `Init` and the library's modules before it. It then hands
the file's declarations (its array of constants) to the kernel, through Lean's own `Kernel.Environment.replay`, over
the toolchain's modules and the library's modules it replayed before. The kernel checks each one again, a theorem's
proof against its statement included, and refuses the file at the first it does not accept. Every fact the reader
prints comes from the environment of the declarations the kernel accepted: the file's lookup table (the index of
names a module file holds beside its arrays, through which an import finds a declaration), its extensions' entries
(of which it reads only whether an `init` attribute has one) and its other parts are never read. So no code of the
project runs while it reads, and a file whose lookup table gives a theorem another statement than its declaration
does (a compile of the project may write its own module's file, below) gives the declaration's. For each public
theorem and definition it prints the axioms its constant rests on, its binders, and its statement as the kernel
accepted it. The statement is printed by the reader's own printer over the term (Lean's pretty printer would run a
notation's printer of the project), and the printer leaves out nothing the kernel checked: a constant applied to
implicit or instance arguments is printed whole, every argument shown, `(@LE.le.{0} Sgcl.T inst n m)`. Two forms
are shortened, and only where nothing is lost: a numeral, `(64 : Nat)`, and an operator, `(n ≤ (64 : Nat))`, over one
of the toolchain's own types (`Nat`, `Int`, `String`, `Char`, `Bool`, the unsigned integers) with every instance the
one the toolchain itself gives, as Lean finds it among the toolchain's modules alone. An instance of a class of the
toolchain at types of the toolchain that is not that one (a project's `instance loose : LE Nat`, or one written into
the statement) is printed whole and named on an `instance` line of the log as well, which `proof_check` reports
(`K14`): `n ≤ 64` would read as the order of the natural numbers and state another thing. The closed form already
refuses an `instance` command and `@` before any compile; this line stands behind it. A binder named like a
constant, or like a binder around it, is marked (`n⁺1`). A command of the project such as `#print axioms` could be
rewritten by a macro of the project to print what it likes; the reader runs nothing of the project.

More stands behind the log. Before anything is built, the toolchain is held to its files: every file and link under
its directory is hashed, and the digest is compared with the line `tests/proof_lean/lean-toolchain.sha256` records
for the pin and the platform. A toolchain that differs, or a pin with no line, is refused, since a changed file of
the toolchain (its `Init`, its `leanchecker`) would change what every later check means. The digest is taken again
after the reader, so a file of the toolchain changed during the run refuses it too. Each run builds in a new directory
of its own under the work directory, removed at its end with any an earlier run left, so nothing an earlier run wrote
enters a later check.

No `lake` runs. The tool compiles the library's modules itself, in the order of their imports, each by the
toolchain's `lean` with the options of `lakefile.toml`'s closed form, from a copy of the sources no step may write.
Each compile writes into a new directory of its own. After it, that directory must hold the module's compiled file
alone, a file of its own (not a link, not a second name of another file). The tool copies it into the run's library
directory, which only the tool writes, where the later compiles and the replay find it and the reader reads it, and
records its SHA-256. A compile whose output says that a declaration uses `sorry` refuses the build. That output is
read from the compile's pipe, never from a file a compile could write. The toolchain's `leanchecker` replays every
module of the library, the toolchain's `lib/lean` first in its search path. It reads each module's array of
constants and checks every declaration in it again in the kernel, so a declaration that reached the build without
the kernel's check (an option or a program of the project that turned it off) fails the build. Then the reader runs
and replays the same files again itself, as said; its replay, not `leanchecker`'s, is what its facts come from. Run
over module files whose parts disagree, `leanchecker` passed a lookup table that gave a theorem `0 = 1`, a list of
names that renamed one, an import of `Lean` and a declaration given twice; it refused only a changed array of
constants (round 5, measured with the pinned toolchain). Every step runs with `LEAN_ABORT_ON_PANIC` set, so a panic
of the toolchain's runtime ends the program (status 134) and refuses the build: given a module file whose import it
could not finish, `leanchecker` panicked, went on with a default value and ended with status 0.

After the reader, every file a step loaded is held to what the tool wrote: each module of the run's library to the
digest recorded when it was copied, no other file in that directory, and the tool's programs (the parser's reading,
the reader, the probe) to their texts. The
toolchain's digest is taken again, as said. A difference refuses the build. Every module of the library must be
among those the reader replayed, each from the run's library directory, and the reader's modules of the toolchain
must come from the toolchain's `lib/lean` and be of Lean's core library (`Init`) alone, the one thing the closed form
lets the project import. A module of another target, one found elsewhere, one the reader did not replay, or one of
the toolchain outside `Init` refuses the build. So does a module of the library that holds what runs at an import
(an `init` attribute in any form), and a constant a cited name reaches that the environment does not hold, which
the axioms Lean collects pass over. The log's first two lines say that the replay passed and that the tool built the
library with every step confined, read every file of the project by the toolchain's own parser before any compile
and held each to [the closed form](#the-closed-form), and read every fact of the log from the declarations the kernel
accepted in the reader's own replay of the module files, the second naming the count of files read and the
toolchain's digest, taken before the build and after the reader. `proof_check` requires both lines, requires each
cited name's module to be among those replayed and each cited name's statement to be in the log (`K10`), and holds
each cited statement against the theorem's line (`K14`, below).

What such a proof does not establish:

- **That the model is the body.** The model is a transcription, and nothing checks it mechanically. Three things
  hold it to the code. Each model carries a tie line per body it stands for, directly above its definition (only
  comments, doc comments, attributes and blank lines between): `-- tie: <proof file> | <body key> | <stamp>`. The
  stamp is `proof_check`'s own stamp of that body, so a change of the body fails the check (`K6` on the step,
  `K12` on the tie) until someone has read the model against the new body again. In a file of models (a file of a
  directory where a file holds a tie of the proof, `Sgcl/Money/` for money's) every definition carries a tie or a
  line `-- untied: <why>`, directly above it or at the end of its first line: a reading device of the statements, a
  call into the standard library or another class, the invariant. A definition with neither is a `K12`, so a model
  whose tie was removed is seen even where another model ties the same body. A tie line is renewed by hand after
  that reading, and nothing records the reading but the stamp: the same trust the record of
  [the tie](proof_tie.md) asks. The reviewer reads every model against its body, and each `-- untied:` reason. And
  the oracle runs the models as a program beside the C++ members, over a domain of inputs, and compares the outputs
  whole.
- **The premises.** A hypothesis of a theorem is one of five things, and the theorem's comment says which: a premise
  of the proof file, checked as the premise says (the decimal's offset bound, `P-decimal`; a scale that is an
  `int32_t`; `pad_with`'s output, `P-pad`; a text below 2^56 bytes, `P-target`; a code of three letters,
  `P-currency`); the body's own refusal before the place, a throw or an early return, its line of the source named
  (`allocate`'s `n == 0` and `sum.sign() == 0`, `split`'s `parts == 0`, `_parse`'s text over 1024 bytes); the
  invariant on entry (`I2` of `+` and `-`); what an earlier step leaves (`L-scan`'s positions); or the case the
  theorem speaks of (the sum returns). The Lean side assumes them. The statement a reviewer reads against a step's
  sentence is the log's, the type the kernel checked, every implicit and instance argument shown but where a numeral
  or an operator over the toolchain's own types takes the toolchain's own instances. `proof_check` holds it against
  the theorem's line, so a binder the line does not show (an instance or a named binder a `variable` put in) is a
  `K14`, and so is an instance of a class of the toolchain at its types other than the toolchain's own (a `loose :
  LE Nat` under `n ≤ 64`), named on the log's `instance` line.
- **C++ beyond what the model writes.** The model's numbers are Lean's integers. A C++ conversion, an overflow or a
  narrowing is stated only where the model writes it as `sub`, `add`, `subI`, `negI`, `toSize` or a bound. A `char`
  is a byte (`UInt8`), which agrees with the code wherever the code tests a byte against ASCII ranges. A fill is a
  `Char`, a Unicode scalar value: a `char32_t` fill that is none (a surrogate, a value above U+10FFFF) is outside
  `C-field`, and `P-pad` says nothing of what `pad_with` writes for it. A call into another class (`std::find`,
  `decimal`'s parse, `pad_with`) is a premise, not a model.
- **A model reached by no name.** `proof_check` follows a cited name to the models it rests on through the words of
  each declaration's text. A definition reached by no word of the text, through an instance, a coercion, a notation
  or a `simp` set that names no lemma, is not followed, and its tie is not held to the step. A word that matches
  more than one declaration is followed to each, which checks more ties, never fewer.
- **The oracle's other inputs.** The oracle compares outputs over the generator's domain only, about 111 000 calls.
  It runs the models through Lean's compiler, which the kernel does not check, so a difference it finds is a fact,
  and its silence is evidence, not proof.
- **The other platforms.** The model is of the body the tie stamps on this machine (arm64, LP64).

## The confinement

Every step that runs a program over the project's code runs confined by macOS's sandbox (`sandbox-exec`): each
compile, where a command, an initializer or an elaborator of the project may run; the parser's reading; the replay;
the reader; the probe; and in `oracle` the compiles to C and the models' program. The profile of a step allows everything but this:

- no write but into the step's own new directory and `/dev/null`: not into the toolchain, the work directory, the
  run's sources or library, the system's temporary directory, nor through a link or a second name made inside the
  step's directory to a file outside (the system checks the file written, not the name);
- no process started (no `fork`, no `posix_spawn`) and no program executed but the step's own, so nothing outlives
  the step's caps and no program of the system acts for the step;
- no network, no lookup or registration of a system service, no shared memory or semaphores of the system, no
  signal to another process and no inspection of one.

Only `leanc` in `oracle`, which no code of the project runs in, may start processes, and only of the toolchain's
own programs (its `clang` and linker); it too writes only into its own directories. Each step also runs under
`run_capped.py`'s caps: memory and time, 256 MiB for each file it writes (the system's file-size limit, a write past
it ends the writer by SIGXFSZ), and 1 GiB or 10 000 entries for its directory, sampled every quarter of a second.
Its output is read from a pipe into the tool's memory, at most 64 MiB of it (1 GiB for the oracle's two sides).

So what the project's code can change is bounded by the system, not by a reading of its text: a step that runs it
can write only the directory the tool reads its result from, and the tool checks that result's form, copies it, and
holds every file later steps load to what it copied. Before the first compile of every build, a probe of the tool's
own runs confined as a compile and tries a write into its directory, a write outside, a write into the system's
temporary directory and a process: unless exactly the first is done and the others refused, the build is refused.
The confinement is a fact of the run on that machine, not a reading of the profile language.

It needs macOS and `/usr/bin/sandbox-exec`. Where either is missing, or the probe does not end as it must, the build
is refused (status 1), never run unconfined and never skipped. A confinement for Linux or Windows is owed;
until it exists, the tool refuses to build there.

## The closed form

The kernel checks that the declarations of a module file agree with each other: each proof against its statement,
each definition against its type. It does not check that they are the declarations the file's text shows. A compile
in which code of the project runs (an `#eval`, an initializer) may write its own module's file from any text it
likes, nothing forged, the bytes of an honest compile of another text, and every later step then checks that file's
declarations faithfully (the review's R5-1: a theorem whose text says `(0 : Nat) = one`, `one := 1`, was accepted with
no axiom, the file written from a twin text in which `one := 0`). So the link from a model's text to the declaration
the log speaks of holds only while no code of the project runs in a compile, and that is what the closed form keeps.
It is decided by the toolchain's own parser.

Before the first compile of every build, a program of `proof_lean.py`'s own (`Parse.lean`, generated at each run
like the reader, never a file of the project) runs confined like the reader, with `import Lean` alone. It reads each
`.lean` file of the project as data and parses it with Lean's parser (`Lean.Parser.parseHeader`, then
`parseCommand` command by command) over the environment of the toolchain's `Init`, the one in which a compile of a
file of the project parses, with the two options of `lakefile.toml`. It elaborates nothing of the project. For each
file it prints every kind of syntax node of the parse (commands, terms, tactics, attributes) with the line it first
stands on, every word (each part of a name, each keyword), the name of every simple attribute and whether it has
arguments, the binders of every `variable`, the imports, every declaration's full name and line, the namespaces an
`open` or a `namespace` could activate syntax of, the parser's errors and the places it could not read, and where its
last command ended against the file's end. A reading by the parser a compile uses cannot disagree with the compile's
about where a string, a comment or a command ends, which is what every rejected round turned on.

The tool holds that reading to the closed form and refuses the build, each place named, for:

- a kind of syntax outside the closed form's list (`PARSE_KINDS` in `proof_lean.py`): the kinds the money proof's
  models, theorems and the oracle's program use, about two hundred, each read for whether it runs code of the
  project at elaboration or changes how a later text is read. On it: the declarations (`def`, `theorem`, `abbrev`,
  `structure`, `inductive` with `deriving`), `namespace`, `end`, `open` of a namespace, `variable`, `#check`,
  `#print`, the attribute `simp`, the simple attributes, the terms, and the tactics that rewrite, split, case on,
  decide by the kernel's or the elaborator's reduction and close by linear arithmetic. Off it, so refused:
  `#eval`, `#exit`, `run_cmd`, `initialize`, `elab`, `macro`, `macro_rules`, `syntax`, `notation` and the infix
  forms, `set_option`, `open … in`, `deriving instance`, `mutual`, `private`, `section`, `prelude`, `instance` and
  `@[instance]` (an instance changes what a later statement's notation means), `@` (which writes an instance into a
  statement), `native_decide`, a tactic's configuration (`decide +native`), `dbg_trace`, `sorry`. A kind a new model needs is
  added to the list, read so, in the change that needs it;
- a forbidden word, the list below, as the parser reads it (`Lean.reduceBool` in a term among them);
- a simple attribute outside the eight below, or one with arguments (`@[implemented_by g]`, `@[init]`, `@[csimp]`);
- a `variable` whose binders are not all implicit binders of `Type` alone;
- an `open` or a `namespace` any of whose possible namespaces holds syntax the toolchain scopes to it (the toolchain's
  parser holds scoped syntax for `Int`, `List`, `Array`, `Lean`, `String.Internal` and a few more), which would
  change how the rest of the file is read. The program follows the scopes as Lean keeps them, learned by running the
  toolchain (round 7): `namespace A.B` and `section A.B` open one scope a part of the name, and `end` closes one a
  part, also across commands (`namespace A`, `namespace C`, `end A.C`). An `open` lasts to the end of the scope it
  stands in, and each of its names is looked up under every prefix of the current namespace and under every
  namespace opened before it in the scopes in effect, the names before it in the same command among them. So
  `namespace String.P`, `end P`, `open Internal`, which leaves Lean in `String`, is refused, and so is `open String`
  then `open Internal`. A `namespace` is never looked up through an `open`. Every name an `open` could mean counts
  as opened, which may be more than Lean opens, never less;
- an `end` that does not close the innermost scopes as Lean pairs them (Lean refuses it too), since what an `open`
  means after it could not be followed;
- an import of a module outside the library;
- a declaration that the parser reads and the tool's own reading below does not, or the other way, or at another
  line: the ties and the statements `proof_check` reads (`K12`, `K14`) come from that reading;
- an error of the parser, a place it could not read, a file it did not read to its end (a `#exit`, a parse that
  stopped), a file it did not read, an output with no last line counting the files.

What could still move a parse between this program and a compile is named and refused: a token or parser the file
or an imported module adds (no kind that declares syntax is on the list, so neither a file nor the library adds one;
a notation one module declares and another uses is refused in the first), a scoped syntax of the toolchain an `open`
or a `namespace` activates (above, every way the scopes change what an `open` means), and an option (no `set_option` is on the list). The project's two tactic macros of
rounds 0 to 5 (`splits_omega`, `ite_omega`) were written out where they were used for the same reason: a macro adds
a token, and the text after it is read by a parser the file itself changed.

The tool's own reading of the text, below, is a first pass: it needs no Lean, so `scan` and `proof_check` (`K13`) run
it, and the build runs it before anything else. It holds the project to the same form, coarser where it cannot tell
(a file it cannot read as Lean does is refused); what it lets through, the parser's reading decides:

- no word that takes something on trust, runs a program of the project or gives it a syntax of its own: `sorry`,
  `admit`, `sorryAx`, `stop`, `native_decide`, `native`, `ofReduceBool`, `ofReduceNat`, `reduceBool` and
  `reduceNat` (the kernel and the elaborator run the compiled code of the project to reduce them), `axiom`, `unsafe`,
  `implemented_by`, `extern`, `partial` and `opaque` (the kernel sees such a constant without its body, so the
  proofs in it reach no axioms read), `debug` and `skipKernelTC` (every `set_option debug.*`), `elab`,
  `elab_rules`, `run_tac`, `run_cmd`, `run_elab`, `initialize`, `builtin_initialize`, `include` (a hypothesis its
  theorem's statement does not show), `macro` and `macro_rules` (a macro in any form), `syntax`, `notation`, `infix`,
  `infixl`, `infixr`, `prefix`, `postfix`, `declare_syntax_cat`, `app_unexpander` and `binder_predicate`. A word found
  in either reading counts, so `"{sorry}"` in a plain string counts too. A word in a comment or a character literal
  does not count. A name of the project that is one of these words is refused as well, so a model's names avoid them;
- a `variable` only of implicit binders of types, `variable {D : Type}`, which a theorem takes only where its
  statement names them, the next line of code a new command; an instance binder (`variable [C]`, which every later
  theorem takes) or an explicit or hypothesis binder would stand in no theorem's line;
- no attribute but `simp`, `inline`, `noinline`, `macro_inline`, `reducible`, `irreducible`, `semireducible` and
  `specialize`, in `@[…]` and `attribute […]` alike: `init` and `builtin_init` run a program of the project at
  every import of its module, so in the build's later compiles, and the others (`extern`, `export`, `csimp`,
  `instance`, an elaborator's or a macro's) hand the compiler or the elaborator code of the project. The parser's
  list is narrower: `attribute […]` is not on it;
- no `#` command but `#check` and `#print`, which print: `#eval` runs a program of the project at elaboration,
  and `#guard`, `#reduce` and the rest are refused with it;
- no `import` of a module outside the library (`import Lean` would bring the elaborator's programs);
- `lakefile.toml` holds only `name`, `version`, `defaultTargets = ["Sgcl"]`, `leanOptions` with
  `relaxedAutoImplicit = false` and `autoImplicit = false` alone, the one `[[lean_lib]]` with `name = "Sgcl"` and no
  other key, and `[[lean_exe]]` tables with `name` and `root` alone, rooted outside the library; any other key or
  value is a finding (`moreLeanArgs`, `precompileModules`, a `[[require]]`);
- no `lakefile.lean`, and no package in `lake-manifest.json`.

The closed form keeps out of the project every way Lean runs a project's code at elaboration that the toolchain
offers a project importing only `Init`: a command (`#eval`, `run_cmd`), an elaborator or a tactic of the project
(each needs `import Lean`, refused), a macro, an `initialize` or an `init` attribute (run at each import of the
module), an `implemented_by`, `extern` or `export` handing the compiler other code, a reduction the kernel or the
elaborator does by running compiled code (`native_decide`, `Lean.reduceBool`), an option on the command line, or a
`lakefile.lean` (a program itself; no lakefile runs in the build anyway). A `deriving` clause runs the toolchain's
handlers, not the project's. The link from the models' text to the declarations the log speaks of rests on this
form, as the toolchain's parser reads it and as the list allows it. The confinement and the reader bound what a miss
would reach: code of the project that ran in a compile could write nothing a later step loads but its own module's
file, the reader takes its facts from that file's declarations as the kernel accepted them, never from its lookup
table, and every file the steps load is held to what the tool wrote; so a statement over the toolchain's constants
alone stays true, and a miss could change only the project's own declarations.
The models run as a program only in `oracle`, after the check has ended, confined in a directory of their own.

## The reading of the sources

The tool's own reading, the first pass of the closed form, reads each file once with `proof_lean.py`'s own lexer and
gives two readings that share every boundary of comments, strings and character literals: one with every string
blank, and one with the text between a string's `{` and its `}` read as code, as Lean reads an interpolated string's
terms. A finding in either counts. Whether Lean reads a given string as interpolated depends on what stands before it,
so the file is held to a form in which both answers end the string at the same place. Where this reading cannot tell
how Lean lexes a place, the file is refused as one that can be read two ways, the place named:

- an escape outside `\\`, `\"`, `\'`, `\n`, `\t`, `\r`, `\xHH`, `\uHHHH` and a backslash before a line break, after
  which Lean lexes on inside the string or the character literal where it does not read it (`\{` included, which
  Lean reads only in an interpolated string, so whether it does depends on what stands before the string);
- a string, a raw string, a comment or a `«` with no end;
- a `{` in a string with no `}` before the string's end, or a term between them holding a `"`, a `'`, a `\`, a `{`,
  a `«`, a backtick, `--` or `/-`;
- a `'` that may open a character literal after a character outside ASCII, after a `.` or after a number (`↦'"'`,
  `id.'"'` and `1'"'` are character literals to Lean, `𝒜'"'` an identifier and a string), and a raw string after the
  same characters (`↦r"\"` is a raw string to Lean).

Comments nest, and `/--` and `/-!` open a doc comment with three characters, so `/--/` opens one. What Lean does with
each of these forms was learned by running the pinned toolchain over it. Every rejected round found a text this
reading, or an earlier one, took differently from Lean; the closed form no longer rests on it, but on the parser's
reading above, and a declaration the two readings do not both see refuses the build.

## The project

| File | What it holds |
|---|---|
| `lakefile.toml`, `lean-toolchain`, `lake-manifest.json` | The project: no package (Lean's core library alone), the toolchain pinned (`leanprover/lean4:v4.37.0-rc1`), an empty manifest. No `lake` runs: the tool reads from `lakefile.toml` the options of the compiles and the root of the program `oracle` |
| `lean-toolchain.sha256` | The pinned toolchain's digest per platform: the count of its files and the SHA-256 of their manifest, recorded once by the coordinator from the toolchain as elan installed it (`proof_lean.py digest` prints the line) |
| `Sgcl.lean` | The library's root: an `import` of every module (a module it does not import would not be built, and `proof_lean.py` refuses it) |
| `Sgcl/Basic.lean` | The checked operations `sub`, `add`, `subI`, `negI`, `toSize` and their `simp` lemmas |
| `Sgcl/Digits.lean` | Digit lists and their values |
| `Sgcl/Money/*.lean` | `math::money`'s models and theorems, a file per group of bodies, each definition with its tie lines, or an `-- untied:` line saying why it has none, above it |
| `Sgcl/Decimal/Round.lean` | `math::decimal`'s rounding (DESIGN 1574): the models of `round_away`, `round_div`, `round_div_pow10` and `rescale` and their theorems, tied to `decimal.proof` |
| `Sgcl/Decimal/Text.lean` | `math::decimal`'s digit loops: the models of `wide_digits` and of `to_string`'s layout and length, and their theorems |
| `Sgcl/Decimal/Estimate.lean` | `math::decimal`'s estimate of a magnitude's decimal digits from its bit length (DESIGN 1574, fix round 1): the model of `decimal_digit_estimate` and the theorem that it is never above the count, for every bit length |
| `Oracle.lean` | The models as a program (the executable `oracle`): it reads the oracle's lines and prints what each model gives; money's lines and decimal's, each set by its own first words |
| `oracle/money.cpp` | The C++ side of money's oracle, which `oracle` compiles against the built library: the same lines, the members' answers in the same form |
| `oracle/money_inputs.py` | The generator of money's lines: every state of 26 amounts at 7 scales in 8 currencies and `money()`, each member by every argument form at its boundaries, the texts of `parse` around its forms, and fills of 1 to 4 bytes in UTF-8 |
| `oracle/decimal.cpp` | The C++ side of decimal's oracle (`--side oracle/decimal.cpp`): `round_div`, `round_div_pow10` and `rescale` over decimal's lines |
| `oracle/decimal_inputs.py` | The generator of decimal's lines: every mode, dividends and divisors at and past `int64_t`'s ends, both signs, ties, `k` on both sides of 18 and of the shortcut's condition, scales up, down and the same |

Every file starts with the header block. The project is never built in the tree: `proof_lean.py` copies it into a
new directory of the work directory at each run and builds there. The file of the axioms is written into the work
directory at each run and is never committed.

## Running it

```sh
python3 -I tools/proof_lean.py scan --project tests/proof_lean
python3 -I tools/proof_lean.py build --project tests/proof_lean --work /tmp/proof_lean
python3 -I tools/proof_lean.py check --project tests/proof_lean --work /tmp/proof_lean \
    --proof tests/math/proof/money.proof
python3 -I tools/proof_lean.py digest --project tests/proof_lean
python3 -I tools/run_capped.py --mb 2048 --seconds 60 -- sleep 1
```

- `scan` reads the sources alone, without Lean. It lists the declarations, the tie lines and `-- untied:` lines
  with the definition each stands above (or `no definition`), the forbidden words, the other findings of the closed
  form and any module the root does not import, and exits 1 for any of them.
- `build` looks for the pinned toolchain where elan installs it: `$ELAN_HOME`, else `~/.elan`, then
  `toolchains/leanprover--lean4---v4.37.0-rc1/bin`. It runs that toolchain's own `lean` and `leanchecker`, never
  elan's proxy and never `lake`, so nothing is fetched and no lakefile runs. A project outside the closed form is
  refused first, nothing built, and so is a machine where the steps cannot be confined. Then it holds the toolchain to
  the digest `lean-toolchain.sha256` records (each taking of it about 3 s of CPU, measured in round 3), copies the
  project's files into `<work>/run.*/src`, a new directory of this run alone, removing first any such directory an
  earlier run left, and writes the parser's reading, the reader and the probe (generated at each run from the tool,
  never files of the project) into the run's `tool` directory. It runs the probe; runs `lean --run Parse.lean` with
  the toolchain's `lib/lean`, the run's sources and every `.lean` file of the project, confined, and refuses a
  project outside [the closed form](#the-closed-form) as that reading gives it, each place named, before anything is
  compiled; compiles each module of the library in import order,
  confined, with `lean -o <run>/out/<k>/<module>.olean <file>`, holds each compile's directory to its one module file
  and copies it into `<run>/lib`; refuses a build that says a declaration uses `sorry`; runs `leanchecker` over every
  module of the library with the toolchain's `lib/lean` first in `LEAN_PATH` and the run's `lib` second, then
  `lean --run Axioms.lean` with the toolchain's `lib/lean`, the run's `lib`, the library's modules in import order
  and every public theorem and definition, each confined. The reader replays the module files in the kernel and
  ends with status 1 and a line `refused` when a file's names differ from its declarations, it imports anything but
  `Init` and the library's earlier modules, it holds a declaration twice, or the kernel refuses a declaration of it.
  After the reader the tool takes the toolchain's digest again and holds the run's `lib` and the reader to what it
  wrote. It refuses a module of the library the reader did not replay or found outside the run's `lib`, a module of
  the toolchain from elsewhere or outside `Init`, a module of the library that holds an `init` attribute, a constant
  the environment lacks, and a name the reader gave no answer for. Only when all of it passes does it write
  `<work>/axioms.log`: the line `proof_lean: leanchecker replayed N modules (…): status 0`, the line
  `proof_lean: built by tools/proof_lean.py, each step confined (…); every file of the project read by the
  toolchain's own parser before any compile, each kind of its syntax on the closed form's list, so that no code of
  the project ran in a compile and the declarations below are the ones Lean elaborates from its text: N files; every
  fact below read from the declarations the kernel accepted in the reader's own replay of the library's module files,
  never from a file's lookup table: …` with the toolchain's digest,
  then a line `axioms`, `binders` and `statement` per name and an `instance` line per instance of the kind `K14`
  reports, its fields apart by tabs; a refused run leaves no log. Each step's output is saved beside it
  (`parse.out`, `build.out`, `leanchecker.out`, `axioms.out`) for the reader of the run; no check reads them back. The run's
  directory is removed at its end, refused or not. One build runs at a time, under a lock on `<work>/lock`. Each step
  runs under `run_capped.py`'s caps: 8192 MiB for the process group and 900 s by default, `--mb` and `--seconds` to
  change them, and the caps of a file, a directory and the output of [the confinement](#the-confinement).
- `check` is `build`, then `tools/proof_check.py` over the proof file with `--lean-axioms <work>/axioms.log`. Its
  status is `proof_check`'s. `--root`, `--cxx` and `--cxx-flags` are passed on.
- `oracle` is `build`, then, once the check has ended, two programs in another new directory `<work>/oracle.*`,
  removed after. First the C++ side: the file `--side PATH` names in the project (`oracle/money.cpp` by default)
  compiled by `--cxx` with `--cxx-flags` (one
  string, split as a shell does), the definitions of `--cxx-defs` (the library's interface definitions, split the
  same way), `-std=c++20 -O2`, the tree's root (`--root`, by default the directory two above the project) as the
  include path, and linked with `--lib` (the built library; a shared one is found by its directory as the rpath) and
  the system's libraries the library links with, under the caps of a step and not confined, since no code of the
  project is in it. The ctest gives the build's compiler, its flags (with the build's sanitizer) and its library,
  so the entry runs in a build directory where only the library and the test programs were built (round 8: a
  program target of its own was built only where a request named it). A compile that fails refuses the run with the
  tail of its output, never a skip; the whole output is in `<work>/oracle.cxx.build.out`. Then the models: the
  library's modules and the program's root (`[[lean_exe]]` `oracle` of `lakefile.toml`) compiled
  to C by the toolchain's `lean`, each confined as in the check, then compiled and linked by the toolchain's `leanc`.
  The program `oracle` is code of the project, and this is the one place it runs, confined with no write and no
  process. The tool writes the generator's lines (`--inputs SCRIPT`), gives them to the C++ side and to the Lean
  side, each under caps of 2048 MiB and `--seconds` with that directory as its working
  directory, reads both outputs from their pipes and compares them line by line. It prints the count per kind of
  call and the first 20 lines that differ.

  `--side` (DESIGN 1574) is a path relative to the project and `--inputs` a path, relative to the project or
  absolute, of a file inside it. Each is refused, status 2 with a plain line, before anything is built, when it is
  absolute (`--side`), holds a `..` component, lies outside the project once its symbolic links are resolved, is a
  directory, or is not there. The named side takes the default's place and changes nothing else: the same compile
  command with the project's path joined to it, the same caps, the same program name and directory, the same
  comparison. Neither the C++ side's compile nor its run is confined: the compile reads what the compiler reads (the
  side's source, the tree under `--root`, the library and the system's headers and libraries) and the run reads the
  lines from its standard input; no code of the project is in either.
- `digest` prints the line `lean-toolchain.sha256` holds for the installed pinned toolchain on this platform:
  `<pin> <platform> <files> <sha256>`.

Exit statuses: 0 done; 1 a build or a run refused (a toolchain that differs from its digest, a machine where the
steps cannot be confined among them), a finding or a difference; 2 a call it cannot answer (a work
directory inside the project, a pin not of elan's form); 77 when Lean or the pinned toolchain is absent. The tool
then prints one line and starts nothing. With elan, `lean` or a toolchains directory present but not the pin, the
line names the pin, since installing it is the coordinator's.

`run_capped.py` runs a command in a session of its own. Every quarter of a second it sums the resident memory of
that process group and of every process whose chain of parents leads to the command. It kills them all (SIGKILL)
past `--mb` MiB or `--seconds` seconds, and kills what is left in the group when the command ends. A descendant that
started a session of its own is followed only while every parent between it and the command lives: once one has
ended, it belongs to the system and nothing of the watchdog reaches it. A SIGTERM, SIGINT or SIGHUP to the tool kills
the group first. Its status is the command's own; 124 means the time cap ended it, 125 the memory cap, 126 that it
could not start. It writes one line with the wall time, the CPU time and the memory to the standard error and to
`--log FILE`. The CPU time and the largest process are the command's own and its waited-for children's, read when
the command is reaped, so a command run before it by the same caller never counts in them (round 6: before, the
parser's reading of 1.5 GB stood in every later compile's figure). Lean's own `--memory` limit stops nothing (probe 1542), so the cap is the watchdog's. As a library
(`run()`), as `proof_lean.py` calls it, it also reads the command's output through a pipe into memory up to a cap
(status 122 past it), sets the size each file the command writes may reach (the system's file-size limit, a write
past it ending the writer by SIGXFSZ, status 153), and sums a directory's files at every sample, killing the group
past a size or a count of entries (status 123). Between two samples a writer may pass the directory's cap by what the
disk takes in a quarter of a second, each file bounded by the file-size cap.

The ctests, label `tools`:

- `money_proof_lean` runs `check` over `money.proof`, with the work directory `proof_lean/` of the build directory.
- `money_proof_lean_oracle` runs `oracle` with the build's compiler, flags and library, with the work directory
  `proof_lean_oracle/`, after `money_proof_lean` when both run. It needs no target of its own: the library, which
  every test program needs, is enough.
- `decimal_proof_lean` runs `check` over `decimal.proof` in `proof_lean_decimal/`, and `decimal_proof_lean_oracle`
  runs `oracle` with `--side oracle/decimal.cpp` and decimal's inputs in `proof_lean_decimal_oracle/`, after it
  when both run (DESIGN 1574).
- `proof_lean_cases` builds small projects of its own with the pinned toolchain, in `proof_lean_cases/` of the build
  directory (below, [Its tests](#its-tests)).
- `proof_lean_test` and `run_capped_test` are the two tools' own tests.

The five Lean entries share the lock `proof_lean` and skip with status 77 without the toolchain. By default a
`TIMEOUT` ends the test's whole process tree with a signal no handler sees, the Lean process group included (ctest
follows the tree by parent, and a session of its own does not take a process out of it), and the watchdog then
writes no line of its own. Their `TIMEOUT_SIGNAL_NAME` is `SIGTERM`, so a `TIMEOUT` sends the tool a SIGTERM first,
on which the watchdog kills the group itself and writes its line. Both were measured with cmake 4.1.2.
`ctest -R proof_lean` runs them alone.

Through the build seat, at a load of about 6 (round 6), `money_proof_lean` took 39 s: the toolchain's digest, the
probe, the parser's reading, the library's 9 modules compiled from nothing one by one, each confined, the replay, the
reader, the digest again, then `proof_check`. `money_proof_lean_oracle` took 38 s: the same build, replay and
reading in its own work directory, the oracle's modules compiled to C and the program built by `leanc` in its
directory, the 111 007 lines on both sides and the comparison. Since round 8 it compiles the C++ side as well: at a
load of about 15, in a build directory where the seat had built the library alone, it took 37 s, the C++ side's
compile 1.4 s and a process of 350 MB. The `TIMEOUT` of these two entries is 600 s, that of
`proof_lean_cases` 1800 s, and the watchdog's cap 240 s a step. Run by itself (round 6, at a load of about 10), the
parser's reading of the project's 10 files (the oracle's program among them) took 1.4 s and 1.5 GB, most of it the
toolchain's `Lean` it imports; the 9 compiles 7.6 s of wall time and 11.0 s of CPU, their largest process 485 MB;
the replay by `leanchecker` 5.5 s and 3.3 GB, and the reader 4.0 s and 1.6 GB, most of it the toolchain's 678
modules the reader imports, once, before it replays the library's 9; the oracle's sides 2.0 s for C++ and 8.2 s for
Lean (round 5). That is 110 public theorems and definitions, all within the three axioms, none of them taking an
instance other than the toolchain's own.

## A finding

A build refused prints the tail of Lean's output; all of it is in `<work>/build.out`, and each step's figures are
in `<work>/runs.log`. A proof that no longer closes
after a body changed is read again with the body; it is never loosened to pass.

In `proof_check`, these findings concern the steps Lean checks:

| Code | Finding |
|---|---|
| `K10` | A `checked lean` name that is no public theorem or definition of the project, a proof with such a step and no `lean` line, a name missing from the axioms log, a log without the replay line or without the reader's line of this round (every step confined, every file read by the toolchain's parser and held to the closed form before any compile, every fact from the declarations the kernel accepted in the reader's own replay of the module files, the toolchain's digest taken before the build and after the reader), a name whose module the replay did not cover, or a name whose statement the log does not give |
| `K11` | A name whose axioms go beyond the three |
| `K12` | A step without a `body:`; a model the step's names rest on whose tie names a body the step does not read, or the step's body at another stamp; a body of the step that no model they rest on ties; a tie line of the proof that stands above no definition, or that no step's names reach; in a file of models, a definition with neither a tie nor an `-- untied:` line, or with both, and such a line above no definition |
| `K13` | The project outside its closed form, by the tool's own reading (the first pass; the build decides by the toolchain's parser): a file that can be read two ways, a forbidden word (`macro` among them), a `variable` other than implicit binders of types, an attribute outside the eight, a `#` command other than `#check` and `#print`, an import from outside the library, a key or value of `lakefile.toml` outside its form, a `lakefile.lean`, a package in the manifest |
| `K14` | A name whose statement in the log takes a binder the theorem's line does not show (an instance whose class the line does not name, a named binder whose name it does not hold), or an instance of a class of the toolchain at types of the toolchain other than the one the toolchain gives (the log's `instance` line) |

A model the names rest on is every definition reached from them through the words of the declarations' texts, in
whatever file of the library it lies. A `K12` for a stamp is answered by reading the model against the body, then
writing the stamp `proof_check --write` gave the step on the tie line.

An oracle difference prints both lines with their line number. Either the model, the premise tables in
`Oracle.lean` or the member is wrong. Which one is decided by reading, never by changing the expected side.

## What it does not cover

- What a proof of a model does not establish, listed at the top: the transcription, the premises, C++ beyond what
  the model writes, inputs outside the oracle's domain, other platforms.
- The steps still argued in prose: for `math::money`, the rounding (`C-round`), the text's reading back (`C-text`),
  the domain (`C-domain`), the placement (`C-place`), the compound assignments (`C-assign`) and the order of
  `allocate`'s remainders (`C-allocate-order`).
- A toolchain other than the pin: the project is built only with the pinned one, and a change of the pin is a
  change of the project, reviewed as such.
- What stays trusted. The facts of the log rest on these:
  - the toolchain's programs: the kernel and `leanchecker`, the `lean` that compiles each module and runs the reader,
    and for the oracle its compiler to C and `leanc`, which the kernel does not check. The toolchain is held to the
    digest recorded once from it as elan installed it, so the record is worth what that install was, and a new line
    is recorded by the coordinator only from a toolchain elan has just installed. elan installs it writable by the
    user that runs the build; the digest is taken before the build and after the reader, and no step of a run may
    write there, so a file changed between runs or during one is refused;
  - the toolchain's parser and the closed form's list: that the declarations the log speaks of are the ones Lean
    elaborates from the models' text holds only while no code of the project runs in a compile, and that rests on
    the parser's reading of every file, held to `PARSE_KINDS`, the forbidden words and the eight attributes, and on
    the reading of that list: that no kind on it runs code of the project at elaboration or changes how a later
    text is read. The parser is the toolchain's, held to its digest, and the one the compiles use; the list is the
    repository's, reviewed as code, each kind added by the change that needs it;
  - Lean's reading of a compiled module that a confined compile wrote: were code of the project to run in a compile
    despite the closed form, that compile could write its own module's file as it likes (a forged one included). The reader takes every fact from the
    declarations of the file's array of constants that the kernel accepted, so a part of the file the kernel does
    not check (its lookup table, its extensions' entries) gives no fact of the log. What stays the toolchain's is
    the reading of the file itself (`readModuleData`, which maps the file into memory as it stands): that it stays
    within the file and gives the declarations the file holds, given bytes of the project's making, in the reader
    and in the later compiles that import the file. The kernel's verdict over those declarations is the toolchain's
    too, as above;
  - macOS's sandbox: the profile language of `sandbox-exec` is not documented by Apple as stable, and the tool does
    not read it as proof. The probe tries the confinement in every run and refuses the build when it does not hold;
    a way out that the probe does not try (a write by a route other than a file's, a service the profile does not
    name) rests on the profile's denials;
  - `proof_lean.py`, its reader and `run_capped.py`, `proof_check.py`, and the C++ side of the oracle, which is
    compiled by the build's compiler and runs unconfined: they are the repository's own, reviewed as code.
- What the confinement leaves: a step may read every file the user may read (its output is read only by the tool),
  and may use the CPU and memory its caps allow. A process of a step cannot outlive it, since none may start; only
  `leanc`'s, which runs no code of the project, are the toolchain's own programs, followed by the watchdog.
- The oracle's program, which is code of the project: it is under the closed form and read by the reviewer like every
  file of the project, and it runs only after the check has ended, confined with no write and no process, in a
  directory of its own. A wrong output of it is a difference the comparison shows; nothing it does reaches the check.
  Its code is the C each module's compile wrote, and a compile in which the project's code runs may write that file
  as it likes, as it may its module's: nothing holds the C to the declarations the kernel accepted. So the oracle
  shows what the compiled program computes, which is the models' code only while the closed form holds; the same
  holds of the proof's facts, whose link to the models' text rests on the closed form too, as the toolchain's parser
  reads it.
- Windows and Linux: the tool confines the project's code on macOS alone, so it refuses to build elsewhere until a
  confinement for those systems is written; the rest of it is untested outside macOS.

## Its tests

`tests/tools/proof_lean_test.py` (the ctest `proof_lean_test`) needs no Lean. It uses scratch projects and a
toolchain of its own under a scratch `ELAN_HOME`, whose `lean`, `leanchecker` and `leanc` are one small Python
program and whose digest the scratch project records. That program runs confined as the real toolchain does, by the
tool's own profile with one rule more, its interpreter allowed to run (a program that starts with `#!` runs its
interpreter, which the profile of the real toolchain's programs does not name); so each compile's attempt to write
outside its directory and to start a process meets the real confinement. A machine with no Python that runs under the
confinement fails the test with that line. It holds the tool to forty-two cases; a case that raises counts as
failed and the others still run, and `--case NAME` runs one:

- the reader of sources: declarations in nested namespaces and a section, `_root_.`, a private theorem; a tie line
  above its definition and one above none; an `-- untied:` line above a definition and one at the end of a
  definition's line; a structure's field names left out of what its text refers to; the words of a statement; the
  forbidden words found in code, an interpolated string's `{…}` included, and not in a line comment, a nested block
  comment, a doc comment, a string with an escaped quote, a raw string or a character literal;
- a `partial def` between a plain string holding `{` and one holding `}`, found;
- a `'}'`, a `"}"` and a `/- } -/` inside an interpolated term, and a term after a `{` of a plain string: each line
  refused as one that can be read two ways;
- the review's Desync and Hide2 of round 3, and every form of [the reading](#the-reading-of-the-sources) that is
  refused, each so; a `#eval` in an interpolated term, after a `/--/` doc comment and after nested comments, found;
- the review's caseC and caseD (a term macro building `sorryAx` from two strings, `#print axioms` rewritten by
  `macro_rules` or by a `macro` of high priority) and every form of macro and syntax, refused, the tactic macro of
  rounds 2 to 5 too;
- `@[init]`, `@[«init»]`, `attribute [init]`, `@[builtin_init]`, `@[extern]`, an `export` after `simp`,
  `@[instance]`, `#guard` and `#reduce`, refused; `@[simp, inline]`, `attribute [local simp]` and `#check`, passing;
- `variable [C]`, an explicit and a hypothesis binder and a `variable` continued on the next line, refused;
  `variable {D : Type}`, passing;
- the reader's log: axioms, binders, statements and instance lines, two answers for one name united, the lines of
  the four previous forms of the reader refused;
- Lean absent, and the pin not installed (status 77, no step run);
- a pin not of elan's form;
- the build: the files copied into a new run directory, every file read by the parser's reading before any
  compile, each module compiled in import order into a directory of
  its own, each compile's write outside and its process refused, `leanchecker` with the toolchain's `lib/lean` first
  and the run's `lib` second, the reader run with the program the tool wrote and the library's modules in import
  order, the log's replay and reader lines, the run's directory removed, the source tree left as it was;
- the review's h3: an earlier run's directory and the work directory's project of a previous form, with a forged
  `Init.olean` and a stale module, reaching no step and no log;
- a module not imported, refused before any step;
- a compile refused, the old log removed;
- a replay refused by `leanchecker`, no log written and the reader never run;
- a compile that says a declaration uses `sorry`, refused before the replay;
- a reader whose environment holds a module that is neither the toolchain's nor replayed, one that holds a module of
  the toolchain outside `Init`, one that did not replay a module of the library, and one whose module of the library
  comes from outside the run's `lib`, each refused;
- a reader whose own replay refuses a module's file: its line printed, refused;
- the review's h2: a compile that leaves an `Init.olean` or a link beside its module, refused before the next
  compile, the link's target untouched; a compile that writes through a link it made to a file outside, the write
  refused;
- an `init` declaration of the library, and a constant the environment lacks, each refused;
- no digest recorded, and a toolchain with a changed file, each refused before any step; `digest`;
- `oracle`: the check in its run directory, the C++ side compiled by a compiler of the test's own with the flags,
  the definitions, the root and the library it was given, the oracle's modules compiled to C and the program built
  and run in another directory, both removed; a C++ side that does not compile, refused with its error, no side run
  (round 8); a second C++ side named by `--side`, compiled by the same command in the same place and compared; a
  side named by an absolute path, with a `..` component, through a link out of the project, a directory or one not
  there, and an inputs' script outside the project, with a `..` component or through a link out of it, each
  refused before anything is built (DESIGN 1574);
- the time cap, with the compile's process gone afterwards;
- a work directory inside the project;
- the review's probe: `moreLeanArgs = ["-Ddebug.skipKernelTC=true"]`, `import Lean` and an `elab` tactic proving
  0 = 1, refused with each named and nothing built; an `import Lean` alone; a lakefile key, value or table outside
  the form, a second library, a `lakefile.lean` and a manifest package, each refused;
- `scan`;
- no `sandbox-exec`, and another system: refused before any step;
- a confinement that refuses nothing: found by the probe, refused before any compile;
- a module of the run's `lib` changed, a file added there, the reader's program changed and a file of the toolchain
  changed, each after the reader ran: refused;
- the parser's reading finding a `#eval` the tool's own reading passed, and that reading ending with status 1: each
  refused before any compile;
- the check of the parser's reading over outputs the test writes: a clean one passes; an error, a place it could not
  read, a kind outside the list, a forbidden word, an attribute outside the list and one with arguments, a
  `variable` of another form, a scoped namespace, an `end` that closes no scope, an import from outside the library,
  a declaration only one reading sees (each way), a file not read, one not read to its end, one ended by `#exit`, a
  file the project lacks, a line of no form and an output with no last line, each found with its place.

`tests/tools/proof_lean_cases.py` (the ctest `proof_lean_cases`) needs the pinned toolchain and skips with status 77
without it. Each case is a small project of its own, built by the tool's `build` under the tool's caps in a directory
under `--work`, then `proof_check`'s Lean findings over a proof file whose one step cites the case's theorem. A project
that tries the reader is built with the closed form set aside in the test's own process (the tool's own reading and
the parser's), so that the build, the replay and the reader are shown by themselves; the closed form's own refusal
of each is in the two tests without Lean, in the review's i1 and i2 and in the last two cases. A case whose project
may write into the toolchain runs against an APFS clone of the pinned toolchain under its own work directory, never
the installed one. A case's directory is removed before it runs, so nothing an earlier
run left stands in for what this one did. Twenty cases:

- a true theorem: built, no finding (the control);
- the review's caseC and caseD: refused because the build says a declaration uses `sorry`; with that refusal set
  aside too, the reader gives the theorem `sorryAx` (`K11`);
- an axiom made by a command macro from two strings (the build reports nothing), `#print axioms` rewritten, names
  the reader uses (`Lean.collectAxioms`, `main`) declared by the project, an `open` and a `notation` before the
  theorem: built, and the reader gives the theorem that axiom (`K11`);
- a second library target whose module the library imports, its false theorem added without the kernel's check:
  refused, since each module of the library is compiled finding the others in the run's `lib` and the toolchain's
  `lib/lean` alone;
- `variable [Trust]`: built, and the log's statement takes the instance the theorem's line does not show (`K14`);
- the review's h2: an `@[init]` action of a library module, run by the build's compile of the next module, writes
  a copy of the toolchain's `Init.olean` holding a theorem `0 = 1` the kernel never checked, and a link to the
  toolchain's `Init` directory. Refused by the closed form; with it set aside, by the confinement, or by the
  theorem's compile, which finds no such theorem. The toolchain's digest is the recorded one after the case;
- the review's h3: h2's forged files left in the work directory by an earlier run, the project without the action:
  refused, since the build runs in a new directory where no such theorem stands;
- the review's i1 and i2: an `instance (priority := high) loose : LE Nat` and a theorem `n ≤ 64`, and the same
  statement with the instance written into it: refused by the parser's reading (`instance` with its priority, and
  `@`, are kinds outside the closed form's list); with that reading set aside, built, the log's statement shows the
  instance, and its `instance` line gives `K14`;
- the review's h4 of round 3: an `#eval` after a line round 3's reading lost its place on writes a forged
  `Init.olean` over the toolchain's. Refused by the closed form (the line can be read two ways); with the form set
  aside, by the confinement (the write refused, the compile failed, the clone's digest unchanged); with the
  confinement set aside too, by the toolchain's digest taken again after the reader;
- an `#eval` that tries every route out (the toolchain, the work directory, the run's directory, its `lib` and
  sources, the system's temporary directory, a child process, one in a session of its own, a hundred, a rename and a
  removal in the toolchain, a new directory), the form set aside: each refused, the build passing, nothing written
  outside, the clone's digest unchanged;
- a compile that writes one file past the cap of a file, and one that makes more entries than the cap of its
  directory (the caps lowered for the case): refused;
- a `lakefile.lean` whose elaboration writes a mark, the form set aside: the mark is never written, since no
  lakefile runs;
- `'"'` after `↦`, a character literal to Lean and a quote to round 3's reading, which then missed the `#eval`
  after it: refused by the closed form; with the form set aside, the `#eval`'s write refused by the confinement;
- the review's R4-1 of round 4, the form set aside: the theorem `(0 : Nat) = 0`, and an `#eval` that at its module's
  own compile writes the module's file with that declaration and a lookup table giving it `0 = 1`, then ends the
  compile with status 0. `leanchecker` passes it, and the log gives the statement the kernel accepted,
  `((0 : Nat) = (0 : Nat))`; with the form, refused by it;
- each part of a module file, changed by the test in the file a compile wrote (as the project's code may write it)
  before the tool copies it: the lookup table (the theorem `0 = 1`) and the entries (none), built, with the replayed
  statement; the array of constants with the table (`0 = 1`), refused by `leanchecker` and, with it set aside, by
  the reader's own replay; the list of names (one renamed), the imports (`Lean` added) and a declaration twice, each
  refused by the reader; no table of the extra names, which makes the next module's compile panic in its import of
  the file, refused by the panic's end (status 134);
- the module file in the run's `lib` changed after `leanchecker` and before the reader: the array of constants
  forged, refused by the reader's own replay; the lookup table forged, read as the kernel accepted it and refused by
  the files held after the reader;
- the review's R5-1 of round 5: an `#eval` that, at its module's own compile, writes that module's file from an
  honest compile of a twin text in which `one := 0` and ends the compile with status 0, beside a theorem
  `(0 : Nat) = one` that is false as the text reads it: refused by the closed form; with the tool's own reading set
  aside, refused by the parser's reading before any compile;
- every form by which a text could make a reading and Lean's differ (a command behind a string, a comment, a nested
  comment or an interpolation, a token, a notation, an infix after a comment, a syntax, `macro_rules`, an import of
  `Lean`, `prelude`, a scoped `open` and `namespace`, `open … in`, `set_option`, a `#exit`, a parse error) and every
  kind that runs code of the project or changes how a later text is read (`#eval`, `initialize`, `run_cmd`, `elab`, `deriving instance`, `@[init]`, `@[implemented_by]`, `@[instance]`, `@[csimp]`,
  `native_decide`, `decide +native`, `Lean.reduceBool`, `variable [C]`, `variable (n : Nat)`, a notation of one
  module used by another), a module each, the tool's own reading set aside: refused before any compile, each module
  named with what the parser read in it; `#check` and `#print`, the control, named with nothing. Round 7: every way
  an `open`, a `namespace`, an `end` or a `section` changes what a later `open` means, each run first on the
  toolchain (an `end` of one part of a namespace's name; an `open` under one opened before; both in one command; a
  named section's parts; an `open` kept in a section, or across an inner namespace; a partial `end` around a
  section, or over two commands; a rooted `open` then a relative one), each opening `String.Internal`, refused with
  a scope finding; an `end` that closes no scope, refused; and four controls with no scope finding (an `open` gone
  at its scope's end, in a section and in a namespace; a `namespace` after an `open`; a whole `end`).

`tests/tools/run_capped_test.py` (the ctest `run_capped_test`) holds the watchdog to seventeen cases:

- the command's status, and its signal;
- a command that cannot start;
- the time cap;
- the memory cap, of the command and of a grandchild;
- a child left in the group, and a child that left it, both killed;
- a SIGTERM to the tool, the command and its child killed;
- the log line;
- the usage errors;
- as a library: the output read into memory, the cap of the output, the cap of a file, and the cap of a directory by
  its size, by its entries and by the check after the command's end;
- a command of 300 MiB and then one of next to nothing in one caller: each with its own largest process and CPU time
  (round 6).

Through the build seat at a load of about 6 (round 6), `proof_lean_test` took 18 s, `proof_lean_cases` 256 s and
`run_capped_test` 8 s. `proof_check_test` holds the five findings, one case each
and more, on a project of its own ([the check of a proof file](proof_check.md#its-test)).

```sh
python3 -I tests/tools/proof_lean_test.py
python3 -I tests/tools/proof_lean_cases.py --work /tmp/proof_lean_cases
python3 -I tests/tools/run_capped_test.py
```

## See also

- [The tools](README.md)
- [The check of a proof file](proof_check.md)
- [The tie of a class's proof](proof_tie.md)
- [The size obligations of a class's proof](proof_sizes.md)
