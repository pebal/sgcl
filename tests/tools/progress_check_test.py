#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/progress_check.py (DESIGN 747, 1461).

Three scratch git repositories (a fourth, `includes`, a fifth, `x86`, and a sixth, `macros`, below), each from the same
base tree (a public header
sgcl/core/widget.h, a detail header, src/core/widget.cpp, a page under docs/,
two fuzz harnesses under tests/core/fuzz/):

  full     a commit that changes the header, adds a function under
           SGCL_TARGET_ARM64_CRYPTO to src/ (and a #define naming
           SGCL_TARGET_, which declares no function) and deletes the harness
           old_fuzz.cpp; then, uncommitted, a changed harness widget_fuzz.cpp
           and a changed page; and an untracked src/core/widget_simd.cpp with
           a function under __attribute__((target(...)))
  header   a commit that changes a comment of the public header alone
  comment  an uncommitted change of a comment in src/ alone

and the fixtures of tests/tools/progress_check/, whose `@BASE@` is replaced by
the repository's base commit:

  complete.txt           against full: every form answered (exit 0)
  missing_12_7.txt       against full: SELF-CHECK 12.7 missing
  ab_no_peak.txt         against full: an AB: line without maxrss or peak
  fixes_no_oldcode.txt   against full: a FIXES: line without its OLDCODE:
  header_no_compile.txt  against header: a header touched and no COMPILE:
  ab_none.txt            against comment: no hot path, `AB: none: <why>` (exit 0)
  ab_none.txt            against includes, a fourth repository (three harnesses with includes,
                         then uncommitted: a_fuzz.cpp with its includes respelled alone,
                         b_fuzz.cpp respelled and one more line changed, c_fuzz.cpp
                         with an include naming another header): FUZZ: asked for b and c,
                         not for a (DESIGN 1026)

then variants of complete.txt made here (an answer naming nothing, n/a
without a reason, a SIMD: line of the untracked file and a FUZZ: line of the
uncommitted harness removed, a run under 60 s, no DOCS FACTS:, no AB:, no
ASSERTED:, an `ASSERTED: none` without its reason and one without its result
(DESIGN 768), a BASE:
of another commit, one not on the first line, none and two; an AB: line
without the figure of its peak, without its load, its time, base and new;
SELF-CHECK 12.14, a COMPILE: and a SIMD: without figures, an empty FIXES:, a
malformed OLDCODE:; ESCAPED: (DESIGN 1038) left out for an OLDCODE: on the
base, left out for one on a commit of the branch after the base (no finding),
two OLDCODE: lines on the base and one ESCAPED:, two with the second on the
branch (no finding), each of its four parts empty and a line not in its
form; ab_none.txt holds neither FIXES: nor ESCAPED:), the --lint-json step over
lint_base.json and lint_tip.json (a moved R1 and P1 are not new; a new R1 not
named in 12.9 is a finding, named by a line range it is not; the new P1 is
named in 12.10; the new S2 is asked in 12.12), the information codes over
lint_info_base.json and lint_info_tip.json (DESIGN 1043 item 7: V8 not named,
named under another point, named in 12.12; Q7, a code the tool's table does not
name, in any of 12.8-12.12; the gate code C1's new row never asked; a run
without --lint-json says so on its summary line), and the bad calls (exit 2;
a lint JSON whose rows carry no state among them; --x86-targets over a
directory with neither sgcl/ nor src/, and beside --progress).

`untested` (DESIGN 1444, 1445) against a fifth repository, `x86`: a commit adding
src/core/widget_x86.cpp and a detail header with functions under
SGCL_TARGET_X86_WIDE, under a literal target("avx2,bmi2"), declared in the
header and defined in the source, declared alone under SGCL_TARGET_X86_AES,
under SGCL_TARGET_ARM64_CRYPTO and under target("aes") (a name of both
architectures, which the tool cannot place); x86_untested.txt answers it with
untested x86 lines beside measured ones (exit 0), and its variants: untested on
the arm64 function, alone and on a line beside an x86 one; on the unplaced
one; untested in scalar alone and in simd alone; kept scalar on an untested
line; std untested beside two figures; an untested line naming no function of
the diff; round 1: a note holding the word scalar, untested under a macro
whose target is no literal, a line missing for the function of the file's own
macro; round 2: untested under a macro one file defines per architecture
(an #if pair, both orders). Then --x86-targets over the x86 repository (the list, the declaration
and definition once, the declaration alone, macros of the source and of the
header, noinline beside target, an attribute after the declarator, the
unplaced functions apart, the count; the arm64 function, a #define, a comment
and the always_inline helpers not listed; the #if-pair macros apart; a
function after [[deprecated]] and one after __attribute__((visibility)),
named and listed once), over full (arm64 targets alone:
none) and over `listing` (a lambda's attribute without a name; a file of mode
000 named, exit 2).

Round 3 (R2-D1 and its class), against a sixth repository, `macros`: a function
under each way a macro's target may differ between the branches of an #if or
hide from a reader of lines (MACROS_SOURCE: a cpu.h macro, a chain of the
file's own, a target beside other words or another target, #undef and a second
#define, a definition continued over lines, a function-like macro, the header
and the file, an empty branch, a name no #define defines, a default under
#ifndef, a cpu.h name defined again, [[gnu::target]], a helper beside a
target, a block comment, a name defined through itself), each with its x86-only
form where it has one. macros_untested.txt passes with untested lines for the
five x86 ones (MACROS_X86); untested is refused for each of the seventeen
unplaced ones (MACROS_UNPLACED) and for the arm64 helper-and-target pair; that
pair's function and the continued macro's ask one line each; an untested line
for the function under the undefined name names nothing; --x86-targets lists
the five and the seventeen apart, and not the function whose attribute stands
in a block comment.

DESIGN 1461, against a seventh repository, `answers` (branch answers-pkg): a
commit adding a std hash table (its include and a member), a memcpy and two
memsets to src/ (one on a line of digit separators, fix round 1), beside the
same names in a comment, a literal, a block comment and its continuation
line, copy_bytes, and a test file outside sgcl/ and src/. Its complete file
(ANSWERS_TEXT) passes; `n/a` of 12.2 and of 12.13 refused, naming the lines;
a call left unnamed, the separators' one too; a range naming two; a true
`n/a` beside them and on the first repository. Reasons of two words, one
letter, punctuation alone, one word over again (in two cases) refused, three
words and one holding a figure accepted; `AB: none:` and `ASSERTED: none:` of
one word; the review's sample (design-review-N, N.10: every answer `n/a: x`)
reduced to this diff. With lint_g2_base.json and lint_g2_tip.json: two new G2
rows (one NEW, one marked) refute 12.3's `n/a`, named they pass, one named at
a wrong line is a finding, a moved row is not new; without --lint-json G2 is
not asked. With --queue over a scratch queue of the build service's answers:
an old-code run failing on the named test and on a pattern passes, one where
the named test did not fail, one that passed, a request with no answer and
another package's are findings, a build alone and a shortened id are not
read further, nor are its other steps; an old-code test the log prints as
failed past the answer's own list passes, one in neither is a finding; a run
ended at its cap (a hang) passes a test its filter takes, not another; a
run a signal ended (package 1540) passes the test it ended in (by name and
pattern) and one that failed before it, and refuses one that passed before
it, one that never started (alone and beside the ended one), a signal in
static initialisation, one after the last test, one after a test whose end
line is glued to its output (fix round 1) and a brief log; a
refused request is a finding; a harness built passes (by its name or its
path), another harness and one not built are findings; a SELF-CHECK request
that passed and one that failed a step its answer does not name pass, one
that failed the check its answer names is a finding, and so is each check
an answer names that none of its requests ran (fix round 1), one of two
requests running it passing; without --queue
nothing is held and the summary says so; a detached worktree takes the
package from the progress file's name.

DESIGN 1615 point 1 (f), the drop table's cover, against an eighth repository, `drop`, holding a stand-in of
tools/drop_unclosed.py (DROP_STAND_IN: the real script's command line and lines; its own tables would be stale in a
scratch tree), sgcl/core/pump.h with close() and its row: a public header given close() with no row (a DROP finding
naming the type, its place and the path that asked), with its row (clean, asked by two paths), a type that lost
close() (its row stale), a header under detail/ (asked, clean), a diff of src/ alone (not asked: the summary says
so), the table deleted (the script ends by a traceback with status 1 and names no problem: a finding), a worktree
without the script (not checked, no finding, the summary says so).

DESIGN 1637, against the answers repository: its file with an AB: and a SIMD:
line that name a passed apple-release --measure request (`seat <id>`) passes
with --queue; each line without an id is a finding, with and without --queue,
and so is a shortened id; a bare id passes, a package's name in the id is no
field of the line, a Go figure beside the sides asks no request; without
--queue an unanswered id passes and the summary says so; with --queue a
request with no answer, another package's, one of agent-release, one naming
no preset, a refused one, a reviewer's probe, one that handed nothing over and
one that handed over a fuzz harness alone are findings on both lines; a hand-
over of one program, side A alone and the sides of two programs are findings on
the AB: line alone; side A alone and the old code alone are findings on the
SIMD: line, whose request is of the package's composition (fix round 1, D1),
the new code of an old-code pair passing; two requests pass where one holds both sides and are one
finding where neither does. The fixtures' measured lines name the request
FIXTURE_SEAT, which no case with --queue reads. Every expected finding is
compared as the exact list of lines the tool prints.

  tests/tools/progress_check_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
FIXTURES = os.path.join(HERE, 'progress_check')
# the request a measured AB: or SIMD: line of the fixtures names (DESIGN 1637); held to an answer only in the cases
# with --queue below, so its form alone counts there
FIXTURE_SEAT = ' seat 01797000000000000000-widget-scan-7'

BASE_FILES = {
    'README.md': '# a scratch tree\n',
    'sgcl/core/widget.h': '#pragma once\nnamespace sgcl {\n    // scan: reads the bytes of a text\n'
                          '    struct widget {\n        static int scan(const char* p, unsigned long n) noexcept;\n'
                          '    };\n}\n',
    'sgcl/core/detail/widget_impl.h': '#pragma once\n',
    'src/core/widget.cpp': '// SGCL: a fixture\n// the scan\n#include <sgcl/core/widget.h>\n'
                           'int sgcl::widget::scan(const char* p, unsigned long n) noexcept {\n'
                           '    int c = 0;\n    for (unsigned long i = 0; i <= n; ++i) c += p[i];\n    return c;\n}\n',
    'docs/sgcl/core/widget/README.md': '# sgcl::widget\n\nA widget.\n',
    'tests/core/fuzz/widget_fuzz.cpp': '// a harness\n',
    'tests/core/fuzz/old_fuzz.cpp': '// a harness the package deletes\n',
}

failures = []


def git(repo, *args):
    r = subprocess.run(['git', '-C', repo, '-c', 'user.name=progress-check-test', '-c',
                        'user.email=progress-check-test@example.invalid', '-c', 'commit.gpgsign=false'] + list(args),
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('git %s: %s' % (' '.join(args), r.stderr))
    return r.stdout.strip()


def write(repo, rel, text):
    path = os.path.join(repo, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        f.write(text)


def make_repo(root, name):
    repo = os.path.join(root, name)
    os.makedirs(repo)
    git(repo, 'init', '-q')
    for rel, text in BASE_FILES.items():
        write(repo, rel, text)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'base')
    return repo, git(repo, 'rev-parse', 'HEAD')


def make_full(root):
    repo, base = make_repo(root, 'full')
    write(repo, 'sgcl/core/widget.h', BASE_FILES['sgcl/core/widget.h'].replace(
        '    };\n', '        static int count(const char* p, unsigned long n) noexcept;\n    };\n'))
    write(repo, 'src/core/widget.cpp', BASE_FILES['src/core/widget.cpp'].replace('i <= n', 'i < n') +
          '#define SGCL_TARGET_FAKE __attribute__((target("+crc")))\n'
          'SGCL_TARGET_ARM64_CRYPTO\n'
          'static int widget_scan_neon(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n')
    os.remove(os.path.join(repo, 'tests/core/fuzz/old_fuzz.cpp'))
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'the scan stops at the end; a NEON scan')
    write(repo, 'tests/core/fuzz/widget_fuzz.cpp', '// a harness\n// changed, not committed\n')
    write(repo, 'docs/sgcl/core/widget/README.md', '# sgcl::widget\n\nA widget; scan reads n bytes.\n')
    write(repo, 'src/core/widget_simd.cpp', '// SGCL: a fixture, untracked\n__attribute__((target("+crc")))\n'
                                            'static unsigned crc_block(const unsigned char* p, unsigned long n) '
                                            'noexcept {\n    return p[n];\n}\n')
    return repo, base


def make_header(root):
    repo, base = make_repo(root, 'header')
    write(repo, 'sgcl/core/widget.h', BASE_FILES['sgcl/core/widget.h'].replace(
        '// scan: reads the bytes of a text', '// scan: reads the n bytes of a text, never past them'))
    git(repo, 'commit', '-q', '-am', 'a comment of the header')
    return repo, base


def make_comment(root):
    repo, base = make_repo(root, 'comment')
    write(repo, 'src/core/widget.cpp', BASE_FILES['src/core/widget.cpp'].replace('// the scan', '// the scan of n'))
    return repo, base


HARNESS_HEAD = ('#include "../../../sgcl/core/widget.h"\n'
                '#include "sgcl/core/detail/widget_impl.h"   // the impl\n'
                '#include <cstdint>\n'
                'int f(const uint8_t* p, unsigned long n) { return n ? p[0] : 0; }\n')


def make_includes(root):
    """Three harnesses with includes in the base; then, uncommitted, a_fuzz.cpp with its includes respelled
    from the root in angle brackets alone (no FUZZ: line asked, DESIGN 1026), b_fuzz.cpp respelled and one more
    line changed, c_fuzz.cpp with an include naming another header (both asked)"""
    repo, _ = make_repo(root, 'includes')
    for name in ('a', 'b', 'c'):
        write(repo, 'tests/core/fuzz/%s_fuzz.cpp' % name, HARNESS_HEAD)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'three harnesses')
    base = git(repo, 'rev-parse', 'HEAD')
    respelled = (HARNESS_HEAD.replace('"../../../sgcl/core/widget.h"', '<sgcl/core/widget.h>')
                 .replace('"sgcl/core/detail/widget_impl.h"', '<sgcl/core/detail/widget_impl.h>'))
    write(repo, 'tests/core/fuzz/a_fuzz.cpp', respelled)
    write(repo, 'tests/core/fuzz/b_fuzz.cpp', respelled.replace('return n ? p[0] : 0;', 'return n ? p[n - 1] : 0;'))
    write(repo, 'tests/core/fuzz/c_fuzz.cpp', respelled.replace('<sgcl/core/widget.h>', '<sgcl/core/detail/widget_impl.h>'))
    return repo, base


