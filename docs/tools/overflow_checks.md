# The integer-overflow build

A build of the tree in which an integer sum, difference or product that its type cannot hold, and a value an implicit
conversion changes, is reported with the source line that computed it (package 1272a; DESIGN 1267, the class "integer
wrap"). The usual road to a short allocation is a size that wraps as an unsigned number: `count * sizeof(T)` or
`offset + length` past `SIZE_MAX` gives a small value, the check that follows passes, and a buffer of that small size
is written as if it were large. The undefined-behaviour sanitizer of the fuzz runs and of `agent-asan` catches the
signed half only, since an unsigned wrap is defined behaviour; this build reports both.

## What it reports

The preset `agent-overflow` (`CMakePresets.json`, its flags in `tools/overflow_checks.cmake`) compiles the library,
its tables, the test programs and googletest with four of clang's checks:

| Check | What it reports |
|---|---|
| `unsigned-integer-overflow` | a `+`, `-`, `*`, `++`, `--` or compound assignment of unsigned integers of the width of `int` or wider whose exact result the type cannot hold (the wrap modulo 2^N that C++ defines) |
| `signed-integer-overflow` | the same of signed integers (undefined behaviour), and the negation of the minimum |
| `implicit-integer-truncation` | a value changed by an implicit conversion to a narrower integer type (a `size_t` stored into a `uint32_t`) |
| `implicit-integer-sign-change` | a value changed by an implicit conversion between signed and unsigned (a negative count turned into a large size) |

The two conversion checks stay because they cost nothing in noise: the trial of package 1272a (four test programs and
the flate harness) met no implicit conversion in the library that changed a value, the library spelling its narrowing
conversions; a conversion written out (`uint8_t(x)`) is not checked. Arithmetic on `uint8_t` and `uint16_t` is done in
`int` after the promotions and wraps only where it is stored back, which only the truncation check sees.

By default the first report ends the program (`-fno-sanitize-recover`). `-DSGCL_OVERFLOW_RECOVER=ON` compiles the
checks recoverable: a program prints every place once (the runtime keeps one report per source location) and goes on,
the form of a whole run and the only one that serves a program of the library today (below, "Exit status"). The build is `-O2 -g` with `NDEBUG` (`RelWithDebInfo`), without the benchmarks and
without the rules lint plugin, whose findings are the release build's.

Two idioms clang recognises are not instrumented (`-fsanitize-undefined-ignore-overflow-pattern`): an unsigned sum
tested against one of its operands in the same expression (`if (a + b < a)`), whose wrap the compare itself catches,
and the negation of an unsigned constant (`-1UL`). The signed form of the first, `add-signed-overflow-test`, is not
named: a signed sum that overflows is undefined behaviour, the compiler may fold `a + b < a` to `b < 0`, and the
compare catches nothing, so the build reports it. The third pattern of clang 23, `unsigned-post-decr-while`, is not
named either: on this machine's clang 23.1.2 it left `while (n--)` reported at `-O0` and `-O1`. `shift`, `integer-divide-by-zero` and `pointer-overflow` are left to the undefined-behaviour sanitizer of
`agent-asan` and of the fuzz runs, which has them.

## The two lists

A wrap that is the code's meaning is no finding: a hash, a checksum, a cipher's or a big number's limbs, a random
generator, an engine counter or tagged word, a protocol's sequence number taken modulo 2^N, the one-compare range test
`p - base < size`, a `while (n--)` whose last decrement is not used. Such places are named in one of two files.

`tools/overflow_ignorelist.txt` is clang's sanitizer special case list, given to every compile of the build and of a
fuzz harness under it (`-fsanitize-ignorelist`): the compiler does not instrument what it names. An entry is
`fun:<glob>`, the functions whose mangled names match (`*Name*` reads a plain name inside them), or `src:<glob>`, the
functions defined in the files the glob names (a header's inline functions by the header); a comment above it says
what wraps there and why. An entry names a function whose only arithmetic is the deliberate wrap, since an entry hides
the whole function (its overloads and instantiations; a glob is anchored where a looser one would take another
function, as `vector::_inside`'s once took `deque<vector<T>>::_inside`). libc++ and googletest are entries as foreign
code: `src:*/include/c++/v1/*` takes both libc++ builds read, the SDK's (the preset, through
`tools/brew_clang.cmake`) and Homebrew llvm's own beside its clang (the fuzz builds of `tests/fuzz/run.sh`), the tree
holding no directory of that name; a function of the library defined inside a libc++ template (a lambda, a
comparator) stays checked, `src:` being decided by where a function is defined. The entries stand under one section,
`[{unsigned-integer-overflow,signed-integer-overflow,implicit-*}]`, so that the address sanitizer beside them in a
fuzz run stays on everywhere; a section written `[a|b]` matches nothing in this clang, silently. Core's deliberate
wraps are entries of this list or, where their function computes slots or addresses besides (the collector's marking
and stack scan), lines of the second; no file under `sgcl/core/` or `src/core/` changes for this build. clang writes the
list into every unit's dependency list, so an edit of it compiles the whole tree again.

`tools/overflow_known.txt` is read by no compiler. It names the wraps written inline in a function that also computes
sizes (a hash in the middle of a match finder, the range test in `io::buffer`'s write), which an entry of the first
list would hide with the sizes beside them, and the findings not yet fixed. A line is five fields separated by tabs,
and an optional sixth:

| Field | What it holds |
|---|---|
| file | the path in the repository |
| function | the function the expression stands in, for the reader of the list |
| expression | a piece of the source line's text as written, holding every operator of the line the entry accepts (not a line number, which moves) |
| kind | `deliberate`: a wrap that is the code's meaning; `guarded`: size or position arithmetic that wraps and that a compare catches, the compare named in the reason (the later helper package's first work); `finding`: a defect not yet fixed |
| reason | why it wraps, with the form that would make it an entry of the first list (a small helper holding the wrap alone) |
| `k/n` | where the text stands on n lines of its file (the same code written twice), the entry is the k-th of them; without it, the text stands on exactly one line. It stands on 17 lines of six files: `lz4_block.h`'s two `ml - Lz4MinMatch` (the sequence writer's and `_match_price`'s, the finding), `lzma_encoder.h`'s two hash lines in `find` and `skip`, `lzma_encoder.cpp`'s three `depth-- == 0`, `collector.h`'s three `w - base < size`, `lz4_block.cpp`'s two `candidate - low_index`, and `lzma_decoder.h`'s range-coder steps, written in two decoders |

These places stay instrumented, so the build reports them; `tools/overflow_reports.py` reads a run's logs and sets
them apart. A report is known only when its column, which UBSan gives as the operator's, falls inside the entry's
text on the entry's own line: another operator of the same line, or the same text on another line, is new. Before it
reads a log the reader checks the list against the tree, and refuses it when a text stands on another number of lines
than the entry says: a moved or doubled expression is seen, never read as known.

`tools/overflow_ignorelist_check.py OBJ_OR_DIR...` shows that the ignore list takes effect, and no more, in the
objects of an overflow build. It checks the list's form; reads every `fun:` glob against the linkage names of every
function the objects' debug information describes (an inlined function keeps its name there) and refuses a glob that
takes two functions; and symbolizes every call of a UBSan handler with its inlined frames (`llvm-symbolizer`),
refusing one whose innermost frame a `fun:` glob names or whose function is defined in a file a `src:` glob names. A
call at line 0 is counted apart and not judged: in the trapping form the back end folds a function's handler calls,
which end the program, into one, placed at line 0 of the function it lands in (libc++'s sort around an inlined
comparator of the library), so it stands for no one check. A fuzz set's objects are its library
(`build-fuzz/lib-<set>`), `build-fuzz/bin/memory.lib-<set>.c++20.o` and each harness's `build-fuzz/bin/<name>.<set>.o`. It exits 0, 1 for a failure
and 2 for an object or list that does not read; `--list-only` checks the form alone, with no objects, the part a gate
without an overflow build can run (the other two need that build's objects: the linkage names could be read from any
build with debug information, the handler calls only from this one). Over the census build of package 1272a's
third trial (1082 objects of the library and four test programs, 573 768 handler calls) it took 575 s, 675 s of CPU,
most of it reading the debug information; over the fourth trial's census and trap builds with the fuzz library
(1897 objects) 1359 s and 1192 s.

## How a program and a harness are built and run

By hand, in a checkout that is no worktree (the build seat refuses a preset the tip of `conservative-stack` does not
have yet), and in the recoverable form, the one that runs today (below, "Exit status"). The sanitizer writes its
reports into files of its own (`log_path`, one file a process), so that a test program's children and its death
tests' processes, whose output gtest captures, are read too; each program's log keeps its end line, which the reader
requires, and its status. The directory of the sanitizer's files is a new one for each run: one left from an earlier
run keeps that run's files, and the reader would count them.

```sh
cmake --preset agent-overflow -B build-ovf-census -DSGCL_OVERFLOW_RECOVER=ON
cmake --build build-ovf-census -j 12 --target tests_containers
run=ovf/$(date +%Y%m%d-%H%M%S)
mkdir -p $run/ubsan
UBSAN_OPTIONS=halt_on_error=0:report_error_type=1:print_stacktrace=1:log_path=$PWD/$run/ubsan/ovf \
    build-ovf-census/tests/tests_containers --gtest_brief=1 --gtest_filter='Vector_Test.*' < /dev/null \
    > $run/tests_containers.log 2>&1
echo "tests_containers status $?"
python3 -I tools/overflow_reports.py $run/tests_containers.log --ubsan-dir $run/ubsan
```

`print_stacktrace=1` adds the stack; `external_symbolizer_path=/opt/homebrew/opt/llvm/bin/llvm-symbolizer` beside it
names the symbolizer where macOS's `atos` cannot read the frames, which then show addresses alone. A whole run is
the same for every program, each in the same run's directory.

The whole tree's run names the gtest programs (the targets `sgcl_test_module` and `sgcl_test_program` make in
`tests/CMakeLists.txt`; the helper children `tests_core_engine_cases`, `tests_core_assert_cases`, `tests_io_copy_child`
and the like are no gtest programs and are run by their parents) and keeps each one's status beside its log.

A fuzz harness is built and run by `tests/fuzz/run.sh` with `SGCL_FUZZ_SANITIZER=overflow`, which takes the four checks,
the ignore list and the patterns in place of the undefined-behaviour sanitizer and keeps the address sanitizer, on which
the memory mode stands. The library of that set is built in `build-fuzz/lib-overflow` and the harness as
`build-fuzz/bin/<name>.overflow`, `<name>` the harness's own across the tree and of lower-case letters, digits and `_`
alone, so no harness's program meets another's set (`run.sh` refuses a name of other characters and a name another
source would be built under, DESIGN 1616). Under `overflow` a report is a crash to libFuzzer: the run stops at the first
place, known or not, and the input is saved as `build-fuzz/crash/<name>/overflow-crash-*`. A harness that reaches a
place of the known list on its first inputs therefore shows that place alone. `SGCL_FUZZ_SANITIZER=overflow-census` is
the same set recoverable: each place is printed once and the run goes on to its end, so the whole run reads a harness as
it reads a test program, its log given to the reader (library `build-fuzz/lib-overflow-census`, harness
`<name>.overflow-census`):

```sh
run=ovf/$(date +%Y%m%d-%H%M%S)
mkdir -p $run/ubsan
SGCL_FUZZ_SANITIZER=overflow-census UBSAN_OPTIONS=halt_on_error=0:report_error_type=1:log_path=$PWD/$run/ubsan/ovf \
    sh tests/fuzz/run.sh tests/compress/fuzz/inflate_fuzz.cpp 60 < /dev/null > $run/inflate.log 2>&1
python3 -I tools/overflow_reports.py $run/inflate.log --ubsan-dir $run/ubsan
```

One input is replayed in the recoverable form too: the input put alone in a new directory, the harness run over that
directory with `-runs=0` (it executes the directory's inputs and ends with libFuzzer's `Done N runs` line, which the
reader requires; given the file itself, libFuzzer ends without that line and the reader refuses the log):

```sh
run=ovf/$(date +%Y%m%d-%H%M%S)
mkdir -p $run/ubsan $run/input
cp <the input> $run/input/
UBSAN_OPTIONS=halt_on_error=0:report_error_type=1:log_path=$PWD/$run/ubsan/ovf \
    build-fuzz/bin/inflate.overflow-census -runs=0 $run/input < /dev/null > $run/replay.log 2>&1
python3 -I tools/overflow_reports.py $run/replay.log --ubsan-dir $run/ubsan
```

Under `overflow` a harness stops at the first place on its road, known or not, before the input that matters: the
flate harness stopped at `deflate.h`'s hash multiply in the third trial of package 1272a and, since the collector's
stack scan is a line of the known list, at that scan in the fourth (`collector.h:103`, on the collector's own thread,
after it had read its seeds and before libFuzzer's `INITED` line, so that no input of its own ran). Such a place
leaves the road when its wrap moves into a helper holding the wrap alone, which then becomes an entry of the ignore
list (`tools/overflow_known.txt` names the helper on the place's line).

The build seat's `--fuzz` passes no variable to `run.sh`, so it builds a harness in the default set only; a harness
under this set is built by `run.sh` itself, which starts a compiler: in a checkout the coordinator runs.

## A report and its line

A report names the source line, the operation and its operands, then the stack when `UBSAN_OPTIONS` asks for it. The
trial's report of the known finding of `tools/overflow_known.txt`, shortened:

```text
.../tree/sgcl/compress/detail/lz4_block.h:630:37: runtime error: unsigned integer overflow: 2 - 4 cannot be represented in type 'size_t' (aka 'unsigned long')
    #0 0x00010559c1c0 in unsigned char* sgcl::v1::compress::detail::Lz4Hc::_optimal<false>(...)::'lambda'(unsigned long, ...)
    #1 0x0001055999e8 in unsigned char* sgcl::v1::compress::detail::Lz4Hc::_optimal<false>(...)
    ...
SUMMARY: UndefinedBehaviorSanitizer: unsigned-integer-overflow .../tree/sgcl/compress/detail/lz4_block.h:630:37
```

The path is the one the compiler was given; its part after the tree's root is the path in the repository, and
`tools/overflow_reports.py --tree DIR` reads the source from `DIR` where a report's path does not exist. The function
of frame `#0` is the one the code was emitted in, which for an inline function is its caller: the expression stands at
the line the report names.

## Exit status and how a report is accepted

In the trapping form (the preset's default) a program of the build exits as it would without the checks until its
first report; that report aborts it, which a shell shows as status 134 (`SIGABRT`), and a test program's remaining
tests do not run; a harness's report is a crash to libFuzzer, which stops with its own non-zero exit. A place of the
known list is such a report too. The trapping form serves no program of the library today: the collector's marking
(`b & -b`, the lowest set bit of a bitmap word) and its stack scan (`w - base < size`) are lines of the known list,
since their functions compute slots and addresses besides, and the scan wraps on every collection, which the
collector runs on its own thread. In the fourth trial of package 1272a every program stopped there
(`collector.h:103`): the size-edge tests of `tests_containers`, `tests_core` and `tests_io` with status 134, the flate
harness with 77 before its first input; `tests_compress` stopped before, at load, at its archive tests' text
generator. The trapping form will serve once the collector's two wraps stand in helpers the ignore list names, a
change of core on the coordinator's core list. Under `SGCL_OVERFLOW_RECOVER=ON`, the recoverable form, the program
exits as its tests decide, every report printed on the way: the form every run above takes.

`tools/overflow_reports.py LOG... [--ubsan-dir DIR]... [--known FILE] [--tree DIR]` reads each program's log (which
must hold the end line of a gtest program, `[==========] N tests from M test suites ran.`, or of libFuzzer, `Done N
runs in`) and every file of each `--ubsan-dir`; a report counts wherever it stands on its line. It prints `new:` for
every place on neither list, `finding:` for every place the known list marks a finding, `guarded:` for every place it
marks guarded, and a summary line. It exits 0 when every place is known and none is a finding (guarded places
included: they are accepted until their helper lands, and printed so that they are not mistaken for noise); 1 when a
place is new, whatever else was reported; 3 when no place is new but a known finding was reported again; 2 for a log
without its end line (a program that crashed, was cut short or did not build), a log or a list that does not read, or
a list that does not fit the tree. A known finding alone is not 0, so that a run does not read as clean while a defect
stands open, and not 1, so that a run that brings nothing new is told apart from one that does; it reads 0 once the
fix lands and the finding's line is taken off the list. The reader is for the recoverable form: a trapping program's
log has no end line. Its test is `tests/tools/overflow_reports_test.py`, that of the list check
`tests/tools/overflow_ignorelist_check_test.py`; both are ctest entries (`overflow_reports_test`,
`overflow_ignorelist_check_test`), beside `overflow_ignorelist_form`, the list check's `--list-only` form over the
tree's list (`ctest -R overflow_`).

A report is accepted in one of three ways: an entry of `tools/overflow_ignorelist.txt` for a function that wraps on
purpose and holds nothing else; a line of `tools/overflow_known.txt` for a deliberate wrap inline beside size
arithmetic, with the helper that would make it an entry; a fix of the code for a finding, whose line of the known list
(kind `finding`) stands until the fix lands. No mark in the source silences a report: clang's
`__attribute__((no_sanitize("unsigned-integer-overflow")))` on a function would, and the two files are kept as the one
place instead, so that core stays untouched and every exception is read in one place.

## The time it takes

Measured in the trials of package 1272a on this machine (12 jobs, under the load of other packages' builds): the
library and four test programs build in 208 to 288 s of wall time and 2169 to 2544 s of compiler CPU (user time;
the first, third and fourth trials' five builds, census and trap); the compress tests of the trial
(`CompressBoundaries_Tests.*`, `Flate_Tests.*`, `Lz4_Tests.*`) run in 20 to 30 s in the census form (third and fourth
trials), against 18 to 25 s in Release; the flate harness's build and 60 s run take 327 to 389 s under
`overflow-census` (the same two trials). The whole tree (every test program
and every harness) has not been measured.

## What it does not cover

- A wrap in a type narrower than `int` that is not stored back (the promotions carry it out in `int`).
- A conversion written out (`uint32_t(n)`), which no check reads.
- Code compiled only with assertions: the build is `NDEBUG`, so a body under `#ifndef NDEBUG` and the arguments of an
  assertion are not compiled.
- The reports of a death test's child, and of any child whose output its parent captures, unless the run sets
  `UBSAN_OPTIONS=log_path`: the whole run above does.
- The functions of the ignore list, by design, and libc++ (the SDK's in the preset's build, Homebrew llvm's in the fuzz
  builds) and googletest, left out as foreign code.
- Code the tests and the harnesses do not reach: the build decides only the paths a run takes.
- x86 paths: built and run on macOS arm64 only.

## See also

- [build_seat](build_seat.md): how the agents' other builds are asked for.
- `tests/common/size_edges.h`: the values a size parameter is tried with and the form of such a test.
- [The tools](README.md).
