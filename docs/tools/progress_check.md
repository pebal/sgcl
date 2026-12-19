# The progress check

`tools/progress_check.py` reads an author's progress file, `.agent/handoff/progress/<branch>.txt`, before the review
and says whether it answers what the rules ask of every package: the self-check of RULES section 12, point by point,
each answer with the place it was checked, and the measurements of section 8, with the forms of sections 6 and 7
beside them and the trace of a defect that a review had let through (section 10). It holds the file against the
branch's diff: a diff that touches `sgcl/` or `src/` needs `AB:` lines, a header needs a compile-time pair, a harness
its fuzz run. The file stays free text as before; the tool reads only
the lines written in one of the forms below (DESIGN 747). Where the diff touches a header under `sgcl/` or the drop
table, it also runs the worktree's [drop check](drop_unclosed.md), which no line of the file answers (below).

The build does not run it; its own test is the ctest `progress_check_test`.

## The forms

Each form is one line, anywhere in the file. A line may be indented and may start with a bullet (`- `, `* `); the
words of a form are written as the table shows them, in capitals and with the colon.

| Form | Required when | What the tool asks of it |
|---|---|---|
| `BASE: <commit>` | Always | The first line of the file; the commit is the base the check is run against (after a merge of conservative-stack, the new merge base) |
| `SELF-CHECK 12.<n>: <where>` | Always, for every n from 1 to 13 | An answer that names something: a `file:line` (or `file:line-line`), a test name (`Suite_Tests.Name`, `Suite_Tests.*`, a `*_test.py`), a command with its figure (`lint_std_hash 0`, a command in backticks and its result), a form of this file that is there (`the AB: lines`), or `n/a: <reason>`, a reason of three words at least that is not one word over again (DESIGN 1461); `n/a` is no answer to 12.2, 12.13 or 12.3 where the diff answers it itself (below) |
| `AB: <case> … seat <request id>` | The diff touches `sgcl/` or `src/` | The words `base` and `new`, a time (a figure in ns, us, ms, s, a unit per operation such as `ns/op`, or a rate per second), a peak memory (`maxrss` or `peak` with its own figure, in either order with `load`; a figure that belongs to `load` does not count as the peak's) and the load (`load` with its figure); the request of the build service whose programs it measured, by its whole id (below) |
| `AB: none: <why>` | In place of the `AB:` lines, when no hot path is touched | A reason after the colon, of three words at least, not one word over again |
| `SIMD: <loop> scalar <t> simd <t> std <t> kept <scalar\|simd> seat <request id>` | For every function the diff adds under `__attribute__((target(…)))` or `SGCL_TARGET_*` in `sgcl/` or `src/` | The loop names the function (or its `file:line`); every `<t>` holds a figure, `std none` where there is no std or libc equivalent; `kept` says which form stays; the request of the build service it was measured in (below) |
| `SIMD: <loop> scalar untested simd untested std <t\|none\|untested> kept simd` | In place of the figures, for a function under an x86 target, which this machine neither builds nor runs (RULES section 1, DESIGN 1444) | Every function of the diff the line names stands under an x86 target, and it names one at least; both forms are `untested`, and `kept simd` (which form stays is decided where the function runs) |
| `COMPILE: <header or program> before <figure> after <figure>` | The diff touches a header under `sgcl/` | A figure on both sides |
| `FIXES: <what>` | A defect the package fixes | The defect named |
| `OLDCODE: <test> on <commit>: FAIL (<command>)` | One for every `FIXES:` line | A commit of the worktree and the command that showed the failure |
| `ESCAPED: <defect> missed by <review or check> because <reason> -> <what was added>` | One for every `OLDCODE:` line whose commit is the base or an ancestor of it: a defect in code a review had accepted (DESIGN 1038) | The four parts, read by the words `missed by`, `because` and `->`, none of them empty: the defect, the review or check that let it through, why its method missed it, and the lint code, test, harness invariant or rule added so that the next one is caught |
| `FUZZ: <harness> <seconds> s <result>` | For every harness, `tests/**/fuzz/<name>_fuzz.cpp`, that the diff adds or changes | The harness by its name (`<name>_fuzz`) or path, at least 60 s, and its result |
| `ASSERTED: <filter> <result>` | When the diff touches `sgcl/` or `src/` (DESIGN 768): the changed tests once more in a build with assertions (`agent-debug`) where the diff touches the collector's model, or `ASSERTED: none: <why the diff touches no part of RULES section 3>` | The filter and its result, or `none` with its reason, of three words at least, not one word over again |
| `SHARED_EXPORTS: <request id> passed` | The diff changes the code of a C or C++ file under `sgcl/`, `src/` or `tests/`, a CMake file or `tools/shared_exports.py` (below) | A whole request id of the build service and the word `passed`; with `--queue`, its answer holds a run of the ctest `shared_exports` that passed on the state of every such file the worktree holds |
| `DOCS FACTS:` | The diff touches a public header (under `sgcl/`, outside `detail/`) or a page under `docs/` | A heading with the facts after it, on its line or the lines below |

The diff is what `git diff --name-status --no-renames <base>` gives in the worktree, the branch's commits and its
uncommitted changes together, and the files `git ls-files --others --exclude-standard` lists as untracked. A deleted
harness needs no fuzz run; a deleted file still counts as touching its directory. A target function is found where
an added line carries the attribute, once the file's `//` and `/* */` comments are blanked (the lines of a preprocessor
directive, a `#define` and its continuation lines, declare none): its name is read from that line and the next four,
the directives' lines left out.

### Untested on an x86 function

The word `untested` stands in a `SIMD:` line only for a function under an x86 target (DESIGN 1445). Whether a target
is x86 is read from the spelling on the attribute's line:

