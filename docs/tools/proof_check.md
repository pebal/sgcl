# The check of a proof file

`tools/proof_check.py` checks the fifth part of a class's proof (DESIGN 1297, 1298, 1337): the file that holds in
prose what the contracts, the domain program, the tie and the size obligations do not decide (for `inplace_vector`,
`tests/containers/proof/inplace_vector.proof`; for `math::money`, `tests/math/proof/money.proof`). The file names the
class, the source files that define its members (`source`), the other four parts and, where Lean checks steps, its
Lean project (`lean`, DESIGN 1546). Then come its premises (what the proof takes from the language, the standard
library, the element type and the caller, each with how it is checked) and the invariant (each clause tied to a
clause of a contract that checks it). The steps follow, each with one of three marks: `argued`, prose the reviewer
judges; `checked part <n>`, a label another part's file cites; or `checked lean <name>, …`, theorems or models of
the Lean project that Lean's kernel checks ([the Lean models](proof_lean.md)). Last comes a map from every
obligation of the earlier proof to the parts that now carry it. The tool decides the file's form and its agreement
with the code and the other parts; whether an argued step follows is the reviewer's.

A step may name the code it reads, `body: <function> <stamp>`: a member of the class, a function of the header, or a
function of a source file the proof names (a helper of its unnamed namespace by its name); a member defined apart
from the class is its declaration with each definition, as the tie stamps it. The stamp is the tie's (12 hex digits
of SHA-256 of the body without comments, white space collapsed), so a change of that code, the declaration's
included, fails the check until the step is read again.