X86_HEADER = ('#pragma once\n'
              '#define SGCL_TARGET_X86_FAKE __attribute__((target("avx2")))\n'
              'SGCL_TARGET_X86_WIDE\n'
              'int widget_sum_avx2(const char* p, unsigned long n) noexcept;\n'
              'SGCL_TARGET_X86_AES\n'
              'void widget_decl_only_x86(unsigned char* block) noexcept;\n'
              '#define WIDGET_WIDE __attribute__((target("avx2")))\n'
              '#define WIDGET_INLINE \\\n    __attribute__((target("avx2"), always_inline))\n'
              '__attribute__((visibility("default"))) SGCL_TARGET_X86_AES void widget_vis_x86(unsigned char* b) '
              'noexcept;\n')
X86_SOURCE = ('// SGCL: a fixture, the target functions of x86-64 beside one of arm64\n'
              '#include <sgcl/core/detail/widget_impl.h>\n'
              '// SGCL_TARGET_X86_WIDE named in a comment declares nothing\n'
              'SGCL_TARGET_X86_WIDE\n'
              'static int widget_scan_avx2(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              '__attribute__((target("avx2,bmi2")))\n'
              'static int widget_count_avx2(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              'SGCL_TARGET_X86_WIDE int widget_sum_avx2(const char* p, unsigned long n) noexcept {\n'
              '    return p[n];\n}\n'
              'SGCL_TARGET_ARM64_CRYPTO\n'
              'static int widget_scan_crc(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              '__attribute__((target("aes")))\n'
              'static int widget_mix_aes(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              '#define LOCAL_X86 __attribute__((target("ssse3")))\n'
              'LOCAL_X86 int widget_local_ssse3(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              'WIDGET_WIDE int widget_header_avx2(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              'WIDGET_INLINE inline int widget_helper_avx2(int x) noexcept {\n    return x;\n}\n'
              '#define WIDGET_ODD __attribute__((target(WIDGET_FEATURES)))\n'
              'WIDGET_ODD int widget_odd(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              '__attribute__((noinline, target("sse4.2"))) int widget_noinline_sse42(const char* p, unsigned long n) '
              'noexcept {\n    return p[n];\n}\n'
              '__attribute__((target("avx2"), always_inline)) inline int widget_literal_helper(int x) noexcept {\n'
              '    return x;\n}\n'
              'int widget_after_avx2(const char* p, unsigned long n) SGCL_TARGET_X86_WIDE;\n'
              '#if defined(__aarch64__)\n#define TEXT_TARGET __attribute__((target("+crc")))\n'
              '#else\n#define TEXT_TARGET __attribute__((target("sse4.2")))\n#endif\n'
              'TEXT_TARGET int widget_scan_both(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              '#if defined(__x86_64__)\n#define TEXT_TARGET2 __attribute__((target("sse4.2")))\n'
              '#else\n#define TEXT_TARGET2 __attribute__((target("+crc")))\n#endif\n'
              'TEXT_TARGET2 int widget_scan_both2(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n'
              '[[deprecated("x")]] SGCL_TARGET_X86_WIDE int widget_dep_avx2(const char* p, unsigned long n) noexcept {\n'
              '    return p[n];\n}\n'
              '__attribute__((visibility("default"))) SGCL_TARGET_X86_AES void widget_vis_x86(unsigned char* b) '
              'noexcept {\n    b[0] = 0;\n}\n')


MACROS_HEADER = '#pragma once\n#define HEADER_PAIR SGCL_TARGET_ARM64_CRYPTO\n'


def macro_function(spelling, name):
    return '%s int %s(const char* p, unsigned long n) noexcept {\n    return p[n];\n}\n' % (spelling, name)


def if_pair(name, first, second, condition='defined(__aarch64__)'):
    return '#if %s\n#define %s%s\n#else\n#define %s%s\n#endif\n' % (condition, name, first, name, second)


SSE42 = ' __attribute__((target("sse4.2")))'
MACROS_SOURCE = (
    '// SGCL: a fixture, the ways a macro\'s target may differ between the branches of an #if (DESIGN 1445)\n'
    '#include <sgcl/core/detail/widget_impl.h>\n'
    + if_pair('CPU_PAIR', ' SGCL_TARGET_ARM64_CRYPTO', SSE42) + macro_function('CPU_PAIR', 'macro_cpu_pair')
    + '#define CPU_X86 SGCL_TARGET_X86_WIDE\n' + macro_function('CPU_X86', 'macro_cpu_x86')
    + '#define LOCAL_ARM __attribute__((target("+crc")))\n#define LOCAL_SSE' + SSE42 + '\n'
    + if_pair('CHAIN_PAIR', ' LOCAL_ARM', SSE42) + macro_function('CHAIN_PAIR', 'macro_chain_pair')
    + '#define CHAIN_X86 LOCAL_SSE\n#define CHAIN_X86_2 CHAIN_X86\n' + macro_function('CHAIN_X86_2', 'macro_chain_x86')
    + if_pair('TEXT_PAIR', ' SGCL_TARGET_ARM64_CRYPTO inline', SSE42 + ' inline')
    + macro_function('TEXT_PAIR', 'macro_text_pair')
    + '#define TWO_TARGETS' + SSE42 + ' SGCL_TARGET_ARM64_CRYPTO\n' + macro_function('TWO_TARGETS', 'macro_two_targets')
    + '#define TEXT_X86 SGCL_TARGET_X86_WIDE inline\n' + macro_function('TEXT_X86', 'macro_text_x86')
    + '#define REDEFINED' + SSE42 + '\n' + macro_function('REDEFINED', 'macro_redefined_sse')
    + '#undef REDEFINED\n#define REDEFINED SGCL_TARGET_ARM64_CRYPTO\n' + macro_function('REDEFINED', 'macro_redefined_crc')
    + if_pair('CONTINUED_PAIR', ' \\\n    SGCL_TARGET_ARM64_CRYPTO', SSE42)
    + macro_function('CONTINUED_PAIR', 'macro_continued_pair')
    + '#define CONTINUED_X86 \\\n   ' + SSE42 + '\n' + macro_function('CONTINUED_X86', 'macro_continued_x86')
    + '#define FUNCTION_LIKE(features) __attribute__((target(features)))\n'
    + macro_function('FUNCTION_LIKE("sse4.2")', 'macro_function_like')
    + '#define HEADER_PAIR' + SSE42 + '\n' + macro_function('HEADER_PAIR', 'macro_header_pair')
    + if_pair('EMPTY_PAIR', SSE42, '', 'defined(__x86_64__)') + macro_function('EMPTY_PAIR', 'macro_empty_pair')
    + macro_function('NEVER_DEFINED', 'macro_never_defined')
    + if_pair('UNKNOWN_PAIR', ' NEVER_DEFINED', SSE42) + macro_function('UNKNOWN_PAIR', 'macro_unknown_pair')
    + '#ifndef GUARDED\n#define GUARDED' + SSE42 + '\n#endif\n' + macro_function('GUARDED', 'macro_guarded')
    + '#undef SGCL_TARGET_X86_SHA\n#define SGCL_TARGET_X86_SHA __attribute__((target("+crc")))\n'
    + macro_function('SGCL_TARGET_X86_SHA', 'macro_cpu_redefined')
    + if_pair('GNU_PAIR', ' [[gnu::target("+crc")]]', SSE42) + macro_function('GNU_PAIR', 'macro_gnu_pair')
    + if_pair('HELPER_X86', ' SGCL_INLINE_X86_WIDE', ' SGCL_TARGET_X86_WIDE inline', 'defined(__AVX2__)')
    + macro_function('HELPER_X86', 'macro_helper_x86')
    + if_pair('HELPER_MIXED', ' SGCL_INLINE_ARM64_CRYPTO', ' SGCL_TARGET_X86_WIDE inline')
    + macro_function('HELPER_MIXED', 'macro_helper_mixed')
    + if_pair('HELPER_ARM64', ' SGCL_INLINE_ARM64_CRYPTO', ' SGCL_TARGET_ARM64_CRYPTO inline', 'defined(__ARM_FEATURE_AES)')
    + macro_function('HELPER_ARM64', 'macro_helper_arm64')
    + if_pair('COMMENT_PAIR', ' /* the crc */ SGCL_TARGET_ARM64_CRYPTO', SSE42)
    + macro_function('COMMENT_PAIR', 'macro_comment_pair')
    + '#define SELF_A SELF_B\n#define SELF_B SELF_A' + SSE42 + '\n' + macro_function('SELF_A', 'macro_self')
    + macro_function('/* SGCL_TARGET_X86_WIDE */', 'macro_in_comment'))
# (DESIGN 1445, fix round 3) the functions placed x86 and their spellings: every definition of the name is x86
MACROS_X86 = (
    ('macro_cpu_x86', 'CPU_X86 (SGCL_TARGET_X86_WIDE)'),
    ('macro_chain_x86', 'CHAIN_X86_2 (CHAIN_X86 (LOCAL_SSE (target("sse4.2"))))'),
    ('macro_text_x86', 'TEXT_X86 (SGCL_TARGET_X86_WIDE)'),
    ('macro_continued_x86', 'CONTINUED_X86 (target("sse4.2"))'),
    ('macro_helper_x86', 'HELPER_X86 (SGCL_INLINE_X86_WIDE | SGCL_TARGET_X86_WIDE)'))
# the functions not placed and why: a definition of another place, of none, or one the tool cannot resolve
MACROS_UNPLACED = (
    ('macro_cpu_pair', 'CPU_PAIR (defined to different targets)'),
    ('macro_chain_pair', 'CHAIN_PAIR (defined to different targets)'),
    ('macro_text_pair', 'TEXT_PAIR (defined to different targets)'),
    ('macro_two_targets', 'TWO_TARGETS (two targets in one definition)'),
    ('macro_redefined_sse', 'REDEFINED (defined to different targets)'),
    ('macro_redefined_crc', 'REDEFINED (defined to different targets)'),
    ('macro_continued_pair', 'CONTINUED_PAIR (defined to different targets)'),
    ('macro_function_like', 'FUNCTION_LIKE (a function-like macro)'),
    ('macro_header_pair', 'HEADER_PAIR (defined to different targets)'),
    ('macro_empty_pair', 'EMPTY_PAIR (defined to different targets)'),
    ('macro_unknown_pair', 'UNKNOWN_PAIR (defined to different targets)'),
    ('macro_guarded', 'GUARDED (a default under #ifndef GUARDED, which a definition the tool does not read may '
                      'replace)'),
    ('macro_cpu_redefined', 'SGCL_TARGET_X86_SHA (defined to different targets)'),
    ('macro_gnu_pair', 'GNU_PAIR (defined to different targets)'),
    ('macro_helper_mixed', 'HELPER_MIXED (defined to different targets)'),
    ('macro_comment_pair', 'COMMENT_PAIR (defined to different targets)'),
    ('macro_self', 'SELF_A (SELF_B (defined through itself))'))


def make_macros(root):
    """A commit that adds MACROS_SOURCE and MACROS_HEADER (DESIGN 1445, fix round 3): a function under each way a
    macro's target may differ between the branches of an #if or hide from a reader of lines, the x86-only form of
    each beside it (MACROS_X86, MACROS_UNPLACED); a helper and a target of arm64 (HELPER_ARM64, the shape of
    SGCL_GCM_SHORT), a name no #define defines (NEVER_DEFINED) and an attribute in a block comment"""
    repo, base = make_repo(root, 'macros')
    write(repo, 'sgcl/core/detail/widget_impl.h', MACROS_HEADER)
    write(repo, 'src/core/widget_macros.cpp', MACROS_SOURCE)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'the macro cases')
    return repo, base


def function_line(source, name):
    """The number of the line of source that declares name."""
    for n, line in enumerate(source.splitlines(), 1):
        if ' int %s(' % name in line:
            return n
    raise RuntimeError('no function %s' % name)


def make_x86(root):
    """A commit that adds the functions of X86_SOURCE and X86_HEADER: under SGCL_TARGET_X86_WIDE, under a literal x86
    target("avx2,bmi2"), declared in the header and defined in the source under one macro, declared alone under
    SGCL_TARGET_X86_AES, under SGCL_TARGET_ARM64_CRYPTO, and under target("aes"), a feature of both architectures
    that the tool cannot place; then (DESIGN 1445 round 1) under a macro the source defines (LOCAL_X86), under one
    the header defines (WIDGET_WIDE), under a helper macro with always_inline split over two lines (WIDGET_INLINE,
    no target), under a macro whose target is no literal (WIDGET_ODD, unplaced), under
    __attribute__((noinline, target(...))), under a literal helper with always_inline (no target), and an attribute
    after the declarator; then (round 2) two macros each defined per architecture in one #if pair, in both orders
    (unplaced), and attributes with parentheses of their own before the target ([[deprecated("x")]],
    __attribute__((visibility(...)))), whose function keeps its name"""
    repo, base = make_repo(root, 'x86')
    write(repo, 'sgcl/core/detail/widget_impl.h', X86_HEADER)
    write(repo, 'src/core/widget_x86.cpp', X86_SOURCE)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'the x86 scans')
    return repo, base


