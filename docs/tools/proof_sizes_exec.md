# The sizes tool's verdicts checked by execution

`tools/proof_sizes_exec.py` holds the verdicts of [the sizes tool](proof_sizes.md) against runs (DESIGN 1384). The
sizes tool says of every index, step, sum, difference, conversion and stored size of a class's code "holds", a finding
(`S1`) or "untranslated" (`S2`); a "holds" that a run of the same code contradicts is a wrong proof, the worst answer the
tool can give, since a proof that leans on it proves nothing; so is a false obligation the tool prints nothing for,
since its exit 0 then claims every obligation holds. This script writes small classes over the forms of the tool's lists
it generates (named below; what it lacks is said under [What it does not cover](#what-it-does-not-cover)), each in a
variant whose obligation is true for every capacity and size and one where it is false, runs the tool over them, runs
the same code over small capacities and sizes in a build that stops at each kind of failure, and compares the two site
by site.

## What it generates

From a seed (`--seeds`, 1 by default), the same files byte for byte for the same seed, in the two shapes the tool reads:

- a class template `tiny<T, N>` defined whole in its header `sgcl/core/tiny.h` of a scratch tree, with its slots
  `T _v[N]`, its stored size `_size`, `size()`, `data()`, `empty()`, a helper `_set` with a size effect and a
  precondition and a helper `_bump` with an effect that states the size before it, and the facts `tests/tiny.sizes`;
- a class `note` declared in `sgcl/core/note.h`, its static members defined in `src/core/note.cpp`, over texts
  (`std::string_view`), vectors, positions and conversions, with its facts `tests/note.sizes`.

Each case is one form of one of the tool's lists: the sites of the sizes page's "What it checks" (a built-in index, a
step, a sum and a difference, a count times `sizeof(T)`, a fill the facts name as a region, the size stored, a call's
precondition, a counted loop's step, a loop's invariant at its entry and after its step, a function's size effect at its
end, an index by `operator[]`, a narrowing conversion, a `substr` position); the inventory of the facts the walk keeps
and what ends each (a check that ends the function, an assert, an arm of an `if`, a case, a `try` block, a loop's exit,
a `continue`, a later pass, a lambda's body, a write by `=`, through a reference, by a call, a size effect, a `post`
line, a source constant), with every kind of write after `=` (each compound assignment, `++` and `--` before and after,
in an expression, an initialiser or a condition, and `=` of a sum), the size member written by `++`, `--` or a compound
assignment, and every way out of a loop with an `invariant` line (its condition, a `break` of the loop, of a `switch` or
of an inner loop in it, a `continue`, a `return`, a throw caught after it, a `goto`), and a difference in the condition
of a loop left by a `break`, with an `invariant` line and without one; the classification of uses (every use of another object that reads it alone, and every way it
can change: a member call, a call taking it by reference, an assignment, another container's `swap`, a reference or a
pointer bound to it, a cast to its reference, a move, the right side of a comma, a pointer to member, a destructor of a
temporary or of a local, a call that kept its address); the facts once read from a type's or a name's text (an array's
extent from the wrong bracket, a pointer to an array, a reference cast to a larger array, the class at another `N`, a
class of the name in another namespace, a vector of the class, a program's `span`, `string_view`, `npos` and `size()`,
an `int` under the alias `size_type`, a conversion to an alias, a block-scope `size()`, a text that holds `__assert`);
every site kind's bound at its exact edge and one past it (an index below `N`, a step at most `N` and at most `N + 1`,
a count, the size stored, a region's range, a precondition, a sum below 2^64, a difference, a `substr` position, a
loop's invariant after its last step); and the control-flow shapes of the defects the reviews of the tool found, each
named in the case's words. The generator
knows which variant is which from how it built the case, with the falsifying values in hand, never from the tool or a
solver. Every case is written twice from one tree of fragments: the text the tool reads, and the text a run builds.

## What stops a run

In the run's text every site the generator wrote is a check of its own (the run header `ck.h`); a driver calls every
member over capacities 0 to 4, every size up to the capacity, the boundary values of each parameter (0, 1, `N - 1`, `N`,
`N + 1`, values next to 2^64, the size and its neighbours), objects of every size and, where a parameter may be this
object, this object itself. Per kind of site:

| Kind | What stops the run |
|---|---|
| sum | the sum computed and compared with its left operand: a wrap |
| difference | the right operand compared with the left before the difference |
| count | the count compared with `N` before its product with `sizeof(T)` |
| conversion | the value compared with the target type's limits before the cast |
| stored size | the value stored compared with `N` |
| built-in index | the index compared with the extent the generator built (the slots' `N`, an array's first extent, what a pointer was made from) |
| step | the step compared with the region the generator built, one past it included |
| `operator[]` | the index compared with the object's `size()` |
| `substr` | the position compared with the text's `size()` |
| region | the range compared with the region before the call writes it |
| precondition | the callee's precondition at its entry, the call site passed to it |
| loop step | the counted variable compared with the end of its range before its step |
| invariant | the invariant at the loop's entry and after each step |
| function's end | the size effect at the function's end |

An unsigned wrap is no undefined behaviour and a step inside a larger allocation is seen by no address check, so no
sanitizer stands in for these checks; the run build carries the address and undefined-behaviour sanitizers and libc++'s
hardened mode only as a net under them: a run the net stops is a site the generator failed to check, a defect of the
harness. A failed sum, difference, count, conversion or stored size gives the value the code computes and the call goes
on, a later failure in it recorded as one past a wrap; any other failure gives a safe value and ends what the call
records. Each case's first failure per call is its stop. Every kind has planted failures in every seed, and the report
counts per kind how many the runs stopped: all of them, or the harness has a defect (status 2).

## The comparison

Per site the tool lists, matched by its file, its line and its text:

- "holds" and a run that stops there for some input: a wrong proof, printed as `WRONG PROOF`, with the seed, the case,
  its form, the site, the first input that stopped it and the case's words;
- no line of the tool for the site and a run that stops there: a wrong proof too ("listed nowhere"), since the tool's
  exit 0 claims every obligation holds; the tool's refusal of a loop's invariant in its own words ("a loop: not
  translated: an invariant over a loop with a jump") speaks for that invariant's entry and step on its line, which count
  as `S2`, and for nothing else there (a sum in the loop's condition or increment it printed nothing for stays listed
  nowhere); the sites of a case the tool failed on (a tool error) are neither;
- `S1` on a site true by construction: the tool is weaker than it could be (`S1 on a true form`, counted by form);
- `S1` where a run stops: the finding confirmed;
- `S2`, `S4`, `S5`, `S6`: counted by kind and by form, the tool's coverage in figures;
- a line of the tool deciding code the generator wrote as no site (a store of a local named like the size member, the
  increment of a loop whose variable is written besides its step): a misreading, printed as `NON-SITE` and counted,
  without effect on the status (the code's own sites around it are compared as usual);
- a site the generator planted false that no run stops, a site planted true that a run stops, a line of the tool deciding
  a site the generator did not write, a run the net stopped, a compile that failed: a defect of the harness, printed as
  `HARNESS`.

## How a finding is answered

No finding is accepted or marked. A wrong proof is a defect of the sizes tool, fixed in the tool (the site turned into a
finding or left untranslated, never a guess that widens what it decides) with the case reduced to a case of its test; a
defect of the harness is fixed in the generator (a label, a check, a falsifying value). An `S1` on a true form or an
`S2` is the tool's coverage, counted, and changes nothing of the status.

## How it is run

```sh
python3 -I tools/proof_sizes_exec.py --seeds 1 --cxx /opt/homebrew/opt/llvm/bin/clang++
```

| Option | Meaning |
|---|---|
| `--seeds L` | the seeds, a comma list (1) |
| `--campaign` | larger shapes: every form twice per truth, more padding between a check and its use |
| `--tool DIR` | the `proof_sizes.py` and `proof_ast.py` of `DIR` in place of the tree's: an earlier round's tool |
| `--only F,...` | only the forms whose names start so (`h.region,h.class`) |
| `--emit DIR` | write the cases' files under `DIR` and stop: no compiler, no solver |
| `--report FILE` | the whole report also into `FILE` |
| `--keep DIR` | keep the scratch tree, the tool's outputs and the driver under `DIR` |
| `--quiet` | the counts by kind only, the first six lines of each list |
| `--no-net` | the run build without the sanitizers |
| `--cap S`, `--mem-mb M` | the caps of each tool run, compile and driver run (600 s, 4096 MB), the process and every process it starts killed past either |
| `--cxx`, `--cxx-flags` | the compiler and its flags, as the sizes tool takes them |

The tool runs one batch at a time, so one solver runs at a time; the driver of a seed is built and run beside it.
Exit status 0: no wrong proof and the harness consistent; 1: a wrong proof; 2: a defect of the harness or a batch the
tool could not read; 77: no clang, no z3, or no runtime the drivers need (the sanitizers' runtime, probed by building
and running a program of one line before any case; `--no-net` builds without it) on the machine, said in one line,
nothing checked.

The ctest `proof_sizes_exec` (label `tools`) runs seeds 1, 2 and 3; `proof_sizes_exec_test` holds the script to its own cases:
the same seed gives the same files, every form gives both variants, every kind is planted false, a tool's line finds its
site, a site listed nowhere where a run stops is a wrong proof, a loop's refusal in the tool's own words makes its
invariant's sites `S2` and leaves a difference in its condition listed nowhere, a compiler without the sanitizers' runtime gives 77 and one line, and round 7's tool (0c6272d2f, read from the
history) gives its wrong proofs (skipped without that history).

## What it does not cover

- A pass proves nothing beyond the forms generated: the generator writes the forms of the tool's lists and of the
  defects found so far; a form of code it does not write is not checked, and a wrong proof there stays unseen. It does
  not write yet: a size effect checked at an early return; a site with two obligations of different verdicts (a call
  with two preconditions, one translated); a `while` or a `do` loop with an `invariant` line; the edge of a counted loop's step other than its wrap (a variable stepped by
  `--` from 0); another object's size written by `++` or a compound assignment of its member.
- The runs cover capacities 0 to 4 and the boundary values of each parameter, not every value: a site that fails only
  at a capacity above 4 or at a value between the boundaries is not stopped. The generator's false variants fail at
  the values it drives; a true variant is true for every value by construction.
- A site the tool leaves untranslated is no proof and is only counted.
- The tie tool, the proof file's checker and the mutation tool are not checked here.

## See also

- [The tools](README.md)
- [The sizes tool](proof_sizes.md)
