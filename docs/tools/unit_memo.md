# The memo of a unit's output

`tools/unit_memo.py` keeps the output of one unit of a heavy check under a key of everything the unit's run reads, so
that a run over the whole tree runs only the units whose inputs changed and still gives the result of a run without
it. Three checks use it, each through two options: `tools/rules_lint.py --memo DIR` (one run of the lint's clang tool
per translation unit), `tools/gcc_check.py --memo DIR` (one GCC per public header) and
`tools/include_cleaner.py --check --memo DIR` (one clang-include-cleaner per file of `sgcl/` and `src/`). They are
made for the merge gate's own copy (DESIGN 1341): the three over the whole tree of each candidate merge.

## What is kept and what is not

Each check runs one process per unit and then a driver that joins the units' outputs into findings and holds them
against the baseline and the marks. The memo keeps only the process's output, never a finding or a verdict: a run
looks every unit up, runs the units whose key holds no output, stores what they gave, and hands the driver every
unit's output, stored or new. The driver's join, the baseline and the marks are read whole on every run, so what
depends on several units at once is computed as a run without the memo computes it: the rules lint's R3 rows joined
across units and its refusal of a mark left without a finding, gcc_check's count of a baselined line over all
headers, include_cleaner's findings in a file whose closure changed deep down. That is what `--changed` cannot give,
and why a memo run, not a run of the change, stands for the whole tree.

A unit's key is a sha256 over:

- the check's identity: its name, the memo's version, the hash of the binary it runs (the rules lint's clang tool,
  GCC, clang-include-cleaner and its clang), the tree's root and the arguments the driver adds;
- the unit's command, every `-D`, `-I`, `-isystem` and every other argument;
- the toolchain's identity: the SDK's real path and the hash of its `SDKSettings.json`, and the real path of the
  compiler's own directories (Homebrew's Cellar path names the version); these stand for the files under the SDK and
  under those directories, which the walk does not read;
- every file the unit can read, by its path and the hash of its content: the walk follows every `#include`,
  `#include_next` and `#import` through every branch of `#if`, in the including file's directory for a quoted name
  and in every directory the command gives with `-iquote`, `-I`, `-isystem` and `-idirafter`, taking every
  directory that holds the name and not only the first the compiler would take; it reads the names `__has_include`
  probes the same way, and starts with the files of `-include` and `-imacros`. A directory of `-isystem` outside the
  toolchain's (Homebrew's libraries of the oracles) is read as the tree is, file by file (DESIGN 1344, correction 2).

So a change of any file a unit can reach, a file appearing under an included name in any directory searched, a new
command, a rebuilt tool or another SDK or compiler gives another key.

### The walk's rule

The walk reads a text as the compiler's first two phases leave it: a byte-order mark before its first character
dropped and every line splice, a backslash ending a line, removed. The names of the text as written are taken too,
which keys more files than the compiler reads, never fewer. In that text the walk reads a line in one form only:
white space or nothing (spaces, tabs, form feeds, vertical tabs), `#`, white space or nothing, then

- `include`, `include_next` or `import`, white space or nothing, and a quoted or bracketed name or one macro's name
  alone;
- `define` or `undef`, white space and the macro's name.

It also reads `__has_include` and `__has_include_next` followed by white space, `(`, white space and a quoted or
bracketed name. Every other line the compiler could take as a directive that brings in a file, or that defines or
removes a macro, leaves the unit unmemoized: the unit runs every time and is never a hit.

The rule's second sentence is about characters: the walk reads only a text whose every character the rule accounts
for. A text holding a NUL byte anywhere leaves the unit unmemoized: both compilers ignore a NUL as white space, with
a warning, so a NUL before or after the sign still makes a directive. So does a text with a trigraph on a line the
walk reads, an include or a probe: where trigraphs are on, the compiler reads another name than the one written. So
does a `-D` value holding a trigraph. Trigraphs are taken as on, as a command may turn them on, and for them the
walk is exact. The first phase turns the nine trigraphs into `#`, `\` and seven punctuators. None of these is white
space, a comment's mark or a character of a name, so a trigraph changes what the walk reads in three ways only: as
a sign (`??=`), as a splice (`??/` ending a line), or inside a line the walk reads. Each of the three leaves the unit
unmemoized. Every other character's part was asked of the two compilers the checks run (clang 23.1.2 and GCC 16.2,
with trigraphs off and on), and their answers are held by the test below: every byte from 0 to 255 and the Unicode
white spaces, before the sign, after it, inside the name and after the name, and the trigraphs in the same places
and inside a quoted name. Besides the four white spaces and those trigraphs, only a NUL, a new line or carriage
return before the sign, and a byte-order mark as the text's first character made a line an `#include` to either
compiler. So a hit is a proof: the key holds
every file the unit's run can read, or the unit has no key.