# DESIGN 1461: a diff that answers 12.2 and 12.13 by itself. src/core/answers.cpp adds a std hash table (its include
# and a member) and three libc byte calls, one on a line of digit separators (no character literal); the same names
# in a comment, a literal, a block comment and its continuation line, and copy_bytes, are none; the test file adds
# both too, outside sgcl/ and src/
ANSWERS_SOURCE = (
    '// SGCL: a fixture of what the diff answers by itself\n'
    '#include <unordered_map>\n'
    '// an unordered_map and std::hash in a comment, memcpy too\n'
    'static const char* names = "std::hash, unordered_set and memcpy in a literal";\n'
    'int seen_count(const int* p, unsigned long n) {\n'
    '    std::unordered_map<int, int> seen;\n'
    '    for (unsigned long i = 0; i < n; ++i) seen[p[i]] += 1;\n'
    '    return int(seen.size());\n'
    '}\n'
    'int first_word(const unsigned char* p) {\n'
    '    int v;\n'
    '    std::memcpy(&v, p, sizeof(int));\n'
    '    unsigned char b[16];\n'
    '    memset(b, 0, 16);\n'
    '    copy_bytes(b, p, 4);   // not a libc call\n'
    '    /* memmove in a block comment\n'
    '     * memmove on its continuation line */\n'
    '    return v + b[0] + names[0];\n'
    '}\n'
    'int separated(unsigned char* b) {\n'
    "    int x = 1'000; memset(b, 0, x); int y = 2'000;   // digit separators, no character literal\n"
    '    return x + y;\n'
    '}\n')
ANSWERS_TEST = ('// a test outside sgcl/ and src/\n'
                'std::unordered_map<int, int> counts;\n'
                'void copy_four(int* a, const int* b) { std::memcpy(a, b, 4); }\n')
ANSWERS_BRANCH = 'answers-pkg'

# its progress file: every point answered, 12.2 and 12.13 by the lines the diff adds
ANSWERS_TEXT = '''BASE: @BASE@
answers (a fixture of tests/tools/progress_check_test.py): a hash table and three byte calls added to src/
SELF-CHECK 12.1: n/a: nothing grows with the input
SELF-CHECK 12.2: src/core/answers.cpp:6 keys are the caller's ints, not input
SELF-CHECK 12.3: n/a: no parser of outside data
SELF-CHECK 12.4: n/a: no defect fixed here
SELF-CHECK 12.5: Answers_Tests.* in Release, once
SELF-CHECK 12.6: n/a: no page changed here
SELF-CHECK 12.7: AB: none, below
SELF-CHECK 12.8: n/a: no tracked word added
SELF-CHECK 12.9: n/a: no root added here
SELF-CHECK 12.10: n/a: no raw pointer added
SELF-CHECK 12.11: n/a: no destructor added
SELF-CHECK 12.12: n/a: no public signature changed
SELF-CHECK 12.13: src/core/answers.cpp:12 sizeof(int), src/core/answers.cpp:14 16 bytes; src/core/answers.cpp:21 x bytes
AB: none: the functions are new and reached by no caller
ASSERTED: none: no part of section 3 in the diff
SHARED_EXPORTS: 01794771255881680000-answers-pkg-44000 passed
'''
ANSWERS_EXPORTS = '01794771255881680000-answers-pkg-44000'


def make_answers(root):
    """A commit on the branch answers-pkg that adds ANSWERS_SOURCE and ANSWERS_TEST."""
    repo, base = make_repo(root, 'answers')
    git(repo, 'checkout', '-q', '-b', ANSWERS_BRANCH)
    write(repo, 'src/core/answers.cpp', ANSWERS_SOURCE)
    write(repo, 'tests/core/answers_test.cpp', ANSWERS_TEST)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'a hash table and three byte calls')
    return repo, base


# the build service's answers (tools/build_request.py's results/<id>.json, the fields the tool reads), by id; the
# logs of two old-code runs beside them in logs/: one whose answer lists its first failing lines alone (the service
# keeps 60), one ended at its cap
def seat_answers(logs):
    old_fail = {'kind': 'old_code', 'name': 'old code tests_core', 'exit': 1, 'expected': 'fail', 'ok': True,
                'failing': ['tests/core/answers.cpp:20: Failure', '[  FAILED  ] Answers_Tests.SeenCount (0 ms)',
                            '[  FAILED  ] Answers_Tests.FirstWord (1 ms)']}
    built = {'kind': 'build', 'name': 'build', 'exit': 0, 'ok': True, 'failing': []}
    return {
        'old': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [built, old_fail]},
        'passed': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            built, dict(old_fail, exit=0, ok=False, failing=[])]},
        'build': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [built]},
        'other': {'branch': 'other-pkg', 'outcome': 'ok', 'steps': [built, old_fail]},
        'fuzz': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            {'kind': 'fuzz', 'name': 'fuzz build answers_fuzz.cpp', 'program': '/seat/fuzz/answers_fuzz', 'exit': 0,
             'ok': True, 'seconds': 41.0, 'failing': []}]},
        'fuzz_failed': {'branch': ANSWERS_BRANCH, 'outcome': 'failed', 'steps': [
            {'kind': 'fuzz', 'name': 'fuzz build answers_fuzz.cpp', 'program': '', 'exit': 1, 'ok': False,
             'failing': ['answers_fuzz.cpp:3: error']}]},
        'check': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            {'kind': 'check', 'name': 'check rules_lint', 'exit': 0, 'ok': True, 'failing': []}]},
        'check_failed': {'branch': ANSWERS_BRANCH, 'outcome': 'failed', 'steps': [
            {'kind': 'check', 'name': 'check rules_lint', 'exit': 1, 'ok': False, 'failing': ['NEW B1']}]},
        'capped': {'branch': ANSWERS_BRANCH, 'outcome': 'failed', 'steps': [
            built, dict(old_fail, failing=old_fail['failing'][:2], log=os.path.join(logs, 'capped.log')),
            {'kind': 'check', 'name': 'check include_cleaner', 'exit': 1, 'ok': False, 'failing': ['unused']}]},
        'hung': {'branch': ANSWERS_BRANCH, 'outcome': 'failed', 'steps': [
            built, dict(old_fail, exit=-15, ok=False, timed_out=True, failing=[], log=os.path.join(logs, 'hung.log'))]},
        'refused': {'branch': ANSWERS_BRANCH, 'outcome': 'refused', 'steps': []},
        # package 1540: old-code runs a signal ended (exit -N, not at the cap), the log without --gtest_brief=1
        'signal': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            built, dict(old_fail, exit=-10, timed_out=False, failing=[], log=os.path.join(logs, 'signal.log'))]},
        'signal_init': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            built, dict(old_fail, exit=-11, timed_out=False, failing=[], log=os.path.join(logs, 'signal_init.log'))]},
        'signal_teardown': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            built, dict(old_fail, exit=-6, timed_out=False, failing=[],
                        log=os.path.join(logs, 'signal_teardown.log'))]},
        # the same with the log of today's service (--gtest_brief=1: no [ RUN      ] line), read as before
        'signal_brief': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            built, dict(old_fail, exit=-10, timed_out=False, failing=[], log=os.path.join(logs, 'signal_brief.log'))]},
        # fix round 1 (D1): a test's end line glued to its output, then an abort after the last test
        'signal_end_glued': {'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'steps': [
            built, dict(old_fail, exit=-6, timed_out=False, failing=[],
                        log=os.path.join(logs, 'signal_end_glued.log'))]},
    }


SEAT_LOGS = {
    'capped.log': '[==========] 40 tests ran.\n[  FAILED  ] Answers_Tests.SeenCount (0 ms)\n'
                  '[  FAILED  ] Answers_Tests.FirstWord (1 ms)\n[  FAILED  ] Answers_Tests.LateOne (2 ms)\n',
    'hung.log': '$ /seat/build/tests/tests_core --gtest_brief=1 --gtest_filter=Answers_Tests.Hangs\n'
                'build_seat: TIMEOUT: ended after the cap of 90 s\n',
    # gtest's own lines (googletest 1.17, no --gtest_brief): SeenCount passed, FirstWord failed, then a bus error in
    # DeepOnASmallStack; LateOne, which the filter takes after it, never started
    'signal.log': '$ /seat/build/tests/tests_core --gtest_filter=Answers_Tests.*\n'
                  'Note: Google Test filter = Answers_Tests.*\n'
                  '[==========] Running 4 tests from 1 test suite.\n'
                  '[----------] Global test environment set-up.\n'
                  '[----------] 4 tests from Answers_Tests\n'
                  '[ RUN      ] Answers_Tests.SeenCount\n'
                  '[       OK ] Answers_Tests.SeenCount (0 ms)\n'
                  '[ RUN      ] Answers_Tests.FirstWord\n'
                  'tests/core/answers.cpp:20: Failure\n'
                  'Expected equality of these values:\n'
                  '[  FAILED  ] Answers_Tests.FirstWord (1 ms)\n'
                  '[ RUN      ] Answers_Tests.DeepOnASmallStack\n',
    # a segmentation fault in static initialisation: gtest printed nothing
    'signal_init.log': '$ /seat/build/tests/tests_core --gtest_filter=Answers_Tests.DeepOnASmallStack\n',
    # an abort after every test ended (a static destructor)
    'signal_teardown.log': '$ /seat/build/tests/tests_core --gtest_filter=Answers_Tests.*\n'
                           'Note: Google Test filter = Answers_Tests.*\n'
                           '[==========] Running 1 test from 1 test suite.\n'
                           '[----------] Global test environment set-up.\n'
                           '[----------] 1 test from Answers_Tests\n'
                           '[ RUN      ] Answers_Tests.DeepOnASmallStack\n'
                           '[       OK ] Answers_Tests.DeepOnASmallStack (3 ms)\n'
                           '[----------] 1 test from Answers_Tests (3 ms total)\n\n'
                           '[----------] Global test environment tear-down\n'
                           '[==========] 1 test from 1 test suite ran. (3 ms total)\n'
                           '[  PASSED  ] 1 test.\n',
    # today's service, 01795272014371674000-fix-stencil-slog-kept-places-97400 in its form: nothing after the command
    # fix round 1 (D1): the test's output ends with no newline, so gtest writes its end line on the same line; an abort
    # after every test ended (the review's probe q_glued, in this test's names)
    'signal_end_glued.log': '$ /seat/build/tests/tests_core --gtest_filter=Answers_Tests.*\n'
                            'Note: Google Test filter = Answers_Tests.*\n'
                            '[==========] Running 1 test from 1 test suite.\n'
                            '[----------] Global test environment set-up.\n'
                            '[----------] 1 test from Answers_Tests\n'
                            '[ RUN      ] Answers_Tests.DeepOnASmallStack\n'
                            'progress: 100%[       OK ] Answers_Tests.DeepOnASmallStack (3 ms)\n'
                            '[----------] 1 test from Answers_Tests (3 ms total)\n\n'
                            '[----------] Global test environment tear-down\n'
                            '[==========] 1 test from 1 test suite ran. (3 ms total)\n'
                            '[  PASSED  ] 1 test.\n',
    'signal_brief.log': '$ /seat/build/tests/tests_core --gtest_brief=1 '
                        '--gtest_filter=Answers_Tests.DeepOnASmallStack\n',
}


def exports_checks(case, text, queue, q, ids, base, tip, src):
    """DESIGN 1615 point 5: the ctest shared_exports before READY, against the answers repository, whose commit
    changes the code of src/core/answers.cpp and of a test (owed); ANSWERS_TEXT names the request ANSWERS_EXPORTS"""
    run_step = {'kind': 'ctest', 'name': 'ctest shared_exports', 'test': 'shared_exports', 'exit': 0, 'ok': True,
                'passed': True, 'failing': []}

    # the files the request carried, as the service's answer names them (its composition: path and blob, against
    # its base)
    repo = os.path.dirname(queue)
    repo = os.path.join(repo, 'answers')
    carried = [{'path': rel, 'mode': '100644', 'blob': git(repo, 'hash-object', '--', rel)}
               for rel in ('src/core/answers.cpp', 'tests/core/answers_test.cpp')]

    def answer(rid, **over):
        body = dict({'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'base': base, 'steps': [run_step],
                     'composition': {'base': base, 'files': carried}}, **over)
        with open(os.path.join(queue, 'results', rid + '.json'), 'w') as f:
            json.dump(dict(body, id=rid), f)
        return rid

    line = 'SHARED_EXPORTS: %s passed' % ANSWERS_EXPORTS
    at = line_of(text, 'SHARED_EXPORTS:')
    answer(ANSWERS_EXPORTS)
    case('exports_held', text, [], q)
    owed = 'src/core/answers.cpp and 1 more'
    case('exports_missing', text.replace(line + '\n', ''),
         ['SHARED_EXPORTS: the diff changes %s, which may change what the ctest shared_exports reads, and the file '
          'has no SHARED_EXPORTS: line (`SHARED_EXPORTS: <request id> passed`, a request of the build service with '
          '--ctest shared_exports on the final state)' % owed])
    case('exports_not_the_form', text.replace(line, 'SHARED_EXPORTS: 0179-answers-pkg-1 passed'),
         ['SHARED_EXPORTS: line %d: not `SHARED_EXPORTS: <request id> passed` (the whole id build_request.py '
          'prints)' % at])
    case('exports_failed_written', text.replace(line, line.replace('passed', 'failed: 2 hidden')),
         ['SHARED_EXPORTS: line %d: the run did not pass (failed: 2 hidden): fix what it names and run it again' % at])

    def held(name, rid, finding):
        case(name, text.replace(ANSWERS_EXPORTS, rid), [finding % (at, rid)] if finding else [], q)

    held('exports_unanswered', '01794771255881680009-answers-pkg-44009',
         'SHARED_EXPORTS: line %d: names the request %s, which the build service has not answered (no '
         'results/01794771255881680009-answers-pkg-44009.json in its queue)')
    held('exports_other_package', answer('01794771255881680001-other-pkg-44001', branch='other-pkg'),
         'SHARED_EXPORTS: line %d: the request %s is the package other-pkg\'s, not answers-pkg\'s')
    held('exports_no_run', ids['build'], 'SHARED_EXPORTS: line %d: the request %s ran no ctest shared_exports')
    held('exports_refused', answer('01794771255881680002-answers-pkg-44002', outcome='refused', steps=[]),
         'SHARED_EXPORTS: line %d: the request %s ran no ctest shared_exports')
    held('exports_red', answer('01794771255881680003-answers-pkg-44003', outcome='failed',
                               steps=[dict(run_step, exit=8, ok=False, passed=False)]),
         'SHARED_EXPORTS: line %d: the request %s ran shared_exports and it failed')
    held('exports_before_the_change', answer('01794771255881680004-answers-pkg-44004',
                                             composition={'base': base, 'files': carried[1:]}),
         'SHARED_EXPORTS: line %d: the request %s ran on another state of src/core/answers.cpp than the worktree\'s: '
         'run it again on the final state')
    held('exports_other_blob', answer('01794771255881680006-answers-pkg-44006', composition={'base': base, 'files': [
        carried[0], dict(carried[1], blob='0' * 40)]}),
         'SHARED_EXPORTS: line %d: the request %s ran on another state of tests/core/answers_test.cpp than the '
         'worktree\'s: run it again on the final state')
    held('exports_no_state', answer('01794771255881680005-answers-pkg-44005', composition=None),
         'SHARED_EXPORTS: line %d: the request %s names no state of the worktree (no files carried, no commit)')
    held('exports_old_form', answer('01794771255881680007-answers-pkg-44007', composition=None, commit=tip), None)
    held('exports_old_form_before', answer('01794771255881680008-answers-pkg-44008', composition=None, commit=base),
         'SHARED_EXPORTS: line %d: the request %s ran on another state of src/core/answers.cpp, '
         'tests/core/answers_test.cpp than the worktree\'s: run it again on the final state')


