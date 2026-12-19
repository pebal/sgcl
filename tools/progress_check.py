#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The progress file's answers to RULES sections 8 and 12 (DESIGN 747), checked before the review.

An author's progress file (.agent/handoff/progress/<branch>.txt) is free text,
with these forms among it, one per line, anywhere in the file (a line may be
indented and may start with a bullet, `- ` or `* `):

  BASE: <commit>                         the base commit of the branch; the first line of the file
  SELF-CHECK 12.<n>: <where>             n = 1 ... 13: a file:line, a test name, a command with its
                                         figure, a form of this file (AB:, SIMD:, ...), or
                                         `n/a: <reason>`
  AB: <case> ... seat <request id>       base and new, a time, maxrss or peak, load, and the
                                         request of the build service whose programs were
                                         measured (DESIGN 1637); required when the diff touches
                                         sgcl/ or src/
  AB: none: <why no hot path is touched> in place of the AB: lines
  SIMD: <loop> scalar <t> simd <t> std <t> kept <scalar|simd> seat <request id>
                                         for every function the diff adds under
                                         __attribute__((target or SGCL_TARGET_ in sgcl/ or src/
                                         (std <t> may be `std none`: no std/libc equivalent), with
                                         the request of the build service it was measured in
  SIMD: <loop> scalar untested simd untested std <t|none|untested> kept simd
                                         for a function under an x86 target alone, which this
                                         machine neither builds nor runs (DESIGN 1444, 1445): every
                                         function of the diff the line names stands under
                                         SGCL_TARGET_X86_*, a literal target("...") of x86
                                         features, or a macro every #define of which the tool
                                         reads (the file's, any header's) spells so, and it
                                         names one at least; `untested` in one of
                                         scalar and simd alone, `kept scalar` on such a line, and
                                         `std untested` beside two figures are findings
  COMPILE: <header or program> before <figure> after <figure>
                                         when the diff touches a header under sgcl/
  FIXES: <what>                          a defect the package fixes ...
  OLDCODE: <test> on <commit>: FAIL (<command>)
                                         ... and its test failing on the old code, one per FIXES:
  ESCAPED: <defect> missed by <review or check> because <reason> -> <what was added>
                                         a defect fixed in code a review had accepted, traced to the
                                         method that missed it (DESIGN 1038): the four parts, none
                                         empty; one per OLDCODE: line whose commit is the base or an
                                         ancestor of it (`git merge-base --is-ancestor <commit>
                                         <base>`: the defect lay in merged code, which a review had
                                         accepted); an OLDCODE: on a commit of the branch after the
                                         base (a round's old code: the package's own defect) asks none
  FUZZ: <harness> <seconds> s <result>   for every harness (tests/**/fuzz/<name>_fuzz.cpp) the diff
                                         adds or changes; at least 60 s (RULES section 7). A harness
                                         whose changed lines are all include lines, each naming the
                                         same file as its old line in another spelling (quoted or
                                         relative before, from the root in angle brackets after: the
                                         same lead and trailing text, the old name resolved beside
                                         the harness first, then from the root), is not a changed
                                         harness and asks none (DESIGN 1026)
  ASSERTED: <filter> <result>            the changed tests once more in a build with assertions
                                         (agent-debug) when the diff touches the collector's model;
                                         required when the diff touches sgcl/ or src/ (DESIGN 768)
  ASSERTED: none: <why the diff touches no part of RULES section 3>
                                         in place of the ASSERTED: line
  DOCS FACTS:                            a heading with the facts under it; required when the diff
                                         touches a public header (under sgcl/, outside detail/) or a
                                         page under docs/

The diff is `git diff --name-status --no-renames <base>` in the worktree (the
commits of the branch and its uncommitted changes) plus its untracked files
(`git ls-files --others --exclude-standard`).

With --lint-json BASE.json TIP.json (two outputs of `tools/rules_lint.py
--json`, of the base and of the tip), every finding of an information code
that the tip has and the base does not must be named by its file:line (or a
range holding it) in the answer of its point of RULES section 12 (DESIGN 1043
item 7; R1 and P1 since DESIGN 1031's predecessor): R1, U1 and M1 in 12.9
(roots, unique_ptr and unmanaged members, 3.2-3.4), P1 and T1 in 12.10 (raw
pointers and captures, 3.5, 3.9), H1 in 12.8 (where a tracked word lives,
3.1), E1 in 12.11 (destruction, 3.7), S2 and V5-V10 in 12.12 (API types, the
text and element forms of section 4); an information code this table does not
name (one the lint gains later) in the answer of any of 12.8-12.12. Which codes
are information the lint's own output says: a code is one when a row of
either run has the state `info` (the lint writes it for an information code's
unmarked finding, as its --changed run prints such a finding as a note); a
new row of that code is asked for in every state, a marked one too. A gate
code (states NEW, baselined, marked) is never asked: the merge's rules lint
gate decides it. A finding is matched between the two runs by its code, file
and details (the field and its type), not by its line, so lines moved by an
edit above it do not make it new. Without --lint-json nothing of the lint is
checked, and the summary line says so. A new row of G2 (a recursion of a
parser, decoder or writer, a gate code) is asked for in 12.3 in every state:
`n/a` there is a finding naming the rows, an answer that does not name a row
by its file:line one per row (DESIGN 1461).

What the diff answers by itself (DESIGN 1461): an added line of sgcl/ or src/
whose code (comments and literals left out) names unordered_<x> or std::hash
makes `n/a` no answer to 12.2, and one naming memcpy, memset or memmove makes
`n/a` no answer to 12.13, whose answer then names each such line by its
file:line (its fixed width beside it, which the tool does not read). The
reason of an `n/a:`, an `AB: none:` and an `ASSERTED: none:` names
something: three words at least, a word holding a letter or a digit, not
one word over again; else it is a finding. 12.7's `n/a` and `AB: none` are
not refused for what the diff holds: whether a hot path is touched is the
reviewer's.

The drop table's cover (DESIGN 1615 point 1 (f)): when the diff touches a
header under sgcl/ (detail/ too: a public class takes close() from a detail
base), a file under tests/drop/ or tools/drop_unclosed.py, the tool runs the
worktree's own `tools/drop_unclosed.py --check` (it reads the public headers
and tests/drop/table.cpp, starts no compiler; 3.4 s on the tree of 2026-12-01)
and every line it prints for a listed type with no row, a stale row, two rows
of one kind or a stale entry is a finding of the form DROP, as is a run that
does not end in its 300 s or ends neither 0 nor 1. Nothing of the progress
file answers it: the table is mended, never explained. A worktree without
tools/drop_unclosed.py is not checked, and the summary line says which of the
three it was (checked, not asked, no tool).

With --queue DIR (the build service's queue, docs/tools/build_seat.md), a
request the OLDCODE:, FUZZ: or SELF-CHECK lines name by its whole id
(`<20 digits>-<package>-<pid>`; a shortened one names none) is held to its
stored answer, DIR/results/<id>.json: it is there, it is the package's (the
worktree's branch; the progress file's name where the worktree is detached),
it ran (not refused or withdrawn), and it says what the line says: an
OLDCODE: line's request that ran the old code (`--old-code`) shows the run
failing and every test the line names among the tests its log prints as
failed (the answer's own list holds its first lines alone), a test of a run
ended at its cap passing where the run's filter takes it (the hung test
prints no `[  FAILED  ]` line; the old-code log names it on its last
`[ RUN      ]` line), and of a run a signal ended (exit -N, not at its cap) the
test its log's last `[ RUN      ]` line names with no end after it (an end
read anywhere in a line, a closing line of gtest's ending it too), no
other: a test that never started there is not proven, a signal outside any
test proves nothing, a log written with --gtest_brief=1 (no such line) is
read as before (package 1540); a request that ran no old code (a build alone) not read
further; a FUZZ: line's request built that harness (the seat builds harnesses
and runs none, so the seconds and the result are not held); a SELF-CHECK
answer's requests ran and passed each check of the service the answer
names (rules_lint, coro_stack_spill, include_cleaner), their other steps not
read: which of them the answer claims is free text. Lines that name no
request are read as without --queue, whose summary line says the requests
were not checked.

The measurements (DESIGN 1637): every figure of time or memory comes from an
apple-release build of the build service. An AB: line with figures (not `AB:
none:`) and a SIMD: line whose scalar and simd carry figures name the request
whose programs they measured by its whole id, `seat <id>` (the word `seat`
optional, the id read where it stands); a line that names none is a finding
with or without --queue. The library's sides need it: an AB: line's base and
new, a SIMD: line's scalar and simd; a figure of Go or of a C library beside
them (a program the service does not build) asks no request of its own, and an
untested SIMD: line none. With --queue each request such a line names is held
to its answer: there, the package's, not refused or withdrawn, built with the
preset apple-release (another preset, or none named, is a finding naming it),
not a reviewer's probe, and one that handed a program over (not a fuzz
harness's copy); a SIMD: line's request one of the package's composition
(B_<program>, new_<program>, a --hand or --probe program; side A, the tip, and
old_<program>, the old code, hold none of the function it measures); an AB:
line's requests hand over the two sides of one program, A_<program> and
B_<program> (a --measure request).

  tools/progress_check.py --progress FILE --base COMMIT [--worktree DIR]
  tools/progress_check.py --progress FILE --base COMMIT --lint-json BASE.json TIP.json [--queue DIR]
  tools/progress_check.py --x86-targets [--worktree DIR]

--x86-targets prints, with the reader that finds the diff's target functions,
every function of sgcl/ and src/ of the tree as it stands (no git) under an
x86 target: `<file>:<line> <name> <macro or target("<features>")>`, a function
declared and defined under one spelling once (by its definition), then those
under a spelling the tool cannot place, and the count on the last line; the
work list of the machine that builds and runs x86-64. A file it cannot read is
named after the list, and the run exits 2 (the list is incomplete); else 0;
2 also for a directory with neither sgcl/ nor src/.

A macro is placed through every #define of its name the tool reads (the
file's own and every header's of sgcl/ and src/, comments blanked,
continuation lines joined), each body resolved: an attribute by its
features, another name through its own definitions, in turn (DESIGN 1445,
fix round 3). It is x86 only when every definition is an x86 target or
helper, at least one a target; a definition of another place, an empty or
plain one, one naming a name no definition defines, a function-like one, a
default under `#ifndef NAME`, a [[...target...]] and a name defined through
itself leave it unplaced: never passed as x86, listed apart. The lines of a
preprocessor directive declare no function.

