# The rules lint

`tools/rules_lint.py` checks the library's code against the rules it is written by: where a tracked word may live
([the rules of core](../sgcl/core/README.md#the-rules)), how bytes are copied, what a destructor may do, which types a
public signature may name and in which form it takes a `tracked_ptr`, text, elements and bytes, where a literal `0`
reaches a `string_view`, which calls block outside a park, what a field, a
job for another thread or a coroutine's frame keeps a view of, what a coroutine's frame keeps of an object it locked from
a weak pointer while it waits, where a parser recurses, which module includes which,
what a `noexcept` function throws, a string by value a template's constructor keeps, a timer or ticker that keeps the
object that made it, and in the tests that a check of what a collection freed waits for the collection;
and, as information, the forms the defects a review let through took: a secret's bytes that a grown buffer, a freed
block, a state kept past `close()` or a conversion leaves unzeroed, an empty handle's state read before a test, the
literal constructors beside a `parse`, a precondition's throw reached from a `noexcept` getter or operator, a
fixed-size plain member of a managed object and a `plain:` mark naming no measurement, raw addresses and `void*`
fields a destructor leaves unzeroed, and pieces of a text returned as strings; and, as information too, a text
parameter spelled `const char*`, a public handle that no test constructs empty or asserts `req::handle` of, a
reference, pointer or iterator into a map used after a call that may invalidate it, a URL's text in an error message,
a slice of a container member whose elements die with their owner, a local an opening call made with no `close()` on
some path out, a family and span pair without the form taking an `expected` of a member, written fields of a state
on one cache line, an accept loop that starts a task per connection with no admission check before the start, and a
place table of addresses keyed by an address not passed through `unmap()`, a copy of a shared tracked word made before
the compare-exchange that claims it, a throw that leaves a `noexcept` function past the handlers of a `try` or from a
function of another unit, a thread's waiting form called in a coroutine, a container of a state that a peer's
requests or input may fill, a store of a tracked word weaker than release that nothing ordered follows, a counted
type of plain memory in static or `thread_local` storage or as a call's local, a coroutine's local of the ordinary
allocator across a suspension, a managed array one holder grows, the collector's access the thread sanitizer sees to
a record a mutator constructs with no acquire before it, a guard on a mutex member held across a call that takes the
same member again, a place inside the program's value that a walk keeps across a call that runs the program's code,
a secret coded as text by a coder that is not constant-time, and in the tests a helper that clears the stack and collects from a frame of its own for
a caller that counts. A clang tool,
`tools/rules_lint/rules_lint.cpp`, reads the whole syntax tree of every unit of the library and of every unit of the
tests, in both variants of the library (without `SGCL_SIMULATION` and with it), the instantiations of
templates included, so it sees through aliases, `auto` and the arguments a template is given where a reading of the
text cannot. What it finds is either a gate finding, which fails the run, or information, a list of candidates a reader
decides. The findings the tree had on the day the lint came are frozen in a baseline and do not fail it; a deliberate
exception is marked on its line (DESIGN 641).

It runs in three ways: by hand over the whole tree, which is the gate of a merge; over the units a change touches,
by `--changed` and the target `rules_lint_changed`; and as a plugin of the compiler in the agents' builds, the
`agent-*` presets, where every compile of the library and of the tests reports its findings as diagnostics of that
compile (DESIGN 751). Its own test is the ctest `rules_lint_test`.

## What it needs

LLVM with LibTooling and `libclang-cpp`: Homebrew's (`brew install llvm`, found at `/opt/homebrew/opt/llvm`), or
another installation named by its prefix in `LLVM=<prefix>`. Beside it cmake, python3 and the tests' googletest in
`external/googletest`: the lint reads the units of the tests, and a tree configured without them is refused.

`tools/rules_lint/build.sh` builds the tool, in about 6 s, and keeps it under `$TMPDIR/sgcl-rules-lint/`, named by
a hash of its source, of the baseline's reader `tools/rules_lint/baseline.h` (below), of `build.sh` itself and of the
LLVM version: it is built once and again only when one of them changes. The driver calls
it by itself. Called by hand, it prints the path of the binary as its last line (or builds it to the path given as its
argument), and `--tool` runs the driver with a binary built before. With `--plugin` it builds the same source as the
compiler plugin (below), a shared library beside the tool, and `--plugin-path` of the driver does that and prints
the path. The CMake target `rules_lint_tool`, in a build directory configured with the tests (`SGCL_BUILD_TESTS`,
on by default) and not part of `all`, runs
`build.sh` and then `build.sh --plugin` from the root of the tree, each printing the path of its binary, so `cmake --build`
builds the tool and the plugin like any target: both are the ones already under `$TMPDIR/sgcl-rules-lint/` when the source, `baseline.h`,
`build.sh` and the LLVM version are unchanged, and without an LLVM `build.sh` says so and exits with 77, which fails the target
with its message:

```sh
sh tools/rules_lint/build.sh
python3 tools/rules_lint.py --tool "$(sh tools/rules_lint/build.sh)"
sh tools/rules_lint/build.sh --plugin
python3 tools/rules_lint.py --plugin-path
cmake --build build-rel --target rules_lint_tool
```

## Running it

```sh
python3 tools/rules_lint.py                          # the whole tree
python3 tools/rules_lint.py --units lib              # the library's units alone
python3 tools/rules_lint.py --units tests            # the units of the tests alone
python3 tools/rules_lint.py --only src/net/tls       # the units whose path holds the text, repeatable
python3 tools/rules_lint.py --info                   # the information codes listed finding by finding
python3 tools/rules_lint.py --json /tmp/rules.json   # every finding with its state, as JSON
python3 tools/rules_lint.py -j 8                     # 8 units at once (default: every core)
python3 tools/rules_lint.py -j 12 --memo DIR         # the whole tree, the units whose inputs did not change answered from DIR
python3 tools/rules_lint.py --without-roads          # the old matchers' steps alone, without package 1459's roads
```

A run configures the tree in a temporary directory, with the tests and the variant of the simulation on
(`SGCL_BUILD_SIMULATION`, [below](#the-variant-of-the-simulation)), without precompiled headers
(`CMAKE_DISABLE_PRECOMPILE_HEADERS`) and always with the Makefile generator, whatever `CMAKE_GENERATOR` says, since
it reads the steps of the build from the generated makefiles; nothing is compiled: from the steps of the build it
runs only the cmake scripts of `tools/` that generate headers (today the tables of embedded files that the tests of
io include). It then runs one process of the tool per unit, as many at once as `-j` says, gathers the
findings of every unit and every instantiation into one per code, file and line, and removes its temporary
directories. `--cdb DIR` reads the compile database `DIR/compile_commands.json` instead of configuring the tree, and
with `--all-units` takes every unit in it rather than the library's and the tests'.

H4 and H5 ([below](#the-codes-of-design-1052)) are decided over the units of a run of the whole tree alone: every unit
lists the public handles it defines, every unit of the tests prints a line `{"handle_test":"<handle>","form":"empty"}`
for each default construction of a handle of the library it uses and one with `"form":"assert"` for each
`static_assert` of `sgcl::req::handle` of one, and the driver drops the rows of the handles those lines serve. It
keeps one row a handle and form (the units that include a handle's header each give it), dropped as soon as a unit of
the tests answers it (DESIGN 1084): on the tree of 2026-11-07 the rows the units hand the driver went from 1128518 to
1054116 (those of H4 and H5 from 75472 to 90), and the driver's peak memory from 1852 to 1665 MB. A run over a part
of the tree (`--only`, `--units`, `--changed`) and the plugin give neither code: a part cannot tell what the tests
hold.

The whole tree was 1841 units on 2026-11-06 (the tree of 6b30b02cb): 783 of the library and 981 of the tests without
`SGCL_SIMULATION`, 67 of the library and 10 of the tests with it. It takes about 4 to 7 minutes on an Apple M2 Ultra
under the load of other builds at `-j 8` and more: 391 s at `-j 16` under a load average of 18–52 (3954 s of CPU, the
1806 units), 246 and 261 s at `-j 24` under a load average of 20–39 (3735 and 3741 s of CPU; 257 s and 3579 s before the
variant of the simulation was read, under a load of 7–10), 343 s at `-j 8` under one of 9–15; at `-j 4`, about 15
minutes before V8, V9 and V10 came (875 s under a load of 25 falling to 12, 3112 s of CPU, the 1815 units, the
driver's peak memory 1.54 GB), about 17 minutes with them (1007 s under a load of 10–27,
[below](#text-elements-and-bytes-parameters)) and about 15 minutes with the nine codes of the escape probe too (892.6 s
for 3124 s of user CPU under a load of 11.9–15.1 on 2026-11-06, the 1841 units, the driver's peak memory 1.54 GB,
[below](#the-codes-of-the-escape-probe));
at `-j 3`, about 19 minutes (1122 s under a load of 6–21, 3097 s of CPU, the 1811 units). The library alone takes
about 2.5 minutes (146 s at `-j 12`), and a run with `--only` over the units of one class some seconds, of which the
configure is 3–18 s. The two codes H1 and M1 ([below](#the-codes)) cost about 3 % of CPU on the whole tree: 215.5
and 203.5 s for 2975 and 2900 s of CPU without them, 217.6 and 221.4 s for 3021 and 3053 s with them,
at `-j 16` under a load average of 4–26, so undecided under that load; the driver's peak memory is 1.53 GB either way. The nine codes D3, W2, V2, V3, T2, G2,
I1, A2 and E4 cost no time that shows: 1164 s for 3159 s of CPU without them under a load of 13–26, 1122 s for 3097 s
with them under one of 6–21, at `-j 3`; the driver's peak memory is 1.54 GB either way. V3's reading on the
control-flow graph costs none either: 73.0 and 71.1 s against 72.1 and 71.2 s with the reading in the order of the
source it replaced, over the 99 units of six directories of `src/net` at `-j 3` under a load of 6–12, the driver's peak
memory 0.71 GB each time; that was measured with the graph built only for a coroutine that has a view or a pointer
to judge, and it is now built for every coroutine that suspends, the lambda coroutines among them (DESIGN 918):
the run at `-j 4` above is of that form, with no run of the form before at `-j 4` beside it. F1 (DESIGN 938) costs no time that shows either: over the 264 units of `src/net` (229 of the library, 35 of the variant of the simulation) at `-j 3`, 194 s for 555 s of CPU without it against 203 and 197 s for 559 and 566 s with it, under a load of 18–34 (a first run without it, 323 s at a load of 33–36, was the series' first and is left out); the driver's peak memory is 0.73 GB each time.
The nine codes of the escape probe, K2 to S4 ([below](#the-codes-of-the-escape-probe)), read only the bodies and the
records of `sgcl/` and `src/` that the walk over each unit already visits. The one pair of whole-tree runs of one tree
at `-j 4`, without them and with their first form (2026-11-06, 1836 units), took 1024.6 s for 3373 s of user CPU under
a load of 21–23 and 1280.7 s for 3626 s under one of 30–38: 7.5 % more user CPU, the wall time's difference mostly the
load's; the driver's peak memory was 1.54 GB either way. Their final form has no run without them beside it: its run
above took 3124 s of user CPU under a load of 11.9–15.1, less than the run without them under one of 21–23, so runs
under different loads do not tell the codes' share. The seven codes of DESIGN 1052, V11 to K5
([below](#the-codes-of-design-1052)), read the same bodies and records, and the tests' default constructions and
`static_assert`s: one pair of whole-tree runs of one tree at `-j 4` (2026-11-07, 1890 units) took 985 s for 3480 s of
user CPU without them under a load of 19.0–30.9 and 934 s for 3328 s with them under one of 13.5–17.6, undecided under
loads that far apart; the driver's peak memory was 1.58 GB without them and 1.82 GB with them. The codes of DESIGN 1076,
S5, R4 and V13 ([below](#the-codes-of-design-1076)), and the wider R3 and V12 read the same bodies, R4 on clang's
control-flow graph of each function that opens something: one run of the whole tree with them at `-j 4` (2026-11-07,
1909 units) took 944 s for 3460 s of user CPU under a load of 8.6–16.6 in their first form and 906 s for 3336 s under
one of 11.5–13.3 in their final one, the driver's peak memory 1.85 GB each time, and the tool before them took 998 s
over the same tree, its load and CPU time not noted, so their share is undecided. The codes of DESIGN 1084, X3, G3
and G4 ([below](#the-codes-of-design-1084)), read the same bodies and records: over the tree of 2026-11-07 (1912
units, `-j 4`) the tool before them took 914 s under a load of 12.9–15.4 and the tool with them 1001 s under one of
10.6–16.7, undecided under those loads; the driver's peak memory fell from 1.85 to 1.66 GB in the same change, by the
rows of H4 and H5 it keeps once ([above](#running-it)). T3 ([below](#the-code-of-package-1135)) reads the same
bodies, and clang's control-flow graph only of a function that both reads a slot of a record's array or container
member and makes a compare-exchange: one run of the whole tree with its final form at `-j 4` (2026-11-10, 1942 units)
took 998 s for 3513 s of user CPU under a load of 15.9–19.6, the driver's peak memory 1.63 GB, and one with its first
form 897 s for 3358 s under one of 8.4–11.3, with no run of the tool without it over the same tree beside them, so its
share is undecided. E7 ([below](#the-code-of-package-1149)) reads the throws E4's walk already gathers and adds a
summary line per out-of-line definition of each unit, which the driver joins: one run of the whole tree with it at
`-j 2` (2026-11-10, 1951 units) took 1748 s under a load of 12–19, the driver's peak memory 1.75 GB, with no run
without it beside it, so its share is undecided too. W6 ([below](#the-code-of-package-1234)) walks the body of each
coroutine once: two runs of the whole tree with it at `-j 4` (2026-11-11) took 1272 s for 4185 s of user CPU under a
load of 17–29 (1967 units) and 1015 s for 3593 s under one of 15–24 (1975 units), with no run without it beside them,
so its share is undecided as well. G6 ([below](#the-code-of-package-1270)) reads the same bodies and, after each
unit, the records its managed types hold: three runs over the library's units with it (855 units,
`--units lib --info`) took 298 s at `-j 4` on 2026-11-11 and 291 s on 2026-11-12, their load not noted, and the third,
at `-j 8` on 2026-11-12, took 133 s for 941 s of user CPU under a load of 15–39, with no run without it beside them, so its share is
undecided too.

The output gives a line per code, with its count and how many of them are new, baselined or marked, and under it a
line per finding: the gate codes always, the information codes only with `--info`. After the codes come the marks
that are wrong, the baseline entries that match nothing any more, the units the tool could not read, the
coroutines V3 read in the order of the source ([below](#what-it-does-not-cover)), on a run of the whole tree the
count of the baseline's rows without an owner note ([below](#the-baseline)), the lines of `sgcl/` and `src/` in
branches no unit read and the codes with no row, each with its fixture lines
([below](#the-roads-of-package-1459)), and a summary: the units, the time, the findings new, baselined and marked,
those coroutines counted as `N fallback`, the rows only a road of package 1459 finds as `N by a new road`, and the
count per code.
A run over the units of TLS, `python3 tools/rules_lint.py --only src/net/tls -j 4`, ends this way (the codes before K1 and most
findings left out):

```text
== K1 a secret in a form nobody zeroes: 1 (1 marked)
  sgcl/net/url.h:716: [marked] fn result string | sgcl::net::url::password
== V2 a span kept (a field, a capture of a deferred call): 54 (54 baselined)
  sgcl/crypto/x509.h:482: [baselined] field sgcl::crypto::x509::detail::CertParser::input : span<const byte>
  ...
== G2 a recursion in a parser, decoder or writer: 17 (17 baselined)
  sgcl/txt/detail/regex_program.h:409: [baselined] sgcl::txt::detail::RegexCompiler::_walk calls itself
  sgcl/txt/detail/regex_program.h:661: [baselined] sgcl::txt::detail::RegexCompiler::_flatten calls itself (a depth bound read: depth)
  ...
== P1 a raw pointer or reference field to a managed type: 48 (48 info) [information]
== R1 a root field: 17 (17 info) [information]
== T1 a raw capture handed to a deferred call: 8 (8 info) [information]
== E1 an explicit destructor call: 11 (11 info) [information]
== S2 a const string& parameter: 242 (240 info, 2 marked) [information]
== U1 a tracked_ptr to an object still in its unique_ptr: 28 (28 info) [information]
== V6 a string by value kept (its form const string&): 7 (7 info) [information]
== V7 a string_view parameter kept as a string (its form const string&): 7 (7 info) [information]
== V8 an elements parameter of one container type only read (its form span<const T>): 3 (3 info) [information]
== V9 an elements parameter of one container type kept or undecided (its form the family and the span): 51 (51 info) [information]
== V10 bytes carried in a text parameter (its form span<const byte>): 4 (4 info) [information]
== K2 a secret's bytes in a block freed or grown unzeroed (src/): 1 (1 info) [information]
== H3 an empty handle's state dereferenced before a test: 3 (3 info) [information]
== K3 a secret its holder keeps past close(): 5 (5 info) [information]
== K4 a secret handed out by a conversion in a form nobody zeroes: 1 (1 info) [information]
== L1 a parse without its literal constructor, or a literal constructor of the wrong form: 5 (5 info) [information]
== E5 a broken precondition's throw reached from a noexcept operator or getter: 5 (5 info) [information]
== M2 a fixed-size plain member of a managed object, or a plain mark naming no measurement: 24 (24 info) [information]
== P2 raw addresses not zeroed by the destructor, or a void* field: 55 (55 info) [information]
== S4 pieces of a text returned as strings in a pair, tuple, optional or vector: 1 (1 info) [information]
== V12 a text parameter spelled const char* (its form string_view or const string&): 12 (12 info) [information]
== P4 a reference, pointer or iterator into a map used after a call that may invalidate it: 1 (1 info) [information]
== K5 a URL's text in an error message outside url_in_message: 3 (3 info) [information]
== V13 a family and span pair without the form taking an expected of a member: 6 (6 info) [information]
rules_lint: 18 units (16 lib, 2 lib SGCL_SIMULATION) in 19 s (configure 8 s), 0 new, 303 baselined, 9 marked, 0 fallback, 0 by a new road; per code: C1=3 B2=2 S1=183 V1=50 K1=1 V2=54 G2=17 P1=48 R1=17 T1=8 E1=11 S2=242 U1=28 V6=7 V7=7 V8=3 V9=51 V10=4 K2=1 H3=3 K3=5 K4=1 L1=5 E5=5 M2=24 P2=55 S4=1 V12=12 P4=1 K5=3 V13=6
```

`--json FILE` writes every finding of the run, of every code and state, as one JSON array, a row per finding: `code`,
`file`, `line`, `details` (a list: the details of every unit and instantiation that gave the finding), `state`
(`NEW`, `baselined`, `marked`, `info` or `road`, [below](#the-roads-of-package-1459)) and `variants` ([below](#the-variant-of-the-simulation)). The rows of V8, V9
and V10 carry the parameter's own fields beside them ([below](#text-elements-and-bytes-parameters)), and those of K2,
H3, K3, K4, L1, E5, M2, P2 and S4, of the seven codes of DESIGN 1052, of S5, R4 and V13, of X3, G3 and G4
([below](#the-codes-of-design-1084)), of T3 ([below](#the-code-of-package-1135)), of E7
([below](#the-code-of-package-1149)), of G6 ([below](#the-code-of-package-1270)), of T4
([below](#the-code-of-package-1391)), of M3, M4, M5 and T5 ([below](#the-codes-of-package-1401)), of W7
([below](#the-code-of-package-1437)) and of K6 ([below](#the-code-of-package-1583)) their `name`,
`kind`, `answer`,
`why` and `items`
([below](#the-codes-of-the-escape-probe)), an R3 row through a function of another unit its `via` too
([below](#the-codes-of-design-1076)).

| Exit status | Meaning |
|---|---|
| 0 | No new gate finding and no wrong mark |
| 1 | A new gate finding, or a mark without a reason, or (on a run of the whole tree) a mark with no finding on its line |
| 2 | A unit the tool could not read (a compile error under the tool), a configure or a generated header that failed, a tree configured without its tests, a tool that did not build, `--update-baseline` on a part of the tree or with `--changed`, a `--changed` base that is not a commit, `--memo` beside `--changed`, `--only` or `--units`, `--memo-verify` without `--memo` or below 0, `--without-roads` beside `--memo`, a memo directory of another check or holding other files, or a memo whose verification found a unit's output changed (the memo dropped; [below](#the-whole-tree-with-the-units-outputs-kept)) |
| 77 | No LLVM to build the tool with |

## The variant of the simulation

The library has a variant compiled with `SGCL_SIMULATION=1`, `sgcl_sim`, whose code under `#if SGCL_SIMULATION`
(the hooks of `src/`, the world of `src/sim/`, the headers of `sgcl/sim/`, the inline branch of `sgcl/core/buggify.h`)
the plain build never compiles (DESIGN 609). The run reads the units of that variant too, from the compile commands
of `sgcl_sim` and of the tests that link it (`tests_sim`): a unit whose command defines `SGCL_SIMULATION` to anything
but 0 is a unit of the variant, every other one a plain unit, and a file compiled in both is two units.

A unit of the variant whose sources a plain unit compiles too, its twin, is read only when it reaches a file that
names the macro: a file of the tree whose text, followed through its `#include` lines with every branch of `#if`
taken, names `SGCL_SIMULATION` on a line other than a comment, an `#error`, the default and the range check of
`sgcl/core/detail/settings.h` and the name of the link-time marker. The macro comes only from the command line, so a
unit that reaches no such file reads the same text in both variants and gives what its twin gives; it is left out,
and its twin's findings stand for both. A computed `#include` (a macro naming the file) counts as reaching one. The
output says how many were read and how many left out (of the 800 units of the variant today, 78 are read):

```text
rules_lint: SGCL_SIMULATION: 78 units read, 722 left out (their twin without it is read and no file they include names the macro)
```

A finding that both variants give is one finding, with the details of both, matched once against the baseline. One
that only the variant gives says so after its state, `[baselined] (only under SGCL_SIMULATION)`, and one that only
the plain variant gives says `(only without SGCL_SIMULATION)` when a unit that gave it has a twin that was read (a
unit of the tests that only the plain build compiles says nothing of the macro, and its findings say nothing of it);
both say it only when the run read units of both variants. The JSON of `--json` lists the variants of every finding,
`"variants": ["plain", "sim"]`. A baseline entry is matched by a finding of either variant, so an entry that only the
variant reaches is not reported as matching nothing, and `--update-baseline` keeps it:

```text
  sgcl/sim/world.h:71: [baselined] (only under SGCL_SIMULATION) fn result std::time_point | sgcl::sim::world::now
```

With `--changed`, a unit of the variant that the build never compiled (a build without `SGCL_BUILD_SIMULATION`, as every
`agent-*` preset is) is selected by the files its `#include` lines reach, followed as for the check above (every branch
of `#if` taken, every directory of `-I` and `-iquote` that holds the name, files outside the tree too, since a header
the build generates includes the tree's; the directories of `-isystem` are left out), and by its twin's dependency
information too. A header that only a branch of `#if SGCL_SIMULATION` includes is named by no unit of the build, and is
often included across modules (`src/sim/hooks.h` by `src/async/`, `src/net/`, `src/io/`, …): the walk finds every unit
that includes it, an over-count (a branch of another platform is followed too), never a miss. A unit whose walk meets a
computed `#include` keeps what the walk found and takes its twin's information, and is selected by module too when it
has no twin or when a changed header that no unit of the build names belongs to its module. Finding the units costs
about 0.5 s on this tree. The output counts them (a change of `src/sim/hooks.h` with Ninja's log of a build of the
library alone):

```text
rules_lint:   src/sim/hooks.h: no unit of the build includes it
rules_lint: 75 units of SGCL_SIMULATION the build never compiled: by their #include lines (every branch of #if) and their twin's dependency information, 66 of them include a changed header
rules_lint:   8 of them include by a macro: their twin's dependency information alone, or by module
```

## The units a change touches

```sh
python3 tools/rules_lint.py --changed "$(git merge-base HEAD conservative-stack)"
python3 tools/rules_lint.py --changed HEAD~3 --build build-rel
python3 tools/rules_lint.py --changed HEAD~3 --all-warnings
cmake --build build-rel --target rules_lint_changed
```

`--changed BASE` reads only the units that a change since the commit `BASE` touches, so that a finding reaches the
author in the build of the change instead of at the merge (DESIGN 746). The change is what `git diff --name-only
BASE` lists, which holds the commits since `BASE` and the uncommitted changes, and the untracked files of the tree.
Of those, a source of a unit selects its unit (a source the library compiles in a unity unit selects that unit), and
a header under `sgcl/`, `src/` or `tests/` selects the units that include it, found in one of two ways:

- **By the build's dependency information.** The build directory `--build DIR`, or the newest `build-*` directory of
  the tree when none is given, knows which headers each unit included when it was last compiled: a build of the Unix
  Makefiles generator keeps it in a file beside each object, `<object>.d`, and a build of Ninja in its log,
  `.ninja_deps`. A unit is selected when its file or its record there names a changed header. A unit compiled with
  the library's precompiled header names every header the precompiled header holds (`<sgcl/core.h>` and the headers
  it includes), so a change of one of those selects every unit of the library that the build compiled.
- **By module.** A unit the build has no dependency information for (one it never compiled: the build of a package
  compiles the library and its own tests), or every unit when the build has none, is selected when it belongs to a
  module that owns a changed header: the top directory under `sgcl/` and `src/` (`sgcl/net.h` belongs to `net`,
  `sgcl/sgcl.h` to every module), and the units of a module are those under `src/<module>/` and
  `tests/<module>/`; a header of the tests, `tests/<dir>/x.h`, selects the units under `tests/<dir>/`. A header at the
  top of `tests/` belongs to no module, and the output says that its units are left to the run of the whole tree.

A changed file that no longer exists selects nothing, nor does a source (`.cpp`, `.cc`, `.cxx`) that is no unit of
the compile database (a fuzz harness, a source the tree does not compile); the output names each. A deleted unit is
gone from the configure's compile database, and the build would not compile it either.

The output says which way each header went, before the findings (a change of `sgcl/core/deque.h` with a build of
the library alone, before the library had a precompiled header; the path shortened):

```text
rules_lint: --changed cd14a135580f58d7e0117ea0a49895d6ac0407c4: 4 files changed, 0 sources of units, 1 headers, 0 deleted, 0 sources of no unit, 3 elsewhere
rules_lint: headers by the dependency log (.ninja_deps) of /…/build-rel, 790 units: 14 units include them
rules_lint: 892 units have no dependency information in the build: by module (core), 85 of them
```

The units run through the tool as in a run of the whole tree, with the same compile database, baseline and marks,
and every finding is printed as a compiler prints a diagnostic, with the full path of its file, so that an editor and
a build log show it at its line: a new one as an error, wherever it lies; a baselined or marked one as a warning,
and only when it lies in a file the change touched, so that a one-line change shows its own lines and not the frozen
findings of every header its unit includes (one comment line in `src/encoding/detail/xsd_validate.cpp` would
otherwise print 181 warnings, 171 of them in headers); `--all-warnings` prints every warning of the units read. The
information codes are notes, only with `--info`, from every file. Then the summary line, which counts the warnings
printed and those withheld. The lines of a run over a unit of the lint's fixtures with one new `memmove` (the paths
shortened here, three of the six warnings left out; the withheld one is in a header of the fixtures the unit
includes):

```text
/…/src/bytes.cxx:28: warning: rules-lint B1 a run-time length given to memcpy, memset or memmove [baselined]: memcpy
/…/src/bytes.cxx:34: warning: rules-lint B2 a C++ object copied or filled as bytes [baselined]: memcpy Object
/…/src/bytes.cxx:37: warning: rules-lint B2 a C++ object copied or filled as bytes [baselined]: copy_bytes Object
/…/src/bytes.cxx:43: error: rules-lint B1 a run-time length given to memcpy, memset or memmove: memmove
rules_lint: 1 units (1 unit) in 2 s (configure 0 s), 1 new, 7 baselined, 0 marked, 0 fallback, 0 by a new road (warnings: 6 printed, 1 withheld outside the changed files, --all-warnings prints them); per code: B1=5 B2=3
```

The exit status is the one of the table above. `--changed` never writes the baseline: with `--update-baseline` it
exits with 2, as it does for a `BASE` that is not a commit. A change that touches no source or header of `sgcl/`,
`src/` or `tests/` reads nothing and exits with 0.

What only the whole tree can tell stays with the run of the whole tree, which the merge runs: a mark with no finding
on its line, a baseline entry that matches nothing any more, and the managed types P1 and P2 look for, gathered from
every unit (with `--info`, P1 and P2 list the fields to the types the selected units name), the answer of V8, V9 and
V10 for a parameter whose function's body lies in a unit the change does not select, which stays "undecided"
([below](#text-elements-and-bytes-parameters)), the answer of K2 to S4 and of P4, R3 and K5 where the unit that
decides a finding is not selected ([below](#the-codes-of-the-escape-probe)), V11 for a template whose instantiations
the selected units do not make, and H4 and H5, which `--changed` never gives ([below](#the-codes-of-design-1052));
R3's call of a function whose body lies in a unit the change does not select, which gives no row, and V12's row of a
pointer the unit with the body, not selected, would find bytes ([below](#the-codes-of-design-1076)); X3's row of a
field read that a unit not selected writes, and G4's row of a parameter that a unit not selected gives
([below](#the-codes-of-design-1084)); E7's call of a function whose body lies in a unit the change does not select,
which gives no row, decided or not ([below](#the-code-of-package-1149)), and W7's way to a member through such a
function, which gives no row either ([below](#the-code-of-package-1437)). A package's run reads the units whose source changed and those that include a
changed header, not the units that call a changed function: a timer made in a unit neither of these for an object
whose class lies in a changed unit (the maker's call in the unchanged unit, the callee's body that arms the timer in
the changed one) gives R3 no row there; the whole tree's run of the integration batch, which the merge runs, lists it
(DESIGN 1084: which units call a changed function only reading every unit tells, so no cheaper selection finds them).
A unit without `SGCL_SIMULATION` that includes a changed header but that the build never compiled, outside the
modules of the header, is not read (a unit of the variant is found by its `#include` lines,
[above](#the-variant-of-the-simulation)). A run of the whole tree with `--memo` gives all of these at the cost of the units whose
inputs changed ([below](#the-whole-tree-with-the-units-outputs-kept)).

The target `rules_lint_changed` (not part of `all`) runs `--changed` against `git merge-base HEAD
conservative-stack`, the point the branch left `conservative-stack`, with the build directory it is built in as
`--build`, from the root of the tree. Without LLVM the driver says so and exits with 77, and the target fails: Ninja
passes the 77 on, and the build log holds the driver's message. The run changes nothing in the tree or the build
directory, but for the line Ninja adds to `.ninja_log` for every target it runs. Its times on this tree, before the
library had a precompiled header (Apple M2 Ultra, under the load of other builds):

| Change | Units read | Time |
|---|---|---|
| One source, `src/core/string.cpp` | 1 | 4 s at a load of 22, 7 s at 44 (the configure 3–6 s of it) |
| One core header, `sgcl/core/deque.h`, by a `.d` for every unit (made by the preprocessor, as a full build leaves them) | 879 (14 of the library, 865 of the tests) | about 450 s at `-j 8`, load 22–39 (finding the units: 1.3 s) |
| The same header by Ninja's log of a build of the library alone, the tests by module | 99 (14, 85) | 28 s at `-j 24`, load 42 (finding the units: 0.2 s) |
| The same header by module alone (no dependency information) | 105 (20, 85) | 42 s at `-j 8`, load 39–45 (finding the units: 0.2 s) |

A header that most units include costs nearly what the whole tree costs: `deque.h` reaches the tests through
`sgcl/core/core.h`.

## The whole tree with the units' outputs kept

```sh
python3 tools/rules_lint.py -j 12 --memo DIR --memo-verify 16
```

`--memo DIR` keeps every unit's output in `DIR` under a key of everything the unit's run reads: the tool's binary,
the unit's command, the SDK and the compiler, and every file the unit's `#include` lines can reach, by the hash of its
content ([the memo of a unit's output](unit_memo.md), DESIGN 1341). A unit whose key holds an output is not run: its
stored output is read as the tool's. The driver then joins every unit's output as a run without the memo joins it,
the baseline and the marks read whole, so the run's result is that run's: the R3 rows joined across units, H4 and H5,
the marks left without a finding and the baseline entries nothing matches included, which a run of `--changed` cannot
give ([above](#the-units-a-change-touches)).

A unit's output is the same on every run: the tool prints some of its lines in the order of sets of the syntax tree's
pointers, which differs from run to run, so the driver keeps each unit's lines sorted, with the memo and without it,
and reads the units' outputs in the order of the units, whichever finished first; the writers an X3 row names are
sorted by name, and the records G6 reads as held by a managed type are every record within ten levels of one, whatever
the order the walk meets them in. The same holds for the walks that W2 and D3 bound in depth, where each function or
record keeps the least depth any start reaches it at. A value a row names (W4's and W5's wake, E4's and E5's throw,
D3's managed holder) is the least by name of those it reaches. Each of these was decided by the order of the syntax
tree's addresses before DESIGN 1341. The tool's other sets and maps keyed by its pointers only test membership, take
a union or a least fixpoint, or order the rows, which the driver sorts. A compile database entry's `command` is read
as a shell reads it, so `-DSGCL_TEST_MODULE_HEADER="<sgcl/core.h>"` names the umbrella header that the tests'
`types.h` includes. `--memo-verify N` runs N units the
memo answered again and compares their outputs; a difference drops the memo and exits 2. `--memo` is a run of the
whole tree: it is refused beside `--changed`, `--only` and `--units`. The compile database is configured afresh in
`DIR/cdb` on every run, as a run without the memo configures a new directory, so that no setting of an earlier run
stays in it and the units' commands, which the key holds, keep their paths.

Over the tree at 20f26ebfb (2017 units), under the load of other agents' builds: a run without the memo took 533 s at
`-j 12` (load 41 to 49), a run with an empty memo 435 s (load 43 to 59), and a run with the full memo 31 s (load 39 to
43): the configure 9 s, the keys 4.2 s, the parse of every unit's output 5.0 s, the join 2.5 s and the 16 units of
the verification. The memo of the whole tree takes about 30 MB, and `DIR/cdb` about 48 MB.

## The plugin in the agents' builds

```sh
cmake --preset agent-release                      # SGCL_RULES_LINT_PLUGIN=ON under tools/brew_clang.cmake
cmake --preset agent-release -DSGCL_RULES_LINT_PLUGIN=OFF
```

The same source, built by `tools/rules_lint/build.sh --plugin` as a shared library, loads into the compiler with
`-fplugin=` and runs the same visitor after the main action of every compile, so the object is still produced. It
reports what the tool reports for that unit, as diagnostics of the compile, at the finding's line, one per code,
file and line as the driver merges them:

- a new gate finding is an error, `error: rules-lint B1 a run-time length given to memcpy, memset or memmove:
  memmove`: the compile fails and leaves no object, as it does on an error of the language;
- a finding the baseline holds or a mark covers is a warning, `warning: rules-lint V1 … [baselined]: …`, printed
  when it lies in a source of the unit (the unit's own file, or a `.cpp` a unity unit includes) and withheld when
  it lies in a header, which every unit including the header would otherwise print (the warnings of the frozen
  findings of `sgcl/core/string.h` in every unit of the tree); the argument `all-warnings` prints them all;
- a mark without a reason is an error at the mark's line, `error: a rules-lint mark without a reason`;
- the information codes are remarks, `remark: rules-lint P1 …`, only with the argument `info`; V8, V9 and V10 are the
  unit's own answer, given only where the unit holds the function's body, which the driver's join across units may
  turn the other way ([below](#text-elements-and-bytes-parameters)); K2 to S4, V12, P4, K5, S5, R4, V13, X3, G3, G4,
  T3, E7, G6, T4, M3, M4, M5, T5 and W7 print their detail, as the driver's text does, their answer being in the driver's `--json` alone
  ([below](#the-codes-of-the-escape-probe)), and so do the gate codes V11 and R3 as errors and warnings, but an undecided row of R3, a remark; H4 and H5
  give nothing ([below](#the-codes-of-design-1052)), nor does R3 for a call of a function whose body lies in another
  unit, nor V12 an undecided row from a unit without the function's body ([below](#the-codes-of-design-1076)), nor X3
  a field beside a written one, nor G4 a parameter no call of the unit gives ([below](#the-codes-of-design-1084)),
  nor E7 a call of a function of another unit, which the driver decides from the summaries of every unit: the plugin
  gives E7's throws past the handlers alone ([below](#the-code-of-package-1149)); nor G6 a store whose records the
  unit neither makes managed nor holds in one of its managed types ([below](#the-code-of-package-1270)), nor W7 a
  call whose way to the member leaves the unit ([below](#the-code-of-package-1437)).

The baseline and the marks are read as the driver reads them: an entry matched by the code, the file relative to
the root and the line's text with its white space collapsed, counted as many times as the file holds it, a row's
owner note in a fourth field no part of it ([below](#the-baseline)); the mark
on the finding's line or on the comment lines directly above it. A unit with an error of the language is not read:
that error is what the compile shows, and the compile that fixes it is read. The compiler's limit on errors
(`-ferror-limit`, 19) does not cut the lint's short. The lint's diagnostics belong to no warning group, and the
compiler's warning flags leave them as they are: a new finding is an error whatever the flags, `-Werror` leaves a
baselined or marked finding a warning and the compile succeeds, and `-w`, which silences the compiler's own warnings,
leaves the lint's warnings and remarks printed. `-Werror` changes what the lint reads, though: it makes an ordinary
warning of the compiler an error, and a unit with an error is not read (the tree's targets make one warning an
error, `-Werror=return-type`, since package 1437, and no other).

What only the whole tree can tell stays with the run of the whole tree, which the merge runs: a mark with no finding
on its line, a baseline entry that matches nothing any more, the managed types P1 and P2 look for across units (the
plugin's P1 and P2 see the types their unit names, as `--changed` does, and in a unit under a precompiled header the
plugin compiled also those the header's code names, whether the unit includes that code or not;
[below](#under-a-precompiled-header)), the answers of V8, V9 and V10, of K2 to S4
and of P4, R3, K5 and V12 joined across units, R3's call of a function whose body lies in another unit, H4 and H5,
X3's field beside a written one, G4's parameter given in another unit, E7's call of a function of another unit and
G6's store of a state another unit makes managed, W7's way to a member through a function of another unit, and the
units a build never compiles (a
build of a package compiles the library and its own tests; a changed header of core reaches the tests of every module
only in the gate, or through `--changed`).

The plugin's arguments come as `-fplugin-arg-sgcl_rules_lint-<name>[=<value>]`: `root=<tree>` (required; the
reported paths are relative to it), `dirs=`, `placement-dirs=` and `public-dir=` (the tool's defaults),
`baseline=<file>` (none: every gate finding is new), `info`, `all-warnings`, `all-details` (every detail of a row,
where a row otherwise shows its first three and `(+N more)`) and `show-walk` (a remark at the unit's first line
naming the walk the unit took and why,
`remark: rules-lint walk: the unit's own (the header's declarations are its compile's)` or
`remark: rules-lint walk: whole (no precompiled header)`, [below](#under-a-precompiled-header)); the last two serve
the lint's tests and proofs, and the build passes neither. An unknown argument, a missing root or an
unreadable baseline fails the compile with a message. A root or a source named relative to the compile's
directory is resolved against that directory.

The CMake option `SGCL_RULES_LINT_PLUGIN` puts it in. Its default is on under `tools/brew_clang.cmake` when sgcl is
the top-level project and off otherwise; the `agent-*` presets set it on, the `apple-*` presets off: the plugin is
built against Homebrew's LLVM and loads only into that LLVM's clang, 23.1.2 today ([the presets](README.md#building-with-the-toolchain-file-and-the-presets)). A configure with the option on
checks, in this order:

- under the toolchain file, Homebrew's clang: without it `tools/brew_clang.cmake` stops the configure before the
  option is read, `tools/brew_clang.cmake: no /opt/homebrew/opt/llvm/bin/clang++ (brew install llvm; DESIGN 748)`;
- the compiler: one other than `<LLVM>/bin/clang++` (the prefix in `LLVM=`, Homebrew's without it; also an `LLVM=`
  with no clang in it) fails it, with the way out, `-DSGCL_RULES_LINT_PLUGIN=OFF`:
  `SGCL_RULES_LINT_PLUGIN: the rules lint plugin loads only into the clang it is built with, <LLVM>/bin/clang++ …; this build's compiler is …`;
- the plugin, built through `tools/rules_lint/build.sh --plugin` (a second configure finds it built): an LLVM whose
  clang is the build's but which lacks `llvm-config` or `libclang-cpp` fails it with the message of the lint's
  test and the way out,
  `rules_lint: no LLVM with LibTooling and libclang-cpp at <LLVM> (brew install llvm, or LLVM=<prefix>); SGCL_RULES_LINT_PLUGIN=OFF builds without the plugin`,
  and a plugin that does not compile fails it with the compiler's output.

It then adds `-fplugin=<the plugin>`, `root=` the tree and `baseline=tools/rules_lint_baseline.txt` to the compile of
the library and its variants and of every program and object of `tests/`, so the plugin reads the baseline itself in
every compile; the benchmarks and googletest compile without it. The library's variants (the portable, log-level,
diagnostics, time-zone data and shared-engine builds) are a difference from the gate, which reads the plain library
alone: a finding that only a variant's macros give fails an agent's build while `--update-baseline` never writes it
(none does today). A change of `tools/rules_lint/rules_lint.cpp`, of `baseline.h` or of `build.sh`, or the plugin gone
from `$TMPDIR/sgcl-rules-lint/`, configures the tree again on the next build, which builds the plugin anew; after a
change of one of the three files its name, which carries the hash of all three and of the LLVM version, is new, so every unit is compiled again with
it ([what it does not cover](#what-it-does-not-cover)). An edit of the baseline alone compiles nothing again, since
no step of the build depends on it: a unit is matched against it when it is compiled for another reason.

What it costs a unit compiled without a precompiled header (Apple M2 Ultra, Homebrew clang 23.1.2, `-c -O3`, ABAB,
two runs a side, under the load of other builds):

| Unit | Without | With the plugin | Load |
|---|---|---|---|
| `src/core/string.cpp` (small) | 0.56 / 0.56 s | 0.58 / 0.57 s (+1.8 %) | 6 |
| `src/net/http/client.cpp` (large) | 11.29 / 11.16 s | 11.31 / 11.23 s (+0.6 %) | 6–14 |
| `src/txt/format.cpp` (template-heavy) | 0.94 / 0.95 s | 0.95 / 1.00 / 0.97 s (+1.1 %, the CPU time equal) | 14 |

The build of the library and of `tests_core` under `agent-release` from nothing, before the library had a precompiled
header (`-j 12`, ABAB, a load average of 13–27 from other builds): without the plugin 347 and 302 s of wall time for
3835 and 3274 s of CPU, with it 341 and 309 s for 3732 and 3360 s — each pair within 3 % either way, less than the
spread between the two runs of one side, so undecided under that load and in any case a few per cent at most. The
parse is the compile's own, which the tool had to repeat per unit; what the plugin adds is the walk over the syntax
tree.

A unit compiled with a precompiled header that the plugin compiled walks what the unit adds to the header, and the
header's own compile walks what the header holds, once a target ([below](#under-a-precompiled-header)).

The lines a build prints for a unit of the real tree (`src/encoding/detail/xsd_validate.cpp`, eleven frozen findings
of its own; the path as the build names it, absolute, written here from the root of the tree), the same findings
`--changed` prints for it:

```text
src/encoding/detail/xsd_validate.cpp:81:30: warning: rules-lint V1 a string_view kept (a field, a capture of a deferred call) [baselined]: field sgcl::encoding::detail::(anonymous namespace)::Attr::ns : std::string_view
src/encoding/detail/xsd_validate.cpp:82:30: warning: rules-lint V1 a string_view kept (a field, a capture of a deferred call) [baselined]: field sgcl::encoding::detail::(anonymous namespace)::Attr::local : std::string_view
...
11 warnings generated.
```

### Under a precompiled header

CMake compiles a target's precompiled header once, before the target's sources, with the target's options (the
library's under `SGCL_LIBRARY_PCH`, the test programs' under `SGCL_TEST_PCH`,
[the precompiled headers](README.md#the-precompiled-headers)), so the plugin runs on that compile too. It walks the
header whole, as it walks any unit, and gives the findings of the places the header holds; and it defines in the
header the macro `__SGCL_RULES_LINT_HEADER__`, a hash of the settings that decide what is reported where (`root`,
`dirs`, `placement-dirs`, `public-dir`). A program compiled with such a header sees the macro, a name reserved to
the implementation, which nothing of the library reads.

A unit compiled with the header walks only its own part (DESIGN 1290) when three things hold:

- every file its compile loaded is a precompiled header, no module file;
- the header carries the macro with the unit's own settings;
- the unit gives no body to a function the header's own code uses: no out-of-line definition of one, no
  instantiation of one (an explicit instantiation included), and no body of a pure virtual function the header
  holds, which the header's code reaches through a virtual call. A check of a held caller reads such a body through
  the call, and the header's compile never saw it. An explicit instantiation of a held template the header's code
  does not use keeps the unit's own walk: the unit walks the instantiation.

Otherwise it walks whole, the header's declarations included, as a unit without a precompiled header does: a header
the plugin did not compile, or compiled with other settings, holds declarations the lint did not read as this compile
reads them. `show-walk` names the walk and its reason: `whole (no precompiled header)`,
`whole (a module file <path>)`, `whole (the header has no mark of the plugin)`,
`whole (the header's mark has other settings)`, `whole (the unit instantiates <function>, which the header uses)`,
`whole (the unit defines <function>, which the header uses)`,
`whole (the unit defines <function>, a pure virtual function of the header)`, or
`the unit's own (the header's declarations are its compile's)`.

The unit's own part is:

- what it makes of the header: the specializations of the header's templates, and the bodies, default arguments and
  default member initializers it instantiates for the header's declarations;
- its own declarations;
- the header's declarations it completes: the declaration of a function the unit defines, read again for the checks
  of a declaration that read its definition (V5 to V12), and a record a member of which the unit defines or
  instantiates, or one deriving from such a record, for the checks of a record decided after the walk (H1, H3, K3, K4,
  L1, P2).

What a code decides from a set it gathers across the unit reads the header's part with the unit's:

- the managed types (P1, P2, T2) and the records the collector sweeps (D3, V3) start with the arguments of the
  header's specializations of `make_tracked`, `tracked_ptr`, `unique_ptr` and `weak_ptr`. The header holds every
  header it includes, also those the unit does not include, so P1 may see more managed types than the unit's plain
  compile does (one remark over the library's units); G6's states start with the same records, so a store the unit
  grows in a record a state of the header holds is the unit's row;
- the header's functions the unit's calls reach, and those they reach, are read as a body is read (E4, E5, E7, R4, W2,
  W4, W5, G2, R3, G4);
- a place of the header such a set decides is read again where the unit's set holds more than the header's: P1 at a
  field and P2 at a record whose target the unit makes managed, D3 at the destructor of a record the unit makes
  managed, V3 in a coroutine whose local addresses one, M1 at the states of the header's public handles, X3 at a state
  of `src/` with the unit's writers, and G6 at a store of the header that only the unit's states keep, grown in a
  function of the header the unit does not call (the header's compile gives the rows its own states keep), and M5
  at an array of the header or the unit whose holder one makes and the other grows: the records the header's
  `make_tracked` calls make join the unit's holders, and the header's functions the unit did not read are read for
  their growths, so a row names every body that grows or shrinks its array, as the plain compile's does;
- T5 reads a lambda's body with the function around it, never as a body of its own, so a lambda of the collector the
  unit reaches as a held function gives no second row.

The baseline and the marks match a row by the text of its line wherever the row is given, so a frozen or marked
finding of a held header keeps its state in the header's compile. That compile prints the held headers' findings
once a target, where every unit under the header printed them before: a new one fails it, and the target's units,
which need the header, do not compile until the finding is fixed, marked or baselined; its warnings are withheld as a
header's are (`all-warnings` prints them), its remarks given with `info`.

Over the library's 789 units of the tree before G6 (DESIGN 1290) with an empty baseline, `info`, `all-warnings` and
`all-details`, the plain compiles give
7213 details; the header's compile (178) and the units under it give every one of them, none changed, and 13 more:
12 at lines of held headers that no library unit includes or instantiates (`list.h`, `forward_list.h`, `any.h`,
`thread.h`, and `tracked_ptr.h`'s C1 of a `forward_list<int>`), which the header's compile and the 6 units that walk
whole give, and one P1 remark at `sgcl/immutable/vector.h:273`, of the header's wider set of managed types. 781 units
take their own walk, 6 walk whole for a definition of a function the header uses, and 2 compile without the header.
The plain walk is the one it was: on the 789 units compiled without the header the plugin before DESIGN 1290 and the
plugin after it print the same output, byte for byte. The library's build with the tree's baseline prints the same
302 warnings, and no error, with the header and without it. Where the header's compile decides a place of its own
without the bodies a unit gives (a held constructor's V10, a held coroutine's H3), it
gives rows that the plain compile of that unit does not; they stood in every unit's output since the library took its
precompiled header (DESIGN 1285), and now stand once.

The precompiled header begins with `#pragma clang system_header`, as CMake writes it, which makes every file it
includes a system header of the compile: under the library's, `<sgcl/core.h>` and the headers it includes, as under
the test programs'. The walks that follow an argument into the function it is given to (those of the text, elements
and bytes parameters, [below](#text-elements-and-bytes-parameters), the gate code V11 among them) and the test whether
a function runs a callable it is given during the call read a function of std or of a system header by its name and a
function of the tree by its body, and the plugin counts a file as a system header there only where the compile's
include path makes it one: the longest include directory holding it is a system one (`-isystem`, the SDK's, the
compiler's), not the tree's root nor a user directory (`-I`, `-iquote`). So the tree's functions are read by their
bodies with the precompiled header as without it (DESIGN 1285; before it, a V11 kept through `string::concat` was
lost in the agents' builds).

What the walk costs, read from the compilers' CPU time, user (DESIGN 1290): the build's own commands, `-c -O3`, 12 at
a time, on an Apple M2 Ultra under the load of other agents' builds, each round with the load average over it; a
round above a load of 100 is kept and marked. The wall time, which moved up to three times between rounds of one
variant under that load, decides nothing (DESIGN 1299). The plugin timed walking the header once was built from its source
before an edit of that source's comments alone, so it differs from the plugin the tree builds only in comments. The library,
its header's compile (about 1.5 s) and its 789 units:

| The library | Rounds | Mean |
|---|---|---|
| Without the plugin | 1315.0 s (load 77–88), 1301.6 s (load 515–338, above 100), 1313.6 s (load 85–70), 1272.6 s (load 67–55) | 1301 s |
| The plugin walking the header in every unit, before DESIGN 1290 | 1723.5 s (load 88–126, above 100), 1565.5 s (load 338–110, above 100), 1632.7 s (load 70–52), 1675.4 s (load 55–102, above 100) | 1649 s |
| The plugin walking it once | 1518.9 s (load 126–515, above 100), 1334.6 s (load 110–53, above 100), 1455.4 s (load 52–67) | 1436 s |

The plugin's share of the library's CPU falls from about 348 s to about 135 s, from 27 % to 10 % above the compile
without it. `tests_core`, 88 units under a precompiled header of its own (core and googletest), at a load of 52–34:

| `tests_core` | User | System |
|---|---|---|
| Without the plugin | 110.0 and 112.1 s | 4.3 and 4.5 s |
| The plugin walking the header in every unit | 152.2 and 152.7 s | 10.5 and 10.5 s |
| The plugin walking it once | 121.0 and 121.7 s | 8.1 and 8.2 s |

There the plugin's share falls from 41 s to 10 s. A wider header, one per module holding the headers 8 % of the
module's units include (16 headers, the library's 789 units, 4 of which compile under it in no variant; built outside
the tree, DESIGN 1285), at a load of 32–87: without the plugin 973.1 and 990.2 s, the plugin walking the header in
every unit 1639.7 and 1506.6 s, walking it once 1281.8 and 1180.3 s.

## The codes

Every code but W1, W3, K2, X3 and G3 is looked for in `sgcl/` and `src/`; the codes of placement, C1–C6, and D3, V4
and W6 also in `tests/`, W1 and W3, codes of the tests, only there, K2 and X3 only in `src/`, G3 only in
`src/net/`, and G6 only at the fields of `sgcl/` and `src/` of net, encoding, codec, compress, txt, office and io,
whatever body of `sgcl/` or `src/` grows them; H4 and H5 stand at the classes of `sgcl/` and read the units of
`tests/` for what they hold of them. A finding inside a macro is reported where the macro is used, and one inside a
template of `std` where the code of the tree instantiated it.

| Code | What fails the run |
|---|---|
| C1 | A tracked word in a container or an owner of `std`: unmanaged memory (a `std::unique_ptr` too, with any deleter but the one of `sgcl::unique_ptr`); read through a pack's elements and a class's bases too, and not where `tools/lint_shared_ptr.py` allows a `std::shared_ptr` ([the roads of package 1459](#the-roads-of-package-1459)) |
| C2 | A tracked word in static or `thread_local` storage |
| C3 | A tracked word in memory from `new` |
| C4 | A tracked word handed to a callable owner of `std`: `std::function`, `std::thread`, `std::async`, `std::bind`, `std::packaged_task`, a container of `std` holding them; in a braced list too (the designated initializers of a fields struct, an aggregate, a `std::initializer_list`) |
| C5 | A tracked word in an exception object |
| C6 | A tracked word sharing storage with data: a `union`, `std::variant`, also a `std::variant` a template's argument, a pack, a base or an array holds by value ([the roads of package 1459](#the-roads-of-package-1459)) |
| B1 | A length known only at run time given to `memcpy`, `memset` or `memmove` |
| B2 | A C++ object that is not trivially copyable copied or filled as bytes, by the C library or by the library's own byte copy, move and fill |
| A1 | `stable_sort`, `stable_partition` or `inplace_merge` of `std` (and of `std::ranges`) over elements that hold a tracked word |
| D1 | A destructor declared as one that may throw, `noexcept(false)` |
| D2 | A `throw` in the body of a destructor outside a `try` block; also one in a handler, in a lambda the destructor calls at once, and in the `try` block of a function-try-block whose handler ends without a `return` ([the roads of package 1459](#the-roads-of-package-1459)) |
| S1 | A type of `std` written in a public signature: a parameter, a result or a field of a public declaration in a header under `sgcl/` outside `detail/`, in no class named as a detail type (PascalCase) and with no name beginning with `_` |
| S3 | A piece of a string, a public `trim*` or `substr`, returned as a `string` |
| X1 | `std::bad_alloc`, or a type derived from it, thrown |
| V1 | A `string_view` kept (RULES 4, "Text in"; 3.5): a field whose type is or holds a `std::basic_string_view` (an `optional`, a `pair`, a container of views, a struct with one), or a variable of such a type captured by a lambda handed to a call that runs later, the calls T1 lists (a lambda named first, an object with `operator()` and a bind call too: [the roads of package 1459](#the-roads-of-package-1459)) |
| K1 | A secret in a form nobody zeroes: a public field, parameter or result, or a parameter of a hook (the function type written in a field or a parameter — `function<…>`, `std::function`, a function pointer, through an alias — and its result too when the field or parameter holding it is named as a secret), named as a secret — `password`, `passwd`, `passphrase`, `secret`, `secret_key`, `client_secret`, `api_key`, `hmac_key`, `nkey_seed`, `access_token`, `refresh_token`, `oauth_token`, `auth_token`, `session_token`, `pin`, `token`, the plurals `secrets` and `passwords`, and every name ending in `_password`; the vocabulary is in the tool's source, a judgement, and a name outside it is the reviewer's — whose type is a `string` or a `std::string`, a `string_view` as a field or a result, an `optional` of one of them, a `vector` of bytes or of such strings, or an `array` of bytes or of characters (`char`, `signed char`, `char8_t`; [the roads of package 1459](#the-roads-of-package-1459)). A `string_view` parameter is the read form at the point of use and no finding; the forms that zero themselves, `crypto::secret<N>`, `secret_bytes` and `secret_text`, are what a secret takes instead; a non-secret that shares a name (a page token of a listing, a lock token, a challenge token, a signed token verified) carries the mark; the sites of the day the code came are in the baseline, each leaving with the package that migrates it (RULES 3.17, DESIGN 761) |
| W1 | In the tests alone, a check of what a collection freed or kept after a collection not waited for (RULES pitfall 33, DESIGN 848): a call of `collector::force_collect()` or `force_collect(false)`, which only wakes the collector and returns, followed in the same function, before a waited collection, by `lock()` or `expired()` of sgcl's `weak_ptr` or by a comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`, `<=>`, and the comparisons of `EXPECT_EQ` and its kin) one of whose operands reads a variable or a field named as a live count: a word of its name, split at `_` and where a lower-case letter meets an upper-case one, is `alive`, `live`, `destroyed`, `destructed`, `destructor`, `destructors`, `dtor`, `dtors`, `freed` or `collected` (the vocabulary is in the tool's source, a judgement). The function is read with the lambdas in its body, in the order of the source: a worker thread's call is followed by what the function does after the join. A waited collection ends the watch: `force_collect(true)`, a query of the collector that runs a full cycle and waits for it (`get_live_object_count`, `get_live_objects`, `get_type_statistics`, `get_retained`, `get_referrers`, `get_path_to_root`, `explain`, `heap_snapshot`, `write_heap_snapshot`), or a call of a function or a member function outside the namespaces `sgcl` and `std` that the unit defines and whose body makes one, directly or through at most three further calls of such functions, in any order of the unit's definitions (a test's `settle()`, a fixture's `f.settle()`, `settle()` through `this` in a `TEST_F` body). The finding stands at the call, each call reported once, at its first check |
| D3 | A destructor the collector runs that reads, copies or erases a member (RULES 3.8): in the body of a user-written destructor of a class a unit names as the `T` of `make_tracked`, `tracked_ptr`, `unique_ptr` or `weak_ptr` (an array's element too), or of a class such an object holds by value at any depth (a field, a base, an `optional`'s value, an array's elements), a `tracked_ptr` member (`m`, `m.a`, `m[i]`) read other than through `if_alive()`, `get()`, `get_plain()` (the containers' `get()` without the atomic load), `operator bool`, a comparison, `reset()` with no argument or an explicit destructor call (`m.~tracked_ptr()`, an element ended in place in a union); a copy or a move of a member that holds a tracked word (a `tracked_ptr`, a `box_ptr`, a `weak_ptr`, a handle, a `string`, a struct of them) into a local, an argument by value or a capture, an assignment from it, and an assignment of a value other than null into it; `erase`, `erase_if`, `pop`, `pop_front`, `pop_back`, `extract`, `splice`, `merge`, `remove`, `remove_if` or `unique` on a member container of the library, and sgcl's free `erase` and `erase_if` of one. A member passed by const reference, a handle's methods used in place and a container cleared are the rule's own forms and give nothing. The engine's files are left out. The body is followed into a method of the unit the destructor calls on its own object, a lambda it calls at once, a local reference to a member and an element of a member container ([the roads of package 1459](#the-roads-of-package-1459)) |
| W2 | A blocking call outside a park (RULES 3.15a): of `std`, the wait of an atomic, an `atomic_flag` or an `atomic_ref` (the free `atomic_wait` forms too), the waits of a condition variable, a semaphore, a latch and a barrier, a future's `wait`, `wait_for`, `wait_until` and `get`, `this_thread::sleep_for` and `sleep_until`; of the system, `kevent`, `epoll_wait`, `poll`, `select` and their variants, `sleep`, `usleep`, `nanosleep`, `clock_nanosleep`, the waits for a child, `sigwait`, `sigsuspend`, `pause`, the user and group lookups, `getaddrinfo`, `getnameinfo` and `gethostbyname`. Not blocking: a `kevent` with no event to receive (a registration), a `kevent`, `poll` or `epoll_wait` with a timeout of 0 (a constant, or `&zero` of a constant whose initializer is all zeros), a wait for a child with `WNOHANG` among constant options, a `waitpid` or `wait4` whose options a caller sets. Parked, and not listed: what the lambda handed to `detail::parked` or `detail::park_call` calls, a function whose address a park is given, what those call, at most three calls deep, and a lambda handed to a function that parks it (a lambda's body is its call operator's). The engine's files and `sgcl/core/detail/park.h` are left out |
| V2 | A `span` kept (RULES 4, "Bytes and elements in"; DESIGN 712): a field whose type is or holds a `std::span`, read as V1 reads a view (an `optional`, a `pair`, an array, a container of spans, a struct with one; `sgcl::span` is the same type), or a variable of such a type captured by a lambda handed to a call that runs later, the calls T1 lists (a lambda named first, an object with `operator()` and a bind call too: [the roads of package 1459](#the-roads-of-package-1459)) |
| V3 | A view or a raw pointer alive across a `co_await` (RULES 3.5, pitfalls 1, 22, 31): in a coroutine of `sgcl/` or `src/` (a lambda whose body is a coroutine is one of its own, read on its own graph wherever it stands: in a function's body or a constructor's initializers, in a generic lambda's instantiated body, in the initializer of a variable outside any function (of a namespace, a static member), in a default member initializer; a generic lambda's in each instantiation of its call operator; a function's body is read without the bodies of the lambdas it makes, so each lambda answers for its own `co_await`s), a local whose type is or holds a `string_view` or a `span`, or a raw pointer into managed memory (to a type a unit makes managed, or made by `get()`, `data()`, `begin()` or `end()` of a class of the library), used where a path of the coroutine's control-flow graph (clang's, every expression in the order it is evaluated) leads from a `co_await` or a `co_yield` without declaring the variable again: the rest of its block, a branch after it, a loop's back edge (a variable declared inside the loop is a new one in each turn), a handler of a `try` whose body the path enters. A path that returns, breaks out of the loop or takes the other branch of an `if` or a `?:` first leads to no use, and a use inside the awaited expression runs before the suspension and is none. Not listed: a local whose initializer is reached from the frame's own value — a local that is neither a reference, a pointer nor a view, or a parameter by value; through `.`, and through `->` and `*` of what the frame owns (a pointer to a local, an `optional`, a `unique_ptr`; never the shared object of a `tracked_ptr`, a `box_ptr`, a `root_ptr` or a `std::shared_ptr`, whether it is reached by `->`, by `*` or by `get()`: `keep->text`, `keep.get()->text` and the text of a pointer `get()` gave are listed), a method, an element, pointer arithmetic, a conversion, both arms of `?:`, the first argument of a call — or from a constant, a literal or nothing (a default-constructed value); and a reference or a pointer to the very object a `tracked_ptr` or a handle of the frame holds (`*keep`, `keep.get()`, `*h._s`, `*impl(h)`). Inside a lambda coroutine a capture reads as the variable it captures — by value the closure's copy, which a spawn of the uncalled lambda keeps (RULES pitfall 26), by reference the enclosing frame's variable — and a parameter as a function's: a view or a pointer parameter by value is the caller's loan, and a local made from it is not listed. Listed too: a parameter that is or holds a view, by value or by reference, of a public coroutine (public as for S1): the frame keeps the caller's view past the call |
| T2 | A job for another thread that does not hold what it touches (RULES 3.9): a lambda given to `spawn_blocking`, `go_blocking`, async's `go` or `spawn` of a callable, or the constructor of `sgcl::thread`, that captures by value a raw `this`, a variable that is or holds a `string_view` or a `span`, a raw buffer (a pointer to bytes, characters, numbers or `void`) or a pointer to a record that holds a tracked word or that a unit makes managed. A pointer to a plain record its owner keeps (RULES 3.2) and a function pointer are not listed; a capture by reference is T1's, and a `std::thread` C4's. The job may also be a lambda named first, an object with `operator()` or a bind call ([the roads of package 1459](#the-roads-of-package-1459)) |
| G2 | A recursion in a parser, a decoder or a writer (RULES 5, "Small stack"): in `sgcl/` or `src/` of encoding, codec, compress, net, txt and office, a function that calls itself, directly or through one other function of the unit (a lambda the function makes counts as one it calls), listed at the call. The detail names a depth counter that the function, or the other function of the cycle, compares, when it has one: a variable or a member whose name holds `depth`, `level` or `nest`, read in a comparison (`(a depth bound read: depth)`). A recursion that counts its levels in a `detail::DepthGuard`, in either function of the cycle, is the rule's net and is not listed; one whose depth no input chooses carries a mark. A function template's specializations are different functions |
| I1 | A lower module including a higher one (RULES 4, "Placement"): an `#include`, in a file of `sgcl/<m>/` or `src/<m>/` or in the umbrella `sgcl/<m>.h`, of a file of the tree that belongs to a module higher in the order core; async, io and txt; time; math; encoding; hash; crypto; compress; office; codec and net; and ui, which nothing includes. A module outside the order (concurrent, immutable, sim, slog) is neither checked nor counted, nor is `sgcl/sgcl.h`, which is every module's |
| A2 | A `tracked_ptr` parameter in the wrong form (RULES 4, "Parameters"): a public function (public as for S1) that is no coroutine and returns no coroutine type, taking `tracked_ptr<T>` by value (as written, through an alias too, and as a template writes it), and a public coroutine taking a `tracked_ptr` or a type that holds a tracked word by reference, const or not. A function that returns a coroutine type (a type with a `promise_type`: a task, a generator) is the coroutine form or the plain entry that hands the pointer on to it. The rule's exceptions are left out: `atomic`, `atomic_ref`, the headers `sgcl/core/atomic*.h` and the engine's files. A signature is read in its template as written, as S1 reads it |
| E4 | A throw in a `noexcept` function (RULES 4, "noexcept"; 5, "Exceptions"): in a function of `sgcl/` or `src/` outside the engine whose exception specification, as clang resolved it, cannot throw (`noexcept`, `throw()`, `noexcept(true)`, a `noexcept(expr)` that is true, in a template per instantiation; a destructor written in the source for the calls it makes, its own throw being D2's; not a coroutine, whose exceptions go to its promise; [the roads of package 1459](#the-roads-of-package-1459)), outside a `try` block and the body of a lambda (a function of its own), a `throw`, a call of `std::rethrow_exception` (DESIGN 1130: a walk's rethrow of the first error it kept), or a call of a library function that throws: one whose body, outside a `try`, holds a throw or such a call, followed through the calls of the unit; a `throw;` in a handler lets out what its `try` block throws. What the calls follow leaves out a broken precondition — `std::logic_error` and what derives from it, `bad_expected_access`, `bad_optional_access`, `bad_variant_access`, `bad_function_call`, `bad_any_cast`: the caller's to keep, as it keeps the narrow contracts of `std` — and a `consteval` function. A callee declared `noexcept` that throws is listed in its own body, not at the call. A rethrow in the statements of a block after a local of type `QuietWakes` (async's detail, which makes every wake in its scope quiet) is a wake walk's and is never thrown: neither listed nor followed (DESIGN 1130). A site inside a `try` block, whatever its handlers catch, and a call of a function whose body lies in another unit are E7's, information ([below](#the-code-of-package-1149)) |
| W4 | A wake that may start the workers in a `noexcept` function or a destructor (async's rule 5; DESIGN 1119, 1130; a gate code by the prompt of package 1130): a wake may start the scheduler's workers, and a start the system refuses is `std::system_error` to the waker, which in a `noexcept` function or a destructor ends the program. In a body of `sgcl/` or `src/` outside the engine, read: a function whose resolved exception specification cannot throw (as E4 reads it; a constructor too, by the road of package 1459, where a wake on a part the constructor makes is none while the constructor has not named that part before the wake's statement: package 1467), no coroutine (whose exceptions go to its promise) and not implicit or defaulted, and a destructor written in the source. Listed, at the call, outside a `try` block and outside a `QuietWakes` scope (the statements of a block after a local of type `QuietWakes`, and what they nest): a call of a named wake, a function of `sgcl::async` (its detail included) that is not `noexcept`, named `close`, `close_ready`, `try_send`, `send`, `set`, `release`, `unlock`, `unlock_shared`, `notify_one`, `notify_all`, `set_value`, `set_exception`, `fail`, `done`, `cancel_waits`, `interrupt`, `fire`, `flush`, `enqueue`, `enqueue_on_workers` or `request_stop` and returning `void` or `bool` (a channel's `send` returning an operation wakes nobody until it is carried out), a delay queue's `insert`, the free `spawn`, `go` and `enqueue` of async (`enqueue<true>` and `enqueue_on_workers<true>` are the quiet forms and none); and a call of a library function not declared `noexcept` whose body wakes so, followed through the calls of the unit (a coroutine's call makes its task and wakes nothing; a `noexcept` callee is listed in its own body). A lambda's body is a function of its own, and a lambda called in the function (a named one, or one invoked in place) is followed into its body as a callee is; a lambda declared `noexcept` that is no coroutine is read as a `noexcept` function of its own where its expression stands, in a body or an initializer of `sgcl/` or `src/` outside the engine's files, whoever runs it (a body that calls it, a thread, an algorithm of `std`, a `std::function` or `sgcl::function`, a pointer it is stored behind, or nobody): its wakes are listed at the wake in its body, never at a call, one row however many ways the lambda is reached (DESIGN 1149); a lambda not declared `noexcept` is read only where a body the tool reads calls it; an unevaluated operand and the branch an `if constexpr` drops are not read. The detail names the function, `(noexcept)` or `(a destructor)`, and the wake, directly or `which wakes through` it. The fix: a `QuietWakes` scope where no caller can answer (the woken task is queued for the workers' next start), a `catch`, or the `noexcept` dropped where the caller can and should see the error |
| W5 | A wake in a loop, which a throw at one wake leaves unfinished (DESIGN 1119, 1130; information): a call W4 lists, in the body of a loop (a `for`'s condition, increment and body, a range-`for`'s body, a `while` and a `do`), in a function of `sgcl/` or `src/` outside the engine that W4 does not read, or reads only by a road of package 1459 (a `noexcept` constructor, a computed `noexcept`: read by both, as before the road), and that is no coroutine: a walk of wakes whose first refused start leaves the later waiters never woken, unless the walk finishes and rethrows the first error after (DESIGN 1119's form, `async::detail::WakeWalk` in `src/async/wake_walk.h`) or wakes quietly. A coroutine is left out: a task runs on a worker, where a wake starts no thread (the scheduler is marked stopped only after it has joined every worker). The finding stands at the call. A walk through `WakeWalk` is not listed: each wake stands in a lambda, a function of its own whose body is no loop |
| F1 | A word into an object locked from a weak pointer, in the frame across a `co_await` (RULES 3.5, DESIGN 938): a coroutine that holds its object by a `weak_ptr` and locks it at each wake keeps, in a build without optimization, every local of its body in its frame after the local's scope has ended, and a word there into the object keeps the object alive while the coroutine waits, so every later `lock()` succeeds and the object is never collected. In a coroutine of `sgcl/` or `src/` (a lambda whose body is a coroutine too), a holder is a local initialized or assigned from `lock()` of an sgcl `weak_ptr`; listed is a local made from it — its initializer reads the holder or such a local, followed to a fixed point, the hidden `__range`, `__begin` and `__end` of a range-for and its loop variable included — whose type is a reference, a raw pointer, a view (as V3 reads one), an iterator (a class whose name holds `iterator`) or a lock guard (`lock_guard`, `unique_lock`, `scoped_lock`, `shared_lock`), when a path of the coroutine's control-flow graph leads from its declaration to a `co_await` or a `co_yield` outside the holder's hold: before the holder's declaration or past the end of its scope, and anywhere for a holder that is assigned rather than initialized. A holder whose own type is one of those kinds (`auto& x = weak.lock()->m`, `T* raw = weak.lock().get()`, `std::lock_guard g(weak.lock()->lock)`) is listed itself, with no hold: the `tracked_ptr` that `lock()` made is a temporary, ended with its statement, and the word stays in the frame (in an optimized build it dangles); a reference to that `tracked_ptr` itself (`const auto& p = weak.lock()`) extends its life to the reference's and is a holder as a `tracked_ptr` local is. A body clang builds no graph of is read in the order of the source. Not listed, the shapes that fix it: the locked work in a plain `SGCL_NOINLINE` function, whose frame lies on the stack only while it runs (`do { co_await async::after(period); } while (tick(weak));`), a child task that locks the object and ends with its round (`while (co_await round(weak))`), and `tracked_ptr` locals alone (a walk by index), which their destructors clear; and every `co_await` inside the holder's hold, where the object is alive by design |
| V4 | A literal `0`, `nullptr` or `NULL` reaching a parameter of type `string_view` (any `std::basic_string_view`; RULES 4, "Literals construct"; DESIGN 962), which takes it and fails when the call runs: the argument of a call, of a constructor or of an operator (`string_view(nullptr)` written out too), and the default of such a parameter, reported where the default is written and not at the calls that take it. Not listed: an argument inside a requires-expression, `sizeof`, `alignof`, `noexcept()`, a `decltype` or a `typeid` whose operand is not evaluated (anything but a glvalue of a polymorphic class), where nothing runs |
| V11 | A `string` by value kept by a constructor V6 does not read (RULES 4, "Text in"; DESIGN 962, 1052; a gate code since DESIGN 1071 point 6, package 1076): V6 reads every public function with a body that is no template and no member of a class template, the constructors among them, an out-of-line one whose body lies in `src/` included; V11 reads a public constructor of a class template and a public constructor template, in each instantiation the units make, by V6's walk over the instantiation's body, the parameter's form as the template writes it: a `string` by value, not a template parameter, that an instantiation keeps is kept text, whose form is `const string&`. A parameter that every instantiation only reads is none (V5's form, which no code reads in a template), nor is a coroutine's parameter. Reported at the parameter as the template writes it. The kinds: `a constructor of a class template`, `a constructor template`; every row is decided |
| R3 | A timer or a ticker that keeps the object that made it (RULES 3.4; DESIGN 1005, 1052, 1076; a gate code since DESIGN 1071 point 6, package 1076), in a body of `sgcl/` or `src/` outside the engine: a timer, ticker or registry entry made for an object holds it by `weak_ptr`, so that a dropped object is collected before the deadline. Read: the object `async::detail::add_timer` keeps (its strong form; `add_weak_timer` is the rule's) and a by-value capture of the callable given to `async::every` or `time::every`, which a ticker keeps until it is stopped. Listed where the kept word is the maker's own: `this` as a `tracked_ptr`, a local made from it, the `lock()` of a `weak_ptr` field of `this`, the handle's word (`_s`, `[*this]` of a class holding a tracked word), or a record the function makes whose field it sets to one of them (`e->pool = self`), decided; a parameter of the method that is a `tracked_ptr` to its own class, decided where a call of the unit passes the object it is called on (`p->put(p, …)`), else undecided. Listed too, at the call, decided: a call that hands the maker's own word, in one of those forms, to a function whose body gives that `tracked_ptr` parameter (of any pointee, `tracked_ptr<void>` among them) to `add_timer`'s keep (`_core.arm(tracked_ptr<void>(self.lock()), now)`, where `arm` arms the timer with its `keep`). Where the unit holds the callee's body it decides the call itself; where the body lies in another unit, the call's row carries the field `via`, `<callee>/<arity>#<index>`, every unit holding such a body prints `{"timer_keep":"<callee>/<arity>#<index>"}`, and the driver keeps the row only where a unit of the run printed its callee; through another unit only the maker's own word is read, not a parameter of its own type. A `weak_ptr` on the way to the word (`weak_ptr<T>(tracked_ptr<T>(this))`) is the rule's keep and none. The kinds: `a timer keeping its maker`, `a ticker keeping its maker`. R3 is a gate code for its decided rows alone (DESIGN 1076): an undecided row, a parameter of the method's own class that no call of the unit shows, is listed as information and never fails a run or a compile. The ticker's callable may also be a lambda named first, an object with `operator()`, a bind call or a lambda handed through an explicit constructor ([the roads of package 1459](#the-roads-of-package-1459)) |

| Code | What is listed, never failing |
|---|---|
| P1 | A raw pointer or reference field to a managed type: a type that some unit names in `make_tracked<T>`, `tracked_ptr<T>` or `unique_ptr<T>` |
| R1 | A root field: `root_ptr`, `unique_ptr`, `box`, `box_ptr`, `frame_ptr`; since package 1506 also a field of a type of `std` that keeps a root ([below](#the-codes-of-package-1506)): an element of a growing container of `std` (`vector`, `deque`, `list`, the maps and sets, the adaptors), a member of such an element, an element of a holder of `std` (`array`, `optional`, `pair`, `tuple`, `variant`; a `std::unique_ptr`'s object is not opened), and a variable of static or thread storage (a static local too) holding a root directly or so, its detail telling a registry (a growing container, of a finite set the library defines only) from a process-lifetime root or a root for the thread's life (its target never reaching back), RULES 3.4 |
| T1 | A lambda that captures `this` or by reference, handed to a call that runs later: a parameter of a type whose name holds `function`, the start of a thread, `on_stop`, `on_set`, `add_channel`, `spawn_blocking`, `make_operation`; also a lambda named first, an object with `operator()` holding a reference or a raw `this`, and a bind call binding one ([the roads of package 1459](#the-roads-of-package-1459)) |
| E1 | An explicit call of a destructor, `std::destroy_at`, `std::destroy` and `std::destroy_n` included |
| S2 | A `const string&` parameter of a public function (public as for S1) |
| U1 | A `tracked_ptr` to an object still in its `unique_ptr` (RULES 3.3, DESIGN 767): in a constructor (its member initializers, the default initializers of the fields, its body, the captures a lambda there initializes, not the lambda's body), a `tracked_ptr` or `weak_ptr` made — alone or as the argument of another constructor, an `io::reader`, a handle, a `function`'s capture — from `this`, from the address of a member of the class or of a base (`&m`, `&m.a`, `&m[i]`, `std::addressof(m)`, `&f()` of a method of `this` returning a reference) or from what a pointer-like member holds (`&*m`, `m.get()`, `&m->a`, where `m` is a raw pointer, an `optional`, a `unique_ptr` or a `box`; the vocabulary is in the tool's source, a judgement), a `root_ptr` set from such a `tracked_ptr` too (RULES 3.4 keeps an object by a root to `this` only once it is shared), and a call of a method of `this` (`f()`, `this->f()`) decided per called method as for the calls through the `unique_ptr`; and a call of a method of `T` through a local `unique_ptr<T>` that `make_tracked<T>` initialized, or its object handed on by reference or pointer (`r->f()`, `(*r).f()`, `f(*r)`, `f(r.get())`, the temporary `make_tracked<T>()->f()` too), before the variable is released — moved (into a `tracked_ptr`, into a field, to a call), returned, `release()`d or `reset()`; a local `unique_ptr` initialized from `std::move` of the variable takes the watch over. A call is decided by the method it calls (package 1467; before it, one binding method anywhere in `T` or a base listed every call): the called method's body, or the body of the function the object is handed to, and what it calls in the unit, followed as E4 follows a body's calls, on the object alone — a method called on the object (`f()`, `p.f()`, an operator of it, a virtual one resolved in `T`, in a constructor in the constructor's class; in the join across units, where the unit holding the body knows only the method's class, a virtual the object's class may override answers `unseen` and the row stays undecided) or on a part of it (`m.f()`, `m->f()` of a `unique_ptr` or `optional` member, `_part().f()` of an accessor), and a function given the object, `this` or a part by reference or pointer (`g(*this)`, `g(_part)`, `g(&_part)`); a lambda's body runs later and is not read, its captures are. Listed, decided, where the walk reaches such a `tracked_ptr` made of the object or a part (from `this`, a member's address, or for a function given the object from `&p`, `p`, `&p.m`); undecided where it reaches, with no binding, a method of the object or a function given the object whose body lies in another unit, or passes 16 calls; none otherwise. Since package 1481 the walk also takes the object through an explicit cast (`static_cast<Base*>(this)`, `static_cast<T&>(*r)`), a local reference or pointer made from it (`auto& self = *this; self.f()`, `T* p = r.get(); p->f()`), and a lambda called where it is written (`[&] { f(); }()`, its body read at the call); an undecided row names the function it waits for in its field `waits`, and the driver joins it: the unit holding that body prints its answer for each place the object may come in (the object of a method, a parameter by reference or pointer), `none`, `binding` with its way, or `unseen` with the next function, and the row is dropped for none, decided for binding (the ways joined in its detail), and stays undecided for a body no unit of the run holds, a cycle of units, or a walk past 16 calls, its why saying which. A method of a part, or a function given a part, whose body lies in another unit is not followed. A row carries the name (the function holding the call, or the constructor's class), the kind (`a call while the unique_ptr holds the object`, `a method of this the constructor calls`, `a binding in a constructor`), the answer and why, as the escape codes' rows do; its detail names the way to the binding (`… calls …`), its why the binding's place. A `tracked_ptr` copied from another one is none; a copy of the object (`f(*r)` into a parameter by value) is none |
| H1 | A value type whose coroutine writes it (RULES 3.1, 3.9, DESIGN 866, 873): `x.async_y().wait()` runs the whole coroutine on a worker of the pool, so with `x` on a thread's stack every write the coroutine makes to `x`, before a `co_await` or after one, is another thread's write of a tracked word into that stack; a one-word handle's coroutines write its managed state and never have it. Listed: a public class — in a header under `sgcl/` outside `detail/` and the namespace `detail`, a name neither PascalCase nor beginning with `_`, not a private or protected member class — that holds a tracked word in its own storage, through a member or a base, as the placement codes read a type (sgcl's `root_ptr`, `box`, `box_ptr`, `unique_ptr`, `frame_ptr`, `atomic_ref` and `thread` hold none, nor a container or owner of `std`); that is not a one-word handle (the size of one pointer and a `_handle_word`, its own or a base's); and that hands a caller a coroutine of its own or of a base — a non-static one, public through public bases, or one a public plain entry returns (`return _co_read(out);`, through at most three such entries) — whose body, anywhere in it, writes the object: a non-const member function called on a part (an assignment is the part's `operator=`), a part passed by non-const reference or by its address (`this` as a pointer to non-const too), or a non-const method of `this` whose body writes so, directly or through at most three further such calls (a method that no file of the unit defines counts as one that may write where a defined one's body would be read, so within the same three calls). A part is a member, a member of a member, an element of an array member, what an `optional` member holds, or `*this`; the accessors (`operator[]`, `at`, `front`, `back`, `data`, `begin`, `end`, `get`, `value`, `operator*`, `operator->`) write nothing by themselves; what a pointer, a `unique_ptr` or a `tracked_ptr` member addresses is not the object, nor is a `vector`'s element (it lies in the buffer); the part written must hold a tracked word itself, and an atomic is the atomic protocol, not a write. A coroutine only awaited inside another, or one that only an operation's awaited form returns (`condition_variable`, `shared_mutex`: the blocking form runs on the calling thread, never through the scheduler), is not handed out, and is read only as a step of one that is. The finding stands at the class, with a detail per coroutine handed out: the coroutine, how it is handed out (`returned by …::async_output()`) and its first write, the chain of methods of `this` to it included. A class that keeps its form carries `// rules-lint: ok <the contract of its page>` at the class (`io::command`, `async::once`) |
| M1 | A plain member that grows in a managed object (RULES 3.2, pitfall 34, DESIGN 873): an object the collector destroys keeps what its members hold until the sweep, and memory outside the managed heap is invisible to the collector's trigger, so many dead holders keep far more than the collector counts. Listed: a field of a record the library makes managed — a `T` of a `make_tracked<T>` written in `sgcl/` or `src/` (a test's `make_tracked` makes none) — or of a base of it, the field written in `sgcl/` or `src/`, whose type holds a `std` container that grows with what it holds: `std::vector`, `std::string` and the other `basic_string`s, `std::deque`, `std::list`, `std::forward_list`, the ordered and the unordered maps and sets, the adapters over them (`std::queue`, `std::stack`, `std::priority_queue`) and `std::unique_ptr<T[]>`; held by value, in an `optional`, a `pair`, a `tuple`, an `array`, a struct (its fields and its bases), or in the object of a `std::unique_ptr` (any deleter but `sgcl::unique_ptr`'s). A member in the counted form of plain memory (DESIGN 1399, package 1401) is counted, no row: a `std` container whose allocator is `detail::CountedAllocator` (`CountedVector`, `CountedString`; an adapter whose container argument is one), a `CountedArray`, a `CountedPtr` (what its object, or the elements of a counted container, hold in plain memory of the ordinary allocator is read as a `std::unique_ptr`'s object is, `CountedPtr<…> holding …`, `CountedVector<…> holding …`; a `std` container of the ordinary allocator whose elements are counted is plain itself, its own block or nodes listed), and a class that carries the count in its own bodies, marked so at its head ([below](#marking-an-exception)); a row whose field holds a counted member beside a plain one names it, `(counted beside it: …)`. A field whose type a template parameter makes, as its class template wrote it (a node's element), is its user's and is not read ([what it does not cover](#what-it-does-not-cover)). A field that stays plain carries its reason at the member, `// plain: <the measured reason>` ([below](#marking-an-exception)). The detail names the field and every growing member under it, the record made managed and, where the record or a base of it is what a public one-word handle of the unit holds by its word, that handle (`the state of the handle …`) |
| V5 | A text parameter only read (RULES 4, "Text in"; DESIGN 961, 962): a `const string&`, a `const std::string&` or a `string` by value of a public function (public as for S1) whose body the unit holds, a text the function neither keeps nor gives back: its form is `string_view`. Each use is followed as [below](#text-elements-and-bytes-parameters), and it reads where it ends in a value that is no text (a size, a comparison, a condition, an index, a character), a text built anew (a concatenation, a stream, `std::format`), a function of `std` or of a system header (but an insert into a container and a `std` record made with the text, which keep it, and a result that may hold it, which is followed), the construction of an error from outside the library (the library's own errors are followed as any callee: `io::error` keeps its operation and path), a `std::string` by value, or a `string_view` or `const string&` parameter of a callee whose body the unit holds and which only reads it. A text returned as the same object or as a piece is no V5 (its form stays `const string&`, RULES 4 "Text in"), nor is one that reaches a callee outside the unit or a form the walk does not follow: V5 then says nothing rather than guess |
| V6 | A `string` by value kept (RULES 4, "Text in"; DESIGN 961, 962): a `string` parameter by value of a public function, read as V5 reads its functions, whose text the function keeps or gives back: kept text, whose form is `const string&` (a handle's move is a copy, so taking it by value buys nothing). Kept is a member initializer, an assignment to anything but a local, an insert into a container, the key of a container's non-const `operator[]`, an address taken, a braced list, a lambda, a `throw`, a return, a callee taking `string` by value, `string&&` or a slice, a coroutine, a callee that keeps it, a callee outside the unit or deeper than five calls, and every form the walk does not know: a string that reaches a callee outside the unit is listed though that callee may only read it. A coroutine's parameter is not listed: a coroutine takes what it keeps by value (RULES 4, "Parameters") |
| V7 | A `string_view` parameter kept as a string (RULES 4, "Text in"; DESIGN 961, 962): a `string_view` parameter of a public function, read as V5 reads its functions, whose text the function copies into a string, of sgcl or of `std`, that it keeps or returns in the forms of V6: kept text, whose form is `const string&`. A copy into a local that only reads dies with the call and gives nothing, nor does the view kept as a view (a field of it is V1's); a copy that reaches a callee outside the unit or a form the walk does not know is listed (`string s(text); outside_lookup(s);`) |
| V8 | An elements parameter of one container type, only read (RULES 4, "Bytes and elements in"; DESIGN 887, 1031): a parameter `const C&` of a public function (public as for S1), `C` one of the library's contiguous containers or pieces — `vector<T>`, `dynamic_array<T>`, `array<T, N>`, `inplace_vector<T, N>`, `slice<T>`, `slice<const T>`, but not a slice of characters, which is text — as written, through an alias or as a template writes it, whose every use the walk follows to an end that keeps nothing of the elements past the call: its form is `span<const T>`. For a `slice<T>` of elements that are not const the finding names `span<T>` where the function writes them and `span<const T>` where it only reads them, since the walk does not tell a write from a read. A call on the parameter of a member a span does not have (`capacity()`, `owner()`, …), with an element that holds no tracked word, is named in the finding: `it calls capacity(), which a span does not have` |
| V9 | The same parameter kept, or undecided (RULES 4, "Bytes and elements in"; DESIGN 887, 1031): the function keeps the elements, or the walk meets a use it cannot follow to its end; the form is the family beside the span, `const req::declares<family::elements<T>> auto&` and `span<const T>` (`family::bytes` and `span<const byte>` for bytes; for a `slice<T>` of elements that are not const, a `slice<T>` by value where the function keeps a buffer it writes). The finding says `keeps` and where, or `undecided` and why, naming both forms. An insert into a container reached through a pointer or into a parameter keeps; a function of `std` that may store the elements through another argument (`std::swap`, `std::exchange`, `std::construct_at`) and a structured binding made from them are undecided ([below](#text-elements-and-bytes-parameters)). A virtual function that overrides nothing is undecided: what its overrides do decides |
| V10 | Bytes carried in a text parameter (RULES 4, "Bytes and elements in"; DESIGN 1030, 1031): a `const string&` (sgcl's), `string_view` or `string_slice` parameter of a function V5 reads, whose every use ends in bytes — a span, a slice, a `vector` or a `dynamic_array` of bytes made from it, `as_span()`, `std::as_bytes`, a pointer cast to bytes, a parameter of a byte type, followed into the unit's callees (a helper returning the bytes of its text is followed back) — or in nothing (`size()`, `empty()`), none in text (a character read, a comparison, a search, a piece used as text, a function of `std` over characters) and none the walk cannot follow (a callee outside the unit taking the text, the characters handed to a `void` pointer as `memcpy`'s, text handed to a coroutine or to a function returning a task, text or bytes given to a function of `std` that may store them through another argument, a callee deeper than five calls, a form the walk does not know), which leave the parameter out: its form is `span<const byte>` where the function reads the bytes (`reads`), the bytes family beside the span where it keeps them (`keeps`; bytes handed to a coroutine of the unit or to a function returning a task are kept), both where a slice of the bytes reaches a callee outside the unit (`undecided`). A callee outside the unit that takes the bytes as a span and returns no task reads them, the span being the read form |
| K2 | A secret's bytes in a block freed or grown unzeroed (RULES 3.17; DESIGN 1042), in `src/` alone, outside the engine: a growth may move what a buffer holds into a new block and give the old one back as it is, and a block given back by `delete` keeps what was written into it. A function is read when a parameter, its result or a variable it reads is a secret — a secret form (`crypto::secret_bytes`, `secret_text`, `secret<N>`, a private key of the crypto module), also in an `optional` or an `expected`, or a value of a byte or text type that K1's vocabulary names (a record so named, a parser's token or a lock's, is none, and neither is a name that K1's mark at its declaration clears) — or when its body reads a field of one. The bytes are followed in the order of the source, a loop's body read to a fixed point first, a declaration starting its variable afresh: through assignments, element writes, appends, copies into locals, range-fors and calls handed a variable by reference whose body the unit holds; an argument a call writes (by non-const reference or by pointer) carries nothing into that call's other outputs. What carries them: the secret, a view or a copy of it (`as_string_view`, `as_span`, `data`, a conversion, `std::move`, a `std::span`) and a call that returns a secret form; a piece cut from it (`substr`, `subspan`, a slice with bounds), any other call's result (a MAC, a ciphertext, a public key, an encoding), a call of a method of an object that holds a secret and a bare `token` or `pin` may carry them, which makes the row undecided. Listed: a `std::vector`, `std::basic_string`, or the library's `vector` or `basic_string` (managed memory, which the collector gives back as unzeroed as `delete` does), a local, a non-const reference parameter or a member of `this`, that takes the bytes and grows after the first write that carries them, or grows in a loop with a write that carries them (`push_back`, `emplace_back`, `append`, `insert`, `emplace`, `+=`, `resize`, `reserve`, `assign`, an assignment, a `std::back_inserter`, a callee handed it by reference that grows it); a buffer that a `return` names, or a copy or a view of it, goes to the secret result and takes the bytes with every write. Listed too: a local of a record that owns heap state (a `std::unique_ptr` field, or a raw pointer one of its constructors fills from `new`), whose constructor or non-const calls take the bytes, or that holds a growing container by value (a writer), where its constructor or a non-const call puts the bytes into a growing member: the callee's body is read with its parameters carrying what the call's arguments carry and the record's own secret fields carrying the secret, in the order of the source, the methods of `this` it calls three deep, and what an earlier call left in the record's members (a pointer its constructor kept) carries into the variable's later calls; a member initializer of a secret form carries nothing into a growing member (a handshake that keeps the password in a `secret_text` and grows only its reply is none), and a callee whose body the unit lacks gives at most an undecided row; and a heap state made in the function with `new` or `std::make_unique`, an array's included (`new T[n]`, `make_unique<T[]>(n)`), and freed there (`delete`, or a `std::unique_ptr` local neither moved, released nor returned) after a write of the bytes, with no zeroing function handed it and a destructor that zeroes nothing. Not listed: a local reserved once, outside any loop, before its first write (the reserve is taken as the final size) and never grown past it; a `secret_bytes` local, which zeroes on growth and release; a vector of records whose bytes live only in what zeroes itself (a private key, a `secret_bytes`, a record whose destructor zeroes), whose growth moves their words; a local every write of which the walk proves carries no secret byte (a literal, a size, a comparison). The kinds: `a local`, `a parameter`, `a member`, `a record owning heap state`, `a record holding a growing buffer`, `a heap state`. Undecided: a write that may carry the secret, a callee outside the unit that may grow the buffer, a record owning heap state whose constructors lie in another unit |
| H3 | An empty handle's state dereferenced before a test (RULES 4, "Errors", "Shape of types"; DESIGN 781): a public one-word handle (its one field, in it or in a base, a `tracked_ptr`) that its default constructor leaves empty answers an operation with `std::logic_error`, and one that reads its state first dereferences null in an optimized build. A default constructor that delegates is answered by the constructor it delegates to, up to eight steps (by its argument where that is the copy or the move constructor: a call without arguments makes an empty source). Listed: a public method whose first step, in the order of the source, dereferences the word (`_s->`, `*_s`, `load_plain(_s)->`, a reference bound to `*_s`, a local alias of the word dereferenced) before any test of it (`!_s`, `_s == nullptr`, the word in a condition, `!*this` through the class's `operator bool`, a call of `held()` or of a helper whose name holds `held`, a method of `this` whose own first step tests); what such a method reaches untested; and an entry, inline or not, that hands its word to a static coroutine of the class before any test, where the coroutine's body dereferences it first or hands it on to another coroutine of the class. The calls of bodies the unit holds are followed six deep, each body's answer kept per depth and an answer a recursion cut not kept, so no answer depends on the order of the methods in the class; a call handed the word whose body the unit does not hold ends the walk with no finding, its own unit answering. The row stands where the fix goes, its kind by the method that holds the dereference: `an out-of-line method` for a public one, at that method when it is out of line and at the entry when it is inline; `a method reached untested` for a private or protected one, at that method; `a helper reached untested` for a free function handed the word, at its declaration; `a word handed to a coroutine` at the entry. Not listed: the constructors, the destructor, the assignments, `operator bool`, `==`, `!=`, `<=>`, `swap`, `_handle_word`, a class whose default constructor makes its state, and a dereference in an inline method of the class reached from an inline entry (a hot path, RULES 5 "Inline"). Undecided: the default constructor's body, its target's or a coroutine's lies in another unit, or the walk was cut at its depth in a coroutine handed the word |
| K3 | A secret its holder keeps past `close()` (RULES 3.17): a public class with `close()` or `async_close()`, read in its own members and in the states its tracked words hold. A secret part is a field of a secret form, or a member holding one by value (a record, an `optional`, a `pair`, a `tuple`, a `variant`, an array, a `vector`, a `deque`, a `list`) or by `unique_ptr`, a private key of the crypto module counting as one; a tracked word inside the state is not followed. Listed, at the field: a part that no close of the class, followed through the unit's calls six deep, zeroes, resets or clears — a call on it, or on a member that holds it, of `clear`, `reset`, `wipe`, `zero`, `assign`, `swap`, `release` or `emplace`, an assignment, a zeroing function handed it, `std::move`, `std::exchange` or `std::swap` of it, a swap that takes it as the argument (`std::vector<crypto::secret_bytes>().swap(part)`), a callee handed it by non-const reference that does, or a lambda that does, handed to a callee whose body the unit holds and which calls that parameter, directly or by handing it on, three calls deep (a gate's close taking the wipe). A close that drops the whole state (`_s = {}`) leaves the secret to a destructor the collector runs later, which RULES 3.17 does not take: listed. Listed apart, kind `no close()`, always undecided: a part of the state of a class that has no `close()`, where there is no end of the work to check. Not listed: a value that holds a secret itself and has no `close()` (a key, an options struct), and a specialization of a template (a `vector` of secrets is its element's holder's). Read in the unit that holds a close's body. The kinds: `kept past close()`, `no close()`. Undecided: a close hands the part, or the state, to a callee whose body lies outside the unit, or hands a lambda that resets the part to a callee whose call of it the unit does not show (a gate's close defined in another unit) |
| K4 | A secret handed out by a conversion in a form nobody zeroes (RULES 3.17; DESIGN 838): a public method named as a conversion that gives the object's content out, its name beginning with `to_` or `export` or ending in `pem`. Listed: a result `secret_bytes` where the name says text (`to_string`, `to_text`, `to_hex`, `to_base64`, `to_armor`, `to_openssh`, `to_jwk`, a name ending in `pem` or `_text`), whose form is `secret_text`, decided from the signature alone; and a result in a form nobody zeroes (K1's: a `string`, a `std::string`, a `string_view`, an `optional` of one, a `vector` or an `array` of bytes, also inside an `expected`) of a class that holds a secret (by value, by `unique_ptr`, or in the states its tracked words hold, three states deep), when the method's body, followed three calls deep, reads the secret. Reported at the method's declaration. The kinds: `text as secret_bytes`, `an unzeroed form`; every row is decided |
| L1 | A `parse` without its literal constructor, or a literal constructor of the wrong form (RULES 4, "Literals construct"; DESIGN 234): a public class with a static `parse(text, args…)` whose result is the class (by value, in an `expected` or an `optional`), the text a `string_view`, a `string`, a `string_slice` or a `const char*`. Listed: no public constructor taking the same text and arguments (kind `no literal constructor`, at the class); that constructor not `explicit` (`not explicit`); an explicit text constructor of such a class whose body or member initializers throw anything but `bad_expected_access` (`a throw not bad_expected_access`; a throw in a callee is not followed); and such a class's explicit constructor callable with one `string_view` without a deleted `T(std::nullptr_t)`, or a deleted constructor template of one parameter whose constraint names `std::nullptr_t` (`no deleted nullptr_t constructor`; the template that deletes `bool` is no such deletion). A text constructor of a class without `parse` is none. The classes DESIGN 234 leaves without a literal constructor on purpose (`json`, `xml`, whose constructor from text makes a text node) are listed, and their rows read so. Undecided: `not explicit` on a document's value node (a public constructor from a number or a `bool`, not explicit, beside the one from text), and `no literal constructor` on such a node or on a class holding a tracked word (a store, a document), where the tree cannot tell whether the class's text form is a value's |
| E5 | A broken precondition's throw reached from a `noexcept` operator or getter (RULES 4, "Errors", "noexcept"): E4 leaves to the caller a callee whose only throws are a broken precondition's, but an operator (an overloaded operator or a conversion) or a getter (a `const` method with no parameters that returns a value) declared `noexcept` has no precondition its caller can keep — an empty or moved-from object reaches it — and its throw ends the program. A lambda's call operator is neither: its caller keeps the precondition. Listed: a call, in such a function, of a library function that throws `std::logic_error` or what derives from it, `bad_expected_access`, `bad_optional_access`, `bad_variant_access`, `bad_function_call` or `bad_any_cast`, directly or through the unit's calls; and of a `[[noreturn]]` library function whose body lies in another unit, undecided (a throw or an end). Not listed: a call whose object the body tested before it on its path (`if (!x) return;` or a `throw`, `if (x)`, `x && x->f()`, `!x || x->f()`, `x ? x->f() : …`). `std::length_error` is not followed: a size beyond `max_size()`, which no copy of an existing object reaches. A callee that throws anything else is E4's. The kinds: `a getter`, `an operator`. Undecided too: a call that no parameter of the function, nor a local made from one, reaches, only the object's own fields, whose invariant may keep the callee's precondition (so a getter's rows are mostly undecided) |
| M2 | What M1 leaves out (RULES 3.2, pitfall 34; DESIGN 870), in a record M1 reads and in the records it holds by value (a member of a record type, an array of one, the elements of a `std::optional`, `pair`, `tuple` or `array`) and their bases, as M1 reads them, the detail of such a field ending `, held by value` (the counters of a concurrent map inside a managed registry): a field holding a fixed-size plain object (a struct, not an array; one holding what grows is M1's) by `std::unique_ptr` with `std`'s deleter, which lives until the sweep uncounted by the collector's trigger as M1's growing members do, its size in bytes named (undecided where the type is incomplete in the unit; a counted member inside it named, `(counted in it: …)`; a `CountedPtr` is counted and no row), unless a `// plain:` mark stands at it — in a class template, the field's type in the instantiation, a field whose type names a template parameter left out; and a `// plain:` mark that silences an M1 finding whose reason names neither a test (a path under `tests/`, a gtest name `Suite.Case`, a word ending in `Test` or `_test`) nor a measurement (a figure with its unit: `B`, `KB`, `KiB`, `MB`, `MiB`, `GB`, `GiB`, `byte` or `bytes`, `%`, `ns`, `us`, `ms`, `s`, `x`, `times`), RULES 3.2 asking for a measured gain. A reason citing a DESIGN entry is undecided: the entry may hold the measurement. The kinds: `a fixed-size unique_ptr`, `a mark without a measurement`, `a mark citing a DESIGN entry` |
| P2 | What P1 leaves out (RULES 3.5), in `sgcl/` and `src/` outside the engine, read as the class (template) wrote it and in its instantiations, since a position is a raw pointer only there (`It _current` with `It` a pointer: the iterators of ranges' adaptors over a pointer); a class's destructors are read from its declarations, a class template's pattern selecting none, and an instantiation whose destructor nothing instantiated (`sizeof(slice<char>)`) is read through its pattern's destructor, the fields matched through the pattern's: a type keeping raw addresses whose destructor does not zero each of them by a volatile store (`*(T* volatile*)&_p = nullptr`; in a pattern, where the type may be dependent, the store through a cast to a pointer to volatile, `*(const K* volatile*)&_k = nullptr`, counts too), the fields named — an iterator (a class declaring `iterator_category` or `iterator_concept`) with raw pointer fields, or a class with raw pointer fields beside a tracked word of its own, a non-public base's raw pointers counting as the class's, where a pointer counts when its target is no record (a byte, a character, an element, a template parameter: a bound into the owner's memory, as a slice's) or a record some unit makes managed (as P1 decides it, across the units the run reads) — and a field of type `void*`, const or not, that the destructor does not zero by a volatile store (an interface value's object, MIXINS 8, is zeroed so and is none). A destructor, the class's or a non-public base's, zeroes a field also through a callee of the unit it hands the field to by reference or by address, two calls deep. The kinds: `an iterator`, `raw addresses beside a tracked owner`, `void* beside a tracked owner`, `void* alone`. Undecided: the destructor hands a field to a callee whose body lies in another unit |
| S4 | Pieces of a text returned as strings (RULES 4, "Text out"; S3's left-out form): a public function (read as S3 reads one, at its declaration) with a text parameter whose result is a `pair`, a `tuple`, an `optional`, a `vector`, a `dynamic_array`, an `array` or an `expected` (of `std` or of the library) holding strings (`sgcl::string` or `std::string`), up to three levels in: a piece of the text is a `string_slice` of the same owner. Listed where the function's name says pieces (it holds `split`, begins with `cut`, or is `partition`, `rpartition`, `fields`, `lines` or `words`) or where its body, which the unit holds, takes `substr`, a `trim…`, `slice` or `subspan` of the text parameter. The kind names the outermost holder: `pieces in pair`, `pieces in vector`, `pieces in expected`, …; every row is decided |
| V12 | A text parameter spelled `const char*` (RULES 4, "Text in"): text a function reads comes as `string_view` and text it keeps as `const string&`, while a `const char*` reads up to a NUL its caller may not have written, takes `nullptr` and `0`, and loses the length a string had. Listed: a parameter of a public function (public as for S1, read in its template as written) whose type as written is a pointer to const `char` (`const char*`, `char const*`, through an alias too). Not listed: a deleted function (a refusal, `T(const char*) = delete`), a `const char (&)[N]` (the one-text form of DESIGN 988), a `char*` (a buffer the function writes), a `const char* const*` (a list of texts) and a callback's parameter inside a function type; the literal constructors' form, `explicit T(string_view)` beside `T(std::nullptr_t) = delete`, has none. Nor is a pointer that is no text (DESIGN 1076): one beside an integer parameter named as a length (`n`, `len`, `length`, `size`, `count`, `bytes`, `nbytes`, `sz`, a name ending in `_len`, `_size` or `_length`; an offset, a line or a column is no length), a parameter of an `extern "C"` function (a C API's own signature), and one the body uses as bytes (a cast to a pointer to `unsigned char`, `std::byte`, `uint8_t` or `void`; `memcpy`, `memmove`, `memcmp`, `copy_bytes`, `move_bytes`), where the unit with the body prints `{"exempt":"V12",…}` and the driver drops what the units without the body said. A pointer given to a call together with a count of its own text — `strlen`, `strnlen`, `__builtin_strlen` or `std::char_traits<char>::length` of it, the `size()` or `length()` of a `string` or `string_view` made from it, or a local made from one of them (`copy_bytes(to, p, strlen(p))`) — is read as text, `a copy counted by strlen`: such a count is no length the caller gave, so the text reading wins over the bytes the callee takes and the casts to bytes in that call (DESIGN 1084; before, the bytes reading won where both fitted). Decided where the body uses it as text (a `string`, `string_view` or `std::string` made from it, `strlen`, `strcmp` and their kin, a comparison with a literal, a parameter of a text type given it) or where its name, split at `_`, holds a word of text (`name`, `text`, `str`, `path`, `key`, `message`, `format`, `label`, `prefix`, `reason`, `regex`, `chars` and more; the vocabulary is in the tool's source, a judgement); undecided where neither the use nor the name tells, or where the body lies in another unit and the name says nothing. The kinds, by the function: `a function`, `a constructor`, `an operator` (a conversion too) |
| H4 | A public handle no test constructs empty (RULES 7, "Boundaries"; 4, "Shape of types"; DESIGN 1052): a public one-word handle (as H3 reads one: a public class whose one field, its own or a base's, is a `tracked_ptr`) with a public default constructor, declared or implicit, listed at its class unless a unit of `tests/` constructs it by its default constructor and uses it, inside the body of a function of the tests: a variable `T x;` or `T x{}` whose first use, in the order of the source, is not an assignment to it, or a temporary `T{}` or `T()`; a field's in-class initializer, a global's and a default argument's are none. A class template, and a member class of one (`X<T>::Y`), is one handle, named without its arguments: a test of any instantiation serves it. Given only by a run of the whole tree ([running it](#running-it)). The kinds: `an empty handle` (the default constructor leaves the word null), `a handle whose default constructor makes its state`, and `a handle whose default constructor lies in another unit`, the kind of a unit that sees only the constructor's declaration, which yields to the kind of a unit that holds its body; every row is decided |
| H5 | A public handle without a `static_assert` of `req::handle` in the tests (RULES 4, "Shape of types"; DESIGN 1052): a public one-word handle, as H4 reads one, that names its word (`_handle_word`, its own or a base's) and that no `static_assert` of `tests/` asserts `sgcl::req::handle` of: directly, in a conjunction (`&&`), or through a concept of the tests whose constraint asserts it of its first parameter; a negated assertion, or one in a disjunction, is none. A handle without `_handle_word` is not listed: it cannot pass the assertion, and [lint_rules_grep](lint_rules_grep.md)'s H2 lists the parts of the protocol it lacks. Given only by a run of the whole tree, as H4. The kind: `a handle with the protocol`; every row is decided |
| P4 | A reference, pointer or iterator into a map used after a call that may invalidate it (RULES 3.5; DESIGN 1052), in a body of `sgcl/` or `src/` outside the engine. A holder is a local that reaches into a map, taken by the form of its initializer: a reference bound to an element (`m[k]`, `m.at(k)`, `*it`, `it->second`); a raw pointer or a `tracked_ptr` made from an address (`&m[k]`, `&it->second`, `data()`, a `tracked_ptr` constructed from such an address, another pointer holder); an iterator (a class whose name holds `iterator` in any case, a structured binding of one) made from a position (`m.find(k)`, `m.begin()`, `m.lower_bound(k)`, an insertion's iterator or its pair's `.first`, another iterator holder), a local iterator of a hash map (`m.begin(n)`, `m.end(n)`) among them; and a range-for over a map, which holds its hidden iterator and its loop variable. A copy of an element's value is no holder, whatever its type: a pointer, a `tracked_ptr` or an iterator stored in the map points where the element pointed, not into the map. The map is a local, a parameter, a reference to one, or a field of `this` or of a local. The calls that may invalidate a holder are those the maps' pages name: for the flat maps (sgcl's and `std`'s `flat_map` and `flat_multimap`) every insertion and erasure (`insert`, `emplace`, `emplace_hint`, `try_emplace`, `insert_or_assign`, `operator[]`, `erase`, `take`, `extract`, `replace`), `clear` and an assignment, decided; for the node maps (sgcl's `map`, `multimap`, `sorted_map`, `sorted_multimap`, `ordered_map`, `weak_map` and `weak_multimap`, `std`'s `map` and `multimap`) `clear` and an assignment, decided, and `erase`, `take` and `extract`, undecided, since only the erased element's holders are invalid; for `std`'s `unordered_map` and `unordered_multimap` the same, and for an iterator also every insertion, `rehash` and `reserve`, decided (a rehash invalidates the iterators, never the references); for a local iterator `rehash` and `reserve`, decided, and an insertion, undecided, since only one that grows the table invalidates it; and for every map a call of a function that takes it by non-const reference (a swap of `std` aside), undecided. An insertion, `reserve` or `rehash` of a node map invalidates no holder but a local iterator and is no such call for the others. An iterator made from a node map's `end()` (no argument), never assigned and never moved, is no erased element's: an erasure gives it no row, the end being kept by every erasure (package 1467; `erase_if` of `sorted_map` and `sorted_multimap`). Moved is, anywhere in the function: stepped (`++`, `--`, a compound assignment), given a non-const method of its own, or handed to a non-const reference parameter (`std::advance`, `std::swap`, a helper); such an iterator may stand on an element and is read as any other (the review of package 1467). Listed where a path of the function's control-flow graph (clang's) reaches a use of the holder from just after the call without passing the holder's declaration again or an assignment to it, at the use (at the call for a range-for's hidden iterator, whose use is the loop's next step). The kinds: `a reference`, `a pointer` (a raw pointer or a `tracked_ptr`), `an iterator`, `a local iterator` |
| K5 | A URL's text in an error message outside `url_in_message` (RULES 4, "Errors": no secret in a message; DESIGN 1017, 1052): a URL may hold a password in its userinfo (`https://u:p@host/`), and a message shows a URL only through `net::detail::url_in_message` or `unparsed_url_in_message`, which leave the userinfo out. In a body of `sgcl/` or `src/` outside the engine, but those two helpers': an argument of an error's construction — a constructor of a class whose name ends in `error` or `exception`, or a call of a function whose name ends in `error` that returns a record, or such a class made by braces (`auto e = error{code, text}`, `error{.message = t}`, an aggregate's parenthesized list) or by an assignment into a field of such a record (`error e; e.message = text`, `+=` too; DESIGN 1084), in the function and in a helper's body alike — that carries a URL's text, followed through a `?:`, a local of the function made from it, and a call whose result is made from the text: a concatenation (`+`, `+=`, `concat`, `join`, `format`), a conversion or a view (`as_string`, `as_string_view`, `as_slice`, `str`, `c_str`, `data`, `string`, a conversion operator, a text constructor), a piece (`substr`, `trim…`, `slice`), `escape_controls`, or a function of the unit one of whose returns carries that argument, by the same walk; a callee whose returns are literals alone, or values not made from the argument, carries none of it (a parser of the URI that returns a fixed reason). The text of a `net::url` (its `to_string`, `as_string`, `href`, `userinfo`, `username`, `password`, `authority`, a conversion to text) is decided, kind `a url's text`; its host, path or scheme is none. A variable, parameter or field of a text type whose name, split at `_`, holds `url`, `urls`, `uri` or `href` is undecided, kind `a text named as a URL`. An argument carrying a URL's text into a function of the unit — an error's helper (its name ends in `error`; net/http's `status_error(url, st)`) or, one call deep, a function of another name — is decided by the same walk over the callee's body, its parameter and the locals made from it taken as the URL's text: the call is listed only where that text reaches an argument of an error's construction outside `url_in_message` or `unparsed_url_in_message` on some path (a call of another name as `goes into the message of an error <function> builds`). A parameter that only decides the error's code gives none, a local copy of it is followed, and a text the callee hands to an error's helper of the unit counts as that helper's body says, one level down |
| S5 | A slice of a container member whose elements die with their owner (RULES 4, "Bytes and elements in": a `slice` always holds its owner; MIXINS 5; DESIGN 1069, 1076), in a body of `sgcl/` or `src/` outside the engine: a slice holds the buffer of the container it was taken from, not the container, so when the object holding the container dies (a state swept with its last handle, a value gone or grown) the container's destructor destroys the elements while the slice still reads them. Listed, at the `return`: a function returning `slice<const T>` (a `string_slice` among them) whose returned expression is the `as_slice()` of, or a conversion to a slice from, a field — of `this`, of a state reached through a pointer or the handle's word, of a node — whose type is the library's `vector`, `dynamic_array`, `deque`, `inplace_vector` or `array` of a `T` that is not trivially destructible; a local slice made so and returned too, and a piece such a slice hands out, its `subslice`, `first` or `last` (`return _buf.as_slice().subslice(1, 2)`, through a local alike), which holds the same buffer, the detail naming the piece (`…, through its subslice()`; DESIGN 1084). Nothing for a slice member (the one `detail::VectorRelease` gives), a `detail::CollectedArray`, a `string` member (its characters are trivially destructible) or trivially destructible elements. The kinds: `a public function` (a declaration of the public API, its body anywhere) and `a method of a state` (a public method of a class whose name ends in `State`); every row is decided |
| R4 | A local made by an opening call with no `close()` on some path out (RULES 3.13: a system resource the library opens is released explicitly; DESIGN 1070, 1076), in a body of `sgcl/` or `src/` outside the engine: a local made by `::open`, `::openat` or `::socket` (a descriptor), by `opendir` or `fdopendir` (a directory stream), or by a function of the library named `open` whose result, or its `expected`'s or `optional`'s value, has `close()` (an object with `close()`), followed on clang's control-flow graph from its declaration. A local that is it (`auto f = *r`, `auto& f = r.value()`, a copy, a local it is assigned to: `fd = next`) counts as it, and so does a named local constructed from it with one argument, a reader or a writer over the stream (`gzip::reader z(*in)`, `io::buffered_reader b(f)`): an alias of the stream, not its release, the stream staying the local's resource whose `close()`, or the alias's, is still looked for (DESIGN 1084). It is let go of by `close()` or `async_close()` on it, `::close`, `closedir`, `fdopendir` (which takes the descriptor), a `std::move` of it, a `return` or `co_return` of it or of a value that hands it on, an assignment of it to anything but a local, a record constructed from it where the record lasts — a named local made with more arguments, a field, a returned value, a record's braces (a guard: `Close close{*file}`) — while a temporary (an interface value made at a call for a `const&` parameter, `io::read_all(*f)`) only borrows it and the walk goes on, `make_tracked`, `make_unique` or an insertion into a container, a library function taking it by value or by rvalue reference, a free or static library function returning a record and given it in the returned value (`return port(from_fd(fd, path))`) — one returning a number (`return count(fd)`), an operator or an object's method (`*f`) reads it and hands nothing on — and a lambda capturing it or a lambda of the function called with it. A branch on the open's failure (`fd < 0`, `fd == -1`, `!d`, `!r`, `r.has_value()`, `r`) ends the failure's path: there is nothing to close. Listed at the local's declaration. The kinds: `a path out without close()`, where a path reaches the function's end without letting it go, `why` naming the line of the path's end, decided, or undecided where only paths that gave it to a library function returning a record leak (`io::lock_file(*f)`: the result may hold it), the walk keeping that per path, so a path that never lent it decides the row; and `a throw between open and close`, decided for a `throw` or a call of a function E4 finds throwing, undecided for a call of a library function that is not `noexcept` and whose body lies in another unit; a call inside a `try` whose handler lets the local go or swallows the exception is none, and so is a call of a method of the open object itself, or of a local that is it, whose body lies in another unit (`f->fd()`, `f->stat()`, `f->read_at()`: by RULES 4 such a method throws on an empty or moved-from object, which the open local is not, or a logic exception for a bad argument, which the walk does not judge; one E4 finds throwing stays decided, package 1275), and so is any throw in a function declared `noexcept`, which ends the program there (E4's) |
| X3 | Written fields of a state on one cache line (RULES 6; DESIGN 1084, the review of package 1045): fields written by different threads lie on cache lines of their own, padded with `config::cache_line_size`, and read-mostly data of a hot path shares no line with written data. In `src/` alone, outside the engine: a class whose name ends in `State` or `Impl` (a handle's state), its fields in the order of the layout. A field is written when a function of the unit other than a constructor or a destructor assigns it (a compound assignment too), increments or decrements it, or calls a non-const method on it (an atomic's `store`, `fetch_add`, `exchange`); a function naming it otherwise reads it. The candidates: a `std::atomic` (an `atomic_flag` too) that a function writes, and a counter — a field of an integer type (not `bool`, not an enumeration) or of a floating type, no bit-field — that two functions or more write. Listed, at the second field: two candidates next to each other in the layout, no other candidate between them, that different sets of functions write (`served` by a request, `closing` by `close()`) and that one line may hold — where the class is aligned to the line (an `alignas(config::cache_line_size)` field makes it so), when their offsets fall on the same line; otherwise when they lie less than `config::cache_line_size`, 128 bytes, apart. The kinds: `two written atomics on one line` (both atomics) and `two written fields on one line` (a counter among them), decided. Listed too, at the read field: the field declared next to a candidate, before or after it, that one line may hold with it and that no function of the unit writes and one reads, kind `a written field beside a read one`, undecided: whether it is read per request the tree does not tell. A unit prints `{"field_written":"<file>:<line>"}` for every field of such a class that a function of it writes, and the driver drops a row of the second kind whose read field another unit of the run writes. Why the rules lint and not [lint_rules_grep](lint_rules_grep.md): which functions write a field is the syntax tree's; lint_rules_grep's X2 stays the check of the wrong padding by its text (`alignas(64)`, `hardware_destructive_interference_size`) |
| G3 | An accept loop starting a task per connection with no admission check before the start (RULES 5, "The group rules": a store filled by any client's requests has a per-client share of its cap; DESIGN 1084, the report of package 1073), in a function of `src/net/`: a loop (`for`, `while`, `do`) whose body makes a local from a listener's `accept()` or `async_accept()` without arguments and starts a task given that local, `go` or `spawn` of the async module (`async::go(serve(c))`), with no admission check before the start among the statements of the loop's body (a nested loop's and a lambda's left out; a check before the accept counts, a slot taken first). An admission check (package 1467): a comparison (`<`, `<=`, `>`, `>=`) against a count of connections or sessions — one side reads a counter, an integral atomic's `load()` or `fetch_add()`, itself or through a local of the function initialized from one (`active > cfg->max_connections` after `const size_t active = s->active.fetch_add(1) + 1`), or the other side names a cap of connections, sessions, channels or clients, a name holding `max` and one of those words (`live >= settings.max_channels`) — or a call whose name, its leading `_` taken off, begins with `enter`, `try_enter` or `try_acquire` or holds `admit` (a place table's `enter`, `enter_address`, a semaphore's permit taken before the accept, `_admit`); another `try_` form (`try_send`) is none. Before the package any name holding `max`, `limit` or `cap` was one, which read the NTS key exchange's request size bound as a check: that gap, since fixed by package 1465, now reads as `no admission check`. Listed at the start, unless the started function's body (the call given to the start, its body in the unit) holds such a check, directly or in the body of a function of the unit it calls (one call down), before any read of the connection: a call, in the order of the source, whose function's name has the word `read`, `recv`, `receive` or `handshake` (any object; `await_ready` is none). Such a task refuses before it reads, as IMAP, POP3, SMTP and SSH's forwarded channels do, and is decided clean. The kinds, by the started function: `a check only inside the started task`, where its body or the body of a function it calls directly, one call down, which the unit holds too (a method or a member template's instantiation among them), makes a check of those forms after a read — the connection's task and frame are made, and the peer read, before the refusal — decided; `no admission check`, decided where the unit holds the started function's body and the bodies of every function it calls and none checks, undecided where its body, or the body of a function it calls (one of `std`'s, a builtin and the frame's `operator new` and `delete` aside), lies in another unit. Since package 1481: a cap counts by a count's name alone, the name lowered with its underscores taken off being `max` (or `kmax`) followed by `connections`, `sessions`, `channels` or `clients` and nothing more or `per…` (`max_connections_per_address`), so a protocol's bound that only holds such a word (`client_max_window_bits`) is none; a function of the unit the started task calls holds a check when its body does, and its reads before its own check count as reads before the task's check; and a started function whose body lies in another unit is joined by the driver, the unit holding the body printing its answer (`clean`, `inside`, `none`, `unseen`), the row's field `waits` naming the function it rests on |
| G4 | A place table of addresses keyed by an address not passed through `unmap()` (RULES 5, "The group rules": a client's share; DESIGN 1084, the report of package 1077): a per-address share, `net::detail::PlaceTable<ip_address>`, counts a host once only when its key is the unmapped address, since a dual-stack listener reports an IPv4 peer as `::ffff:a.b.c.d` and an IPv4 listener as `a.b.c.d`. In a body of `sgcl/` or `src/` outside the engine, the key given to such a table's `enter` is followed back to where it was made: an expression holding a call of `unmap()` is unmapped and ends the walk; a local, through its initializer and every assignment to it in the function (a default-constructed address is none, and a local met again on the way, a cycle of assignments, adds nothing); a parameter, through the arguments the unit's calls of the function give it, up to three functions up; a call of a free function defined in the unit's own file, through the values its returns give, up to three functions down; both arms of a `?:`; an empty address (`ip_address()`) is none. Listed at a source no `unmap()` made (`c.remote_address()`), kind `a key not unmapped`: decided where the source is an expression; undecided where it is a field, a local the function gives no address, or a parameter no call of the unit gives. For the last, a unit that holds a call of the function prints `{"key_given":"<function>#<index>"}`, and the driver drops the undecided row where a unit of the run printed its parameter |
| V13 | A family and span pair without the form taking an `expected` of a member (RULES 4, "Bytes and elements in", "Text in"; DESIGN 1011, 1076, 1078): an `expected` of a member passed whole converts to the span form and is copied, where the member form keeps it, so beside the pair stands a third form, `template<class B, class E> … f(const expected<B, E>& data, …)`, forwarding to the member form. Listed, at the member form's parameter: a public function template (public as for S1, read as written) with a parameter `const B&` (an invented `auto` too) whose constraint, read as written from `template` to the body (a trailing requires-clause included), names `declares` and a data family (`family::bytes`, `family::elements`, `family::text`; a key's family is none), beside an overload of the same name and scope with the same number of parameters, a `span` or a `string_view` at that place and the other parameters of the same types, when no overload of that number and those other types takes a `const expected<…>&` there. The kinds: `a function`, `a constructor`; every row is decided |
| W3 | In the tests alone, a test's settle helper in a frame of its own, for a caller that counts (RULES 7, "Counting objects"; DESIGN 1115, 1121): `collector::clear_stack()` and `force_collect()` zero the dead stack below the frame that calls them, never that frame, so a helper that calls them from a frame of its own lies on the dead frames of its caller's earlier calls and keeps every word of theirs it never writes, a stale pointer that holds its object through the collections (ImList_Tests.TrackedElements under the thread sanitizer). Listed at the helper's definition, once: a function of a file of the tests, not forced inline (`SGCL_ALWAYS_INLINE`, `always_inline`), returning `void` (one that gives back what it measured or made works for itself), whose body (its lambdas read with it, and the forced-inline functions it calls, at most three calls deep, whose code runs in its frame; not a callable it is given, off_frame's `f()`, which is its caller's) calls `collector::clear_stack`, `force_collect` with a constant `true` argument or another such helper, and counts nothing after the last of them; called by a function of the tests that counts after the call, in the order of the source, before it settles again (a count inside the call's own arguments, a lambda the helper runs, is no count after it): a counter (a read of a variable of static storage of an integer, an enumeration or an atomic type, not a `bool`, `Int::counter`, `Node::alive.load()`, or of a variable or field named as a live count as W1 names one; a write, an increment, an atomic's `store` or read-modify-write is no read), sgcl's `weak_ptr::lock()` or `expired()`, or a function of the unit outside `sgcl`, `std` and `testing`, not forced inline, whose body counts so or makes such a query, at any depth. What ends the watch: the caller's own clearing or waited collection, another helper (then the one listed), and one of the collector's queries W1 lists, called directly or inside a forced-inline function: such a query clears below the caller's frame and collects before it counts, so no word of the helper's frame is left by then. A query inside a function of the unit that is not forced inline (`live_objects_named` of `tests/types.h`, plain `inline`) is a count: it clears only below its own frame, which lies on the helper's dead one. The detail names the helper's kind (it clears and collects, collects only, clears only) and the count, at the first caller that counts. The form the tests use is `settle_heap()` of `tests/types.h`, forced inline. What it does not catch: a helper reached only through a pointer or a callable it is given, a function that clears or collects and then counts in its own frame or gives back what it measured (the same stale words lie in its frame), and a count read only through the objects themselves |
| T3 | A copy of a shared tracked word made before the compare-exchange that claims it (RULES 3.14: a tracked word written after publication is a `sgcl::atomic<tracked_ptr>` or `sgcl::atomic_ref`; DESIGN 1135): a plain copy of a word another thread may null or overwrite meanwhile loads the word and only then puts the barrier on its target, and an object whose last word is nulled between the two, while a whole cycle of the collector runs, is swept under the copy; a copy made before the compare-exchange that would make the reader the word's only user is such a read (the scheduler's thief before package 1132). In a body of `sgcl/` or `src/` outside the engine (a coroutine's too; a lambda's body is read as a body of its own, a generic lambda's through its instantiations, a captured variable being the enclosing function's): a slot of an array or container member of a record R that is or holds a tracked word, reached through a reference or a pointer to the R object (`x.`, `p->`) — an element (`x.slots[i]`, `p->cells[i]`; a plain array, the library's or `std`'s `array`, `dynamic_array`, `vector`, `inplace_vector`, `deque`, by `[]` or `at()`), a member of an element (`q.cells[h].value`, a ring's cell) or an element of an element (`g.grid[1][h]`, `g.rows[0][h]`), each also through a local reference bound to it in the function (`auto& slot = q.cells[h]; slot.value`) — copied (a construction from it: a variable, a return, an argument by value, through `std::move` too), assigned from, or dereferenced (`get()`, `->`, `*`), followed on a path of the function's control-flow graph by a `compare_exchange_weak` or `compare_exchange_strong` on a member of the same R object: of `std::atomic` or `sgcl::atomic`, or of an `atomic_ref` made of the member (`atomic_ref<T>(x.m)`, `atomic_ref<T>{x.m}`, `atomic_ref(x.m)` with its argument deduced, or a local `atomic_ref<T> r(x.m)` whose compare-exchange is called), the same object being the same variable, the same `this` or the same expression as written. Listed at the read, kind `an element read before the claim`: decided where the function reaches a second object of R (a thief's own ring beside the victim's), undecided where it reaches that one alone (an owner's own ring, which only its thread writes; the tree cannot tell it from a ring other threads write). Nothing for a read through `sgcl::atomic` or `atomic_ref`, a copy after the claim, or a function without a compare-exchange on that object |
| E7 | A throw that leaves a `noexcept` function where E4 does not look (RULES 4, "noexcept"; DESIGN 1149): E4 drops every site inside a `try`, whatever its handlers catch, and follows only the calls whose body the unit holds, so a handler of `std::logic_error` around a call that throws `std::runtime_error`, or a call of a library function of another unit that throws there, ends the program unseen. In a function E4 reads, listed at the site, in four kinds, two decided and two undecided. `a throw no handler catches` (decided): a `throw`, a `std::rethrow_exception` or a call of a function of the unit that throws (followed as E4 follows it), whose type no handler of the tries around it catches; a handler catches the type it names or a type derived from it (its reference and qualifiers off, an array taken as a pointer), and `catch (...)` catches all; a `throw;` in a handler lets out again what reached that handler from its `try` block, only what is of the handler's type, past the handlers of that `try`. `a call of a function of another unit that throws` (decided): a call, directly or through functions of the unit, of a library function not declared `noexcept` whose body the unit does not hold, which some unit of the run summarises as throwing a type the handlers on the way let through; the detail names it, `(another unit: sgcl::x::f throws std::system_error)`. Every unit prints a summary of each definition another unit can call without its body (one visible outside its unit, not inline, not an implicit instantiation of a template), named by its mangled name: the types it lets out and its own calls of such functions with the handlers around them; the driver joins the summaries of the run until nothing grows. On a run of the whole tree, `a call of a function no unit holds the body of` (undecided): such a call whose function no unit of the run summarises and is not declared `noexcept`, `(no unit holds the body of …)`. On every run, `a call of a function whose summary was cut` (undecided): a call of a function, of the unit or of another, whose types would pass 32 or whose functions of other units would pass 64, or that reaches such a function past its handlers; what was kept of its summary would depend on the order it was filled in, so it decides nothing, its detail ending `(its summary was cut at its limits)` for a function of the unit and `(the summary of … was cut at its limits)` for one of another unit. The plugin gives the first kind alone. The calls followed are E4's: not `std`, not the system, not a function of the system the library declares itself under an `asm` label naming the real symbol (RULES 5, "Platform headers"), not a broken precondition's throw; a rethrow in a `QuietWakes` scope is caught there, and so, since package 1506, is what a `throw;` lets out of a handler where a test of the scope's count lets it run only while the count is zero ([below](#the-codes-of-package-1506)). A site E4 lists is not listed again. Since package 1481 a `std::rethrow_exception` lets out what its `exception_ptr` holds where the walk reads it ([below](#the-rethrown-types-and-the-joins-of-package-1481)): a typed rethrow, `std::rethrow_exception(std::system_error)`, which a handler of the type or of a base takes, and a `QuietWakes` scope as every rethrow (a thread's start, since package 1506, is a plain `std::system_error`); one the walk cannot read stays `std::rethrow_exception`, a task's wait whose coroutine it cannot name `std::rethrow_exception(a task's exception)`, which only `catch (...)` takes |
| W6 | A thread's waiting form called in a coroutine (async's rule 1; DESIGN 1234): in the body of a coroutine of `sgcl/`, `src/` or `tests/` (a function's, a coroutine lambda's, a generic one's in each instantiation, each read once) and in what it nests, but not in the body of a lambda that is no coroutine, which is code of its own that may run elsewhere (a job of `spawn_blocking`, a thread), nor in an unevaluated operand or the branch an `if constexpr` drops, a call of one of these: the `wait()` of a class of `sgcl::async` that a task awaits itself (one with a member `await_ready` or `operator co_await`: an operation, a task, a promise, an event, a wait or task group, a blocking job, a select, a sleep or a `sleep_until`, a retry, a flight), but for a select with an `otherwise` case, which never waits; a `condition_variable`'s wait over a lock (the forms returning `void`); `lock()` or `lock_shared()` of `async::mutex` or `async::shared_mutex`, and a `std::lock_guard`, `std::unique_lock`, `std::scoped_lock` or `std::shared_lock` made over one (not with `defer_lock`, `try_to_lock` or `adopt_lock`), whose constructor locks it; a range-for over a class of `sgcl::async` outside `detail` (a channel, a delay queue), each step a blocking receive; and a method `x` of a class of `sgcl` (its bases' included) that also has a member `async_x` and returns no task, the thread's form of an operation of io, net, encoding, hash and the rest. The detail names the coroutine (`a coroutine lambda in f` for a lambda's) and what it calls. A row is a candidate a reader decides: a call that cannot wait there (a socket's close, a read of a regular file) is no hang. A build with assertions asserts at the same forms of async, and where a thread waits for a descriptor's readiness, when they run on a worker ([async: Waiting operations](../sgcl/async/README.md#waiting-operations)) |
| G6 | A store of a state that a peer's requests or input may fill (RULES 5, "The group rules": a store filled by any client's requests has a per-client share of its cap; RULES 13 point 6; DESIGN 1040, 1270): a field of a record declared in a file of `sgcl/` or `src/` of net, encoding, codec, compress, txt, office or io whose type is a container — a class with a member `size()`, its own or a base's, so that an `optional`'s or a `variant`'s `emplace` grows nothing — other than a buffer of bytes or characters (a `string`, a string builder, a secret's type, a container whose first template argument is a character or byte type, an `append` on a class that is no template's specialization) and other than one of a fixed capacity (`inplace_vector`, `array`, `bitset`), grown in a body of `sgcl/` or `src/` outside the engine that is no constructor and no destructor: a call on it of `push_back`, `emplace_back`, `push_front`, `emplace_front`, `push`, `emplace`, `emplace_hint`, `insert`, `insert_or_assign`, `try_emplace`, `append`, `insert_range`, `append_range`, `prepend_range` or `push_range`, or a non-`const` `operator[]` of a class that declares `try_emplace` (a map's, which inserts). The field is reached through a chain of members (`st->sessions[k].messages`) or through a local reference or pointer bound to one (`auto& q = st->items;`). A row is kept only where a record of the chain is a managed type (as P1 reads one) or one a managed type holds by value, in an array, in an `optional`, a `pair` or a `tuple`, or as a container's element, which a unit prints as `{"store_held":"<record>"}`: a state's store, never the tables of a parser a stack holds. One row a field, at its declaration (the pattern's, for an instantiation of a template), with a detail per function that grows it, naming the function, the call and whether it compares the size there. The kinds: `no size compare where it grows` and `its size compared where it grows` (a comparison in the growing function, its lambdas included, one of whose operands reads the field's `size()`, `empty()`, `length()` or `capacity()`, directly or through a local made from it; an iterator compared with `end()` or an element compared is none). Decided where a function the library calls itself grows it; undecided where only a public member of a public class or a public free function does, the program's call, which a peer's data reaches only if the program passes it on |
| T4 | A store of a tracked word weaker than release that nothing ordered follows (the pages of [atomic](../sgcl/core/atomic-tracked_ptr/store.md) and [atomic_ref](../sgcl/core/atomic_ref-tracked_ptr/store.md), store and compare_exchange, Notes; DESIGN 1377, 1390, 1409): such a store may reach other threads, the collector among them, after the thread's later stores, the drop of the stored object's other holder among them, and a collection between finds the object neither in the word, not yet visible, nor in its holder, already gone (the range builds of the sorted and hash containers before package 1377's fences). In a body of `sgcl/` or `src/` outside the engine (a coroutine's too; a lambda's body is read as a body of its own, a generic lambda's through its instantiations): a `store`, an `exchange` or a `compare_exchange_weak` or `compare_exchange_strong` (its success order) called on a `sgcl::atomic` or a `sgcl::atomic_ref` of a `tracked_ptr` or of a type holding one (a handle), whose order is a constant weaker than release (`memory_order_relaxed`, `consume`, `acquire`) and whose value is not null (`nullptr`, a default-constructed `tracked_ptr`: it publishes nothing), after which some path of the function's control-flow graph reaches the function's end (a `return`, a `co_return`, a `throw`, the end of the body; a `co_await` is no end) passing no `std::atomic_thread_fence` of release or stronger and no read-modify-write of `acq_rel` or `seq_cst` (an exchange, a compare-exchange by its success order, a `fetch_*`, `test_and_set`, `++`, `--` or a compound assignment of `std`'s atomics, the library's or an `atomic_ref`, and `std`'s free `atomic_fetch_*`, `atomic_exchange`, `atomic_compare_exchange_*` and `atomic_flag_test_and_set` with their `_explicit` forms; the order a constant or the default). A plain store ends no search, `seq_cst` included, nor an atomic's `=` or `clear()`: by the processors' mapping a read-modify-write with acquire and release is a full barrier to the stores around it (arm64's `swpal`, `casal`, `ldaddal`, or the loop of `ldaxr` and `stlxr` with the `dmb ish` the compiler adds for `seq_cst`; x86's locked instructions), while a `seq_cst` store on arm64 is `stlr`, the release store's instruction, which orders the stores before it and not the holder's drop after it (DESIGN 1409 point 3). A fence after the store in the same turn of a loop is on every path from it, and so is one after the loop, which orders every turn's stores; one only in the next turn is not on the path that leaves the loop. Listed at the store, kind `a store weaker than release unordered to the end`: decided where such a path calls no function the tool does not read (a call of `std`, of a builtin, of the tracked pointers' and the atomics' own operations, `make_tracked` and `detail::nonnull` aside), undecided where every such path passes such a call, whose body is not followed and may hold the fence or the ordered operation (the row's why names the first callee met). Where every path of the plain graph is ordered, the graph with exception edges is read: a path that leaves through a call that may throw (one not declared `noexcept`), or through a construction that may throw (a constructor neither trivial nor `noexcept`, a new-expression whose allocation or constructor is not `noexcept`: clang's graph gives these no edge, so the walk reads them as steps), and reaches the end, or a handler that returns, with no ordering step gives an undecided row of the same kind, the throwing callee in its why (whether it throws there is not read). A stored value that is a temporary made at the call (`l.head.store(make_tracked<Node>(k), …)`: the temporary `tracked_ptr` is gone at the end of the statement, before any fence after it) is listed whatever follows, kind `a temporary stored weaker than release`, decided; a `tracked_ptr<Derived>` a variable or a member holds, converted at the call, is that holder's store and is read as a named value is. A body clang builds no control-flow graph of gives an undecided row for each of its stores, so that the miss leaves a trace. An order that is no constant (a parameter forwarded) is not read, and its store not listed |
| M3 | A counted type where it must not live (RULES 3.6 e; DESIGN 1397, 1399; package 1401): the counted allocator counts plain memory whose release waits for a destructor the collector runs, and a block that lives for the process, or that a call takes and frees before it returns, only raises the count the trigger reads. In `sgcl/` and `src/`, a variable whose type holds a counted member by value (as M1 reads one: a `std` container of `detail::CountedAllocator`, `CountedPtr`, `CountedArray`, a class marked `// counted:`, in a struct's fields and bases, an `optional`, a `pair`, a `tuple`, an `array`, a `std` container's elements): in static storage (a namespace's, a class's static member at its definition alone, a function's `static`), kind `a counted type in static storage`; in `thread_local` storage, `a counted type in thread_local storage`; both decided; and the local of a function that is no coroutine (a lambda's included), kind `the local of a call that never suspends`, decided where it dies in the call, undecided where the function hands it on (a `std::move` or `std::forward` of it, a `swap` with it, a non-`const` lvalue reference parameter bound to it: its block may become a holder's), none where the function returns it. A reference or a pointer local is none, and what a reference reaches is not held: a lambda's capture by reference, a reference member |
| M4 | A coroutine's local in plain memory of the ordinary allocator across a suspension (DESIGN 1397, its first refinement; DESIGN 1399, decision (8); package 1401): a frame the library makes is a managed object, and what it holds in plain memory across a suspension waits for its end or, let go of, for its sweep, unseen by the trigger. In a coroutine of `sgcl/` or `src/` (a lambda's too): a local whose type allocates through the ordinary allocator (a growing `std` container, a `std::unique_ptr` with `std`'s deleter, a record holding one by value, as M1 reads a member; `detail::SmallVector`, its levels past the inline ones), declared before a `co_await` or `co_yield` of its own scope (the block, or the `for`, `if`, `while` or `switch` it is declared in), kind `a local across a suspension`; and a parameter of such a type taken by value by a coroutine whose body suspends, `a parameter across a suspension`; both decided, the suspension's place in the why. A counted local is none, and so is one whose scope ends before the suspension or whose only `co_await` is its own initializer, and one whose type, as written, a template parameter makes (`F f`, `std::vector<T>`): its user's, as M1 leaves such a field |
| M5 | A managed array without tracked words that one holder grows (RULES 3.6 e; DESIGN 1394, 1399, "what it reverses"; probe 1387's recipe; package 1401): such a buffer comes back only by a sweep, each growth's old block left to the next cycle, while counted plain memory gives it back at once and still tells the trigger. In `sgcl/` and `src/` outside the engine: a field whose type is one of the library's containers over a managed array (`vector`, `deque`, `dynamic_array`, `flat_map`, `flat_multimap`, `flat_set`, `flat_multiset`, `queue`, `stack`) or of its blocks (`detail::CharBuffer`, `TextBuffer`, `TextBlock`, `ElementBlock`), its elements holding no tracked word (nor one a `function`, an `any` or a `variant` keeps in storage of its own), and in a class template a field whose type the pattern writes dependent on the template's arguments left out (`sgcl::vector<T>`, a vector of a nested record of the template: the element is the template's user's, which may hold tracked words, as M1 leaves such a field); grown in a body that is no constructor and no destructor and does not build the holder (a local record by value the chain starts from, or a local owner its `make_tracked` made, also through a local reference bound to its member: the holder's construction) (`push_back`, `emplace_back`, `push_front`, `emplace_front`, `push`, `emplace`, `emplace_hint`, `insert`, `insert_or_assign`, `try_emplace`, `append`, `insert_range`, `append_range`, `prepend_range`, `push_range`, `resize`, `reserve`, `assign`, `assign_range`), reached as G6 reaches a field (a chain of members, a local reference or pointer bound to one); a record of the chain made with `make_tracked` in the unit, or held by value by such a record (in an array, an `optional`, a `pair`, a `tuple`, a container's elements, a base); the field's class no public class (a public value type's field is its program's); and the field never handed out as a slice in the unit (a call on it returning a `slice`, a `slice` made from it). One row a field, at its declaration, naming the holder and every function that grows or shrinks it. The kinds: `a managed array grown and shrunk while its holder lives`, decided, where a body also shrinks or clears it (`clear`, `clear_keeping`, `shrink_keeping`, `shrink_to_fit`, `pop_back`, `pop_front`, `pop`, `erase`, `truncate`, `drop_front`, a `swap` of it or with it, `vector<T>().swap(field)`; a `resize` is read as a growth alone, its size not known); `a managed array grown outside its constructor`, undecided, where none does: built once and kept (DESIGN 1399, decision (2)) or grown for its holder's whole life, which the unit does not tell |
| T5 | The collector's access the thread sanitizer sees to a record a mutator constructs, with no acquire before it (DESIGN 1381; the review of package 1381, R3-F1 and R4-F1; package 1401): a record in a page's slot is built by its maker's constructor on a mutator thread (a `Pointer`'s constructor writes its word plainly), which no act the sanitizer sees orders before the collector where the mutator did nothing in the library after it; the collector reads such words by hidden reads (`os::load_word`, a weak cell's `collector_word()`), and an access the sanitizer sees is a race report unless the collector told it the order first (`SGCL_TSAN_ACQUIRE` of the word whose value it read). In the engine's units: in the collector's code (the member functions of `detail::Collector` and the lambdas in them), a `load`, `store`, `store_no_update`, `exchange`, `compare_exchange_*` or `fetch_*` of a `Pointer` member or of a weak cell's `target`, through a chain of members from a variable that reaches a slot's record — one initialized from a `pointer_of()` call (through casts), one initialized or assigned from a word read from such a record (`list` from `os::load_word(&node->link)`, `last` from `list->gather_last.load(…)`), a parameter of a function or lambda of the unit called with a `pointer_of()` result — unless the function's text before the access holds `SGCL_TSAN_ACQUIRE(` naming that variable or one it was reached from (read as text: the macro stands under `#if defined(SGCL_TSAN)`, which the lint's build does not define). Kind `a collector's access a sanitizer sees, unordered for it`, decided |
| W7 | A guard on a mutex member held across a call that takes the same member again (package 1437; package 1433's two self-deadlocks of ssh): a thread lock a thread takes twice waits for ever, and so does a task that takes an async lock it holds. In a body of `sgcl/` or `src/` (the engine's too; a lambda's body read as its own, a generic lambda's not), a hold of a mutex that is a member of a record — a field or a static data member whose class has `lock()` and `unlock()` (std's `mutex`, `timed_mutex`, `shared_mutex`, the library's `ParkLock`, `SlotLock`, `async::mutex`, `async::shared_mutex`, a class of its own with the two; not std's recursive mutexes, nor a guard), named through `.`, `->` and members of members, an element of an array or container member (`shards[i]`, the key `Record::shards[]`) or a local reference bound to one — held by a local `std::lock_guard`, `std::unique_lock`, `std::scoped_lock` or `std::shared_lock` (not with `defer_lock`; with `try_to_lock` or `adopt_lock` a hold that takes nothing), by a guard of the library a `co_await m.scoped_lock()`, `scoped_lock_shared()` or `m.scoped_lock().wait()` gave, or by a statement `m.lock()` or `m.lock_shared()`; held from its statement to the end of its block or to a statement of that block that lets it go (the guard's `unlock()` or `reset()`, the member's `unlock()` or `unlock_shared()`; a guard's `lock()` holds it again; one inside a block within the hold, a branch's, ends it for the rest of that block alone, and in a switch's body only up to the next `case` or `default` label). Listed: within the hold, a call that reaches a take of the same member — a guard, a `lock()`, `lock_shared()`, `scoped_lock()` or `scoped_lock_shared()` call or `std::lock` that blocks — through the calls of the library's functions the unit holds the body of (a lambda called, a template's instantiation; a coroutine called makes its task and is not followed, a coroutine awaited runs now and is), and past the unit by the summaries every unit prints of the definitions another unit calls without their body, which the driver joins; and a second take of the same member in the hold itself. "The same member" is its declaration, `Record::field` (a template's field by its pattern), not the object. One row a call, at the call, naming the holder, the member, the callee and the way to the take; the guard's place and the take's stand in `why`. The kinds: `a call that takes the member again` and `a second guard on the same member in the body`, decided in the unit; `a call of a function of another unit that takes the member again`, decided by the driver (the plugin, one unit, gives the first two) |
| W8 | A managed allocation or a root made under a lock a destructor the collector runs takes (RULES 3.8; DESIGN 684, 1243; package 1506): the allocation may wait for a collection, whose sweep runs that destructor, which waits for the lock the allocating thread holds. In a body of `sgcl/` or `src/`, a hold of W7's form (a mutex member or static data member, by a guard or a `lock()`, to its release or its block's end) during which the body calls the library's `make_tracked`, a maker's `make_tracked_…` or `_make_array`, or constructs, copies or moves a `root_ptr` (each takes a cell; also a call of a `std` container's `push_back`, `push_front`, `push`, `insert`, `emplace…`, `try_emplace` or `insert_or_assign` whose element holds one, which constructs it in the container), directly or through the unit's calls, where the same member is taken by a destructor of D3's set (a user-written destructor of a class some unit makes managed), directly or through the unit's calls. The kinds: `a managed allocation under a lock a destructor of the unit takes`, decided in the unit; `a managed allocation under a lock a destructor of another unit takes`, decided by the driver, every unit printing the members its swept destructors take with the way from the destructor to the take, which the row names (the least by name where several units print one; the plugin gives the first kind). It cannot see a take or an allocation inside a function of another unit, a growth whose path a test of the room rules out (W8 reads every path: a `push_back` after a test of `capacity()` counts), a lock that is a local or a namespace variable, nor a destructor only a test makes managed. A channel's send under a lock is listed where the allocation lies on an inline way of the headers (the requeue of a receiver onto the waiters' queue, `ChannelState::_requeue -> Waiters::push`); the wake of a task from a thread that is no worker allocates the scheduler's node in the scheduler's own unit and is not seen. W8 compares a lock by its member, not by its object: a member mutex a destructor takes only on the dying object itself (`std::lock_guard g(m);` in `~T()`) gives rows that are no deadlock, since no thread holds a dying object's own lock (`descriptor.cpp`'s two rows); telling them apart needs the object of each hold, a take on `this` in the destructor matched only against holds of the same object, which the reading of declarations cannot give; a lock type counting the allocations made under it (DESIGN 1243) would see them all at run time, and waits on the freeze of core |
| G7 | A size from input in a sum or a product compared after the arithmetic (RULES 5, "The group rules"; DESIGN 1267; package 1506): in a body of `sgcl/` or `src/` of net, encoding, codec, compress, txt, office or io, a comparison (`<`, `<=`, `>`, `>=`) one side of which is a sum or a product of integers (also a local made by one or grown by `+=` or `*=`) with an operand that comes from input, where the arithmetic may wrap: a sum no wider than its widest operand as written (before the promotions), a product whose operands' widths together pass the result's. "Comes from input" to the tool: an element of an array, pointer or container of bytes or characters read by `[]` or `*`, a call of a reader of integers (a name beginning `read`, `load`, `get`, `take`, `decode`, `parse`, `peek` or `pull` that also names a width or a form: `be`, `le`, `u8` to `u64`, `uint`, `int`, `varint`, `leb`, `vlq`; or one named `be16`, `le32`, …), and a local made or assigned from either, in the order of the body. Not listed: an operand the body compared alone before the statement, a comparison inside `detail::checked`, `fits` or an overflow builtin, a constant expression. Missed: a size read into a field and used in another function, a parameter carrying a peer's size from its caller, a reader whose name says neither width nor form, a sum compared in a callee, a subtraction that wraps below zero, and every path the order of the source does not show |
| S9 | A descriptor, a user or group id or a signal number as a bare integer in a public declaration (RULES 4, "Types"; DESIGN 1243; package 1506): a parameter or a result of an integer type (not `bool`, a character or an enumeration) of a public function of `sgcl/` (public as for S1), by its type's spelling (`uid_t`, `gid_t`, a typedef named for a descriptor or a signal), by its name (a word `fd`, `fds`, `descriptor`, `sockfd`, `uid`, `gid`, `signal`, `sig`, `signo`, `signum`, or `user` or `group` before `id`), or by a call of the system its body gives it to in a slot of one (the descriptor of `read`, `write`, `close`, `fcntl`, `ioctl`, the socket calls and the rest; `kill`'s and `raise`'s signal; `chown`'s, `setuid`'s and `getpwuid`'s ids). A `uid` or `gid` known by its name alone in a namespace `imap` is a message's identifier (UID, UIDVALIDITY) and is not listed. Missed: a name that says none of these and reaches the system only through a function of the library, a member of a struct a public function takes, an id carried in a template parameter's type |
| W9 | A thread lock held across a `co_await` or `co_yield` (RULES 3.10; package 1506): in the body of a coroutine of `sgcl/` or `src/` (not a lambda's body inside it), a local guard of `std` (`lock_guard`, `unique_lock`, `scoped_lock`, `shared_lock`; not with `defer_lock`; declared, or made by a functional cast, `auto g = std::unique_lock(m);` or `{m}`) over a lockable that is no lock of `sgcl::async`, or a statement `m.lock()` or `m.lock_shared()` of one, whose hold (to its block's end, or to the statement that lets it go: the guard's `unlock()` or `reset()`, the object's `unlock()`) spans a suspension; the row stands at the suspension and names the hold. W6 lists a thread's waiting form in a coroutine (a guard of `std` over an `async::mutex` among them, whose `lock()` blocks the worker), W7 a member mutex held across a call that takes it again, neither a `std::mutex` held across a suspension. Not seen: a guard handed out of the block or kept in a member, a lock a callee holds across its own suspension, a suspension inside an awaited call's own body |
| P5 | A text parameter reaching the system as a path or a name with no NUL test (RULES 5, "Checks"; package 1506): a text parameter (`string_view`, a string, a slice of characters, `const char*`) of a public function of `sgcl/` whose text reaches, in its body or through the functions of the unit it is handed to, a call of the system that takes a path or a name (`open`, `stat`, `mkdir`, `unlink`, `rename`, `opendir`, `realpath`, `readlink`, `execve`, `posix_spawn`, `dlopen`, `shm_open`, `getaddrinfo`, `getpwnam`, `setenv`, …: the list in the tool's source) as its text (the parameter, its `data()` or `c_str()`, a local made of it, a path joined from it by `+`, or a local it is joined into by `+=`, `append` or an assignment), where no function on that way calls io's `detail::nul_inside` on it. A way through io's own entry points holds: each tests at its entry, and a call of one is no call of the system. Not seen: a way through a function of another unit, a text kept in a member and used by another function, a path built by another way (`detail::StringBuilder`, a `format`, a buffer written through `data()`), a call of the system through a pointer, a test by another name, and the test's place in the order (a test after the call counts) |
| P6 | A place inside the program's value kept across a call that runs the program's code (RULES 3.5; DESIGN 1502, 1514; package 1517), in a body of `sgcl/` or `src/` outside the engine that names a type's table (`ValueOps`, `MapperTable`, `MapperEntry`, `MapperAccessor`), not a coroutine. The holders, each a kind: `a place found here`, a local of a pointer type made by a place operation of the table (a call through its field `element_of`, `element`, `value`, `alternative`, `emplace`, `emplace_alternative`, `get_place`, `set_place` or `byte_data`), by a `MapperEntry`'s `at` of a place, a cast or an offset of one, decided; `a place given by the caller`, a parameter of a pointer to `void` (or a local made from one) that a call of the unit gives a place found in a container, followed through the unit's calls, and a lambda's `const void*` parameter (an element, an entry's value or a getter's value handed to it), decided, and none where every call of the unit gives the program's root object (`&v`) or a held one (`get()` of a tracked word); `a place a caller of another unit gives`, such a parameter of a function no call of the unit reaches and another unit may call (its linkage, its address taken), undecided, so that the gap is counted; `a frame's field`, a field of a pointer to `void` of a local record (`fr.p`), killed only by an assignment to it or to the record, decided where the function sets it from a place, else undecided; `places gathered in a container`, a local container of pointers to `void` into which `push_back`, `emplace_back`, `insert` or `push` puts a place, read by an index or by a range-for's loop variable; `a count read before the event`, an integral local or field set from the table's `count`, used in a comparison that a path then follows to an `element_of` or `element` with no `count` read again; and `an entry core gathers in key order`, a call of the table's `for_each_entry_in` with `EntryOrder::sorted_plain` whose callback may run the program's code (decided where its body runs it): core gathers the places of a map of the library's keys before it calls back, a form for a callback that runs nothing of the program (DESIGN 1511), listed at the call; core's key order itself (`for_each_entry` with `true`, `for_each_entry_in` with `EntryOrder::sorted`) holds each entry's node and passes over one the program's code erased, holds an immutable map's version whole, finds each entry again by its key, or copies the entries (package 1511), refuses the one map type it can do none of these for (package 1550), and is no row; after it, such a row means a walk not moved onto that iteration. `an element core's iteration hands out`, a call of the table's `for_each`, or of its `for_each_entry` whose order is `false` (the map's own order: core gathers nothing but keeps its iterator across the callback), whose callback runs the program's code, listed at the call, undecided: a vector's or a deque's growth leaves core's iteration on the old block, which the walks avoid by walking a vector, a deque and a fixed array by index (DESIGN 1502), and a list's, a set's or a map's own element erased, or a hashed set's or map's growth, is core's limit (DESIGN 1510); core's checked walks are no row (a call by another name): `for_each_entry_checked` (package 1562) holds a node map's nodes in the map's own order, an entry erased meanwhile passed over, and on every map calls the walk's test after each call of the program's code it makes, before it touches the map again; `for_each_checked` (DESIGN 1563) holds a node container's nodes, walks a vector, a deque and std's random-access containers by index with the count read again, holds an immutable container's version, and calls the test after each element; a concurrent container, std's node containers and a program's own range stay on their own iteration with the test after each element; a callback that runs nothing of the program gives none, a key's `to_text` run with core's iterator on its own entry included; which container the call walks is a value at run time. An event, a call that runs the program's code: a call through a pointer to a function (a table's field, but the observers entry 1502 point 2 trusts, const queries of the program's type the walks read as running nothing of it: `is_empty` (the coordinator's word, package 1517), `has_value`, `value`, `index`, `alternative`, `inner`, `key`, `get_bool`, `get_int`, `get_uint`, `get_double`, `number_text`, `pointer_of`, `get_place`, `set_place`; a local's, a parameter's), the call operator of `sgcl::function` or `std::function`, a virtual not final, a callee declared outside `sgcl` and `std` (the program's: a type's `to_json`, a lambda the program gave), and a call of a function whose body makes one (16 calls deep, a program's code further down unseen; an answer below yes read while a caller of the function was still being read, or cut by the depth, is kept for no later walk, so the rows do not depend on the order the walks ask in; the bodies of `std` and of the engine are not read: the engine runs nothing of the program while the walk waits, and the constructor `make_tracked` runs is no call expression); undecided where the body lies in another unit and the function takes a table, a pointer to a function or a `function`; a table's `emplace`, `emplace_alternative`, `make`, `adopt` or `stage`, which builds a value of the program's type, is named in its row as a construction: such rows are the inventory of the readers' stated limit (their constructors uncounted until core's value operations let a walk see them, entry 1510's class), not defects; the operations of `KeptWay` (src/encoding/detail/kept_way.cpp: a link put or taken back, a place found again through the observers, a std vector's element by its index, the library's own iteration where `found_by_position` allows it), whose bodies P6 does not read either. What core calls decides, never the value's kind (DESIGN 1536, pitfall 35): a container's `count`, `element_of`, `element` and `byte_data` are events, undecided and followed into no callee, where no container decision of the closed list (`container_class`, `found_by_position`, `own_code`) in the body names the same table, since a program's own range runs its `size()`, `begin()` and iterator there; a callback handed to core's iteration (`for_each`: a program's range's iterator; `for_each_entry`: a key that is not a string, an integer or a boolean runs its `to_text` before its entry) or to a getter (core's `emit_entry` and `emit_value_form`, an accessor's `get`: the getter runs before it, the value's destructor after it, so the call is an event for what follows it) is entered after the program's code: `a place a callback's context carries`, a field of a pointer to `void` of the record its context points to (`x.p`, `x->p`), read before a held form, undecided; and a place of the calling body the callback captures by reference and reads before a held form, listed under the place's own kind, decided only for an accessor's `get`; core's iteration itself is listed only where its callback may run the program's code (`for_each`, the map's own order, `sorted_plain`); core's held operations of DESIGN 1511 (`for_each_held`, `for_each_held_entry`, `held_in`, `hold_version`) are observers, running no code of the program. `value`, `pointer_of`, `key` and `index` are trusted for a program's own pointer, optional or variant type too: there the assumption could fail. Listed where a path of clang's control-flow graph reaches a use of the holder from just after the event (the same statement's later operand, the loop's next turn, a mark taken from the place after the event) with no kill on it. The held forms, the kills: an assignment to the holder (the place found again: by its index with the count read again, from a mark taken before); a local declared again, a record's fields with it; a record, a local or a parameter by reference, handed to a call by a reference or a pointer that is not const (its fields written there: protobuf's `Tail` filled by `_open_message`), the event's own call included, which leaves the record fresh; a place handed by a reference that is not const to a pointer to `void` (json's `_container_stays(x.container, place)`, `written_representation(..., vp)`), which the callee finds again and writes, its stale value read there only as a value; the call of a local lambda whose body assigns the holder, captured by reference (protobuf's `again()`); an assignment under an `if` whose condition reads a flag, where the path assigned or stepped that flag after the event (`if (moved) p = again(here)`, `if (i) …` after `++i`); a check of entry 1514, a call whose body in the unit throws `std::logic_error` (three calls deep, an answer cut by that depth never kept for a later call), or one of the closed list of checks whose bodies lie in another unit (GraphOpen's `check` and `_check`, KeptWay's `again_or_throw`), never a name alone, and a check under a flag that the event itself may set (a flag handed by a reference that is not const, or captured by reference by a callable the call is handed: the records' `ran`); a place made from a held tracked word; a comparison of a walk's epoch of the closed list, a count of the program's code it ran (`XmlMapper::_epoch`, sgcl/encoding/detail/xml_fields.h; avro's `OpenSteps::code`; the readers' `_ran` of `JsonTypedReader` and `JsonDomReader`, sgcl/encoding/json.h, and of `CborGraphReader`, sgcl/encoding/detail/cbor_graph.h, which a key callback compares from core's second call on), which asks whether code ran since the place was found, the place then found again or checked; a call of a walk's decision of the closed list (`runs_no_code` and `empty_runs_no_code`, src/encoding/detail/kept_way.h; `container_class`, `found_by_position` and `plain_record`, kept_way.cpp; avro's `own_code`, `quiet` and `library_key`; the graph tools' `graph_leaf`, `graph_reread`, `graph_runs_program` and `graph_keys_run_program`; arrow's `key_runs_code` and `plain_value`), the walk's own answer whether the step runs the program's code, and a condition that reads a flag set from one (json's `moved`, avro's `foreign`), also one set before the event; a `sorted_plain` iteration under such a condition is no row. The decisions are trusted: what each answers for a kind is the library's review against DESIGN 1536, not the tool's. The holder as an argument of a re-find of the closed list (`PbWriter::_again`, sgcl/encoding/protobuf.h; `PbJsonWriter::_again`, sgcl/encoding/detail/protobuf_json.h), which returns the place found again from the walk's anchor and reads its argument only as a value at the root, is no use. One row stands for a holder and a function, at its first use after the event; its detail names every other use an event of the function reaches with no kill, those after the events of other branches included (a switch's other kinds): the detail gives their number, `why` their places (`later uses at`), as the details carry no place, so that a fix of the first does not take the row while the others stand. A mark covers a P6 row only where it names P6, `// rules-lint: ok P6: <reason>` ([Marking an exception](#marking-an-exception)). Not seen: a place parked in a frame of an explicit stack and read in another call of the step function; a check is taken to cover every place, also one it never opened (the graph tools' R2-1); a decision or an epoch stops every path that reaches it, whatever step it answers for, and a callback's read is followed in the order of the source, not by its paths; any assignment of a flag arms its guard, a wrong one too; a place reached under two names or through a field of `this`; a count handed in as a parameter; a lambda's body as part of its function (it is a function of its own); a typed reference, pointer, iterator, span or view into a container (P4 holds maps); the constructors and destructors of the program's types (no call expression); a body of another unit, joined by no driver step; a place a walk hands to a filling operation of core's that runs the program's code before core writes through the place (`read_elements`' element setters, `take_entries`' and `merge_entries`' key `from_text`, a comparison inside an element's insertion: the use is core's own typed reference inside the event, the form of the critical findings of the readers' views and the open values, both fixed by hand); and core's own walks over its own typed references (core's plain functions over places, such as `setter_thunk`, are read as any body) |
| K6 | A secret coded as text by a coder that is not constant-time (RULES 3.17, 6; DESIGN 1484, 1579, 1582; package 1583), in a body of `sgcl/` or `src/` outside the engine and outside crypto's coder: a call of a coder whose argument carries a secret's bytes, or whose value goes into a secret form. encoding's codecs read a table at an index a character or a value chooses (`Radix`'s `_values[c]` and `_symbols[v]`), which an observer of the cache can read back; `crypto::detail::ct_text` (src/crypto/detail/ct_text.h, through net's src/net/detail/secret_base64.h) computes each one by masks, and is the form. The coders, named in the detail with their kind: `encoding's codec`, a method of a class of encoding that declares `family::binary_text` (`base64`, `base32`, `hex`, `ascii85`, `quoted_printable`), of its provider `mixin::binary_text`, or of a class nested in one (the stream forms: an encoder's `write`, a decoder's `read`), called on such an object (a module's own, `base32::standard.without_padding()` kept in a constant) or statically (`hex::encode`), its queries aside (a size, a form of the codec, `encoder_to`, `close`); `encoding's radix codec`, a function of encoding one of whose parameters is a `Radix` (the forms of `encoding/detail/codec.h` a module reaches with a `Radix` of its own); `a table of its own`, a function of the library whose body reads a constant alphabet (a string literal, or a constant array, pointer, `std::array` or view of 16, 32 or 64 characters, `char` or `char8_t`: sixteen bytes compared, an address's, are none) at an index that is no constant, an alphabet of 16 symbols under a name that says no coder only where the read stands under no branch (an `if`, a conditional, a `switch`, or a guard before it in its block that leaves, `return`, `continue` or `break`) whose condition reads the element the index codes: a variable of scalar type in the index (a character, an integer, an enum: `c`, `b`), a loop's counter aside, or a subscript of the index by its own base and index (`s[i]`); a pointer, an array, a span or a container is no element, so a test of the buffer (`if (secret == nullptr) return;`, `if (secret) { … }`) leaves a dump a table: hex digits read under such a branch are an escape of text (a percent, URL or JSON escape, which codes some characters only), and are no coder; a dump of every byte (the TLS key log's `log_key`) is a table whatever its name; `a wrapper of a coder`, a function of the library whose body hands a coder the tree decides, three calls deep through the bodies the unit holds, one of its parameters or a local made from one, where its value is text or bytes (also in an `expected` or an `optional`) or its name says a coder (a form writing into a parameter); a function of another value is one only where it hands a coder of the kinds above itself (not another wrapper) a parameter, or a member, an element or a view of one (`log_key`'s overload handing on `s.bytes`), not a value computed from it (a hash, a MAC, an assembled request: a request sent or a signature checked is none, its own calls read where they stand); a call of a wrapper is weighed by the arguments that reach its coder alone (pkcs8's `decrypt_traditional` codes the DEK-Info's hex, not its password); `named as a coder`, a function whose name holds `base64`, `base32`, `base16`, `b64`, `b32` or `hex` as a word and whose body reaches none of crypto's constant-time coders three calls deep, or lies in another unit, or that hands its parameter, in a wrapper's form, only to such a function: a branch on a character (imap's former `base64_value`) has no form the tree tells apart from a constant-time one, so its rows are undecided. A function of crypto's constant-time coders (`ct_text`, and JOSE's `b64url_*` of `crypto::detail`, src/crypto/detail/jose_text.h, which computes each character and value by masks too) or of `std`, and one outside `sgcl`, is no coder. What carries the secret is K2's carry, the one definition (a secret form, a view or a copy of one, a byte or text parameter or field K1's vocabulary names, what a local takes from them in the order of the source; a call's result computed from them, a MAC under a key, only may), and two sources K2 does not read, each a variable of a byte or text type whose bytes are a secret's wherever it stands in the body: one a secret form takes later (handed to a secret form's constructor, assignment or non-const method, or copied into a secret form's storage by `copy_bytes`, `move_bytes`, `memcpy`, `memmove`, `std::copy` or `std::copy_n`), and one the random source fills (`crypto::random::fill` and `bytes`, `crypto::detail::drbg_fill`). A call whose value (text or bytes, not a count) initializes a variable of a secret form or of the first source, or goes into a secret form's constructor, assignment or a function's secret result, has a destination that is a secret. The kinds name what made the bytes a secret's: `a secret`, `random bytes`, `bytes a secret form takes later`, `into a secret form`; a row is decided where an argument surely carries them (or the destination is a secret) and the coder is no name alone. A lambda's body is read with its function, whose name the row carries, and again as a function of its own. One row a call. A mark covers a K6 row only where it names K6, `// rules-lint: ok K6: <reason>` ([Marking an exception](#marking-an-exception)). What it does not follow is its limit, under [What it does not cover](#what-it-does-not-cover); its rows over the tree and how one is settled, [below](#the-code-of-package-1583) |

A run with `--info` over the units of `compress::gzip` and `io::exec` gives these lines of the two codes (the H1
line cut after its first detail: it has a detail for each of the four coroutines of `io::command`, the fourth counted
as `(+1 more)`; the M1 line of the gzip writer's state cut after the first member it names). The compress streams are
one-word handles, so their coroutines write their states and none is an H1 finding:

```text
== H1 a value type whose coroutine writes it (not a one-word handle): 1 (1 marked) [information]
  sgcl/io/exec.h:256: [marked] sgcl::io::command: the coroutine sgcl::io::command::_co_combined_output (src/io/exec.cpp:798), returned by sgcl::io::command::async_combined_output(), writes sgcl::io::command::_capture_combined() (src/io/exec.cpp:799): out assigned (src/io/exec.cpp:706) ; …
== M1 a plain member that grows in a managed object: 1 (1 info) [information]
  src/compress/detail/stream_state.h:300: [info] field sgcl::compress::detail::DeflateWriterState<sgcl::compress::detail::GzipFormat>::_deflater : std::unique_ptr<sgcl::compress::detail::Deflater> holding std::vector<unsigned char> in sgcl::compress::detail::Deflater::_window; … | made managed: sgcl::compress::detail::DeflateWriterState
```

The exceptions the rules make themselves are never reported. For B1: `sgcl/core/detail/bytes.h` and `src/core/detail/bytes.cpp`, which are the byte copy, move and fill everything
else calls, `sgcl/crypto/secure_zero.h`, and the fills (`memset`) of the engine's files, `sgcl/core/detail/os.h` and
`src/core/detail/os.cpp` among them. For S1: the types a language or standard protocol requires in a signature
(`coroutine_handle`, `suspend_always`, `suspend_never`, `noop_coroutine_promise`, the comparison categories,
`memory_order`, the `in_place` tags, `from_range_t`, `default_sentinel_t`, `initializer_list`), `nullptr_t`, the size
and integer typedefs, `std::byte` (the same type as `sgcl::byte`), the aliases of `sgcl/core/aliases.h` (`optional`,
`pair`, `error_code`, …) and of a module's own `sgcl/<module>/aliases.h` (math's `complex`), and the `std::shared_ptr`
of `to_shared`. An alias declared anywhere else is read through:
`using handler = std::function<void(int)>` in a public header makes a parameter `handler h` an S1 finding, as
`std::function` written there would be. A signature is read in its template as written, not in an instantiation.

### Text, elements and bytes parameters

V5 to V10 decide in which form a public function should take a parameter from what its body does with it, on the
syntax tree. Each use of the parameter is followed up its expression while the value still carries the text or the
elements — for V8 and V9 the container itself, a copy, a slice, a span, a `std::vector` or `std::array` made from
them, a pointer to an element, an iterator — through casts, temporaries, `?:`, `std::move`, a member call whose result
carries them (`data()`, `begin()`, `as_slice()`, `as_span()`), a local initialised or assigned from them, and a callee
whose body the unit holds, to five calls deep. A callee's answer is kept per parameter when no recursion closed
outside its walk (through a call still being walked above it), and served only where a walk made there would give
the same answer: one the depth limit did not cut, at a depth where the deepest call its walk reached stays within five
calls; one the limit cut, at its own depth alone; neither while a function its walk entered is being walked again. So
no parameter's answer depends on the order in which the unit walks its functions. A function is walked once per
parameter, and again only where its kept answer cannot serve: at most once more per depth where the limit cuts it.
An answer whose walk met a recursion closing above it is not kept, so a helper inside such a recursion is walked at
each call that reaches it, as before answers were kept, within the five calls of depth. Outside a recursion no
function is walked once per call site: the fixture `src/fan.cxx`, eight calls a level and five levels deep, takes 12
walks, where a walk per call site took 14045. V10's walk keeps its answers the same way.

A use of an elements parameter reads where it ends in something that carries none of the elements: a size, a `bool`,
a comparison, an element (`operator[]`, `front()`, `*it`), a range-for, a number or a result of a function of `std`
that is no view of them, a callee that reads. It keeps at a member initializer, an assignment to anything but a
local, an insert (`push_back`, `insert`, `assign`, `append`, `emplace…`) into a container that is no local container
of the function's own — one reached through a pointer (an `->` call, a pointer local) or a parameter lives on past the
call; into a local container, the local's fate decides — a `return` or a `co_return` (a copy, a slice, a pointer or an
iterator into them outlives the call), the key of a map's non-const `operator[]`, a `throw`, a `co_await` or a
`co_yield`, a coroutine (its frame keeps the reference), a lambda kept (assigned, returned, a static, made into a
function that is assigned) and a callee that keeps. It is undecided at a callee whose body lies outside the unit, one
deeper than five calls or reached again through a recursion, a call through a pointer or a dependent name, a variadic
argument, an address taken, a braced list or a record of `std` made from them (a `pair`, a `tuple`, an `optional`), a
function of `std` that may store them through another argument (one of its other parameters a non-const lvalue
reference or a pointer to non-const that is no number: `std::swap`, `std::exchange`, `std::construct_at`), a
structured binding made from them (its bindings are not followed), a lambda handed to a call that is not `std`'s, and
every form the walk does not follow. A lambda called at once, kept in a local that is only called, or handed to a
function of `std` that runs it (an algorithm's comparator) runs inside the call, and its uses are read as the body's.
An undecided use makes the finding V9, as V6 and V7 count a form they cannot follow as kept: V8 is listed only where
every use was followed.

V10 follows its text, and the bytes made from it, the same way, and lists a parameter only where every use was
followed to bytes or to nothing. Bytes handed to a coroutine of the unit, or to a function that returns a task, are
kept, as the frame keeps them; text handed to one, text or bytes given to a function of `std` that may store them
through another argument, and a callee deeper than five calls leave the parameter out, never read. A V10 row asks
bytes for any text whose every use ends encoded or hashed, so a name, a key or a DN is listed too: its rows are read
for meaning before a signature changes.

Each unit answers for the bodies it holds: a function whose body the unit holds, and a template (a member of a class
template too) in each instantiation the unit makes, the form being the template's as written and the fate any
instantiation's. A unit that reads only a declaration answers V9 "undecided" weakly, `its body lies in another unit`
or `a template the unit does not instantiate`. The driver makes one answer per parameter from the answers of all the
units: the weak ones give way to any unit that read a body, then `keeps` when one unit keeps (one instantiation may
keep where another reads), else `undecided` when one could not decide, else `reads`, the finding V8 for `reads` and V9
for the other two. V10's answers are joined the same way and stay V10: a unit that holds the body of a callee taking
the bytes as a span may see it keep them where another unit, without that body, took the span as the read form. A run
over a part of the tree (`--only`, `--units`, `--changed`) joins the units it read alone, so a parameter whose body
lies in a unit it left out stays "undecided". The plugin gives a unit's own answer, and nothing for a function whose
body the unit does not hold.

Not listed by V8 and V9: a parameter by value (a sink, RULES 4 "Parameters"); the containers' own members and headers
(a member of `vector`, `dynamic_array`, `array`, `inplace_vector` or `slice`, a friend defined in one, and any function
of `sgcl/core/vector.h`, `dynamic_array.h`, `array.h`, `inplace_vector.h` and `slice.h`); the providers (the namespace
`mixin`, `sgcl/core/mixin/`); the operators but `()` and `[]`; an override, whose base's signature decides; deleted
and defaulted functions; the containers of `std`, which are S1's; `detail` and the classes named as detail
types; a parameter whose type is a template parameter (`const T&`, even where a unit makes `T` a `vector`); and a
parameter whose element holds a tracked word and whose function needs the container itself: it calls on the
parameter, or on a reference to it, a member a span does not have — `capacity()`, `max_size()`, `get_allocator()`,
`owner()` or one that changes the size (`reserve`, `resize`, `push_back`, `insert`, `erase`, `assign`, `clear`,
`swap`, `append`, …) — in its body or in a callee given it by reference. A unit with the body that leaves a parameter
out tells the driver so, which drops what the other units said of it. With an element that holds no tracked word the
same call leaves the parameter listed and is named in its finding: the exemption is for tracked elements alone.

The rows of `--json` for V8, V9 and V10 carry, beside the fields of every row, `function` (the qualified name),
`param`, `type` (the parameter's type as written), `answer` (`reads`, `keeps` or `undecided`) and `form` (the form
asked), and for V8 and V9 `why` (where it keeps, or why it is undecided), `weak` (`"1"` when no unit read the body,
else `"0"`) and `needs` (the member a span lacks that the function calls, empty when none). `params` holds these
fields for every parameter of the line, the row's own being the first of them by function and name.

V8, V9 and V10 add about 5 % to the whole tree's user CPU at `-j 4`: 884 s for 3157 s of user CPU without them
(1828 units, under a load of 15–19), 1007 s for 3317 s with them (1833 units, under 10–27), a rough figure, since
the two runs differ in their tree and their load. Keeping each callee's answer costs nothing that shows on the tree:
an earlier form of the walk took 1150 s for 3550 s with it and 1140 s for 3538 s without it, run side by side under a
load of 19–27. The driver's peak memory is 1.54 GB each time.

On the tree of 1833 units, the codes of text and elements list V5 8 lines, V6 163 (one marked), V7 114, V8 75 (80
parameters, every one read), V9 143 (104 kept and 39 undecided: 19 a callee whose body lies outside every unit that
read the function, 9 a call through a pointer or a dependent name, 5 a lambda handed to a call that is not `std`'s, 3
deeper than five calls, 1 a `std::pair`, 1 a template no unit instantiates, 1 another form) and V10 25 (25 parameters:
16 read, 9 kept), 248 parameters of V8 to V10 in all; V4 finds nothing. One answer moved when the walk stopped
depending on the order of a unit's functions: the parameter `items` of `txt::list::list`, kept before, is undecided,
deeper than five calls. The lines of a run with
`--info` over the two units of the fixtures that read `sgcl/fixture/elements.hxx`, `src/elements.cxx` with the bodies
and `src/elements_user.cxx` without them, a few of each code:

```text
== V8 an elements parameter of one container type only read (its form span<const T>): 12 (12 info) [information]
  sgcl/fixture/elements.hxx:25: [info] sgcl::fixture::sum_of(values): a const vector<int> & parameter the function only reads: its form is span<const int> (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:30: [info] sgcl::fixture::max_of(values): a const slice<int> & parameter the function only reads: its form is span<int> where it writes the elements, span<const int> where it only reads them (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:34: [info] sgcl::fixture::room_plain(values): a const vector<int> & parameter the function only reads: its form is span<const int>; it calls capacity(), which a span does not have (RULES 4 Bytes and elements in, DESIGN 887)
  ...
== V9 an elements parameter of one container type kept or undecided (its form the family and the span): 24 (24 info) [information]
  sgcl/fixture/elements.hxx:46: [info] sgcl::fixture::holder::holder(values): a const vector<int> & parameter the function keeps (a member initializer): its form is the family beside the span, const req::declares<family::elements<int>> auto& + span<const int> (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:58: [info] sgcl::fixture::into_pointer(s): a const slice<const byte> & parameter the function keeps (push_back into out): its form is the family beside the span, const req::declares<family::bytes> auto& + span<const byte> (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:60: [info] sgcl::fixture::swapped(s): a const slice<const byte> & parameter, undecided whether the function only reads it (handed to std::swap, which may store it through another argument): span<const byte> if it reads, the family beside the span if it keeps (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:62: [info] sgcl::fixture::bound(s): a const slice<const byte> & parameter, undecided whether the function only reads it (a structured binding): span<const byte> if it reads, the family beside the span if it keeps (RULES 4 Bytes and elements in, DESIGN 887)
  ...
  sgcl/fixture/elements.hxx:72: [info] sgcl::fixture::maybe_keep(values): a const vector<T> & parameter the function keeps (by sgcl::fixture::store_ints: assigned to element_store().kept): its form is the family beside the span, const req::declares<family::elements<T>> auto& + span<const T> (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:77: [info] sgcl::fixture::elsewhere(values): a const vector<int> & parameter, undecided whether the function only reads it (sgcl::fixture::outside_count, whose body lies outside the unit): span<const int> if it reads, the family beside the span if it keeps (RULES 4 Bytes and elements in, DESIGN 887)
  sgcl/fixture/elements.hxx:78: [info] sgcl::fixture::declared_only(values): a const vector<int> & parameter, undecided whether the function only reads it (its body lies in another unit): span<const int> if it reads, the family beside the span if it keeps (RULES 4 Bytes and elements in, DESIGN 887)
  ...
== V10 bytes carried in a text parameter (its form span<const byte>): 7 (7 info) [information]
  sgcl/fixture/elements.hxx:117: [info] sgcl::fixture::checksum(data): a const string & parameter whose text the function uses only as bytes: bytes carried in a text type, read: its form is span<const byte> (RULES 4 Bytes and elements in, DESIGN 1030)
  ...
  sgcl/fixture/elements.hxx:126: [info] sgcl::fixture::note::note(text): a string_view parameter whose text the function uses only as bytes: bytes carried in a text type, kept: its form is the bytes family beside the span, const req::declares<family::bytes> auto& + span<const byte> (RULES 4 Bytes and elements in, DESIGN 1030)
  sgcl/fixture/elements.hxx:129: [info] sgcl::fixture::bytes_to_task(text): a string_view parameter whose text the function uses only as bytes: bytes carried in a text type, kept: its form is the bytes family beside the span, const req::declares<family::bytes> auto& + span<const byte> (RULES 4 Bytes and elements in, DESIGN 1030)
```

The same header read from `src/elements_user.cxx` alone (`--only elements_user`): the bodies it holds are read — the
inline ones and the templates it instantiates, `maybe_keep` in an instantiation that only reads — and every other
parameter is "undecided", its body lying in the unit the run left out, `room_of`'s among them, which that unit
exempts; `note(text)` reads, the span constructor that keeps its bytes having its body in the other unit:

```text
== V8 an elements parameter of one container type only read (its form span<const T>): 3 (3 info) [information]
  ...
  sgcl/fixture/elements.hxx:72: [info] sgcl::fixture::maybe_keep(values): a const vector<T> & parameter the function only reads: its form is span<const T> (RULES 4 Bytes and elements in, DESIGN 887)
== V9 an elements parameter of one container type kept or undecided (its form the family and the span): 35 (35 info) [information]
  ...
  sgcl/fixture/elements.hxx:106: [info] sgcl::fixture::room_of(nodes): a const vector<tracked_ptr<element_node>> & parameter, undecided whether the function only reads it (its body lies in another unit): span<const tracked_ptr<element_node>> if it reads, the family beside the span if it keeps (RULES 4 Bytes and elements in, DESIGN 887)
  ...
== V10 bytes carried in a text parameter (its form span<const byte>): 1 (1 info) [information]
  sgcl/fixture/elements.hxx:126: [info] sgcl::fixture::note::note(text): a string_view parameter whose text the function uses only as bytes: bytes carried in a text type, read: its form is span<const byte> (RULES 4 Bytes and elements in, DESIGN 1030)
rules_lint: 1 units (1 unit) in 1 s (configure 0 s), 1 new, 0 baselined, 0 marked, 0 fallback, 0 by a new road; per code: S1=1 S2=3 V8=3 V9=35 V10=1
```

### The codes of the escape probe

K2, H3, K3, K4, L1, E5, M2, P2 and S4 list, on the syntax tree, the forms that the defects a review let through at the
close of a stage took where no code listed them (DESIGN 1039, 1042). They are information, as every code is when it
comes: listed with `--info`, counted apart, never failing a run, and written into no row of the baseline by
`--update-baseline`. Which of them become gate codes is decided later, once their rows over the tree have been read
against the rule each serves (DESIGN 1050).

Each of their findings carries four named values beside its detail: `name`, the qualified name of the function or the
class; `kind`, which form of its code it is (the kinds of [the table](#the-codes)); `answer`, `decided`, or
`undecided` where the syntax tree cannot tell; and `why`, the reason of the answer, with the place it rests on where
there is one (`a default-constructed handle holds no state (the dereference at src/escape.cxx:32)`, `the entry it cites
may hold the measurement`). The details of H3, K3 and L1 name no `file:line`, their places standing in `why`, so lines
added above a finding leave it the finding [the progress check](progress_check.md) matched before, by its code, file
and details. The text of a run and the plugin print the detail alone; the four values are in the rows of `--json`,
which keep the values of every unit that gave the finding under `items`, and give at the row's top the values of one of them: of the kind most of the units gave (never chosen by how the kind
is spelled), a decided one first. The row's answer is joined over those units: `decided` when one of them decided it,
as the unit that holds the body or the definition does, else `undecided`. A run over a part of the tree joins the units
it read, so a finding that only a unit it left out decides stays undecided there. A unit that holds the body and finds
nothing gives no row, so it cannot clear the undecided rows of the units that saw a declaration alone ([what it does
not cover](#what-it-does-not-cover)).

On the tree of 6b30b02cb, 1841 units, with the tool in its final form (the author's run of 2026-11-06), the nine
codes list 967 lines: K2 45 (a local, 37 undecided; a parameter, 2 undecided; a record holding a growing buffer, 1
decided and 5 undecided), H3 357 (an out-of-line method, 170 and 1; a word handed to a coroutine, 167 and 4; a method
reached untested, 4 and 3; a helper reached untested, 8 decided), K3 46 (kept past `close()`, 14 and 4; no `close()`,
28), K4 6 (an unzeroed form, 3; text as `secret_bytes`, 3), L1 34 (no literal constructor, 1 and 26; not explicit, 1
and 4; a throw not `bad_expected_access`, 2), E5 28 (a getter, 23 undecided; an operator, 1 and 4), M2 261 (a
fixed-size `unique_ptr`, 24; a mark without a measurement, 4; a mark citing a DESIGN entry, 233, undecided), P2 188
(raw addresses beside a tracked owner, 74; an iterator, 35; and 79 `void*` fields, 63 alone and 16 beside a tracked
owner) and S4 2 (pieces in an `expected`, 1; in a `vector`, 1); every row of K4, P2 and S4 is decided. P2's `void*`
rows are an inventory more than breaches of RULES 3.5 — handles of `dlopen` and `mmap`, function pointers, the keys of
task-local values and of a graph's identities, the contexts of callbacks — and are read apart from the raw addresses.
By module: net 542, encoding 95, office 64, crypto 44, core 42, sim 39, io 28, compress 27, slog 23, codec 21, async
16, txt 15, math 8, immutable 2, concurrent 1. The findings of the gate codes over the tree are the same with the nine
codes as without them (2789 rows, alike in code, file, state and details).

On the tree as it stands since conservative-stack's 21c8ffe3a, the packages merged since that run made part of those
rows go: the handles of AMQP, JSON-RPC, LDAP, NATS, SFTP, SNMP and gRPC, the simulation's world and async's
supervisor now answer an empty handle before they reach the state. That tree's count is an estimate, not a run of the
whole tree: a run over the 250 units of the library in the modules the merge changed, its rows compared with the
whole-tree run's in the 106 files of `sgcl/` and `src/` the merge changed, gives 89 rows where that run gave 278 (H3
24 where 204, K3 7 where 8, M2 36 where 40, P2 7 where 11, K2 15 as before), so about 778 rows, H3 about 177 of them.

Package 1271 read the rows of the three secret codes in crypto, compress and office (DESIGN 1271). Three were defects,
fixed: the D-Bus writer and reader of the Secret Service client, and the text an OpenPGP text signature is checked
over. The verifier's row went with its fix; the client's two stay listed, since the zeroing growth lies in another
unit, and are marked. Every other row is marked too, with what its bytes are and where the secret part goes instead,
two of them rows the fixes brought to light: thirty-one marks. A run of the tool as it stands over the library's 792 units, on conservative-stack's
7aa79da4b with the package's files (2026-11-12), lists in those modules K2 24, K3 4 and K4 3, all marked. Left over
the tree, every one in net: K2 22 (a local, 1 decided and 18 undecided; a parameter, 2 undecided; a record holding a
growing buffer, 1 decided), K3 36 (kept past `close()`, 16 decided and 2 undecided; no `close()`, 18) and K4 3 (text
as `secret_bytes`, 3).

Package 1340 read net's rows (DESIGN 1340). The holders whose `close()` left a secret behind were fixed:
- the gRPC channel, the event source, the reverse proxy and the S3 client take their client's settings once, and
  close them with the pool's protection spaces of the same credentials;
- snmp's client, agent and trap receiver, and acme's manager and test server, zero their keys at `close()`;
- ssh's key exchange is let go of once its keys are installed.

Four rows went with those fixes, and the three conversions return `secret_text`. Every other row is marked with what
its bytes are and where the secret part goes instead. A run of the tool over net's 265 units, on conservative-stack's
33ed237b0 (2026-11-13), lists these rows:
- K2 22: a local, 1 decided and 18 undecided; a parameter, 2 undecided; a record holding a growing buffer, 1 decided;
- K3 34: kept past `close()`, 11 decided and 3 undecided; no `close()`, 20;
- K4 0.

Every row is marked, fifty-five marks in all, but one: K2's `src/net/s3/types.cpp:329`, an SSE-C key's base64 put in
a request field, left as a defect for a package of its own.

The run of the whole tree of conservative-stack's 985fb26d6 (2026-11-12) left H3 21 rows outside `src/compress/sevenzip.cpp`
and H4 4 rows, which package 1274 read (DESIGN 1274). Of H3's, the nine of `sim::failure` were the one empty handle among
them: its observers now throw `std::logic_error` at the call. The other twelve stand at handles that are never empty,
whose default constructor makes the state in a unit the row's unit does not hold (`content_line`, `icalendar`,
`vcard`, `json_path`, JSON-RPC's `methods`, MTA-STS's `cache`, `supervisor`): each is marked with that reason; and at
`compound_file_writer`, whose constructor made its state in its body, not in its member's initializer, which H3 reads:
it now makes it there, and the four rows go. Of H4's, the tests construct `sim::failure`, HTTP's `recovery` and
`slog::logger` empty and use them; `managed_frame` (`core`, frozen) stays for core's list. What is left of the two
codes is that row and the rows of `src/compress/sevenzip.cpp`, which wait for a package of `compress`.

The lines of a run with `--info` over the unit of the fixtures that holds them, `src/escape.cxx` with its header
`sgcl/fixture/escape.hxx` (a few lines of each code; the lines of P1, S2, M1 and V7 the same unit gives left out):

```text
== K2 a secret's bytes in a block freed or grown unzeroed (src/): 13 (13 info) [information]
  src/escape.cxx:311: [info] sgcl::fixture::k2_push: a local out (std::string) takes a secret's bytes and grows, freeing blocks unzeroed: it grows in a loop (push_back) (its parameter password)
  src/escape.cxx:380: [info] sgcl::fixture::k2_new_array: a heap state b (unsigned char[]) takes a secret's bytes and is freed unzeroed (its parameter key)
  src/escape.cxx:477: [info] sgcl::fixture::k2_login: a record holding a growing buffer l (sgcl::fixture::K2Login holding std::string sgcl::fixture::K2Login::_request) takes a secret's bytes and grows, freeing blocks unzeroed: it grows after taking them (add) (its parameter password)
  src/escape.cxx:512: [info] sgcl::fixture::k2_cut: a local user (std::string) takes a secret's bytes and grows, freeing blocks unzeroed: it grows in a loop (+=) (its parameter response)
  src/escape.cxx:548: [info] sgcl::fixture::k2_mac: a local out (std::string) takes a secret's bytes and grows, freeing blocks unzeroed: it grows after taking them (+=) (its parameter key)
  ...
== H3 an empty handle's state dereferenced before a test: 11 (11 info) [information]
  sgcl/fixture/escape.hxx:42: [info] sgcl::fixture::empty_handle::async_count hands its word to the coroutine sgcl::fixture::empty_handle::_co_count() before any test of it
  sgcl/fixture/escape.hxx:151: [info] sgcl::fixture::chain_handle::async_size hands its word to the coroutine sgcl::fixture::chain_handle::_co_outer() -> sgcl::fixture::chain_handle::_co_inner() before any test of it
  src/escape.cxx:31: [info] sgcl::fixture::empty_handle::size dereferences the state of an empty handle before any test of it
  src/escape.cxx:127: [info] sgcl::fixture::misc_handle::by_helper dereferences the state of an empty handle through sgcl::fixture::escape_read() before any test of it, reached untested from the entry sgcl::fixture::misc_handle::by_helper
  ...
== K3 a secret its holder keeps past close(): 6 (6 info) [information]
  src/escape.cxx:148: [info] sgcl::fixture::KeepsState::password, a secret of the state of sgcl::fixture::keeps_key, is neither zeroed, reset nor cleared by sgcl::fixture::keeps_key::close
  src/escape.cxx:181: [info] sgcl::fixture::DropState::key, a secret of the state of sgcl::fixture::drop_key, is neither zeroed, reset nor cleared by sgcl::fixture::drop_key::close
  src/escape.cxx:221: [info] sgcl::fixture::K3LaterState::key, a secret of the state of sgcl::fixture::k3_later_key, is neither zeroed, reset nor cleared by sgcl::fixture::k3_later_key::close
  src/escape.cxx:237: [info] sgcl::fixture::OpenState::password, a secret of the state of sgcl::fixture::open_key, which has no close(): no end of the work to check
  ...
== K4 a secret handed out by a conversion in a form nobody zeroes: 2 (2 info) [information]
  sgcl/fixture/escape.hxx:289: [info] sgcl::fixture::key_holder::to_pem returns string, which nobody zeroes: a secret of sgcl::fixture::key_holder handed out
  sgcl/fixture/escape.hxx:290: [info] sgcl::fixture::key_holder::to_string returns text as secret_bytes (its form secret_text): a secret's text
== L1 a parse without its literal constructor, or a literal constructor of the wrong form: 7 (7 info) [information]
  sgcl/fixture/escape.hxx:325: [info] sgcl::fixture::no_literal has parse(string_view) and no explicit constructor from the same text and arguments
  sgcl/fixture/escape.hxx:373: [info] sgcl::fixture::bool_deleted's literal constructor from a string_view has no deleted bool_deleted(std::nullptr_t) beside it
  sgcl/fixture/escape.hxx:387: [info] sgcl::fixture::doc_node's constructor beside parse(string_view) is not explicit
  ...
== E5 a broken precondition's throw reached from a noexcept operator or getter: 5 (5 info) [information]
  sgcl/fixture/escape.hxx:409: [info] sgcl::fixture::e5_value::value (a getter, noexcept): calls sgcl::fixture::e5_value::checked, which throws std::logic_error
  sgcl/fixture/escape.hxx:412: [info] sgcl::fixture::operator== (an operator, noexcept): calls sgcl::fixture::e5_value::checked, which throws std::logic_error
  sgcl/fixture/escape.hxx:419: [info] sgcl::fixture::e5_value::count (a getter, noexcept): calls the [[noreturn]] sgcl::fixture::e5_fail, whose body lies in another unit
  ...
== M2 a fixed-size plain member of a managed object, or a plain mark naming no measurement: 6 (6 info) [information]
  sgcl/fixture/escape.hxx:471: [info] field sgcl::fixture::M2Record::fixed : std::unique_ptr<sgcl::fixture::M2Fixed>, 32 bytes | made managed: sgcl::fixture::M2Record
  sgcl/fixture/escape.hxx:475: [info] field sgcl::fixture::M2Record::bare : std::vector<int> | a plain: mark naming no test or measurement (a small table)
  sgcl/fixture/escape.hxx:486: [info] field sgcl::fixture::M2Templ<sgcl::fixture::M2Fixed>::counters : std::unique_ptr<sgcl::fixture::M2Templ<sgcl::fixture::M2Fixed>::Counters>, 64 bytes | made managed: sgcl::fixture::M2Templ
  sgcl/fixture/escape.hxx:497: [info] field sgcl::fixture::M2Inner::counters : std::unique_ptr<sgcl::fixture::M2Fixed>, 32 bytes | made managed: sgcl::fixture::M2Outer, held by value
  ...
== P2 raw addresses not zeroed by the destructor, or a void* field: 9 (9 info) [information]
  sgcl/fixture/escape.hxx:520: [info] sgcl::fixture::p2_bounds, beside its tracked owner, keeps raw addresses its destructor does not zero by a volatile store: _end
  sgcl/fixture/escape.hxx:547: [info] sgcl::fixture::p2_iterator, an iterator, keeps raw addresses its destructor does not zero by a volatile store: _p
  sgcl/fixture/escape.hxx:576: [info] field sgcl::fixture::p2_context::context : void *
  sgcl/fixture/escape.hxx:624: [info] sgcl::fixture::p2_derived, beside its tracked owner, keeps raw addresses its destructor does not zero by a volatile store: _begin, _end
  sgcl/fixture/escape.hxx:676: [info] sgcl::fixture::P2PositionIter, an iterator, keeps raw addresses its destructor does not zero by a volatile store: _current
  ...
== S4 pieces of a text returned as strings in a pair, tuple, optional or vector: 3 (3 info) [information]
  sgcl/fixture/escape.hxx:695: [info] sgcl::fixture::split_pair returns pieces of its text as strings in pair<string, string> (a piece is a string_slice of the same owner)
  ...
rules_lint: 1 units (1 unit) in 1 s (configure 0 s), 0 new, 0 baselined, 0 marked, 0 fallback, 0 by a new road; per code: P1=1 S2=1 M1=2 V7=1 K2=13 H3=11 K3=6 K4=2 L1=7 E5=5 M2=6 P2=9 S4=3
```

The row of `--json` of the finding at `src/escape.cxx:167`, whose close hands the state to a function no unit defines
(`items` holds one unit's values, the run having read one unit; written here on one line):

```text
{"code": "K3", "file": "src/escape.cxx", "line": 167, "details": ["sgcl::fixture::HandsState::key, a secret of the state of sgcl::fixture::hands_key, is neither zeroed, reset nor cleared by sgcl::fixture::hands_key::close"], "state": "info", "variants": ["plain"], "name": "sgcl::fixture::hands_key", "kind": "kept past close()", "answer": "undecided", "why": "a close hands it, the state or a lambda resetting it to a callee the unit does not see reset it (src/escape.cxx:176)", "items": [{"name": "sgcl::fixture::hands_key", "kind": "kept past close()", "answer": "undecided", "why": "a close hands it, the state or a lambda resetting it to a callee the unit does not see reset it (src/escape.cxx:176)"}]}
```

### The codes of DESIGN 1052

V11, V12, H4, H5, P4, R3 and K5 list the forms that the authors of the stage's fix packages proposed as codes of the
lint (DESIGN 1050, 1052). They came as information, as the codes of the escape probe did: listed with `--info`, counted
apart, never failing a run, and written into no row of the baseline by `--update-baseline`. Once their rows over the
tree had been read and the owner had seen their count by kind (DESIGN 1050), V11 and R3 became gate codes (DESIGN 1071
point 6, package 1076), R3 for its decided rows alone: a new finding of V11, or a new decided one of R3, fails the run
and is an error of the compile under the plugin, and `--update-baseline` writes their rows; an undecided row of R3 stays
information. V11 has no row on the tree; R3's one row is frozen in the baseline by hand, with
its owner note ([the baseline](#the-baseline)). V12, H4, H5, P4 and K5 stay information until packages clear their
rows.

Each of their findings, those of the two gate codes too, carries the four values of the escape probe's, `name`,
`kind`, `answer` and `why`, in the rows of `--json`, with the values of every unit that gave it under `items`, joined over the units as theirs are
([above](#the-codes-of-the-escape-probe)); the kinds are those of [the table](#the-codes). H4 and H5 are the whole
tree's ([running it](#running-it)): a unit that sees a handle's default constructor declared but not defined gives
H4 the kind `a handle whose default constructor lies in another unit`, and the row takes the kind of a unit that
holds the constructor's body.

The lines of a run with `--info` over the two units of the fixtures that read `sgcl/fixture/seven.hxx`,
`src/seven.cxx` with its bodies and `tests/seven_test.cxx` with the tests of its handles, given as a compile database
of those two units alone (`--cdb`, `--all-units`) with an empty baseline, so that the run is one of the whole database
and gives H4 and H5, and the findings of V11 and the decided ones of R3 are new and fail it, R3's undecided one listed
as information (a few lines of each code; the V6 line the same
units give, the marks of the other fixtures, which a run over two units finds without their findings, and the count of
the empty baseline's rows without a note, left out):

```text
== V11 a string by value kept by a constructor of a template (its form const string&): 3 (3 NEW)
  sgcl/fixture/seven.hxx:36: [NEW] sgcl::fixture::template_keeper::template_keeper<T>(name): a string taken by value as a kept-text parameter (its constructor keeps it): its form is `const string&` (RULES 4 Text in, DESIGN 962)
  sgcl/fixture/seven.hxx:45: [NEW] sgcl::fixture::callback_keeper::callback_keeper(name): a string taken by value as a kept-text parameter (its constructor keeps it): its form is `const string&` (RULES 4 Text in, DESIGN 962)
  ...
== R3 a timer or a ticker that keeps the object that made it: 5 (4 NEW, 1 info)
  src/seven.cxx:316: [NEW] sgcl::fixture::R3Self::arm: the timer of add_timer keeps the object that made it (this): RULES 3.4 holds it by weak_ptr
  src/seven.cxx:320: [NEW] sgcl::fixture::R3Self::arm_locked: the timer of add_timer keeps the object that made it (me (self.lock())): RULES 3.4 holds it by weak_ptr
  src/seven.cxx:329: [NEW] sgcl::fixture::R3Pool::put: the timer of add_timer keeps the object that made it (e->pool = me): RULES 3.4 holds it by weak_ptr
  src/seven.cxx:335: [info] sgcl::fixture::R3Pool::put_unknown: the timer of add_timer keeps the object that made it (e->pool = me): RULES 3.4 holds it by weak_ptr
  ...
== V12 a text parameter spelled const char* (its form string_view or const string&): 5 (5 info) [information]
  sgcl/fixture/seven.hxx:85: [info] sgcl::fixture::log_text(text): a text parameter spelled const char*: its form is string_view where the function reads the text, const string& where it keeps it (RULES 4 Text in)
  sgcl/fixture/seven.hxx:86: [info] sgcl::fixture::log_two(text): a text parameter spelled const char*: its form is string_view where the function reads the text, const string& where it keeps it (RULES 4 Text in)
  ...
== H4 a public handle no test constructs empty: 4 (4 info) [information]
  sgcl/fixture/seven.hxx:117: [info] sgcl::fixture::untested_handle: no test constructs it by its default constructor (RULES 7: a default-constructed object, each method working or reporting as its page says)
  sgcl/fixture/seven.hxx:144: [info] sgcl::fixture::assigned_handle: no test constructs it by its default constructor (RULES 7: a default-constructed object, each method working or reporting as its page says)
  ...
== H5 a public handle without a static_assert of req::handle in the tests: 3 (3 info) [information]
  sgcl/fixture/seven.hxx:117: [info] sgcl::fixture::untested_handle: no static_assert of sgcl::req::handle<sgcl::fixture::untested_handle> in the tests (RULES 4 Shape of types: a new handle joins the atomic protocol, asserted in its test)
  sgcl/fixture/seven.hxx:154: [info] sgcl::fixture::refused_handle: no static_assert of sgcl::req::handle<sgcl::fixture::refused_handle> in the tests (RULES 4 Shape of types: a new handle joins the atomic protocol, asserted in its test)
  ...
== P4 a reference, pointer or iterator into a map used after a call that may invalidate it: 20 (20 info) [information]
  src/seven.cxx:71: [info] sgcl::fixture::(anonymous namespace)::P4Holder::read: v (a reference) into entries is used after entries.erase(), which invalidates it
  ...
  src/seven.cxx:85: [info] sgcl::fixture::p4_erase: v (a reference) into m is used after m.erase(), which invalidates the erased element's
  ...
  src/seven.cxx:214: [info] sgcl::fixture::p4_local: b (a local iterator) into m is used after m.rehash(), which invalidates it
  src/seven.cxx:219: [info] sgcl::fixture::p4_local_insert: b (a local iterator) into m is used after m.insert(), which invalidates it when the table grows
  ...
== K5 a URL's text in an error message outside url_in_message: 8 (8 info) [information]
  src/seven.cxx:389: [info] sgcl::fixture::k5_text: the url's to_string() goes into the message of sgcl::fixture::fixture_error outside net::detail::url_in_message, which leaves a password out
  ...
  src/seven.cxx:395: [info] sgcl::fixture::k5_named: the text base_url goes into the message of sgcl::fixture::fixture_error outside net::detail::url_in_message, which leaves a password out
  ...
  src/seven.cxx:417: [info] sgcl::fixture::k5_half: the url's to_string() goes into the message of sgcl::fixture::(anonymous namespace)::half_helped_error outside net::detail::url_in_message, which leaves a password out
  src/seven.cxx:420: [info] sgcl::fixture::k5_hidden: the url's to_string() goes into the message of an error sgcl::fixture::(anonymous namespace)::helped_half builds outside net::detail::url_in_message, which leaves a password out
  src/seven.cxx:429: [info] sgcl::fixture::k5_copied: the url's to_string() goes into the message of an error sgcl::fixture::(anonymous namespace)::copied builds outside net::detail::url_in_message, which leaves a password out
rules_lint: 2 units (2 unit) in 1 s (configure 0 s), 7 new, 0 baselined, 0 marked, 0 fallback, 0 by a new road; per code: V11=3 R3=5 V6=1 V12=5 H4=4 H5=3 P4=20 K5=8
```

The row of `--json` of the finding at `src/seven.cxx:85`, a reference into a node map used after an erasure that may
have removed another element (written here on one line):

```text
{"code": "P4", "file": "src/seven.cxx", "line": 85, "details": ["sgcl::fixture::p4_erase: v (a reference) into m is used after m.erase(), which invalidates the erased element's"], "state": "info", "variants": ["plain"], "name": "sgcl::fixture::p4_erase", "kind": "a reference", "answer": "undecided", "why": "only the erased element's holders are invalid; which element, the tree does not tell (the call at src/seven.cxx:84, the use at src/seven.cxx:85)", "items": [{"name": "sgcl::fixture::p4_erase", "kind": "a reference", "answer": "undecided", "why": "only the erased element's holders are invalid; which element, the tree does not tell (the call at src/seven.cxx:84, the use at src/seven.cxx:85)"}]}
```

### The codes of DESIGN 1076

S5, R4 and V13 list three more forms (DESIGN 1076): a slice handed out of a container member whose elements its
owner's death destroys (the class DESIGN 1069 fixed at every site), a resource a function opens and leaves to the
collector on some path (the defects of DESIGN 1070), and a family and span pair without the form that keeps an
`expected` of a member passed whole (the owner's word on probe 1074, DESIGN 1078). They are information, as the codes
of the escape probe are: listed with `--info`, counted apart, never failing a run, and written into no row of the
baseline. Each of their findings carries `name`, `kind`, `answer` and `why`, joined over the units as those of the
escape probe are ([above](#the-codes-of-the-escape-probe)); the kinds are those of [the table](#the-codes). The same
package widened R3 and refined V12, both described in the table.

R3 reads a keep the maker makes and hands to a function that arms the timer with it. Where the unit holds that
function's body, it decides the call itself. Where the body lies in another unit, each unit says what it sees: the
unit that makes the call gives its row with the field `via` (`<callee>/<arity>#<index>`, the callee's qualified name,
its number of parameters and the parameter's index), and the unit that holds the callee's body prints a line
`{"timer_keep":"<callee>/<arity>#<index>"}` for each parameter it gives to `add_timer`'s keep. The driver keeps a
row with `via` only where a unit of the run printed that line, on a run of the whole tree and on one over a part of
it (`--only`, `--units`, `--changed`) alike, where the unit holding the body must be among those read; the plugin,
one unit, gives no row with `via`. V12 joins its units the other way: the unit that holds a function's body and finds
the pointer used as bytes prints `{"exempt":"V12",…}`, and the driver drops what the units that saw only a
declaration said of that parameter.

On the tree of ed9b57a2f (2026-11-07, 1909 units, the author's run), V11 gives no row and R3 one, frozen
in the baseline; V12 lists 30 parameters (a constructor 20, decided; a function 5, decided; an operator 5, 1 decided
and 4 undecided), the base tool 32 on the same tree, the two rows gone being a pointer beside its length; S5 none
(DESIGN 1069 moved every site to a buffer whose elements die with it); R4 10 (a path out without `close()`, 4 decided
and 1 undecided; a throw between open and close, 5 undecided); V13 51 (a function 45, a constructor 6, all decided),
47 of them the family and span pairs that package 1079 gives the form and 4 text pairs, a text family's form beside a
`string_view`. One decided row of R4 is false: a forked child that keeps the terminal it opened, on purpose, up to
its `exec` ([what it does not cover](#what-it-does-not-cover)).

On the tree of 3b02d0a31 (2026-11-12, package 1275, `--info --only` over the units of R4's rows), R4 lists 8 rows,
6 since a method of the open object is no throw. Of the 8, none is a leak. One is closed by another path:
`src/net/imap/maildir.cpp:87`, whose file goes into the result of `io::lock_file` and is closed by that result's
holder. Seven are false. Two of them went with the method of the open object (`src/net/ssh/keys.cpp:380`,
`f->fd()`; `src/slog/audit.cpp:756`, `f->read_at()`). Four are still listed as undecided throws, each a call of a
library function that throws only for a broken precondition the caller meets: `io::copy` over the library's readers
and writers at `src/compress/gzip.cpp:175` and `:229` and `src/compress/sevenzip.cpp:1535`, and the opening of the
compound file at `src/office/sheets.cpp:277`, whose `f->stat()` no longer counts. Telling them apart would take the
throws E4 finds in the callee's unit, which a run over every unit has (E7). The seventh is the forked child's
terminal at `src/io/exec.cpp:497`.

Under the library's precompiled header (DESIGN 1290) R4 gives the same rows. Its answer at a unit's own function
reads that function's body and E4's throws of what it calls, and the unit reads those throws from the held callees
its calls reach. A row at a line of a held header is the header's compile's, unless the unit defines a function that
line's code calls, in which case the unit walks whole. On the tree of 94f142152 merged with package 1275, the seven
units that hold R4's rows each take their own walk under the build's header. The plugin gives the same six rows
there, with the same details, as their plain compile and as the tool, `--info --only` over each unit
(`src/net/imap/maildir.cpp:87`, `src/compress/gzip.cpp:175` and `:229`, `src/compress/sevenzip.cpp:1535`,
`src/office/sheets.cpp:277`, `src/io/exec.cpp:497`).

The lines of a run with `--info` over the two units of the fixtures that read `sgcl/fixture/two.hxx`, `src/two.cxx`
with its bodies and R4's functions and `src/two_user.cxx`, which instantiates the header's `TwoQueueState` without the
body of the function its `push` hands the keep to, given as a compile database of those two units alone (`--cdb`,
`--all-units`) with an empty baseline, so that the two findings of R3 are new and fail the run (a few lines of each
code; the V6 line the same units give, the marks of the other fixtures and the count of the empty baseline's rows
without a note left out):

```text
== R3 a timer or a ticker that keeps the object that made it: 2 (2 NEW)
  sgcl/fixture/two.hxx:65: [NEW] sgcl::fixture::TwoQueueState<int>::push: the timer of add_timer, through sgcl::fixture::detail::TwoCore::arm(keep), keeps the object that made it (self.lock()): RULES 3.4 holds it by weak_ptr
  src/two.cxx:62: [NEW] sgcl::fixture::(anonymous namespace)::TwoLocal::go: the timer of add_timer, through sgcl::fixture::detail::TwoCore::arm(keep), keeps the object that made it (self.lock()): RULES 3.4 holds it by weak_ptr
== V12 a text parameter spelled const char* (its form string_view or const string&): 3 (3 info) [information]
  sgcl/fixture/two.hxx:90: [info] sgcl::fixture::two_reason(reason): a text parameter spelled const char*: its form is string_view where the function reads the text, const string& where it keeps it (RULES 4 Text in)
  sgcl/fixture/two.hxx:92: [info] sgcl::fixture::two_label(p): a text parameter spelled const char*: its form is string_view where the function reads the text, const string& where it keeps it (RULES 4 Text in)
  sgcl/fixture/two.hxx:93: [info] sgcl::fixture::two_unknown(p): a text parameter spelled const char*: its form is string_view where the function reads the text, const string& where it keeps it (RULES 4 Text in)
== S5 a slice of a container member whose elements die with their owner: 4 (4 info) [information]
  sgcl/fixture/two.hxx:41: [info] sgcl::fixture::two_names::all returns a slice of two_names::items (vector<string>), whose elements die with their container while the slice keeps only the buffer (detail::VectorRelease or detail::CollectedArray keep them)
  src/two.cxx:24: [info] sgcl::fixture::two_list::State::names_slice returns a slice of State::names (vector<string>), whose elements die with their container while the slice keeps only the buffer (detail::VectorRelease or detail::CollectedArray keep them)
  ...
== R4 a local made by an opening call with no close() on some path out: 12 (12 info) [information]
  src/two.cxx:135: [info] sgcl::fixture::r4_never: f, an object with close() made by sgcl::fixture::(anonymous namespace)::open(), is neither closed nor handed on on some path out of the function (RULES 3.13)
  src/two.cxx:171: [info] sgcl::fixture::r4_descriptor: fd, a descriptor made by ::open(), is neither closed nor handed on on some path out of the function (RULES 3.13)
  src/two.cxx:198: [info] sgcl::fixture::r4_opendir: d, a directory stream made by ::opendir(), is neither closed nor handed on on some path out of the function (RULES 3.13)
  src/two.cxx:203: [info] sgcl::fixture::r4_throws: f, an object with close() made by sgcl::fixture::(anonymous namespace)::open(), is left to the collector when a call between the open and the close throws (RULES 3.13)
  ...
== V13 a family and span pair without the form taking an expected of a member: 4 (4 info) [information]
  sgcl/fixture/two.hxx:100: [info] sgcl::fixture::two_keep(data): a member form beside span<const byte> without the form taking const expected<B, E>& of a member: an expected passed whole falls to the span form and is copied (RULES 4 Bytes and elements in)
  sgcl/fixture/two.hxx:127: [info] sgcl::fixture::two_write(text): a member form beside string_view without the form taking const expected<B, E>& of a member: an expected passed whole falls to the span form and is copied (RULES 4 Bytes and elements in)
  sgcl/fixture/two.hxx:131: [info] sgcl::fixture::two_trailing(data): a member form beside span<const byte> without the form taking const expected<B, E>& of a member: an expected passed whole falls to the span form and is copied (RULES 4 Bytes and elements in)
  ...
rules_lint: 2 units (2 unit) in 1 s (configure 0 s), 2 new, 0 baselined, 0 marked, 0 fallback, 0 by a new road; per code: R3=2 V6=1 V12=3 S5=4 R4=12 V13=4
```

The row of `--json` of the finding at `sgcl/fixture/two.hxx:65`, a call in `src/two_user.cxx`'s instantiation whose
callee's body only `src/two.cxx` holds (written here on one line):

```text
{"code": "R3", "file": "sgcl/fixture/two.hxx", "line": 65, "details": ["sgcl::fixture::TwoQueueState<int>::push: the timer of add_timer, through sgcl::fixture::detail::TwoCore::arm(keep), keeps the object that made it (self.lock()): RULES 3.4 holds it by weak_ptr"], "state": "NEW", "variants": ["plain"], "name": "sgcl::fixture::TwoQueueState<int>::push", "kind": "a timer keeping its maker", "answer": "decided", "why": "the kept word is the maker's own; sgcl::fixture::detail::TwoCore::arm gives its parameter keep to add_timer's keep (its body in another unit of the run)", "via": "sgcl::fixture::detail::TwoCore::arm/2#0", "items": [{"name": "sgcl::fixture::TwoQueueState<int>::push", "kind": "a timer keeping its maker", "answer": "decided", "why": "the kept word is the maker's own; sgcl::fixture::detail::TwoCore::arm gives its parameter keep to add_timer's keep (its body in another unit of the run)", "via": "sgcl::fixture::detail::TwoCore::arm/2#0"}]}
```

### The codes of DESIGN 1084

X3, G3 and G4 list three forms the reviews of the stage named (DESIGN 1084): written fields of a handle's state that
one cache line holds, which RULES 6 keeps apart; an accept loop of a server that makes a task for every connection a
peer opens before any limit is looked at; and a per-address share keyed by an address that may be IPv4 mapped into
IPv6, so that one host counts as two (RULES 5, "The group rules"). They are information, as the codes of the escape
probe are: listed with `--info`, counted apart, never failing a run, and written into no row of the baseline. Each
of their findings carries `name`, `kind`, `answer` and `why`, joined over the units as those of the escape probe are
([above](#the-codes-of-the-escape-probe)); the kinds are those of [the table](#the-codes). The same package made S5
read the pieces a member's slice hands out, V12 read a pointer copied by a count of its own text as text, K5 read an
error made by braces or by an assignment into its field, and R4 take a reader or a writer made over the stream for
the stream itself, each in the table.

Two of them decide a row across units, as R3 does a keep handed to another unit's function. X3 reads which functions
write a field in the unit that holds them: a unit prints `{"field_written":"<file>:<line>"}` for every field of a
state its functions write, and the driver drops a row `a written field beside a read one` whose read field a unit of
the run printed. G4 follows a parameter to the unit's calls of its function: a unit that holds such a call prints
`{"key_given":"<function>#<index>"}` and decides the key by the call's argument, and the driver drops the undecided
row of a unit that saw no call. A run over a part of the tree keeps those rows where the unit that would drop them is
not read, and the plugin, one unit, gives neither.

On the library's units of 2026-11-07 (855 units, `--units lib --info`, the tree of aa230a10f), X3 lists 192 rows: 58
`two written atomics on one line` and 71 `two written fields on one line`, decided, and 63 `a written field beside a
read one`, undecided; 121 of them in `net`, 28 in `compress`, 11 in `io`. G3 lists 6: `a check only inside the
started task` for the MQTT broker, the NTS-KE server, POP3, SMTP and SSH's loop of remote forwarding (whose started
task refuses a channel past `max_channels` in `add_channel`, one call down), decided; and `no admission check` for
IMAP's server, undecided, its started task lying in another unit (by reading, it checks the limit and the address's
share inside the task). The other accept loops of `src/net` give none, each with a check before the start. G4 lists none: the one row
of the first run, SSH's, was fixed by package dtls-handshake-cap-ssh-unmap, and DTLS's key, made by a function of its
unit that unmaps in its body, is followed through that function's returns. R3 gives no row on the tree since package
1082 fixed the defect behind its one row; the baseline's entry for it matches nothing until `--update-baseline` drops
it.

The lines of a run with `--info` over the three units of the fixtures of the package, `src/later.cxx` (the bodies of
`sgcl/fixture/later.hxx` and a state of written fields), `src/later_user.cxx` (which writes a field of
`src/later_shared.hxx` that `src/later.cxx` only reads, so that its row is dropped) and `src/net/later_net.cxx`
(accept loops and place tables), given as a compile database of those three units alone (`--cdb`, `--all-units`)
with an empty baseline (the lines of V12, K5 and S5 the same units give, the marks of the other fixtures and the
count of the empty baseline's rows without a note left out), as the fixtures stood before package 1481, which added
G3's rows of a cap by a count's name, a callee's read before its check and a body joined across units (the later lines of
the file move down by them):

```text
== X3 written fields of a state on one cache line, or one beside a field read: 3 (3 info) [information]
  src/later.cxx:92: [info] sgcl::fixture::LaterState: served and closing, written by different functions, lie 8 bytes apart, on one cache line: pad them apart with config::cache_line_size (RULES 6)
  src/later.cxx:93: [info] sgcl::fixture::LaterState: cap, read and not written, lies 8 bytes from closing, which sgcl::fixture::LaterState::close writes: one cache line may hold both (RULES 6)
  src/later.cxx:97: [info] sgcl::fixture::LaterState: requests and drops, written by different functions, lie 8 bytes apart, on one cache line: pad them apart with config::cache_line_size (RULES 6)
== G3 an accept loop starting a task per connection with no admission check before the start: 8 (8 info) [information]
  src/net/later_net.cxx:73: [info] sgcl::fixture::later_net::g3_unchecked: a task is started per accepted connection (sgcl::fixture::later_net::serve_plain) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:79: [info] sgcl::fixture::later_net::g3_inside: a task is started per accepted connection (sgcl::fixture::later_net::serve_checked_late) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:121: [info] sgcl::fixture::later_net::g3_size_bound: a task is started per accepted connection (sgcl::fixture::later_net::serve_sized) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:133: [info] sgcl::fixture::later_net::g3_queue_bound: a task is started per accepted connection (sgcl::fixture::later_net::serve_plain) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:139: [info] sgcl::fixture::later_net::g3_elsewhere: a task is started per accepted connection (sgcl::fixture::later_net::serve_elsewhere) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:176: [info] sgcl::fixture::later_net::g3_try_other: a task is started per accepted connection (sgcl::fixture::later_net::serve_plain) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:198: [info] sgcl::fixture::later_net::g3_helper: a task is started per accepted connection (sgcl::fixture::later_net::serve_through_channels) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
  src/net/later_net.cxx:221: [info] sgcl::fixture::later_net::g3_unknown_call: a task is started per accepted connection (sgcl::fixture::later_net::serve_registered) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)
== G4 a place table of addresses keyed by an address not passed through unmap(): 5 (5 info) [information]
  src/net/later_net.cxx:229: [info] sgcl::fixture::later_net::Places::enter_alone: a PlaceTable<ip_address> entry keyed by the parameter a of sgcl::fixture::later_net::Places::enter_alone, which no call of the unit gives, an address not passed through unmap(): a dual-stack listener's IPv4 peer counts as another host than on an IPv4 listener (RULES 5, the group rules)
  src/net/later_net.cxx:232: [info] sgcl::fixture::later_net::g4_direct: a PlaceTable<ip_address> entry keyed by c.remote_address(), an address not passed through unmap(): a dual-stack listener's IPv4 peer counts as another host than on an IPv4 listener (RULES 5, the group rules)
  ...
rules_lint: 3 units (3 unit) in 1 s (configure 0 s), 0 new, 0 baselined, 0 marked, 0 fallback, 0 by a new road; per code: V12=4 K5=4 S5=3 X3=3 G3=8 G4=5
```

The row of `--json` of the finding at `src/net/later_net.cxx:79`, an accept loop whose started task checks the limit
once it runs, after a read of the connection (written here on one line):

```text
{"code": "G3", "file": "src/net/later_net.cxx", "line": 79, "details": ["sgcl::fixture::later_net::g3_inside: a task is started per accepted connection (sgcl::fixture::later_net::serve_checked_late) with no admission check between the accept and the start: a peer that opens connections makes a frame each (RULES 5, the group rules)"], "state": "info", "variants": ["plain"], "name": "sgcl::fixture::later_net::g3_inside", "kind": "a check only inside the started task", "answer": "decided", "why": "sgcl::fixture::later_net::serve_checked_late checks a count once it runs, after a read of the connection, in its body or one call down", "items": [{"name": "sgcl::fixture::later_net::g3_inside", "kind": "a check only inside the started task", "answer": "decided", "why": "sgcl::fixture::later_net::serve_checked_late checks a count once it runs, after a read of the connection, in its body or one call down"}]}
```

### The code of package 1135

T3 lists the form of the defect a review of the scheduler's work stealing let through (DESIGN 1135): a thief copied
the elements of a victim's ring, which the victim may null or overwrite meanwhile, before the compare-exchange on the
victim's head that would have made it their only reader, so that the copy's barrier could reach an object already
swept. It is information, as the codes of the escape probe are (DESIGN 1050 point 4: a new code enters as
information): listed with `--info`, counted apart, never failing a run, and written into no row of the baseline. Each
of its findings carries `name` (the function), `kind`, `answer` and `why` (the other object of the record a decided row's
function reaches, or that the tree cannot tell), joined over the units as those of the escape probe are
([above](#the-codes-of-the-escape-probe)); the kind is that of [the table](#the-codes). A row is decided or not by
what the function itself reaches, its own body alone: a function that reaches two objects of the record reads one it
does not own, while one that reaches a single object may be the owner of a ring only its thread writes, which the
tree cannot tell from a ring other threads write.

On the whole tree of 2026-11-10 (1951 units, `--info`, after package 1132 merged), T3 lists 1 row, marked: the
scheduler's pop of a worker's own ring, which only that worker writes and only it pops; the mark above the read in
`src/async/scheduler.cpp` says so (DESIGN 1149). The two decided rows it listed before, a copy and an assignment from
the victim's ring in the scheduler's steal, were the defect itself; package 1132's fix removed them. The slots beyond
an element (a member of an element, an element of an element, a reference bound to either) add no row there.

### The code of package 1149

E7 lists the forms three defects took past E4 (DESIGN 1149): net's handle operations throwing `std::logic_error`
under `noexcept` callers of other units (DESIGN 1100); `slog::rotating_file::open`, `noexcept`, calling
`async::signals()`, a header's inline function whose callee in another unit throws `std::system_error` (DESIGN
1139); and a handler of a sibling of `std::runtime_error` letting it through to a `noexcept` boundary. It is
information, as T3 is (DESIGN 1050 point 4): listed with `--info`, counted apart, never failing a run, and written
into no row of the baseline. Each of its findings carries `name` (the `noexcept` function), `kind`, `answer` and
`why`, joined over the units as those of the escape probe are ([above](#the-codes-of-the-escape-probe)); the kinds
are those of [the table](#the-codes). E4 and E5 read as they did before it: a site inside a `try` is E7's to judge,
never E4's, and E4 stays the gate code.

The summaries stay in the driver: a row of `--json` holds no dependency of its own, and a call the driver cannot
decide over a part of the tree (`--changed`, `--only`, `--units`), its function summarised by no unit of the run, is
dropped rather than listed undecided. A call of a function whose summary was cut is kept on every run: the cut is
known to the unit that cut it and to the driver, which spreads it to every summary that reaches a cut one past its
handlers and decides only by whole summaries. The plugin, which reads one unit, gives the throws past the handlers
alone.

On the whole tree of 2026-11-10 (1951 units, `--info`), E7 lists 25 rows: 24 of a call of a function of another unit
that throws, 1 of a throw no handler catches, and none undecided, none of a cut summary among them (the first run, before the functions of the system
under an `asm` label were left out, had 68 undecided, every one a call of the library's own declarations of Apple's
frameworks in codec, crypto and io). In 23 of the 24 the type thrown is `std::rethrow_exception`: an exception kept
as an `exception_ptr` (a wake walk's first error, a waited task's exception) and thrown again, whose type the syntax
tree does not hold, so E7 could not tell that a handler of `std::system_error` around it catches it. Such a row was
read one by one; since package 1481 E7 reads what the `exception_ptr` holds
([below](#the-rethrown-types-and-the-joins-of-package-1481)).

### The code of package 1234

W6 lists the calls a task makes of a thread's waiting form (DESIGN 1234): rule 1 of async, a task waits with
`co_await`, broken where the form's name is the thread's. In a pool of one worker, or with every worker so held, a
task that blocks on another task's step (a held mutex taken by `std::lock_guard`, a `receive().wait()` whose sender
is a task) never ends, silently, in a build with assertions too until the same package made each such form assert at
its call on a worker ([async: Waiting operations](../sgcl/async/README.md#waiting-operations)). The assertions catch
what runs; W6 lists what the source shows, a call never run included. It is information, as T3 and E7 are (DESIGN
1050 point 4): listed with `--info`, counted apart, never failing a run, written into no row of the baseline. It is
read in `tests/` as well as in `sgcl/` and `src/`, as D3 and V4 are: a test's coroutine is a program's. Its rows carry
the common fields alone; the detail names the coroutine and the form it calls.

On the whole tree of 2026-11-11 after the package's fix round (1975 units, `--info`), W6 lists 458 rows: 1 in
`sgcl/`, 158 in `src/` and 299 in `tests/` (net 264, async 18, encoding 8, sim 4, io 3, compress 2; the deliberate
calls of the package's tests among them). The 159 of the library are calls that cannot wait for another task or a
peer, read one by one in the package: 132 a `close()` beside `async_close()` (a connection's, whose socket's close
never waits and whose TLS writes its `close_notify` by tries; a listener's, which closes channels; a reader's of
crypto and hash), 14 a `write` (most into an HTTP response's buffer), 7 a `read`, 3 a `read_at` and 2 a `write_at`
of memory, of a regular file or of a few bytes, and 1, marked, the `close_write()` of the default `async_close_write`
of the transports whose half ends without a wait. Before the fix round the tree held no row of `close_write`, which
had no task form, while five coroutines of the library called it, over TLS a wait for the socket: a row W6 could
not give is a call it does not see. The rows of the tests are counted, not changed.

### The code of package 1270

G6 lists the stores a reviewer is to name under RULES 13 point 6 — every store, queue or table that a peer's requests
or an input fill, with its bound and one client's share of it (DESIGN 1040) — so that the list is the tool's, and the
check of each store a test's (DESIGN 1270). It is information, as T3, E7 and W6 are (DESIGN 1050 point 4): listed
with `--info`, counted apart, never failing a run, and written into no row of the baseline; it becomes a gate code
only on the owner's word after its count by kind. Each of its findings carries `name` (the field), `kind`, `answer`
and `why` (the function that grows it, and whether the library or the program calls it), joined over the units as
those of the escape probe are ([above](#the-codes-of-the-escape-probe)); the kinds are those of
[the table](#the-codes). Whether a record is a state is decided across units: every unit prints
`{"store_held":"<record>"}` for each record of the seven modules that its managed types hold, and the driver keeps a
row where a record of the field's chain is managed in a unit of the run or named by such a line. A run over a part of
the tree drops a row whose state only a unit it does not read makes managed, and the plugin reads its own unit alone;
under a precompiled header its compile of the header and its compile of the unit together give the rows of the
unit's plain compile ([above](#under-a-precompiled-header)).

On the library's units of 2026-11-12 (855 units, `--units lib --info`, the tree of 3b02d0a31 merged with
94f142152), G6 lists 584 rows, each once by file and line and each in both variants, the same stores as on the trees
of 5658b353b and 3b02d0a31: 511 with no compare of the store's size where it grows and 73 with one; 537 decided and
47 undecided; 458 in `src/` and 126 in `sgcl/`. Before the compare of a size meant one of its size (fix round 2 of
package 1270), any comparison reading the field counted and the same rows gave 457 and 127: 59 rows compared the
store otherwise (an iterator with its `end()`, an element), and 5 compared a local holding its size, which the
earlier form did not follow.

| Module | No compare, decided | No compare, undecided | Compared, decided | Compared, undecided | Rows |
|---|---|---|---|---|---|
| net | 281 | 26 | 45 | 1 | 353 |
| encoding | 98 | 9 | 11 | 2 | 120 |
| txt | 35 | 1 | 1 | 0 | 37 |
| office | 23 | 3 | 2 | 2 | 30 |
| io | 17 | 3 | 3 | 0 | 23 |
| compress | 14 | 0 | 6 | 0 | 20 |
| codec | 1 | 0 | 0 | 0 | 1 |

The lines of that run, `python3 tools/rules_lint.py --units lib --info`, for G6 (the first two rows and one of net's
shown):

```text
== G6 a store of a state that a peer's requests or input may fill (its bound and share in the module's table): 584 (584 info) [information]
  sgcl/compress/detail/bcj.h:214: [info] sgcl::compress::detail::FilterChain::_stages (std::vector<SimpleFilter>): grown by sgcl::compress::detail::FilterChain::add (push_back), no compare of its size there: a store a peer's requests or input may fill, with a bound and one client's share of it checked at n and 4n in its module's table of peer stores (RULES 5, the group rules; 13 point 6)
  sgcl/compress/detail/bzip2_encode.h:245: [info] sgcl::compress::detail::Bzip2Encoder::_mtf (std::vector<uint16_t>): grown by sgcl::compress::detail::Bzip2Encoder::_compress_block (push_back), its size compared there: a store a peer's requests or input may fill, with a bound and one client's share of it checked at n and 4n in its module's table of peer stores (RULES 5, the group rules; 13 point 6)
  ...
  src/net/mqtt/broker_state.h:265: [info] sgcl::net::mqtt::detail::BrokerImpl::retained (map<string, BrokerRetained>): grown by sgcl::net::mqtt::detail::broker_retain (insert), its size compared there: a store a peer's requests or input may fill, with a bound and one client's share of it checked at n and 4n in its module's table of peer stores (RULES 5, the group rules; 13 point 6)
  ...
```

Each of these rows has a row of its module's table of peer stores, `tests/<module>/peer_stores.cpp`, written over
`tests/common/peer_stores.h`: the field's name; where its units come from — `peer` (a peer's requests over time: a
server's, a client's or a session's state), `input` (one input the library reads: an archive's header, a pattern, a
document), `format` (one input, bounded by a field of the format, so that no input makes more) or `program` (the
program's own calls: a writer's records, a command's pipes); its bound and where it stands; one client's share of
it, or why none applies; the dimension its units grow — one store's size (one set of n members), the number of
stores (n sets of a member each) or both — and a check for each dimension it names. A `peer` or `input` row has
them: the check of one store fills ONE store from outside at n and at 4n units, the check of the stores makes n and
4n of them, since a check that grows the other dimension cannot fail for the store's own growth; a store whose size
the format or the library holds to a small constant (four filters an xz block, nine patterns a variable) grows in
the number of stores alone. Each check counts, never times (RULES 7, "Under load"): the work by the instructions
retired (`linearity::measure`, at most 6 times the work at 4n), the bytes kept per unit (`memory_linearity::measure`,
which counts managed memory in Debug alone: a Release run checks the work and the bound and prints that the bytes
were not measured), and the stated bound where the library refuses past it. A check's bytes per unit are the figures
of a Debug run, written beside it, times 1.5 for the peak and 1.25 for the bytes allocated; a known failure's bound
is taken from a truthful control (the same input uncompressed, the same reader without the failing path). A
`format` or `program` row has no check. A row whose store misses its bound or its share, or whose work grows faster,
names the defect in the `known` field of the check that sees it: that check must still see the failure, so the
table passes today, fails on a new failure, and fails when a fix lands until the row drops its mark (a mark on the
bytes is seen in Debug alone). Each row is a test of its own, named after the store; the ctest
`peer_stores_<module>` runs the module's table (`--gtest_filter=*PeerStores_*`, a cap of 600 s).

| Table | Rows | Input | Format | Program | One store | Stores | Both |
|---|---|---|---|---|---|---|---|
| `tests/codec/peer_stores.cpp` | 1 | 0 | 0 | 1 | 0 | 0 | 0 |
| `tests/compress/peer_stores.cpp` | 20 | 11 | 1 | 8 | 9 | 2 | 0 |
| `tests/io/peer_stores.cpp` | 23 | 8 | 0 | 15 | 7 | 0 | 1 |
| `tests/office/peer_stores.cpp` | 30 | 21 | 0 | 9 | 14 | 0 | 7 |
| `tests/txt/peer_stores.cpp` | 37 | 33 | 0 | 4 | 22 | 1 | 10 |

The last three columns count the input rows by the dimension they grow. The five tables hold 111 rows, none of a
store a peer's requests fill: an input row's store is filled by one input for one reader, whose share is the
input's own. No row carries a `known` mark today. The
memory file system's directories (`io::detail::MemoryNode::entries`) are a program row with no bound in the library:
a server the program runs over the tree bounds one request, not what a peer adds in all.

`tests/tools/peer_stores_test.py`, the ctest `peer_stores_test` (label `tools`, a cap of 1800 s, skipped with status 77
without LLVM), holds the lint's rows and the tables together. It runs the lint over the library's units
(`--units lib --info --json`, at `-j 4` unless `-j` says otherwise, about 5 minutes), since a part of the tree would
drop rows, or reads the JSON of such a run given as `--json`; a self-test of its matching runs first. It fails on a
G6 row of a module with a table that has no row there, on a row that names no G6 row (a store renamed or gone), on
two rows of one store, and on a G6 row of a module without a table that it does not name as owed. Owed are net, with
353 rows, and encoding, with 120: their rows are counted, never failing, until each module's table exists. On the
run above it exits with 0 and prints:

```text
peer_stores_test: 584 G6 rows; tables codec 1, compress 20, io 23, office 30, txt 37 (111 rows); owed encoding 120, net 353
```

```sh
python3 -I tests/tools/peer_stores_test.py
python3 tools/rules_lint.py --units lib --info --json /tmp/lib.json
python3 -I tests/tools/peer_stores_test.py --json /tmp/lib.json
ctest --test-dir build-rel -R peer_stores_ -LE tools   # the five tables, without the link
```

### The code of package 1391

T4 lists the form of the defect package 1377 fixed in the range builds of the sorted and hash containers (DESIGN
1377, 1390): a node linked by relaxed stores and then held by nothing but a local that goes at the iteration's end
and a raw pointer the next iteration overwrites, with no ordered operation of the thread after the stores, so that
the links could reach the collector after both holders had gone. The fix is a release fence after each node's links;
nothing guards the fence but this code: with one of the two fences taken out no test goes red, and T4 lists that
build. It does not guard the fence's place: a fence moved after the whole build, the form entry 1377 weighed and
dropped because every node's local has gone before it, gives no row, every path from a store passing it; which
holder goes last is the question T4 leaves open (below). It is information, as T3 is (DESIGN 1050 point 4): listed with `--info`, counted apart, never failing a run,
and written into no row of the baseline. Each of its findings carries `name` (the function), `kind`, `answer` and
`why`, joined over the units as those of the escape probe are ([above](#the-codes-of-the-escape-probe)); the kind is
that of [the table](#the-codes). The row of a store in a template stands at the template's line, one row for every
instantiation.

What it decides is the order alone: whether something ordered follows the store on every path to the function's end.
What it does not decide is which holder of the stored object goes last. A store with a fence after it gives no row
even where the object's last other holder went before the fence: the hash containers' build linked a bucket's new
dummy by a relaxed store and kept it in a local that ended with its `if`, before the iteration's fence, the bucket's
slot holding it from there by a plain assignment (safe, the slot's store being an ordinary store of a tracked word
with its barrier; since package 1391 the local lives to the fence, DESIGN 1390); T4 cannot see that case. And a row
whose stored object a longer-lived holder keeps (a field of the object that holds the structure, the source's own
state, a node the caller holds) is right as it stands, marked so, `// rules-lint: ok <who holds the stored object
and what orders the store>`. A call on the path is not followed: a fence or an ordered operation inside the callee
does not take the row away, which is then undecided and read by hand.

On the whole tree of 2026-11-13 (2030 units, `--info`, 455 s at `-j 8` for 3335 s of user CPU under a load of 5.4–7.9,
the driver's peak memory 1.92 GB), T4 lists 4 rows, every one marked, none in `sgcl/core/` or `src/core/`. Two are
decided: the first node of `concurrent::queue` (`link()`: the node is a field of the object that holds the queue, so
it is held as long as the queue) and the pop of `concurrent::stack` (an acquire success: the `next` stored stays
reachable from the head either way, as the new head or through the popped node the old head names). Two are
undecided, every path to the end passing a call: the chain of threads a walk of `async::broadcast` wakes (through
`WakeBatch::flush`; the subscriber stored is held by its waiting thread's subscription and by the list the walk found
it on, and the chain is read only after the release of its head's park) and the deadline of a `stop_source`
(`_arm`, through `add_timer`: the state stored is the source's own, `*this`'s `_s`, held through the call; the
seq_cst compare-exchange and fence after it order the store before that holder can go, a temporary source's
included; on the early return `d->cancel()` stores null over it). The fourth is not
among the three rows entry 1390 expected; the two range builds give none, their fences in place.

What it costs: the tool of the base, without T4, against the tool with it, over the 76 units of `src/concurrent/`,
`src/async/` and `tests/concurrent/` (the users of the headers T4 reads most), each unit's tool process timed alone,
A B A B at `-j 6` (2026-11-13, load 5.8–7.9): 75.0 and 75.2 s of CPU without it, 75.3 and 75.0 s with it, a
difference under the runs' own spread (0.4 %), so its share is not measurable at this scale. It reads a body's
graph only where the body holds such a store, and clang's graph of the few that do is small. The plugin of the
builds runs the same visitor after each compile, so what it adds there is the same per unit.

### The codes of package 1401

The counted allocator of plain memory (DESIGN 1399, 1400) counts into the collector's trigger the plain bytes whose
release waits for a destructor the collector runs; entry 1397 keeps everything else on the ordinary allocator. M1 and
M2 read the counted form as counted; M3, M4 and M5 list the places where one form stands for the other, and T5 the
form of the two races package 1381's review found in the collector's walk and check (DESIGN 1381, R3-F1 and R4-F1).
They are information, as T4 is (DESIGN 1050 point 4): listed with `--info`, counted apart, never failing a run, and
written into no row of the baseline. Each of their findings carries `name` (the variable, the field or the function),
`kind`, `answer` and `why`, joined over the units as those of the escape probe are
([above](#the-codes-of-the-escape-probe)); the kinds are those of [the table](#the-codes).

M3 and M4 are the two halves of entry 1397: a counted type where nothing the collector frees holds it (a static, a
`thread_local`, a call's own local), and the ordinary allocator where a managed object, a coroutine's frame, holds
the block across a suspension (the entry's first refinement: "temporary" means freed by a synchronous call before its
return). M5 is probe 1387's recipe for the members entry 1399 reverses, the arrays made managed so that the trigger
counts them: its decided rows are the arrays a holder grows and shrinks while it lives, the form the counted
allocator is for; its undecided ones may be built once and kept, which entry 1399 leaves managed (decision (2)), and
are read by hand. T5 decides the collector's code and a slot's record by their syntax, a member of `Collector` and a
variable reached from `pointer_of()`; it reads the acquire as text, the macro being compiled only under the thread
sanitizer.

On the whole tree of 2026-11-14 (2034 units, `--info`, 494 s at `-j 8` for 3477 s of user CPU under a load of
4.5–12.6, the driver's peak memory 1.93 GB) the codes list: M3 1 row, undecided (a local swapped into the caller's
counted string, `src/net/detail/wiping_text.h`); M4 602, every one decided, 569 of them in `net` (the rest in `io`
12, `compress` 11, `crypto` 5, `office` 3, `encoding` 2), most of them a `std::string` or a `std::vector` local of
a protocol's coroutine, whose length the tool does not know (a short string's characters lie in the object, in the
frame); M5 106, 23 decided and 83 undecided, in `encoding` 44, `txt` 17, `office` 16, `net` 9, `crypto` 6, `math` 6,
`codec` 3, `compress` 2, `io` 2 and `hash` 1; T5 2, both in the collector's weak-cell walk and
settling (`src/core/detail/collector.h`). M1 lists 9 rows where the base listed 13 and M2 253 where it listed 255:
the members package 1402 moved to counted memory (imap's lists and command buffers) are read as counted. Against
the plain-memory probe's table of members (probe 1387, its verdicts by reading), M5 lists 17 of its 24 members to
move (13 decided, 4 undecided: a shrink by a `resize` to a smaller size or in another unit), the other 7 already
counted; of the members the table keeps managed, M5 gives none as decided, and 44 as undecided, read by hand.
T4 lists 7 rows where the tool of the base listed 4, every one marked: a temporary stored (`skip_list.h`'s
`_link_node`) and two stores whose only unordered path is an exception's, `split_list.h`'s build (a constructor's
list, abandoned whole on a throw) and `concurrent::queue::push_range` (a chain never linked into the queue on a
throw; on the other paths a node's holder `end` goes by its next assignment, a release store that orders the link
before it, DESIGN 1377, 1390).

What it costs: the plugin of the base against the plugin with these codes, the compiler's CPU of five library units
(`src/core/collector.cpp`, `src/encoding/json.cpp`, `src/net/imap/server.cpp`, `src/async/stop_token.cpp`,
`src/encoding/xml.cpp`), each compiled without a plugin and A B A B, in two series under one-minute loads of 9–17: the
differences, from −5.6 % to +3.0 %, lie within the spread of one side's two compiles (up to 8 %), so the codes'
share is not measurable at this scale; the plugin itself adds about 5 % to a compile (`collector.cpp` 1.15 s without
it, 1.21 s with it).

### The code of package 1437

W7 lists the form of the two self-deadlocks package 1433 fixed in the ssh connection, which three reviews and every
test had passed (DESIGN 1433): a `std::lock_guard` on a channel's mutex `m` held across `post`, whose inline flush,
on a write the transport refused at once, ran the connection's failure, which locks every channel's `m` (`post` ->
`_flush_now` -> `_start_out` -> `_out_done` -> `fail_with`, four functions in two files, the third in another unit
than its callers in `client.cpp`); and `client::run` holding a channel's `m` while it called `close_channel`, which
locks `m` first. Both stood only on a failure path, which no test took until the package's own. It is information, as
T4 is (DESIGN 1050 point 4): listed with `--info`, counted apart, never failing a run, and written into no row of the
baseline. Each of its findings carries `name` (the function that holds), `kind`, `answer` and `why`, joined over the
units as those of the escape probe are ([above](#the-codes-of-the-escape-probe)); the kinds are those of
[the table](#the-codes).

What decides "the same mutex" is the member's declaration, never the object, which the syntax tree does not hold. So
a row is a candidate a reader decides, of three classes: a real way to a second lock of the same object, a defect; two
objects of one type taken in a fixed order (two channels, each before the other in no run), or a child under its
parent of the same type (a tree's node and its child), no deadlock; and a way no run can take (a branch the state
held excludes), no deadlock either. A row of the second or third class is marked
`// rules-lint: ok <the order, or why no run takes the way>`. A row of the first class is a defect of the library.

An `async::mutex` guard held across a `co_await` is RULES 3.10's form, not this code's in general: a task may hold
that lock while it waits. Where the same reach applies, W7 lists it: a task that holds an async lock and awaits a
coroutine whose body takes the same member waits for itself, as a thread does; so a `co_await` of a coroutine's call
is followed, under a lock of either kind. A coroutine called and not awaited, started by `go` or `spawn` or kept,
runs after the hold, on a worker, and is not followed.

The summaries stay in the driver, as E7's do ([above](#the-code-of-package-1149)): every unit prints, for each
definition another unit calls without its body, the members its unit's bodies reach (each by its shortest way) and
the functions of other units they call (the 64 nearest); a call under a hold whose way leaves the unit is a row of the
unit's that names those functions, which the driver decides from the summaries of the run, or drops. A run over a part
of the tree (`--changed`, `--only`, `--units`) decides such a row only where the units of the run hold the
summaries; the plugin gives none.

Over the tree at the base of package 1437 (`faeaa76e0`, the library, its variant of the simulation and the tests) it
lists 13 rows, every one marked, none a real way to a second lock of the same object: eleven of ssh's channel
lock, `post` called under it by the channel's window adjust, EOF, request and CLOSE (a way no run takes: the inline
flush's refused write returns before `_out_done`, the failure goes to `_fail_soon`'s task); `maildir_backend::rename`
taking two folders' mutexes (two objects, the source before the target, never the same folder: the target's absence
is checked first); and `async::detail::PoolState::put`, whose hold passes to `_put_slow`, which lets it go before
`_put_grown` takes the lock again. Two rows of the code's first form, an unlock earlier in the call's own branch
(`async::semaphore::_cancel`, the mqtt broker's share), went with the reading of a release inside a block. Every other
code lists the same rows with W7 as without it. The run of the whole tree took 4187 s of CPU, against 4487 s without
W7, within the run's spread. In the plugin, seven units compiled in three rounds without it, with the plugin of the
base and with W7's (`src/core/collector.cpp`, `src/async/stop_token.cpp`, `src/encoding/json.cpp` and `xml.cpp`,
`src/net/imap/server.cpp`, `src/net/ssh/client.cpp`, `tests/async/channel.cpp`, at a load of 18 to 84): W7 changed
the compilers' CPU summed over the seven by +0.3 %, +1.3 % and −0.4 % a round, under what such a load decides (a
single unit moved from −17 % to +43 %), and the plugin itself added 6.6 % to 13.9 %.

### The roads of package 1459

Package 1459 (DESIGN 1459; the review design-review-N, items N.2, N.5, N.17 and N.19, and its verification) gave the
gate codes the roads a program of the library takes and the walks above did not: of the review's 148 sample lines
that passed, 84 were such roads. A road reads what the code's own matcher reads, one step further:

- **A callable handed on** (V1, V2, T1, T2, R3): not only a lambda written in the argument, but a lambda named first
  (a local of the closure's type whose initializer is the lambda, handed on as it is, by `std::move` or by
  `std::forward`), an object of a class with `operator()` that is no lambda and none of the callable owners (its
  fields are what it captures by copy; a braced temporary shows what each is made from), and a call of
  `std::bind_front`, `std::bind` or `std::bind_back` (its bound arguments after the callable, `this` a raw this,
  `std::ref` and `std::cref` a reference). Such a row stands at the argument, where the callable is handed on, and
  its detail names the road. A view field of a callable object is V1's and V2's at the field already.
- **A generic lambda's instantiations** (the placement codes, A1, B1, X1 and the other codes the walk of a unit gives
  as it visits a body): the walk reads a lambda as written, where what depends on its parameters is not yet a type,
  and now also reads the body of every instantiation of a generic lambda the unit makes, after the lambda as
  written, each once, so that what depends on nothing stays a row of the old road.
- **A pack or a base** (C1, C6): a type is read through the elements of a template argument pack (`std::tuple`'s
  types, `std::variant`'s alternatives) and through the bases of a class of the program, a class listed at its base
  and at every field and variable of its type; C6 reads a `std::variant` holding a tracked word wherever the type
  holds one by value (a template's argument, a pack, a base, an array's element), not only as the type itself.
- **What a destructor reaches** (D2, D3, E4): D2 reads a throw in a handler (it runs outside its `try` block: a throw
  of its own and a `throw;` leave the destructor), in a lambda the destructor calls at once, and in the `try` block of
  a destructor's function-try-block whose handlers end without a `return` (the end of such a handler rethrows). D3
  follows a method of the unit the destructor calls on its own object (its body read as the destructor's, three calls
  deep, each method's answer kept, the row at the call), a lambda it calls at once, a local reference bound to a
  member, and an element of a member container of the library (a range-for's variable over it, `m[i]`, `m.at(i)`,
  `m.front()`, `m.back()` and a local reference to one): a `tracked_ptr` element dereferenced or copied. E4 reads a
  destructor written in the source (noexcept by the language) for the calls it makes; the destructor's own throw
  stays D2's.
- **One `noexcept`** (E4, E5, E7, W4, T4): the function's exception specification as clang resolved it, `noexcept`,
  `throw()`, `noexcept(true)` and a `noexcept(expr)` that is true alike, as a function the walks check and as a callee
  they follow. A template's `noexcept(expr)` that depends on its parameters is decided in each instantiation whose
  specification the unit evaluated (a call of it does), never from the pattern; an instantiation whose specification
  was never evaluated is not read. W4 reads a `noexcept` constructor too, but not a named wake on a part of the
  object it makes, on which nobody can wait yet: a member by value whose initializer names no variable and no other
  member, or the target of a pointer member its own initializer makes (`make_tracked`, a function of sgcl named
  `make_…`), reached by `->`, `*`, `load()`, `get()` or `nonnull()`. A reference member, a pointer a parameter
  brings and a handle copied from one are read: their state may have waiters. So is a part the constructor named
  before the wake's statement (package 1467, after the review's probe): its address taken, copied, given to a call
  or a constructor in an initializer of another member or in an earlier expression of the body, or `this` handed out
  or captured by a lambda; a waiter may have registered through what it was given. Every row of the constructor road in
  the first run of the whole tree was such a part (a channel just made: `async::mutex`'s, the wait group's, a DNS
  over TLS connection's and an ssh connection's), and none was a breach.
- **A character element** (K1): a vector or an array of `char`, `signed char` or `char8_t` is a form nobody zeroes as
  one of bytes is ("a byte" is one predicate of K1 and K2).

A row of a gate code that only these roads find has the state `road`: information until its rows are read, as a new
code is (DESIGN 1050 point 4). It fails no run, matches no row of the baseline and is never written to it; the
listing shows it as `[road]`, the summary counts it apart (`N by a new road`), `--json` gives it the state `road` and
the roads that found it under `roads`, `--changed` prints it as a note with `--info` alone, and the plugin as a remark
`rules-lint CODE <title> [road]: …` with `info` alone. A row an old road finds too keeps its old state. Each finding
carries the road as the tool's field `road`; a finding both roads give is the old road's, whatever the order of the
two reports (the key of a finding leaves the road out, and a report without a road takes the road off the kept one).

A road is read beside the code's old steps, never before them in their place (the package's fix round, after its
review found three breaches written the old way that a road turned into road rows or lost): a range-for over a member
container, a call of a lambda at once and an assignment whose left side a road reaches are then walked as before (the
loop's init-statement and range, the call's arguments, the copy on the right of the assignment, which stands beside
the road's store in one row); C1 reads a type's arguments the old way first and its packs and bases only where that
finds nothing, so that a breach a pack shows earlier in the type never stands for one the old reading shows later;
a constructor or a function of a computed `noexcept` that W4 now reads stays one W5 reads; R3 reads a lambda written
in the argument as it did before (through `ExprWithCleanups` among the wrappers) before the other callables. The
driver's `--without-roads` (the tool's `--no-roads`) runs the old steps alone, and the test holds the two runs of the
fixtures together: every row without the roads stands with them in the same state and holds its findings, every row
with them that no road found stands without them, and nothing without them carries a road.

The first run of the whole tree with the roads (2026-11-18) gave 10 rows of the road state, each read by its code
and road: none a defect. Five are breaches without effect: B1, a `memcpy` of a run-time length in a generic lambda
of `src/crypto/cms.cpp`; D3, a `Descriptor`'s destructor cancelling an armed timer that may die in the same sweep;
E4, `Reactor`'s destructor calling a `stop()` that can rethrow, which the library's instance never reaches, its exit
hook having stopped it first; and two lines of the death tests of `tests/core/dying_checks.cpp`, on purpose. Five
break nothing, and they narrowed two matchers: D3 reads `get_plain()` as `get()` (a `deque`'s destruction of its
elements), and W4's constructor road leaves a wake on a part the constructor makes (three channels just made, and
two more on lines already marked for E4). D3's `broadcast` subscription stays a row: its `_unsubscribe()` reads a
member that the live state's list keeps alive, a reachability the matcher does not follow. Three rows of the roads
were marked by their lines' marks, counted apart from the ten: the two W4 rows the narrowing then took, and E4 at
`sgcl/async/timer.h:444`, a timeout case's destructor closing the case's own channel, a line whose mark, written for
W4 ("the case's own channel, whose one waiter, the select, has ended (above): it wakes nobody"), answers E4 too, since
`close` throws only from that wake's start of the workers. The tree as the package leaves it holds six rows of the
road state and this one marked row of a road.

C1 also stops reporting what `tools/lint_shared_ptr.py` allows (N.19, 3): a `std::shared_ptr` or `std::weak_ptr` in a
file of its exception list (`sgcl/core/tracked_ptr.h`, `sgcl/core/box_ptr.h`, the interop of `to_shared`) or on a
line of `tests/` that carries its mark with a reason; the two lints read one list, which the test holds equal. And a
run of the whole tree prints two more lines before its summary (N.19, 4): the lines of `sgcl/` and `src/` in branches
of `#if` the run did not read (the ranges its units skipped, as the marks read them: an upper bound, a range one unit
skipped being one another unit of the same variant may have read), and the codes with no row in the tree, each with
its count of fixture lines.

### The narrowings of package 1467

A probe of the whole tree's information rows (at b386f7481) read every row of U1, P4, G3 and W4: four matchers listed
rows that their codes' own rules do not hold to be breaches, in the state of a breach. Package 1467 narrowed them, as
the rows of [the table](#the-codes) say: U1 by the method a call reaches, P4 by the `end()` a node map's erasure
keeps, G3 by an admission check of a count and by the started task's checks before its first read, W4's
constructor road by the part the constructor named before the wake. U1 became a code whose rows carry `name`,
`kind`, `answer` and `why`, as the escape codes' do.

The whole tree at 44ee965af (2097 units), against the run before the package: U1 left its 34 rows (one in
`src/compress/xz.cpp`, a constructor whose `_start()` binds nothing, its class's `async_write` binding, and 33 in
`src/net/tls.cpp`, calls through a TLS state's `unique_ptr` whose methods reach no binding, the class's one binding
lying in `ConnImpl::start_write_parts`, which none of them calls) and gave 45 undecided ones, each a call whose walk reaches a
body in another unit (a codec's `reset()`, a cipher's `_setup()`, `box`'s placement through
`traced_place_slow`), with no decided row; P4 left the two rows of `erase_if` in `sorted_map` and
`sorted_multimap`; G3 left the rows of POP3, SMTP and SSH's forwarded channels, each refusing before it reads, and
keeps IMAP's, undecided; W4 is unchanged. Marks with the reasons the probe gave took 42 rows of V3, X1, K5, E5 and
E7. That run showed one G3 row more, the PROXY listener's, whose semaphore permit taken before the accept
(`try_acquire`) the first form of the narrowing had lost; the tool reads it as the admission it is again, and the
run of the package's last tool (2026-11-19, at 9bcf25ff3) gives the same rows without it: G3 one row, IMAP's. The
package's fix round marked one row more, E7's call after the handshake in `src/net/tls/detail/impl_state.h`, and
made P4 read an `end()` moved off the end (stepped, advanced, swapped, handed to a helper) as any iterator; the tree moves no `end()` off the end before an erasure, and P4 keeps its
one row, DTLS's (the run at f2b548043, 2099 units: 0 new, 754 baselined, 711 marked).

### The rethrown types and the joins of package 1481

Before package 1481 E7 read every `std::rethrow_exception` as a throw of a type nobody knows, which only `catch (...)`
takes, so nine rows of the tree stood where a handler of `std::system_error` takes what the rethrow lets out: the
first error of a walk of wakes kept in an `exception_ptr`, and a waited task's exception. E7 now reads the
`exception_ptr` as a slot and a task's wait as its coroutine:

- A slot is a local (or a reference to one), a function's parameter by non-const reference, or a field (a static
  too). What it holds is what was written into it: a capture in a handler, `e = std::current_exception()`, holds what
  reached that handler from its `try` block, the sites a `throw;` there would let out; a capture outside every handler
  of its function (a helper, `_keep_error()`) holds what reached the handlers around that helper's calls in the unit,
  if the helper is private or not visible outside its unit and the unit calls it only from handlers; `make_exception_ptr(x)`
  holds `x`'s type; a copy of another slot (`=`, `std::move`, `std::exchange`, `*` and `value()` of an `optional`, the
  conversion of the library's stored exception) holds what that slot holds; a null holds nothing. Anything else holds
  any exception: another value written, the slot handed by non-const reference to a function that is neither a
  library function (whose writes into its parameter are read, joined across units) nor `std::exchange` or
  `std::swap`, its address taken, a capture around a call E7 has no summary of (a call through a pointer, a function
  of `std` or of the program), and on a run of the whole tree a field no unit writes. A field's writes are joined
  across units by the driver, each unit printing what it writes there.
- A task's `wait()`, `result()`, or `co_await` lets out what its coroutine's body lets out (what its
  `unhandled_exception` keeps), where the walk names the coroutine: the call that made the task, through
  `std::move` and `async::spawn`, a local's initializer when nothing writes the local again, and a function that
  returns such a call; a coroutine of another unit is joined by the driver as a function is. A task held by a
  parameter or a member is not traced: its wait rethrows `std::rethrow_exception(a task's exception)`.
- E7's table of `std` has one line, a start of a thread: the constructors of `std::thread` and `std::jthread` from
  a callable throw `std::system_error` (n4950, [thread.thread.constr] 8 and [thread.jthread.cons] 8), and so do
  those of a class deriving from one (the scheduler's `WorkerThread`, which inherits them), also where a
  container of `std` builds one by `emplace`, `emplace_back` or `emplace_front`, which construct the element from
  their arguments ([sequence.reqmts]); only the start is the table's line, not the container's own failure to
  allocate, and an element of another type built in place is no start. E7 alone reads it: E4, E5 and R4 read the
  throws as before.

What a rethrow lets out is a typed rethrow, `std::rethrow_exception(T)`: a handler of `T` or of a base takes it, and
a `QuietWakes` scope takes it as it took every rethrow, the start of a thread among them (the scheduler rethrows its
refusal by `throw;`, and a quiet scope's wakes queue their tasks instead, DESIGN 1130; package 1506 narrowed this to
the handlers that read the scope, [below](#the-codes-of-package-1506)). The page's rows of E7 stay
in one of the four kinds; a rethrow whose slot only the driver can read is a row of the second kind,
`rethrows <slot>`.

U1's undecided rows wait for a body of another unit; the unit holding a body that another unit's walk may reach (a
definition visible outside its unit, not inline) prints, for each place the object may come in, what its walk
found, and the driver follows the chain from the row to the first answer that decides it. G3's started function in
another unit is joined the same way. The plugin, which reads one unit, gives neither join: a row the join decides
is the driver's, and the plugin says nothing on its line.

On the tree, the package's final reading (2110 units, at its merge of 566cf936c) against its base's (2107 units): E7
lists 39 rows where it listed 29, 28 of them marked. The scheduler's start, now a start, brings twelve rows: two
under marks written before, eight read and marked (the quiet form of the enqueue, an executor's own frames, a channel
just made, the blocking pool's start without a job) and two breaches, `response::close` and the rotating log's start
of its maintenance, both fixed by package 1495, whose rows left with that fix. Eight rows rethrow the refused start of
a thread, which a handler of `std::system_error` on their way takes: an encoding flush's and a connection lock's
hand-over, a read of an XDG file, ssh's three loads and its add, and the rotating log's line on stderr. They left
with the typed reading and came back with fix round 1, because each also reaches a start's test hook and so holds any
exception ([below](#what-it-does-not-cover)). The blocking lookup of `net::dns` stays, its task's rethrow one the walk
cannot read. U1 lists 4 rows where it listed 45, the join deciding the rest; G3's IMAP row is decided by its join. No
row of another code changed but by a line the marks or the merged packages moved. The driver's processor time (user
and system) was 5053 s and 5411 s for the base's two runs against 4735 s and 5623 s for the package's in one series,
then 5025 s, 4987 s and 5294 s for the package's later readings, under loads between 10 and 91: undecided under load.

### The codes of package 1506

Before package 1506 E7 read a thread's start as a typed rethrow of `std::system_error`, so every `QuietWakes` scope
took the refusal of every start under it. Only one of the library's five starts honours the scope: the scheduler's
workers' (`Scheduler::_start_for`), whose handler of a refused start rethrows only where no quiet scope stands; the
blocking pool's, the reactor's two and the timers' rethrow whatever stands above them. E7 now reads a start as a plain
`std::system_error`, which no quiet scope takes. A `throw;` of a handler lets out a rethrow, which a quiet scope above
takes whatever reached the handler, only where a test of the scope's count lets it run only while the count is zero:
it stands in the then-branch of an `if` (or the first arm of a `?:`) whose condition is `count == 0`, `0 == count`,
`!count`, the negation of a test of the other kind, or a conjunction one of whose terms is one (the scheduler's
`!quiet && quiet_wakes == 0`); or in the else-branch (the second arm) of one whose condition is `count`, `count != 0`,
`0 != count`, `count > 0`, `0 < count`, the negation of a test of the first kind, or a disjunction one of whose terms
is one. Every other `throw;` of the handler keeps the type that reached it: one beside the test (`if (count == 0)
++seen; throw;`), one the test lets run only inside a quiet scope (`if (count != 0) throw;`), one after a test that
leaves the block first (`if (count != 0) return false; throw;`), one in a loop, and every test of another form (the
count copied into a local, `count < 1`, a call): a breach listed is the safe side. The count is a variable of static
or thread storage that a constructor of a class named `QuietWakes`, declared in the same scope, writes (`++`, `--`, a
compound assignment): the library's `async::detail::quiet_wakes`; it is found, not named, so a count of another class
of that name is read alike. E4 reads the same `throw;` as a rethrow, so a quiet scope takes it there too; the tree's
one such `throw;` is the scheduler's (`scheduler.cpp:194`). A slot's
rethrow and a typed rethrow stay taken by every quiet scope, as DESIGN 1130 assumed: a start's refusal kept in an
`exception_ptr` and rethrown under a quiet scope is not told from a wake's queued error.

A call of a pure virtual function whose body no unit of the run gives is no row of `a call of a function no unit holds
the body of`: such a function has no body as a rule, and the call was such a row at `response.cpp:142`
(`end_body_use` through `Body::abandon`); it is the unseen target alone, read as the virtual of a class that is not
final is (any exception in a capture around it). A body a unit gives (a pure virtual function may have one) is
joined as any function's. U1's join prints, beside the object's class and each parameter of a reference or pointer to a class, the walk of
a parameter of a pointer or reference to `void`: the object handed on as untyped memory, as `box` and `box_ptr` hand
`this` to the placement test (`detail::traced_place_slow(const void*)`), whose four rows waited for a body no unit
printed. R1 reads a root inside the types of `std` and in static and thread storage. W8, G7, S9, W9 and P5 enter as
information, the codes' table above saying what each lists and what it cannot see. The refusal of a start that a
test's hook asks for (`async::detail::throw_refused_thread`) is the same plain throw of `std::system_error`, so E7
reads it as it reads `std::thread`'s.

Over the whole tree (2121 units, read on 2026-11-20), against the package's base:
- E7: 4 information rows before, 3 after (`response.cpp:142` gone); its 26 marked rows are the same rows.
- U1: 4 rows before, 0 after. M1: 1 row before, 0 after, now marked.
- E1: 50 information rows before; 48 information and 2 marked after.
- R1: 20 rows before, 45 after.
- New codes: W8 has 21 information rows and 1 marked; G7 has 174, S9 34, P5 8 and W9 none.

The reading took 4078 s of user time and 267 s of system time, the base 4732 s and 361 s, at different and unrecorded
loads: undecided under load.

### The code of package 1517

P6 lists the form of the defect that four packages of 2026-11-20 fixed by hand, one walk at a time (DESIGN 1502,
1514): a walk of the library over the program's value (a writer, a reader, a hash, a comparison, a diff, a clone, a
describe) keeps a place inside a container, then calls code the program wrote, and reads through the place after it.
The program's code may have grown, moved or erased what the place lies in: a getter that appends to the vector
holding the element written, a value form that erases an element before it, a type's own `to_text` or `to_json`, a
per-object `describe`, a hook. The walks read the value through its type's table, by places of no type, so the places
the code holds are words of a pointer to `void`; the kinds are those of [the table](#the-codes). It is information, as
W7 is (DESIGN 1050 point 4): listed with `--info`, counted apart, never failing a run, written into no row of the
baseline; each finding carries `name` (the function that keeps the place), `kind`, `answer` and `why`, whose text
names the call and the use, and its detail names the other uses the function's events reach.

What it reads as the program's code is what the tree tells: a call through a pointer to a function, the call of a
callable, a virtual, a function the program declared, and a function of the unit whose body makes one; the bodies of
the engine are not followed, since the engine runs nothing of the program while the walk waits. The observers of the
table are trusted to run nothing (entry 1502 point 2): a const query of the program's type (`is_empty`, `has_value`,
the getters of a number) and the place operations of an optional and a variant. A container's `count`, `element_of`,
`element` and `byte_data` are not: what core calls decides (DESIGN 1536), and a program's own range runs its
`size()`, `begin()` and iterator there, so they are events, undecided, where no container decision of the body names
the table; so is a callback's entry after core's iteration or a getter. Core's key order holds, finds again or
copies each entry since package 1511, and since package 1550 refuses the one map type it can do none of these for (a
program's own map type with no `find` whose key or value cannot be copied: a `logic_error` before any entry is
given); `sorted_plain`, the form that gathers places, is listed where its callback may run the program's code. The
trust is an assumption
about the program's types, not a fact the tree shows: a program's own container whose `empty()` changes its data, or
a program's own pointer, optional or variant type whose `value`, `pointer_of`, `key` or `index` does, breaks it
unseen. A parameter's place is decided by the calls of its unit alone: no driver step joins the units, so a function
that another unit calls with a place found in a container is the kind `a place a caller of another unit gives`,
undecided, and counted. A count is the table's `count`: a count handed in as a parameter (`arrow_batch_of`'s, from
the program's range) is not one, and its row is the place's alone.

The held forms the fixes use are kills: the place found again after the call (an assignment, from a mark taken
before it, or by its index with the count read again); found again under a test of a flag that the path set after
the call (the fixes' `if (moved)` and `if (i)`, where `++i` sets the index); found again by the call of a local lambda
whose body assigns it (protobuf's `again()`); a frame's record written by a call that takes it by a reference or a
pointer that is not const (the event's own call too), or declared again; a check of entry 1514, decided by its body throwing `std::logic_error`, or for the
three checks whose bodies lie in another unit than the walks that call them by a closed list in the tool, never by a
name alone; and a place made from a tracked word the walk holds. A re-find of a second closed list (protobuf's two
`_again`) reads the stale place it is given only as a value, so the place as its argument is no use. A mark taken
after the call (the recurring mistake of the fixes: protobuf's R2-1, json's D3) is itself a read of the place, and
listed. A mark covers a P6 row only where it names P6: the tree's marks were written before the code, for other
codes on the same lines (a recursion's G2 on a walk's call), and would hide the rows.

What no kill can tell, and so P6 cannot see, each a fixture that asserts the row it does not give:
- a check stops every path whatever places it covers: the graph tools' R2-1, a leaf's place the check never opened
  (`p6_check_other`);
- any assignment of a flag arms its test, a wrong one too: xml's Y1 (`p6_guard_wrong`);
- a place parked in a frame of an explicit stack, or in a member stack, and read in the step's next call: xml's W1
  across calls and json's N1 (`p6_step`).

The first readings, over the library's units (862: 795 plain and 67 of the simulation's variant, on 2026-11-21 over
380de0d7d), gave 151 rows in 116 functions. Read row by row, their breaches went to fix packages (arrow's typed
batches and the records of a sheet, avro's writer, stencil's `viewed` and slog's render), and the json, cbor and graph
tools' rows waited for the packages that changed them. With those packages landed and the held forms they use built
(the epochs, the walks' decisions, `KeptWay`, a check under a flag a callback sets, a place handed by a reference),
the seat's whole-tree run over 0dedaa193 gave 165 rows. Its review's round then listed core's iteration of a map in
its own order, kept no `keptRuns` answer cut short, and read core's iteration as package 1511 left it (the key order
held). The seat's whole-tree run over the merge with f4e3b67d0 (7ac96f419, 2144 units) gives 187 rows in 123
functions, every one information: `a place given by the caller` 55, `an element core's iteration hands out` 40 (22
of core's `for_each`, 18 of a map in its own order), `a frame's field` 36, `a place found here` 35, `a place a
caller of another unit gives` 11, `a place a callback's context carries` 5 and `a count read before the event` 5; 69
decided and 118 undecided; graph tools 58, json 25, cbor 19, protobuf 19, xml's fields 18, protobuf's JSON 15, arrow
11, avro 7, slog 5, core 3, stencil 3, and one each in csv, settings, records and kept_way. By what they follow: a
container's operations of DESIGN 1536 (39, undecided), a call of the program's code another form explains (38), a
reader's construction of a value (28), a table looked up for a record whose `describe` runs only `per_object` (25),
core's `for_each` (22), a map's own order (18), a callee of another unit (12) and a callback's context (5). Core's
key order gives none since package 1511: the three sorted rows of the run over 0dedaa193 went. That is P6's trust in
the key order, not a proof: P6 reads none of core's forms. The fallback that gathered the places of a program's own
map type with no `find` whose key or value cannot be copied is a refusal since package 1550. The forms those rows
show and P6 does not yet know: a test of the table's `per_object` before the lookup it guards, a decision kept in a
field of the callback's context (`x.key_code`), a path the value's kind makes impossible, an epoch compared in the
callee. The construction rows are the inventory of the readers' stated limit (the P6 row), neither false rows nor
defects: those at the table's own call are named so; a construction reached through a callee of the library is named
by the callee alone. The 18 rows of a map in its own order are walks not yet moved onto core's held iteration
(`EntryOrder::sorted`, `for_each_held_entry`, and since package 1562 `for_each_entry_checked`). The counted re-entrant form, a member container walked across the
program's code (`SGCL_RULES_LINT_P6_REENTRANT=1`), gave 31 more rows in 26 functions over 380de0d7d.

The lint's time with P6: two seat readings of the same tree (the merge with f4e3b67d0, 2144 units, every unit read,
none from the seat's memo, each plugin given a key of its own by a comment line), one after the other at `-j 12`,
took 4272.5 s of CPU (420.9 s) with the tip's plugin and 4280.8 s (419.0 s) with the final one, at a load of 14.0
and 12.1 when each ended: P6 costs the lint's time nothing this pair shows (0.2 %, inside the load's noise).

### The code of package 1583

K6 over the tree. The seat's whole-tree run over the merge with 85db86949 in the fix round (2185 units) gave 87
rows, every one information: `a secret` 70 (7 decided, 63 undecided), `random bytes` 16 (10 decided, 6
undecided) and `bytes a secret form takes later` 1 (decided); by coder, encoding's codec 30, a wrapper of a coder
30, a coder named as one 24 and a table of its own 3. Each row was read at its place.

- **11 rows are left listed.** Ten are the TLS key log's `log_key` at its callers (`handshake.h`,
  `server_handshake.h`), which codes the traffic secrets as hex through its own `Hex[]`. They stay unmarked until
  package 1349 moves `log_key` onto `ct_text`. The eleventh, in `sgcl/net/sigv4.h` (`sign_string`, the signature's
  hex), is a public header outside the package's files.
- **76 rows carry public data** and are marked `// rules-lint: ok K6: <what the bytes are>`. The kinds of data:
  - a signature or a MAC that is sent or compared: DKIM, SigV4, webhooks, NATS, SCRAM's server signature, XML-DSig,
    the audit log's checkpoint, Digest's response;
  - an HMAC tag that names a pool or a cache entry (`proxy_pool_key`'s);
  - a nonce, a salt, an IV or an id sent in clear;
  - ciphertext with its tag: a sealed token or cookie, a sealed key, the encrypted PKCS #8, OOXML's encrypted HMAC
    key and value;
  - a public key;
  - a hash in a header (Content-MD5, the SSE-C key's MD5, an ETag);
  - SCRAM's first and final messages;
  - acme's EAB key, which `b64_decode_secret` decodes through `ct_text` in another unit.

"Undecided" here is a call's result that may carry the key (a MAC or a signature under it), or a coder named as one.

Package 1583's first form listed 140 rows; its second form listed 75 and dropped `log_key`. The fix round's form
reads an escape by its structure, a branch or a guard on the element the hex digits code, and no longer by its name.
It takes a function of another value for a wrapper where that function hands a coder its own parameter, a member of
it or a view of it. With that, `log_key` and `proxy_pool_key` are back. It also weighs a wrapper's call by the arguments its coder
sees, and it takes an alphabet of characters, not of bytes. 54 of the first form's rows stay out:

- functions that hand a request or a computed value on (`send_request`, `round_trip`, `verify_with`, `receive`);
- a wrapper's call whose secret goes to an argument its coder never sees (pkcs8's `decrypt_traditional`);
- sixteen bytes compared (ping's);
- the escapes of text.

One row reads otherwise: SigV4's call of `canonical_query`, named as a coder now (it was a wrapper), still marked.
The escapes of a secret are left out by design: url.cpp's password, SigV4's session token in a presigned URL and
NATS's CONNECT credentials ([What it does not cover](#what-it-does-not-cover)).

A row is settled one of two ways:

- the bytes are public: a mark naming K6 and what the bytes are;
- the bytes are a secret: the call goes to `crypto::detail::ct_text`, through net's `src/net/detail/secret_base64.h`
  where net codes a secret's base64. A row in core is reported, never marked.

K6's cost: it runs inside the escape probe's bodies, with no walk of its own. Under the load the seat shares, the
whole-tree runs with K6 gave 296 s, 317 s, 315 s and 541 s of wall time (5366 s to 5618 s of CPU), every unit read,
none from the memo. The tip's plugin gave 311 s on a run that was partly cold. Under that load, no difference between
the two can be told from noise.

## Marking an exception

A finding that is right as it is gets the comment `// rules-lint: ok <reason>`, on its line or on a comment line
directly above it (the comment lines above a finding are read up to the first line that is not one).

A mark covers every finding on its line, of a gate code or of information, and the finding is listed as marked; two
exceptions, P6 (package 1517) and K6 (package 1583), which came after the tree's marks were written: a mark covers a
P6 or a K6 row only where its reason begins with that code, `// rules-lint: ok P6: <reason>`,
`// rules-lint: ok K6: <reason>`, and a mark of another code on the line (a recursion's G2, a secret's K2) leaves the row listed. A mark
without a reason fails the run. A mark whose line has no finding fails a run of the whole tree, which reads every source
file of `sgcl/`, `src/` and `tests/` for marks (but `tests/fuzz`, whose harnesses it does not read); a run of a part of
the tree cannot tell, and does not fail on it. A mark on a line the preprocessor skipped, in a branch of `#if` for
another platform, is not held to a finding: the run of that platform reads the line and checks the mark. Skipped means
skipped by the plain units and, where the units of the simulation skipped anything in the file, by them too: a mark in
the `#else` of `#if SGCL_SIMULATION`, which the plain units read, is held to a finding, and so is one in the branch of
the macro of a file whose `#else` (or any other branch) the units of the variant skipped. No other run reads a branch of
the macro, so what this leaves unchecked is listed under [What it does not cover](#what-it-does-not-cover). The mark of
`tools/lint_handles.py`, `// lint-handles: ok`, is another one: each lint reads its own.

An H1 finding is marked at its class, the mark giving the contract the class's page states in place of a handle's
form: `// rules-lint: ok a value, not a handle (its page): the async_ forms run from a task on a command in its
frame, or on a command make_tracked made or a managed object holds; …` above `io::command`.

M1 has a mark of its own, the reason RULES 3.2 asks for at a member that stays plain: `// plain: <the measured
reason>`, on the field's line or on a comment line directly above it. The tool reads it, and M1 lists nothing for the
field. A mark on a plain member inside a struct stands at that member for every record that holds the struct, so a
block of the library with a plain branch is marked once, at the branch. A `// plain:` with no reason is no mark, and
the field is listed; the run fails on neither, nor on a `// plain:` mark whose field has no finding. A mark that
silences M1 with a reason naming neither a test nor a measurement is listed by M2, and one at a fixed-size object
held by `std::unique_ptr` keeps M2 from listing that field, whatever its reason names ([the codes](#the-codes)).

A class that carries the count of its plain memory itself (a pointer, a size and `counted_realloc`, `counted_free` or
`counted_note` in its own bodies, which may lie in another unit) says so at its head: `// counted: <how it counts>`,
on the line of its name or as the first line of the comment block directly above it (package 1401); a comment line
further down the block that begins with the word, a sentence wrapped there, is no mark. M1, M2 and M3 then read a member of
that class as a counted one, as they read `CountedVector`; the mark covers the class's own memory and nothing it
holds besides. The tool does not check that the bodies count: the mark is the class author's word, read in review. A
`// counted:` with no reason is no mark, and the run fails on neither.

## The baseline

`tools/rules_lint_baseline.txt` holds the gate findings that existed when the lint came, one per line, tab-separated:
the code, the file, and the text of the finding's line with its white space collapsed. A finding the file holds is
listed as baselined and does not fail. The line number is not part of an entry, so lines added or removed above a
finding leave it matched; the text is, so a finding whose line changes is new. The same text twice in one file is two
entries, and matches two findings.

An entry is fixed by fixing the code: the finding goes, and a run of the whole tree lists the entry under
`baseline entries match nothing any more`, which does not fail. Then the file is written again from the run:

```sh
python3 tools/rules_lint.py --update-baseline
```

It writes every gate finding the run has, the new ones too, and not the marked ones nor any finding of an information
code; so it follows a run that shows `0 new`, unless a new finding is meant to be frozen. It takes the whole tree
(with `--only` or `--units` it exits with 2) and writes nothing when a unit failed. `--baseline FILE` reads and
writes another file in its place.

A row may end in a fourth field, after a tab: a note naming the row's owner, the package or the entry that is to fix
the finding, in the spelling of [lint_rules_grep](lint_rules_grep.md)'s baseline, `# DESIGN <n>: <what>` (DESIGN
1042). The note is no part of the entry: the row matches its finding with the note as without it, in the driver as in
the plugin with `baseline=`, which reads the file through its reader `tools/rules_lint/baseline.h`, its key the
first three fields, so a noted row baselines its finding in an agent's
build as in a run; and
`--update-baseline` writes the note again on the row while its finding stays frozen. The notes go with rows, not
entries: where one entry stands on several rows (the same text twice in one file), each row keeps its own note, a
note is written once, and the count below counts the rows apart. A run over the whole compile database counts the
rows that have none, on a line before its summary; a run over a part of the tree (`--only`, `--units`, `--changed`)
prints no count. Over a compile database that holds one unit of the lint's fixtures, read with `--cdb` and
`--all-units`, a baseline written by `--update-baseline` and a note then added to one of its seven rows:

```text
B1	src/bytes.cxx	std::memmove(to, from, n); // expect: B1	# DESIGN 1042: the fixture's owner
```

the run ends with these lines (the middle two, excerpts here, are those every run over a whole compile database
prints: [the roads of package 1459](#the-roads-of-package-1459)), and `--update-baseline` writes the row again with
its note:

```text
rules_lint: 6 of 7 baseline rows without an owner note
rules_lint: … lines of sgcl/ and src/ in … files lie in branches the run did not read
rules_lint: codes with no row in the tree: …
rules_lint: 1 units (1 unit) in 1 s (configure 0 s), 0 new, 7 baselined, 0 marked, 0 fallback, 0 by a new road; per code: B1=4 B2=3
```

The whole tree's baseline has 667 rows today, none of them with a note.

## What it does not cover

- It decides from types, not from the graph of objects at run time: whether a root is on a cycle, whether something
  keeps the target of a raw pointer alive, whether a call that runs later outlives the frame a lambda captured,
  whether a `const string&` parameter is kept. P1, R1, T1 and S2 list the candidates for a reader to decide; V5 to V10
  decide a parameter's form only as far as their walk follows its uses (below).
- A tracked word behind a holder that erases its type, `std::any`, is not seen.
- K1 reads names: a secret under a name outside its vocabulary, or in a form outside its list, is not found; the
  reviewer's eye is the rest.
- U1 reads forms, not the life of an object. Its first part lists every constructor that makes a `tracked_ptr` from
  `this` or a member, whether or not the class is ever made by `make_tracked` (on a stack such a pointer is wrong for
  another reason), and it reads a constructor of a class template only in an instantiation some unit makes. Its second
  part follows a variable through one function in the order of the source: the first release ends the watch whichever
  branch it lies in, so a call in another branch after it is not seen; a `unique_ptr` handed to another function is
  not followed (a raw pointer taken from it, `T* p = r.get(); p->f();`, a reference to its object, `auto& o = *r;
  o.f();`, and a lambda called at once that uses `r` by reference, `[&] { r->f(); }();`, are since package 1481), and
  neither is a method of
  a member called through it (`r->m.f()`, where `f` makes a `tracked_ptr` from its own `this`, a member of the
  object). A call is decided by the walk of the method it reaches (package 1467): the walk follows the calls on the
  object and its parts and the functions given the object or a part by reference or pointer, 16 calls deep, among the
  definitions the unit holds (a member of a class template in its instantiation, else in the template as written). A
  method of the object defined only in another unit, out of line in a `.cpp` the unit does not include, makes the row
  undecided; a method of a part, or a function given a part, whose body lies in another unit is not followed and
  gives none, and neither does a function of `std`, a binding behind a `function` or a lambda the walk passes (its
  body runs later), a part reached through a local copy of a member (`Part* p = _raw; p->f()`, `auto& q = _part;
  q.f()`), a call through a pointer to member, and a virtual method of a part, which is read as its static type's (a
  part reached through a pointer member, a `unique_ptr`, `optional` or `box` member is followed as one by value).
  Since package 1481 a raw pointer or a reference made from the object (`T* p = r.get()`, `auto& o = *r`, `auto& self
  = *this`) and a lambda called where it is written are followed, a pointer or reference made from the object in its
  declaration; one assigned later is not. A row the walk leaves undecided for a body of another unit waits for that
  unit's answer, which a run over a part of the tree may not hold: such a row stays undecided.
- W1 reads forms in one function in the order of the source, not what the collector did when the test ran. A check that
  runs after the call only through a loop (it stands before the call in the source), a check made in a function of its
  own (`same(kept, oracle)`, a count read in a helper), a use of the objects themselves after the call (a slice, an
  iterator, a task's result: a use, not a check by its form), a count whose name says nothing of life (`Int::counter`)
  and a call in one function with its check in another are not seen. An argument that is no constant
  (`force_collect(i % 2 == 0)`) neither starts nor ends a watch. A function or a member function that waits for a
  collection is counted as a waited collection only when the unit defines it, outside the namespaces `sgcl` and `std`,
  and its body makes the collection directly or through at most three further calls of such functions, whatever the
  order of the unit's definitions; a longer chain is seen or not by that order. A check after any other such call is
  reported, and the call takes a mark. The harnesses of `tests/fuzz`, which the lint does not read (below), are not
  looked at.
- H1 reads the forms of a class, not where a program puts its objects: a class is listed whether or not any program
  drives its asynchronous form by `.wait()` from a thread with the object on its stack, which the class's page and the
  reviewer decide. Not seen: a static coroutine handed the object (`static task<> co(reader& r)`, no `this`), a lambda
  coroutine that captures `this`, a write through a local reference bound to a part (`auto& b = _block; b.resize(n);`),
  a write more than three calls of methods of `this` deep (a method no file of the unit defines, called there, is not
  counted either), a coroutine of a class template that no unit instantiates (a member function template is read in the
  specializations the units make), and a coroutine returned by a plain entry defined in another unit than the coroutine.
  A coroutine that only an operation's awaited form returns is left out by design: the operation's blocking form runs on
  the calling thread and never goes through the scheduler.
- M1 reads types, not sizes: a field is listed whether or not its size follows the input (a `std::vector` of a fixed
  size is listed, and its mark says so). Not seen: a record made managed only in a unit that does not define it, a `std`
  container made managed itself (`make_tracked<std::vector<int>>`, which has no field to mark), and memory a raw pointer
  (`T*`) or an owner other than those of `std` keeps. Not seen either: a record of the library kept as an element of a
  container of the library (an `sgcl::vector` or a `map` of a struct of `src/` that holds a `std::string`): a `vector`'s
  buffer is an array the container makes itself, not a `make_tracked` of a record, and a node's element is a field its
  template parameter makes, whose instantiation the tool does not tell apart from a program's; reading them would need
  the template argument checked for a record written in `sgcl/` or `src/`, and the finding reported at that record's
  growing member.
- D3 reads the destructor's own body: a member read through a local reference or a pointer bound to it, and what a
  function the destructor calls does with the object, are not seen; nor is a destructor of a class that no unit makes
  managed (an object on a stack is destroyed on its own thread), the locals of a coroutine frame the collector
  destroys, or a member atomic.
- W2 knows a blocking call by its name and its constant arguments: a `read`, `write`, `send`, `recv`, `accept` or
  `connect` on a descriptor in blocking mode is not seen (the tool cannot tell a blocking socket from the reactor's
  non-blocking ones, nor a pipe from a regular file), nor a block inside a function of another unit; a function called
  both inside a park and outside one counts as parked; the waits of the library's own primitives park themselves and
  are none. A call on a thread that never registers with the collector (a `std::thread` that touches no managed
  object) is listed like any other, and a reading decides it.
- V2 sees what V1's walk sees: a span behind a holder that erases its type is not seen.
- V3 reads one coroutine on its control-flow graph: a path is every one the graph has, whether or not a run can take
  it (only a condition that is a constant, `if (false)`, removes a branch; a loop that never turns twice keeps its
  back edge), and an exception reaches the handlers of a `try` from anywhere in its body; a body clang builds no graph
  of is read in the order of its source (the fallback): a use after the `co_await` in the text, or a use anywhere in a
  loop around it, above the `co_await` too, which the next turn reads after it — unless the variable is declared in the
  loop's body or condition, a new one in each turn (one declared in a `for`'s init statement lives through every
  turn) — so a path the text and its loops do not show (a jump back by `goto`) is missed. The detail of each of its
  findings says so, `(no control-flow graph: in the order of the source)`, and the run leaves a trace of every such
  coroutine, failing nothing: after the findings a line per unit and coroutine,
  `fallback: <unit> <coroutine> (<file>:<line>, V3 in the order of the source)`, counted on the summary line as
  `N fallback`; in the agents' builds the plugin's warning at the coroutine,
  `warning: rules-lint: no control-flow graph of the coroutine <coroutine>: V3 read its body in the order of the source (fallback)`,
  where the coroutine lies in a source of the unit (in every unit with `all-warnings`), as a baselined finding's
  warning is shown. The graph is built for every coroutine that suspends, and no coroutine of the tree takes the
  fallback today: the whole tree gives `0 fallback`; the fixtures send one to it by
  `[[clang::annotate("sgcl_rules_lint_no_cfg")]]`.
  Not seen in a lambda coroutine: whether the frame a capture by reference reads outlives the lambda's wait (the
  lender's question), a generic lambda's body in no instantiation a unit makes, a lambda in the pattern of a template
  (a class template's default member initializer, a variable template) but in the instantiations a unit makes, and a
  lambda in a default argument, which is not read. Not seen: a variable that is
  only assigned (its initializer is what is read, so a struct of views filled by a call after its default construction
  is not), a view handed to another frame or kept in a struct that crosses the `co_await`, a view into an owner the
  frame holds that the owner itself changes while the frame waits, and whether a lender awaits the operation it lent
  its memory to (an internal coroutine with a `span` parameter, pitfall 31). A view of the object of a member
  coroutine is listed: `this` is not the frame's.
- T2 reads the captures of the lambda itself: a raw pointer inside a captured struct, and a job sent through a call the
  list does not name (a completion queue's own entry, a pool's post of a `std::function`), are not seen.
- G2 sees a cycle of one function or of two in one unit: a recursion through two or more other functions, a cycle
  across units, and a call through a pointer, a `std::function`, a `sgcl::function` or a virtual call are not seen; the
  specializations of a template are different functions, so a pack peeled one by one is no recursion. Whether the depth
  counter the detail names bounds the recursion is the reader's to decide.
- I1 reads the `#include` lines: a name of a higher module reached without its header (a forward declaration), and an
  `#include` in a branch of `#if` this platform skips, are not seen.
- A2 reads the types as written: a parameter whose type is a template parameter is its user's.
- F1 follows the named locals of the coroutine itself: a temporary (a view or a string a full expression makes of
  the object, which a build without optimization may keep in the frame too), a local reached through a member of a
  struct, a word copied into a local of another type, a local whose initializer reaches the object through a call
  that takes no holder (an accessor of a global, a lookup in another object) and the frames of what the coroutine
  awaits are not seen; the child task of the fixed shape is read as a coroutine of its own, with its own holder. So a
  round that awaits, its temporaries with it, goes to a child task: walked by index in the loop's own
  frame it passes F1, and what its temporaries address is not looked at.
- E4 follows only the calls whose body the unit holds: a call through a pointer, a `std::function` or a
  `sgcl::function`, a function the unit does not define, and a call of `std` or of the system are not followed, nor is
  what a broken precondition throws; a function of another unit and a site inside a `try` are E7's.
- E7 follows the calls E4 follows, and those of another unit by the summaries: a call through a function pointer, a
  virtual function, a `function` or any callable whose target is not named is not followed. A definition that only
  another platform compiles is summarised by no unit here, so a call of it is undecided. A function whose types
  would pass 32 or whose functions of other units would pass 64, or that reaches such a function past its handlers,
  is cut: its summary decides nothing, and a call of it is `a call of a function whose summary was cut`, undecided
  on every run (the tree has none); the answer does not depend on the order the sets were filled in. The handler
  match errs three ways, none of whose forms the tree holds: a handler of a pointer to a base class does not take a
  thrown pointer to a derived class (a row too many); a private or ambiguous base counts as one its handler takes,
  though the language's handler does not (a row missed); and the handler of a constructor's or destructor's
  function-`try`-block, which rethrows at its end, is read as one that ends the throw, so neither E4 nor E7 lists
  what it lets out (a row missed). A thrown `exception_ptr`
  (`std::rethrow_exception`) is read by its slot since package 1481
  ([above](#the-rethrown-types-and-the-joins-of-package-1481)), and where the walk cannot read the slot only a `catch
  (...)` or a `QuietWakes` scope takes it. The walk errs toward a row where it cannot see a capture: a call whose
  target the unit cannot see — through a pointer or a member pointer whose type is not `noexcept`, `std::function`'s
  call, a virtual of a class and a method not final on an object that is no local by value, and so `sgcl::function`'s
  call, whose body calls through its table — puts a mark in its function's summary, carried to every caller and
  across units, which no row reads and a capture around a call reaching it reads as any exception (fix round 1 of
  package 1481). A call through a function pointer or a callable whose type is not `noexcept` is such a call. Until
  package 1500 its instance in the tree was the test hooks of a thread's start, each a `std::atomic` of a function
  pointer that a test made throw `std::system_error`, at seven sites. Four were called inside a start's `try` whose
  handler of all rethrows: the scheduler's workers, the reactor's thread (two forms) and the blocking pool's; three with
  no such `try`: the scheduler's room for its queues, its refused start (in a handler of `std::system_error`) and the
  timers' thread. The scheduler's, the reactor's and the pool's fed the captures on the way to a wake's caller, as any
  exception; the timers' let its throw out of the timers' start, which the rows' paths reach through a `noexcept`
  function that catches `std::system_error` (`Timers::_start_keeping`), where the mark stops. Since package 1500 every
  one is a pointer to a `noexcept` function: the hooks of the four starts answer whether to refuse
  (`bool (*)() noexcept`, the workers' with the worker's index) and the start throws the `std::system_error` a refused
  `std::thread` gives itself (`async::detail::throw_refused_thread`, src/async/thread_memory.h), since package 1506 a
  plain throw, which the walk reads as `std::thread`'s own refusal ([the codes of package
  1506](#the-codes-of-package-1506)); the room's and the refused start's only watch (`void (*)() noexcept`). The information rows whose detail named
  `std::rethrow_exception` alone because of them left with it (DESIGN 1500). A slot whose address
  leaves by a reference (a reference member bound to it, an accessor's non-const reference returned), and a
  parameter's or a task's slot that no unit of the run prints, also hold any exception. A unit prints the slot of
  every such parameter and task whose body it walks, empty where nothing writes into it (fix round 2), so only a
  body no unit of the run holds gives any exception. Two forms still
  give it too few: a helper's capture called, outside every handler, from a member or friend of its class in another
  unit (a private helper is read from the calls its own unit holds); and a field written in a unit the run does not
  read, which only a run of the whole tree holds. A function of `std` other than `std::function`'s call is read as
  throwing nothing E7 sees, as before, so a capture whose `try` block reaches one only through a library function
  holds none of it. A slot written through a pointer to it other than its address taken in the unit, a task held by
  a member or a parameter, and an `exception_ptr` inside another type than an `optional` are not followed: the
  rethrow stays a row. E7's table of `std` holds the start of a thread alone: every other
  function of `std`, a vector's `push_back` among them, throws nothing E7 sees, and a start of a thread is a plain
  `std::system_error`, which a `QuietWakes` scope takes only after a `throw;` of a handler that reads the scope's
  count (package 1506, [above](#the-codes-of-package-1506)); a typed rethrow, a slot's included, is still taken by
  every quiet scope (DESIGN 1130's assumption, kept). The walk is not path-sensitive: a throw
  that a condition on the call's arguments rules out counts at every call (the blocking pool's start without a job,
  whose `throw;` needs a job: a row too many, marked). A throw in a destructor is D1's and D2's.
- W6 reads what a coroutine's own body shows: a call made through a function the coroutine calls, a free function
  (`io::read_file` beside `io::async_read_file`), a form reached through a pointer or a type-erased value
  (`io::reader`'s `read`) and a call in a lambda that is no coroutine but runs in place are not seen, nor are the
  thread's forms that are neither an awaited class's `wait()` nor a method with an `async_` twin (`executor::run`,
  `manual_clock::advance`, `async::run`); a build with assertions catches those at the call, on a worker. It does not
  tell a call that cannot wait (a socket's close, a read of a regular file) from one that can: its rows are read one
  by one ([below](#the-code-of-package-1234)).
- W4 and W5 (DESIGN 1130) know the wakes by name, the list in the row above: a wake of another name, a wake through a
  pointer, a `function` or a virtual call, and a callee whose body lies in another unit are not seen; W4 does not read
  a constructor's wake on a part it makes whose name it has not handed out before the wake's statement (an address,
  a copy or an argument of the part, a bare `this` handed out or a lambda capturing it are a naming), but a part
  handed out by a method of `this` or of a member the constructor calls, or in a later statement of the source that
  runs earlier through a loop or a `goto`, is not seen; a coroutine is left out (a `noexcept` lambda coroutine too), so a task an `executor` runs on a program's own thread, where a wake may start the
  workers, is not read; a lambda in an engine file is not read, and one not declared `noexcept` that another thread
  runs is not W4's (it is read only where a body calls it); and W5 reads a loop's body, not a walk spelled otherwise (a recursion, a `goto`), and takes
  a wake in a `try` of the loop's body for one whose walk goes on, whatever the handler does: information to read
  one by one.
- V4 sees a null pointer constant only: a pointer that is null when the call runs (`const char* p = nullptr;
  take(p);`) is not seen, nor is a view made from the literal outside an argument or a default
  (`string_view v(nullptr);`).
- V5, V6 and V7 read a function that is no template, no member of a class template, not virtual and no operator but
  `()` and `[]`, in a unit that holds its body. Their walk counts a callee outside the unit, one deeper than five
  calls and a form it does not know as keeping: V5 then says nothing, so a parameter read only through such a callee
  is not listed, while V6 and V7 list it, so they may name a parameter that such a callee only reads
  (`string s(text); outside_lookup(s);` is V7).
- V8, V9 and V10 follow uses, not what the elements become: an element copied out is a read, so a loop that copies
  every element into a member one by one, or `std::copy` into an output iterator of a member, reads (the span form
  serves it; the family form would save the copy only where the whole sequence is kept), and a write through a
  `slice<T>` is not told from a read; a function of `std` writing through an output iterator it takes by value
  (`std::copy` into a `back_inserter` of a member) is a read too, since only a reference or a pointer parameter counts
  as a place it may store. Undecided, and V9: a callee reached through a pointer or a dependent name, one deeper than
  five calls, a lambda handed to a call that is not `std`'s, a function of `std` that may store the elements through
  another argument (`std::swap`, `std::exchange`, `std::construct_at`), a structured binding, whose bindings are not
  followed, a generic lambda's body (read in its pattern, where a dependent use is a form the walk does not follow), a
  template no unit instantiates, and a function whose body only another platform compiles, in every unit of this one.
  The join across units needs the unit with the body in the run: a run over a part of the tree and the plugin answer
  from the units they read. V10 decides only where every use is followed: a callee outside the unit that takes the
  text, the characters handed to a `void` pointer (`memcpy` of the text), a function of `std` that may store the text
  or its bytes through another argument and a callee deeper than five calls leave the parameter out, never guessed.
  V10 cannot tell text by meaning from bytes: a name, a key or a DN that ends encoded or hashed is listed.
- K2 knows a secret by its form or by K1's vocabulary: bytes that no secret form or K1 name carries (a wire buffer of a
  function whose signature and body name no secret, a field named `key`, an array of `uint8_t` keys) are not followed.
  Nor are a temporary (a braced `vector`, a string built by `+` in an argument and handed on), a buffer that a writer
  holding a reference to it grows, and a buffer a callee outside the unit fills; and the last block of a buffer, which
  the function may zero itself, is not looked at: K2 reads growth, not the last free. It cannot tell whether a piece
  cut from the secret is secret itself (a user name cut from a response held as `secret_text`), nor what a call
  computes from the secret (a MAC, a ciphertext, an encoding): their rows are undecided and read one by one. A record's
  calls are followed into bodies the unit holds, three methods of `this` deep, and what one call leaves in a member
  carries into the same variable's later calls in that function.
- H3 follows a body in the order of its source, not on its graph: a test that stands before the dereference on
  another path counts as the test, so the dereference is not listed. Not seen either: a lambda's body, and an empty
  handle given as an argument (a method of another class that dereferences it, `put_zone(dns::zone())`). An
  `assert` of the word is a test in a unit compiled with assertions, so the plugin in a Debug build does not list what
  the run of the whole tree, configured for Release, lists. A synchronous wrapper (`x()` that is `async_x().wait()`)
  and its entry are two rows, where one test in the entry may serve both; counting them per entry is left to a later
  tools package (DESIGN 1042).
- K3 sees the secret forms and a private key of the crypto module: a secret kept in another form (an AES key schedule,
  the state of an HMAC, an array of `uint8_t` keys) is not seen, nor is a `detail` class with `close()` behind an
  interface value. A lambda a close hands on is followed only through callees whose bodies the unit holds, three calls
  deep; where the unit does not show the lambda called, its reset is not taken and the row is undecided.
- K4 reads methods: a free function that hands a secret out, a body that reads the secret only through a callee
  outside the unit, and a result of a type of the program's own are not seen.
- K6 knows a secret as K2 does, by its form, by K1's vocabulary and by what a local takes from them in one body, and
  besides only by a byte or text variable of the same body that a secret form takes later or the random source fills.
  It does not follow: a secret that comes as a plain `span` or `string_view` parameter whose name K1's vocabulary
  does not hold, whose secrecy only the caller knows (Digest's HA1 handed to its hex writer as `data`, a seed handed to
  a parser as `text`); a flow through a field that is no secret form (a key in a `vector<byte>` member); a coder's
  call in another function whose parameter is not so named, but for a wrapper the unit holds; a call through a
  pointer, a virtual or a callable; a buffer of a type other than bytes or text; a constructor's member initializers.
  Its coders are encoding's by their class, a `Radix` by its type, a table by its alphabet's length and a coder by its
  name: a coder of the library's own with no alphabet of 16, 32 or 64 symbols and no such name (a branchy decoder
  named otherwise) is not one, and a coder named as one is taken as constant-time only where it reaches
  `crypto::detail::ct_text` (JOSE's mask-based `b64url_*` is no coder by name, not by proof); a coder named as one
  whose body lies in another unit is listed undecided even where that body is `ct_text`'s (acme's
  `b64_decode_secret`, marked). It lists calls, not reads: a table read at a secret's index inside the body that
  handles the secret, with no call of a coder, is not listed where it stands; it is listed at the calls of that
  function that hand it a secret (the TLS key log's `log_key`, listed at its callers since the fix round of package
  1583). A function whose own value is not text or bytes and whose name says no coder is a wrapper only where it hands
  a coder of its own kind (not another wrapper) a parameter itself, or a member, an element or a view of one: a void
  function that hands on a value it computed from the secret, or that reaches the coder through another such function,
  is not followed. Hex digits read under a branch on the element they code, by a function whose name says no coder,
  are an escape of text (percent, URL, JSON) and are no coder by design: an escape of a secret (a URL's password, a
  presigned URL's session token, NATS's CONNECT credentials) is not listed. A field of a type that is no secret form
  and holds no secret form (TLS's `tls::detail::Secret`, its bytes and size) carries nothing: the TLS 1.2 master
  secret handed to `log_key` from such a field (`handshake.h`, `server_handshake.cpp`) is not followed, and the rows
  of its traffic secrets are undecided, the carry a "may". Random bytes coded inline, with no
  variable (`b64(crypto::random::bytes(32).as_slice())`), are not listed. A code that listed the read itself would
  have to see, in every body, a read of a constant alphabet at an index K2's carry gives a secret's bytes, the carry
  followed into the callee's parameters where the unit holds its body. A reviewer still reads, by hand, every call of
  a coder and every read of a constant alphabet in a body that handles a secret but names none: whether a plain
  parameter, a field (of a type that is no secret form, as `tls::detail::Secret` is) or a value another function
  computed is a secret's bytes; every escape of text given a secret, which K6 leaves out by design; every void
  function that codes what it is handed and passes the text to a sink; and random bytes coded where they are drawn.
- L1 reads the constructor's own body and member initializers: a throw in a callee is not followed, and the
  `consteval` constructor that reads `N - 1` characters of an array (`uuid`'s) is not looked at. A `parse` that is a
  free function or a template is not read as one.
- E5 follows the calls E4 follows, whose bodies the unit holds; a callee in another unit is seen only when it is
  `[[noreturn]]`.
- M2 reads the reason's words, not what its figure measures. It descends into what a made record holds by value,
  twelve levels deep; a record held through a pointer (a raw one or a `std::unique_ptr`) or kept in a container is not
  read. A mark citing a DESIGN entry stays undecided row by row
  (233 on the tree), however many cite one entry that holds the measurement; a list of the entries that do is left to
  a later tools package (DESIGN 1042).
- P2 reads the fields' types, not where they point: the iterator of a container in plain memory is listed too. An
  instantiation is listed where its position is a raw pointer only there (ranges' iterators over a pointer, a parallel
  job's bounds, an HTTP/2 endpoint's), though the template as written keeps no pointer. A field set to null by a
  plain store (`_p = nullptr`, which an optimizer may drop) is listed: only a volatile store zeroes.
- S4 decides by a function's name or its body: a function under a name that does not say pieces, whose body lies in
  another unit, is not seen, nor are pieces handed out through a parameter.
- The nine codes of the escape probe join their units' answers but cannot clear one: a row that units holding only a
  declaration answer undecided stays undecided when the unit with the body finds nothing, since that unit gives no
  row. A "cleared" answer of the defining unit that drops such a row is left to a later tools package (DESIGN 1042).
- V11 reads a constructor of a class template, and a constructor template, only in the instantiations the units
  make; a member function of a class template other than a constructor is read by no code of text, and a parameter
  that a template's constructor only reads is not listed (V5 reads no template either).
- V12 tells text from bytes by the forms of the table, not by meaning: a pointer to bytes beside a length whose name
  is not in the list (an offset, a `limit`) is listed, decided by its name or undecided, and so is one whose body only
  hands it to a callee outside the unit as a `const char*`; a text pointer that the body also casts to a pointer to bytes or gives to
  `memcpy` is taken for bytes and left out, and so is every parameter of an `extern "C"` function, text or not; a
  name in the vocabulary decides a row whose use tells nothing. A `const char*` beside an overload taking
  `string_view` is listed as any other, and a reader decides; a pointer whose type a template parameter makes
  (`const T*`) is not seen. A count of the pointer's own text is known by its forms (`strlen` and its kin,
  `char_traits<char>::length`, the `size()` or `length()` of a text made from it, a local made from one, four locals
  deep): a count a function of the unit computes is not, and there the bytes the callee takes still win. The plugin,
  one unit, gives no undecided row from a unit without the body, and a run that leaves out the unit with the body
  keeps a row that unit would drop.
- H4 reads one construction for the whole class, not what the test does with it: whether the test calls each method
  on the empty handle, or checks what the page promises of it, is not seen. Not seen either: a construction outside the
  body of a function of the tests (a field's in-class initializer, a global), even one a test then uses, a handle constructed through a helper or a template of the
  tests whose body constructs `T` in no instantiation the units make, and a handle no unit of the run defines (a
  header that no unit includes). A variable's first use is the first in the order of the source.
- H5 knows an assertion by its form: one made through a helper that is no concept (a `constexpr bool` of the tests)
  and one a concept makes of a parameter other than its first are not seen; H5 shares H4's last blind spot.
- P4 cannot tell which element an erasure from a node map or from one of `std`'s unordered maps removes, so a holder
  used after `erase`, `take` or `extract` there is undecided, as is one used after a call that takes the map by
  non-const reference, whose body may change the map or not: those rows are read one by one. Not seen: a lambda's
  body, one map reached under two names (a reference parameter and the field it aliases), a method of `this` that
  changes a field a holder points into, a holder made through a call (`std::next(it)`), an `end()` of a node map
  taken by a name other than a local made from `end()` (an `end()` passed to a helper and stored in its result is read
  as any iterator), a local `end()` moved through another name (`auto& r = last; --r;`, a pointer to it, a lambda's
  capture), which is still read as the end, an `end()` of an `ordered_map`
  taken before its first insertion (which that insertion invalidates), a map of the library's `detail` and the maps of
  the concurrent and immutable modules (their elements live on), and a set. A local iterator used after an insertion
  is undecided too: whether the insertion grows the table the tree does not tell.
- R3 reads the keep at the call of `add_timer` or of `every` in the function that makes it, and a keep made there and
  handed to a function that gives it to `add_timer`'s keep: a coroutine that loops on a strong word (F1's shape keeps
  the weak one), a registry other than these two, a keep handed on through two functions or more, and a callee whose
  body no unit of the run holds (a run over a part of the tree, the plugin) are not seen; through a function of
  another unit only the maker's own word is read, not a parameter of the maker's own type.
- S5 reads the returned expression: a slice inside a `pair`, an `optional` or an `expected`, a slice made by another
  function and returned from this one, a container reached through a call (`state().items`), and a piece cut by a
  method other than `subslice`, `first` and `last` are not seen.
- R4 reads the forms of the table on one function's graph, not what a callee or a holder does with the resource. Not
  seen: a callee that takes the descriptor and does not close it, an alias made through a call, a resource opened
  into a field directly, a coroutine, a lambda's body, and the opening functions of other names (`socketpair`,
  `accept`, `dup`, `pipe`). Listed though they are no leak, or may not be: a forked child that keeps the terminal it
  opened at its target number, on purpose, up to its `exec` (a decided row, false); a file handed to another holder
  whose result may keep it, as `io::lock_file` takes one (undecided); and a call between the open and the close of a
  library function that is not `noexcept` and whose body lies in another unit, which may throw or not (undecided).
  Taken as a release whether or not it keeps the resource: a record that lasts, constructed from the local with more
  than one argument or by an aggregate's braces, and a free or static library function returning a record that is
  given it in the returned value. Taken as the local itself whether or not it is a view of it: a named local
  constructed from it with one argument, so a record that takes the resource over that way leaves a row the record's
  own `close()` does not clear, unless that record is closed.
  Taken as no throw whether or not it throws: a method of the open object, or of a local that is it, whose body lies
  in another unit, unless E4 finds it throwing; a method that throws for something other than an empty or moved-from
  object leaves no row. Telling it apart would take that method's throws, which only its own unit holds.
- V13 reads the forms as written: a text pair, a text family's form beside a `string_view`, is read as a bytes pair
  is and listed without its expected form, as are the pairs of bytes and elements. Not seen: an overload whose
  defaults make another arity meet the pair, a member form spelled with a concept of another name, and a pair split
  across scopes (a base and a class).
- K5 knows a URL by its type or by its name: a text whose name holds `url`, `urls`, `uri` or `href` is undecided,
  since whether it can hold a userinfo the tree does not tell, and a URL kept under another name is not seen. Not seen
  either: a message that an error's `message()` builds later from a field, a text handed to a helper of another unit
  that builds the error there, a helper of the unit deeper than one call (beyond an error's helper one level down),
  a call's result made from the text by a function outside the unit and outside the derived forms (a formatter of the
  program's own), and an error made by a class whose name ends
  neither in `error` nor in `exception`, by braces or an assignment into its field included.
- X3 reads the layout of the class in the unit and the writes of the unit's functions: a write through a pointer or
  a reference to the field, or in a function of another unit, is not seen (the first kind; the second is joined by
  the driver), and neither is where an object that is not aligned to the line puts its line's boundary, so two
  fields less than a line apart may lie on two lines (listed though no line holds both). Whether a field is written
  by different threads, or read per request, the tree does not tell: the rows are read one by one. A class of
  another name (a `Core`, a `Shared`) is not read.
- G3 knows an admission check by its form: a check made by a function of another name before the start (a
  predicate the loop calls), a count compared two calls down from the started task or deeper (one call down, in a
  body the unit holds, is seen), a count kept in a plain integer and compared with a cap of another name (`++active >
  limit`), an accept or a start made through a helper of another name, and a loop whose accepted connection is no
  local are not seen; a comparison with a cap of connections, sessions, channels or clients by its name counts,
  whatever it compares. The started task's read of the connection is known by a call's name (`read`, `recv`,
  `receive`, `handshake` as a word): a read of another name before the check (`co_await c.next()`) is not seen, and
  the row it should keep is then decided clean; a check under a condition the read stands outside of counts as before
  it in the order of the source. A cap counts only by a count's name (package 1481): a cap of connections under
  another name (`limit`, `capacity`) is no check, and a started function whose body lies in another unit waits for
  that unit's answer, which a run over a part of the tree may not hold.
- G4 follows the key three functions up and down and through the locals of one function. A call of a method, or of
  a function defined outside the unit's own file, is taken as the key's source, its body not read: one that unmaps
  inside gives a false decided row. A key read from a field is undecided. Any call of `unmap()` in the key's
  expression counts, whatever it unmaps, and a table keyed by another type is not read.
- G6 does not see whether a path from outside reaches the growth, nor a bound held by another object, by a helper
  called before the growth or by the caller: the table's row answers both. A compare of its size is a comparison in
  the growing function, its lambdas included, one of whose operands reads the field's `size()`, `empty()`,
  `length()` or `capacity()`, directly or through a local made from it; it does not say the compare bounds the store
  (a size compared to write a count is one too). Not seen either: a store that is a local of a long-lived coroutine,
  however long it lives (the topic aliases of the MQTT broker's connection, a local of its session's coroutine, while
  the client's, a field of its state, is a row); a store kept in raw blocks without `size()`, such as the dynamic
  table of HPACK in its arrays of slots and bytes; the bodies of a template the library never instantiates, whose
  stores give no row until some unit instantiates them; a growth through a
  parameter bound to the field (a helper given the container), through a reference bound to a call's result, through
  an iterator or an algorithm (`std::copy` into a `back_inserter`), by `resize` or `assign`; a growth inside a member
  of the library's own container types (a place table's `enter`), whose own field is the row; a store in a global or
  a `thread_local`; a record a state holds only through a raw pointer, which counts as held only where a unit makes it
  managed; and the buffers of bytes and characters left out by design (a connection's and a reader's, which RULES 5,
  "Time and memory together", bounds).
- T3 reads one function: a slot reached through a pointer bound to it (a pointer may be rebound) or returned by a
  helper is not seen, nor a read handed to a helper (the copy made in another function), a compare-exchange made in a
  function the body calls or in a caller, a claim made by `exchange` or by a free `atomic_compare_exchange`, a word
  shared with no atomic member of the same record (claimed through another object's state word), an element of an
  array member of an element (`x.a[i].b[j]`, whose object is the element `x.a[i]`), or an object reached by two
  different expressions (an alias, an index into a table of R). The library's bounded rings, the ring of `channel`
  and `concurrent::bounded_queue`, reach their cell through a helper, so T3 sees them in no order: their absence from
  its rows says nothing of where they read the cell. A plain tracked member that is no element is not
  read: a form that read it too gave 12 rows more on the tree, every one safe (read after its claim and reached again
  only through a loop's back edge to the next claim, read under a lock, or written once before publication), and was
  left out (DESIGN 1135). A read after the claim that a loop's back edge leads to the next turn's claim, where the
  same variable names another object, is listed; the tree has none.
- T4 reads one function and the order alone. Which holder of the stored object goes last it does not decide: a store
  with a fence after it gives no row even where the object's last other holder went before the fence (a bucket's
  dummy held only by its slot's plain word from its `if`'s end to the fence, DESIGN 1390), and a row whose object a
  longer-lived holder keeps is right as it stands. A call on the path is not followed, so a fence or an ordered
  operation inside the callee leaves the row standing (undecided), and an ordered operation of a caller after the
  call is not seen. The graph with exception edges is read only where every path of the plain graph is ordered, and a
  call there is taken to throw unless it is declared `noexcept`: whether it throws on that path is not read. A
  construction that may throw is read as reaching the end, a `try` around it whose handler goes on to the fence not
  read (the row stays undecided). An
  order that is no constant (a function forwarding its caller's order) is not read and its store not listed; the
  order is chosen at a call the tool does not follow. The ordering step is read by the processors' mapping, arm64's
  and x86's, under which a read-modify-write of `acq_rel` or `seq_cst` orders the stores after it; the language's
  model promises that of a fence alone, so a target whose read-modify-write is no barrier to later stores would need
  the fence, and T4 would not say so. A free `std::atomic_store_explicit` or `atomic_compare_exchange_*` of a tracked
  word does not exist (the library's atomic is a class), and a store through a type that is no `sgcl::atomic` or
  `atomic_ref` (the engine's own words) is not read; nor is a plain assignment of a tracked word, which is no atomic's
  store. A temporary is known as a value materialized at the call: one a callee returned by reference is a named
  holder's, read as such. A null is known only as `nullptr` or a default-constructed `tracked_ptr`: a handle's
  default state stored is listed as any value.
- M3 reads the variable's own type: a counted block reached through a pointer, a reference (the holder's), a
  temporary never named, or a record the variable reaches through a pointer is not read. Whether a moved or swapped
  local's block reaches a managed object's member is not followed (undecided), nor whether a returned one does at the
  caller. A class marked `// counted:` is taken at its word; its bodies are not checked.
- M4 reads the lexical scope of a local: a local moved from before the suspension is still listed (its moved-to
  holder is the frame's or the callee's, whose memory is the same kind), a temporary alive across a `co_await` (a
  range-for's range bound to a call's result: its `__range` is a reference) is not, nor a local of a coroutine whose
  frame the library does not make (a program's). A parameter is listed where the body has any `co_await` or
  `co_yield`; the initial suspension of a lazy task is not counted as one.
- M5 reads the unit: a slice handed out in another unit, a growth through an iterator or an algorithm (`std::copy`
  into a back inserter), a buffer another thread reads (which stays managed, RULES 3.6 c) and a record made managed
  only in another unit are not seen. Whether an array that is grown and never shrunk is built once and kept (DESIGN
  1399, decision (2)) or grows for its holder's life it does not tell (undecided). A class template's field whose
  element the pattern spells with a template parameter is left out whoever instantiates it: also where the library
  alone does, with a plain element (`detail::FftTables<T>`, made with `float` and `double`, built once and kept); such
  a field is read by hand.
- T5 reads the engine's units as text where the macro is concerned: an acquire written before the access counts on
  every path, a branch the access does not follow included. Its records are those reached from a page's slot
  (`pointer_of()`), from a word read from one, or by a parameter a call gives one; a record reached otherwise (a list
  or a registry of the engine's) and an access by a function of another class the collector calls are not read. The
  collector's code is `detail::Collector`'s members and the lambdas in them. A `std::atomic` member other than a weak
  cell's `target` is not read.
- W7 decides "the same mutex" by the member's declaration: two objects of one type, or a child under its parent, are
  one key, and such a row is no deadlock (marked). It reads a hold of a local guard and of a member's `lock()` to its
  block's end or its unlock as a statement of that block (a release inside a block within the hold ends it for the
  rest of that block alone, in a switch's body up to the next `case` or `default` label); a lock taken by
  `try_lock()` is read only where a local guard adopts it (`adopt_lock`, a hold that takes nothing); a guard a callee
  is handed as a parameter (`post` taking the write lock by `try_lock()` and passing its guard to `_flush_now`) is no
  hold in the callee; a guard in an `if` or `for` initializer, a mutex reached through a pointer member or a function's
  result, and a namespace's or a local's mutex are not read. Its reach follows the direct calls of the library's
  functions: a call through a pointer, a `std::function` or `sgcl::function`, a virtual call's overrider (the declared
  function's body is read), a lambda a `std` algorithm runs, a task awaited from a variable, a destructor that runs at
  a scope's end and a plain function returning a task that another coroutine makes are not followed. It does not
  follow the values that decide a branch, so it does not decide whether a way can run: a take on a failure path only
  (package 1433's case) is listed as one on every path, and so is a way no value lets run (the eleven marked rows of
  ssh: `post` under a channel's lock reaches `fail_with` through `_out_done`, which `_start_out` calls on a refused
  write only when its caller passes no `refused`, and the inline flush always passes one). A hold handed to a callee
  by an adopting guard is followed as if the caller kept it (`PoolState::put`'s row, marked).
- The harnesses of `tests/fuzz` and the programs of `benchmarks/` are not read: the configure the lint makes does not
  name them.
- It reads the units as this machine configures them: code in a branch of `#if` for another platform is not read, and
  its findings are that platform's run's. Of the variants of the library it reads two, without `SGCL_SIMULATION` and
  with it; the variants the tests build with settings of their own are not read, and the units of the tests other
  than `tests_sim` only without the macro.
- A unit of the simulation's variant is left out when the text of the files it includes does not name the macro; a
  file whose code depends on it through another macro defined in a file it does not include cannot exist (the macro
  comes from the command line), but a mention in a form the check counts as neutral (a comment, an `#error`) that
  changed the code would be missed.
- A mark in a branch of `#if SGCL_SIMULATION` of a file in which the units of the variant skip nothing else (a file with
  no `#else` of the macro and no branch for another platform) is not held to a finding: the tool learns that the variant
  read a file only from the lines its units skipped there, so it cannot tell such a file read in full by the variant
  from one the variant never read; it would need the tool to list the files each unit reads. The other way round, a mark
  in a skipped branch (another platform's) of a file that only the units of the variant read, a file of `src/sim/`,
  fails as having no finding, as it did before the variant was read: the plain units, which did not read the file, left
  no record of it.
- A header that no unit includes is not read: there is no unit per header in the compile database.
- An element type that no unit instantiates is not looked into: `std::vector<std::tuple<int, string>>` declared and
  never used gives nothing; a use (a `push_back`, a destructor that runs) makes it found.
- A rule without a code here is not checked by it: the keys of hash tables are `tools/lint_std_hash.py`'s, the reads of
  the clock and of chance `tools/lint_sim.py`'s.

- A run with `--changed` reads only the units of the change, and the plugin one unit per compile; what they cannot
  see is listed under [The units a change touches](#the-units-a-change-touches) and [The plugin in the agents'
  builds](#the-plugin-in-the-agents-builds).
- In a unit under a precompiled header the plugin compiled, V3 reads again the header's coroutines that are functions,
  not a coroutine lambda inside a function of the header: a view in such a lambda that only a record the unit makes
  managed turns into a finding is not given there. The compile of that unit without the header gives it: the run of
  the whole tree (its compile database has no precompiled header), which every merge gate makes with
  [its memo](#the-whole-tree-with-the-units-outputs-kept), and the build of the library without its header at a
  stage's close ([the precompiled headers](README.md#the-precompiled-headers)); the merge gate's own build, the
  `agent-int` preset's, keeps the header (DESIGN 1367).
  Reading those lambdas again as well would close it ([under a precompiled header](#under-a-precompiled-header)).
- A change of the plugin, `rules_lint.cpp`, `baseline.h` or `build.sh`, compiles every unit compiled with it again,
  whatever the change concerns: the plugin's path, on every unit's command line, holds the hash of the three.
  Running the lint as a pass of its own beside the compile would leave the objects alone, but that pass is the
  compiler's front end again with the plugin's walk, 30–95 % of a unit's `-c -O3` compile (CPU time, under a load of 35–38 on 2026-11-06:
  `src/core/string.cpp` 95 %, `src/txt/format.cpp` 80 %, `src/net/webdav/client.cpp` 63 %,
  `src/net/http/client.cpp` 30 %), paid by every compile; it is not done.
- **The roads package 1459 left** ([above](#the-roads-of-package-1459)). Of the review's 84 roads, those that are a
  name or a form a code's list does not hold are not read: a call of the system or of `std` outside W2's list (a
  thread's `pthread_join`, `std::thread::join`, a `std::mutex`'s lock; W6's list, async's thread forms, shares no
  entry with W2's and names none of them either), a byte copy of libc beside `memcpy`, `memset` and `memmove` (B1),
  K1's forms beyond the strings and the byte and character containers, a callable handed on through a
  `std::function` or `sgcl::function` built first and then passed (V1, V2: the function's own constructor keeps the
  closure, a road through the library's type-erasure no matcher follows), `task_group`'s spawn (T2), an R3 keep
  through a wrapper or an accessor, a member initializer's call (E4), a W4 wake in a body of another unit, and the
  forms of A2, V3, V4, G2 (a virtual call, a function object), W1 (a predicate, a helper), C2, C3, C4, C5, B2 and
  F1 the review named. Each is a name list's growth, and each code's list stays as it was until a package grows it
  with its fixtures. A `noexcept(expr)` of a template is decided only in an instantiation whose specification the
  unit evaluated; one no call evaluated is not read, and a dependent callable of a template's pattern is read only
  in its instantiations, so one in a template no unit instantiates is not read at all.
- **The roads' own bounds.** D3 reads a method the destructor calls three calls deep and no further, and a method
  whose body lies in another unit not at all (as the walks of DESIGN 899 read a unit alone). C1 and C6 read a type
  through eight levels of template arguments, packs and bases, no deeper. A row's state is decided finding by
  finding: it takes the state `road` only where every finding of it is a road's, so a road's finding beside an old
  one on the same line (a store a road reaches and a copy the old walk finds, one assignment) gates with it. That
  the old steps stand beside the roads is held by the fixtures (the run without the roads, [its test](#its-test)),
  not by a reading of the tree: a form of a breach no fixture holds is held only by the code's structure.

## Its test

`tests/tools/rules_lint_test.py`, the ctest `rules_lint_test` (label `tools`), runs the driver over a small tree of
fixtures whose every line says which findings it must give: the codes and their states, then the baseline (written,
kept across lines added above, a new finding, a fixed entry), the marks (without a reason, with no finding, in a branch
of `#if` this platform skips) and a unit that does not compile. The fixtures are read a second time without the roads
of package 1459 (`--without-roads`), and the two runs are held together: every row of the run without the roads
stands in the first in the same state, holding its findings and found by an old road; every row of the first that no
road found stands in the second; and no finding of the second carries a road. `src/roads_beside.cxx` holds the
breaches written the old way beside a road that the package's review found demoted or lost (a C1 whose first breach
only a pack shows, D3's copy on the right of an assignment whose left side a road reaches, the road's store beside it
in the row, and D3's copy in a range-for's init-statement), and two lines that stay silent: `get_plain()` in a
container's own destruction and a callable made by a parenthesized list of a template's dependent arguments. The fixtures of H1 (under `tests/tools/rules_lint/fixtures/`),
`sgcl/fixture/handles.hxx` with `src/handles.cxx`, hold 15 classes it lists (one of them marked) and 11 it must not
(a method no file defines among them, at the third call and, not listed, at the fourth); those of M1, `sgcl/fixture/plain.hxx` with
`src/plain.cxx` and `tests/plain_test.cxx` (a record only a test makes), 16 fields it lists and 9 it must not (8 lines
marked `expect: none` and one whose `// plain:` mark stands in place of an expectation); four of the 16 are two pairs
of records on a cycle through a `std::unique_ptr`, made in the two orders. The nine codes of DESIGN 899 have fixtures
of their own, given as the lines a code lists and the lines it must not: D3 `src/sweep.cxx` (18 and 12, one of them an
explicit destructor call that E1 alone lists), W2 `src/blocking.cxx` and a future's wait in `src/callables.cxx` (14 and
11), V2 `src/spans.cxx`, a span field in `src/views.cxx` and a job's capture in `src/jobs.cxx` (14 and 8), V3
`src/awaits.cxx` with the public coroutines of `sgcl/fixture/awaits.hxx` (25 and 31: the paths from a `co_await`
that end in a `co_return`, a `break`, the other arm of a `?:` or the other branch of an `if` among those it must not
list, a straight path, a loop's back edge, a handler of the `try`, a view through `get()`, a `for`'s init, a lambda
coroutine's view, a generic lambda's and a nested lambda's across its own `co_await`, a view through a captured
`tracked_ptr`'s `->`, a lambda coroutine inside a generic lambda's body, in a default member initializer and in the
initializer of a variable of a namespace among those it lists, the lambda coroutine's own parameter, a plain lambda
inside a coroutine, a view made after the inner lambda's `co_await`, a view of a `string` captured by value and of one
captured by reference, and a view made from a lambda coroutine's `string_view` parameter (and that parameter itself)
among those it must not; `fixture_fallback`, sent to the fallback by its annotation, lists a straight
use, a `for`'s back edge, a `while`'s condition, a `do`'s body and a `for`'s init, and not a variable made in each
turn, a use before the `co_await` alone and one before a loop that awaits), T2 `src/jobs.cxx` (10 and 5, three of
them T1's alone: a pointer to a plain record, a capture by reference, a `std::thread`), G2
`src/encoding/recursion.cxx` and, outside its modules, `src/recursion.cxx` (7, one of them marked, and 8), I1 the
headers `sgcl/<module>/fixture_*.hxx` and `sgcl/time.hxx` with `src/core/upward.cxx` and `src/txt/upward.cxx` (5 and
10), A2 `sgcl/fixture/params.hxx` with `src/params.cxx` (7 and 7), E4 `src/noexcept.cxx` (10 and 20, a `std::rethrow_exception` directly and through a callee among those it lists, a rethrow in a `QuietWakes` scope, in a `try` and in a function that is not `noexcept` among those it must not), W4 and W5 (DESIGN 1130) `src/wakes.cxx` with stubs of async's names (W4 21: a named wake, one returning `bool`, one through a call, before a `QuietWakes` scope and after its block, in a handler, an event's `set`, a delay queue's `insert`, `enqueue<false>`, a `spawn`, in a destructor, a named lambda that wakes called, one called in place, and the wakes in the bodies of `noexcept` lambdas, a named one called in a function not `noexcept`, one called in place, one that wakes through a function of the unit, one a template hands to a thread, one handed to a `std::function` (T1 too, at the call) and one stored behind a pointer and never called; W5 2, a loop's body and one through a call; and 29 it must not: in a `try`, in a `QuietWakes` scope and a block it holds, quiet or caught in the callee's body, a `send` returning an operation, a `noexcept` callee, `enqueue<true>`, a lambda's body, a discarded branch, a constructor, a walk that catches, a lambda quiet in its body (the wake and the call), one called in a `QuietWakes` scope, one called in a `try`, one that wakes nobody, the calls of two `noexcept` lambdas, listed in their bodies, a wake in a `QuietWakes` scope of a `noexcept` lambda's body, one in a `try` of the body of a `noexcept` lambda handed to a thread, and one in a lambda not `noexcept` that a `noexcept` function hands to a thread) and `src/wakes_real.cxx` over the library's own headers (W4 2, a channel's `close` and `try_send`; W5 1, a walk of an event's `set`; and 2 it must not, a quiet close and a coroutine's loop), W4 besides on 3 lines of a `noexcept` constructor's wake on a part it named before (its address handed to a registry, an argument of a call, `this` handed out; package 1467) and not on 2 (a method called on the part, the part named after the wake), W5 besides on the fifteen starts in a loop of G3's `src/net/later_net.cxx`; F1 (DESIGN 938)
`src/weak_frames.cxx` (11, one of them a view V3 lists too, and 6: the old shapes of the HTTP/2 ticker, the reverse
proxy's health checks and the uploads' sweeper, an assigned holder with a reference, a raw pointer and a view, a
reference, a raw pointer and a guard whose own initializer locks, and a lambda coroutine among those it lists; a
range-for whose every `co_await` lies inside the hold, a walk by index, a holder kept for the coroutine's life, a
reference to `lock()`'s own `tracked_ptr` and a lock after the last wait among those it must not, beside the fixed shapes,
the tick, the child round and a lock in a block of its own, whose lines carry no expectation and give nothing); V4 to
V7 (DESIGN 961) `sgcl/fixture/text.hxx` with `src/text.cxx` and `tests/text_test.cxx` (V4 9 lines, in `src/`, in the
header's default and in a test, and 10 it must not, a text and an `int` among them and a literal inside a
requires-expression, `sizeof`, a `decltype` and a `typeid` that does not evaluate; V5 13, V6 3 and V7 4 lines, and 22
lines of the header they must not: a text kept in a member, an insert, a map's `operator[]`, a capture, a library
error or a callee that keeps it or takes it by value, the same object or a piece returned, a callee outside the unit,
a coroutine's frame, a callback's type, a virtual function, a coroutine's `string` by value, a view kept as a view or
only read, a local copy, a `std::string` for a call of libc and a callee's own copy); V8 to V10 (DESIGN 1031)
`sgcl/fixture/elements.hxx` with `src/elements.cxx` and `src/elements_user.cxx`, a second unit that holds none of the
bodies, `sgcl/fixture/fan.hxx` with `src/fan.cxx`, helpers calling each other eight times a level, five levels deep,
and `sgcl/fixture/order.hxx` with `src/order.cxx`, chains of helpers walked in an order that meets a cut answer again
and a whole one too deep (15 V8, 27 V9 and 9 V10 lines, and 18 that give none of the three: an override, a sink, a `string_slice`,
tracked elements with `capacity()` and with `owner()`, an operator, `detail`, a class named as a detail type, a
provider, a container's own member, a `const T&` a unit makes a `vector`, a text handed to a callee outside the unit,
three texts read six calls deep, a `std::vector` S1 alone lists, and a text compared as text and one given to `std::swap`,
which S2 and V5 alone list); the nine codes of the escape probe (DESIGN 1042) `sgcl/fixture/escape.hxx` with `src/escape.cxx`, the unit that holds
its bodies and K2's functions, and `src/escape_user.cxx`, a unit that includes the header and holds none of them (62
lines: K2 13, H3 11, K3 6, K4 2, L1 7, E5 5, M2 6, P2 9, S4 3; among them a default constructor delegating to one whose
body lies in no unit, a synchronous wrapper declared before its entry and after it, a coroutine handing the word on to
another, a free helper handed the word, an inline wrapper reaching a public out-of-line method, a close dropping its
state whole, the template deleting `bool` beside a literal constructor, a document's value node and a store, a getter
whose callee only the object's fields reach and an operator a parameter reaches, a `unique_ptr` of a class template's
instantiation, a destructor zeroing through a helper whose body lies in no unit, a non-public base's bounds, heap
arrays of bytes, a record holding a growing buffer, a member, a record owning heap state and a call's result, a record
copying its secret member into its growing request and one whose later call copies through the pointer its
constructor kept, a piece cut from a secret, a close handing its wiping lambda to a gate whose close lies in no unit, a
template iterator that does not zero its pointer and one whose position is a pointer only in its instantiation, and a
made record holding by value a record and a template's instantiation with fixed-size `unique_ptr`s; and the forms they
must not list: a method that tests the word first, calls a helper that tests it or tests through
`operator bool`, a private method reached after a test, an entry that tests before it hands the word on, a handle
whose default constructor makes its state or delegates to one that does or to the copy constructor from a made value,
and a lambda's body; a secret a close resets and one a helper it calls resets, one a gate's close resets through the
lambda it is handed, a list of secrets a close swaps with an empty one, and a value holding a secret without
`close()`; a conversion returning `secret_text` and one that reads no secret; a class with the whole literal form and
a text constructor of a class without `parse`; a `noexcept` method with a parameter, a getter whose callee throws
`std::length_error` alone, calls whose object the body tested before and a lambda's call operator; marks naming a
figure in MB and a path under `tests/`, a mark at a fixed-size `unique_ptr` and a field whose type names the template
parameter; bounds both zeroed, by the destructor and through a helper, two template iterators zeroing their pointer
through a cast to a pointer to volatile, a slice-like template instantiated without its destructor, an interface
value's `void*` zeroed and a pointer to a record no unit makes managed; a result of strings that are no pieces of the text; a buffer reserved at
its final size, a `secret_bytes` local, a local that takes no secret byte, heap arrays zeroed before their free, a
buffer grown before it took the secret, a parser's token, vectors of keys and of records that zero themselves, and a record that keeps the password in a
secret form and grows only its reply),
with four lines of older fixtures that P2 and M2 list beside the codes those fixtures were written for
(`src/info.cxx`, `src/views.cxx`, `sgcl/fixture/bindings.hxx`, `sgcl/fixture/plain.hxx`); the seven codes of DESIGN 1052
`sgcl/fixture/seven.hxx` with `src/seven.cxx`, the unit that holds its bodies and P4's functions, and
`tests/seven_test.cxx`, a unit of the tests that constructs and asserts its handles (47 lines: V11 3, V12 5, H4 4,
H5 3, one handle with both, P4 20, R3 5 and K5 8, and a plain constructor beside them that V6 lists; among them a
constructor template, a `char const*` and one through an alias, a handle a test assigns before its first use, one
asserted only negated, one without `_handle_word`, one whose default constructor makes its state, a field of `this`
erased, a range-for erasing from a flat map and from a node map, a call taking the map, an alias of the map, a
structured binding of an `emplace`, a `sorted_multimap` cleared, a local iterator after a rehash (decided) and after
an insertion (undecided), an `end()` assigned another position before an erasure, and one stepped back, by its own `--` before and after, by `std::advance`, by `std::swap` and by a helper taking it by reference (undecided), a weak field's `lock()`, a record pointing at its maker by a parameter a call of
the unit passes itself and by one no call shows, a ticker, a URL's text through a concatenation, a local, a
function named as an error, an error's helper that hands its parameter raw on one path, a helper of another name
that does and a helper's local copy of its parameter; and the forms they must not list: a template's constructor that only reads its string
and one whose text a template parameter makes; a deleted function, a `char*`, a `const char (&)[4]`, a
`const char* const*`, a `string_view`, a callback's parameter and a function of `detail`; handles a test serves by a
variable, by a temporary, by an assertion through a concept of the tests, a class template, and a member class of a
class template whose tests make another instantiation of it, and a handle without a public default constructor for H4,
and not served by a field's in-class initializer of the tests (`untested_handle` stays listed); an insertion
into a node map, a reference into an unordered map after an insertion, an iterator found again, a path that returns
after the clear, an erasure that leaves the loop, a node map's `end()` kept through a loop of erasures (package 1467), a holder made after the change, a copy, copies of an element that
is a pointer or a `tracked_ptr` over a flat and a node map, a call that changes nothing, another map changed and a swap of `std`; `add_weak_timer`, a record that does not point at its maker and a
ticker capturing a `weak_ptr`; a URL through `url_in_message`, its host, a text not named as a URL, a helper of
the unit that hands its parameter to `url_in_message` itself, a helper of another name handing it only to that one,
a helper whose parameter decides only the error's code and a callee returning literals alone), with H4 on 30 handles of older fixtures (one of them
marked) and H5 on two (`sgcl/fixture/escape.hxx`, `sgcl/fixture/handles.hxx`, `sgcl/fixture/plain.hxx`); the codes of
DESIGN 1076 `sgcl/fixture/two.hxx` with `src/two.cxx`, the unit that holds its bodies and R4's functions, and
`src/two_user.cxx`, a unit that instantiates the header's `TwoQueueState` without the body of the function its `push`
hands the keep to (26 lines: S5 4, R3 2, V12 3, R4 12, V13 4 and a constructor beside them, out of line in `src/`, that
V6 lists; among them a value's inline method, a state's method, a local slice made by the conversion, a call handing
the maker's word to a function of the same unit and to one of another unit, a pointer whose name says text beside an
offset, one the body makes a `string_view` of and one neither the use nor the name tells, a library `open` never
closed and closed on one path only, a descriptor, a directory stream, a throw, a call of another unit's function and a method of the open object followed by such a call
between the open and the close, a descriptor given to a function returning a number, a file read through a
temporary reader made for a `const&` parameter, never closed and closed on one path only, a file lent to a function
returning a record and one leaking on a path that never lent it, a pair without its expected form, one whose expected form has another arity, a text pair and a trailing
requires-clause; and the forms they must not list: a slice of trivially destructible elements, a slice member and a
string's characters; `add_weak_timer` behind the function and a parameter not the maker's own; a pointer beside a
length, one cast to bytes and an `extern "C"` function; a library `open` closed, returned, stored, copied into a local
that closes it, closed in a handler that rethrows and by a guard made by braces, a descriptor closed, given to
`fdopendir` and handed on in a returned value, one a lambda of the function closes, a call that may throw between
the open and the close of a `noexcept` function and a method of the open object whose body another unit holds; a pair with its expected form,
a family that is no data and a member form with no span beside it); and T3 (DESIGN 1135) `src/plain_read.cxx` (13
lines in 11 functions: a steal's copy of one element of the victim's ring and its assignment of another into the
thief's own; the pop of an owner's own ring, undecided; a dereference, through a pointer, of an element of a `vector`
member before the claim; a claim through an `atomic_ref` of the member in parentheses, in braces, with its argument
deduced and through a named local; a steal in a lambda's body; a member of an element, and one read through a
reference bound to the element, undecided; and an element of a plain array's element and of a `vector`'s element;
and 8 functions it must not list: a copy after the claim, also through an `atomic_ref` and in a generic lambda, a
load through `atomic_ref` before it, a copy in a function with no compare-exchange, a compare-exchange on another
object of the record, and a cell and a grid read after the claim); and T4 (packages 1391 and 1401)
`src/relaxed_stores.cxx` (25 lines in 24 functions: a relaxed store with nothing after it; one beside a path with a
fence, before an acquire fence and before a release store; one followed only by a `seq_cst` store, an atomic's `=`, an
`atomic_flag`'s `clear()` or `std::atomic_store_explicit` of `seq_cst`, none of them a read-modify-write; a fence
only at the start of the next turn of a loop; a return and a throw before the fence; a store before a call of a
function of another unit, undecided; one before a call that may throw and then the fence, and one inside a `try`
whose handler returns, and one before a constructor and one before a new-expression that may throw, all four undecided; a temporary stored before a fence, a kind of its own; a compare-exchange with
an acquire success; an `atomic_ref`'s store; an exchange; a store in a lambda's body, with the fence after the
lambda's call in the enclosing function; a marked one; and the two range builds of the tree cut with their fence
taken out, split_list's two links and skip_list's; and 16 functions it must not list: a release fence, a constructor declared `noexcept` before the fence, an `acq_rel`
`fetch_add`, an atomic's `++`, `std::atomic_fetch_add_explicit` of `acq_rel` and `std::atomic_exchange` after the
store, a fence after the store in the same turn of a loop and one after the loop, a `seq_cst` compare-exchange, a
release store, stores and a compare-exchange of null, an order passed as a parameter, a `tracked_ptr<Derived>` a
variable holds converted at the call, and the two range
builds as the tree has them); the codes of package 1401 in `src/counted.cxx` (M1 and M2: a record made managed whose
counted members — a `CountedVector`, a `CountedString`, a `CountedPtr` of a record holding counted memory, a
`CountedArray`, a class marked `// counted:` — give no row, beside a class unmarked (M1), a struct with a plain and a
counted member (M1, the counted one named), a `CountedPtr` of a `std::vector` (M1), a `std::vector` and a `std::map` of
counted strings and a `CountedVector` of `std::string`s (M1), a class whose `counted:` begins a wrapped line of its
comment (M1), and a `std::unique_ptr` of a record
holding counted memory (M2, named); M3: a counted vector in static storage, a static member declared in its class and defined outside it
(one row, at the definition), a counted string in `thread_local`
storage, a record holding one in static storage, a function's `static` and the locals of a call that never suspends
and of a lambda, decided, a local moved and one swapped into a holder, undecided, and none for a returned local, a
reference, a pointer, a capture by reference, a reference member and a coroutine's local; M4: a `std::vector` and a `std::string` alive across a `co_await` of
their scope (the second in a loop's turn), a `std::unique_ptr` and a `std::string` parameter by value, and none for a
counted local, a scope that ends before the await, a local whose only await is its initializer, and a callable and a vector a template parameter makes; M5: a `vector`
and a `CharBuffer` grown and cleared, a `vector` given back by a swap with a new one, a `vector` grown alone (undecided) and one of a record held by value grown by
its own method, and none for a `vector` handed out as a slice, one of tracked pointers, one of `function`s, one grown in the constructor
alone, one built by a builder's local and by a body that makes its owner, one of a record never made managed and a class template's `vector` of its parameter, grown and shrunk, made with `int`; and in G6's `src/net/stores_net.cxx` and `sgcl/net/fixture_stores.hxx`
the ten arrays of a state's chain that G6 lists or leaves (a buffer of characters) and no body shrinks, undecided, two
of them across a held header: a field of the header grown by the header's body, its holder made by the unit, and one
the unit grows, its holder made by the header); T5 in `src/core/detail/collector.h`, an engine file by its path, with
its unit `src/collector_walk.cxx` (12 lines in 4 functions: the walk cut before R3-F1, its relaxed load of a node's
link and what follows, the walk cut before R4-F1, its stores into a node's two words and the container's words after
a hidden read alone, the check cut before R3-F1, its acquire load, and a lambda's store into a cell a call gives its
parameter from a slot; none for the walk and the check as the tree has them, the containers reached after the
acquire, a container the collector holds itself, and a slot's access by a class that is not the collector); and E7
(DESIGN 1149) `src/across.cxx` with the
declarations of `sgcl/fixture/across.hxx` and the bodies of `src/across_defs.cxx` and `src/across_more.cxx`, a third
unit one of them calls (11 lines: a call of another unit's throw directly, through a function of the unit, through a
header's inline function and through the third unit, a constructor of another unit, decided, and a function no unit
holds the body of, undecided; a handler of a sibling type around a throw of the unit, around a call of the unit's
function whose own handler lets it through and around a call of another unit, a throw of the function's own past a
handler of another type, and a throw past an inner handler whose outer one rethrows; and 8 it must not: a throw in a
function not `noexcept`, a method of another unit that throws nothing, a line of calls of functions of another unit
that throw nothing, catch what they call, throw only a broken precondition's type or are declared `noexcept` (one
whose body no unit holds among them), a function of the system under an `asm` label, a handler of a base and one of
all, a call inside a handler of its type, whose `throw;` is E4's, and an outer handler's `throw;`, whose throw is
listed at the call; and of summaries cut at the bounds, the calls of another unit's function of seventy dependencies
and of the unit's own, undecided, beside both called inside a `catch (...)`, none), beside its undecided rows of calls whose function no unit
holds in `sgcl/fixture/escape.hxx`, `src/noexcept.cxx`, `src/two.cxx` and `src/wakes.cxx`; E7's rethrown types
(package 1481) `src/slots.cxx` with `src/slots_shared.hxx` (a task of the fixture's own, `sgcl::async::task`, and the
declarations) and the bodies of `src/slots_defs.cxx` (14 lines: the reactor's walk of wakes with a step that throws a
second type, a capture around a call through a pointer, a slot whose address leaves, an out-parameter and a waiter's
field another unit fills with a second type, a field a helper fills from a handler that a second type reaches, a
field no unit writes, a task's wait whose coroutine lets out a second type, through a `co_await` too, a coroutine of
another unit, a task held by a parameter, a `throw;` around a thread's start under a handler of `std::logic_error`,
a `std::thread` built in place by a vector's `emplace_back` under `noexcept`, the channel's close of the library
through another unit's cancel, its error kept through two parameters, from a start of a class deriving from
`std::thread` in a third unit (`src/slots_start.cxx`); and 13 it must not: each of those forms with the captured type
caught, the task through a local and `spawn`, a `throw;` whose `try` block lets out nothing, and an `int` built in
place); since the package's fix round 1, `src/slots_callable.cxx` (5 lines: a capture under a handler of
`std::system_error` around a call of `sgcl::function`'s shape (its invoker through a pointer), a pointer member's, `std::function`'s and a virtual's of a class
not final, each any exception, and a second type through `StoredException`; and 4 it must not: the same under a catch
of all, a callable whose body the unit holds, a virtual of a final class and `StoredException` holding
`std::system_error`) and `src/slots_forms.cxx` with Collect's body in `src/slots_start.cxx` (17 lines: a
reference member bound to the caller's local, here and with its constructor in another unit, a field written through
an accessor's reference, and a second type through `make_exception_ptr`, `std::exchange`, `std::swap`, an optional's
`emplace` and `*` and its `value()`, a brace list, a member init and a static, a jthread's start,
a list's `emplace` and a deque's `emplace_front` of a thread, a function returning a task, `result()` and a
`co_await` of an awaiter that is no task; and 14 it must not: a member by value, an accessor's const reference, and
each of the others holding `std::system_error` alone, a default jthread and a list of `int`); since its fix round 2,
`src/slots_apart.cxx` with the bodies in `src/slots_apart_defs.cxx` (1 line: a parameter the other unit writes a
second type into; and 2 it must not: a parameter that unit walks and leaves unwritten, a function's and a
constructor's, under a handler of the captured type); and U1's virtual in a
joined body (`src/bindings.cxx`, the bodies in `src/bindings_defs.cxx`: a virtual the object's class overrides with
a binding, undecided, and a final one, none); W7 (package 1437)
`src/locks.cxx` with the connection of `sgcl/fixture/locks.hxx` and the body of its write in `src/locks_defs.cxx`,
the two shapes of ssh's self-deadlocks reduced (11 lines: the CLOSE posted under the channel's lock, decided across the
two units, and the EOF posted so, decided in the second, by the refused write's way of four functions; the refused
exec's channel closed under its lock; a member's `lock()` held to its `unlock()` across the call; a guard let go of
in one branch only; a lambda called under the lock; a call under a `case` and one under `default` that a switch
reaches holding after another case let the lock go, and one under a `case` after a case whose release stands right
after its label; a guard adopting a lock `try_lock()` took; and an `async::mutex` held across a `co_await` of a task that takes it, beside a second guard of two channels in a fixed order, marked; and 13 it must not: the tip's fixed forms,
the close after the lock's scope and the failure handed to a task, a guard and a member's lock let go of before the
call, a member's lock let go of earlier in the call's own branch or right after the call's own `case` label, a guard let go of in a branch that takes the member
again there, a deferred guard, the other member of the same record and a call that takes it, a lock the callee does not
take, a call after the guard's scope and a task started under the async lock and not awaited); and W6 (DESIGN 1234)
`src/blocking_waits.cxx` on the real headers of async and of `net::connection` (18 lines: the `wait()` of an
operation, a task, a promise, an event, a sleep and a select, `lock()` and `lock_shared()` of async's mutexes and a
std guard made over one, a condition variable's wait over a lock, a range-for over a channel, a method `x` beside
`async_x` of the class's own and of a base's, a connection's `close_write()` beside `async_close_write()`, in a
coroutine lambda and in a template's coroutine in its instantiation; and 11 it must not: the awaited forms, a deferred
guard, a select with an `otherwise` case, a `close` with no `async_close`, a lambda that is
no coroutine and a function that is no coroutine) and `tests/blocking_waits_test.cxx` (a test's coroutine, 1 line,
and a thread's function, none); G6 (package 1270) `src/net/stores_net.cxx` with `sgcl/net/fixture_stores.hxx`
(11 lines: in a state `make_tracked` makes, a store grown with no compare of its size, one grown after a compare of
its size, one after a compare of a local holding its size, one after a compare of an iterator alone (no compare of
its size), a map grown by its `operator[]`, a store of the map's element grown through that `operator[]`, one of a record the
state holds by value and one grown through a local reference, decided, and in the header a public class's store that
only its public member grows, undecided; and two that case 30 reads with the header held: a store of the header's
record that only the unit makes a state, grown by a function of the header no unit calls, undecided, and a store of
a record a state of the header holds, grown by the unit through a reference to the record alone, the unit calling
nothing of the header's that makes the state, decided; and the forms it must not list: an `optional`'s `emplace`, a buffer of
characters, a string, a store grown in the constructor alone, one of a fixed capacity and a parser's stack that only
a stack holds); and the fixtures of the walk under a precompiled header (DESIGN 1290),
`sgcl/fixture/held.hxx` with `src/held.cxx`, `src/held_defines.cxx` and `src/held_pure.cxx`, whose lines case 30
reads below. The first run reads 83 units and checks 1060 findings on 1369 lines with an expectation.
It also checks that the rows of V8 to V10 carry the function, the type, the answer and the form, that V8 is the
answer `reads` and V9 `keeps` or `undecided`, and that the parameters of `sgcl/fixture/elements.hxx` have one answer
across its two units: the unit with the body replaces the other's "undecided", a template one unit's instantiation
keeps is kept, an exempt parameter stays out and `note(text)` is kept; that an insert through a pointer parameter and
one through a local pointer keep, that `std::swap`, `std::exchange`, `std::construct_at` and a structured binding are undecided, and
that bytes handed to a coroutine are kept; that each answer of `sgcl/fixture/order.hxx` is the one a walk of its
function alone gives, whatever was walked before; that the tool, run on `src/fan.cxx` alone, makes at most 64 walks (its
`{"walks":N}` line; 12 today, where a walk per call site made 14045); that V8 names a call of `capacity()` on plain
elements; that H1's detail names the
plain entry that returns a coroutine, M1's the handle whose state a record is, that M1 gives the fields of both
pairs the same detail, and that the summary lists `fixture_fallback` as the one fallback, `1 fallback`, its five
findings saying they were read in the order of the source; that every row of the nine codes of the escape probe and
of the seven of DESIGN 1052, the three of DESIGN 1076, the three of DESIGN 1084, T3, E7, G6, T4, M3, M4, M5, T5 and
W7 carries its name,
kind, answer and why with every unit's under `items` and no `file:line` in its details, and the kind and answer the
fixtures fix for 227 of them (undecided forty-nine: K3's close that hands its state to a function no unit
defines, the one that hands its lambda to a gate's close no unit defines and the class with no `close()`, E5's getter calling a `[[noreturn]]` function of another unit and one whose
callee only the object's fields reach, H3's default constructor delegating to a body in no unit, L1's document node and
store, P2's helper whose body lies in no unit, K2's MAC and piece cut from a secret, M2's mark citing a DESIGN entry, P4's erasure from a node map, alone and in a range-for, its call taking the map, a local iterator after an insertion, an `end()` assigned another position and the five `end()`s moved off the end, U1's call of a method and of a function given the object whose bodies lie in no unit, R3's parameter no call of the unit shows, K5's text named as a URL, V12's operator whose parameter is used only as a
pointer's truth and the function whose parameter neither its use nor its name tells, R4's call of another unit's function, alone and after a method of the open object, and its file
lent to a function returning a record, X3's field beside a read one, G3's two loops whose started task, or a
function it calls, lies in another unit, G4's parameter no call of the unit gives, T3's pop of an owner's own ring and its cell read through a reference, E7's call of a function no unit holds the body of and its two calls of a cut summary, G6's stores only a public member or a public function grows, T4's store before a call of another unit's function and its four before a call or a construction that may throw, M3's moved and swapped locals and M5's array grown and never shrunk), the coroutine
hand-offs
decided whatever the order of the methods though `src/escape_user.cxx` answers them undecided, and H4's kind that of
the unit holding the default constructor, not the tests' unit's; that each of the seven codes gives rows, counted on
the line `1d.`; that each code of DESIGN 1076 gives rows, that R3's call through a function of another unit stands
with its `via`, counted on the line `1e.`, that V12 lists none of the byte buffer, the pointer with its length and
the C API's signature, that R3's undecided row is information and its decided rows new, and that R4 gives no row in the
`noexcept` function nor for the method of the open object; that T3 lists the 11 functions that read before their claim and none of the 8 that do
not, counted on the line `1g.`; that T4 lists the 25 stores of 24 functions that nothing ordered follows, its marked
row alone marked, and none of the 16 functions with an ordered step after the store or with nothing to list,
counted on the line `1h.`; that M1 reads the counted members of `src/counted.cxx` as counted and names one beside a
plain one, M2 the counted member of a fixed object, and that the four codes of package 1401 list their fixtures' rows
and nothing else, counted on the line `1i.`; that E7's rows across units name the function of the other unit and the type it
throws (through the third unit `throws_further` and `std::runtime_error`, through the header's inline function
`std::system_error`), its undecided rows the function no unit holds and the function whose summary was cut, and that
no row keeps its dependencies; that W4 lists a `noexcept` lambda reached both where it stands and where it is called
once, with one detail; that
`--update-baseline` writes no row of an information code, nor of R3's undecided row, and writes the rows of V11 and R3,
the gate codes of DESIGN 1071; and that a note on one of two rows of one key still
matches its finding, the rows without one are counted apart and `--update-baseline` writes the note once. Then `--changed`, over a scratch git repository with a
copy of the fixtures: a changed source read alone, committed or not; a new finding as an error and a baselined one as
a warning; a changed header by the `.d` files, by module without them, by both when some are missing, and by Ninja's
log when `ninja` is there (without it the case prints `SKIP` and the last line counts it); a deleted unit and a source
of no unit selecting nothing; the warnings of the headers a changed unit includes withheld, and printed with
`--all-warnings`; nothing written by any of these runs. Then the plugin, over a third copy of the fixtures compiled
by Homebrew's clang as the agents' builds compile (the SDK's libc++): every fixture gives the tool's codes at the
same files and lines (696 diagnostics today, as many as the tool's findings on the same units; H4 and H5, a run of the
whole tree's alone, and R3's rows through a function of another unit and E7's but those past the handlers, the
driver's join of the units, left out), an error for a new
finding (the compile fails, no object), a warning for a marked one, a remark
for an information code, a unit named relative to the directory the same; V8 and V9 compared as one code, at the
lines a unit with the body answers, since the plugin gives each unit's own answer; the fallback's warning once, in
`src/awaits.cxx` alone; with the baseline, an owner note on every other row of it, every gate finding a warning and
every unit compiled, a new line an error of its unit alone; a mark without a reason an error at its line;
a header's warnings withheld and printed with `all-warnings`; `--plugin-path`, and its exit 77 with the message
without an LLVM; an edit of `build.sh` alone building the plugin anew; numbered 29 and run before 22, every
unit compiled again with a forced-include header that begins with `#pragma clang system_header` and includes the
unit's own headers, as CMake's precompiled header does, giving the diagnostics of its plain compile, file, line,
code, level and state, the information codes included (697 today), `concat_keeper`'s V11 among them, a string kept
through `string::concat`, a function of the tree; numbered 30 and run before 22, every unit compiled again under a
precompiled header of that forced-include header, made as CMake makes one (an empty unit with the header forced,
`-x c++-header`, `-fpch-instantiate-templates`) by a compile with the plugin, all with the baseline, `info`,
`all-warnings`, `all-details` and `show-walk`: the header's compile and the unit's together give every detail of the
unit's plain compile, and the unit nothing more (what the header's compile gives beyond, its places decided without a
unit's bodies, is counted and listed: 2 rows today, `elements.hxx`'s V10 and `escape.hxx`'s H3); `src/held.cxx` takes its own walk,
`src/held_defines.cxx`, which defines a function the header's code calls, walks whole and gives E4 at that call,
`src/held_pure.cxx`, which gives the body of a pure virtual function of the header, walks whole and gives E4 at the
header's call of it, and more than half of the units take their own (53 of 58 today); thirteen kinds of
loss in `sgcl/fixture/held.hxx`, each a finding at a line of the header that the unit gives and the header's compile
does not (a specialization of the header's template the unit makes, a member body and a default member initializer
it instantiates, the header's managed types read at the unit's field and the unit's at the header's field and
destructor, P1 and D3, a body of the header read through the unit's call, E4, a mark on a line of the header, the
handle of the header M1 names for the unit's state, and the explicit instantiations the unit writes of the header's
function template, of its member template and of a specialization the header made, and R4 at a function of the unit
decided by a body of the header its call reaches, package 1275); R4 at a line of the header that is the header's
own place, the header's compile's as plain; a plugin that skips one step of the walk fails one of these
checks; and, numbered 31, a header compiled without the plugin and one compiled with other `dirs=`, under which
`src/held.cxx` walks whole with the diagnostics of its plain compile, the header's own C1 among them. Then the variant of the simulation, over a
scratch repository of its own fixtures (`tests/tools/rules_lint/sim_fixtures`) whose every unit is in the compile
database twice, without the macro and with it: a finding only under `SGCL_SIMULATION` reported and named so, one of
both variants reported once, one only without the macro named so, a unit whose files do not name the macro left out
and its finding standing for both; the row only the variant reaches written by `--update-baseline`, neither stale nor
deleted after; with `--changed`, a header read in both variants, the variant by its `#include` lines, and a header
only the macro's branches include read through both units of the variant that include it, the one of the header's
module and one of another (`src/other/user.cxx`); a mark with no finding in the `#else` of the macro and one in its
branch failing the run, one in a branch of `_WIN32` not. Then the memo (DESIGN 1341), over three units of the
fixtures and a mark added on the R3 row that `src/two_user.cxx` gives and `src/two.cxx` decides: 32, a run with an
empty memo and one with the full memo give the JSON, the status and the report of the run without it byte for byte,
every stored output with its lines sorted; 33, after a change of the body in `src/two.cxx` the memo runs that unit
alone and joins it with the other unit's stored output, the row gone and its mark reported as in the run without the
memo; 34, an altered entry found by `--memo-verify`, the memo dropped, status 2; 35, the calls it refuses. Package
1506's fixtures stand in case 1: E7's five starts under a quiet scope (`src/quiet_starts.cxx` with `.hxx` and
`_defs.cxx`: the workers' start, whose `throw;` a test of the scope's count lets run only while it is zero, taken,
from another unit too; the pool's, the reactor's two and the timers' rows; a handler that reads no count, E4's; a
`throw;` that the test lets run only inside a quiet scope, one beside the test and one after a test that returns
first, E4's; one in the else-branch of a test that fails where the count is zero, taken; each start under its own
handler, none), a
pure virtual's call and its capture (`src/slots_callable.cxx`), U1's join of a `const void*` parameter
(`src/bindings.cxx`: a row dropped, a row waiting for a body no unit holds), R1 in the types of `std` and in static
and thread storage (`src/roots_held.cxx`), W8 (`src/sweep_locks.cxx`, `.hxx` and `src/sweep_locks_far.cxx`: a
`make_tracked`, a call reaching one, a `root_ptr` made and one moved into a `std::vector` under a lock a destructor
takes, in the unit and from another; a member lock the destructor takes on the dying object alone, listed; none
before the lock, after its unlock, in a lambda called after the unlock or under another lock), G7
(`src/encoding/size_arith.cxx`), S9 (`sgcl/fixture/system_ints.hxx`, `src/system_ints.cxx`), W9
(`src/thread_locks.cxx`: a guard by a declaration and by a functional cast, plain and braced) and P5
(`src/paths_nul.cxx`: the text whole, through a function of the unit, and joined into a path by `+`, `+=` and
`append`), each both ways. Package 1517's P6 stands there too, in `src/kept_places.cxx` (47 lines it lists and 48 it must not): a place found and used after a table's callable, the program's function and a call reaching one, and after the engine's call followed by the program's; the same statement's later operand; the loop's next turn; a mark taken after the event; a parameter given a place by a call of the unit, and one no call shows (undecided); a frame's field; places gathered in a container, read by an index and by a range-for; a count read before the event; a check that only reads (`check_ready`, listed by its body whatever its name) and a guard the path skipped; a lambda's place; a function off the closed list of re-finds; a lambda that only reads the place; a record handed by a const reference; a record declared before the loop; a record handed to the event by a const reference and a const pointer; the row of a holder whose detail names the use after another branch's event; a P6 row on a line a mark of another code covers (listed), and one under P6's own mark (marked); core's gather of `sorted_plain` and core's `for_each` (undecided) handed a callback that runs the program's code; a counter off the epochs' list, an answer off the decisions' list, a class off `KeptWay`'s place, a member's place by `get_place`; the cases of DESIGN 1536: a container's count, the places a callback's context carries after core's iteration of a container and of a map, a place used after a getter's entry ends and one a getter's callback reads by reference, a check under a flag nothing sets, core's key order (`true`, `EntryOrder::sorted`), held, found again or copied by core (its fallback a stated miss); a reader's construction, its row named so; core's iteration of a map in its own order whose callback runs the program's code; a place used after a function that runs the program's code through a function read while it was busy, asked in both orders, and through a chain whose middle is asked first or after a reading the depth cut; and the forms it must not list: an epoch of the list compared, the walk's decision and a flag set from it before the event, `KeptWay`'s operations, a copy the walk holds, a count under a container decision, a callback that checks first, a place found again after a getter's entry, a check under a flag the getter's callback sets, a `sorted_plain` gather whose callback runs nothing and one under the walk's decision, a check met first three calls down and called directly, a place handed by a reference that is not const, the program's root object, a place found again by an assignment, from a mark and by its index with the count read again, a count read again, a check whose body throws `std::logic_error`, a guard armed by the flag's assignment, a place made from a held tracked word, the observers of entry 1502 with `is_empty`, `make_tracked` of a library type, the closed list's re-find, a lambda that finds the place again, a record handed by a reference that is not const, a record declared again in each turn, a record the event itself writes by a reference or a pointer, a parameter's record written by reference, core's iteration of a map in its own order and a `for_each` whose callback runs nothing of the program; its misses are asserted as rows it does not give (a frame's place read in the step's next call, a check that never opened the place, a flag set wrongly, a decision for another table, an epoch compared whatever it answers for, a callback's other branch assigning the place, a place under a second name, one in a field of `this`, a count handed in as a parameter, a place handed to core's filling operation, a program's code 18 calls down). Among the
rows of the fixtures, X3's writers are named in the order of their names (LaterState's drops, whose writers are
declared in another order) and G6's DeepStore is held through Near one level down after Far reached its Hub ten
levels down. Without LLVM the test says so and exits with 77, which
ctest counts as a skip. The ctest's cap is 1200 s: on 2026-11-12 the whole test took 1192 s of the CPU (user) and
150 s (system) at `-j 12`, 15 min 3 s under the load of other agents' builds.
`--tool PATH` runs it with another build of the tool, `--plugin PATH` with another build of the plugin (case 22 then
names the difference: `--plugin-path` prints the plugin `build.sh` builds). `-j N` (`--jobs N`) is the `-j` it gives every run of the
driver, how many processes of the tool a run keeps going at once: eight by default, the share of a machine several
builds use; a number below 1 is refused with status 2.

```sh
python3 tests/tools/rules_lint_test.py
python3 tests/tools/rules_lint_test.py -j 4
```

## See also

- [The tools](README.md)
- [The rules of core](../sgcl/core/README.md#the-rules)