def measured_checks(case, run_text, text, queue, q):
    """DESIGN 1637: the AB: and SIMD: lines with figures name the apple-release request of the build service their
    programs come from, `seat <id>`, against the answers repository (branch answers-pkg, a diff of src/); with --queue
    each request held to its answer. run_text(progress, extra) gives the tool's (status, findings, summary)."""
    def answer(rid, **over):
        body = dict({'branch': ANSWERS_BRANCH, 'outcome': 'ok', 'preset': 'apple-release', 'review_probe': False,
                     'steps': [{'kind': 'build', 'name': 'build on the tip alone (side A)', 'exit': 0, 'ok': True},
                               {'kind': 'build', 'name': 'build', 'exit': 0, 'ok': True}],
                     'handover': {'programs': {'A_bench_answers': {}, 'B_bench_answers': {}}}}, **over)
        with open(os.path.join(queue, 'results', rid + '.json'), 'w') as f:
            json.dump(dict(body, id=rid), f)
        return rid

    measure = answer('01797001000000000001-answers-pkg-51001')
    ab = 'AB: answers count 1 KB base 5.1/5.2 ns new 4.0/4.1 ns maxrss 3.2/3.2 MB load 8 seat %s' % measure
    simd = 'SIMD: count_neon scalar 3.0 ns simd 1.2 ns std none kept simd seat %s' % measure
    measured = text.replace('AB: none: the functions are new and reached by no caller', ab + '\n' + simd)
    nab, nsimd = line_of(measured, 'AB: answers'), line_of(measured, 'SIMD: count_neon')

    def both(name, rid, finding, ab_alone=False):
        """the two lines naming rid: the finding on each, or on the AB: line alone (a SIMD: line takes any program of
        the package's composition)"""
        findings = ['AB: ' + finding % (nab, rid)] + ([] if ab_alone else ['SIMD: ' + finding % (nsimd, rid)])
        case(name, measured.replace(measure, rid), findings, q)

    # a passed apple-release --measure request: both lines held (red on the base's tool, which reads `seat <id>` after
    # `kept simd` as no SIMD: line of its form)
    case('measured_held', measured, [], q)
    # 1. no request named: a finding with and without --queue, on each line; a shortened id names none
    for name, extra in (('measured_no_id', q), ('measured_no_id_without_queue', [])):
        case(name, measured.replace(' seat ' + measure, ''),
             ['AB: line %d: names no request of the build service (`seat <id>`: the whole id of the apple-release '
              'request whose programs it measured)' % nab,
              'SIMD: line %d: names no request of the build service (`seat <id>`: the whole id of the apple-release '
              'request whose programs it measured)' % nsimd], extra)
    case('measured_shortened_id', measured.replace(measure, '0179700100-answers-pkg-51001'),
         ['AB: line %d: names no request of the build service (`seat <id>`: the whole id of the apple-release '
          'request whose programs it measured)' % nab,
          'SIMD: line %d: names no request of the build service (`seat <id>`: the whole id of the apple-release '
          'request whose programs it measured)' % nsimd], q)
    # the id read where it stands, the word `seat` optional; a package's name in it is no field of the line
    case('measured_id_bare', measured.replace(' seat ' + measure, ' ' + measure), [], q)
    sneaky = answer('01797001000000000009-answers-new-load-9-pkg-51009', branch='answers-new-load-9-pkg')
    case('measured_id_not_a_field', measured.replace('base 5.1/5.2 ns new 4.0/4.1 ns', 'before 5.1/5.2 ns after '
                                                     '4.0/4.1 ns').replace(measure, sneaky),
         ['AB: line %d: no base, no new' % nab,
          'AB: line %d: the request %s is the package answers-new-load-9-pkg\'s, not answers-pkg\'s' % (nab, sneaky),
          'SIMD: line %d: the request %s is the package answers-new-load-9-pkg\'s, not answers-pkg\'s'
          % (nsimd, sneaky)], q)
    # 3. a figure of Go beside the library's sides asks no request of its own (an untested SIMD: line asks none at
    # all: x86_untested.txt's untested lines name none)
    case('measured_go_side', measured.replace('load 8 seat', 'go 4.4/4.5 ns load 8 seat'), [], q)
    # without --queue the request is not held: an id no answer has passes, the summary says so
    missing = '01797001000000000099-answers-pkg-51099'
    status, findings, summary = run_text(measured.replace(measure, missing), [])
    if status != 0 or findings or "the build service's requests not checked (no --queue)" not in summary:
        failures.append('measured_without_queue')
        print('FAIL measured_without_queue: exit %d, %s, %r' % (status, findings, summary))
    else:
        print('ok   measured_without_queue')

    # 2. with --queue: the request there, the package's, run, apple-release, no probe, a program handed over
    both('measured_unanswered', missing, 'line %d: names the request %s, which the build service has not answered (no '
                                         'results/' + missing + '.json in its queue)')
    both('measured_other_package', answer('01797001000000000002-other-pkg-51002', branch='other-pkg'),
         'line %d: the request %s is the package other-pkg\'s, not answers-pkg\'s')
    both('measured_agent_release', answer('01797001000000000003-answers-pkg-51003', preset='agent-release'),
         'line %d: the request %s was built with agent-release, not apple-release (every figure of time or memory '
         'comes from an apple-release build of the seat)')
    both('measured_no_preset', answer('01797001000000000004-answers-pkg-51004', preset=None),
         'line %d: the request %s was built with no preset named, not apple-release (every figure of time or memory '
         'comes from an apple-release build of the seat)')
    both('measured_refused', answer('01797001000000000005-answers-pkg-51005', outcome='refused', steps=[],
                                    handover=None),
         'line %d: the request %s was refused and ran nothing')
    both('measured_probe', answer('01797001000000000006-answers-pkg-51006', review_probe=True),
         'line %d: the request %s is a reviewer\'s probe, not a build of the package\'s composition')
    both('measured_not_built', answer('01797001000000000007-answers-pkg-51007', outcome='failed', handover=None),
         'line %d: the request %s handed over no program to measure (its build failed, or it named none: '
         '--measure, --hand or --probe)')
    both('measured_fuzz_only', answer('01797001000000000008-answers-pkg-51008',
                                      handover={'programs': {'answers_fuzz': {}}}),
         'line %d: the request %s handed over no program to measure (its build failed, or it named none: '
         '--measure, --hand or --probe)')
    # an AB: line's base and new are the two sides of one program; a SIMD: line takes a lone program of --hand
    sides = ('line %d: the request %s handed over no side A and side B of one program (A_<program> and B_<program>, '
             'the tip and the package: a --measure request)')
    hand = answer('01797001000000000010-answers-pkg-51010', handover={'programs': {'bench_answers': {}}})
    both('measured_hand_alone', hand, sides, ab_alone=True)
    side_a = answer('01797001000000000011-answers-pkg-51011', outcome='failed',
                    handover={'programs': {'A_bench_answers': {}}})
    case('measured_side_a_alone', measured.replace('load 8 seat ' + measure, 'load 8 seat ' + side_a),
         ['AB: ' + sides % (nab, side_a)], q)
    # fix round 1 (D1): a SIMD: line measures a function the diff adds, which side A (the tip) and the old code lack;
    # a failed --measure hands side A over alone (12 such answers in the live queue)
    own = ('line %d: the request %s handed over no program of the package\'s composition (B_<program>, '
           'new_<program>, or a --hand or --probe program: A_ is the tip alone, old_ the old code)')
    case('measured_simd_side_a_alone', measured.replace('kept simd seat ' + measure, 'kept simd seat ' + side_a),
         ['SIMD: ' + own % (nsimd, side_a)], q)
    old = answer('01797001000000000014-answers-pkg-51014', handover={'programs': {'old_tests_core': {}}})
    case('measured_simd_old_code_alone', measured.replace('kept simd seat ' + measure, 'kept simd seat ' + old),
         ['SIMD: ' + own % (nsimd, old)], q)
    case('measured_simd_new_code', measured.replace('kept simd seat ' + measure, 'kept simd seat ' + answer(
        '01797001000000000015-answers-pkg-51015', handover={'programs': {'old_tests_core': {}, 'new_tests_core': {}}})),
         [], q)
    both('measured_sides_of_two_programs', answer('01797001000000000012-answers-pkg-51012', handover={
        'programs': {'A_bench_answers': {}, 'B_bench_other': {}}}), sides, ab_alone=True)
    case('measured_two_requests', measured.replace('load 8 seat %s' % measure, 'load 8 seat %s seat %s'
                                                   % (hand, measure)), [], q)
    hand2 = answer('01797001000000000013-answers-pkg-51013', handover={'programs': {'bench_answers': {}}})
    case('measured_two_requests_no_sides', measured.replace('load 8 seat %s' % measure, 'load 8 seat %s seat %s'
                                                            % (hand, hand2)),
         ['AB: line %d: the requests %s, %s handed over no side A and side B of one program (A_<program> and '
          'B_<program>, the tip and the package: a --measure request)' % (nab, hand, hand2)], q)