Each finding is printed as `progress_check: <form>: <what is missing>`; the
last line gives the count, the diff's size and the time. Exit status: 0
clean, 1 a finding, 2 a bad call (a file that cannot be read, a commit that
does not resolve, a directory that is not a git worktree, a JSON that is not
rules_lint's). What it proves is the presence and the form of an answer,
never that a figure is true or that every hot path was measured: that is the
reviewer's. Not wired into the build; its own test is the ctest
progress_check_test.
"""

import argparse
import collections
import fnmatch
import json
import os
import re
import signal
import subprocess
import sys
import time

POINTS = range(1, 14)
DROP_TOOL = 'tools/drop_unclosed.py'
DROP_CAP = 300            # seconds; the check takes 3.4 s over the tree (2026-12-01)

# a file reference with its line: path.ext:N or path.ext:N-M
FILE_LINE = re.compile(r'(?<![\w/.-])((?:[\w.+-]+/)*[\w.+-]+\.(?:h|hpp|hxx|cpp|cxx|cc|c|mm|m|py|sh|md|txt|cmake'
                       r'|go|json|ts|swift|s|S)):(\d+)(?:-(\d+))?\b')
# a gtest name (Suite_Tests.Name, Suite.Name in CamelCase, a pattern with *) or a Python test file
TEST_NAME = re.compile(r'\b[A-Za-z][A-Za-z0-9]*_Tests?\.[A-Za-z_*][\w*]*|\b[A-Z][a-z][A-Za-z0-9]*\.[A-Z*][\w*]*'
                       r'|\b[\w/.-]*_test\.py\b')
COMMAND = re.compile(r'`[^`]*[ /][^`]*`'
                     r'|(?<![\w-])(?:python3|git|grep|rg|ctest|cmake|nm|otool|sh|bash|ninja|make|clang\+\+|g\+\+(?:-\d+)?'
                     r'|xctrace|hyperfine|env -i|time -l|tools/[\w./-]+|tests_\w+|build-[\w-]+/\S+|--gtest_filter\S*'
                     r'|lint_handles|lint_std_hash|lint_sim|lint_shared_ptr|lint_docs|rules_lint|gcc_check'
                     r'|header_budget|run_blocks|layout_asserts|inline_audit|move_bodies|shared_exports'
                     r'|progress_check)(?![\w-])')
# a figure: a number standing on its own (not inside a name, a path or a commit), with an optional short unit
FIGURE = re.compile(r'(?<![\w.+/-])\d+(?:[.,]\d+)?(?:%|[A-Za-zµ]{1,3})?(?![\w])')
FORM_REF = re.compile(r'\b(AB|SIMD|COMPILE|OLDCODE|ESCAPED|FUZZ|SHARED_EXPORTS):|\bDOCS FACTS\b')
TIME = re.compile(r'\d(?:[.,]\d+)?\s*(?:ns|us|µs|ms|s|min)(?![\w])|(?<![\w])(?:ns|us|µs|ms|s)/\w+|\w/s(?![\w])')
# the figure of maxrss or peak itself: the window up to it stops at the word load, whose figure is not the peak's
PEAK = re.compile(r'\b(?:maxrss|peak)\b(?:(?!\bload\b)[^0-9\n]){0,24}\d')
LOAD = re.compile(r'\bload\b\s*[=:]?\s*\d')

LINE_FORMS = (
    ('BASE', re.compile(r'BASE:\s*(?P<commit>.*)$')),
    ('SELF-CHECK', re.compile(r'SELF-CHECK\s+12\.(?P<n>\d+)\s*:\s*(?P<answer>.*)$')),
    ('AB', re.compile(r'AB:\s*(?P<rest>.*)$')),
    ('SIMD', re.compile(r'SIMD:\s*(?P<rest>.*)$')),
    ('COMPILE', re.compile(r'COMPILE:\s*(?P<rest>.*)$')),
    ('FIXES', re.compile(r'FIXES:\s*(?P<rest>.*)$')),
    ('OLDCODE', re.compile(r'OLDCODE:\s*(?P<rest>.*)$')),
    ('ESCAPED', re.compile(r'ESCAPED:\s*(?P<rest>.*)$')),
    ('FUZZ', re.compile(r'FUZZ:\s*(?P<rest>.*)$')),
    ('SHARED_EXPORTS', re.compile(r'SHARED_EXPORTS:\s*(?P<rest>.*)$')),
    ('ASSERTED', re.compile(r'ASSERTED:\s*(?P<rest>.*)$')),
    ('DOCS FACTS', re.compile(r'DOCS FACTS(?:\s*\([^)]*\))?:\s*(?P<rest>.*)$')),
)
SIMD_FORM = re.compile(r'(?P<loop>\S.*?)\s+scalar\s+(?P<scalar>.+?)\s+simd\s+(?P<simd>.+?)\s+std\s+(?P<std>.+?)'
                       r'\s+kept\s+(?P<kept>\S+)\s*$')
# the untested form read by its own anchor, so that a note of the loop may hold the word `scalar` (DESIGN 1445)
UNTESTED_FORM = re.compile(r'(?P<loop>\S.*?)\s+scalar\s+(?P<scalar>untested)\s+simd\s+(?P<simd>untested)\s+std\s+'
                           r'(?P<std>.+?)\s+kept\s+(?P<kept>\S+)\s*$')
COMPILE_FORM = re.compile(r'(?P<what>\S.*?)\s+before\s+(?P<before>.+?)\s+after\s+(?P<after>.+?)\s*$')
OLDCODE_FORM = re.compile(r'(?P<test>\S.*?)\s+on\s+(?P<commit>\S+?):\s*FAIL\s*\((?P<command>.*\S.*)\)\s*$')
# the four parts of an ESCAPED: line, each checked not empty: a part left out leaves its group empty
ESCAPED_FORM = re.compile(r'(?P<defect>.*?)\s*\bmissed by\b(?P<by>.*?)\bbecause\b(?P<reason>.*?)->(?P<added>.*)$')
ESCAPED_PARTS = (('defect', 'the defect'), ('by', 'the review or check that missed it'),
                 ('reason', 'why it missed it'), ('added', 'what was added'))
ESCAPED_SHAPE = '`ESCAPED: <defect> missed by <review or check> because <reason> -> <what was added>`'
FUZZ_FORM = re.compile(r'(?P<harness>\S+)\s+(?P<seconds>\d+(?:\.\d+)?)\s*s\s+(?P<result>\S.*?)\s*$')
FUZZ_SECONDS = 60
# SHARED_EXPORTS: <request id> passed (DESIGN 1615 point 5): the build service's run of the ctest shared_exports
SHARED_EXPORTS_FORM = re.compile(r'(?P<request>\d{20}-(?=[\w.-]*[A-Za-z])[\w.-]+-\d+)\s+(?P<result>\S.*?)\s*$')
EXPORTS_ENTRY = 'shared_exports'
EXPORTS_TOOL = 'tools/shared_exports.py'
CXX_SOURCES = ('.c', '.cc', '.cpp', '.cxx', '.m', '.mm')   # with HEADER_EXTENSIONS: a C or C++ file
# a reason that names something (RULES 12: "a line that names nothing" is a finding; DESIGN 1461): three words at
# least, not one word over again; a word holds a letter or a digit
REASON_WORD = re.compile(r"[^\W_]+(?:['\u2019][^\W_]+)*")
REASON_WORDS = 3
# what a diff adds that answers a point of RULES 12 by itself (DESIGN 1461): a std hash table or std::hash (12.2),
# a libc byte call (12.13), in the code of an added line of sgcl/ or src/ (comments and literals left out)
UNORDERED = re.compile(r'\bunordered_\w+|\bstd\s*::\s*hash\b')
BYTE_CALL = re.compile(r'(?<![\w])(?:__builtin_)?mem(?:cpy|set|move)\b')
# a ' after a letter, digit or _ is a digit separator (1'000), unless the word before it is a character literal's
# prefix (u8, u, U, L): DESIGN 1461 fix round 1, as lint_rules_grep's blanking reads it (DESIGN 900)
CODE_NOISE = re.compile(r'"(?:\\.|[^"\\\n])*"|(?:(?<![\w\'])|(?<![\w\'])(?:u8|u|U|L))\'(?:\\.|[^\'\\\n])*\''
                        r'|//.*$|/\*.*?(?:\*/|$)')
SHOWN = 5   # the lines a finding names before it counts the rest
# the build service's checks (tools/build_seat.py's CHECKS, build_request.py --check): one a SELF-CHECK answer names
# was run, and passed, by a request the answer names
SEAT_CHECKS = ('rules_lint', 'coro_stack_spill', 'include_cleaner')
# a request of the build service named in a line: <20-digit time>-<package>-<pid> (tools/build_request.py's make_id);
# a shortened one (`0179...-...-2993`) names none
REQUEST = re.compile(r'(?<![\w.-])(\d{20}-(?=[\w.-]*[A-Za-z])[\w.-]+-\d+)(?![\w-])')
# a measured line's request (DESIGN 1637): an AB: line and a SIMD: line with figures name the request of the build
# service whose programs they measured, `seat <id>`; the id is read where it stands, the word `seat` before it
# optional, and taken out of the line before its fields are read (a package's name in it is no `new` or `load`), as
# is the word after `seat` that is no whole id (a shortened one names none, and leaves the line's form as it is)
SEAT_ID = re.compile(r'(?<![\w.-])seat\s+\S+|(?<![\w.-])\d{20}-(?=[\w.-]*[A-Za-z])[\w.-]+-\d+(?![\w-])')
# every figure of time or memory comes from an apple-release build of the seat (DESIGN 1637)
MEASURE_PRESET = 'apple-release'
NO_SEAT = ('names no request of the build service (`seat <id>`: the whole id of the %s request whose programs it '
           'measured)' % MEASURE_PRESET)

# a target attribute: `target(` anywhere in a GNU attribute list (`__attribute__((noinline, target("avx2")))` too;
# never `target_clones`), or a name SGCL_TARGET_*; a list that holds `always_inline` is a helper's, no target
TARGET = re.compile(r'__attribute__\s*\(\((?:[^;{}()]|\([^;{}()]*\))*?\btarget\s*\(|\bSGCL_TARGET_\w+')
ATTRIBUTE_LIST = re.compile(r'__attribute__\s*\(\((?P<list>(?:[^;{}()]|\([^;{}()]*\))*)\)\)')
UNTESTED = 'untested'
# the features of a literal target("...") (the x86 and the AArch64 function attributes of GCC and clang): a plain name
# of x86's list, never one of AArch64's; AArch64 writes its features with a `+`
X86_FEATURES = frozenset((
    'abm adx aes amx-bf16 amx-complex amx-fp16 amx-int8 amx-tile avx avx2 avx512bf16 avx512bitalg avx512bw avx512cd '
    'avx512dq avx512f avx512fp16 avx512ifma avx512vbmi avx512vbmi2 avx512vl avx512vnni avx512vp2intersect '
    'avx512vpopcntdq avxifma avxneconvert avxvnni avxvnniint16 avxvnniint8 bmi bmi2 cldemote clflushopt clwb clzero '
    'cmpccxadd crc32 cx16 enqcmd f16c fma fma4 fsgsbase fxsr gfni hreset invpcid kl lwp lzcnt mmx movbe movdir64b '
    'movdiri mwaitx pclmul pconfig pku popcnt prefetchi prfchw ptwrite raoint rdpid rdpru rdrnd rdseed rtm sahf '
    'serialize sgx sha sha512 shstk sm3 sm4 sse sse2 sse3 sse4 sse4.1 sse4.2 sse4a ssse3 tbm tsxldtrk uintr vaes '
    'vpclmulqdq waitpkg wbnoinvd widekl x87 xop xsave xsavec xsaveopt xsaves').split())
ARM64_FEATURES = frozenset((
    'aes bf16 bti crc crypto dit dotprod f32mm f64mm fcma flagm fp fp16 fp16fml frintts fullfp16 i8mm jscvt ls64 lse '
    'memtag mops mte neon pauth predres rand rcpc rcpc2 rdm rng sb sha2 sha3 simd sm4 sme ssbs sve sve2 sve2-aes '
    'sve2-bitperm sve2-sha3 sve2-sm4 tme').split())
X86_ARCH = re.compile(r'(?:x86-64(?:-v[234])?|i[3-6]86|pentium\w*|core\w*|nehalem|westmere|sandybridge|ivybridge'
                      r'|haswell|broadwell|skylake\w*|cannonlake|icelake\w*|cascadelake|cooperlake|tigerlake'
                      r'|sapphirerapids|alderlake|raptorlake|meteorlake|graniterapids\w*|emeraldrapids|arrowlake\w*'
                      r'|lunarlake|pantherlake|sierraforest|grandridge|clearwaterforest|atom|bonnell|silvermont'
                      r'|goldmont\w*|tremont|knl|knm|k8\w*|amdfam10|barcelona|btver[12]|bdver[1-4]|znver[1-5]'
                      r'|opteron\w*|athlon\w*)$')
LITERAL_TARGET = re.compile(r'\btarget\s*\(\s*"(?P<features>[^"]*)"\s*\)')
# the comments and literals of C++ text: a comment is blanked (its newlines kept), a literal kept as it is
LEXEME = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?(?:\*/|\Z)', re.S)
# a preprocessor directive (continuation lines joined); a #define's head: an object-like or a function-like name
DIRECTIVE = re.compile(r'^[ \t]*#[ \t]*(?P<word>[A-Za-z_]\w*)(?P<rest>.*)$', re.S)
DEFINE_HEAD = re.compile(r'(?P<name>[A-Za-z_]\w*)(?P<params>\([^)]*\))?(?:\s+(?P<body>.*?))?\s*$', re.S)
DEFINE_WORD = re.compile(r'#[ \t]*define\b')
NOT_DEFINED = re.compile(r'!\s*defined\s*(?:\(\s*(?P<a>\w+)\s*\)|(?P<b>\w+))\s*$')
# a #define body that may spell a target, directly or through the names it holds (the seeds of the macros the
# reader resolves)
SEED = re.compile(r'target|SGCL_TARGET_|SGCL_INLINE_(?:X86|ARM64)_')
IDENT = re.compile(r'(?<![\w])[A-Za-z_]\w*')
# the words of a #define body that name no macro (keywords and specifiers beside an attribute)
CPP_WORDS = frozenset((
    'alignas alignof asm auto bool char class const consteval constexpr constinit decltype default double enum '
    'explicit extern false final float friend inline int long mutable noexcept nullptr operator override private '
    'protected public register restrict short signed static struct template this thread_local true typename union '
    'unsigned virtual void volatile wchar_t __inline __inline__ __forceinline __restrict __restrict__ defined').split())
HEADER_EXTENSIONS = ('.h', '.hh', '.hpp', '.hxx', '.inc', '.inl', '.ipp')
HARNESS = re.compile(r'^tests/(?:.+/)?fuzz/(?P<name>[^/]+_fuzz)\.cpp$')
KEYWORDS = {'if', 'for', 'while', 'switch', 'return', 'sizeof', 'alignof', 'alignas', 'decltype', 'noexcept',
            'static_assert', 'requires', 'operator', 'target', 'throw', 'catch', 'new', 'delete'}

Line = collections.namedtuple('Line', 'number form match text')


class BadCall(Exception):
    pass


def git(worktree, *args):
    r = subprocess.run(['git', '-c', 'core.quotepath=off', '-C', worktree] + list(args), capture_output=True,
                       text=True, errors='replace')
    return r.returncode, r.stdout, r.stderr


INCLUDE_LINE = re.compile(r'^(?P<lead>\ufeff?[ \t]*#[ \t]*include[ \t]*)(?:"(?P<q>[^"\n]*)"|<(?P<a>[^>\n]*)>)'
                          r'(?P<rest>[^\n]*)$')


def included_file(worktree, rel, line):
    """(lead, the file of the tree the include line names, the rest of the line), or None: a quoted name beside the
    including file first, then from the root, as the compiler finds it; an angled one from the root"""
    m = INCLUDE_LINE.match(line)
    if not m:
        return None
    if m.group('a') is not None:
        name = os.path.normpath(m.group('a')).replace(os.sep, '/')
    else:
        name = os.path.normpath(os.path.join(os.path.dirname(rel), m.group('q'))).replace(os.sep, '/')
        if name.startswith('../') or not os.path.isfile(os.path.join(worktree, name)):
            name = os.path.normpath(m.group('q')).replace(os.sep, '/')
    return m.group('lead'), name, m.group('rest')


def spelling_only(worktree, base, rel):
    """Whether a file of the diff changed only the spelling of its include lines (DESIGN 1026): the same count of
    lines, and every line that differs an include line naming the same file as its old line, with the same lead and
    the same rest"""
    rc, old, _ = git(worktree, 'show', '%s:%s' % (base, rel))
    if rc != 0:
        return False
    try:
        with open(os.path.join(worktree, rel), encoding='utf-8', errors='replace') as f:
            new = f.read()
    except OSError:
        return False
    a, b = old.split('\n'), new.split('\n')
    if len(a) != len(b) or a == b:
        return False
    for x, y in zip(a, b):
        if x == y:
            continue
        ix, iy = included_file(worktree, rel, x), included_file(worktree, rel, y)
        if ix is None or iy is None or ix != iy:
            return False
    return True


def resolve(worktree, commit):
    rc, out, _ = git(worktree, 'rev-parse', '--verify', '--quiet', commit + '^{commit}')
    return out.strip() if rc == 0 and out.strip() else None


def read_forms(text):
    """Every line of the file that is one of the forms, as Line(number, form, match, text)."""
    found = []
    for number, raw in enumerate(text.splitlines(), 1):
        body = re.sub(r'^\s*(?:[-*]\s+)?', '', raw)
        for form, rx in LINE_FORMS:
            m = rx.match(body)
            if m:
                found.append(Line(number, form, m, body))
                break
    return found


def names_something(answer, present_forms):
    """Whether an answer of 12.n says where: a file:line, a test name, a command with a figure, a form of the
    file that is there, or n/a with its reason. The empty string when it does, else why not."""
    a = answer.strip()
    if re.match(r'n/a\b', a, re.I):
        m = re.match(r'n/a\s*:\s*(\S.*)$', a, re.I)
        if not m:
            return 'n/a without a reason (`n/a: <reason>`)'
        empty = empty_reason(m.group(1))
        return 'n/a whose reason names nothing (%s)' % empty if empty else ''
    if FILE_LINE.search(a) or TEST_NAME.search(a):
        return ''
    if COMMAND.search(a) and FIGURE.search(COMMAND.sub(' ', a)):
        return ''
    for m in FORM_REF.finditer(a):
        if (m.group(1) or 'DOCS FACTS') in present_forms:
            return ''
    if not a:
        return 'an empty answer'
    if COMMAND.search(a):
        return 'a command without its figure'
    return 'names nothing (no file:line, test name, command with its figure, form of this file or n/a: reason)'


def empty_reason(reason):
    """Why the reason of an `n/a:` or a `none:` names nothing, or the empty string (DESIGN 1461): fewer than three
    words, or one word over again; punctuation alone has no word"""
    words = [w.lower() for w in REASON_WORD.findall(reason)]
    if len(words) < REASON_WORDS:
        return 'fewer than %d words' % REASON_WORDS
    if len(set(words)) == 1:
        return 'one word over again'
    return ''


def added_code(sides, rx):
    """[(path, line)] of the lines the diff adds to sgcl/ or src/ whose code (comments and literals left out) holds
    rx: what the diff itself answers"""
    found = []
    for path in sorted(sides):
        if not (path.startswith('sgcl/') or path.startswith('src/')):
            continue
        for number, text, added in sides[path]:
            if added and not text.lstrip().startswith('*') and rx.search(CODE_NOISE.sub(' ', text)):
                found.append((path, number))
    return found


def shown(places):
    """The first SHOWN places as file:line, and the count of the rest."""
    text = ', '.join('%s:%d' % p for p in places[:SHOWN])
    return text + (' and %d more' % (len(places) - SHOWN) if len(places) > SHOWN else '')


def shown_names(names):
    """The first SHOWN names, and the count of the rest; `none` for none."""
    if not names:
        return 'none'
    return ', '.join(names[:SHOWN]) + (' and %d more' % (len(names) - SHOWN) if len(names) > SHOWN else '')


def named_refs(lines):
    """[(file, first line, last line)] of the file:line references of SELF-CHECK lines."""
    refs = []
    for ln in lines:
        for m in FILE_LINE.finditer(ln.match.group('answer')):
            lo = int(m.group(2))
            refs.append((m.group(1), lo, int(m.group(3)) if m.group(3) else lo))
    return refs


def is_named(path, number, refs):
    return any((path == p or path.endswith('/' + p)) and lo <= number <= hi for p, lo, hi in refs)


def read_answer(queue, rid):
    """The stored answer of a request of the build service, or None."""
    try:
        with open(os.path.join(queue, 'results', rid + '.json'), encoding='utf-8') as f:
            answer = json.load(f)
    except (OSError, ValueError):
        return None
    return answer if isinstance(answer, dict) else None


def gtest_names(text):
    """The tests of an OLDCODE: line's test part: names and patterns, split at commas and spaces."""
    return [t for t in re.split(r'[\s,]+', text) if TEST_NAME.fullmatch(t)]


# gtest's lines about one test: the start at a line's start; the end (passed, failed, skipped) anywhere in a line,
# since gtest writes it straight after the test's own output when that output ends without a newline (fix round 1, D1)
GTEST_RUN = re.compile(r'^\[ RUN +\] (\S+?)(?:,| \(|$)')
GTEST_END = re.compile(r'\[ *(?:OK|FAILED|SKIPPED) *\] (\S+?)(?:,| \(|$)')
# gtest's closing lines, written when no test runs: a suite's end, the global tear-down, the totals
GTEST_CLOSING = re.compile(r'^\[(?:-{10}|={10}|  PASSED  )\]')


def signal_name(number):
    try:
        return '%s (signal %d)' % (signal.Signals(number).name, number)
    except ValueError:
        return 'signal %d' % number


def old_code_run(step):
    """(failed tests, timed out, filters, signalled) of an old-code step: the tests its log prints `[  FAILED  ]`
    for (the answer's `failing` holds the first lines alone), whether the run was ended at its cap, the
    --gtest_filter patterns of its commands, and, for a program a signal ended (the answer's exit -N, the run not
    ended at its cap; package 1540), None or {'signal': N, 'brief': whether the log was written with
    --gtest_brief=1, which prints no `[ RUN      ]` line, 'running': the test started and not finished when the
    program ended or None, 'started': every test started, 'last': the last test that ended}. Without a readable log,
    the answer's own lines."""
    lines = [f for f in step.get('failing') or [] if isinstance(f, str)]
    read = False
    try:
        with open(step.get('log') or '', encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
            read = True
    except (OSError, ValueError):
        pass
    failed = [re.sub(r'\s*\(\d+ ms\)\s*$', '', ln.split(']', 1)[1]).strip()
              for ln in lines if ln.startswith('[  FAILED  ]') and ']' in ln]
    failed = [f for f in failed if TEST_NAME.fullmatch(f)]
    timed = bool(step.get('timed_out')) or any('TIMEOUT' in ln for ln in lines if ln.startswith('build_seat:'))
    filters = [p for ln in lines if ln.startswith('$ ')
               for m in re.finditer(r'--gtest_filter=(\S+)', ln) for p in m.group(1).split('-', 1)[0].split(':') if p]
    code = step.get('exit')
    signalled = None
    if read and isinstance(code, int) and not isinstance(code, bool) and code < 0 and not timed:
        running, started, last = None, [], None
        for ln in lines:
            m = GTEST_RUN.match(ln)
            if m:
                running = m.group(1)
                started.append(running)
                continue
            if running and any(e.group(1) == running for e in GTEST_END.finditer(ln)):
                running, last = None, running
            elif running and GTEST_CLOSING.match(ln):
                running, last = None, running
        brief = any(ln.startswith('$ ') and re.search(r'--gtest_brief=1(?!\S)', ln) for ln in lines)
        signalled = {'signal': -code, 'brief': brief, 'running': None if brief else running, 'started': started,
                     'last': last}
    return failed, timed, filters, signalled


def signal_words(s):
    """Where the program a signal ended was, in words: in a test, outside any test, or unknown (a brief log)."""
    ended = 'the program ended by %s' % signal_name(s['signal'])
    if s['brief']:
        return ended + ' and its log, written with --gtest_brief=1, names no test that was running'
    if s['running']:
        return '%s in %s' % (ended, s['running'])
    if not s['started']:
        return ended + ' outside any test, before the first one started'
    return ended + ' outside any test, after the last one ended'


def held_requests(lines, queue, branch):
    """The findings of the requests the lines name (DESIGN 1461): each answered in the queue, the package's own, and
    saying what its line says. An OLDCODE: line's request that ran the old code failed there on every test the line
    names (a test of a run ended at its cap, which may be the one that hung, passes where the run's filter takes
    it); a FUZZ: line's request built that harness; a SELF-CHECK answer's request passed every check (rules_lint,
    include_cleaner, ...) the answer names. A request refused or withdrawn ran nothing. A line that names no
    request is read as before; a shortened id names none."""
    findings = []
    for ln in lines:
        text = ln.match.group('answer') if ln.form == 'SELF-CHECK' else ln.match.group('rest')
        form = 'SELF-CHECK 12.%s' % ln.match.group('n') if ln.form == 'SELF-CHECK' else ln.form
        ran = {}   # a SELF-CHECK answer's checks: name -> [ok of each run of it among the requests the line names]
        held = []   # the requests of the line read to their steps
        for rid in dict.fromkeys(REQUEST.findall(text)):
            answer = read_answer(queue, rid)
            if answer is None:
                findings.append((form, 'line %d: names the request %s, which the build service has not answered (no '
                                       'results/%s.json in its queue)' % (ln.number, rid, rid)))
                continue
            if answer.get('branch') != branch:
                findings.append((form, 'line %d: the request %s is the package %s\'s, not %s\'s'
                                 % (ln.number, rid, answer.get('branch'), branch)))
                continue
            if answer.get('outcome') in ('refused', 'withdrawn'):
                findings.append((form, 'line %d: the request %s was %s and ran nothing'
                                 % (ln.number, rid, answer.get('outcome'))))
                continue
            steps = [s for s in answer.get('steps') or [] if isinstance(s, dict)]
            if ln.form == 'OLDCODE':
                m = OLDCODE_FORM.match(text)
                tests = gtest_names(m.group('test')) if m else []
                old = [s for s in steps if s.get('kind') == 'old_code']
                if not old:
                    continue   # a request that ran no old code (a build alone): nothing to compare
                if all(s.get('exit') == 0 for s in old):
                    findings.append((form, 'line %d: the request %s ran the old code and it passed (%s): the line says '
                                           'FAIL' % (ln.number, rid, ', '.join(s.get('name') or 'old code'
                                                                                for s in old))))
                    continue
                runs = [old_code_run(s) for s in old]
                failed = list(dict.fromkeys(f for r in runs for f in r[0]))
                # a program a signal ended prints no `[  FAILED  ]` line for the test it ended in, and runs none
                # after it (package 1540): that test, the last started and not finished, failed; no other did
                ended = list(dict.fromkeys(r[3]['running'] for r in runs if r[3] and r[3]['running']))
                signalled = [r[3] for r in runs if r[3]]
                for test in tests:
                    if any(fnmatch.fnmatchcase(f, test) for f in failed + ended):
                        continue
                    if any(timed and (not filters or any(fnmatch.fnmatchcase(test, p) or fnmatch.fnmatchcase(p, test)
                                                         for p in filters)) for _, timed, filters, _ in runs):
                        continue
                    s = signalled[0] if signalled else None
                    if s and not s['brief'] and not any(fnmatch.fnmatchcase(t, test) for t in s['started']):
                        findings.append((form, 'line %d: the request %s ran the old code and %s never started there: '
                                               '%s (failed: %s); not proven: %s'
                                         % (ln.number, rid, test, signal_words(s), shown_names(failed),
                                            'a request of its own whose --gtest_filter runs %s alone proves it'
                                            % test if s['started'] else 'no test ran')))
                        continue
                    findings.append((form, 'line %d: the request %s ran the old code and %s did not fail there '
                                           '(failed: %s)%s' % (ln.number, rid, test, shown_names(failed),
                                                               '; ' + signal_words(s) if s else '')))
            elif ln.form == 'FUZZ':
                m = FUZZ_FORM.match(text)
                harness = re.sub(r'\.cpp$', '', os.path.basename(m.group('harness'))) if m else ''
                builds = [s for s in steps if s.get('kind') == 'fuzz' and harness and
                          re.search(r'(?<![\w])%s(?:\.cpp)?(?![\w])' % re.escape(harness),
                                    '%s %s' % (s.get('name') or '', s.get('program') or ''))]
                if not builds:
                    findings.append((form, 'line %d: the request %s built no harness %s'
                                     % (ln.number, rid, harness or '-')))
                elif not any(s.get('ok') and s.get('exit') == 0 for s in builds):
                    findings.append((form, 'line %d: the request %s did not build the harness %s'
                                     % (ln.number, rid, harness)))
            else:
                held.append(rid)
                for s in steps:
                    name = re.sub(r'^check\s+', '', s.get('name') or '') if s.get('kind') == 'check' else ''
                    if name:
                        ran.setdefault(name, []).append(bool(s.get('ok')))
                    if name and re.search(r'(?<![\w])%s(?![\w])' % re.escape(name), text) and not s.get('ok'):
                        findings.append((form, 'line %d: the request %s failed its check %s, which the answer names'
                                         % (ln.number, rid, name)))
        # a check of the service the answer names that none of its requests ran (DESIGN 1461, fix round 1)
        for name in SEAT_CHECKS if held else ():
            if name not in ran and re.search(r'(?<![\w])%s(?![\w])' % re.escape(name), text):
                findings.append((form, 'line %d: names the check %s, which the request%s %s never ran'
                                 % (ln.number, name, '' if len(held) == 1 else 's', ', '.join(held))))
    return findings


def seat_ids(rest):
    """(the line without the requests it names, the whole ids of those requests): an AB: or SIMD: line's `seat <id>`
    (DESIGN 1637), taken out so that the line's fields are read as before"""
    return SEAT_ID.sub(' ', rest), list(dict.fromkeys(REQUEST.findall(rest)))


def handed_programs(answer):
    """The programs a request of the build service handed over to be run, by their names in the hand-over (`A_P` and
    `B_P` of a measurement, `P` of a hand-over or a probe, `old_P` and `new_P` of an old-code pair); a fuzz harness's
    copy (`<name>_fuzz`) is none: the seat builds it, the agent runs it by tests/fuzz/run.sh"""
    handover = answer.get('handover') if isinstance(answer.get('handover'), dict) else {}
    programs = handover.get('programs') if isinstance(handover.get('programs'), dict) else {}
    return [p for p in programs if isinstance(p, str) and not p.endswith('_fuzz')]


def package_programs(programs):
    """Those of the handed-over programs built from the package's composition: all but side A of a measurement
    (`A_P`, the tip alone) and the old code of an old-code pair (`old_P`), neither of which holds the package's code"""
    return [p for p in programs if not p.startswith(('A_', 'old_'))]


def measured_requests(lines, queue, branch):
    """The findings of the requests the AB: and SIMD: lines with figures name (DESIGN 1637): each answered in the
    queue, the package's own, not refused or withdrawn, built with the preset apple-release, not a reviewer's probe,
    and a request that handed a program over; a SIMD: line's request one of the package's composition (not `A_P`
    or `old_P` alone: the function it measures is the diff's); an AB: line's requests among them hand over the two
    sides of one program (`A_P` and `B_P`: a --measure request), whose base and new its figures are. A line that
    names none is the form's finding, not read here."""
    findings = []
    for ln, form, ids in lines:
        served = []   # the requests of the line that pass every check of their own
        for rid in ids:
            answer = read_answer(queue, rid)
            if answer is None:
                findings.append((form, 'line %d: names the request %s, which the build service has not answered (no '
                                       'results/%s.json in its queue)' % (ln.number, rid, rid)))
                continue
            if answer.get('branch') != branch:
                findings.append((form, 'line %d: the request %s is the package %s\'s, not %s\'s'
                                 % (ln.number, rid, answer.get('branch'), branch)))
                continue
            if answer.get('outcome') in ('refused', 'withdrawn'):
                findings.append((form, 'line %d: the request %s was %s and ran nothing'
                                 % (ln.number, rid, answer.get('outcome'))))
                continue
            preset = answer.get('preset')
            if preset != MEASURE_PRESET:
                findings.append((form, 'line %d: the request %s was built with %s, not %s (every figure of time or '
                                       'memory comes from an %s build of the seat)'
                                 % (ln.number, rid, preset if isinstance(preset, str) and preset else 'no preset named',
                                    MEASURE_PRESET, MEASURE_PRESET)))
                continue
            if answer.get('review_probe'):
                findings.append((form, 'line %d: the request %s is a reviewer\'s probe, not a build of the package\'s '
                                       'composition' % (ln.number, rid)))
                continue
            if not handed_programs(answer):
                findings.append((form, 'line %d: the request %s handed over no program to measure (its build failed, '
                                       'or it named none: --measure, --hand or --probe)' % (ln.number, rid)))
                continue
            if form == 'SIMD' and not package_programs(handed_programs(answer)):
                # a SIMD: line measures a function the diff adds: side A (the tip) and the old code hold none of it
                findings.append((form, 'line %d: the request %s handed over no program of the package\'s composition '
                                       '(B_<program>, new_<program>, or a --hand or --probe program: A_ is the tip '
                                       'alone, old_ the old code)' % (ln.number, rid)))
                continue
            served.append((rid, handed_programs(answer)))
        if form == 'AB' and served and not any('B_' + p[2:] in programs for _, programs in served
                                               for p in programs if p.startswith('A_')):
            findings.append((form, 'line %d: %s handed over no side A and side B of one program (A_<program> and '
                                   'B_<program>, the tip and the package: a --measure request)'
                             % (ln.number, 'the request ' + served[0][0] if len(served) == 1 else
                                'the requests ' + ', '.join(rid for rid, _ in served))))
    return findings


def has_figure(text):
    return bool(re.search(r'\d', text))


def diff_files(worktree, base):
    """{path: status} of the diff against base: the commits and the uncommitted changes, plus untracked files."""
    rc, out, err = git(worktree, 'diff', '--name-status', '--no-renames', base)
    if rc != 0:
        raise BadCall('git diff failed: ' + err.strip())
    files = {}
    for line in out.splitlines():
        parts = line.split('\t')
        if len(parts) >= 2:
            files[parts[-1]] = parts[0][:1]
    rc, out, err = git(worktree, 'ls-files', '--others', '--exclude-standard')
    if rc != 0:
        raise BadCall('git ls-files failed: ' + err.strip())
    for path in out.splitlines():
        if path:
            files.setdefault(path, 'A')
    return files


def added_sides(worktree, base, files):
    """{path: [(new line number, text, added)]} of the hunks of sgcl/ and src/, untracked files whole."""
    rc, out, err = git(worktree, 'diff', '--no-renames', '--no-color', '-U3', base, '--', 'sgcl', 'src')
    if rc != 0:
        raise BadCall('git diff failed: ' + err.strip())
    sides = collections.defaultdict(list)
    path = None
    number = 0
    for line in out.splitlines():
        if line.startswith('+++ '):
            path = line[6:] if line.startswith('+++ b/') else None
            continue
        if line.startswith('--- ') or line.startswith('diff ') or line.startswith('index '):
            continue
        m = re.match(r'@@ -\d+(?:,\d+)? \+(\d+)(?:,\d+)? @@', line)
        if m:
            number = int(m.group(1))
            continue
        if path is None or not line or line[0] == '\\':
            continue
        if line[0] == '+':
            sides[path].append((number, line[1:], True))
            number += 1
        elif line[0] == ' ':
            sides[path].append((number, line[1:], False))
            number += 1
    rc, out, _ = git(worktree, 'ls-files', '--others', '--exclude-standard', '--', 'sgcl', 'src')
    for rel in out.splitlines():
        try:
            with open(os.path.join(worktree, rel), encoding='utf-8', errors='replace') as f:
                sides[rel] = [(i, t.rstrip('\n'), True) for i, t in enumerate(f, 1)]
        except OSError:
            pass
    return sides


def strip_balanced(text, start, opening, closing):
    """text without the balanced group that opens at or after start."""
    i = text.find(opening, start)
    if i < 0:
        return text
    depth = 0
    for j in range(i, len(text)):
        if text[j] == opening:
            depth += 1
        elif text[j] == closing:
            depth -= 1
            if depth == 0:
                return text[:start] + ' ' + text[j + 1:]
    return text[:start]


def function_name(text):
    """The name of the function a declaration starting with a target attribute declares, or None."""
    t = text
    while True:
        m = re.search(r'__attribute__\s*\(', t)
        if not m:
            break
        t = strip_balanced(t, m.start(), '(', ')')
    while True:
        m = re.search(r'\btemplate\s*<', t)
        if not m:
            break
        t = strip_balanced(t, m.start(), '<', '>')
    t = re.sub(r'\[\[.*?\]\]', ' ', t)
    t = re.sub(r'\bSGCL_[A-Z0-9_]+\b', ' ', t)
    for m in re.finditer(r'([A-Za-z_]\w*(?:::[A-Za-z_~]\w*)*)\s*\(', t):
        name = m.group(1).split('::')[-1]
        if name not in KEYWORDS:
            return name
    return None


def feature_place(feature):
    """'x86', 'arm64', 'both' (a plain name of both lists) or None (a name of neither) for one feature of a literal
    target("...")"""
    f = feature.strip()
    if '+' in f:
        return 'arm64'   # AArch64 writes a feature as +name, alone or after arch=, cpu=
    key, _, value = f.partition('=')
    if value:
        if key in ('arch', 'tune'):
            if X86_ARCH.match(value):
                return 'x86'
            if value.startswith('armv'):
                return 'arm64'
        return None
    if f.startswith('no-'):
        f = f[3:]
    x, a = f in X86_FEATURES, f in ARM64_FEATURES
    return 'both' if x and a else 'x86' if x else 'arm64' if a else None


def literal_place(features_text):
    """(place, spelling) of the features of a literal target("..."): x86 when every feature is a name of x86's list
    and at least one is not a name of AArch64's too (`aes` alone is both); arm64 when a feature carries a `+` or is
    AArch64's alone; None when a feature is of neither list or the two disagree."""
    features = [f for f in features_text.split(',') if f.strip()]
    spelling = 'target("%s")' % features_text
    places = {feature_place(f) for f in features}
    if not features or None in places or {'x86', 'arm64'} <= places:
        return None, spelling
    if 'arm64' in places:
        return 'arm64', spelling
    if 'x86' in places:
        return 'x86', spelling
    return None, spelling   # every feature a name of both lists


def attribute_features(text, start):
    """For the GNU attribute list at start: '' when the list holds always_inline (a helper's, no target), the text
    of its target("...") features, or None when the list's target cannot be read (no literal string)."""
    a = ATTRIBUTE_LIST.match(text, start)
    body = a.group('list') if a else text[start:]
    if re.search(r'\balways_inline\b', body):
        return ''
    lit = LITERAL_TARGET.search(body)
    return lit.group('features') if lit else None


def blank_comments(text):
    """text with every `//` and `/* */` comment turned into spaces, its newlines kept (so every line keeps its
    number); string and character literals are kept as they are"""
    if '/' not in text:
        return text

    def blank(m):
        s = m.group(0)
        if s[0] in '"\'':
            return s
        return ' ' * len(s) if '\n' not in s else re.sub(r'[^\n]', ' ', s)
    return LEXEME.sub(blank, text)


def has_define(text):
    """Whether a line of text starts with a #define (only blanks before its `#`)"""
    for m in DEFINE_WORD.finditer(text):
        if not text[text.rfind('\n', 0, m.start()) + 1:m.start()].strip(' \t'):
            return True
    return False


Definition = collections.namedtuple('Definition', 'name params body guarded')


def scan_preprocessor(lines):
    """(the numbers of the lines that belong to a preprocessor directive, its continuation lines included;
    [Definition] of every #define among lines, comments blanked). A definition is guarded when it stands inside
    `#ifndef NAME` or `#if !defined(NAME)` of its own name: a default that a definition the tool does not read (the
    build's -D) may replace."""
    pp, found, guards = set(), [], []
    k = 0
    while k < len(lines):
        if not DIRECTIVE.match(lines[k]):
            k += 1
            continue
        first, text = k, lines[k].rstrip()
        while text.endswith('\\') and k + 1 < len(lines):
            k += 1
            text = text[:-1] + ' ' + lines[k].rstrip()
        pp.update(range(first + 1, k + 2))
        k += 1
        d = DIRECTIVE.match(text)
        word, rest = d.group('word'), d.group('rest').strip()
        if word == 'ifndef':
            guards.append(rest.split()[0] if rest else None)
        elif word == 'if':
            n = NOT_DEFINED.match(rest)
            guards.append((n.group('a') or n.group('b')) if n else None)
        elif word == 'ifdef':
            guards.append(None)
        elif word in ('elif', 'else', 'elifdef', 'elifndef'):
            if guards:
                guards[-1] = None
        elif word == 'endif':
            if guards:
                guards.pop()
        elif word == 'define':
            h = DEFINE_HEAD.match(rest)
            if h:
                found.append(Definition(h.group('name'), h.group('params'), h.group('body') or '',
                                        h.group('name') in guards))
    return pp, found


# What a #define body, or a name through all its definitions, spells: kind 'target' (place 'x86' or 'arm64'),
# 'helper' (a list with always_inline: no target function of its own), 'unplaced' (a target the tool cannot place),
# 'plain' (no target) or 'unknown' (a name no definition the tool reads defines); text is the spelling
Value = collections.namedtuple('Value', 'kind place text')
TARGETISH = ('target', 'helper', 'unplaced')


def combine(name, values):
    """What a name spells through every value its definitions give (DESIGN 1445, fix round 3): a target of one
    place only when every definition is a target or a helper of that place, at least one a target; a name with a
    definition the tool cannot place, a plain or unknown one beside a target, or targets of two places is unplaced."""
    targets = [v for v in values if v.kind == 'target']
    helpers = [v for v in values if v.kind == 'helper']
    unplaced = [v for v in values if v.kind == 'unplaced']
    if not targets and not unplaced:
        if helpers:
            places = {v.place for v in helpers}
            return Value('helper', places.pop() if len(places) == 1 else None, name)
        return Value('unknown' if not values or any(v.kind == 'unknown' for v in values) else 'plain', None, name)
    distinct = set(values)
    if unplaced or len(targets) + len(helpers) < len(values):
        if len(distinct) == 1:
            only = distinct.pop()
            return Value('unplaced', None, name if only.text == name else '%s (%s)' % (name, only.text))
        return Value('unplaced', None, '%s (defined to different targets)' % name)
    places = {v.place for v in targets + helpers}
    if len(places) != 1 or None in places:
        return Value('unplaced', None, '%s (defined to different targets)' % name)
    if name.startswith('SGCL_TARGET_'):
        return Value('target', places.pop(), name)
    return Value('target', places.pop(), '%s (%s)' % (name, ' | '.join(sorted({v.text for v in targets + helpers}))))


class Macros:
    """The #define lines a file sees, its own over those of every header of the tree (base), and what each name
    spells. SGCL_TARGET_X86_* and SGCL_TARGET_ARM64_* spell their place by the prefix, SGCL_INLINE_X86_* and
    SGCL_INLINE_ARM64_* a helper of it, another SGCL_TARGET_* nothing the tool can place (the names of
    sgcl/core/detail/cpu.h), each beside every #define of the name the tool reads."""

    def __init__(self, definitions, base=None):
        self.base = base
        self.own = collections.defaultdict(list)
        self.users = collections.defaultdict(set)   # a name -> the names whose definitions hold it
        self.seeds = set()
        for d in definitions:
            self.own[d.name].append(d)
            if SEED.search(d.body):
                self.seeds.add(d.name)
            for word in set(IDENT.findall(d.body)):
                self.users[word].add(d.name)
        self.memo = {}
        self.table = None

    def definitions(self, name):
        return (self.base.definitions(name) if self.base else []) + self.own.get(name, [])

    def users_of(self, name):
        return (self.base.users_of(name) if self.base else set()) | self.users.get(name, set())

    def all_seeds(self):
        return (self.base.all_seeds() if self.base else set()) | self.seeds

    def targets(self):
        """{name: (place, spelling)} of every name that spells a target, place None where the tool cannot place it;
        a helper's name is left out"""
        if self.table is None:
            if self.base is not None and not self.own:
                self.table = self.base.targets()
            else:
                todo = sorted(self.all_seeds())
                seen = set(todo)
                while todo:
                    for user in self.users_of(todo.pop()):
                        if user not in seen:
                            seen.add(user)
                            todo.append(user)
                self.table = {}
                for name in sorted(seen):
                    v = self.resolve(name)
                    if v.kind in ('target', 'unplaced'):
                        self.table[name] = (v.place, v.text)
        return self.table

    def resolve(self, name, chain=()):
        """The Value a name spells through every definition of it the tool reads"""
        if not chain and name in self.memo:
            return self.memo[name]
        if name in chain:
            return Value('unplaced', None, 'defined through itself')
        if len(chain) > 32:
            return Value('unplaced', None, 'defined through more than 32 names')
        chain = chain + (name,)
        values = []
        if name.startswith('SGCL_TARGET_'):
            place = ('x86' if name.startswith('SGCL_TARGET_X86_') else
                     'arm64' if name.startswith('SGCL_TARGET_ARM64_') else None)
            values.append(Value('target' if place else 'unplaced', place, name))
        elif name.startswith('SGCL_INLINE_X86_') or name.startswith('SGCL_INLINE_ARM64_'):
            values.append(Value('helper', 'x86' if name.startswith('SGCL_INLINE_X86_') else 'arm64', name))
        values.extend(self.definition_value(d, chain) for d in self.definitions(name))
        v = combine(name, values)
        if len(chain) == 1:
            self.memo[name] = v
        return v

    def definition_value(self, d, chain):
        """The Value one #define body spells: its GNU attribute lists with target (a literal one placed by its
        features), a [[...]] holding target (not read: unplaced), and every other name it holds resolved in turn;
        two targets, a target beside a name no definition defines, a function-like macro's target and a guarded
        default's target are unplaced"""
        text, items = d.body, []
        while True:
            g = re.search(r'__attribute__\s*\(', text)
            if not g:
                break
            a = ATTRIBUTE_LIST.match(text, g.start())
            body = a.group('list') if a else text[g.start():]
            if re.search(r'\btarget\s*\(', body):
                lit = LITERAL_TARGET.search(body)
                place, spelling = literal_place(lit.group('features')) if lit else (None,
                                                                                      'a target the tool cannot read')
                kind = 'helper' if re.search(r'\balways_inline\b', body) else 'target' if place else 'unplaced'
                items.append(Value(kind, place, spelling))
            text = strip_balanced(text, g.start(), '(', ')')
        for group in re.findall(r'\[\[.*?\]\]', text):
            if 'target' in group:
                items.append(Value('unplaced', None, 'a [[...target...]] the tool does not read'))
        text = re.sub(r'\[\[.*?\]\]', ' ', text)
        while True:
            g = re.search(r'\b(?:alignas|__declspec)\s*\(', text)
            if not g:
                break
            text = strip_balanced(text, g.start(), '(', ')')
        text = re.sub(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', ' ', text)
        params = set(IDENT.findall(d.params or ''))
        unknown = []
        for word in IDENT.findall(text):
            if word in CPP_WORDS or word in params:
                continue
            v = self.resolve(word, chain)
            if v.kind in TARGETISH:
                items.append(v)
            elif v.kind == 'unknown':
                unknown.append(word)
        if len(items) > 1:
            v = next((i for i in items if i.kind == 'unplaced'), Value('unplaced', None, 'two targets in one definition'))
        elif items and unknown:
            v = Value('unplaced', None, 'a target beside %s, a name no definition the tool reads defines' % unknown[0])
        elif items:
            v = items[0]
        else:
            return Value('unknown', None, unknown[0]) if unknown else Value('plain', None, '')
        if d.params is not None:
            return Value('unplaced', None, 'a function-like macro')
        if d.guarded:
            return Value('unplaced', None, 'a default under #ifndef %s, which a definition the tool does not read '
                                           'may replace' % d.name)
        return v


def tree_files(tree):
    """The paths, relative to tree, of every file under sgcl/ and src/, sorted."""
    paths = []
    for top in ('sgcl', 'src'):
        for d, dirs, names in os.walk(os.path.join(tree, top)):
            dirs.sort()
            for n in sorted(names):
                paths.append(os.path.relpath(os.path.join(d, n), tree).replace(os.sep, '/'))
    return paths


def read_text(tree, rel):
    """The lines of a file (undecodable bytes replaced), or the reason it cannot be read."""
    try:
        with open(os.path.join(tree, rel), encoding='utf-8', errors='replace') as f:
            return f.read().split('\n'), None
    except OSError as e:
        return None, e.strerror or str(e)


def header_macros(tree, paths):
    """(Macros, unread): the #define lines of the headers among paths, and the [(path, reason)] of the headers that
    cannot be read. A header's definition counts for every file of the tree, as a header may reach any of them."""
    definitions, unread = [], []
    for rel in paths:
        if not rel.endswith(HEADER_EXTENSIONS):
            continue
        lines, why = read_text(tree, rel)
        if lines is None:
            unread.append((rel, why))
        else:
            text = '\n'.join(lines)
            if has_define(text):
                definitions.extend(scan_preprocessor(blank_comments(text).split('\n'))[1])
    return Macros(definitions), unread


def file_reading(lines, headers):
    """(the file's lines with their comments blanked, the numbers of its preprocessor lines, the Macros it sees: its
    own #define lines over the headers')"""
    blanked = blank_comments('\n'.join(lines)).split('\n')
    pp, own = scan_preprocessor(blanked)
    return blanked, pp, (Macros(own, headers) if own else headers)


def target_place(m, code, macros):
    """(place, spelling) of the target attribute that match m found in code.

    A name the tree's #define lines spell a target with is placed by every definition of it the tool reads
    (Macros); SGCL_TARGET_X86_* with none is x86, SGCL_TARGET_ARM64_* arm64 (sgcl/core/detail/cpu.h), any other
    SGCL_TARGET_* None; a literal attribute by its features (literal_place); None for a target the tool cannot
    read."""
    word = m.group(0)
    if word in macros:
        return macros[word]
    if word.startswith('SGCL_TARGET_'):
        if word.startswith('SGCL_TARGET_X86_'):
            return 'x86', word
        if word.startswith('SGCL_TARGET_ARM64_'):
            return 'arm64', word
        return None, word
    features = attribute_features(code, m.start())
    if features is None:
        return None, '__attribute__((target(...)))'
    return literal_place(features)


def is_declaration(joined, name):
    """Whether the joined text declares the function without its body: a `;` after its parameters before any `{`.
    False when the text does not show (parameters past the joined lines): such a function is read as defined."""
    if not name:
        return False
    m = re.search(r'(?<![\w])%s\s*\(' % re.escape(name), joined)
    if not m:
        return False
    rest = strip_balanced(joined, m.end() - 1, '(', ')')
    if rest == joined[:m.end() - 1]:
        return False   # the parameters do not close within the joined lines
    tail = rest[m.end() - 1:]
    semi, brace = tail.find(';'), tail.find('{')
    return semi >= 0 and (brace < 0 or semi < brace)


Target = collections.namedtuple('Target', 'path line name place spelling declaration')


def first_target(code, macro_rx):
    """The first target attribute of a line of code that is not a helper's (always_inline), or None."""
    hits = [m for m in TARGET.finditer(code)]
    if macro_rx is not None:
        hits += list(macro_rx.finditer(code))
    for m in sorted(hits, key=lambda h: h.start()):
        if m.group(0).startswith('__attribute__') and attribute_features(code, m.start()) == '':
            continue
        return m
    return None


def target_rows(path, rows, macros, pp=frozenset(), added_only=True):
    """[Target] of the functions whose target attribute stands on a line of rows ([(line number, text, added)], the
    text with its comments blanked): the one reader of the diff's check and of the work list. A line of a
    preprocessor directive (pp: a #define and its continuation lines) declares no function. The name is read from
    the attribute's line and the next four, preprocessor lines left out; where the attribute follows a declarator
    on its line (a `(` before it, attributes and alignas taken out: `int f(int) SGCL_TARGET_X86_WIDE;`, a lambda's
    parameters), it is read from the text before the attribute (a lambda has none the tool can read)."""
    found = []
    macro_rx = re.compile(r'\b(?:%s)\b' % '|'.join(re.escape(n) for n in sorted(macros))) if macros else None
    for k, (number, text, added) in enumerate(rows):
        if added_only and not added:
            continue
        code = text
        if number in pp or code.lstrip().startswith('#'):
            continue
        if 'target' not in code and 'SGCL_TARGET_' not in code and not (macro_rx and macro_rx.search(code)):
            continue   # neither an attribute nor a macro's name: the quick test of a line that holds none
        m = first_target(code, macro_rx)
        if m is None:
            continue
        more = ''.join(' ' + r[1] for r in rows[k + 1:k + 5] if r[0] not in pp and not r[1].lstrip().startswith('#'))
        before = code[:m.start()]
        # a declarator before the attribute: a `(` once the attributes and specifiers with parentheses of their own
        # (`[[deprecated("x")]]`, `__attribute__((visibility(...)))`, `alignas(16)`) are taken out
        bare = re.sub(r'\[\[.*?\]\]', ' ', before)
        for rx in (r'__attribute__\s*\(', r'\b(?:alignas|__declspec)\s*\('):
            while True:
                g = re.search(rx, bare)
                if not g:
                    break
                bare = strip_balanced(bare, g.start(), '(', ')')
        if '(' in bare:
            name = function_name(before)
            joined = code + more
        else:
            after = code[m.start():]
            if m.group(0) in macros:
                # a macro's name, and a function-like macro's arguments, are no part of the declaration
                after = after[len(m.group(0)):]
                if after.lstrip().startswith('('):
                    after = strip_balanced(after, 0, '(', ')')
            joined = after + more
            name = function_name(joined)
        place, spelling = target_place(m, code, macros)
        found.append(Target(path, number, name, place, spelling, is_declaration(joined, name)))
    return found


def targeted_functions(sides, worktree):
    """[Target] of the functions whose target attribute stands on an added line of sgcl/ or src/; the macros of the
    tree's headers and of each changed file (the whole file as it stands) are known."""
    paths = [p for p in sorted(sides) if p.startswith('sgcl/') or p.startswith('src/')]
    if not paths:
        return []
    headers, unread = header_macros(worktree, tree_files(worktree))
    if unread:
        raise BadCall('cannot read %s: %s' % unread[0])
    found = []
    for path in paths:
        lines, _ = read_text(worktree, path)
        if lines is None:   # not on disk as it stands: the hunks alone, each line's comment blanked
            rows = [(n, blank_comments(t), added) for n, t, added in sides[path]]
            found.extend(target_rows(path, rows, headers.targets()))
            continue
        blanked, pp, macros = file_reading(lines, headers)
        rows = [(n, blanked[n - 1] if 0 < n <= len(blanked) else t, added) for n, t, added in sides[path]]
        found.extend(target_rows(path, rows, macros.targets(), pp))
    return found


def x86_work_list(tree):
    """(listed, unplaced, unread): the Targets of every file under sgcl/ and src/ of tree as it stands, those under an
    x86 target and those under a spelling the tool cannot place, and the [(path, reason)] of the files it cannot read;
    a function declared and defined under the same spelling is listed once, by its definition (a declaration whose
    name and spelling no definition has stays)."""
    paths = tree_files(tree)
    headers, unread = header_macros(tree, paths)
    unread_paths = {p for p, _ in unread}
    names = sorted(headers.targets())
    every = []
    for rel in paths:
        if rel in unread_paths:
            continue
        lines, why = read_text(tree, rel)
        if lines is None:
            unread.append((rel, why))
            continue
        text = '\n'.join(lines)
        if ('target' not in text and 'SGCL_TARGET_' not in text and not any(n in text for n in names)
                and not has_define(text)):
            continue   # no #define, no target attribute, no name a header spells a target with: no target row
        blanked, pp, macros = file_reading(lines, headers)
        rows = [(i, t, True) for i, t in enumerate(blanked, 1)]
        every.extend(target_rows(rel, rows, macros.targets(), pp))
    defined = {(t.name, t.spelling) for t in every if not t.declaration}
    kept = [t for t in every if not t.declaration or (t.name, t.spelling) not in defined]
    return ([t for t in kept if t.place == 'x86'], [t for t in kept if t.place is None],
            sorted(unread))


def check(text, files, sides, base, worktree, lint=None, queue=None, branch=None):
    """The findings, [(form, what)], of a progress file against the diff; with queue, the requests of the build
    service its OLDCODE:, FUZZ:, SELF-CHECK, AB: and SIMD: lines name held to their answers there (branch: the
    package's)."""
    findings = []
    lines = read_forms(text)
    by_form = collections.defaultdict(list)
    for ln in lines:
        by_form[ln.form].append(ln)
    present = {f for f in by_form if f != 'SELF-CHECK'}

    # BASE: the first line, the base the gate checks against
    bases = by_form['BASE']
    if not bases:
        findings.append(('BASE', 'no `BASE: <commit>` line (the first line of the file)'))
    else:
        if bases[0].number != 1:
            findings.append(('BASE', 'line %d: the BASE: line is not the first line of the file' % bases[0].number))
        for extra in bases[1:]:
            findings.append(('BASE', 'line %d: a second BASE: line' % extra.number))
        named = bases[0].match.group('commit').strip()
        if not named:
            findings.append(('BASE', 'line %d: no commit' % bases[0].number))
        else:
            sha = resolve(worktree, named)
            if sha is None:
                findings.append(('BASE', 'line %d: %s is no commit of the worktree' % (bases[0].number, named)))
            elif sha != base:
                findings.append(('BASE', 'line %d: %s is not the base %s (after a merge of conservative-stack the '
                                         'base is the new merge base)' % (bases[0].number, named, base[:9])))

    # SELF-CHECK 12.1 ... 12.13
    answers = collections.defaultdict(list)
    for ln in by_form['SELF-CHECK']:
        n = int(ln.match.group('n'))
        if n not in POINTS:
            findings.append(('SELF-CHECK 12.%d' % n, 'line %d: RULES section 12 has no point %d' % (ln.number, n)))
            continue
        answers[n].append(ln)
    for n in POINTS:
        form = 'SELF-CHECK 12.%d' % n
        if not answers[n]:
            findings.append((form, 'no answer'))
            continue
        why = names_something(' '.join(ln.match.group('answer') for ln in answers[n]), present)
        if why:
            findings.append((form, 'line %d: %s' % (answers[n][0].number, why)))

    # what the diff answers by itself (DESIGN 1461): n/a is no answer to 12.2 for a diff that adds a std hash table
    # or std::hash, nor to 12.13 for one that adds a libc byte call, whose every line its answer names
    def is_na(n):
        return bool(answers[n]) and bool(re.match(r'n/a\b', answers[n][0].match.group('answer').strip(), re.I))

    hashes = added_code(sides, UNORDERED)
    if hashes and is_na(2):
        findings.append(('SELF-CHECK 12.2', 'line %d: n/a, but the diff adds unordered_ or std::hash at %s (a key from '
                                            'the input: KeyedHash or a sorted vector; else why not)'
                         % (answers[2][0].number, shown(hashes))))
    calls = added_code(sides, BYTE_CALL)
    if calls and answers[13]:
        if is_na(13):
            findings.append(('SELF-CHECK 12.13', 'line %d: n/a, but the diff adds memcpy, memset or memmove at %s (each '
                                                 'named with its fixed width)' % (answers[13][0].number, shown(calls))))
        else:
            refs = named_refs(answers[13])
            for path, number in calls:
                if not is_named(path, number, refs):
                    findings.append(('SELF-CHECK 12.13', 'the added memcpy, memset or memmove at %s:%d is not named '
                                                         '(file:line and its fixed width)' % (path, number)))

    # AB: required when sgcl/ or src/ changed
    touched_code = sorted(p for p in files if p.startswith('sgcl/') or p.startswith('src/'))
    ab_lines = [ln for ln in by_form['AB']]
    ab_none = [ln for ln in ab_lines if re.match(r'none\b', ln.match.group('rest'))]
    ab_cases = [ln for ln in ab_lines if ln not in ab_none]
    for ln in ab_none:
        m = re.match(r'none\s*:\s*(\S.*)$', ln.match.group('rest'))
        if not m:
            findings.append(('AB', 'line %d: `AB: none` without its reason (`AB: none: <why no hot path is '
                                   'touched>`)' % ln.number))
        elif empty_reason(m.group(1)):
            findings.append(('AB', 'line %d: `AB: none` whose reason names nothing (%s)'
                             % (ln.number, empty_reason(m.group(1)))))
    measured = []   # (line, form, the requests it names) of the AB: and SIMD: lines with figures (DESIGN 1637)
    for ln in ab_cases:
        rest, ids = seat_ids(ln.match.group('rest'))
        missing = []
        if not re.search(r'\bbase\b', rest):
            missing.append('base')
        if not re.search(r'\bnew\b', rest):
            missing.append('new')
        if not TIME.search(rest):
            missing.append('time (a figure in ns, us, ms, s or a rate per second)')
        if not PEAK.search(rest):
            missing.append('peak memory (maxrss or peak with its figure)')
        if not LOAD.search(rest):
            missing.append('load (load with its figure)')
        if missing:
            findings.append(('AB', 'line %d: no %s' % (ln.number, ', no '.join(missing))))
        if not ids:
            findings.append(('AB', 'line %d: %s' % (ln.number, NO_SEAT)))
        measured.append((ln, 'AB', ids))
    if touched_code and not ab_lines:
        findings.append(('AB', 'the diff touches %s (%d %s under sgcl/ or src/) and the file has no AB: line '
                               '(or `AB: none: <why>`)' % (touched_code[0], len(touched_code),
                                                          'file' if len(touched_code) == 1 else 'files')))

    # ASSERTED: required when sgcl/ or src/ changed (DESIGN 768): the run with assertions, or why none is due
    asserted_lines = [ln for ln in by_form['ASSERTED']]
    for ln in asserted_lines:
        rest = ln.match.group('rest')
        if re.match(r'none\b', rest):
            m = re.match(r'none\s*:\s*(\S.*)$', rest)
            if not m:
                findings.append(('ASSERTED', 'line %d: `ASSERTED: none` without its reason (`ASSERTED: none: <why '
                                             'the diff touches no part of section 3>`)' % ln.number))
            elif empty_reason(m.group(1)):
                findings.append(('ASSERTED', 'line %d: `ASSERTED: none` whose reason names nothing (%s)'
                                 % (ln.number, empty_reason(m.group(1)))))
        elif len(rest.split()) < 2:
            findings.append(('ASSERTED', 'line %d: `ASSERTED: <filter> <result>` needs the filter and the result'
                                         % ln.number))
    if touched_code and not asserted_lines:
        findings.append(('ASSERTED', 'the diff touches %s (%d %s under sgcl/ or src/) and the file has no ASSERTED: '
                                     'line (or `ASSERTED: none: <why>`)' % (touched_code[0], len(touched_code),
                                                                             'file' if len(touched_code) == 1 else 'files')))

    # SIMD: every function the diff adds under a target attribute; `untested` for the two forms of a function
    # under an x86 target alone, which this machine neither builds nor runs (RULES section 1, DESIGN 1444)
    targets = targeted_functions(sides, worktree)

    def names(m, t):
        return bool((t.name and re.search(r'(?<![\w])%s(?![\w])' % re.escape(t.name), m.group('loop')))
                    or '%s:%d' % (t.path, t.line) in m.group('loop'))

    simd_lines = []
    for ln in by_form['SIMD']:
        rest, ids = seat_ids(ln.match.group('rest'))
        m = UNTESTED_FORM.match(rest) or SIMD_FORM.match(rest)
        if not m:
            findings.append(('SIMD', 'line %d: not `SIMD: <loop> scalar <t> simd <t> std <t> kept <scalar|simd>`'
                             % ln.number))
            continue
        untested = {k for k in ('scalar', 'simd', 'std') if m.group(k).strip() == UNTESTED}
        bad = [k for k in ('scalar', 'simd') if k not in untested and not has_figure(m.group(k))]
        if not (has_figure(m.group('std')) or m.group('std').strip() in ('none', UNTESTED)):
            bad.append('std')
        if bad:
            findings.append(('SIMD', 'line %d: no figure for %s' % (ln.number, ', '.join(bad))))
        if m.group('kept') not in ('scalar', 'simd'):
            findings.append(('SIMD', 'line %d: kept %s (scalar or simd)' % (ln.number, m.group('kept'))))
        both = {'scalar', 'simd'} <= untested
        if not both and untested & {'scalar', 'simd'}:
            one = 'scalar' if 'scalar' in untested else 'simd'
            if not bad:
                findings.append(('SIMD', 'line %d: %s untested and %s with a figure (both forms untested, or both '
                                         'measured)' % (ln.number, one, 'simd' if one == 'scalar' else 'scalar')))
        elif not both and 'std' in untested and not bad:
            findings.append(('SIMD', 'line %d: std untested on a line whose scalar and simd carry figures (std <t> '
                                     'or std none)' % ln.number))
        if both:
            if m.group('kept') == 'scalar':
                findings.append(('SIMD', 'line %d: kept scalar on an untested line (which form stays is decided '
                                         'where the function runs: kept simd)' % ln.number))
            named = [t for t in targets if names(m, t)]
            if not named:
                findings.append(('SIMD', 'line %d: untested names no function the diff adds under an x86 target'
                                 % ln.number))
            for t in named:
                if t.place == 'x86':
                    continue
                what = '%s (%s:%d)' % (t.name or 'a function', t.path, t.line)
                if t.place == 'arm64':
                    findings.append(('SIMD', 'line %d: untested for %s, under %s, not an x86 target (untested is '
                                             'for a function under an x86 target alone)' % (ln.number, what,
                                                                                            t.spelling)))
                else:
                    findings.append(('SIMD', 'line %d: untested for %s, under %s, a spelling the tool cannot place '
                                             'as x86' % (ln.number, what, t.spelling)))
        elif not untested & {'scalar', 'simd'}:
            # both forms measured: the library's, in a program of the seat (std's figure, libc's, asks none of its own)
            if not ids:
                findings.append(('SIMD', 'line %d: %s' % (ln.number, NO_SEAT)))
            measured.append((ln, 'SIMD', ids))
        simd_lines.append(m)
    for t in targets:
        where = '%s:%d' % (t.path, t.line)
        if not any(names(m, t) for m in simd_lines):
            what = t.name if t.name else 'a function whose name the tool cannot read; name it by %s' % where
            findings.append(('SIMD', 'no line for %s (%s, under a target attribute)' % (what, where)))

    # COMPILE: a header under sgcl/
    headers = sorted(p for p in files if p.startswith('sgcl/') and p.endswith('.h'))
    for ln in by_form['COMPILE']:
        m = COMPILE_FORM.match(ln.match.group('rest'))
        if not m:
            findings.append(('COMPILE', 'line %d: not `COMPILE: <header or program> before <figure> after '
                                        '<figure>`' % ln.number))
        elif not (has_figure(m.group('before')) and has_figure(m.group('after'))):
            findings.append(('COMPILE', 'line %d: no figure before or after' % ln.number))
    if headers and not by_form['COMPILE']:
        findings.append(('COMPILE', 'the diff touches %s (%d %s under sgcl/) and the file has no COMPILE: line'
                         % (headers[0], len(headers), 'header' if len(headers) == 1 else 'headers')))

    # FIXES: and OLDCODE:
    good_oldcode = 0
    merged_oldcode = []  # OLDCODE: lines on the base or an ancestor: a defect in code a review had accepted
    for ln in by_form['OLDCODE']:
        m = OLDCODE_FORM.match(ln.match.group('rest'))
        if not m:
            findings.append(('OLDCODE', 'line %d: not `OLDCODE: <test> on <commit>: FAIL (<command>)`' % ln.number))
            continue
        sha = resolve(worktree, m.group('commit'))
        if sha is None:
            findings.append(('OLDCODE', 'line %d: %s is no commit of the worktree' % (ln.number, m.group('commit'))))
            continue
        good_oldcode += 1
        if git(worktree, 'merge-base', '--is-ancestor', sha, base)[0] == 0:
            merged_oldcode.append(ln)
    fixes = by_form['FIXES']
    for ln in fixes:
        if not ln.match.group('rest').strip():
            findings.append(('FIXES', 'line %d: no defect named' % ln.number))
    for ln in fixes[good_oldcode:]:
        findings.append(('OLDCODE', 'no line for FIXES at line %d (%s): a test failing on the old code'
                         % (ln.number, ln.match.group('rest').strip() or '-')))

    # ESCAPED: one per OLDCODE: line of merged code (DESIGN 1038); an OLDCODE: on a commit of the branch after
    # the base is a defect of the package's own change, found before any review accepted it, and asks none
    good_escaped = 0
    for ln in by_form['ESCAPED']:
        m = ESCAPED_FORM.match(ln.match.group('rest'))
        if not m:
            findings.append(('ESCAPED', 'line %d: not %s' % (ln.number, ESCAPED_SHAPE)))
            continue
        empty = [what for part, what in ESCAPED_PARTS if not m.group(part).strip()]
        if empty:
            findings.append(('ESCAPED', 'line %d: no %s (%s)' % (ln.number, ', no '.join(empty), ESCAPED_SHAPE)))
            continue
        good_escaped += 1
    for ln in merged_oldcode[good_escaped:]:
        findings.append(('ESCAPED', 'no line for OLDCODE at line %d (%s): its commit is the base or an ancestor, '
                                    'code a review had accepted: the method that missed it and what was added'
                         % (ln.number, ln.match.group('rest').split(' on ')[0].strip())))

    # FUZZ: every harness added or changed
    fuzz_lines = []
    for ln in by_form['FUZZ']:
        m = FUZZ_FORM.match(ln.match.group('rest'))
        if not m:
            findings.append(('FUZZ', 'line %d: not `FUZZ: <harness> <seconds> s <result>`' % ln.number))
            continue
        if float(m.group('seconds')) < FUZZ_SECONDS:
            findings.append(('FUZZ', 'line %d: %s s, a new or changed harness runs %d s' %
                             (ln.number, m.group('seconds'), FUZZ_SECONDS)))
        fuzz_lines.append(m)
    for path, status in sorted(files.items()):
        h = HARNESS.match(path)
        if not h or status == 'D':
            continue
        name = h.group('name')
        if status == 'M' and spelling_only(worktree, base, path):
            continue   # the spelling of its includes alone: not a changed harness (RULES 7, DESIGN 1026)
        if not any(re.search(r'(?<![\w])%s(?![\w])' % re.escape(name), m.group('harness')) for m in fuzz_lines):
            findings.append(('FUZZ', 'no line for %s (%s)' % (name, path)))

    # DOCS FACTS: a public header or a page
    docs_reasons = sorted(p for p in files if (p.startswith('sgcl/') and p.endswith('.h') and
                                               '/detail/' not in '/' + p) or
                          (p.startswith('docs/') and p.endswith('.md')))
    facts = by_form['DOCS FACTS']
    if facts:
        all_lines = text.splitlines()
        ln = facts[0]
        content = ln.match.group('rest').strip()
        if not content:
            for later in all_lines[ln.number:]:
                body = re.sub(r'^\s*(?:[-*]\s+)?', '', later)
                if not body.strip():
                    continue
                if not any(rx.match(body) for _, rx in LINE_FORMS):
                    content = body
                break
        if not content:
            findings.append(('DOCS FACTS', 'line %d: a heading with no facts under it' % ln.number))
    elif docs_reasons:
        findings.append(('DOCS FACTS', 'the diff touches %s and the file has no DOCS FACTS: heading'
                         % docs_reasons[0]))

    # the new findings of the lint's information codes, each named in the answer of its point (INFO_POINT)
    if lint is not None:
        base_rows, tip_rows = lint

        def refs_of(points):
            return [r for point in points for r in named_refs(answers[point])]

        # a new recursion (G2, a gate code) in every state, marked too, named in 12.3, whose n/a it refutes
        g2 = new_lint_rows(base_rows, tip_rows, 'G2')
        if g2 and is_na(3):
            findings.append(('SELF-CHECK 12.3', 'line %d: n/a, but the rules lint has %d new G2 %s (a recursion in a '
                                                'parser, decoder or writer) at %s' % (
                                                    answers[3][0].number, len(g2), 'row' if len(g2) == 1 else 'rows',
                                                    shown([(r['file'], int(r['line'])) for r in g2]))))
        elif g2:
            refs = refs_of((3,))
            for row in g2:
                f, n = row['file'], int(row['line'])
                if not is_named(f, n, refs):
                    detail = '; '.join(row.get('details') or [])
                    findings.append(('SELF-CHECK 12.3', 'the new G2 finding %s:%d (%s) is not named' % (f, n, detail or '-')))

        known = [c for c in INFO_POINT]
        codes = info_codes(base_rows, tip_rows)
        for code in sorted(codes, key=lambda c: (known.index(c) if c in known else len(known), c)):
            points = (INFO_POINT[code],) if code in INFO_POINT else ANY_POINT
            form = 'SELF-CHECK 12.%d' % points[0] if len(points) == 1 else 'SELF-CHECK 12.%d-12.%d' % (points[0],
                                                                                                    points[-1])
            refs = refs_of(points)
            for row in new_lint_rows(base_rows, tip_rows, code):
                f, n = row['file'], int(row['line'])
                if not any((f == p or f.endswith('/' + p)) and lo <= n <= hi for p, lo, hi in refs):
                    detail = '; '.join(row.get('details') or [])
                    findings.append((form, 'the new %s finding %s:%d (%s) is not named' % (code, f, n, detail or '-')))

    if queue is not None:
        findings += held_requests(by_form['OLDCODE'] + by_form['FUZZ'] + by_form['SELF-CHECK'], queue, branch)
        findings += measured_requests(measured, queue, branch)
    return findings


# the point of RULES section 12 whose answer names a new finding of an information code; a code not here: 12.8-12.12
INFO_POINT = {'H1': 8, 'R1': 9, 'U1': 9, 'M1': 9, 'P1': 10, 'T1': 10, 'E1': 11,
              'S2': 12, 'V5': 12, 'V6': 12, 'V7': 12, 'V8': 12, 'V9': 12, 'V10': 12}
ANY_POINT = (8, 9, 10, 11, 12)


def info_codes(base_rows, tip_rows):
    """The information codes, as the lint's output says: a row of either run in the state info."""
    return {r['code'] for r in list(base_rows) + list(tip_rows) if r.get('state') == 'info'}


def lint_key(row):
    return (row['code'], row['file'], tuple(sorted(row.get('details') or [])))


def new_lint_rows(base_rows, tip_rows, code):
    """The rows of code in the tip that the base does not have, matched by code, file and details."""
    left = collections.Counter(lint_key(r) for r in base_rows if r['code'] == code)
    new = []
    for r in tip_rows:
        if r['code'] != code:
            continue
        k = lint_key(r)
        if left[k] > 0:
            left[k] -= 1
        else:
            new.append(r)
    return new


def read_lint(path):
    try:
        with open(path, encoding='utf-8') as f:
            rows = json.load(f)
    except (OSError, ValueError) as e:
        raise BadCall('cannot read %s: %s' % (path, e))
    if not isinstance(rows, list) or not all(isinstance(r, dict) and {'code', 'file', 'line', 'state'} <= r.keys()
                                             for r in rows):
        raise BadCall('%s is not the output of tools/rules_lint.py --json' % path)
    return rows


def drop_asked(files):
    """the paths of the diff that ask for the drop table's cover: a header under sgcl/, tests/drop/, the tool"""
    return sorted(p for p in files if (p.startswith('sgcl/') and p.endswith(HEADER_EXTENSIONS))
                  or p.startswith('tests/drop/') or p == DROP_TOOL)


def drop_cover(worktree, files):
    """(findings, the summary's words): tools/drop_unclosed.py --check of the worktree, run when the diff asks for it;
    each of its lines naming a problem a finding of the form DROP, as is a run that fails or does not end"""
    asked = drop_asked(files)
    if not asked:
        return [], 'the drop table\'s cover not asked (no header under sgcl/, tests/drop/ or %s in the diff)' % DROP_TOOL
    tool = os.path.join(worktree, DROP_TOOL)
    if not os.path.isfile(tool):
        return [], 'the drop table\'s cover not checked (no %s in the worktree)' % DROP_TOOL
    started = time.time()
    try:
        r = subprocess.run([sys.executable, '-I', tool, '--check', '--root', worktree], capture_output=True,
                           text=True, errors='replace', timeout=DROP_CAP, cwd=worktree)
    except subprocess.TimeoutExpired:
        return [('DROP', '%s --check did not end in %d s (the diff touches %s)' % (DROP_TOOL, DROP_CAP, asked[0]))], \
            'the drop table\'s cover not ended'
    took = time.time() - started
    lines = [l for l in r.stdout.splitlines() if l.startswith('drop_unclosed: ')]
    problems = [l[len('drop_unclosed: '):] for l in lines if not re.match(r'drop_unclosed: \d+ types listed', l)]
    if r.returncode not in (0, 1) or (r.returncode == 1) != bool(problems):
        tail = (r.stderr.strip() or r.stdout.strip()).splitlines()[-1:] or ['no output']
        return [('DROP', '%s --check failed (status %d): %s' % (DROP_TOOL, r.returncode, tail[0][:300]))], \
            'the drop table\'s cover not checked (the tool failed)'
    findings = [('DROP', '%s (tests/drop/table.cpp; asked by %s%s)' % (p, asked[0], ' and %d more' % (len(asked) - 1)
                                                                       if len(asked) > 1 else '')) for p in problems]
    return findings, 'the drop table\'s cover checked in %.1f s (%s)' % (took, lines[-1][len('drop_unclosed: '):]
                                                                         if lines else 'no summary')


def code_text(text):
    """C or C++ text with its comments blanked and its white space folded: two texts equal so differ in comments and
    spacing alone"""
    return ' '.join(blank_comments(text).split())


def base_texts(worktree, base, rels):
    """{path: its text at base, or None where base has no such file}, read through one `git cat-file --batch` (one
    process for the whole diff: a `git show` a file cost about 10 ms each, 4.8 s over 422 files)"""
    if not rels:
        return {}
    r = subprocess.run(['git', '-C', worktree, 'cat-file', '--batch'], capture_output=True,
                       input=''.join('%s:%s\n' % (base, rel) for rel in rels).encode('utf-8', 'surrogateescape'))
    out, data, pos = {}, r.stdout, 0
    for rel in rels:
        nl = data.find(b'\n', pos)
        if r.returncode != 0 or nl < 0:
            out[rel] = None
            continue
        head = data[pos:nl].split()
        pos = nl + 1
        if len(head) != 3 or head[1] != b'blob':
            out[rel] = None     # `<name> missing`, or not a blob
            continue
        size = int(head[2])
        out[rel] = data[pos:pos + size].decode('utf-8', 'replace')
        pos += size + 1         # the content and its newline
    return out


def code_changed(worktree, rel, old):
    """whether a C or C++ file's code differs between its text at base (old; None where base has none) and the
    worktree (comments and white space aside; a file added or deleted differs, as does one either side cannot read)"""
    try:
        with open(os.path.join(worktree, rel), encoding='utf-8', errors='replace') as f:
            new = f.read()
    except OSError:
        new = None
    if old is None or new is None:
        return True
    return code_text(old) != code_text(new)


def exports_owed(worktree, base, files):
    """the paths of the diff that owe a run of the ctest shared_exports (DESIGN 1615 point 5): a C or C++ file under
    sgcl/ (a declaration, SGCL_API, SGCL_TYPE_VISIBLE), src/ (a definition of a declared function, a type thrown) or
    tests/ (a call of a test program) whose code changed; a CMake file of the composition (the flags, the objects'
    lists); the check's own tool. Comments and white space change nothing it reads"""
    owed, code = [], []
    for rel in sorted(files):
        name = os.path.basename(rel)
        if rel == EXPORTS_TOOL or name == 'CMakeLists.txt' or rel.endswith('.cmake') or rel == 'CMakePresets.json':
            owed.append(rel)
        elif rel.split('/', 1)[0] in ('sgcl', 'src', 'tests') and rel.endswith(HEADER_EXTENSIONS + CXX_SOURCES):
            code.append(rel)
    old = base_texts(worktree, base, code)
    owed += [rel for rel in code if code_changed(worktree, rel, old.get(rel))]
    return sorted(owed)


def blob_now(worktree, rel):
    """the blob id of a file of the worktree as it stands, or None where it is gone"""
    if not os.path.isfile(os.path.join(worktree, rel)):
        return None
    rc, out, _ = git(worktree, 'hash-object', '--', rel)
    return out.strip() if rc == 0 else None


def carried_since(worktree, answer, owed):
    """the owed paths whose state in the worktree differs from the one the request ran on, or None where the answer
    names no state: the files the request carried (its composition's path and blob, committed or not, against its
    base); an answer of an older form by its commit"""
    comp = answer.get('composition') if isinstance(answer.get('composition'), dict) else {}
    files = comp.get('files')
    if isinstance(files, list):
        carried = {f.get('path'): f.get('blob') for f in files if isinstance(f, dict) and f.get('path')}
        base = resolve(worktree, str(comp.get('base') or answer.get('base') or ''))
        out = []
        for rel in owed:
            now = blob_now(worktree, rel)
            if rel in carried:
                then = carried[rel]
            elif base:
                rc, o, _ = git(worktree, 'rev-parse', '--verify', '--quiet', '%s:%s' % (base, rel))
                then = o.strip() if rc == 0 and o.strip() else None
            else:
                then = 'unknown'
            if then != now:
                out.append(rel)
        return out
    commit = resolve(worktree, str(answer.get('commit') or ''))
    if commit is None:
        return None
    return exports_owed(worktree, commit, diff_files(worktree, commit))


def shared_exports(lines, owed, worktree, queue, branch):
    """(findings, the summary's words) of the SHARED_EXPORTS: lines against what the diff owes: owed, a line naming a
    whole request of the build service and the word passed; with queue, its answer the package's, a run of the
    entry that passed, made on the state of every owed file that the worktree holds"""
    findings = []
    if not owed:
        return [], 'shared_exports not owed (no code of sgcl/, src/ or tests/, no CMake file in the diff)'
    asked = '%s%s' % (owed[0], ' and %d more' % (len(owed) - 1) if len(owed) > 1 else '')
    good = []
    for ln in lines:
        m = SHARED_EXPORTS_FORM.match(ln.match.group('rest'))
        if not m:
            findings.append(('SHARED_EXPORTS', 'line %d: not `SHARED_EXPORTS: <request id> passed` (the whole id '
                                               'build_request.py prints)' % ln.number))
        elif not re.search(r'\bpassed\b', m.group('result')):
            findings.append(('SHARED_EXPORTS', 'line %d: the run did not pass (%s): fix what it names and run it '
                                               'again' % (ln.number, m.group('result'))))
        else:
            good.append((ln, m.group('request')))
    if not lines:
        findings.append(('SHARED_EXPORTS', 'the diff changes %s, which may change what the ctest shared_exports reads, '
                                           'and the file has no SHARED_EXPORTS: line (`SHARED_EXPORTS: <request id> '
                                           'passed`, a request of the build service with --ctest shared_exports on '
                                           'the final state)' % asked))
    if queue is None or not good:
        return findings, 'shared_exports owed by %s%s' % (asked, '' if queue is not None else
                                                           ' (its request not held: no --queue)')
    held = False
    for ln, rid in good:
        answer = read_answer(queue, rid)
        if answer is None:
            findings.append(('SHARED_EXPORTS', 'line %d: names the request %s, which the build service has not '
                                               'answered (no results/%s.json in its queue)' % (ln.number, rid, rid)))
            continue
        if answer.get('branch') != branch:
            findings.append(('SHARED_EXPORTS', 'line %d: the request %s is the package %s\'s, not %s\'s'
                             % (ln.number, rid, answer.get('branch'), branch)))
            continue
        runs = [st for st in answer.get('steps') or [] if isinstance(st, dict) and st.get('kind') == 'ctest'
                and st.get('test') == EXPORTS_ENTRY]
        if answer.get('outcome') in ('refused', 'withdrawn') or not runs:
            findings.append(('SHARED_EXPORTS', 'line %d: the request %s ran no ctest %s'
                             % (ln.number, rid, EXPORTS_ENTRY)))
            continue
        if not all(st.get('ok') and st.get('passed', st.get('exit') == 0) for st in runs):
            findings.append(('SHARED_EXPORTS', 'line %d: the request %s ran %s and it failed'
                             % (ln.number, rid, EXPORTS_ENTRY)))
            continue
        later = carried_since(worktree, answer, owed)
        if later is None:
            findings.append(('SHARED_EXPORTS', 'line %d: the request %s names no state of the worktree (no files '
                                               'carried, no commit)' % (ln.number, rid)))
            continue
        if later:
            findings.append(('SHARED_EXPORTS', 'line %d: the request %s ran on another state of %s than the '
                                               'worktree\'s: run it again on the final state'
                             % (ln.number, rid, ', '.join(later[:3]) + (' and %d more' % (len(later) - 3)
                                                                       if len(later) > 3 else ''))))
            continue
        held = True
    return findings, 'shared_exports owed by %s%s' % (asked, ', its run held' if held else '')


def list_x86_targets(tree):
    """--x86-targets: the work list of the machine that builds and runs x86-64, one line a function, then the files
    it cannot read, then the count; exit 0, or 2 for a file it cannot read (the list is then incomplete and says so)
    or a directory with neither sgcl/ nor src/"""
    if not any(os.path.isdir(os.path.join(tree, top)) for top in ('sgcl', 'src')):
        sys.stderr.write('progress_check: %s has neither sgcl/ nor src/\n' % tree)
        return 2
    listed, unplaced, unread = x86_work_list(tree)
    for t in listed:
        print('%s:%d %s %s' % (t.path, t.line, t.name or '(a name the tool cannot read)', t.spelling))
    for t in unplaced:
        print('%s:%d %s %s (a spelling the tool cannot place: not counted as x86)'
              % (t.path, t.line, t.name or '(a name the tool cannot read)', t.spelling))
    for path, why in unread:
        print('%s (not read: %s; its functions are missing from the list)' % (path, why))
    per = collections.Counter(t.spelling for t in listed)
    print('progress_check: %d %s under an x86 target in sgcl/ and src/ (%s); %d under a spelling the tool cannot '
          'place%s' % (len(listed), 'function' if len(listed) == 1 else 'functions',
                       ', '.join('%s %d' % (s, per[s]) for s in sorted(per)) or 'none', len(unplaced),
                       '; %d %s not read: the list is incomplete' % (len(unread), 'file' if len(unread) == 1
                                                                      else 'files') if unread else ''))
    return 2 if unread else 0


def main(argv=None):
    started = time.time()
    ap = argparse.ArgumentParser(description='The answers of a progress file to RULES sections 8 and 12.')
    ap.add_argument('--progress', help='the progress file')
    ap.add_argument('--base', help='the base commit of the branch')
    ap.add_argument('--worktree', default='.', help='the worktree of the branch (default: the current directory)')
    ap.add_argument('--lint-json', nargs=2, metavar=('BASE_JSON', 'TIP_JSON'),
                    help='two outputs of tools/rules_lint.py --json, of the base and of the tip')
    ap.add_argument('--queue', help='the build service\'s queue: the requests the OLDCODE:, FUZZ:, SELF-CHECK, AB: and '
                                    'SIMD: lines name held to their answers there (DESIGN 1461, 1637)')
    ap.add_argument('--x86-targets', action='store_true',
                    help='list the functions of sgcl/ and src/ of the tree --worktree names that stand under an x86 '
                         'target (the files as they stand; no progress file, no git)')
    try:
        a = ap.parse_args(argv)
    except SystemExit as e:
        return 2 if e.code else 0
    if a.x86_targets:
        if a.progress or a.base or a.lint_json or a.queue:
            sys.stderr.write('progress_check: --x86-targets takes no --progress, --base, --lint-json or --queue\n')
            return 2
        return list_x86_targets(a.worktree)
    if not a.progress or not a.base:
        sys.stderr.write('progress_check: --progress and --base are required (or --x86-targets)\n')
        return 2
    try:
        rc, top, err = git(a.worktree, 'rev-parse', '--show-toplevel')
        if rc != 0:
            raise BadCall('%s is not a git worktree: %s' % (a.worktree, err.strip()))
        worktree = top.strip()
        base = resolve(worktree, a.base)
        if base is None:
            raise BadCall('%s is no commit of %s' % (a.base, worktree))
        try:
            with open(a.progress, encoding='utf-8', errors='replace') as f:
                text = f.read()
        except OSError as e:
            raise BadCall('cannot read %s: %s' % (a.progress, e))
        lint = (read_lint(a.lint_json[0]), read_lint(a.lint_json[1])) if a.lint_json else None
        branch = None
        if a.queue:
            if not os.path.isdir(os.path.join(a.queue, 'results')):
                raise BadCall('%s is not a queue of the build service (no results/)' % a.queue)
            # the package: the worktree's branch, else (a detached copy) the progress file's name
            rc, out, _ = git(worktree, 'rev-parse', '--abbrev-ref', 'HEAD')
            branch = out.strip() if rc == 0 and out.strip() not in ('', 'HEAD') else \
                os.path.splitext(os.path.basename(a.progress))[0]
        files = diff_files(worktree, base)
        sides = added_sides(worktree, base, files)
        findings = check(text, files, sides, base, worktree, lint, a.queue, branch)
        drop, drop_words = drop_cover(worktree, files)
        findings += drop
        exports, exports_words = shared_exports([ln for ln in read_forms(text) if ln.form == 'SHARED_EXPORTS'],
                                                exports_owed(worktree, base, files), worktree, a.queue, branch)
        findings += exports
    except BadCall as e:
        sys.stderr.write('progress_check: %s\n' % e)
        return 2
    for form, what in findings:
        print('progress_check: %s: %s' % (form, what))
    print('progress_check: %d %s, %d files in the diff against %s, %.2f s%s%s; %s' % (
        len(findings), 'finding' if len(findings) == 1 else 'findings', len(files), base[:9], time.time() - started,
        '' if a.lint_json else '; the rules lint\'s information findings not checked (no --lint-json)',
        '' if a.queue else '; the build service\'s requests not checked (no --queue)', drop_words + '; ' + exports_words))
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main())