A premise may be carried by steps of another class's proof (DESIGN 1574): `check: proof <proof file> <label> …`,
then a line `step: <label> <stamp>` for each label, the stamp of that step as the other file states it (12 hex digits
of SHA-256 of its line, with its mark, and of the lines that continue it, white space collapsed; its `body:` lines
left out, since a renewed body stamp is that proof's own reading of its code, not a change of what the step says). A
label must be a step of that file: a premise or an invariant clause there carries nothing here, since the other
proof takes it on trust or from its contracts. A change of the cited step's sentence or of its mark (from `checked
lean` to `argued`, say) fails the check until this proof has read the step again. The other file is read as text:
none of its checks runs here, and the premises of its own that cite further proofs are followed only to find a ring,
a file that reaches this one again (directly or through a third), which proves nothing.

A clause of the contracts is a string literal of their code, comments left out, that begins with `pre:`, `post:`,
`throw:` or `I<n>:`, the text a contract passes to its check (`check(v.size() <= N, m, "I1: size() <= N")`). A
reference to a contract names one such clause whole, in its quotes: a comment of the contracts' header, or a string
of them that is no clause (a member's name), resolves to nothing.

## What it checks

| Code | Finding |
|---|---|
| `K1` | A label the sizes file cites (`-> <label>`) that the proof does not define |
| `K2` | A step marked neither `argued`, `checked part <1-4>` nor `checked lean <name>` |
| `K3` | A `[by …]` citing a label the proof does not define |
| `K4` | A premise without its check, or whose check names a test, a file or a page that is not there; of a `check: proof`, a file it cannot read as a proof, a label that is no step of it (a premise or a clause of that file), a cited step without its `step:` line or whose stamp is not the step's today (its statement or mark changed), a `step:` line for a label the check does not cite, and a ring of such premises back to this file |
| `K5` | An invariant clause without a contract check, or whose check names no clause of the contracts |
| `K6` | A body stamp that is not today's code's, or a body the header does not declare |
| `K7` | A map row whose part is not 1 to 5, whose reference does not resolve, or a label mapped twice |
| `K8` | A step or premise nothing cites: no other step, no map row, no fact of the sizes file |
| `K9` | An `argued` or `assume` line of the sizes file citing a step another part checks: an argued site or an assumed fact is carried by a premise, an `argued` step or a `checked lean` step |
| `K10` | A `checked lean` name the Lean project does not declare as a public theorem or definition, a proof with such a step and no `lean` line, or, with `--lean-axioms`, a name the build's axioms log does not hold, a log without the line that `leanchecker` replayed the build or without the line that `proof_lean.py` built it with every step confined, read every file of the project by the toolchain's own parser before any compile and held each to the closed form, and read every fact of the log from the declarations the kernel accepted in its reader's own replay of the library's module files, never from a file's lookup table, the toolchain's digest taken before the build and after the reader, a name whose module that replay did not cover, or a name whose statement the log does not give |
| `K11` | With `--lean-axioms`: a `checked lean` name whose axioms go beyond `propext`, `Classical.choice` and `Quot.sound` |
| `K12` | A `checked lean` step without a `body:` line; a model its names rest on whose tie (`-- tie: <this proof> \| <body key> \| <stamp>`, directly above the model) names a body the step does not read, or one of its bodies at another stamp than the step's; a body of the step that no model its names rest on ties; a tie line of this proof that stands above no definition, or that no `checked lean` step's names reach; in a file of models, a definition with neither a tie nor an `-- untied: <why>` mark, or with both, and a mark above no definition |
| `K13` | The Lean project outside its closed form ([the Lean models](proof_lean.md#the-closed-form)), by `proof_lean.py`'s own reading, which needs no Lean (the first pass: the build decides the form by the toolchain's own parser, and `K10` requires its word in the log): a word that takes something on trust, runs a program of the project or gives it a syntax of its own (`sorry`, `native_decide`, `axiom`, `partial`, `opaque`, `debug`, `elab`, `include`, `macro`, `macro_rules`, `syntax`, `notation`, `reduceBool` and the rest of the page's list) outside comments and strings, each file read two ways that share every boundary (its strings plain, and every string's `{…}` as code), a place where Lean's lexing and that reading may disagree refused as a file that can be read two ways ([the reading](proof_lean.md#the-reading-of-the-sources)); a `variable` other than implicit binders of types; an attribute other than the eight that steer rewriting, unfolding and inlining (`init` above all, which runs a program at every import); a `#` command other than `#check` and `#print`; an `import` of a module outside the library, a key or value of `lakefile.toml` outside its form, a `lakefile.lean`, a package in `lake-manifest.json` |
| `K14` | With `--lean-axioms`: a `checked lean` name whose statement as the kernel holds it, the log's, takes a binder its source statement does not show (an instance whose class the statement's text does not name, a named binder whose name it does not hold: a `variable`), or takes an instance of a class of the toolchain at types of the toolchain other than the one the toolchain gives, so that its notation reads as another thing (`n ≤ 64` under a `loose : LE Nat` of the project; the log's `instance` line) |

A map row's reference is a contract's clause (part 1), a test of the domain program (part 2), a code of the tie
(part 3), a label of the sizes file (part 4) or a step (part 5); the file's whole form is at the top of the tool's
source.

A `checked lean` step names the code its model stands for in `body:` lines, as any step. The tie line above a model
carries this tool's stamp of each such body, so one stamp holds the step, the model and the code together: a change
of the body is a `K6` on the step and a `K12` on the tie until the model has been read against it again. The models
a step's names rest on are every definition of the library its cited names reach through the words of the
declarations' texts, in whatever file it lies; each of them that carries a tie of this proof is held to the step.
A file of models is a file of the library in a directory where a file holds a tie of this proof, and there every
definition carries a tie or a line `-- untied: <why>` (directly above it, or at the end of its first line): a model
whose tie is removed is seen even where another model ties the same body. `K10`, `K11` and `K14` read the axioms
log of a build of the project (`--lean-axioms FILE`: the line that `leanchecker` replayed the build, the line that
`tools/proof_lean.py` built it with every step confined, read every file of the project by the toolchain's own
parser before any compile and held it to the closed form, and read every fact of the rest from the declarations the
kernel accepted in its reader's own replay of the library's module files, the toolchain's digest taken before the
build and after the reader, then for every public theorem and definition its axioms, its binders, its statement as
the kernel accepted it, every implicit and instance argument
shown but where a numeral or an operator over the toolchain's own types takes the toolchain's own instances, and a
line for each instance of a toolchain class the statement takes at the toolchain's types other than the
toolchain's own). Without it they check only that each name is declared, and the
summary line says the axioms were not read. `tools/proof_lean.py check` builds the project and passes the log.

## Running it

```sh
python3 -I tools/proof_check.py tests/containers/proof/inplace_vector.proof
python3 -I tools/proof_check.py tests/containers/proof/inplace_vector.proof --write
python3 -I tools/proof_check.py tests/math/proof/money.proof
```

`--write` fills the steps' body stamps from today's code, and the stamps of the steps a `check: proof` cites from
today's text of their file, and then checks; `--lean-axioms FILE` reads the axioms log
of a build of the Lean project; `--root`, `--cxx` and `--cxx-flags` as the other tools. Exit 0: no finding; 1:
findings, a line each; 2: a file it cannot read. The ctest `inplace_vector_proof_check` runs it over the tree in
about 5 s under load: 14 premises, 5 invariant clauses, 18 steps (10 argued, 8 checked by another part), 66 map rows.
`money_proof_check` takes about 20 s, most of it the compiler's parse of the source for each body a step reads: 9
premises, 2 invariant clauses, 16 steps (6 argued, 10 checked lean), 15 map rows; it does not read the axioms.
`money_proof_lean` builds the Lean project and runs the same check with the log ([the Lean
models](proof_lean.md#running-it)).

## A finding

A finding is answered in the proof file: the label defined or the citation corrected, the premise's check named, the
clause's contract text brought back, the row's reference fixed, a dead step cited or removed. A `K6` asks for the
step to be read against the changed body; `--write` renews its stamp only after that reading, which the tool cannot
tell from a reflex, and the review reads every argued step whose stamp the diff renewed.

## What it does not cover

- Whether an argued step is true, or follows from what it cites: the tool reads labels, not reasoning.
- Whether a `checked lean` theorem states what its step says, or whether a model is a faithful transcription of its
  body: the tool holds the names, the axioms and the stamps, and the reviewer reads the statement and the model
  ([what a proof of a model establishes](proof_lean.md#what-a-proof-of-a-model-establishes)).
- Whether a premise marked `named` holds: it names what nothing on the machine checks.
- Whether a step another proof carries holds: a `check: proof` establishes that the cited step is a step of that
  file, that its sentence and mark are the ones this proof read, and that the citations form no ring; that the step
  is proved is that proof's own check's word (its ctests), not this one's, and whether the step says what this
  premise needs is the reviewer's reading.
- Whether the map lists every obligation: the earlier proof's labels, or the promises of the pages, are the author's
  list.
- A body a step reads in a source file the proof does not name: its key is not found (`K6`), never read elsewhere.
- A member defined per platform under `#if`: the body stamped is the one the compiler sees on the machine the tool
  runs on; a step about another platform's definition reads nothing of it.

## Its test

`tests/tools/proof_check_test.py`, the ctest `proof_check_test` (label `tools`), writes a scratch tree with a small
class template, its contracts, a domain test, its size facts and its proof, fills the stamps with `--write`, and
holds the tool to seventeen cases, each a change and the findings it must give exactly: one per code from `K1` to
`K9`, a map row and an invariant clause naming a comment of the contracts, a map row naming a member's name, an
`argued` line citing a premise (no finding), an `assume` line citing a step another part checks (`K9`), nothing
changed, a body changed and the stamps rewritten, and a file without its header line (status 2). A second scratch
tree holds a class whose members are defined in a source file and five cases more: nothing changed, the member's
definition in the source, a helper of the unnamed namespace and the member's declaration in the header changed
(`K6` each), and the proof without its `source` line. A third tree is the first with a second proof file whose step
carries a premise of the first, and fourteen cases more: nothing changed, and the cited step's body stamp changed
(nothing); the cited step's sentence, a line continuing it, and its mark changed (`K4` each); the check citing a
premise of the other file, a label it lacks, or a file that is not there, the cited step without its `step:` line,
and a `step:` line for a label not cited (`K4` each); the other file citing the first back, directly or through a
third (`K4`), and a ring between the other file and a third, the first outside it (nothing); and the sentence
changed, then `--write` (the stamp renewed, nothing). The proof of the first tree also names a Lean project of its
own (a lakefile, a root, a model whose tie line carries the step's body stamp) and a `checked lean` step, with an
axioms log the test writes in the reader's form, and forty-six cases more:

- nothing changed;
- a name the project does not declare, and a private theorem (`K10`, and `K12` for the tie no name reaches now);
- a name the log does not hold, and a proof without its `lean` line (`K10`);
- a log without the replay line, and a replay line without the theorem's module (`K10`);
- a log without the reader's line, one with the reader's line of each of the four previous forms (the modules not
  held to their files; the steps not confined; the facts read through the module files' lookup tables; no word of
  the files read by the toolchain's parser), and one without the theorem's statement (`K10`);
- the log's statement taking an instance, or a named binder, that the theorem's line does not show (`K14`);
- the log's `instance` line: the statement takes another `LE Nat` than the toolchain's (`K14`);
- `sorryAx` in the log (`K11`);
- the model without its tie line, and the tie naming another proof file (`K12`);
- the tie with another stamp (`K12`), and the step without its body line (`K12` twice);
- the theorem resting on a model in a second file whose tie has another stamp, or names a body the step does not
  read (`K12`);
- a tie above a definition no cited name reaches, and a tie line above no definition (`K12`);
- a definition of the file of models with no tie and no mark, the theorem resting on a second model of its body in
  another file of that directory whose tie is removed, a mark above no definition, a definition with a tie and a
  mark (`K12` each); a definition with a mark above it and one with a mark at the end of its line (nothing);
- the body changed (`K6` alone);
- `sorry` in a theorem (`K13`), and the same word in a comment and a string (nothing);
- `partial`, `native_decide`, `implemented_by` and `set_option debug.skipKernelTC` (`K13` each, `debug` and
  `skipKernelTC` both, `implemented_by` as a word and as an attribute);
- `@[init]` (`K13`) beside `@[simp]` (nothing), and `#guard` (`K13`) beside `#check` (nothing);
- a `'}'` inside an interpolated term with `sorry` after it (`K13`, the file read two ways);
- `import Lean`, and a lakefile key outside its form (`K13`);
- the review's probe: `moreLeanArgs = ["-Ddebug.skipKernelTC=true"]`, `import Lean` and an `elab` tactic proving
  0 = 1 (`K13` each);
- the review's caseC and caseD: a term macro building `sorryAx` from two strings, `#print axioms` rewritten by
  `macro_rules` or by a `macro` of high priority (`K13` for each word, `macro` among them);
- a `partial def` between a plain string holding `{` and one holding `}` (`K13`, and the lone `{` a `K13` of its
  own, the file read two ways), and `variable [Trust]` (`K13`);
- every word only in comments, nested comments, doc comments and strings (nothing);
- an argued line of the sizes file citing the `checked lean` step (nothing);
- the run without `--lean-axioms` (nothing, the summary saying so).

It takes about 10 s under load.

```sh
python3 -I tests/tools/proof_check_test.py
```

## See also

- [The tools](README.md)
- [The tie of a class's proof](proof_tie.md)
- [The size obligations of a class's proof](proof_sizes.md)
- [The Lean models of a class's proof](proof_lean.md)