def answers_checks(tool, root, full, full_base, complete):
    """The cases of DESIGN 1461 (item 3 of the package tool-text-lints), each both ways where it has two."""
    repo, base = make_answers(root)
    text = ANSWERS_TEXT.replace('@BASE@', base)
    tip = git(repo, 'rev-parse', 'HEAD')
    src = 'src/core/answers.cpp'

    def case(name, progress, findings, extra=()):
        expect(name, run(tool, root, repo, base, progress, extra), 1 if findings else 0, findings)

    def at(line):
        return '%s:%d' % (src, line_of(ANSWERS_SOURCE, line) if isinstance(line, str) else line)

    def no(progress, start):
        return line_of(progress, start)

    hashes = '%s, %s' % (at('#include <unordered_map>'), at('    std::unordered_map'))
    memcpy, memset = at('    std::memcpy'), at('    memset')
    separated = at("    int x = 1'000")
    case('answers', text, [])
    # 1. n/a refused where the diff answers the point itself; the answer of 12.13 names every added call
    na2 = text.replace("SELF-CHECK 12.2: src/core/answers.cpp:6 keys are the caller's ints, not input",
                       'SELF-CHECK 12.2: n/a: no keyed structure here')
    case('na_12_2_refused', na2,
         ['SELF-CHECK 12.2: line %d: n/a, but the diff adds unordered_ or std::hash at %s (a key from the input: '
          'KeyedHash or a sorted vector; else why not)' % (no(na2, 'SELF-CHECK 12.2:'), hashes)])
    na13 = text.replace('SELF-CHECK 12.13: src/core/answers.cpp:12 sizeof(int), src/core/answers.cpp:14 16 bytes; '
                        'src/core/answers.cpp:21 x bytes', 'SELF-CHECK 12.13: n/a: no byte copy added')
    case('na_12_13_refused', na13,
         ['SELF-CHECK 12.13: line %d: n/a, but the diff adds memcpy, memset or memmove at %s, %s, %s (each named with '
          'its fixed width)' % (no(na13, 'SELF-CHECK 12.13:'), memcpy, memset, separated)])
    # a call on a line of digit separators is seen (fix round 1, D5): its line left unnamed is a finding
    case('separator_call_unnamed', text.replace('; src/core/answers.cpp:21 x bytes', ''),
         ['SELF-CHECK 12.13: the added memcpy, memset or memmove at %s is not named (file:line and its fixed width)'
          % separated])
    one = text.replace(', src/core/answers.cpp:14 16 bytes', '')
    case('12_13_one_unnamed', one,
         ['SELF-CHECK 12.13: the added memcpy, memset or memmove at %s is not named (file:line and its fixed width)'
          % memset])
    case('12_13_range', text.replace('src/core/answers.cpp:12 sizeof(int), src/core/answers.cpp:14 16 bytes',
                                     'src/core/answers.cpp:12-14 widths sizeof(int) and 16'), [])
    # a true n/a stays accepted: the full diff adds neither (complete.txt answers 12.13 by a command, ab_none.txt's
    # n/a under the comment repository passes above)
    case('na_true_beside', text.replace('SELF-CHECK 12.3: n/a: no parser of outside data',
                                        'SELF-CHECK 12.3: n/a: no parser of outside data in the diff'), [])
    expect('na_true_full', run(tool, root, full, full_base, complete.replace(
        "- SELF-CHECK 12.13: `grep -n memcpy src/core/widget.cpp` 0 lines", 'SELF-CHECK 12.13: n/a: no byte call added')),
        0, [])

    # 2. a reason that names nothing: fewer than three words, punctuation alone, one word over again
    n1 = no(text, 'SELF-CHECK 12.1:')
    for name, reason, why in (('reason_two_words', 'nothing grows', 'fewer than 3 words'),
                              ('reason_one_letter', 'x', 'fewer than 3 words'),
                              ('reason_punctuation', '- . ?', 'fewer than 3 words'),
                              ('reason_repeated', 'x x x', 'one word over again'),
                              ('reason_repeated_case', 'No no NO', 'one word over again')):
        case(name, text.replace('n/a: nothing grows with the input', 'n/a: ' + reason),
             ['SELF-CHECK 12.1: line %d: n/a whose reason names nothing (%s)' % (n1, why)])
    case('reason_three_words', text.replace('n/a: nothing grows with the input', 'n/a: nothing grows here'), [])
    case('reason_digits', text.replace('n/a: nothing grows with the input', "n/a: 12.1's bound: none"), [])
    nab, nas = no(text, 'AB: none:'), no(text, 'ASSERTED: none:')
    case('ab_none_reason', text.replace('AB: none: the functions are new and reached by no caller', 'AB: none: x'),
         ['AB: line %d: `AB: none` whose reason names nothing (fewer than 3 words)' % nab])
    case('asserted_none_reason', text.replace('ASSERTED: none: no part of section 3 in the diff', 'ASSERTED: none: -'),
         ['ASSERTED: line %d: `ASSERTED: none` whose reason names nothing (fewer than 3 words)' % nas])
    # the finding's sample (design-review-N, N.10), reduced: every answer `n/a: x`, `AB: none: x`, `ASSERTED: none: x`
    empty = '\n'.join(['BASE: ' + base] + ['SELF-CHECK 12.%d: n/a: x' % n for n in range(1, 14)] +
                      ['AB: none: x', 'ASSERTED: none: x', 'SHARED_EXPORTS: %s passed' % ANSWERS_EXPORTS]) + '\n'
    case('empty_answers', empty,
         ['SELF-CHECK 12.%d: line %d: n/a whose reason names nothing (fewer than 3 words)' % (n, n + 1)
          for n in range(1, 14)] +
         ['SELF-CHECK 12.2: line 3: n/a, but the diff adds unordered_ or std::hash at %s (a key from the input: '
          'KeyedHash or a sorted vector; else why not)' % hashes,
          'SELF-CHECK 12.13: line 14: n/a, but the diff adds memcpy, memset or memmove at %s, %s, %s (each named with '
          'its fixed width)' % (memcpy, memset, separated),
          'AB: line 15: `AB: none` whose reason names nothing (fewer than 3 words)',
          'ASSERTED: line 16: `ASSERTED: none` whose reason names nothing (fewer than 3 words)'])

    # 3. G2 of the rules lint (a gate code, every state): n/a of 12.3 refused, a row named by its line, a moved row
    # not new
    g2 = ['--lint-json', os.path.join(FIXTURES, 'lint_g2_base.json'), os.path.join(FIXTURES, 'lint_g2_tip.json')]
    case('g2_na', text, ['SELF-CHECK 12.3: line %d: n/a, but the rules lint has 2 new G2 rows (a recursion in a '
                         'parser, decoder or writer) at %s:5, %s:10' % (no(text, 'SELF-CHECK 12.3:'), src, src)], g2)
    g2_named = text.replace('SELF-CHECK 12.3: n/a: no parser of outside data',
                            'SELF-CHECK 12.3: src/core/answers.cpp:5 under a DepthGuard, src/core/answers.cpp:10 '
                            'depth bounded by the format')
    case('g2_named', g2_named, [], g2)
    case('g2_wrong_line', g2_named.replace('answers.cpp:10 ', 'answers.cpp:11 '),
         ['SELF-CHECK 12.3: the new G2 finding %s:10 (sgcl::detail::first_word) is not named' % src], g2)
    case('g2_without_lint', text, [])

    # 4. the build service's requests, held to their answers with --queue
    queue = os.path.join(root, 'queue')
    os.makedirs(os.path.join(queue, 'results'), exist_ok=True)
    logs = os.path.join(queue, 'logs')
    for name, body in SEAT_LOGS.items():
        write(logs, name, body)
    ids = {}
    for n, (key, answer) in enumerate(sorted(seat_answers(logs).items())):
        rid = '0179477125588169%04d-%s-%d' % (n, answer['branch'], 44226 + n)
        ids[key] = rid
        with open(os.path.join(queue, 'results', rid + '.json'), 'w') as f:
            json.dump(dict(answer, id=rid), f)
    ids['missing'] = '01794771255881699999-%s-1' % ANSWERS_BRANCH
    q = ['--queue', queue]
    exports_checks(case, text, queue, q, ids, base, tip, src)
    measured_checks(case, lambda progress, extra: run(tool, root, repo, base, progress, extra)[:3], text, queue, q)

    def oldcode(rid, test='Answers_Tests.SeenCount'):
        return text + ('FIXES: seen_count counted one too many\n'
                       'OLDCODE: %s on %s: FAIL (the build service, request %s)\n' % (test, tip, rid))

    def at_line(progress, start):
        return line_of(progress, start)

    p = oldcode(ids['old'])
    case('queue_old_failed', p, [], q)
    case('queue_old_pattern', oldcode(ids['old'], 'Answers_Tests.*'), [], q)
    p = oldcode(ids['old'], 'Answers_Tests.Other')
    case('queue_old_other_test', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.Other did not fail there (failed: '
          'Answers_Tests.SeenCount, Answers_Tests.FirstWord)' % (at_line(p, 'OLDCODE:'), ids['old'])], q)
    p = oldcode(ids['passed'])
    case('queue_old_passed', p, ['OLDCODE: line %d: the request %s ran the old code and it passed (old code '
                                 'tests_core): the line says FAIL' % (at_line(p, 'OLDCODE:'), ids['passed'])], q)
    case('queue_build_only', oldcode(ids['build']), [], q)
    # the answer lists the first failing lines alone: the log decides (its other steps failing changes nothing)
    case('queue_old_from_log', oldcode(ids['capped'], 'Answers_Tests.LateOne'), [], q)
    p = oldcode(ids['capped'], 'Answers_Tests.Other')
    case('queue_old_not_in_log', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.Other did not fail there (failed: '
          'Answers_Tests.SeenCount, Answers_Tests.FirstWord, Answers_Tests.LateOne)' % (at_line(p, 'OLDCODE:'),
                                                                                       ids['capped'])], q)
    # a run ended at its cap (a hang, the defect such a line shows): a test its filter takes may be the one that hung
    case('queue_old_hung', oldcode(ids['hung'], 'Answers_Tests.Hangs'), [], q)
    p = oldcode(ids['hung'], 'Answers_Tests.Other')
    case('queue_old_hung_other_test', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.Other did not fail there (failed: none)'
          % (at_line(p, 'OLDCODE:'), ids['hung'])], q)
    # package 1540: a run a signal ended proves the test it ended in, the last started and not finished, and no other
    case('queue_old_signal', oldcode(ids['signal'], 'Answers_Tests.DeepOnASmallStack'), [], q)
    case('queue_old_signal_pattern', oldcode(ids['signal'], 'Answers_Tests.Deep*'), [], q)
    case('queue_old_signal_failed_before', oldcode(ids['signal'], 'Answers_Tests.FirstWord'), [], q)
    p = oldcode(ids['signal'], 'Answers_Tests.LateOne')
    case('queue_old_signal_never_started', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.LateOne never started there: the program '
          'ended by SIGBUS (signal 10) in Answers_Tests.DeepOnASmallStack (failed: Answers_Tests.FirstWord); not '
          'proven: a request of its own whose --gtest_filter runs Answers_Tests.LateOne alone proves it'
          % (at_line(p, 'OLDCODE:'), ids['signal'])], q)
    p = oldcode(ids['signal'], 'Answers_Tests.SeenCount')
    case('queue_old_signal_passed_before', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.SeenCount did not fail there (failed: '
          'Answers_Tests.FirstWord); the program ended by SIGBUS (signal 10) in Answers_Tests.DeepOnASmallStack'
          % (at_line(p, 'OLDCODE:'), ids['signal'])], q)
    p = oldcode(ids['signal'], 'Answers_Tests.DeepOnASmallStack, Answers_Tests.LateOne')
    case('queue_old_signal_two_named', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.LateOne never started there: the program '
          'ended by SIGBUS (signal 10) in Answers_Tests.DeepOnASmallStack (failed: Answers_Tests.FirstWord); not '
          'proven: a request of its own whose --gtest_filter runs Answers_Tests.LateOne alone proves it'
          % (at_line(p, 'OLDCODE:'), ids['signal'])], q)
    p = oldcode(ids['signal_init'], 'Answers_Tests.DeepOnASmallStack')
    case('queue_old_signal_static_init', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.DeepOnASmallStack never started there: '
          'the program ended by SIGSEGV (signal 11) outside any test, before the first one started (failed: none); '
          'not proven: no test ran' % (at_line(p, 'OLDCODE:'), ids['signal_init'])], q)
    p = oldcode(ids['signal_teardown'], 'Answers_Tests.DeepOnASmallStack')
    case('queue_old_signal_teardown', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.DeepOnASmallStack did not fail there '
          '(failed: none); the program ended by SIGABRT (signal 6) outside any test, after the last one ended'
          % (at_line(p, 'OLDCODE:'), ids['signal_teardown'])], q)
    p = oldcode(ids['signal_brief'], 'Answers_Tests.DeepOnASmallStack')
    case('queue_old_signal_brief', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.DeepOnASmallStack did not fail there '
          '(failed: none); the program ended by SIGBUS (signal 10) and its log, written with --gtest_brief=1, names '
          'no test that was running' % (at_line(p, 'OLDCODE:'), ids['signal_brief'])], q)
    # fix round 1 (D1): an end line glued to the test's output ends the test; the abort after it proves nothing
    p = oldcode(ids['signal_end_glued'], 'Answers_Tests.DeepOnASmallStack')
    case('queue_old_signal_end_glued', p,
         ['OLDCODE: line %d: the request %s ran the old code and Answers_Tests.DeepOnASmallStack did not fail there '
          '(failed: none); the program ended by SIGABRT (signal 6) outside any test, after the last one ended'
          % (at_line(p, 'OLDCODE:'), ids['signal_end_glued'])], q)
    p = oldcode(ids['refused'])
    case('queue_refused', p, ['OLDCODE: line %d: the request %s was refused and ran nothing'
                              % (at_line(p, 'OLDCODE:'), ids['refused'])], q)
    p = oldcode(ids['missing'])
    case('queue_missing', p, ['OLDCODE: line %d: names the request %s, which the build service has not answered (no '
                              'results/%s.json in its queue)' % (at_line(p, 'OLDCODE:'), ids['missing'],
                                                                 ids['missing'])], q)
    p = oldcode(ids['other'])
    case('queue_other_package', p, ["OLDCODE: line %d: the request %s is the package other-pkg's, not %s's"
                                    % (at_line(p, 'OLDCODE:'), ids['other'], ANSWERS_BRANCH)], q)
    case('queue_shortened_id', oldcode('0179...-%s-44230' % ANSWERS_BRANCH), [], q)
    p = text + 'FUZZ: answers_fuzz 60 s 0 crashes (built by %s)\n' % ids['fuzz']
    case('queue_fuzz_built', p, [], q)
    case('queue_fuzz_by_path', text + 'FUZZ: tests/core/fuzz/answers_fuzz.cpp 60 s 0 crashes (built by %s)\n'
         % ids['fuzz'], [], q)
    p = text + 'FUZZ: other_fuzz 60 s 0 crashes (built by %s)\n' % ids['fuzz']
    case('queue_fuzz_other_harness', p, ['FUZZ: line %d: the request %s built no harness other_fuzz'
                                         % (at_line(p, 'FUZZ:'), ids['fuzz'])], q)
    p = text + 'FUZZ: answers_fuzz 60 s 0 crashes (built by %s)\n' % ids['fuzz_failed']
    case('queue_fuzz_not_built', p, ['FUZZ: line %d: the request %s did not build the harness answers_fuzz'
                                     % (at_line(p, 'FUZZ:'), ids['fuzz_failed'])], q)
    p = text.replace('SELF-CHECK 12.5: Answers_Tests.* in Release, once',
                     'SELF-CHECK 12.5: Answers_Tests.* in Release, once, request %s' % ids['check'])
    case('queue_self_check_ok', p, [], q)
    p = text.replace('SELF-CHECK 12.5: Answers_Tests.* in Release, once',
                     'SELF-CHECK 12.5: the rules_lint check OK, request %s' % ids['check_failed'])
    case('queue_self_check_failed', p, ['SELF-CHECK 12.5: line %d: the request %s failed its check rules_lint, which '
                                        'the answer names' % (at_line(p, 'SELF-CHECK 12.5:'), ids['check_failed'])], q)
    # a check the answer names that its request never ran (fix round 1, D4); one it ran and passed
    p = text.replace('SELF-CHECK 12.5: Answers_Tests.* in Release, once',
                     'SELF-CHECK 12.5: rules_lint 0 new and include_cleaner 0 new, request %s' % ids['build'])
    n5 = at_line(p, 'SELF-CHECK 12.5:')
    case('queue_self_check_never_ran', p,
         ['SELF-CHECK 12.5: line %d: names the check %s, which the request %s never ran' % (n5, c, ids['build'])
          for c in ('rules_lint', 'include_cleaner')], q)
    case('queue_self_check_named_ran', text.replace(
        'SELF-CHECK 12.5: Answers_Tests.* in Release, once',
        'SELF-CHECK 12.5: rules_lint 0 new, requests %s and %s' % (ids['build'], ids['check'])), [], q)
    # a request that ended failed in a step the answer does not name: its other steps are not read
    case('queue_self_check_other_step', text.replace(
        'SELF-CHECK 12.5: Answers_Tests.* in Release, once',
        'SELF-CHECK 12.5: Answers_Tests.* fail on the old code, request %s' % ids['capped']), [], q)
    # without --queue a named request is read as before, and the summary says the requests were not checked
    got = run(tool, root, repo, base, oldcode(ids['missing']))
    expect('queue_not_given', got, 0, [])
    if got[0] == 0 and "the build service's requests not checked (no --queue)" not in got[2]:
        failures.append('queue_not_given summary')
        print('FAIL queue_not_given summary: %r (a run without --queue says it held no request)' % got[2])
    # a detached worktree: the package is the progress file's name
    detached = os.path.join(root, 'answers-pkg.txt')
    with open(detached, 'w') as f:
        f.write(oldcode(ids['old']))
    git(repo, 'checkout', '-q', '--detach')
    try:
        r = subprocess.run([sys.executable, '-I', tool, '--progress', detached, '--base', base, '--worktree', repo]
                           + q, capture_output=True, text=True)
        lines = [l for l in r.stdout.splitlines() if l.startswith('progress_check: ')]
        expect('queue_detached', (r.returncode, lines[:-1], lines[-1] if lines else '', r.stdout + r.stderr), 0, [])
    finally:
        git(repo, 'checkout', '-q', ANSWERS_BRANCH)


