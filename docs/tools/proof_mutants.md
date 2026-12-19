# The mutants of a class's header and sources

`tools/proof_mutants.py` measures what a class's tests and its proof see (DESIGN 1293, 1298, 1337). It makes the
mutants of the class's header, or of a source file of the library that defines its members, one small change each,
from clang's syntax tree, never from the text by a pattern;
compiles each into the suites named (the class's tests, the domain program of its proof) and runs them; and writes
which suite ended each mutant. A mutant no suite ends is a survivor, classed by hand: equivalent (no execution can
tell it from the header, the reason written down) or a gap (a contract clause, a kind of element in the domain or a
test missing). The tool calls no mutant equivalent itself. A mutant that the class's tests let through and the
proof ends is a boundary the tests lack.

It is no check of every build: one run over `inplace_vector`'s header is 547 mutants. At the launch of package 1298,
506 of them took 37 minutes of wall time with 10 compilers at once and 4.2 hours of CPU (under a load of 40 to 100 on
24 cores); the other 41, which a shortcut since removed had skipped, took 7 minutes more with 10 compilers, 10 minutes
with the original's own runs before them, and 46 minutes of CPU (under a load of 30 to 40). It runs once for a class
whose proof enters the tree, and again for a class whose header a stage changed, at the stage's close.

## What it checks

The operators, each mutant one change at one site of the bodies, the requires-clauses and the variable templates of
the declarations whose names hold a `--filter` (the class's name by default); a site inside a macro's expansion
(`assert`, compiled out under `NDEBUG`) is left out. In a source file (a `.cpp` under `src/`) the sites are the
bodies in that file of the declarations the filters name: the class's name for its members defined there,
`(anonymous namespace)` for the file's own helpers and constants, a friend's or a free function's name:

| Operator | Change |
|---|---|
| `REL` | A comparison by its negation and by its bound's neighbour (`<` to `>=` and `<=`) |
| `AOR` | `+` and `-`, `++` and `--`, `&&` and `\|\|` exchanged |
| `OBO` | An integer literal `k` to `k + 1` and `k - 1`; `size()` to `size() + 1` and `size() - 1`; an index `i` to `i + 1` |
| `NEG` | A condition negated: `if`, `for`, `while`, `?:`, a requires-clause; `!x` to `x` |
| `SDL` | A statement removed: an expression, an `if`, a loop, a throw; declarations and returns kept |
| `EXC` | A `try` with its handlers replaced by its body |

Per mutant and suite the result is `killed` (a test or a contract failed, the program crashed, a `static_assert` or a
constant expression failed at compile time), `nocompile` (an error of another kind), `survived`, or, for a run the cap
cut, `killed-by-time` or the result of a second run (below). With `--unchanged`, the original header runs through every
suite first, each of which must pass (status 2 otherwise), and each run-time source is compiled against it once. A
mutant's object of a source that is byte for byte the original's, both compiled alike with the front directory's path
written as one name, is neither linked nor run, since that program is the original's, which passed. A suite whose
run-time sources all gave the original's objects, and whose `@` sources all compiled, is `survived` with the detail
`unchanged objects`. That says the suite cannot tell the mutant from the header. It never says the mutant is equivalent:
a branch only a constant evaluation takes, and a function no source calls, have no object code at all.

A source mutant changes the library, not the suites. Its file is compiled once per suite by the build's own command
for that source (the mutant in place of the tree's file) and linked in front of the library, where it stands for
the library's object of that source, which the linker then leaves out (a static library's member is taken only for a
symbol not yet defined); the suites' sources are not compiled again, their objects are the build's own, and a
constant suite has nothing of the source to see. With `--unchanged` the original source is compiled once, and a
mutant whose object is byte for byte the original's is neither linked nor run. A header mutant of a class that has
source files (`--source PATH…`) compiles each of them too, with the mutant header in front, and links them alike,
so that a body of the source that uses an inline member of the header sees the mutant. The cost of one mutant: a
header mutant compiles every source of each suite and the class's sources, a source mutant one source per suite and
a link.

## Running it

```sh
python3 -I tools/proof_mutants.py make sgcl/core/inplace_vector.h /tmp/inplace_vector_mutants
python3 -I tools/proof_mutants.py run /tmp/inplace_vector_mutants build-rel --jobs 10 --opt -O1 \
    --unchanged \
    --suite "A=tests_containers:tests/containers/inplace_vector.cpp,tests/containers/inplace_vector_constant.cpp:InplaceVector*" \
    --suite "B=tests_containers_proof:@tests/containers/proof/domain_constexpr.cpp,tests/containers/proof/domain_destroyed.cpp,tests/containers/proof/domain_mover.cpp,tests/containers/proof/domain_picky.cpp,tests/containers/proof/domain_bytes.cpp,tests/containers/proof/domain_plain.cpp,tests/containers/proof/domain_destroyed2.cpp,tests/containers/proof/domain_own_parts.cpp:InplaceVectorProof.*"
python3 -I tools/proof_mutants.py summary /tmp/inplace_vector_mutants
```

A class defined in a source file, `math::money`: its header's mutants with the source compiled against each, then
the source's own mutants (the class's members, its unnamed namespace's helpers, its friends and its free function):

```sh
python3 -I tools/proof_mutants.py make sgcl/math/money.h /tmp/money_mutants/header --filter money --filter convert
python3 -I tools/proof_mutants.py make src/math/money.cpp /tmp/money_mutants/source --filter money \
    --filter "(anonymous namespace)" --filter convert --filter "operator+" --filter "operator-" --filter "operator*"
python3 -I tools/proof_mutants.py run /tmp/money_mutants/header build-rel --jobs 10 --unchanged \
    --source src/math/money.cpp \
    --suite "A=tests_math:tests/math/money.cpp,tests/math/text_forms.cpp" \
    --suite "B=tests_math_proof:tests/math/proof/domain.cpp:MoneyProof.*"
python3 -I tools/proof_mutants.py run /tmp/money_mutants/source build-rel --jobs 10 --unchanged \
    --suite "A=tests_math:tests/math/money.cpp,tests/math/text_forms.cpp" \
    --suite "B=tests_math_proof:tests/math/proof/domain.cpp:MoneyProof.*"
```

`make` writes each mutant as `<dir>/<k>/sgcl/core/inplace_vector.h` (a source's as the whole source at
`<dir>/<k>/src/math/money.cpp`) and the table `<dir>/table.tsv` (id, line,
operator, function, change); a directory that exists is refused. `run` takes a configured build directory whose
programs were built: a suite is `NAME=TARGET:SOURCE[,SOURCE…][:FILTER]`, the sources of the program `TARGET`
compiled again with the mutant's directory before the tree in the include path (each with the build's own command,
without its precompiled header and compiler plugin), linked with the program's `main.cpp` object and libraries alone,
and run with `--gtest_filter=FILTER`; a source written `@SOURCE` is only compiled, a suite of constant expressions. A
suite's sources run one by one until one ends the mutant; `-NAME=…` runs every one. `--jobs` is the number of
compilers at once (count it in the build's slots), `--ids` runs some mutants, `--cap-build` caps each
compile and link (900 s), `--opt` adds an optimisation level.

A mutant's run of a suite is cut at the suite's run cap. With `--unchanged` the cap is derived from the original's
run, which the tool makes before the mutants start, in the same build (a sanitizer's included): 8 times the
original's longest program run in that suite, at least `--cap-floor` (30 s), at most `--cap-run` (600 s); without
`--unchanged`, `--cap-run`. The figures behind 8 and 30, from money's first source run (415 mutants, 10 jobs, load 19
to 53): the runs that ended by themselves took at most 8.1 s in the class's tests and 40.4 s in the domain program,
whose run alone takes about 11 s, so 3.7 times the lone run under that load, and 8 leaves twice that again; the
floor keeps a suite whose lone run takes a second from a cap that a loaded machine's start-up reaches.

A cut run is no kill. The cap is measured on the original running alone, and the mutants run beside each other and
their compiles, so a run can pass its cap only because the machine is loaded; and a mutant whose change only slows
the program (a fast path or a shortcut taken out, a reserve dropped, a pass made twice) runs longer and then gives
the original's answers, which makes it a survivor to class, equivalent or a gap of the suites. Counted as killed,
it would be hidden among the kills. So a cut run's suite is `cut`, and when every mutant of the run has ended, each
mutant with a cut run is run again alone, nothing else of the tool running beside it, in each suite that cut it,
under 4 times the cap that cut it, at most `--cap-run`. Cut again, it is `killed-by-time`, the detail naming both
caps: a change that makes the program run 32 times the original's time is one a suite can see. Ended by itself, it
is classed by that run's result, `killed`, `survived` or `nocompile`, the detail naming the first cap. Where 4 times
the cap is not above `--cap-run` (a run without `--unchanged`), a cut is `killed-by-time` at once. A hung run costs
its cap and 4 times it: the four runs that hung in money's first source run, cut there at 603 s each (23 % of the
run's job-seconds), would cost 30 s and 120 s in the class's tests and about 88 s and 352 s in the domain.

The results go to `<dir>/results.tsv` as each mutant ends, so a run stopped and started again goes on where it was,
and runs again the mutants left `cut`. `<dir>/caps.tsv` gets a row for each mutant and suite as it ends (the id, the
suite, `first` or `again`, the cap it ran under, the original's longest run, `--cap-run`) and is never rewritten: a
run resumed under other caps keeps what each earlier row ran under. The caps are printed when the run starts;
`summary` gives each suite's caps with the rows run under each, its kills with those by time apart, and every cut run
by mutant and suite with how it was classed. A mutant of the run (every row of the table, or the
`--ids` given) whose header the directory does not hold is refused before anything runs, since the include path
would give the tree's own header in its place. `one <dir> <build> --suite …` runs the suites with one
directory before the tree (a directory holding `sgcl/core/inplace_vector.h` of an older commit: the known answers;
with `--source`, a source file of one) and lists every failure, its logs in `<dir>/_logs`. Exit 0: done;
1: `one` found a failure; 2: a call it refuses (a directory that exists for `make`, a build without the program's
commands, a mutant without its header, an original that does not pass a suite under `--unchanged`).

## A finding

Nothing is marked in the header. Each survivor of the proof's suite is written into the report of the package that
ran it, as equivalent with its reason or as a gap; a gap becomes a contract clause or a kind of element of the
domain, and the mutant is run again (`--ids`) against the new contracts. A mutant the proof ends and the class's
tests let through becomes a boundary test of the class's tests (RULES section 7). The run over `inplace_vector`'s
header in package 1298, by each mutant's last run (at the launch, or again in a later round once the suites had
changed): of 547 mutants, 464 ended by both suites, 20 more ended by both with one of them refusing to compile, 29
refused by the compiler in both, and 34 that the proof's suite let through, classed by hand as 31 equivalent and 3
gaps of the domain that the class's tests end (an equality that is not reflexive). On the way, 13 that the class's
tests let through became boundary tests, and 9 gaps of the contracts or the domain were closed: a clause or a kind
of element each, the mutant run again. One of those 9 had first been classed equivalent by an argument about the
kinds of element; such an argument is checked by running the mutant against the kinds the domain holds.

## What it does not cover

- Whether a survivor is equivalent: that is an argument, written with its reason. An unchanged object only spares
  a run.
- The types the header's aliases name (the size's type, `InplaceSize`, is an alias template, which has no body to
  mutate) and the exception specifications: no operator changes them; the class's tests hold them by
  `static_assert`s.
- Changes of more than one site, of the types' layout beyond a condition's or a constant's, or of code outside the
  header and the source files named (the library's other units, the standard library).
- A source mutant in a shared build of the library: the tool links in front of a static library, where the linker
  leaves the archive's member out; a shared library would keep its own definitions (the tree builds the static one
  by default).
- A mutant that changes only what the abstract machine sees (an object's lifetime, a write of a byte onto itself)
  survives every suite; such a one is classed equivalent with its reason.

## Its test

`tests/tools/proof_mutants_test.py`, the ctest `proof_mutants_test` (label `tools`), writes a scratch tree with a
small header with a branch for constant evaluation, a test that leaves one boundary out, a constant-expression test
and a `build.ninja` in the form CMake writes, and holds the tool to seven cases: `make` (exactly ten mutants of four
operators), `run` with `--unchanged` (every mutant decided, the comparison moved to `>=` survives, the constant
branch's mutant ended by the constant suite alone and its run-time suite recorded as unchanged objects, no mutant
called equivalent), a second `run` that does nothing, `one` with the original header and with a killed mutant,
`summary`, `make` into a directory that exists, and `run` over a directory missing a mutant (both status 2). A
second part holds a class whose members are defined in a source built into a static library, and eight cases more:
`make` of the source (eleven mutants, a helper of its unnamed namespace among them), `run` of the source's mutants
(seven ended, four survive as unchanged objects, never called equivalent), a header mutant ended only with
`--source`, `one` with a source mutant, `run` over a directory missing a source mutant (status 2); then, in one run
with a floor of 2 s given and `--cap-run` 20, a mutant that never ends, cut at the cap derived from the original's
run and again alone at 4 times it (`killed-by-time`, both caps named), and a mutant that sleeps past any cap on its
first run only, cut there and passing alone (`survived`); and that run resumed with one mutant more under a floor
of 3 s, `caps.tsv` keeping the earlier rows. The caps depend on how long the original's run takes on the machine at
that moment, so the test reads them from `caps.tsv` and checks each against the derivation above; where the
original's run took so long that its cap reached `--cap-run`, both mutants must be `killed-by-time` at once, as said
above. The test runs under a budget of 270 s of its own, below the ctest's 300 s: the build and each call of the tool
get the time left of it, each named before it starts and answered as it ends, and the SDK probe is capped at 60 s.
It takes about 34 s under a load of 21.

```sh
python3 -I tests/tools/proof_mutants_test.py
```

## See also

- [The tools](README.md)
- [The tie of a class's proof](proof_tie.md)
- [The check of a proof file](proof_check.md)
