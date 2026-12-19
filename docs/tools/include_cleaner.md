# The include cleaner

`tools/include_cleaner.py` decides the include lines of `sgcl/` and `src/`: an include of which the file uses nothing
is removed, and a name the file uses but reaches only through another header gets its own include. RULES section 5
asks that a header include only what its inline code and API need and compile alone; `tools/header_budget.py` checks
the second half, this tool the first and its other side (DESIGN 1020, 1097).

It runs clang-include-cleaner, the tool of LLVM's clang-tools-extra, from Homebrew's LLVM
(`/opt/homebrew/opt/llvm/bin/clang-include-cleaner`, or `$SGCL_INCLUDE_CLEANER`, or `--cleaner PATH`), over every
header of `sgcl/` and `src/` as its own main file and over every unit (`.cpp`) of `src/`. A header is analysed as a
header (`-x c++-header`), so its `#pragma once` holds when an include cycle comes back to it. The flags are the
library's: the build's compiler flags (`--cxx-flags`, the `SGCL_TOOL_CXX_FLAGS` of CMake: under
`tools/brew_clang.cmake` the system's libc++ and its SDK) with `-std=gnu++20 -I<root> -DNDEBUG`, and
`-DSGCL_SIMULATION=1` for the files of `sgcl::sim` (`sgcl/sim/`, `src/sim/`, `sgcl/sim.h`). Every unit of the library
is compiled with these flags and no other, so one command line serves headers and units alike. The `clang++` beside
the cleaner (`--cxx PATH` names another) preprocesses the files for the macros their `#if` lines test. Without
clang-include-cleaner the tool prints a line and exits with status 77, which its ctests read as a skip.

## What it decides

| Header | What the tool does |
|---|---|
| A header of the repository (`sgcl/`, `src/`) | Removed when the file uses nothing of it; added when the file uses a name it reaches only through another header |
| A header of the standard library, C++ (C++23's included) or C, in both spellings (`<cstdint>`, `<stdint.h>`) | The same |
| A platform header (POSIX, Mach, Windows, intrinsics, frameworks) | Left alone: its uses lie often in a branch of `#if` this machine does not compile (Windows, Linux, x86), where the tool cannot see them |
| A libc++ internal header (`<__…>`) | Never named |
| A file a generator of `tools/` writes whole | Not read: its includes are the generator's, and `tools/generators_check.py` holds the file to the generator's output. Known by a line "do not edit" naming `tools/` in its first 25 lines, by the head of the tables `tools/table_split.py` moves into the library, or as one of the five generated umbrellas of `sgcl/txt/` |

A header of `sgcl/` is never given an include of `src/`.

### The pragmas

A pragma stands on the include line it governs, or on a line of its own, and carries its reason in parentheses; every
pragma of the tree but `end_exports` has one.

| Pragma | Meaning |
|---|---|
| `#include <x>   // IWYU pragma: keep (reason)` | The line stays, whatever the tool sees |
| `#include <x>   // IWYU pragma: export (reason)` | The line stays, and what `x` declares counts as declared by the file: an umbrella's short form `sgcl/<module>.h`, a header that is part of the file's API |
| `// IWYU pragma: begin_exports (reason)` … `// IWYU pragma: end_exports` | Every include between the two lines is an export: a module's umbrella |
| `// IWYU pragma: no_include <x> (reason)`, on a line of its own | `x` is never added to the file: a lighter header the file includes declares the name |

clang-include-cleaner reads the first three itself; `no_include` it ignores, and the tool reads it. Four of the six
of the tree keep `<functional>` out where `<memory>` already gives `std::hash`:

```text
// IWYU pragma: no_include <functional> (std::hash comes with <memory>: <functional> is 4000 lines more)
```

A keep mark the tool writes itself names the configurations that need the line, as
`// IWYU pragma: keep (needed by the build with assertions)`; one written by hand says why, as
`// IWYU pragma: keep (the inline bodies of enqueue and the task's other calls, which async/coroutine.h declares: …)`.

### A macro an `#if` tests

A macro the file's own `#if`, `#elif`, `#ifdef` or `#ifndef` tests is a use of the header that first defines it,
which clang-include-cleaner does not count. Without that rule a removal turns a branch silently, and a layout with it:
the layout asserts of `sgcl/crypto/detail/paths.h`, the `SGCL_ABI_LAYOUT` test of five headers. Such a header is never
removed, and is added where the file reaches it through another one. Only headers of the repository and of the
standard library (`<version>`'s feature-test macros) are named this way; a macro of the command line or the compiler
names none. The file's include guard is not a test.

### A placement new-expression

A placement new-expression (`::new (p) T(…)`, `new (std::nothrow) T`) is a use of `<new>` by the same rule, which
clang-include-cleaner does not count either: it reports `<new>` unused where such an expression is the file's only use
of it, and the file then reaches `<new>` only through another header. `<new>` is never removed from such a file, and
is added where the file reaches it through another one. A call of `operator new(…)`, a comment and a string literal
are not placement new-expressions.

## The gate and the fix

### `--check`, the gate

`--check` analyses the gate's configuration alone (arm64, C++20, `NDEBUG`) and fails on a finding that the baseline,
`tools/include_cleaner_baseline.txt`, does not hold, and on a file that does not compile alone in that configuration.
The baseline holds a finding as `remove` or `add`, the file and the included name, tab-separated, without the line, so
an edit above it does not move it; it has held no row since the cleaning pass of DESIGN 1097. A row whose finding is
gone fails nothing.

The ctest `include_cleaner` (label `headers`, beside `header_budget`) runs `--check` over the whole tree with the
build's `SGCL_TOOL_CXX_FLAGS` and `-j 3`, within 2400 s, the cap of `header_budget`. The whole tree, 2207 files, took
375 to 454 s at `-j 6` under a load average of 13 to 17, about 2200 to 2650 s of CPU, and about 900 s at `-j 3`. It is
skipped without Homebrew's LLVM. Minutes long, it is run by itself: `ctest --test-dir build-rel -R '^include_cleaner$'`.

### `--changed`, the files of a change

`--changed BASE` reads what a branch changed against BASE, a commit (its merge base), instead of the whole tree: the
files of `sgcl/` and `src/` that `git diff BASE` names, committed on the branch or not yet committed, a deleted file
left out; the files there that git does not track and does not ignore; and every file of `sgcl/` and `src/` whose own
`#include` line names, by its path from the root (`<sgcl/…>`, `<src/…>`), any path of `sgcl/` and `src/` the change
names, its direct includers: a header, a `.inc` the tool never reads itself (`src/crypto/detail/ed448_table.inc` and
`ed448_odd.inc`, which `curve448.cpp` includes), a header deleted, and both names of a renamed one (`git diff
--name-only --no-renames BASE`, with the untracked files), whose unchanged includers may no longer compile.
Each is analysed as the whole tree's run analyses it, against the same baseline, and a generated file stays unread.
The run first prints the two counts, then the findings as `--check` prints them; over the change of package 1149, whose one file of `src/` is a unit, in 1.0 s:

```text
include_cleaner: --changed 235df5a29: 1 files of the change, 0 that include one of them directly
include_cleaner: 1 files, configurations gate; 0 removals, 0 additions, 0 new, 0 baselined, 0 not compiling
```

A change that names nothing a file of the tool reads or includes (only tests, pages or tools) answers 0 at once,
with the line `the change
touches no header of sgcl/ or src/ and no unit of src/: nothing to read`. `--build DIR` takes the compiler flags from
a configured build directory, as CMake forms `SGCL_TOOL_CXX_FLAGS` for the ctest: its `CMakeCache.txt`'s
`CMAKE_CXX_FLAGS` and, on macOS, `-isysroot` with its `CMAKE_OSX_SYSROOT`, in place of `--cxx-flags`. The base is
the branch's merge base, so the run belongs in the branch's worktree: on `conservative-stack` itself the merge base
is `HEAD`, and only what is not committed is read. The call meant for the merge gate, from the branch's worktree:

```sh
python3 -I tools/include_cleaner.py --check --changed "$(git merge-base conservative-stack HEAD)" --build build-rel -j 8
```

It costs what its files cost: package 1143's change, 2 files and 6 includers, took 5.7 s at `-j 2` under a load
average of about 19 (433 MB of peak memory); a change of 48 files with 148 includers took 178 s at `-j 2` under a
load of 19 (704 MB). A run of the whole tree takes about four minutes at the default `-j`. What a direct includer
alone does not show is [below](#what-it-does-not-cover).

### `--memo`, the whole tree with the analyses kept

`--memo DIR`, with `--check`, keeps every file's analysis under a key of everything it reads: the cleaner's and the
`clang++`'s binaries, the flags, the SDK and every file the file's `#include` lines can reach, each by the hash of its
content ([the memo of a unit's output](unit_memo.md), DESIGN 1341). A file whose key holds an analysis is not
analysed again; every other is, and its analysis is kept. The findings, the baseline and the counts are then those of
a run without the memo, a change deep in a file's closure included, which `--changed` does not read (below).
`--memo-verify N` analyses N files the memo answered again and compares; a difference drops the memo and exits 2.
It is made for the merge gate's own copy (DESIGN 1341), a run over the whole tree of each candidate merge with the
flags of the copy's build directory:

```sh
python3 -I tools/include_cleaner.py --check --build build-int -j 12 --memo DIR --memo-verify 8
```

For a package that changed 30 files of C++ it analyses 61 of the 2221 files; with nothing changed none.

### `--fix` and the six configurations

`--fix` rewrites the files and analyses six configurations:

| Configuration | Flags beyond the common ones | A want it alone has |
|---|---|---|
| The gate's | `-std=gnu++20 -DNDEBUG` | Added |
| The build with assertions | `-std=gnu++20` | Added with a keep mark |
| x86-64, a syntax check, nothing built | `-std=gnu++20 -DNDEBUG -arch x86_64` | A note, not added |
| C++23 | `-std=gnu++23 -DNDEBUG` | A note, not added |
| The simulation variant | `-std=gnu++20 -DNDEBUG -DSGCL_SIMULATION=1` | Added with a keep mark |
| The library's other variants together | `-DSGCL_CRYPTO_PORTABLE`, `-DSGCL_HASH_PORTABLE`, `-DSGCL_CODEC_PORTABLE`, `-DSGCL_TIME_NO_SYSTEM_ZONEINFO`, `-DSGCL_DIAGNOSTICS=1`, `-DSGCL_LOG_PRINT_LEVEL=3`, `-DSGCL_SHARED`, `-DSGCL_BUILDING_LIBRARY` beside the gate's | Added with a keep mark |

An include is removed only where every configuration that compiles the file finds it unused. One the gate's
configuration finds unused and another needs (code under `#ifndef NDEBUG`, an assertion's argument, an x86, C++23,
simulation or variant branch) stays, marked `// IWYU pragma: keep (needed by <the configurations>)`; so does every
include the gate would remove from a file another configuration does not compile alone, since that configuration
cannot say the include is unused there. An include the build with assertions, the simulation or the variants alone
want is added with that mark: an assertion's argument reaching its header through another file loses it when that
file's include goes. One only x86-64 or C++23 wants is printed as a note and not added: it is the need of a branch,
which every configuration would pay at the top of the file. `--configs gate` keeps `--fix` to the gate's
configuration, `--configs all` gives `--check` all six.

### Where a fix goes

A fix is spelled in the tree's form (RULES section 5, `lint_rules_grep` I7): `#include <sgcl/core/slice.h>`,
`#include <src/io/file_state.h>`, `#include <cstdint>`. A header of the repository is added to the file's block of
repository includes, a standard one to its block of standard includes, each where its name falls alphabetically among
the lines it meets; the block is not re-sorted. A file without such a block gets one, the repository's before the
standard's; a file with no include at all gets it after its `#pragma once`. A removed line that leaves a block empty
between two blank lines takes one of them with it.

## Running it

```sh
python3 -I tools/include_cleaner.py --check                    # the gate over sgcl/ and src/
python3 -I tools/include_cleaner.py --check sgcl/hash src/hash # the files given, or those under a directory
python3 -I tools/include_cleaner.py --check --changed BASE     # a change's files and their direct includers
python3 -I tools/include_cleaner.py --check --memo DIR         # the whole tree, a file analysed when its inputs changed
python3 -I tools/include_cleaner.py --fix sgcl/hash            # rewrite the files, in the six configurations
python3 -I tools/include_cleaner.py --update-baseline          # freeze today's findings (the whole tree only)
```

`--root TREE` reads another tree (by default the tree of the script), `--cxx-flags FLAGS` gives the build's compiler
flags as one string, as CMake has them, `--build DIR` takes them from a configured build directory instead,
`--baseline FILE` another baseline, `--memo DIR` and `--memo-verify N` the memo above, and `-j N` the number of
analyses at once (the number of CPUs by default). A path is a file or a directory relative to the root, or absolute inside it.

A finding is a line `<file>:<line>: remove <x>` or `<file>:<line>: add <x>`, the line of an addition being the one it
would be inserted at. `--fix` adds `(with keep: <reason>)` to an addition it marks, and `[baselined]` ends a finding the
baseline holds. A file that does not compile alone is a line
`<file>:0: error: does not compile alone in the gate's configuration: <its first error>`; a want of x86-64 or C++23
alone a line
`<file>: note: <x> wanted by <configuration> alone: not added (the branch reaches it through another header)`; a file
`--fix` changed that has a branch of `#if` this machine does not compile a line
`<file>: check by hand: an include removed from a file with a branch of #if this machine does not compile`. The last
line counts the files, the configurations, the removals and additions, the new and baselined findings and the files
that do not compile, and after `--fix` the files rewritten. On the scratch tree of the tool's test, `--check` gives:

```text
sgcl/b/debug.h:3: remove <sgcl/a/x.h>
sgcl/b/macro2.h:3: add <sgcl/a/x.h>
sgcl/b/pnew2.h:4: add <new>
sgcl/b/transitive.h:3: add <sgcl/a/x.h>
sgcl/b/transitive.h:5: add <cstdint>
sgcl/b/unused.h:3: remove <sgcl/a/x.h>
sgcl/b/unused.h:6: remove <string>
sgcl/c/q.h:5: remove <sgcl/c/p.h>
src/b/unit.cpp:3: remove <sgcl/a/x.h>
src/b/unit.cpp:6: add <cstdint>
include_cleaner: 19 files, configurations gate; 5 removals, 5 additions, 10 new, 0 baselined, 0 not compiling
```

and `--fix` over the same tree, keeping `debug.h`'s include for the build with assertions without a line:

```text
sgcl/b/branch.h:3: add <sgcl/a/x.h> (with keep: needed by the build with assertions)
sgcl/b/macro2.h:3: add <sgcl/a/x.h>
sgcl/b/pnew2.h:4: add <new>
sgcl/b/transitive.h:3: add <sgcl/a/x.h>
sgcl/b/transitive.h:5: add <cstdint>
sgcl/b/unused.h:3: remove <sgcl/a/x.h>
sgcl/b/unused.h:6: remove <string>
sgcl/c/q.h:5: remove <sgcl/c/p.h>
src/b/unit.cpp:3: remove <sgcl/a/x.h>
src/b/unit.cpp:6: add <cstdint>
sgcl/b/x86.h: note: <sgcl/a/x.h> wanted by x86-64 alone: not added (the branch reaches it through another header)
include_cleaner: 19 files, configurations gate+debug+x86+cxx23+sim+variants; 4 removals, 6 additions, 10 new, 0 baselined, 0 not compiling; 8 files rewritten
```

`--check` over `sgcl/hash` and `src/hash`, 33 files, takes 4.8 s at `-j 6` under a load average of 9.

| Exit status | Meaning |
|---|---|
| 0 | `--check`: nothing new, every finding in the baseline; `--fix`: every file compiled alone in the gate's configuration; `--update-baseline`: the baseline written |
| 1 | `--check`: a finding the baseline does not hold, or a file the gate's configuration does not compile alone; `--fix`: a file that does not compile alone |
| 2 | A bad call: no mode or two, an unknown option, a tree without `sgcl/`, a path that does not exist or lies outside the tree, `-j` that is not a number of at least 1, `--update-baseline` with a path or with `--changed`, `--changed` with a path or with a BASE that is no commit of the tree's repository, `--build` beside `--cxx-flags` or of a directory without `CMakeCache.txt`, no `clang++` for the macros, `--memo` without `--check`, `--memo-verify` without `--memo` or not a number of at least 0, a `--memo` directory of another check or holding other files; also a `--memo-verify` that found a file whose analysis differs from the memo's (the memo dropped) |
| 77 | No clang-include-cleaner: skipped |

## A finding

A finding is answered in the file: the include removed or added as the tool says (`--fix` does it), or, where the tool
cannot see the use, the line kept with `// IWYU pragma: keep (reason)` or `export (reason)`, a name a lighter header
gives refused with `no_include`. A finding is a candidate: a removal in a file with a branch of `#if` this machine does
not compile is read by hand before it is applied, and an include such a branch needs is marked `keep` with its reason
(`--fix` prints these files). `--update-baseline` freezes the findings of the whole tree into the baseline, which
accepts them without a mark; the baseline has stayed empty since the cleaning pass.

## How it works

Each file is one run of clang-include-cleaner (`--print=changes`) per configuration, `-j` of them at once, each with a
cap of 600 s; in each configuration a file whose `#if` lines test a macro is preprocessed once more by `clang++ -E -dD`
to find the header that first defines it, and its text is searched once for a placement new-expression. The tool then joins the configurations' answers per file, as above, and with
`--fix` rewrites the file. A run costs what the analyses cost: about a second of CPU per file on average in the gate's
configuration (2200 to 2650 s over the 2207 files of the tree), the largest headers a few seconds each; `--fix` runs
six configurations and costs about six times that.

The cleaning pass that came with the tool (DESIGN 1097) went over the 2060 files of `sgcl/` and `src/`. Against the
merge base it removed 2432 includes and added 17978, most of them standard and core headers a file used through
another, and rewrote 132 lines in place with a pragma; it wrote 187 keep marks, 56 exports, 39 umbrellas between
`begin_exports` and `end_exports`, 36 short forms `sgcl/<module>.h` marked export and 6 `no_include`. `tests/` and
`benchmarks/` are not cleaned: 55 of their units, 17 fuzz harnesses among them, and three more files got the includes
they had reached through a header the pass cleaned.

The compile time was measured with Apple's clang, each header alone, the least of two runs a side, interleaved, the
base the merge base. The 847 changed public headers and umbrellas went from 80 456 671 to 77 202 576 preprocessed
lines (-4.0 %) and from 857 to 805 s of parse time (-6.1 %); 802 of them got shorter and 17 longer
(`sgcl/compress/limits.h` by 163 lines, since it includes `sgcl/core/detail/settings.h` for the `SGCL_ABI_LAYOUT` its
layout asserts test, the others by 1 to 4).

| Umbrella | Lines before | Lines after |
|---|---|---|
| `sgcl/codec.h` | 106 744 | 101 649 |
| `sgcl/core.h` | 107 148 | 107 144 |
| `sgcl/crypto.h` | 158 546 | 154 590 |
| `sgcl/hash.h` | 104 780 | 100 329 |
| `sgcl/net.h` | 120 034 | 116 451 |
| `sgcl/office.h` | 135 313 | 125 760 |
| `sgcl/sgcl.h` | 264 661 | 264 662 |

`sgcl/codec.h` parses in 965 ms where it took 1099 ms. One unit per module reads up to 13 % fewer lines
(`src/math/hypothesis.cpp` 92 812 to 80 639, `src/office/arrow_column.cpp` 153 564 to 141 599), and the 85 units of
`tests_core` compile in 97.0 s where they took 97.1 s. No header's parse time rose beyond the noise.

## What it does not cover

clang-include-cleaner sees the code this machine compiles in the configurations above, and the names it can resolve
there. What lies outside was found by sweeps in the cleaning pass, not by the tool, and is kept with a keep mark or an
export and its reason; a later change touching such a line is checked by hand:

- A branch of `#if` this machine does not compile: Windows and Linux code, and x86-64 code outside what the x86-64
  configuration's syntax check reaches. An include such a branch alone needs, reached today through another header,
  is found on those machines.
- A name in a dependent expression: a template-id, a call with dependent arguments, a variable template, a member of
  a dependent type such as `TypeInfo<T>::Allocator`.
- A namespace: a using-directive, a namespace alias.
- The type of an expression.
- A late include at the end of a header, for the definitions of templates declared above it.
- A header that is part of another's API: an umbrella's modules, the error header whose category and codes a
  header's failures carry (`tls.h`'s `tls/error.h`; the IMAP, LDAP, MQTT, NATS and SNMP clients', the MQTT broker's and
  the SNMP notification's `error.h`; `net/error.h` in `smtp/authentication_results.h`), `math`'s `matrix.h` for a view's operators.
- A declaration whose inline body lies in another header: `sgcl/async/coroutine.h` declares `enqueue`, and
  `sgcl/async/scheduler.h` defines it always inline, so a header that hands out tasks keeps `scheduler.h`, or a program
  awaiting a task through that header alone fails to link. A later run can cut such a line again where its mark is
  gone, and the gate does not see it; the docs' programs and the library's archives searched for symbols used and
  defined nowhere catch it.
- A template body named through a dependent type: a key with PKCS #8 keeps `crypto/detail/key_pem.h`, or its
  `to_pem()` does not compile through the key's header alone.
- Whether a pragma states its reason, and whether the reason is true: the tool reads the pragma, not its text.
- `tests/`, `benchmarks/`, `tools/` and the programs of the pages: only `sgcl/` and `src/` are read.
- Under `--changed`, a file that reaches a changed header only through another header, an includer of an includer:
  an include the change made necessary there (a name the header stopped bringing in) shows only in a run of the whole
  tree, the ctest `include_cleaner`, or in a run with `--memo`, which reads the whole tree; nor does a change felt
  only through a macro another file defines.
- A header that compiles alone in the gate's configuration but not in another: `--fix` keeps every include it would
  remove, marked with that configuration, and `--check`, which analyses the gate's alone, says nothing of it.

## Its tests

The ctest `include_cleaner` is the gate above. `tests/tools/include_cleaner_test.py`, the ctest
`include_cleaner_test` (label `tools`, about 12 s), builds a scratch tree of `sgcl/` and `src/` that holds every case:
an include nothing uses, a name reached only through another header (added in the block of repository includes), an
unused standard header and a used one reached through a library header (added in a new block), a platform header left
alone, the keep, export and `no_include` pragmas honoured, two headers that include each other, a generated file not
read, an include used only under `#ifndef NDEBUG` (kept by `--fix` with the mark of the build with assertions), one
only that build wants (added with the mark), one only x86-64 wants (a note), a macro an `#if` tests (kept where
included, added where reached through another header), a placement new-expression (`<new>` kept where included,
added where reached through another header), a unit of `src/`. It checks `--check`'s findings exactly,
`--fix`'s files byte for byte, a second `--check` clean, the baseline (every finding frozen, a fixed finding's row
failing nothing, a new finding failing), a header that does not compile alone, `--changed` over a git repository of the scratch tree (nothing changed and
nothing read; a unit changed in a commit, a header changed and not committed and a new untracked header read with
the direct includers of the changed header and nothing else, the counts on its first line; the same with the flags of
a build directory's `CMakeCache.txt` through `--build`; over a second repository, a `.inc` changed alone, its unit
read, and a header deleted and one renamed, their includers read and failing to compile; a BASE that is no commit, a path beside `--changed`,
`--build` of a directory without a cache and `--update-baseline` with `--changed` refused with status 2), `--memo`
over a chain of three headers and a unit (an empty and a full memo giving the run without it, the full one analysing
nothing; a type moved two includes deep, which `--changed` does not read and the memo does, analysing the five files
whose closure changed; altered entries found by `--memo-verify`, status 2; `--memo` beside `--fix` and
`--memo-verify` without `--memo` refused with status 2), and the
calls refused with status 2 (among them a path outside the tree and
`-j abc`, `-j 0`, `-j -3`) and 77. It is skipped without clang-include-cleaner; `--tool PATH` runs another copy of the tool, `--keep DIR` keeps the
trees.

```sh
python3 -I tests/tools/include_cleaner_test.py
```

## See also

- [The tools](README.md)
- [The memo of a unit's output](unit_memo.md)
- [The text-pattern lint of the rules](lint_rules_grep.md)
- [The generators check](generators_check.md)