# The drop table's cover (DESIGN 1615 point 1 (f)): an eighth repository, `drop`, holds a stand-in of
# tools/drop_unclosed.py of the same command line and output form (the real tool's list reads the whole library's
# headers, and its table's fixed entries would be stale in a scratch tree): it lists every struct of a header under
# sgcl/ (not detail/) declaring close(), reads the rows of tests/drop/table.cpp and prints the real tool's lines
DROP_STAND_IN = r'''import argparse, os, re, sys
ap = argparse.ArgumentParser()
ap.add_argument('--root')
ap.add_argument('--check', action='store_true')
a = ap.parse_args()
types = []
for top, dirs, names in os.walk(os.path.join(a.root, 'sgcl')):
    dirs[:] = sorted(d for d in dirs if d != 'detail')
    for name in sorted(names):
        rel = os.path.relpath(os.path.join(top, name), a.root)
        text = open(os.path.join(a.root, rel)).read()
        for m in re.finditer(r'struct (\w+) \{(.*?)\};', text, re.S):
            if 'close()' in m.group(2):
                types.append((rel.split('/')[1] + '::' + m.group(1), rel, text.count('\n', 0, m.start()) + 1))
rows = re.findall(r'DROP_ROW\("([\w:]+)"', open(os.path.join(a.root, 'tests/drop/table.cpp')).read())
problems = ['no row: %s: %s:%d (close)' % t for t in types if t[0] not in rows]
problems += ['stale row: %s: no public type of that name' % r for r in rows if r not in [t[0] for t in types]]
for p in problems:
    print('drop_unclosed: ' + p)
print('drop_unclosed: %d types listed, %d problems' % (len(types), len(problems)))
sys.exit(1 if problems else 0)
'''

DROP_TABLE = '// the drop table of a scratch tree\nDROP_ROW("core::pump", maker)\n'

DROP_PUMP = '#pragma once\nnamespace sgcl {\n    struct pump {\n        void close();\n    };\n}\n'


def make_drop(root):
    """the `drop` repository: the base tree with the stand-in, sgcl/core/pump.h (close(), its row) and the table"""
    repo = os.path.join(root, 'drop')
    os.makedirs(repo)
    git(repo, 'init', '-q')
    for rel, text in list(BASE_FILES.items()) + [('tools/drop_unclosed.py', DROP_STAND_IN),
                                                  ('tests/drop/table.cpp', DROP_TABLE),
                                                  ('sgcl/core/pump.h', DROP_PUMP)]:
        write(repo, rel, text)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'base')
    return repo, git(repo, 'rev-parse', 'HEAD')


def drop_checks(tool, root):
    """the cases of the drop table's cover, each on a branch of the `drop` repository"""
    repo, base = make_drop(root)
    # every other form answered for a diff of a header and the table: ab_none.txt, a COMPILE: line, DOCS FACTS:
    text = (fixture('ab_none.txt', base) + 'COMPILE: sgcl/core/widget.h before 0.41 s after 0.41 s\n'
            'DOCS FACTS:\n- widget::close() ends what the widget opened\n')
    closing = BASE_FILES['sgcl/core/widget.h'].replace('noexcept;\n', 'noexcept;\n        void close();\n')
    close_line = 4   # the line of `struct widget {` in the header

    def case(name, branch, changes, findings, summary, removed=()):
        git(repo, 'checkout', '-q', '-b', branch, base)
        for rel, body in changes:
            write(repo, rel, body)
        for rel in removed:
            os.remove(os.path.join(repo, rel))
        git(repo, 'add', '-A')
        git(repo, 'commit', '-q', '-m', name)
        got = run(tool, root, repo, base, text)
        expect(name, got, 1 if findings else 0, findings)
        if summary not in got[2]:
            failures.append(name + ' summary')
            print('FAIL %s summary: %r has no %r' % (name, got[2], summary))

    # the state the gate refused package 1608 at, in small: a public type given close() and no row
    case('drop_no_row', 'drop-no-row', [('sgcl/core/widget.h', closing)],
         ['DROP: no row: core::widget: sgcl/core/widget.h:%d (close) (tests/drop/table.cpp; asked by '
          'sgcl/core/widget.h)' % close_line],
         'the drop table\'s cover checked in ')
    # the same with its row: clean, asked by two paths
    case('drop_row', 'drop-row', [('sgcl/core/widget.h', closing),
                                  ('tests/drop/table.cpp', DROP_TABLE + 'DROP_ROW("core::widget", maker)\n')],
         [], '(2 types listed, 0 problems)')
    # a type that loses close() leaves its row stale; asked by the header alone
    case('drop_stale_row', 'drop-stale', [('sgcl/core/pump.h', DROP_PUMP.replace('void close();', 'void run();'))],
         ['DROP: stale row: core::pump: no public type of that name (tests/drop/table.cpp; asked by '
          'sgcl/core/pump.h)'], 'checked in ')
    # a header under detail/ asks too (a public class takes close() from a detail base)
    case('drop_detail_asks', 'drop-detail', [('sgcl/core/detail/widget_impl.h', '#pragma once\n// a base\n')],
         [], '(1 types listed, 0 problems)')
    # a diff of src/ and docs/ alone asks nothing: the tool does not run
    case('drop_not_asked', 'drop-not-asked', [('src/core/widget.cpp', BASE_FILES['src/core/widget.cpp'].replace(
        '// the scan', '// the scan of n'))], [],
         'the drop table\'s cover not asked (no header under sgcl/, tests/drop/ or tools/drop_unclosed.py in the '
         'diff)')
    # a tool that fails (here: the table deleted, so the stand-in ends by a traceback, status 1 with no problem
    # named) is a finding, never a pass
    git(repo, 'checkout', '-q', '-b', 'drop-fails', base)
    os.remove(os.path.join(repo, 'tests/drop/table.cpp'))
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'the table deleted')
    got = run(tool, root, repo, base, text)
    rc, lines, summary, out = got
    if rc != 1 or len(lines) != 1 or not lines[0].startswith('progress_check: DROP: tools/drop_unclosed.py --check '
                                                              'failed (status 1): FileNotFoundError'):
        failures.append('drop_tool_fails')
        print('FAIL drop_tool_fails: exit %d, %s\n%s' % (rc, lines, out))
    else:
        print('ok   drop_tool_fails')
    git(repo, 'checkout', '-q', '-b', 'drop-no-tool', base)
    os.remove(os.path.join(repo, 'tools/drop_unclosed.py'))
    write(repo, 'sgcl/core/widget.h', closing)
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'the tool deleted')
    # a worktree without the tool (a tree older than it) is not checked, and the summary says so
    got = run(tool, root, repo, base, text)
    if got[0] != 0 or got[1] or 'the drop table\'s cover not checked (no tools/drop_unclosed.py in the worktree)' \
            not in got[2]:
        failures.append('drop_no_tool')
        print('FAIL drop_no_tool: %s' % (got,))
    else:
        print('ok   drop_no_tool')

    # DESIGN 1615 point 5: shared_exports is owed by a CMake file alone, and not by a change of comments
    bare = '\n'.join(l for l in text.split('\n') if not l.startswith('SHARED_EXPORTS:'))
    git(repo, 'checkout', '-q', '-b', 'exports-cmake', base)
    write(repo, 'CMakeLists.txt', 'add_library(sgcl)\n')
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'a composition')
    expect('exports_cmake', run(tool, root, repo, base, bare), 1,
           ['SHARED_EXPORTS: the diff changes CMakeLists.txt, which may change what the ctest shared_exports reads, '
            'and the file has no SHARED_EXPORTS: line (`SHARED_EXPORTS: <request id> passed`, a request of the build '
            'service with --ctest shared_exports on the final state)'])
    git(repo, 'checkout', '-q', '-b', 'exports-comments', base)
    write(repo, 'sgcl/core/pump.h', DROP_PUMP.replace('struct pump {', '// a pump\n    struct pump {  /* its state */'))
    write(repo, 'src/core/widget.cpp', BASE_FILES['src/core/widget.cpp'].replace('    int c = 0;', '    int c = 0;   // a sum'))
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', 'comments')
    got = run(tool, root, repo, base, bare)
    if got[0] != 0 or got[1] or 'shared_exports not owed' not in got[2]:
        failures.append('exports_comments_not_owed')
        print('FAIL exports_comments_not_owed: %s' % (got,))
    else:
        print('ok   exports_comments_not_owed')


def fixture(name, base):
    with open(os.path.join(FIXTURES, name)) as f:
        return f.read().replace('@BASE@', base)


def line_of(text, start):
    """The number of the first line of text that starts with start."""
    for n, line in enumerate(text.splitlines(), 1):
        if line.startswith(start):
            return n
    raise RuntimeError('no line starts with %r' % start)


def run(tool, root, repo, base, text, extra=()):
    progress = os.path.join(root, 'progress.txt')  # outside the repository: not part of its diff
    with open(progress, 'w') as f:
        f.write(text)
    r = subprocess.run([sys.executable, '-I', tool, '--progress', progress, '--base', base, '--worktree', repo]
                       + list(extra), capture_output=True, text=True)
    lines = [l for l in r.stdout.splitlines() if l.startswith('progress_check: ')]
    return r.returncode, lines[:-1], (lines[-1] if lines else ''), r.stdout + r.stderr