| Spelling | Placed as |
|---|---|
| `SGCL_TARGET_X86_*` (`WIDE`, `AES`, `SHA` of `sgcl/core/detail/cpu.h`) | x86, when every `#define` of the name the tool reads is x86 too (cpu.h's are); not placed when one is not |
| `SGCL_TARGET_ARM64_*` | arm64, on the same terms |
| Another `SGCL_TARGET_*` | Not placed |
| A name the tree's `#define` lines spell a target with, in the file that uses it or in any header of `sgcl/` or `src/` | Through every definition of it the tool reads, each placed as the next table says: x86 only when every one is an x86 target or helper, at least one a target. Its spelling is `NAME (<what the definition spells>)` (`NAME (target("<features>"))`, `NAME (SGCL_TARGET_X86_WIDE)`), those of several definitions joined by `\|` |
| `__attribute__((target("<features>")))` (`target(…)` anywhere in the attribute's list, `noinline, target(…)` too), every feature a name of x86's list (`avx2`, `sse4.2`, `pclmul`, `ssse3`, `arch=haswell`, …) and at least one not a name of AArch64's too | x86 |
| The same with a feature written with a `+` (`+crc`, `arch=armv8-a+crc`), as AArch64 writes its features, or a name of AArch64's alone | arm64 |
| The same with a feature of neither list, with features of both architectures, with every feature a name both use (`aes` alone), or with features the tool cannot read | Not placed |

A macro is read through every `#define` of its name in the files the tool reads for the file that uses it: that file
and every header of `sgcl/` and `src/` (DESIGN 1445). Comments are blanked and continuation lines joined first; the
tool does not follow the order of the lines, so an `#undef` ends nothing, and a definition on any branch of an `#if`
counts. Case by case:

| A definition, or the definitions of one name | Placed as |
|---|---|
| `__attribute__((target("<features>")))`, alone or beside `noinline` and the like | By its features, as a literal above |
| The same with `always_inline` in its list (`SGCL_INLINE_*`, `SGCL_TEXT_SSSE3_INLINE`) | A helper: a name whose every definition is a helper is no target, and its functions ask no line |
| Another name: a macro of `cpu.h` (`#define T SGCL_TARGET_X86_WIDE`) or of the tree, chained through any number of names | As that name is placed through its own definitions |
| A target beside keywords or names that spell no target (`SGCL_TARGET_ARM64_CRYPTO inline`) | As the target |
| Two targets in one body; a target beside a name no definition the tool reads defines | Not placed |
| Two definitions or more of one name (one per branch of an `#if` in either order, an `#undef` and another `#define`, the file and a header, two headers) | x86 only when each is x86; targets of two places not placed |
| A helper on one branch, a target on the other | The place they share (`SGCL_GCM_SHORT` of `sgcl/crypto/detail/gcm_core.h`: arm64, so its function asks a `SIMD:` line and is not listed); not placed when they differ |
| An empty definition, or one that spells no target, beside a target | Not placed |
| A function-like macro whose body holds a target (`#define T(f) __attribute__((target(f)))`) | Not placed; the function's name is read after its arguments |
| A target under `#ifndef NAME` (or `#if !defined(NAME)`) of its own name | Not placed: the build's `-D` or a file the tool does not read may define the name otherwise |
| `[[gnu::target(…)]]` in a body | Not placed |
| A name defined through itself | Not placed |
| A `SGCL_TARGET_*` name defined again (`#undef SGCL_TARGET_X86_SHA`, then `+crc`) | Not placed: its prefix and its definition differ |
| A name no `#define` of these files defines (the build's `-D`, a header outside `sgcl/` and `src/`) | Not known: its functions ask no line and are not listed, and an untested line naming only them is refused as naming no function of the diff |

A line with `untested` is refused, each with a finding that says why, when it names a function under an arm64 target
(alone or beside an x86 one), names one under a spelling the tool does not place, names no function the diff adds
under a target, writes `untested` in one of `scalar` and `simd` with a figure in the other, says `kept scalar`, or
writes `std untested` beside figures for both forms. A spelling the tool cannot place never passes `untested`: its
function is measured, or the spelling is written as one of the table's. A line with figures for a function under an
x86 target is read as before. A file that writes `scalar untested simd 2.0 ns` for an x86 function and `untested` for
one under `SGCL_TARGET_ARM64_CRYPTO` gives:

```text
progress_check: SIMD: line 20: scalar untested and simd with a figure (both forms untested, or both measured)
progress_check: SIMD: line 23: untested for widget_scan_crc (src/core/widget_x86.cpp:15), under SGCL_TARGET_ARM64_CRYPTO, not an x86 target (untested is for a function under an x86 target alone)
progress_check: 2 findings, 2 files in the diff against 4d5765986, 0.07 s; the rules lint's information findings not checked (no --lint-json); the build service's requests not checked (no --queue)
```

The helpers written under `SGCL_INLINE_X86_*` and `SGCL_INLINE_ARM64_*` (`always_inline`, melted into the target
function that calls them) are not target functions here, as before: they ask no `SIMD:` line and the work list below
does not list them; nor does an attribute or a macro of the tree whose list holds `always_inline` beside `target`.

A note in the loop may hold the words of the form: a line reading `scalar untested simd untested` is read at those
words, so `SIMD: f (no scalar twin yet) scalar untested simd untested std none kept simd` is the untested form. Where
an attribute follows a declarator on its line (`int f(int) SGCL_TARGET_X86_WIDE;`: a `(` before it once the
attributes and specifiers with parentheses of their own, `[[deprecated("x")]]`, `__attribute__((visibility(…)))`,
`alignas(…)`, are taken out), the function's name is read from the text before it; a lambda's attribute gives no name the tool can read, and its `SIMD:` line names
it by `file:line`. A diff that touches `sgcl/` or `src/` makes the check read the tree's headers for their target
macros, about 0.2 s more.

### What the diff answers by itself

Three points of section 12 are decided by the text of the diff or of the lint's rows, and there `n/a` is no answer
(DESIGN 1461). The tool reads the lines the diff adds to `sgcl/` and `src/`, their code alone: string and character
literals, `//` comments, a `/* */` comment on its line and a line that starts with `*` (a block comment's
continuation) are left out; a `'` after a letter, a digit or `_` is a digit separator (`1'000`), no character literal,
unless the word before it is a literal's prefix (`u8`, `u`, `U`, `L`).

| Point | What the diff holds | What the answer owes |
|---|---|---|
| 12.2 | An added line naming `unordered_<x>` (`std::unordered_map`, an `#include <unordered_set>`) or `std::hash` | Not `n/a`: the place, and why its key does not come from the input (or the `KeyedHash` or sorted vector it uses) |
| 12.13 | An added line naming `memcpy`, `memset` or `memmove` (`std::` or `__builtin_` too) | Not `n/a`; every such line named by its `file:line` (or a range holding it), its fixed width beside it |
| 12.3 | With `--lint-json`, a new row of G2 (a recursion in a parser, decoder or writer), in any state | Not `n/a`; every new row named by its `file:line` (below) |

A finding names the lines: the first five as `file:line`, then how many more. 12.7's `n/a` and `AB: none:` are not
refused for a diff of `sgcl/` or `src/`: section 10 gives that form to such a diff, and whether a hot path is touched
is the reviewer's to judge. The width beside a named `memcpy` is not read.

A reason names something when it holds three words at least, a word being a run of letters or digits, and is not one
word over again (case aside); `n/a: x`, `n/a: - .`, `AB: none: x x x` and `ASSERTED: none: no` name nothing, each a
finding (section 12: "a line that names nothing"). A three-word reason that says nothing still passes: the reviewer
reads it. The progress file of the review that found the hole, every answer `n/a: x`, `AB: none: x` and
`ASSERTED: none: x`, held to the test's `answers` repository (a diff that adds a hash table and three byte calls),
gives (the lines of 12.3 to 12.12 cut):

```text
progress_check: SELF-CHECK 12.1: line 2: n/a whose reason names nothing (fewer than 3 words)
progress_check: SELF-CHECK 12.2: line 3: n/a whose reason names nothing (fewer than 3 words)
progress_check: SELF-CHECK 12.13: line 14: n/a whose reason names nothing (fewer than 3 words)
progress_check: SELF-CHECK 12.2: line 3: n/a, but the diff adds unordered_ or std::hash at src/core/answers.cpp:2, src/core/answers.cpp:6 (a key from the input: KeyedHash or a sorted vector; else why not)
progress_check: SELF-CHECK 12.13: line 14: n/a, but the diff adds memcpy, memset or memmove at src/core/answers.cpp:12, src/core/answers.cpp:14, src/core/answers.cpp:21 (each named with its fixed width)
progress_check: AB: line 15: `AB: none` whose reason names nothing (fewer than 3 words)
progress_check: ASSERTED: line 16: `ASSERTED: none` whose reason names nothing (fewer than 3 words)
progress_check: 17 findings, 2 files in the diff against 7e0b55709, 0.07 s; the rules lint's information findings not checked (no --lint-json); the build service's requests not checked (no --queue)
```

### The build service's requests

With `--queue DIR`, the queue of [the build service](build_seat.md), a request that a line names by its whole id,
`<20 digits>-<package>-<pid>` as `tools/build_request.py` prints it, is held to its stored answer,
`DIR/results/<id>.json` (DESIGN 1461). The lines read are the `OLDCODE:` lines, the `FUZZ:` lines and the answers of
`SELF-CHECK`; a line that names no request, or names one shortened (`0179…-pkg-2993`), is read as without `--queue`.
The measured `AB:` and `SIMD:` lines are read too, and must name theirs ([below](#the-measurements-requests)).

| The line | What its request's answer must show |
|---|---|
| Any | It is there, its `branch` is the package's (the worktree's branch, or the progress file's name where the worktree is detached), and it ran: not `refused` or `withdrawn` |
| `OLDCODE:` | Where the request ran the old code (`--old-code`): a run that failed, and every test the line names (a gtest name or pattern) among the tests its log prints `[  FAILED  ]` (the answer's own list keeps the first 60 lines alone). A run ended at its cap, a hang, prints no `[  FAILED  ]` line for the test that hung (the old-code log names it on its last `[ RUN      ]` line): a test its `--gtest_filter` takes passes. A run a signal ended (the step's `exit` is −N and the run was not ended at its cap: a bus error on a small stack, an assertion's abort) prints no `[  FAILED  ]` line for the test it ended in and runs none after it: the test its log names in its last `[ RUN      ]` line with no end after it passes, and no other. An end line is read anywhere in a line (gtest writes it straight after a test's output that ends without a newline), and gtest's closing lines (`[----------]`, `[==========]`, `[  PASSED  ]`) mean no test is running. A test the line names that never started there is not proven, and the finding says to prove it by a request of its own whose `--gtest_filter` runs it alone; a signal outside any test (static initialisation, before the first test; teardown, after the last one ended) proves nothing. A log written with `--gtest_brief=1`, the service's form before package 1540, names no running test and is read as before, the signal named in the finding. A request that ran no old code (a build alone) is read no further, nor are its other steps |
| `FUZZ:` | A `fuzz` step that built the harness the line names, by its name or its path. The service builds a harness and runs none, so the seconds and the result are not held |
| `SELF-CHECK 12.<n>` | Every check of the service the answer names (`rules_lint`, `coro_stack_spill`, `include_cleaner`) was run by one of the requests the answer names, and passed there. Its other steps are not read: which of them the answer claims is free text, and an old-code request ends `failed` where a check beside it failed |

Without `--queue` the summary line ends `; the build service's requests not checked (no --queue)`. Section 10 does
not ask these lines to name their request, so one that names none is no finding. An `OLDCODE:` line naming a request
whose old-code run passed gives:

```text
progress_check: OLDCODE: line 19: the request 01794771255881690009-answers-pkg-44235 ran the old code and it passed (old code tests_core): the line says FAIL
progress_check: 1 finding, 2 files in the diff against 7e0b55709, 0.10 s; the rules lint's information findings not checked (no --lint-json)
```

A run that a bus error ended in `Answers_Tests.DeepOnASmallStack`, after `Answers_Tests.FirstWord` failed, passes a line
naming either test or `Answers_Tests.Deep*`, and gives for a test the filter takes after it:

```text
progress_check: OLDCODE: line 19: the request 01794771255881690011-answers-pkg-44237 ran the old code and Answers_Tests.LateOne never started there: the program ended by SIGBUS (signal 10) in Answers_Tests.DeepOnASmallStack (failed: Answers_Tests.FirstWord); not proven: a request of its own whose --gtest_filter runs Answers_Tests.LateOne alone proves it
```

The `FIXES:` and `OLDCODE:` lines pair by count: the first `OLDCODE:` line answers the first `FIXES:` line, and a
`FIXES:` line left over is a finding.

An `ESCAPED:` line traces a defect that a review had let through to the method that missed it (RULES section 10,
DESIGN 1038). Whether the code a defect lay in was ever accepted by a review is told by the commit of its `OLDCODE:`
line: where `git merge-base --is-ancestor <commit> <base>` holds in the worktree, the commit is the base or an
ancestor of it, code that was merged and so accepted, and the line asks an `ESCAPED:` line; where the commit lies on
the branch after the base, the old code is a fix round's own, a defect of the package's change found before any
review accepted it, and it asks none. The two pair by count too: the well-formed `ESCAPED:` lines answer the
well-formed `OLDCODE:` lines of merged code in the file's order, and each one left over is a finding that names it. A
line that does not read as the form, or one with a part left empty, is a finding of its own and answers nothing. A
`FIXES:` line without its `OLDCODE:` is that form's finding alone and asks nothing more, and a file with neither
`FIXES:` nor `ESCAPED:` gives no finding of the form. `ESCAPED:` is one of the forms a `SELF-CHECK` answer may name.

A file with three `FIXES:` lines, whose `OLDCODE:` lines name the base, a commit of the branch and the base again, and
two `ESCAPED:` lines, the second without the review that missed its defect, gives (the commit of the branch asks
nothing; the first `ESCAPED:` line answers the first `OLDCODE:` on the base, and the second, with a part empty,
none):

```text
progress_check: ESCAPED: line 22: no the review or check that missed it (`ESCAPED: <defect> missed by <review or check> because <reason> -> <what was added>`)
progress_check: ESCAPED: no line for OLDCODE at line 20 (Writer_Tests.FlushError): its commit is the base or an ancestor, code a review had accepted: the method that missed it and what was added
progress_check: 2 findings, 1 files in the diff against 2872ebc50, 0.39 s; the rules lint's information findings not checked (no --lint-json); the build service's requests not checked (no --queue)
```

### The measurements' requests

Every figure of time or memory comes from an `apple-release` build that [the build service](build_seat.md) hands over
(DESIGN 1637): Apple clang, the compiler of the stage close and of the docs' figures. So a measured line names the
request whose programs it measured, by its whole id, `seat <id>`:

```text
AB: snappy decode 1 MB base 412/415 us new 371/369 us maxrss 9.1/9.1 MB load 9 go 455 us seat 01797002113456789000-fix-snappy-41377
SIMD: copy_tag_neon scalar 2.10 GB/s simd 7.42 GB/s std none kept simd seat 01797002113456789000-fix-snappy-41377
```

The id is read where it stands in the line, the word `seat` before it optional, and taken out of the line before its
fields are read, so a package's name in it is never taken for `new` or `load`; a word after `seat` that is no whole
id is taken out too, and the line names no request.

Which lines owe it, from the forms of RULES section 10: an `AB:` line with figures (not `AB: none:`), whose `base` and
`new` are the library's two sides, built by the service; and a `SIMD:` line whose `scalar` and `simd` carry figures,
the library's two forms in a program of the service. A figure beside them from a program the service does not build
(Go's, a Homebrew C library's in a scratch program) asks no request of its own, and none is read for it; a `std`
figure is libc's, measured in the same program or beside it, and asks none either. The untested form of a `SIMD:` line
(an x86 function) measures nothing and names none. A line that owes a request and names none is a finding, with or
without `--queue`: `AB: line <n>: names no request of the build service (…)`, and the same for `SIMD:`.

With `--queue`, every request such a line names is held to its answer:

| The line | What its request's answer must show |
|---|---|
| Both | It is there and its `branch` is the package's, as above; it ran (not `refused` or `withdrawn`); its `preset` is `apple-release` (another preset, or an answer that names none, is a finding naming it); it is no reviewer's probe (`review_probe`); it handed a program over (its `handover` names one that is not a fuzz harness's copy, `<name>_fuzz`). Its outcome is not read: a request hands over what it built, so one failed by a test or a check beside its build still hands its programs over and passes, a `--measure` whose side B did not build hands side A over alone, and one whose every build failed hands nothing over |
| `AB:` | Among the line's requests that pass the row above, one handed over the two sides of one program, `A_<program>` and `B_<program>`: a `--measure` request, side A the tip and side B the package, which the line's `base` and `new` are |
| `SIMD:` | One of the programs handed over is of the package's composition: `B_<program>` of a `--measure`, `new_<program>` of an old-code pair, or a program of `--hand` or `--probe`. A line exists only for a function the diff adds, which side A (`A_<program>`, the tip alone) and the old code (`old_<program>`) do not hold, so a request that handed over only those is a finding (`handed over no program of the package's composition`) |

A line may name more than one request (side A and side B from one, a program of its own from another): each is held,
and an `AB:` line needs the two sides from one of them. A file whose first `AB:` line names a request built with
`agent-release`, whose second names a `--hand` request, and whose `SIMD:` line names none, held to the test's
`answers` repository and its queue, gives:

```text
progress_check: SIMD: line 18: names no request of the build service (`seat <id>`: the whole id of the apple-release request whose programs it measured)
progress_check: AB: line 16: the request 01797001000000000003-answers-pkg-51003 was built with agent-release, not apple-release (every figure of time or memory comes from an apple-release build of the seat)
progress_check: AB: line 17: the request 01797001000000000010-answers-pkg-51010 handed over no side A and side B of one program (A_<program> and B_<program>, the tip and the package: a --measure request)
progress_check: 3 findings, 2 files in the diff against 586cf5548, 0.15 s; the rules lint's information findings not checked (no --lint-json); the drop table's cover not asked (no header under sgcl/, tests/drop/ or tools/drop_unclosed.py in the diff); shared_exports owed by src/core/answers.cpp and 1 more, its run held
```

The form's findings come first, with the other forms', and the requests' after them. The `--measure` request a line
names is the one whose `A_<program>` and `B_<program>` the author ran in turn, as RULES section 8 "Method" asks;
measuring needs no request beyond it:

```sh
python3 -I tools/build_request.py --queue QUEUE --preset apple-release -j 12 --measure bench_snappy
```

### The drop table's cover

Where the diff touches a header under `sgcl/` (one under `detail/` too: a public class takes `close()` from a `detail`
base), a file under `tests/drop/` or `tools/drop_unclosed.py` itself, the tool runs the worktree's own
`python3 -I tools/drop_unclosed.py --check --root <worktree>` (DESIGN 1615). That script reads the public headers and
`tests/drop/table.cpp` as text and starts no compiler. Every problem it prints is a finding of the form `DROP`: a
listed type with no row, a stale row, two rows of one kind, a stale entry of its tables. A run that ends neither 0 nor
1, or 1 without naming a problem (a table it cannot read), or one that has not ended in 300 s, is a finding too. No
line of the progress file answers it: the table is mended, never explained. The state the merge gate refused package
1608 at, commit f1f9cd27b, where `net::sasl::scram_client` and `scram_server` had gained `close()` and no row, gives
for a diff of `sgcl/net/sasl.h`:

```text
progress_check: DROP: no row: net::sasl::scram_client: sgcl/net/sasl.h:267 (close) (tests/drop/table.cpp; asked by sgcl/net/sasl.h)
progress_check: DROP: no row: net::sasl::scram_server: sgcl/net/sasl.h:354 (close) (tests/drop/table.cpp; asked by sgcl/net/sasl.h)
```

and the tree of abe5e32e1, where both rows had been added, none. The summary line says what was done, before the
words of `shared_exports` (below): `; the drop table's cover checked in 3.4 s (187 types listed, 0 problems)`, `; the drop table's cover not asked (no
header under sgcl/, tests/drop/ or tools/drop_unclosed.py in the diff)`, or, for a worktree older than the script,
`; the drop table's cover not checked (no tools/drop_unclosed.py in the worktree)`. The check costs the script's
run, 3.4 s on the tree of 2026-12-01 (an Apple M2 Ultra under a load average of 3); a diff that asks nothing costs
nothing.

### The ctest shared_exports

The gate refused four packages at the ctest `shared_exports` between 2026-11-13 and 2026-12-01 (1456, 1507, 1565,
1242), each for a member a header under `sgcl/` declares that the library defines and does not export, each after the
build and the checks before it (DESIGN 1615 point 5). An author whose diff may change what the entry reads runs it by
its name through [the build service](build_seat.md) before the review and names the request:

```sh
python3 -I tools/build_request.py --queue QUEUE --preset agent-release --ctest shared_exports --wait 900
```

```text
SHARED_EXPORTS: 01796152039499689000-tool-gate-changed-inputs-8299 passed
```

The entry reads the declarations of every header under `sgcl/` (`SGCL_API`, `SGCL_TYPE_VISIBLE` of a type the library
throws), the definitions of the library's objects, built shared, and the calls of the objects of the test programs
that link the library. So a change can make it red where it adds or changes a declaration under `sgcl/`, a definition
under `src/` of a function a header declares (or a type thrown), a call under `tests/` of a function the library does
not export, or the composition's flags and lists. The line is owed, and its absence a finding, where the diff changes
the code of a C or C++ file under `sgcl/`, `src/` or `tests/` (the file's text with its comments blanked and its white
space folded differs between the base and the worktree; a file added or deleted counts), a `CMakeLists.txt`, a
`.cmake` file or `CMakePresets.json`, or `tools/shared_exports.py`. The rule errs to owed: most such changes cannot
make the entry red (a body changed, a test's assertion), and reading which can would take the compiler the entry
runs. A change of comments, pages and data owes nothing, nor one of a tool other than `tools/shared_exports.py` (a
`.cmake` file under `tools/` owes, as every `.cmake` file does). At the refused states of the four packages the line
is owed, each time by the header the gate named among others.

Without `--queue` the tool holds the line's form alone: a whole id, as `tools/build_request.py` prints it, and the
word `passed` (another word is a finding: the run is fixed and made again). With `--queue` it holds the request to
its answer: there, the package's, not refused, with a step of the ctest `shared_exports` that passed; and made on the
state the worktree holds. The answer names every file the request carried, committed or not, by its blob, against its
base; every owed file of the worktree must have the blob the request carried (or, where the request did not carry it,
the base's), else the finding names it and the request is made again on the final state. An answer of an older form
names its commit instead, and the files owed since that commit are named. The service builds, for the request, what
the entry reads: the shared variant's objects its command names and the test programs' objects the list file it names
holds, `tests/shared_exports_programs.txt` (DESIGN 1615), so a passed run is a run over the package's own `sgcl/`,
`src/` and `tests/`. Measured on this package's directory (2026-12-01, J 24, load 4 to 27): the shared variant's
objects, a first time, 800 units (84.7 s, 1528 s of the compilers' CPU time); the list's 1264 objects, 935 of them
out of date there, a request that built 68 of their 69 programs (a request names targets, not objects; `log_level_program` must not link) compiled 956 units in
208.6 s (3913 s of the compilers' CPU time); the entry itself runs in about two minutes (112.9 s). A later request
builds only what the change touched since. The summary line ends `; shared_exports not owed (…)` or
`; shared_exports owed by <path> and <n> more`, then ` (its request not held: no --queue)` or `, its run held`.

## Running it

```sh
python3 -I tools/progress_check.py --progress .agent/handoff/progress/progress-check.txt \
    --base "$(git merge-base conservative-stack HEAD)"
```

`--worktree DIR` reads the diff in another worktree (by default the one the command is run in). Every finding is a
line `progress_check: <form>: <what is missing>`, with the line of the file where there is one; the last line counts
them and gives the size of the diff and the time, and on a run without `--lint-json` it says
`; the rules lint's information findings not checked (no --lint-json)`, on one without `--queue`
`; the build service's requests not checked (no --queue)`, and every run ends with the words of the drop table's
cover and of `shared_exports` (above). A file that forgets 12.7, writes an `AB:` line
without its peak memory and leaves a changed harness without its run gives:

```text
progress_check: SELF-CHECK 12.7: no answer
progress_check: AB: line 20: no peak memory (maxrss or peak with its figure)
progress_check: FUZZ: no line for widget_fuzz (tests/core/fuzz/widget_fuzz.cpp)
progress_check: 3 findings, 6 files in the diff against 38f8425d1, 0.11 s; the rules lint's information findings not checked (no --lint-json); the build service's requests not checked (no --queue); the drop table's cover not checked (no tools/drop_unclosed.py in the worktree); shared_exports owed by sgcl/core/widget.h and 3 more (its request not held: no --queue)
```

(The file of that example answers `SHARED_EXPORTS:`, so the line owed is no finding there.) A run over this
package's own diff, 14 files, takes 0.23 s; over a diff of 706 files, 426 of them C or C++ files under `sgcl/`, `src/`
and `tests/`, 4.6 s, of which the drop table's cover takes 3.4 s and the reading of what owes `shared_exports` 0.42 s
(the base's texts through one `git cat-file --batch`; one `git show` a file took 4.8 s there), on an Apple M2 Ultra
under a load average of 3 (2026-12-01).

| Exit status | Meaning |
|---|---|
| 0 | Every form the file and the diff ask for is there and well formed |
| 1 | A finding |
| 2 | A bad call: a progress file that cannot be read, a base that is no commit of the worktree, a directory that is not a git worktree, a `--lint-json` file that is not the lint's output (rows without a `state` among them), a missing argument, a `--queue` directory without `results/`; with `--x86-targets`, a file under `sgcl/` or `src/` it cannot read (the list is printed, the file named), a directory with neither `sgcl/` nor `src/`, or `--progress`, `--base`, `--lint-json` or `--queue` beside it; in a check, a header it cannot read |

### The x86 work list

`--x86-targets` prints every function of `sgcl/` and `src/` that stands under an x86 target, read by the same reader
and the same placement as the `SIMD:` check above, so the two cannot disagree: the work list of the Windows and Linux
machine, where these functions are built, run and measured. It reads the files of the tree `--worktree` names as they
stand (no diff, no git) and starts no compiler. Each line is `<file>:<line> <name> <spelling>`; a function declared
and defined under the same spelling is listed once, at its definition, and a declaration whose definition does not
carry the attribute is listed at the declaration. The functions under a spelling the tool cannot place follow, marked
so and not counted as x86, then every file the tool cannot read,
`<file> (not read: <reason>; its functions are missing from the list)`; the last line gives the count, per spelling, and the files not read. It exits 0 when it read
every file, 2 when a file could not be read (the list is then incomplete and says so), for a directory with neither
`sgcl/` nor `src/`, or beside `--progress`, `--base` or `--lint-json`. Over the tree the command is run in:

```sh
python3 -I tools/progress_check.py --x86-targets
```

Over the test's `x86` repository, which `python3 -I tests/tools/progress_check_test.py --keep /tmp/pc` leaves in
`/tmp/pc/x86`, `python3 -I tools/progress_check.py --x86-targets --worktree /tmp/pc/x86` gives:

```text
sgcl/core/detail/widget_impl.h:5 widget_decl_only_x86 SGCL_TARGET_X86_AES
src/core/widget_x86.cpp:4 widget_scan_avx2 SGCL_TARGET_X86_WIDE
src/core/widget_x86.cpp:8 widget_count_avx2 target("avx2,bmi2")
src/core/widget_x86.cpp:12 widget_sum_avx2 SGCL_TARGET_X86_WIDE
src/core/widget_x86.cpp:24 widget_local_ssse3 LOCAL_X86 (target("ssse3"))
src/core/widget_x86.cpp:27 widget_header_avx2 WIDGET_WIDE (target("avx2"))
src/core/widget_x86.cpp:37 widget_noinline_sse42 target("sse4.2")
src/core/widget_x86.cpp:43 widget_after_avx2 SGCL_TARGET_X86_WIDE
src/core/widget_x86.cpp:60 widget_dep_avx2 SGCL_TARGET_X86_WIDE
src/core/widget_x86.cpp:63 widget_vis_x86 SGCL_TARGET_X86_AES
src/core/widget_x86.cpp:19 widget_mix_aes target("aes") (a spelling the tool cannot place: not counted as x86)
src/core/widget_x86.cpp:34 widget_odd WIDGET_ODD (a target the tool cannot read) (a spelling the tool cannot place: not counted as x86)
src/core/widget_x86.cpp:49 widget_scan_both TEXT_TARGET (defined to different targets) (a spelling the tool cannot place: not counted as x86)
src/core/widget_x86.cpp:57 widget_scan_both2 TEXT_TARGET2 (defined to different targets) (a spelling the tool cannot place: not counted as x86)
progress_check: 10 functions under an x86 target in sgcl/ and src/ (LOCAL_X86 (target("ssse3")) 1, SGCL_TARGET_X86_AES 2, SGCL_TARGET_X86_WIDE 4, WIDGET_WIDE (target("avx2")) 1, target("avx2,bmi2") 1, target("sse4.2") 1); 4 under a spelling the tool cannot place
```

Over the whole tree it takes about 0.8 s (an Apple M2 Ultra under a load average of 3); on 2026-11-17 it listed 57
functions (`SGCL_TARGET_X86_AES` 35, `SGCL_TARGET_X86_WIDE` 17, `SGCL_TARGET_X86_SHA` 2,
`SGCL_TEXT_SSSE3 (target("ssse3"))` 2, the macro of `src/core/text_simd.cpp`, and `target("ssse3")` 1), none it could
not place and no file it could not read.

### The information findings of the lint

With `--lint-json BASE.json TIP.json`, two outputs of [the rules lint](rules_lint.md)'s `--json`, one over the base
and one over the tip, every finding of an information code of the lint that the tip has and the base has not must be
named by its `file:line` in the answer of its point of RULES section 12; a line range (`src/net/x.cpp:40-48`) names
every finding in it (DESIGN 1043). An information code is one the lint lists for the author to answer rather than
failing on it: a finding the reviewer weighs, such as a root field.

| Code | What it lists | Point |
|---|---|---|
| R1, U1, M1 | A root field; a `tracked_ptr` to an object still in its `unique_ptr`; a plain member that grows in a managed object | 12.9 |
| P1, T1 | A raw pointer or reference field to a managed type; a raw capture handed to a deferred call | 12.10 |
| H1 | A value type whose coroutine writes it | 12.8 |
| E1 | An explicit destructor call | 12.11 |
| S2, V5–V10 | The forms of the text and element parameters | 12.12 |

A code the table does not name — K2, H3, K3, K4, L1, E5, M2, P2, S4, V12, H4, H5, P4, K5, S5, R4, V13, X3, G3, G4,
W3, W5, T3, E7, W6, G6 and T4 today, and one the lint gains later — is answered in any of 12.8 to 12.12. Which codes are
information the tool learns from the lint's output, not from a list of its own: a code is one when a row of either
run has the state `info`, which the lint writes for an unmarked finding of an information code. A new finding of such
a code is asked in every state, a marked one too. A gate code is never asked: the merge's gate on the rules lint
decides it. A finding is matched between the two runs by its code, its file and its details (the field and its type),
not by its line, so a field that moved because lines were added above it is not new. A finding left unnamed is a line
`progress_check: SELF-CHECK 12.<n>: the new <code> finding <file>:<line> (<details>) is not named`, with
`SELF-CHECK 12.8-12.12` for a code outside the table. A lint output whose rows lack `state` is refused with status 2.

G2, a gate code, is asked too, in 12.3 (DESIGN 1461): a new row of it in any state, a marked or baselined one too,
refutes `n/a` there (`progress_check: SELF-CHECK 12.3: line <n>: n/a, but the rules lint has <k> new G2 rows …`), and
an answer that names some must name each (`the new G2 finding <file>:<line> (<details>) is not named`).

```sh
python3 tools/rules_lint.py --json /tmp/tip.json
python3 -I tools/progress_check.py --progress .agent/handoff/progress/progress-check.txt \
    --base "$(git merge-base conservative-stack HEAD)" --lint-json /tmp/base.json /tmp/tip.json
```

`/tmp/base.json` comes from the same run over the base's tree. A complete file whose answer of 12.12 names only
`sgcl/core/widget.h:5`, held to a tip that adds a V8 finding at `sgcl/core/widget.h:11` and one of a code the table
does not name at `src/core/widget.cpp:40`, gives:

```text
progress_check: SELF-CHECK 12.12: the new V8 finding sgcl/core/widget.h:11 (sgcl::widget::sum : const vector<int>&) is not named
progress_check: SELF-CHECK 12.8-12.12: the new Q7 finding src/core/widget.cpp:40 (sgcl::detail::Widget::later) is not named
progress_check: 2 findings, 6 files in the diff against 38f8425d1, 0.11 s; the build service's requests not checked (no --queue); the drop table's cover not checked (no tools/drop_unclosed.py in the worktree); shared_exports owed by sgcl/core/widget.h and 3 more (its request not held: no --queue)
```

## How a finding is answered

A finding is answered in the progress file, never marked: the missing form is written, or the malformed one
completed. A point of section 12 that does not apply is answered `n/a: <reason>`, and a change that touches no hot
path writes `AB: none: <why>`; both are read by the reviewer like any other answer. There is no baseline: each
package's file is checked whole.

## What it does not cover

- Whether an answer is true: a figure, a test that is said to fail on the old code, a `file:line` that is said to
  hold a check. It proves that the author answered and where, and the reviewer checks what the answer says. A request
  of the build service a line names is held to its answer with `--queue`; a line that names none is not, and a
  `FUZZ:` line's seconds and result are never held (the service runs no harness).
- Whether a measured line's figures came from the programs its request handed over: the request is held to have been
  built with `apple-release` and to have handed a program over (an `AB:` line's two sides), not that the author ran
  those copies, interleaved, at the load written, nor that the line's case is a case of that program. The preset is
  read by its name in the answer; what the name configures (Apple clang) is the presets file's, and a side A the
  service kept from an earlier measurement may have been built by an earlier compiler (the build service's page,
  "What it does not cover"). Without `--queue` the request's form alone is held.
- Whether a reason means something: three words that say nothing pass. Whether a std hash table's key comes from the
  input, and the width written beside a `memcpy`: the tool asks for an answer there, not for its truth. A hash table
  or byte call spelled through a macro or an alias of another file, and one in a raw string literal, are not seen.
- Whether every hot path the diff touches has its `AB:` line, and whether `AB: none:` is right: which path is hot is
  a judgement. The tool asks for `AB:` lines when the diff touches `sgcl/` or `src/`, not for one per path.
- Whether a SIMD measurement was fair, and the byte loops written without a target attribute (RULES section 6 asks
  for the A/B of a scan loop that stays scalar too).
- Whether `kept` agrees with the figures: a time and a rate read in opposite directions.
- Whether a figure written for a function under an x86 target was measured anywhere: the tool asks for `untested`
  only where a line writes no figure, and a line with figures for an x86 function is read like any line with figures.
- A target the tool does not see: a `[[gnu::target(…)]]` spelling on a function's line is not read (in a `#define`
  it leaves the name unplaced); a name that no `#define` of the files the tool reads defines (one defined in another
  source file than the one using it, by the build's `-D`, or in a header outside `sgcl/` and `src/`) is not known, so
  its functions are neither asked a line nor listed, and an untested line naming only them is refused; of two target
  attributes on one function's line the first is read; and a feature list the tool's two lists do not know leaves its
  function unplaced (listed apart, never passed as x86). The lists are those of the GCC and clang manuals for the x86
  and AArch64 `target` attribute; a feature the compilers gain later joins them when a function uses it.
- Which definition of a macro a build takes: the tool does not evaluate an `#if`, follow the order of the lines or
  an `#undef`, or know which headers a file includes. Every definition it reads counts (a header's for every file,
  whether the file includes it or not), so a name with definitions of two places, or with one it cannot resolve, is
  unplaced even where the build would take only the x86 one: such a function is measured, or its macro written as one
  of the forms above. A raw string literal holding a quote or a comment mark can hide the comments after it.
- A test name or a command is recognised by its form (a gtest name, a known tool or command with a figure), not
  looked up.
- The lines of `ab-pairs.md`, which RULES section 8 asks for beside the `AB:` lines.
- What the drop check itself does not see (its page's "What it does not cover"). The script reads only the headers
  under `sgcl/` and the table, so a diff touching neither cannot change its answer and is not checked. Whether a
  row's cases pass is the program `tests_drop`'s, run at the stage close.
- Whether an `ESCAPED:` line names the review that accepted the code and a change that would catch the next such
  defect: the tool reads its four parts, not what they say, and pairs the lines by count, not by the defect they name.
  Whether a defect lay in reviewed code it tells only by the commit of the `OLDCODE:` line, so a test shown failing
  on a commit of the branch where it could have been shown on the base asks no line.

## Its test

`tests/tools/progress_check_test.py`, the ctest `progress_check_test` (label `tools`), makes three scratch git
repositories — one with a commit, uncommitted changes and an untracked file, one where only a comment of a public
header changed, one where only a comment in `src/` changed and was not committed — and holds the tool to the
progress files of `tests/tools/progress_check/`: a complete file, one without 12.7, one with an `AB:` line without
peak memory, one with a `FIXES:` and no `OLDCODE:`, one without `COMPILE:` for a changed header, and `AB: none:` where
no hot path is touched. Then variants of the complete file, among them those of `ESCAPED:`: an `OLDCODE:` on the base
with its `ESCAPED:` line and without it, one on a commit of the branch without one, two on the base with one line, two
of which the second lies on the branch, each of the four parts left empty, and a line out of the form. Then the
`--lint-json` step over two lint outputs of the same directory: a new R1 and S2, a P1 named at another line, a V8
named under the wrong point, a code the table does not name, a gate code's new row that is never asked, every finding
named, and a run without `--lint-json`. Then (DESIGN 1461) a repository whose commit adds a hash table and three byte
calls to `src/` (one on a line of digit separators) beside the same names in comments, a literal and a test: its
complete file passes; `n/a` of 12.2 and of 12.13 refused, a call left unnamed, the separators' one too, a range, a true `n/a` beside them and on the first repository;
reasons of two words, one letter, punctuation, one word three times, three words and a figure; `AB: none:` and
`ASSERTED: none:` of one word; the review's sample with every answer `n/a: x`; G2's rows refused under `n/a`, named,
named at a wrong line, and not asked without `--lint-json`; and `--queue` over a scratch queue: an old-code run that
failed on the named test, on a pattern, not on the named test, one that passed, a build alone, a request with no
answer, another package's, a shortened id, a harness built, another harness, one not built, a `SELF-CHECK` request
that passed, one naming a check it failed, one naming none of its failed steps, one naming checks its request never
ran and one naming a check one of its two requests ran, a refused request, an old-code
test found in the log past the answer's list and one in neither, a test of a run ended at its cap that its filter
takes and one it does not, a run a signal ended (package 1540: the test it ended in, by its name and by a pattern,
and one that failed before it pass; one that passed before it, one that never started, alone and beside the ended
one, a signal in static initialisation and one after the last test, one after the last test whose end line is glued to
the test's output (fix round 1), and a log written with `--gtest_brief=1` are findings), a harness named by its path, a run without `--queue`, and a detached worktree named by its
progress file. Then `untested` against a repository whose commit adds functions under
`SGCL_TARGET_X86_WIDE`, under a literal `target("avx2,bmi2")`, declared and defined under one macro, declared alone,
under `SGCL_TARGET_ARM64_CRYPTO` and under `target("aes")`: a file with untested x86 lines beside measured ones passes,
and each refused form gives its finding (untested on the arm64 function alone and beside an x86 one, on the unplaced
one, in one form alone either way, `kept scalar`, `std untested` beside figures, a line naming no function of the
diff, untested for the function of a macro whose target is no literal, a note holding the word `scalar`, a line
missing for the function of the file's own macro, untested under a macro one file defines per architecture in an
`#if` pair, in both orders); `--x86-targets` over that repository (macros of the source and of
the header, a helper macro and a literal helper with `always_inline` not listed, `noinline, target(…)`, an attribute
after the declarator, the two macros of an `#if` pair apart, a function after `[[deprecated("x")]]` and one declared
and defined after `__attribute__((visibility("default")))`, each named and listed once), over one with arm64 targets alone, and over one with a lambda's attribute and a file of mode
000 (exit 2, the file named). Then a repository with a function under each way of the macro table above: a file whose
untested lines name the functions of the macros every definition of which is x86 (a `cpu.h` macro, a chain of two, a
target beside `inline`, a definition continued over lines, a helper and a target) passes; untested is refused for each
of the seventeen others, and for the arm64 helper-and-target pair as arm64; that pair's function and the continued
macro's ask one line each; an untested line for a function under a name no `#define` defines names nothing; and
`--x86-targets` over it lists the five and the seventeen apart, and not the function whose attribute stands in a block
comment. Then the bad calls, a lint output without `state`, a `--queue` without `results/` and the three of
`--x86-targets` among them. Then the drop table's cover (DESIGN 1615), against a repository holding a stand-in of
`tools/drop_unclosed.py` with its command line and its lines (the real script's tables name the library's types,
stale in a scratch tree): a header given `close()` with no row (the finding), with its row (clean, asked by two
paths), a type that lost `close()` leaving its row stale, a header under `detail/` (asked, clean), a diff of `src/`
alone (not asked), a table deleted (the script's traceback, a finding) and a worktree without the script (not
checked). Then `SHARED_EXPORTS:` (DESIGN 1615 point 5) against the `answers` repository, whose commit changes the
code of `src/` and of a test: the line held to an answer that carried the worktree's files, the line missing, not in
its form, written as failed, and with `--queue` a request with no answer, another package's, one that ran no ctest
`shared_exports`, a refused one, one whose run failed, one that did not carry an owed file, one that carried another
blob of it, one naming no state, and an answer of the older form by its commit, on the tip and on the base; and,
against the `drop` repository, a `CMakeLists.txt` alone (owed) and changed comments of a public header and of a
source (not owed). Then the measured lines (DESIGN 1637), against the `answers` repository and the scratch queue: an
`AB:` and a `SIMD:` line naming a passed `apple-release` `--measure` request pass; each line without an id is a finding
with and without `--queue`, and so is a shortened id; a bare id passes, a package's name in the id is no field of the
line, a Go figure beside the sides asks no request; without `--queue` an unanswered id passes and the summary says so;
with it, a request with no answer, another package's, one of `agent-release`, one naming no preset, a refused one, a
reviewer's probe, one that handed nothing over and one that handed over a fuzz harness alone are findings on both
lines; a hand-over of one program, side A alone and the sides of two programs on the `AB:` line alone; side A alone
and the old code alone on the `SIMD:` line (fix round 1), the new code of an old-code pair passing there; two requests
pass where one holds both sides and are one finding where neither does. The fixtures' measured lines name a request
of their own, which no case with `--queue` reads. 204 cases in all. Every case compares the exact lines the tool
prints. `--tool PATH` runs
it with another copy of the tool, `--keep DIR` leaves the repositories in `DIR`.

```sh
python3 -I tests/tools/progress_check_test.py
```

## See also

- [The tools](README.md)
- [The rules lint](rules_lint.md)