What leaves a unit unmemoized, as the rule gives it:

- a sign standing after nothing but white space and comments on its line, followed by white space and comments and
  one of the names `include`, `include_next`, `import`, `embed`, `define`, `undef`, where the line is not in the
  read form. The sign is `#`, the digraph `%:` or the trigraph `??=`. So: a comment before the sign (on its line, or
  one that ends there), a comment between the sign and the name, or a sign other than `#`;
- an `#include`, `#include_next` or `#import` followed by anything but white space and what the read form takes (a
  comment before the file's name, for one, or a Unicode space), and a `#define` or `#undef` not followed by white
  space and the macro's name;
- a NUL byte anywhere in the text, and a trigraph on a line the walk reads (an include or a probe) or in a `-D`
  value the walk follows;
- every `#embed` and `__has_embed`, and a `__has_include` or `__has_include_next` with a comment before its
  parenthesis or anything but a quoted or bracketed name inside it;
- a trigraph `??/` ending a line, a line splice where trigraphs are on;
- the pragmas that make the compiler read another file, with comments between their words or without:
  `include_alias`, which redirects a later `#include`, and `GCC dependency`, which reads another file's date;
- a macro of a computed `#include` that a file of the walk defines or undefines, or that names a file found in no
  directory searched (what the walk read is not what the compiler reads), and any other computed `#include`.

A line the compiler takes as no such directive changes nothing. That is a sign after a token of its line, a
directive's name run into the next word (`#defineX`, also where a splice joins them), or a character after the sign
that is neither white space nor the name's first: a U+FEFF anywhere but before the text's first character is a
character of the line, not white space.

The walk follows one computed `#include` of one macro alone (`tests/types.h`'s `#include SGCL_TEST_MODULE_HEADER`)
to the file the command's `-D` names. Where the command leaves the macro undefined it names nothing: the line then
lies in a branch the compiler skips, or the unit would not compile.

The rule has no exception for code an `#if` leaves out: the walk follows every branch. A `#line` brings in no file,
and a macro's expansion is never read as a directive. Today's tree holds no line the rule leaves unmemoized: no
source holds a NUL byte. One holds trigraphs, `tests/txt/regex_tests.h` (regular expressions' lazy quantifiers
such as `??)` in its strings), and none of them on a line the walk reads.

The rules lint reads a compile database's `command` as a shell does, so `tests/types.h`'s module header reaches the
walk without the shell's quotes. A name holding `..` is resolved on the real path, as the system resolves it through
a linked directory. A file of `-include` is searched first in the compiler's working directory. The key also holds
the variables of the
environment the compilers, xcrun and GCC's messages read: `CPATH`, `C_INCLUDE_PATH`, `CPLUS_INCLUDE_PATH`,
`OBJC_INCLUDE_PATH`, `OBJCPLUS_INCLUDE_PATH`, `SDKROOT`, `DEVELOPER_DIR`, `MACOSX_DEPLOYMENT_TARGET`,
`CCC_OVERRIDE_OPTIONS`, `GCC_EXEC_PREFIX`, `COMPILER_PATH`, `GCC_COLORS`, `LANG`, `LC_ALL`, `LC_MESSAGES` and
`LC_CTYPE`. gcc_check's SDK is the one GCC reports (`-print-sysroot`: the Command Line Tools' SDK it was configured
with), not xcrun's. In today's tree every unit of the three checks is memoized.

## The proof that a memo run is the whole run

A whole run's result is the join of the baseline, the marks and each unit's output. With the memo each output is
either computed now or stored under a key equal to the key now. Two premises make a stored output the one a run now
would give: the key covers every input of the unit's process, and the process is deterministic in those inputs. The
first is [the walk's rule](#the-walks-rule): a line the compiler could take as a directive that brings in a file or
defines or removes a macro is read, every branch and every directory holding a name, or the unit has no key. Then
the join reads what a whole run reads, and its result, exit status, findings, marks and baseline entries included,
is the whole run's. The rules lint's clang tool prints some lines of a unit in the order of sets of the syntax
tree's pointers, which differs from run to run, so the driver keeps a unit's lines sorted, the same lines in one
order, and reads the units' outputs in the order of the units, whichever finished first: its join gives the same
rows on every run. The tool's walks that were decided by the order of its pointers (G6, W2, D3, X3's writers, and
the values E4, E5, W4 and W5 name) are order-free since DESIGN 1341. That makes one unit's output a function of its
inputs as far as the tool's sets were audited ([the rules lint](rules_lint.md#the-whole-tree-with-the-units-outputs-kept)).

The second premise is sampled on every run that asks: `--memo-verify N` runs N units the memo answered again without
it, drawn at random, and compares their outputs byte for byte. A difference means a key that missed an input or a
process that is not deterministic: the memo is dropped whole, the run exits 2 and says which units differed; the run
after it, with an empty memo, is a whole run.

The premises were measured once over the whole tree at 20f26ebfb, each tool alone at `-j 12`: without the memo, with
an empty memo, with the full memo, and after a change of `sgcl/core/string.h` and of `src/io/file.cpp` with the memo
and without it; the findings were byte for byte equal each time (package 1341's report holds the table).

## Running it

```sh
python3 tools/rules_lint.py -j 12 --memo DIR --memo-verify 16                    # the whole tree
python3 -I tools/gcc_check.py -j 12 --memo DIR --memo-verify 8                    # every public header
python3 -I tools/include_cleaner.py --check --build build-int -j 12 --memo DIR --memo-verify 8
python3 -I tools/unit_memo.py --stats DIR          # the entries of a memo, their size and age
python3 -I tools/unit_memo.py --prune DIR [DAYS]   # the entries no run used for DAYS days (14) removed
```

Each check keeps a memo of its own: a directory holds a file `unit_memo.json` naming its check, and a check refuses a
directory of another check's or one that holds other files (status 2). The rules lint configures its compile
database in `DIR/cdb`, afresh on every run, so that its paths stay the same from run to run; `--memo` is refused
beside `--changed`, `--only` and `--units`, which keep their meaning. gcc_check takes `--memo` beside a list of
headers too, include_cleaner beside a list of paths or `--changed`, with `--check` alone. `--memo-verify` without
`--memo` or below 0 is a bad call (status 2). Each run prints one line of the memo before its summary:

```text
rules_lint: memo DIR: 2017 hits, 0 misses, 0 not memoized, 0 stored; 16 verified; keys 3.1 s, parse 4.9 s, join 1.6 s; 0 pruned
```

## How it works

An entry is one file per key, `DIR/<two hex digits>/<key>.memo`, the output as JSON compressed with zlib, written
under a temporary name and renamed: a run killed in the middle leaves a miss, never half an output. A hit renews the
entry's time, and every run removes the entries no run used for 14 days and the temporary files a killed run left.
The walk reads each file of the tree once per run and resolves each name once per set of directories, whatever the
number of units: over the 2017 units of the rules lint it takes about 3 s, over gcc_check's 1345 headers under 1 s and
over include_cleaner's 2221 files about 2 s. The rules lint's join over a whole run's outputs (about a million rows)
takes about 5 s to parse and 2 s to join, so an entry keeps the unit's raw output and not its parsed rows. The
rules lint's memo of the whole tree takes about 30 MB, its compile database in `DIR/cdb` about 48 MB more.

What a run costs is the units whose key changed. For a package that changed 9 files of C++ (tls-tlsfuzzer,
c1e439070) the rules lint ran 39 of 2016 units, gcc_check none of 1345 headers and include_cleaner 25 of 2221 files;
for one that changed 30 (fix-secret-rows, db12e5ddb) 148 units, 13 headers and 61 files.

## What it does not cover

- A file a unit reads by another way than an `#include` line: `#embed` and `__has_embed` make the unit run every
  time; a file named only in a compiler flag other than `-include`, `-imacros` and the include directories is not
  walked.
- A module's or a header unit's `import` (C++20's `import <x.h>;`, Objective-C's `@import`). The compiler reads
  them only under the module options, which no command of the tree passes. The tree spells them only inside strings
  and comments (the Python and Java programs of tests, CSS text), which the walk cannot tell from code, so it does
  not take them as directives. A unit compiled with those options is keyed without the module's files.
- A pragma whose words a macro pastes together from pieces (`include_alias` or `GCC dependency` spelled nowhere in
  one piece) is not seen.
- The files of the SDK and of the compiler's own directories are keyed by the toolchain's identity, not file by file:
  a header of the SDK changed in place without a new `SDKSettings.json`, or a compiler directory changed without a new
  version, is not seen. The memo's verification finds such a change only in the units it draws. The SDK is the one
  the check's compiler reads: xcrun's for the rules lint and include_cleaner, which pass it, GCC's own for gcc_check.
- A variable of the environment outside the list above that a compiler reads, or a compiler's configuration file, is
  not in the key: a run under another such setting answers from the memo of the first.
- A compiler other than clang 23.1.2 and GCC 16.2 for the characters case 21 asked about (a NUL, a control
  character, a byte above 127, a Unicode space): another compiler, or another version, is covered once
  `tools/unit_memo_alphabet.py` has made its table and the test holds it. `--check` makes the table again and
  compares it with the test's (status 1 on a difference); it runs the compilers, so it is no ctest.
- A check that is not deterministic in its inputs: the verification samples the hits, it does not prove every one.
- The memo stands for a run of the whole tree; it says nothing of a fresh configure, which the gate's whole run
  makes.

## Its tests

`tests/tools/unit_memo_test.py`, the ctest `unit_memo_test` (label `tools`, about 3 s), builds a scratch tree and
takes a unit's key after each change: a file the unit includes, a file only a branch of `#if` the compiler skips
includes, a file appearing under an included name in an earlier `-I` directory, the name `__has_include` probes
appearing, another `-D`, another tool or SDK, a header of an `-isystem` directory outside the toolchain (a miss) and
one of the toolchain's (no miss); a computed `#include` followed through `-D`, undefined, defined in the walk; the file
of `-include`; a cut entry read as a miss; prune and drop; a directory of another check or with other files refused;
a macro whose value names no file found, a compile database's quoted `-D` naming a header reached only through it,
`..` through a linked directory, a relative `-include` in the working directory, `%:include`, `#/**/include` and a
continued `#`, another `CPATH`, and the SDK a compiler reports; one case a spelling for a comment before the `#`, a
splice inside `include` or before the name, a byte-order mark, a form feed, a vertical tab, `??=`, `??/`,
`#include_next`, `#import`, `__has_include_next`, a line ending in CRLF, the two pragmas, a probe's comment, a NUL
before and after the sign and a trigraph inside a name.

Its case 20 holds the walk's rule over a generated set of 23 456 texts: every combination of what stands before the
sign (nothing, spaces, a form feed, a vertical tab, a byte-order mark, a comment, two comments, a comment's end from
the line before, a splice), the sign (`#`, `%:`, `??=`), the same set between the sign and the name, the six names
with and without a splice inside, and what stands between the name and the file's or the macro's name; and every
pair of gaps around a probe's parenthesis. A model of the compiler's first four phases, written apart from the walk
with the nine trigraphs on and the white space the compilers' answers show, says what each text is, and the case
asserts three things. A directive that reads the file has it in the key, one that defines or removes the macro has
it known, or the unit is unmemoized, never neither. The walk reads exactly the rule's read forms and leaves every
other such directive unmemoized. A text the compiler takes as no such directive (a U+FEFF after the sign, a name
run into the macro's) changes nothing.

Its case 21 holds the compilers' answers for the characters the standard does not decide, as data: 1161 texts, every
byte from 0 to 255 written raw and the Unicode white spaces before the sign, after it, inside the name and after the
name, the nine trigraphs in those places and inside a quoted name, each preprocessed by clang 23.1.2 and GCC 16.2
with trigraphs off and on, made 2026-11-13 by `tools/unit_memo_alphabet.py`, whose texts case 21 shares. Where the
walk keys a unit, every file a compiler read is in the key; the walk answers what the rule says (15 texts read, 234
unmemoized, 912 changing nothing); and what the rule reads, both compilers read.

The cases of the three checks with `--memo` are in their tests: `rules_lint_test` cases 32 to 35 (an empty and a full
memo equal to the run without it; arm's body changed in one unit, the R3 row joined from another unit's stored output
dropped and its mark reported; an altered entry found by `--memo-verify`, the memo dropped, status 2; bad calls),
`gcc_check_test` case 10 and `include_cleaner_test` case `memo` (a change two includes deep that `--changed` does not
read).

```sh
python3 -I tests/tools/unit_memo_test.py
```

## See also

- [The tools](README.md)
- [The rules lint](rules_lint.md)
- [The include cleaner](include_cleaner.md)