def expect(name, got, status, findings):
    rc, lines, summary, out = got
    want = ['progress_check: ' + f for f in findings]
    if rc != status or lines != want:
        failures.append(name)
        print('FAIL %s: exit %d (expected %d)\n  got:      %s\n  expected: %s\n%s' %
              (name, rc, status, lines, want, out))
    else:
        print('ok   %s' % name)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--tool', default=os.path.join(TREE, 'tools', 'progress_check.py'))
    ap.add_argument('--keep', help='build the scratch repositories in this directory and leave them')
    a = ap.parse_args()
    tool = os.path.abspath(a.tool)
    root = a.keep or tempfile.mkdtemp(prefix='progress_check_test.')
    if a.keep:
        os.makedirs(root, exist_ok=True)
    try:
        full, full_base = make_full(root)
        header, header_base = make_header(root)
        comment, comment_base = make_comment(root)
        includes, includes_base = make_includes(root)

        complete = fixture('complete.txt', full_base)
        got = run(tool, root, full, full_base, complete)
        expect('complete', got, 0, [])
        if got[0] == 0 and '6 files in the diff' not in got[2]:
            failures.append('complete summary')
            print('FAIL complete summary: %r (the diff is 6 files: 2 changed and 1 deleted in the commit, '
                  '2 uncommitted, 1 untracked)' % got[2])

        expect('missing_12_7', run(tool, root, full, full_base, fixture('missing_12_7.txt', full_base)), 1,
               ['SELF-CHECK 12.7: no answer'])
        text = fixture('ab_no_peak.txt', full_base)
        expect('ab_no_peak', run(tool, root, full, full_base, text), 1,
               ['AB: line %d: no peak memory (maxrss or peak with its figure)' % line_of(text, 'AB: widget scan 64')])
        text = fixture('fixes_no_oldcode.txt', full_base)
        expect('fixes_no_oldcode', run(tool, root, full, full_base, text), 1,
               ['OLDCODE: no line for FIXES at line %d (widget::scan read one byte past the end): a test failing '
                'on the old code' % line_of(text, 'FIXES:')])
        expect('header_no_compile', run(tool, root, header, header_base, fixture('header_no_compile.txt',
                                                                                    header_base)), 1,
               ['COMPILE: the diff touches sgcl/core/widget.h (1 header under sgcl/) and the file has no COMPILE: '
                'line'])
        expect('ab_none', run(tool, root, comment, comment_base, fixture('ab_none.txt', comment_base)), 0, [])

        # variants of the complete file
        def variant(name, text, findings):
            expect(name, run(tool, root, full, full_base, text), 1 if findings else 0, findings)

        n3 = line_of(complete, 'SELF-CHECK 12.3:')
        variant('answer_names_nothing', complete.replace('SELF-CHECK 12.3: n/a: no parser of outside data in the '
                                                         'diff', 'SELF-CHECK 12.3: none'),
                ['SELF-CHECK 12.3: line %d: names nothing (no file:line, test name, command with its figure, form '
                 'of this file or n/a: reason)' % n3])
        variant('na_without_reason', complete.replace('n/a: no parser of outside data in the diff', 'n/a'),
                ['SELF-CHECK 12.3: line %d: n/a without a reason (`n/a: <reason>`)' % n3])
        variant('command_without_figure', complete.replace('lint_std_hash 0 findings', 'lint_std_hash clean'),
                ['SELF-CHECK 12.2: line %d: a command without its figure' % line_of(complete, 'SELF-CHECK 12.2:')])
        variant('simd_untracked', complete.replace('SIMD: crc_block scalar 3.1 GB/s simd 9.8 GB/s std none kept '
                                                   'simd' + FIXTURE_SEAT + '\n', ''),
                ['SIMD: no line for crc_block (src/core/widget_simd.cpp:2, under a target attribute)'])
        variant('simd_committed', complete.replace('SIMD: widget_scan_neon scalar 10.2 ns simd 7.9 ns std 12.4 ns '
                                                   'kept simd' + FIXTURE_SEAT + '\n', ''),
                ['SIMD: no line for widget_scan_neon (src/core/widget.cpp:10, under a target attribute)'])
        variant('simd_malformed', complete.replace('std 12.4 ns kept simd', 'kept simd'),
                ['SIMD: line %d: not `SIMD: <loop> scalar <t> simd <t> std <t> kept <scalar|simd>`'
                 % line_of(complete, 'SIMD: widget_scan_neon'),
                 'SIMD: no line for widget_scan_neon (src/core/widget.cpp:10, under a target attribute)'])
        expect('fuzz_respelled', run(tool, root, includes, includes_base, fixture('ab_none.txt', includes_base)), 1,
               ['FUZZ: no line for b_fuzz (tests/core/fuzz/b_fuzz.cpp)',
                'FUZZ: no line for c_fuzz (tests/core/fuzz/c_fuzz.cpp)'])
        variant('fuzz_uncommitted', complete.replace('FUZZ: widget_fuzz 60 s 0 crashes, 2210 runs\n', ''),
                ['FUZZ: no line for widget_fuzz (tests/core/fuzz/widget_fuzz.cpp)'])
        variant('fuzz_short', complete.replace('widget_fuzz 60 s', 'widget_fuzz 30 s'),
                ['FUZZ: line %d: 30 s, a new or changed harness runs 60 s' % line_of(complete, 'FUZZ:')])
        variant('no_docs_facts', complete.replace('DOCS FACTS:\n- widget::scan reads exactly n bytes, never past '
                                                  'the end\n', ''),
                ['DOCS FACTS: the diff touches docs/sgcl/core/widget/README.md and the file has no DOCS FACTS: '
                 'heading'])
        variant('empty_docs_facts', complete.replace('- widget::scan reads exactly n bytes, never past the end\n',
                                                     ''),
                ['DOCS FACTS: line %d: a heading with no facts under it' % line_of(complete, 'DOCS FACTS:')])
        no_ab = '\n'.join(l for l in complete.splitlines() if not l.startswith('AB: ')) + '\n'
        variant('no_ab', no_ab.replace('SELF-CHECK 12.7: the AB: lines below', 'SELF-CHECK 12.7: n/a: see the AB lines'),
                ['AB: the diff touches sgcl/core/widget.h (3 files under sgcl/ or src/) and the file has no AB: '
                 'line (or `AB: none: <why>`)'])
        no_asserted = '\n'.join(l for l in complete.splitlines() if not l.startswith('ASSERTED: ')) + '\n'
        variant('no_asserted', no_asserted,
                ['ASSERTED: the diff touches sgcl/core/widget.h (3 files under sgcl/ or src/) and the file has no '
                 'ASSERTED: line (or `ASSERTED: none: <why>`)'])
        asserted = line_of(complete, 'ASSERTED: ')
        variant('asserted_none_without_reason',
                complete.replace('ASSERTED: Widget_Tests.* agent-debug 12 passed', 'ASSERTED: none'),
                ['ASSERTED: line %d: `ASSERTED: none` without its reason (`ASSERTED: none: <why the diff touches no '
                 'part of section 3>`)' % asserted])
        variant('asserted_without_result',
                complete.replace('ASSERTED: Widget_Tests.* agent-debug 12 passed', 'ASSERTED: Widget_Tests.*'),
                ['ASSERTED: line %d: `ASSERTED: <filter> <result>` needs the filter and the result' % asserted])
        head = git(full, 'rev-parse', 'HEAD')
        variant('base_other', complete.replace('BASE: ' + full_base + '\n', 'BASE: ' + head + '\n', 1),
                ['BASE: line 1: %s is not the base %s (after a merge of conservative-stack the base is the new '
                 'merge base)' % (head, full_base[:9])])
        lines = complete.splitlines(True)
        variant('base_not_first', ''.join([lines[1], lines[0]] + lines[2:]),
                ['BASE: line 2: the BASE: line is not the first line of the file'])
        variant('base_missing', ''.join(lines[1:]),
                ['BASE: no `BASE: <commit>` line (the first line of the file)'])
        variant('base_twice', ''.join([lines[0], lines[0]] + lines[1:]),
                ['BASE: line 2: a second BASE: line'])

        # the pieces of an AB: line, each held by a case of its own
        ab64 = line_of(complete, 'AB: widget scan 64')
        ab1m = line_of(complete, 'AB: widget scan 1 MB')
        variant('ab_peak_without_figure', complete.replace('maxrss 6.4/6.4 MB load 12', 'peak MB load 12'),
                ['AB: line %d: no peak memory (maxrss or peak with its figure)' % ab64])
        variant('ab_peak_not_measured', complete.replace('peak 7.0/7.1 MB load=14.5', 'maxrss not measured, load 4'),
                ['AB: line %d: no peak memory (maxrss or peak with its figure)' % ab1m])
        variant('ab_no_load', complete.replace('MB load 12', 'MB load high'),
                ['AB: line %d: no load (load with its figure)' % ab64])
        variant('ab_no_time', complete.replace('64 B ns/op base', '64 B base'),
                ['AB: line %d: no time (a figure in ns, us, ms, s or a rate per second)' % ab64])
        variant('ab_no_base_new', complete.replace('base 10.2/10.3 new 7.9/8.0', 'before 10.2/10.3 after 7.9/8.0'),
                ['AB: line %d: no base, no new' % ab64])

        # the other forms' checks
        variant('self_check_out_of_range', complete + 'SELF-CHECK 12.14: n/a: section 12 has 13 points\n',
                ['SELF-CHECK 12.14: line %d: RULES section 12 has no point 14' % (len(lines) + 1)])
        variant('compile_no_figures', complete.replace('before 0.41 s after 0.42 s', 'before - after -'),
                ['COMPILE: line %d: no figure before or after' % line_of(complete, 'COMPILE:')])
        variant('simd_no_figure', complete.replace('scalar 10.2 ns', 'scalar -'),
                ['SIMD: line %d: no figure for scalar' % line_of(complete, 'SIMD: widget_scan_neon')])
        variant('fixes_empty', complete.replace('FIXES: widget::scan read one byte past the end', 'FIXES:'),
                ['FIXES: line %d: no defect named' % line_of(complete, 'FIXES:')])
        oldcode = line_of(complete, 'OLDCODE:')
        variant('oldcode_malformed', complete.replace(complete.splitlines()[oldcode - 1],
                                                      'OLDCODE: Widget_Tests.ScanStopsAtTheEnd fails on the base'),
                ['OLDCODE: line %d: not `OLDCODE: <test> on <commit>: FAIL (<command>)`' % oldcode,
                 'OLDCODE: no line for FIXES at line %d (widget::scan read one byte past the end): a test failing '
                 'on the old code' % line_of(complete, 'FIXES:')])

        # ESCAPED: (DESIGN 1038): one per OLDCODE: line whose commit is the base or an ancestor of it (merged code,
        # which a review had accepted); an OLDCODE: on a commit of the branch after the base asks none
        escaped = complete.splitlines()[line_of(complete, 'ESCAPED:') - 1]
        no_escaped = complete.replace(escaped + '\n', '')
        oldcode_line = complete.splitlines()[oldcode - 1]
        variant('escaped_missing', no_escaped,
                ['ESCAPED: no line for OLDCODE at line %d (Widget_Tests.ScanStopsAtTheEnd): its commit is the base '
                 'or an ancestor, code a review had accepted: the method that missed it and what was added'
                 % oldcode])
        tip = git(full, 'rev-parse', 'HEAD')
        variant('escaped_branch_oldcode', no_escaped.replace(oldcode_line, oldcode_line.replace(full_base, tip)), [])
        second_fix = ('FIXES: widget::count overflowed at 2^31\n'
                      'OLDCODE: Widget_Tests.CountAtTheLimit on %s: FAIL (build-rel/tests/tests_core '
                      '--gtest_filter=Widget_Tests.CountAtTheLimit)\n' % full_base)
        two = complete.replace(escaped + '\n', escaped + '\n' + second_fix)
        variant('escaped_two_one_line', two,
                ['ESCAPED: no line for OLDCODE at line %d (Widget_Tests.CountAtTheLimit): its commit is the base or '
                 'an ancestor, code a review had accepted: the method that missed it and what was added'
                 % line_of(two, 'OLDCODE: Widget_Tests.CountAtTheLimit')])
        variant('escaped_two_on_branch', complete.replace(escaped + '\n', escaped + '\n' + second_fix.replace(
            full_base, tip)), [])
        shape = '`ESCAPED: <defect> missed by <review or check> because <reason> -> <what was added>`'
        n_escaped = line_of(complete, 'ESCAPED:')
        unanswered = ('ESCAPED: no line for OLDCODE at line %d (Widget_Tests.ScanStopsAtTheEnd): its commit is the '
                      'base or an ancestor, code a review had accepted: the method that missed it and what was added'
                      % oldcode)
        for name, broken, what in (
                ('escaped_no_defect', 'ESCAPED: missed by the review because its tests stopped below n -> a test',
                 'the defect'),
                ('escaped_no_review', 'ESCAPED: scan past the end missed by because its tests stopped below n -> a '
                 'test', 'the review or check that missed it'),
                ('escaped_no_reason', 'ESCAPED: scan past the end missed by the review because -> a test',
                 'why it missed it'),
                ('escaped_no_added', 'ESCAPED: scan past the end missed by the review because its tests stopped '
                 'below n ->', 'what was added')):
            variant(name, complete.replace(escaped, broken),
                    ['ESCAPED: line %d: no %s (%s)' % (n_escaped, what, shape), unanswered])
        variant('escaped_not_the_form', complete.replace(escaped, 'ESCAPED: scan past the end, the review missed it'),
                ['ESCAPED: line %d: not %s' % (n_escaped, shape), unanswered])

        # the lint step
        lint = ['--lint-json', os.path.join(FIXTURES, 'lint_base.json'), os.path.join(FIXTURES, 'lint_tip.json')]
        s2 = ('SELF-CHECK 12.12: the new S2 finding sgcl/core/widget.h:9 (sgcl::widget::count) is not named')
        expect('lint_new_r1', run(tool, root, full, full_base, complete, lint), 1,
               ['SELF-CHECK 12.9: the new R1 finding src/core/widget.cpp:20 (sgcl::detail::Widget::_keep : '
                'unique_ptr<Block>) is not named', s2])
        named = complete.replace('SELF-CHECK 12.9: n/a: no root_ptr, unique_ptr, box or frame_ptr added',
                                 'SELF-CHECK 12.9: src/core/widget.cpp:18-22 the block of a widget, which it never '
                                 'reaches').replace('SELF-CHECK 12.12: sgcl/core/widget.h:5 takes a string_view',
                                                    'SELF-CHECK 12.12: sgcl/core/widget.h:5 takes a string_view, '
                                                    'sgcl/core/widget.h:9 keeps its text')
        expect('lint_named', run(tool, root, full, full_base, named, lint), 0, [])
        no_p1 = named.replace('SELF-CHECK 12.10: src/core/widget.cpp:7', 'SELF-CHECK 12.10: src/core/widget.cpp:8')
        expect('lint_p1_wrong_line', run(tool, root, full, full_base, no_p1, lint), 1,
               ['SELF-CHECK 12.10: the new P1 finding src/core/widget.cpp:7 (sgcl::detail::Scan::_bytes -> '
                'sgcl::detail::Block) is not named'])

        # every information code of the lint (DESIGN 1043 item 7), known as one by the state `info` of its rows:
        # V8 in the answer of 12.12, Q7 (a code the table does not name) in any of 12.8-12.12; the gate code C1's
        # new row is never asked; a moved S2 is not new
        info = ['--lint-json', os.path.join(FIXTURES, 'lint_info_base.json'),
                os.path.join(FIXTURES, 'lint_info_tip.json')]
        expect('info_not_named', run(tool, root, full, full_base, complete, info), 1,
               ['SELF-CHECK 12.12: the new V8 finding sgcl/core/widget.h:11 (sgcl::widget::sum : const vector<int>&) '
                'is not named',
                'SELF-CHECK 12.8-12.12: the new Q7 finding src/core/widget.cpp:40 (sgcl::detail::Widget::later) is not '
                'named'])
        v8_elsewhere = complete.replace('SELF-CHECK 12.11: n/a: no destructor added or changed',
                                        'SELF-CHECK 12.11: n/a: no destructor added or changed; sgcl/core/widget.h:11 '
                                        'reads its elements')
        expect('info_wrong_point', run(tool, root, full, full_base, v8_elsewhere, info), 1,
               ['SELF-CHECK 12.12: the new V8 finding sgcl/core/widget.h:11 (sgcl::widget::sum : const vector<int>&) '
                'is not named',
                'SELF-CHECK 12.8-12.12: the new Q7 finding src/core/widget.cpp:40 (sgcl::detail::Widget::later) is not '
                'named'])
        info_named = complete.replace('SELF-CHECK 12.12: sgcl/core/widget.h:5 takes a string_view',
                                      'SELF-CHECK 12.12: sgcl/core/widget.h:5 takes a string_view, sgcl/core/widget.h:11 '
                                      'reads its elements').replace(
                                          'SELF-CHECK 12.11: n/a: no destructor added or changed',
                                          'SELF-CHECK 12.11: n/a: no destructor added or changed; '
                                          'src/core/widget.cpp:40 calls no destructor')
        expect('info_named', run(tool, root, full, full_base, info_named, info), 0, [])
        got = run(tool, root, full, full_base, complete)
        expect('info_no_lint_output', got, 0, [])
        if got[0] == 0 and "information findings not checked (no --lint-json)" not in got[2]:
            failures.append('info_no_lint_output summary')
            print('FAIL info_no_lint_output summary: %r (a run without --lint-json says it checked no finding of '
                  'the lint)' % got[2])

        # `untested` on the SIMD: line of a function under an x86 target, and only there (DESIGN 1444, 1445)
        x86, x86_base = make_x86(root)
        x86_text = fixture('x86_untested.txt', x86_base)
        expect('x86_untested', run(tool, root, x86, x86_base, x86_text), 0, [])
        src = 'src/core/widget_x86.cpp'
        crc = '%s:%d' % (src, line_of(X86_SOURCE, 'SGCL_TARGET_ARM64_CRYPTO'))
        aes = '%s:%d' % (src, line_of(X86_SOURCE, '__attribute__((target("aes")))'))

        def x86_variant(name, old, new, findings):
            if old not in x86_text:
                raise RuntimeError('%s: %r is not in x86_untested.txt' % (name, old))
            text = x86_text.replace(old, new)
            expect(name, run(tool, root, x86, x86_base, text), 1 if findings else 0,
                   [f % {'line': line_of(text, new.split(' scalar ')[0])} if '%(line)' in f else f
                    for f in findings])

        x86_variant('untested_arm64', 'SIMD: widget_scan_crc scalar 3.0 ns simd 1.1 ns std 2.9 ns',
                    'SIMD: widget_scan_crc scalar untested simd untested std none',
                    ['SIMD: line %%(line)d: untested for widget_scan_crc (%s), under SGCL_TARGET_ARM64_CRYPTO, not an '
                     'x86 target (untested is for a function under an x86 target alone)' % crc])
        x86_variant('untested_arm64_beside_x86',
                    'SIMD: widget_scan_avx2 (UNTESTED: x86-64 is neither built nor run on this machine)',
                    'SIMD: widget_scan_avx2 and widget_scan_crc',
                    ['SIMD: line %%(line)d: untested for widget_scan_crc (%s), under SGCL_TARGET_ARM64_CRYPTO, not an '
                     'x86 target (untested is for a function under an x86 target alone)' % crc])
        x86_variant('untested_unplaced', 'SIMD: widget_mix_aes scalar 5.2 ns simd 2.3 ns',
                    'SIMD: widget_mix_aes scalar untested simd untested',
                    ['SIMD: line %%(line)d: untested for widget_mix_aes (%s), under target("aes"), a spelling the tool '
                     'cannot place as x86' % aes])
        x86_variant('untested_scalar_alone', 'SIMD: widget_count_avx2 scalar untested simd untested',
                    'SIMD: widget_count_avx2 scalar untested simd 2.0 ns',
                    ['SIMD: line %(line)d: scalar untested and simd with a figure (both forms untested, or both '
                     'measured)'])
        x86_variant('untested_simd_alone', 'SIMD: widget_count_avx2 scalar untested simd untested',
                    'SIMD: widget_count_avx2 scalar 4.0 ns simd untested',
                    ['SIMD: line %(line)d: simd untested and scalar with a figure (both forms untested, or both '
                     'measured)'])
        x86_variant('untested_kept_scalar', 'std untested kept simd', 'std untested kept scalar',
                    ['SIMD: line %d: kept scalar on an untested line (which form stays is decided where the function '
                     'runs: kept simd)' % line_of(x86_text, 'SIMD: widget_count_avx2')])
        x86_variant('std_untested_with_figures', 'SIMD: widget_sum_avx2 scalar 4.1 ns simd 2.0 ns std none',
                    'SIMD: widget_sum_avx2 scalar 4.1 ns simd 2.0 ns std untested',
                    ['SIMD: line %(line)d: std untested on a line whose scalar and simd carry figures (std <t> or std '
                     'none)'])
        x86_variant('untested_names_nothing', 'SIMD: widget_mix_aes',
                    'SIMD: widget_fold_avx2 scalar untested simd untested std none kept simd\nSIMD: widget_mix_aes',
                    ['SIMD: line %(line)d: untested names no function the diff adds under an x86 target'])
        # round 1: a note holding the word scalar (D3); a macro of the tree's own #define lines (D1)
        x86_variant('untested_note_scalar', 'SIMD: widget_count_avx2 scalar untested',
                    'SIMD: widget_count_avx2 (no scalar twin yet) scalar untested', [])
        odd = '%s:%d' % (src, line_of(X86_SOURCE, 'WIDGET_ODD int'))
        x86_variant('untested_macro_unplaced', 'SIMD: widget_odd scalar 5.0 ns simd 2.5 ns',
                    'SIMD: widget_odd scalar untested simd untested',
                    ['SIMD: line %%(line)d: untested for widget_odd (%s), under WIDGET_ODD (a target the tool cannot '
                     'read), a spelling the tool cannot place as x86' % odd])
        # round 2: a macro one file defines to two targets (an #if pair, in both orders) is never x86 (R1-D1)
        for macro, fn in (('TEXT_TARGET', 'widget_scan_both'), ('TEXT_TARGET2', 'widget_scan_both2')):
            both = '%s:%d' % (src, line_of(X86_SOURCE, '%s int' % macro))
            x86_variant('untested_macro_two_targets_%s' % macro.lower(), 'SIMD: %s scalar 4.0 ns simd 1.5 ns' % fn,
                        'SIMD: %s scalar untested simd untested' % fn,
                        ['SIMD: line %%(line)d: untested for %s (%s), under %s (defined to different targets), a '
                         'spelling the tool cannot place as x86' % (fn, both, macro)])
        x86_variant('macro_asks_a_line', 'SIMD: widget_local_ssse3 scalar untested simd untested std none kept simd\n',
                    '', ['SIMD: no line for widget_local_ssse3 (%s:%d, under a target attribute)'
                         % (src, line_of(X86_SOURCE, 'LOCAL_X86 int'))])

        # --x86-targets: the tree's functions under an x86 target, the files as they stand
        def x86_list(name, tree, want, status=0):
            r = subprocess.run([sys.executable, '-I', tool, '--x86-targets', '--worktree', tree],
                               capture_output=True, text=True)
            got = r.stdout.splitlines()
            if r.returncode != status or got != want:
                failures.append(name)
                print('FAIL %s: exit %d (expected %d)\n  got:      %s\n  expected: %s\n%s' %
                      (name, r.returncode, status, got, want, r.stderr))
            else:
                print('ok   %s' % name)

        x86_list('x86_targets', x86, [
            'sgcl/core/detail/widget_impl.h:%d widget_decl_only_x86 SGCL_TARGET_X86_AES'
            % line_of(X86_HEADER, 'SGCL_TARGET_X86_AES'),
            '%s:%d widget_scan_avx2 SGCL_TARGET_X86_WIDE' % (src, line_of(X86_SOURCE, 'SGCL_TARGET_X86_WIDE')),
            '%s:%d widget_count_avx2 target("avx2,bmi2")' % (src, line_of(X86_SOURCE, '__attribute__((target("avx2,')),
            '%s:%d widget_sum_avx2 SGCL_TARGET_X86_WIDE' % (src, line_of(X86_SOURCE, 'SGCL_TARGET_X86_WIDE int')),
            '%s:%d widget_local_ssse3 LOCAL_X86 (target("ssse3"))' % (src, line_of(X86_SOURCE, 'LOCAL_X86 int')),
            '%s:%d widget_header_avx2 WIDGET_WIDE (target("avx2"))' % (src, line_of(X86_SOURCE, 'WIDGET_WIDE int')),
            '%s:%d widget_noinline_sse42 target("sse4.2")' % (src, line_of(X86_SOURCE, '__attribute__((noinline')),
            '%s:%d widget_after_avx2 SGCL_TARGET_X86_WIDE' % (src, line_of(X86_SOURCE, 'int widget_after_avx2')),
            '%s:%d widget_dep_avx2 SGCL_TARGET_X86_WIDE' % (src, line_of(X86_SOURCE, '[[deprecated')),
            '%s:%d widget_vis_x86 SGCL_TARGET_X86_AES' % (src, line_of(X86_SOURCE, '__attribute__((visibility')),
            '%s widget_mix_aes target("aes") (a spelling the tool cannot place: not counted as x86)' % aes,
            '%s widget_odd WIDGET_ODD (a target the tool cannot read) (a spelling the tool cannot place: not counted '
            'as x86)' % odd,
            '%s:%d widget_scan_both TEXT_TARGET (defined to different targets) (a spelling the tool cannot place: not '
            'counted as x86)' % (src, line_of(X86_SOURCE, 'TEXT_TARGET int')),
            '%s:%d widget_scan_both2 TEXT_TARGET2 (defined to different targets) (a spelling the tool cannot place: '
            'not counted as x86)' % (src, line_of(X86_SOURCE, 'TEXT_TARGET2 int')),
            'progress_check: 10 functions under an x86 target in sgcl/ and src/ (LOCAL_X86 (target("ssse3")) 1, '
            'SGCL_TARGET_X86_AES 2, SGCL_TARGET_X86_WIDE 4, WIDGET_WIDE (target("avx2")) 1, target("avx2,bmi2") 1, '
            'target("sse4.2") 1); 4 under a spelling the tool cannot place'])
        x86_list('x86_targets_arm64_only', full, [
            'progress_check: 0 functions under an x86 target in sgcl/ and src/ (none); 0 under a spelling the tool '
            'cannot place'])
        # a lambda under a target (no name the tool can read) and a file the tool cannot read (D4): the list says so
        # and exits 2, never a shorter list with exit 0
        listing = os.path.join(root, 'listing')
        write(listing, 'src/a.cpp', 'auto widget_lambda = [](int x) SGCL_TARGET_X86_WIDE { return x; };\n')
        write(listing, 'src/b.cpp', 'SGCL_TARGET_X86_WIDE int widget_hidden(int x) { return x; }\n')
        os.chmod(os.path.join(listing, 'src/b.cpp'), 0)
        try:
            if os.access(os.path.join(listing, 'src/b.cpp'), os.R_OK):
                print('ok   x86_targets_unread (skipped: this user reads a file of mode 000)')
            else:
                x86_list('x86_targets_unread', listing, [
                    'src/a.cpp:1 (a name the tool cannot read) SGCL_TARGET_X86_WIDE',
                    'src/b.cpp (not read: Permission denied; its functions are missing from the list)',
                    'progress_check: 1 function under an x86 target in sgcl/ and src/ (SGCL_TARGET_X86_WIDE 1); 0 under '
                    'a spelling the tool cannot place; 1 file not read: the list is incomplete'], status=2)
        finally:
            os.chmod(os.path.join(listing, 'src/b.cpp'), 0o644)

        # round 3 (R2-D1 and its class): a macro is x86 only when every definition of it the tool reads is x86; a
        # definition of another place, of none, or one the tool cannot resolve leaves it unplaced
        macros, macros_base = make_macros(root)
        macros_text = fixture('macros_untested.txt', macros_base)
        expect('macros_untested', run(tool, root, macros, macros_base, macros_text), 0, [])
        msrc = 'src/core/widget_macros.cpp'

        def where(name):
            return '%s:%d' % (msrc, function_line(MACROS_SOURCE, name))

        def macro_variant(name, old, new, findings):
            if old not in macros_text:
                raise RuntimeError('%s: %r is not in macros_untested.txt' % (name, old))
            text = macros_text.replace(old, new)
            expect(name, run(tool, root, macros, macros_base, text), 1 if findings else 0,
                   [f % {'line': line_of(text, new.split(' scalar ')[0])} if '%(line)' in f else f
                    for f in findings])

        for fn, spelling in MACROS_UNPLACED:
            macro_variant('untested_%s' % fn, 'SIMD: %s scalar 4.0 ns simd 1.5 ns' % fn,
                          'SIMD: %s scalar untested simd untested' % fn,
                          ['SIMD: line %%(line)d: untested for %s (%s), under %s, a spelling the tool cannot place as '
                           'x86' % (fn, where(fn), spelling)])
        helper_arm64 = 'HELPER_ARM64 (SGCL_INLINE_ARM64_CRYPTO | SGCL_TARGET_ARM64_CRYPTO)'
        macro_variant('untested_macro_helper_arm64', 'SIMD: macro_helper_arm64 scalar 3.0 ns simd 1.1 ns',
                      'SIMD: macro_helper_arm64 scalar untested simd untested',
                      ['SIMD: line %%(line)d: untested for macro_helper_arm64 (%s), under %s, not an x86 target '
                       '(untested is for a function under an x86 target alone)' % (where('macro_helper_arm64'),
                                                                                  helper_arm64)])
        macro_variant('macro_helper_arm64_asks_a_line', 'SIMD: macro_helper_arm64 scalar 3.0 ns simd 1.1 ns std none '
                      'kept simd' + FIXTURE_SEAT + '\n', '',
                      ['SIMD: no line for macro_helper_arm64 (%s, under a target attribute)' % where('macro_helper_arm64')])
        macro_variant('macro_continued_asks_one_line', 'SIMD: macro_continued_x86 scalar untested simd untested std '
                      'none kept simd\n', '', ['SIMD: no line for macro_continued_x86 (%s, under a target attribute)'
                                               % where('macro_continued_x86')])
        macro_variant('untested_macro_never_defined', 'SIMD: macro_cpu_x86',
                      'SIMD: macro_never_defined scalar untested simd untested std none kept simd\nSIMD: macro_cpu_x86',
                      ['SIMD: line %(line)d: untested names no function the diff adds under an x86 target'])
        unplaced_lines = ['%s %s %s (a spelling the tool cannot place: not counted as x86)' % (where(fn), fn, s)
                          for fn, s in MACROS_UNPLACED]
        per = sorted('%s 1' % s for _, s in MACROS_X86)
        x86_list('macros_x86_targets', macros,
                 ['%s %s %s' % (where(fn), fn, s) for fn, s in MACROS_X86] + unplaced_lines +
                 ['progress_check: %d functions under an x86 target in sgcl/ and src/ (%s); %d under a spelling the '
                  'tool cannot place' % (len(MACROS_X86), ', '.join(per), len(MACROS_UNPLACED))])

        # DESIGN 1461: what the diff answers by itself, reasons that name nothing, the build service's requests
        answers_checks(tool, root, full, full_base, complete)

        # bad calls
        def bad(name, args):
            r = subprocess.run([sys.executable, '-I', tool] + args, capture_output=True, text=True)
            if r.returncode != 2:
                failures.append(name)
                print('FAIL %s: exit %d (expected 2)\n%s' % (name, r.returncode, r.stdout + r.stderr))
            else:
                print('ok   %s' % name)

        drop_checks(tool, root)

        progress = os.path.join(root, 'progress.txt')
        not_json =os.path.join(root, 'not.json')
        with open(not_json, 'w') as f:
            f.write('{"code": "R1"}')
        not_git = os.path.join(root, 'not-git')
        os.makedirs(not_git, exist_ok=True)
        bad('bad_no_arguments', [])
        bad('bad_missing_file', ['--progress', os.path.join(root, 'none.txt'), '--base', full_base,
                                 '--worktree', full])
        bad('bad_base', ['--progress', progress, '--base', '0123456789abcdef', '--worktree', full])
        bad('bad_worktree', ['--progress', progress, '--base', full_base, '--worktree', not_git])
        bad('bad_lint_json', ['--progress', progress, '--base', full_base, '--worktree', full,
                              '--lint-json', not_json, not_json])
        bad('bad_x86_targets_no_tree', ['--x86-targets', '--worktree', not_git])
        bad('bad_x86_targets_with_progress', ['--x86-targets', '--worktree', full, '--progress', progress])
        no_state = os.path.join(root, 'no-state.json')
        with open(no_state, 'w') as f:
            f.write('[{"code": "R1", "file": "src/core/widget.cpp", "line": 9, "details": []}]')
        bad('bad_lint_json_no_state', ['--progress', progress, '--base', full_base, '--worktree', full,
                                        '--lint-json', no_state, no_state])
        bad('bad_queue_no_results', ['--progress', progress, '--base', full_base, '--worktree', full,
                                     '--queue', not_git])
        bad('bad_x86_targets_with_queue', ['--x86-targets', '--worktree', full, '--queue', not_git])
    finally:
        if not a.keep:
            shutil.rmtree(root, ignore_errors=True)
    if failures:
        print('%d failed: %s' % (len(failures), ', '.join(failures)))
        return 1
    print('all passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
