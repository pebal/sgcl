#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The build seat (tools/build_seat.py, tools/build_request.py; DESIGN 1303, 1308, 1322, 1343, 1373) over a tiny
CMake project of its own, made in this test's temporary directory: a git repository whose branch conservative-stack is
the tip, a package branch per case cut from it, each checked out in a worktree of its own from which the client asks,
the seat's --repo the repository's main checkout (its submodule external/gt filled), a queue and a builds directory
beside it. Nothing of the sgcl tree is built.

The tiny project: a library `sgcl` (lib/a.cpp, b.cpp over lib/value.h, whose value() is 1 at the tip; c.cpp),
`sgcl_tables`, a test program `tests_tiny` (its sources globbed from tests/ at configure time, a small gtest-like
runner: --gtest_filter, `[  FAILED  ]` lines, exit 1 on a failure), a benchmark `bench_tiny` printing
`ns=<lib_value() * 100>` and a benchmark `bench_bm` from benchmarks/bm.cpp (a package's benchmark source); stubs of
tests/fuzz/run.sh and tools/run_blocks.py that print what they were given, and of the gate's three checks. The
packages are described where PACKAGES defines them.

The form checked (DESIGN 1343): one build path, bp/, where every build runs; the base built in place under it, with
the targets the requests asked for, per configuration; a directory per package and configuration made from the base
by copy-on-write at the package's first request of it, renamed to the build path for each request and back; it does
not follow the tip; a package that merged the tip is refused until the coordinator's --remake.

Checked: the order of arrival and one request at a time, a build directory kept between requests; what runs leave in a
directory put back before the next request lays its files (neither refused nor built; a tracked directory a run
replaced by a file or a link, and a read-only directory, put right); a time cap ending a run and its child; a dead
runner's request answered and not run again; a second runner refused; the set of a worktree (a changed, an added, a
removed file, committed or not, an untracked one) built as it stood when the request was made, an edit after it
reaching nothing, its blobs written into the seat's store and never into the repository; a failed build of one package
leaving another's directory as it was; the new tests on the old code, also over a fix round's previous commit; the
measurement on the tip alone and with the package; the hold; a result never half written; the fuzz, pages and probe
forms, the pages building the library and its tables alone; the hand-over (copies a later request does not change, a
program naming an unlisted helper refused); malformed requests and the old forms refused, the runner going on; the
tip's rules lint plugin, built again once when a remade directory's tip changed it; a stop and a restart; a file the
directory's tip changed since the package's base refused by name, taken once it equals the tip's or the worktree merged
the tip; two packages asked in turn compiling nothing of each other's; the tip moving under a package, its directory
staying; the gate's --verify accepting the true set and refusing one blob different, one file missing, one file too
many (the trees read in the seat's store); the drop removing every directory of the package, its hand-overs and
payloads, the base kept; a reviewer's probe built in a directory of its own, never verified as the package's, the
author's next request compiling nothing (after a probe that built, one whose build failed and one a dead runner left);
a request of the tip's own branch building the tip alone. Round 1 of DESIGN 1322's review: a file name beginning with a
double quote carried with its own blob, one holding a newline refused; a merge in progress refused until committed;
--verify by the laid tree and --checks; a submodule pointer a package moves refused, and never verified; a former-form
--json refused. DESIGN 1311, over stubs that speak the real tools' arguments, summary lines and statuses: the three
checks; coro_stack_spill never reading an object a former composition of the package left; the compile time; ctest
entries; a helper list a former composition wrote; the client's guard on --hold; the rules lint over the whole tree in
the merge gate's form (DESIGN 1525), refusing what the gate refuses; a rules-lint error of the build named as one; an
empty submodule refused at the start; the launcher stripped. DESIGN 1316: helpers current on a tree that globs its
sources, a Debug program handed over with its debug information packed (side A's packed before the package's build,
members of one name), inputs with shell characters. A file the directory holds not written again; two configurations
apart; the checks after another package's reading only this one's files. A --fuzz request of a harness whose oracle's
header the real run.sh finds by itself. tests/fuzz/run.sh itself (the real one, with LLVM's clang and libFuzzer): one
memory object per set, a harness compiled and linked again when a header it includes changed and not when another file
did, a library directory another generator configured made again with Ninja (DESIGN 1344). The later list of 1322: a
stray worktree entry of the repository never pruned, a file of --file counted against the cap, --verify --checks
refusing every answer that built another composition, a header name git quotes read with -z, the tools' lines at most
120 wide, a Mach-O string table outside __LINKEDIT read. The cases 80 to 96, one per point of the form and fix of DESIGN
1343, each named where it stands. The cases 97a to 97h, of round 1 of its review, each in a seat of its own that starts
with no base: a first request naming no target, one for a target only the package adds, a start finding the base's
making, a stop during the base's build, two branches of one directory name, every kind of first request, every state of
a configuration, the coordinator's fields and --priority. The cases 98a to 98h, of DESIGN 1373, each in a seat of its
own: side A in a tip directory made from the base, its programs kept and handed over again without a build, the old code
in an old directory compiling at a second check what changed, the package's directory compiling 0 units after either;
--measure-file; --withdraw; a drop of every kind; a runner killed while it makes a tip or old directory or keeps a
program; a side A made from a base past the package's tip, laid back at that tip. Round 1 of its review: a runner killed
inside the removal of a kept tree (98j) and of a tip and an old directory (98k), each caught by the case on a tip of BIG
more files, the next start finishing the removal and nothing half removed handed over or reused; a withdrawn request's
waiting client ending with status 4 (98f). The cases 98m to 98p, of DESIGN 1468, in one seat of their own, run the real
tools over the tiny project's sgcl/: the layout asserts (green, red with the regenerated lines handed over as a patch,
the patch laid in the worktree and green, no verdict), the GCC check (no verdict without GCC; with it green, the seat's
memo answering a second request whole, red), the header budget (the headers a change reaches with their rows, red past a
row, a changed row alone, nothing to read, a line of the table that is no row reading every header, the tool missing)
and the inline audit (a long body named, a detail header through its umbrella, a header clang does not read, a status
the tool does not give, nothing to read). The cases 98q to 98v, of DESIGN 1524 and 1525, each in a seat of its own: a
request for all split into the configurations its build graph holds, the main one last, nothing of all left after them,
also when the tree gains and loses a variant, the base never asked for all and keeping nothing of it for the next
package; another package's request served between two pieces; the configurations after a failing one cancelled and the
answer given at once; the decisions log merged with the tip's, refused on a conflict; a rules-lint mark with no finding
refused; a split all withdrawn by its piece and answered at a drop, the client refusing the seat's field "piece". The
last case drops every package.

SGCL_BUILD_SEAT_TEST_TOOLS=<dir> runs the cases against <dir>/tools/build_seat.py and build_request.py (the tools of
another commit: the old-code check of a package of the seat). Skipped (status 77) without cmake or ninja. Run alone:
ctest -R build_seat, or python3 -I this file.
"""
import contextlib
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(os.environ.get('SGCL_BUILD_SEAT_TEST_TOOLS') or ROOT, 'tools')
SEAT = os.path.join(TOOLS, 'build_seat.py')
CLIENT = os.path.join(TOOLS, 'build_request.py')
COORDINATOR = {'SGCL_BUILD_SEAT_COORDINATOR': '1'}
BIG = 6000   # files under data/big/ in the cases 98j and 98k: a removal of ~0.3 s, a clone of ~1 s   # the client's guard on --hold and --release (DESIGN 1311)

M_TEXT = ''.join('line %d of a file no build reads\n' % k for k in range(1, 21))
REL_TEST = '''#include <cstdio>
#include <cstdlib>
#include <string>
static std::string env_or(const char* name, const char* built) {
    const char* e = std::getenv(name);
    return e && *e ? e : built;
}
int main() {
    std::string root = env_or("SGCL_TEST_SOURCE_DIR", ROOT);
    std::string helper = HELPER;
    if (const char* d = std::getenv("SGCL_TEST_HELPER_DIR"); d && *d) helper = std::string(d) + helper.substr(helper.rfind('/'));
    char data[64] = {0};
    if (FILE* f = std::fopen((root + "/data/rel.txt").c_str(), "r")) { std::fread(data, 1, 63, f); std::fclose(f); }
    char out[64] = {0};
    if (FILE* p = popen(helper.c_str(), "r")) { std::fread(out, 1, 63, p); pclose(p); }
    std::printf("%%s: data %%s, helper %%s\\n", "%s", data, out);
}
'''


BENCH = r'''#include <lib/value.h>
int dup_x();
int dup_y();
#include <cstdio>
#include <cstdlib>
#include <string>
int main() {
    const char* t = std::getenv("SGCL_TEST_SOURCE_DIR");
    const char* h = std::getenv("SGCL_TEST_HELPER_DIR");
    int tree = 0;
    if (t && h) {
        if (FILE* f = std::fopen((std::string(t) + "/data/rel.txt").c_str(), "r")) { tree = 1; std::fclose(f); }
    }
    if (dup_x() + dup_y() != 3) return 1;   // the two members of one name in libdup.a, linked
    std::printf("case=tiny ns=%d ops=5 tree=%d\n", lib_value() * 100, tree);
}
'''
# the benchmark under benchmarks/: a package adds a case to it (%s: its extra output)
BM = ('#include <lib/value.h>\n#include <cstdio>\n'
      'int main() { std::printf("case=bm ns=%%d%s\\n", lib_value() * 100); }\n')

# The stubs of the three checks (their arguments, their summary lines and exit statuses are the real tools'): a
# finding is a changed file holding the marker LINT_FINDING, IWYU_FINDING, or an object holding CORO_FINDING. The rules
# lint stub, as rules_lint.py: over the whole tree (the seat's form since DESIGN 1525, the merge gate's: --memo,
# --memo-verify, --json) every source and header of lib/ and tests/, its finding on the line holding the marker, a
# mark `// rules-lint: ok <reason>` covering a finding on its line or on the line below it, and a mark that covers none
# refused in the section `== marks`; with --changed (the seat's form before) the changed files alone, mapping a changed
# header to its units by the dependency files (.d) under --build, and no mark checked. It names its version (the
# tip's v1, a package's v2) on its first line
RULES_LINT_STUB = r'''import json, os, re, subprocess, sys
VERSION = '%s'
args = sys.argv[1:]
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if '--changed' not in args:
    print('rules_lint: stub ' + VERSION + ', the whole tree: ' + ' '.join(args))
    rows = set(l.strip() for l in open(os.path.join(root, 'tools', 'rules_lint_baseline.txt')) if l.strip())
    units = 0
    found, marks = [], {}
    for top in ('lib', 'tests'):
        for d, _, fs in os.walk(os.path.join(root, top)):
            for f in sorted(fs):
                if not f.endswith(('.cpp', '.h')):
                    continue
                units += f.endswith('.cpp')
                rel = os.path.relpath(os.path.join(d, f), root)
                lines = open(os.path.join(d, f), errors='replace').read().split('\n')
                for i, l in enumerate(lines, 1):
                    m = re.search(r'//\s*rules-lint:\s*ok\b(.*)$', l)
                    if m:
                        marks[(rel, i)] = m.group(1).strip()
                    if 'LINT_FINDING' in l:
                        found.append((rel, i))
    used, out = set(), []
    for rel, i in found:
        mark = (rel, i) if (rel, i) in marks else (rel, i - 1) if (rel, i - 1) in marks else None
        if mark:
            used.add(mark)
        state = 'marked' if mark else 'baselined' if 'X1 ' + rel in rows else 'NEW'
        out.append({'code': 'X1', 'file': rel, 'line': i, 'details': ['a stub finding'], 'state': state})
    if out:
        print('== X1 a stub finding: %%d' %% len(out))
        for r in out:
            print('  %%s:%%d: [%%s] a stub finding' %%(r['file'], r['line'], r['state']))
    bad = [(k, v) for k, v in sorted(marks.items()) if k not in used]
    if bad:
        print('== marks')
        for (rel, i), why in bad:
            print('  %%s:%%d: a rules-lint mark with no finding on its line (%%s)' %% (rel, i, why or '-'))
    if '--json' in args:
        json.dump(out, open(args[args.index('--json') + 1], 'w'))
    if '--memo' in args:
        print('rules_lint: memo ' + args[args.index('--memo') + 1] + ': 0 hits, ' + str(units) + ' misses')
    new = sum(1 for r in out if r['state'] == 'NEW')
    print('rules_lint: ' + str(units) + ' units (' + str(units) + ' lib) in 0 s (configure 0 s), ' + str(new) +
          ' new, ' + str(sum(1 for r in out if r['state'] == 'baselined')) + ' baselined, ' +
          str(sum(1 for r in out if r['state'] == 'marked')) + ' marked, 0 fallback, 0 by a new road; per code: ' +
          ('X1=' + str(len(out)) if out else ''))
    sys.exit(1 if new or bad else 0)
base = args[args.index('--changed') + 1]
build = args[args.index('--build') + 1]
print('rules_lint: stub ' + VERSION)
changed = subprocess.run(['git', '-C', root, 'diff', '--name-only', base], capture_output=True, text=True).stdout.split()
ours = [c for c in changed if c.startswith(('lib/', 'tests/')) and c.endswith(('.cpp', '.h'))]
if not ours:
    print('rules_lint: --changed ' + base + ': ' + str(len(changed)) + ' files changed, none a source or header of '
          'sgcl/, src/ or tests/: no unit to read')
    sys.exit(0)
print('rules_lint: --changed ' + base + ': ' + str(len(changed)) + ' files changed')
units = set(c for c in ours if c.endswith('.cpp'))
headers = [c for c in ours if c.endswith('.h')]
if headers:
    # as rules_lint: the dependency files (.d) under --build, one per unit, named after its object
    by, files = set(), 0
    for d, _, fs in os.walk(build):
        for f in fs:
            if f.endswith('.d'):
                files += 1
                words = open(os.path.join(d, f)).read().replace('\\\n', ' ').split()
                if any(w.endswith('/' + h) or w == h for w in words for h in headers):
                    by.add(os.path.relpath(os.path.join(d, f), build)[:-2])
    print('rules_lint: headers by ' + str(files) + ' dependency files (.d) of ' + build + ': ' + str(len(by)) +
          ' units include them: ' + ' '.join(sorted(by)))
    units |= by
base_rows = set()
with open(os.path.join(root, 'tools', 'rules_lint_baseline.txt')) as f:
    base_rows = set(l.strip() for l in f if l.strip())
new = baselined = 0
for c in ours:
    p = os.path.join(root, c)
    if os.path.exists(p) and 'LINT_FINDING' in open(p).read():
        if 'X1 ' + c in base_rows:
            baselined += 1
            print(p + ':1: warning: rules-lint X1 a stub finding [baselined]')
        else:
            new += 1
            print(p + ':1: error: rules-lint X1 a stub finding')
print('rules_lint: ' + str(len(units)) + ' units (' + str(len(units)) + ' lib) in 0 s (configure 0 s), ' + str(new) +
      ' new, ' + str(baselined) + ' baselined, 0 marked, 0 fallback; per code: ' +
      ('X1=' + str(new + baselined) if new + baselined else ''))
sys.exit(1 if new else 0)
'''

CORO_STUB = r'''import os, sys
args = sys.argv[1:]
paths = [a for k, a in enumerate(args) if a != '-j' and (k == 0 or args[k - 1] != '-j')]
objs = []
for p in paths:
    if os.path.isdir(p):
        for d, _, fs in os.walk(p):
            objs += [os.path.join(d, f) for f in fs if f.endswith('.o')]
    elif p.endswith('.o'):
        objs.append(p)
if not objs:
    print('coro_stack_spill: no object to read', file=sys.stderr)
    sys.exit(2)
hits = [o for o in objs if b'CORO_FINDING' in open(o, 'rb').read()]
# as the real tool's output came (DESIGN 1316): the last finding's second line flushed without its newline when the
# summary goes to stderr, so that the summary stands at the end of that line
for k, o in enumerate(hits):
    print(o + ': f.resume: use at 0x10 of a stack address loaded at 0x8 from frame+0x20; stored at 0x4')
    print('    f(int) [clone .resume]', end='' if k == len(hits) - 1 else '\n', flush=True)
print('coro_stack_spill: ' + str(len(objs)) + ' objects, ' + str(len(hits)) + ' clones with a finding', file=sys.stderr)
if hits:
    print()
sys.exit(1 if hits else 0)
'''

INCLUDE_CLEANER_STUB = r'''import os, subprocess, sys
args = sys.argv[1:]
base = args[args.index('--changed') + 1]
build = args[args.index('--build') + 1]
if not os.path.isfile(os.path.join(build, 'CMakeCache.txt')):
    print('include_cleaner: ' + build + ' holds no CMakeCache.txt', file=sys.stderr)
    sys.exit(2)
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
changed = subprocess.run(['git', '-C', root, 'diff', '--name-only', '--diff-filter=d', base, '--', 'lib'],
                         capture_output=True, text=True).stdout.split()
heads = [c for c in changed if c.endswith('.h')]
includers = set()
for f in os.listdir(os.path.join(root, 'lib')):
    rel = 'lib/' + f
    if rel not in changed and f.endswith(('.cpp', '.h')):
        text = open(os.path.join(root, rel)).read()
        if any('#include <' + h + '>' in text for h in heads):
            includers.add(rel)
print('include_cleaner: --changed ' + base + ': ' + str(len(changed)) + ' files of the change, ' + str(len(includers)) +
      ' that include one of them directly')
files = sorted(set(changed) | includers)
if not files:
    print('include_cleaner: the change touches no header of sgcl/ or src/ and no unit of src/: nothing to read')
    sys.exit(0)
new = 0
for f in files:
    if 'IWYU_FINDING' in open(os.path.join(root, f)).read():
        new += 1
        print(f + ':1: remove <cstdio>')
print('include_cleaner: ' + str(len(files)) + ' files, configurations gate; ' + str(new) + ' removals, 0 additions, ' +
      str(new) + ' new, 0 baselined, 0 not compiling')
sys.exit(1 if new else 0)
'''

FUZZ_STUB = ('. tests/fuzz/libs.sh\n'
             'echo "stub fuzz $1 $2 jobs=$SGCL_FUZZ_BUILD_JOBS libs=$(sgcl_fuzz_libs "$1")"\n'
             '[ -f build-fuzz/lib/CMakeCache.txt ] || cmake -S . -B build-fuzz/lib -G Ninja '
             '-DCMAKE_BUILD_TYPE=Release > /dev/null || exit 2\n'
             'cmake --build build-fuzz/lib --target sgcl > /dev/null || exit 2\n'
             'n=$(basename "$1" .cpp); n=${n%_fuzz}; mkdir -p build-fuzz/bin\n'
             'if [ -f "$1" ] && grep -q FUZZ_BROKEN "$1"; then echo "$1:1:1: error: a harness that does not build" >&2; '
             'exit 2; fi\n'
             'if [ ! -f build-fuzz/bin/$n ] || [ "$1" -nt build-fuzz/bin/$n ]; then\n'
             '    echo "object $n" > build-fuzz/bin/$n.o\n'
             '    printf "#!/bin/sh\\necho harness $n ran \\$*\\n" > build-fuzz/bin/$n; chmod +x build-fuzz/bin/$n\n'
             'fi\n'
             '[ "${SGCL_FUZZ_BUILD_ONLY:-0}" = 1 ] && exit 0\n'
             'echo "stat::number_of_executed_units: 42"\n')

# The author's four checks that start a compiler over the headers (DESIGN 1468) run the real tools of the tools under
# test, copied into the tiny project with what they import, over its own sgcl/: a module "tiny" whose header s.h holds
# a struct with its layout asserts (written by the real tool at the class's start), a table of the header budget, an
# empty baseline of the GCC check
def tool_text(name):
    path = os.path.join(TOOLS, name)
    if not os.path.isfile(path):
        return ''
    with open(path) as f:
        return f.read()


REAL_TOOLS = {'tools/' + f: tool_text(f)
              for f in ('layout_asserts.py', 'gcc_check.py', 'header_budget.py', 'unit_memo.py', 'inline_audit.py')}
S_H = '#pragma once\nnamespace sgcl::inline v1 {\nstruct pair_s {\n    int a;\n    int b;\n};\n}\n'
TINY_SGCL = dict(REAL_TOOLS, **{
    'sgcl/tiny.h': '#pragma once\n#include <sgcl/tiny/s.h>\n#include <sgcl/tiny/detail/k.h>\n',
    'sgcl/tiny/s.h': S_H,
    'sgcl/tiny/detail/k.h': '#pragma once\nnamespace sgcl::inline v1::detail {\nint tiny_k();\n}\n',
    'tools/move_bodies.d/tiny.py': 'LAYOUT_STRUCTS = [("sgcl/tiny/s.h", "pair_s")]\n',
    'tools/header_budget.txt': 'check sgcl/**/*.h\nsgcl/tiny/s.h 400 -\n',
    'tools/gcc_check_baseline.txt': '',
})
# the ctest entries whose compiler the seat's layout_asserts and header_budget take, by the tree's own rules
# (tests/tools/CMakeLists.txt, tests/headers/CMakeLists.txt)
TINY_TOOL_TESTS = '''add_test(NAME layout_asserts_check COMMAND python3 -I ${CMAKE_SOURCE_DIR}/tools/layout_asserts.py
    ${CMAKE_SOURCE_DIR} --check --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=")
set(TINY_BUDGET_CXX ${CMAKE_CXX_COMPILER})
if(APPLE AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND EXISTS /usr/bin/c++)
    set(TINY_BUDGET_CXX /usr/bin/c++)
endif()
add_test(NAME header_budget COMMAND python3 -I ${CMAKE_SOURCE_DIR}/tools/header_budget.py --root ${CMAKE_SOURCE_DIR}
    --cxx ${TINY_BUDGET_CXX} -j 3)
'''

FILES1 = {
    'CMakeLists.txt': '''cmake_minimum_required(VERSION 3.21)
project(tiny CXX)
set(CMAKE_CXX_STANDARD 20)
include_directories(${CMAKE_SOURCE_DIR})
add_library(sgcl STATIC lib/a.cpp lib/b.cpp lib/c.cpp)
target_include_directories(sgcl PUBLIC ${CMAKE_SOURCE_DIR})
add_library(sgcl_tables STATIC lib/t.cpp)
file(GLOB TESTS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/*.cpp)
add_executable(tests_tiny ${TESTS})
target_link_libraries(tests_tiny sgcl)
configure_file(${CMAKE_SOURCE_DIR}/bench/gen.cpp.in ${CMAKE_BINARY_DIR}/gen/gen.cpp)
add_executable(bench_tiny bench/b.cpp ${CMAKE_BINARY_DIR}/gen/gen.cpp)
add_library(dup STATIC lib/x/d.cpp lib/y/d.cpp)
target_link_libraries(bench_tiny dup)
target_link_libraries(bench_tiny sgcl)
if(SGCL_RULES_LINT_PLUGIN_PATH)
    add_compile_definitions(LINT_PLUGIN="${SGCL_RULES_LINT_PLUGIN_PATH}")
endif()
add_executable(bench_bm benchmarks/bm.cpp)
target_link_libraries(bench_bm sgcl)
add_executable(helper_tiny helper/h.cpp)
add_executable(tests_rel tests/rel/rel.cpp)
target_compile_definitions(tests_rel PRIVATE ROOT="${CMAKE_SOURCE_DIR}" HELPER="$<TARGET_FILE:helper_tiny>")
add_dependencies(tests_rel helper_tiny)
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/tests/helpers/tests_rel.txt CONTENT "$<TARGET_FILE:helper_tiny>\n")
add_executable(tests_unlisted tests/rel/rel.cpp)
target_compile_definitions(tests_unlisted PRIVATE ROOT="${CMAKE_SOURCE_DIR}" HELPER="$<TARGET_FILE:helper_tiny>")
add_dependencies(tests_unlisted helper_tiny)
enable_testing()
add_test(NAME tiny_ok COMMAND tests_tiny --gtest_filter=Basic.Ok)
add_test(NAME tiny_fail COMMAND tests_tiny --gtest_filter=Basic.Fail)
add_executable(tiny_ctest_prog EXCLUDE_FROM_ALL helper/h.cpp)
add_test(NAME tiny_prog COMMAND tiny_ctest_prog)
add_library(tiny_inst STATIC EXCLUDE_FROM_ALL lib/t.cpp)
install(TARGETS tiny_inst ARCHIVE DESTINATION lib)
add_test(NAME tiny_install COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --prefix ${CMAKE_BINARY_DIR}/prefix)
add_library(tiny_listed OBJECT EXCLUDE_FROM_ALL lib/c.cpp)
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/tests/tiny_objects.txt CONTENT "$<JOIN:$<TARGET_OBJECTS:tiny_listed>,\n>\n")
add_test(NAME tiny_list COMMAND ${CMAKE_COMMAND} -E cat ${CMAKE_BINARY_DIR}/tests/tiny_objects.txt)
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/tests/tiny_words.txt CONTENT "no output\n${CMAKE_BINARY_DIR}/no_such.o\n")
add_test(NAME tiny_words COMMAND ${CMAKE_COMMAND} -E cat ${CMAKE_BINARY_DIR}/tests/tiny_words.txt)
''' + TINY_TOOL_TESTS,
    'CMakePresets.json': json.dumps({'version': 3, 'configurePresets': [
        {'name': 'tiny', 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build-tiny',
         'cacheVariables': {'CMAKE_BUILD_TYPE': 'Release'}},
        {'name': 'tiny-debug', 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build-tiny-debug',
         'cacheVariables': {'CMAKE_BUILD_TYPE': 'Debug'}}] +
        # presets a case makes its first request in
        [{'name': name, 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build-' + name,
          'cacheVariables': {'CMAKE_BUILD_TYPE': 'Release'}} for name in ('tiny-two', 'tiny-lock')]}),
    '.gitignore': 'build*/\n',
    'lib/value.h': 'inline int value() { return 1; }\nint lib_value();\n',
    'lib/a.cpp': '#include <lib/value.h>\nint lib_value() { return value(); }\n',
    'lib/b.cpp': '#include <lib/value.h>\nint lib_b() { return value() + 1; }\n',
    'lib/c.cpp': 'int lib_c() { return 7; }\n',
    'lib/t.cpp': 'int table_x = 3;\n',
    'tests/runner.h': '''#pragma once
#include <string>
#include <vector>
struct TinyTest { const char* name; bool (*fn)(const std::vector<std::string>&); };
std::vector<TinyTest>& tiny_tests();
struct TinyRegister { TinyRegister(const char* n, bool (*f)(const std::vector<std::string>&)) { tiny_tests().push_back({n, f}); } };
''',
    'tests/main.cpp': '''#include <tests/runner.h>
#include <cstdio>
std::vector<TinyTest>& tiny_tests() { static std::vector<TinyTest> t; return t; }
int main(int argc, char** argv) {
    std::string filter = "*";
    std::vector<std::string> args;
    bool brief = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--gtest_filter=", 0) == 0) filter = a.substr(15);
        else if (a == "--gtest_brief=1") brief = true;
        else if (a.rfind("--gtest_", 0) != 0) args.push_back(a);
    }
    int failed = 0, ran = 0;
    for (auto& t : tiny_tests()) {
        std::string n = t.name;
        bool match = filter == n || (!filter.empty() && filter.back() == '*' && n.rfind(filter.substr(0, filter.size() - 1), 0) == 0);
        if (!match) continue;
        ++ran;
        if (!brief) std::printf("[ RUN      ] %s\\n", t.name);
        if (!t.fn(args)) { std::printf("[  FAILED  ] %s\\n", t.name); ++failed; }
        else if (!brief) std::printf("[       OK ] %s\\n", t.name);
    }
    std::printf("ran %d, failed %d\\n", ran, failed);
    return failed ? 1 : 0;
}
''',
    'tests/basic.cpp': '''#include <tests/runner.h>
#include <lib/value.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
static std::string arg(const std::vector<std::string>& a, const std::string& k) {
    for (auto& s : a) if (s.rfind(k + "=", 0) == 0) return s.substr(k.size() + 1);
    return {};
}
static TinyRegister ok("Basic.Ok", [](const std::vector<std::string>&) { return lib_value() > 0; });
static TinyRegister fail("Basic.Fail", [](const std::vector<std::string>&) { std::printf("basic.cpp:20: Failure\\n"); return false; });
static TinyRegister log_("Basic.Log", [](const std::vector<std::string>& a) {
    FILE* f = std::fopen(arg(a, "--log").c_str(), "a");
    std::fprintf(f, "start %s\\n", arg(a, "--tag").c_str()); std::fflush(f);
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    std::fprintf(f, "end %s\\n", arg(a, "--tag").c_str()); std::fclose(f);
    return true;
});
static TinyRegister sleep_("Basic.Sleep", [](const std::vector<std::string>& a) {
    std::string cmd = "sleep 1000 & echo $! > " + arg(a, "--pidfile");
    std::system(cmd.c_str());
    std::this_thread::sleep_for(std::chrono::seconds(1000));
    return true;
});
''',
    # tree=1 when the two variables name a tree that holds data/rel.txt and a helpers directory (DESIGN 1311)
    'bench/b.cpp': BENCH,
    # a benchmark under benchmarks/, whose source a package may lay over side A (DESIGN 1373, point 4)
    'benchmarks/bm.cpp': BM % '',
    # a source the configure generates in the build directory, outside CMakeFiles/: a program built with debug
    # information names its directory in its debug map (DESIGN 1316)
    'bench/gen.cpp.in': 'int generated_value() { return 4; }\n',
    # two sources of one file name in two directories: their archive holds two members d.cpp.o (as libsgcl.a holds
    # client.cpp.o 15 times), each named by the debug map with its own date (DESIGN 1316, round 2)
    'lib/x/d.cpp': 'int dup_x() { return 1; }\n',
    'lib/y/d.cpp': 'int dup_y() { return 2; }\n',
    # the stub builds the library in build-fuzz/lib as run.sh does (its own configure, so the launcher comes from
    # the environment)
    'tests/fuzz/run.sh': FUZZ_STUB,
    # the libraries a harness's oracle needs (tests/fuzz/libs.sh): one harness asks for one
    'tests/fuzz/libs.sh': 'sgcl_fuzz_libs() {\n    printf "%s" "${SGCL_FUZZ_LIBS:-}"\n'
                          '    if grep -q ORACLE_LIB "$1"; then printf " -ltinyoracle"; fi\n}\n',
    # three harnesses in two sets (the standard of three's line), one with an oracle's library
    'tests/fz/one.h': '// a header the harness one includes\n',
    'tests/fz/fuzz/one_fuzz.cpp': '#include <tests/fz/one.h>\n',
    'tests/fz/fuzz/two_fuzz.cpp': '// two, ORACLE_LIB\n',
    'tests/fz/fuzz/three_fuzz.cpp': '// fuzz std: c++23\n// three\n',
    'tools/run_blocks.py': 'import sys\nprint("stub run_blocks", " ".join(sys.argv[1:]))\n',
    'tools/rules_lint/lint.txt': 'lint 1\n',
    'data/rel.txt': 'T0',
    'lib/m.txt': M_TEXT,
    # a file a package changes and the tip changes too (case 41), a page a package removes (case 06)
    'lib/shared.txt': 'S\n',
    'docs/old.md': '# old\n',
    'helper/h.cpp': '#include <lib/w.h>\n#include <cstdio>\nint main() { std::printf("0"); }\n',
    'lib/w.h': '// a header the helpers include\n',
    # as sgcl's test programs (tests/source_root.h, tests/helper_path.h): the tree and the helper from the
    # environment first, the compiled-in paths without it
    'tests/rel/rel.cpp': REL_TEST % 'v1',
    'tools/rules_lint/build.sh': 'd=$(cd "$(dirname "$0")" && pwd)\ntouch "$d/plugin.dylib"\necho "$d/plugin.dylib"\n',
    # stubs of the three checks the seat runs (DESIGN 1311), speaking the real tools' arguments and summary lines
    'tools/rules_lint.py': RULES_LINT_STUB % 'v1',
    'tools/rules_lint_baseline.txt': '',
    'tools/coro_stack_spill.py': CORO_STUB,
    'tools/include_cleaner.py': INCLUDE_CLEANER_STUB,
}
FILES1.update(TINY_SGCL)


def write(root, files):
    for path, text in files.items():
        full = os.path.join(root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, 'w') as f:
            f.write(text)


def read(path):
    with open(path) as f:
        return f.read()


def git(cwd, *args):
    return subprocess.run(['git', '-C', cwd] + list(args), check=True, capture_output=True, text=True).stdout.strip()


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    # a zombie still answers kill(0); ps tells it apart
    st = subprocess.run(['ps', '-o', 'stat=', '-p', str(pid)], capture_output=True, text=True).stdout.strip()
    return bool(st) and not st.startswith('Z')


def wait_until(pred, cap=60):
    end = time.monotonic() + cap
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.1)
    return False




MIXED_TEST = '''#include <tests/runner.h>
int lib_b();
int lib_c();
static TinyRegister c8("Mixed.C", [](const std::vector<std::string>&) { return lib_c() == 8; });
static TinyRegister b41("Mixed.B", [](const std::vector<std::string>&) { return lib_b() == 41; });
'''
FRESH_TEST = '#include <tests/runner.h>\nstatic TinyRegister f("Fresh.Ok", [](const std::vector<std::string>&) ' \
             '{ return %s; });\n'
O_TEST = '#include <tests/runner.h>\nint lib_value();\nint lib_b();\n' \
         'static TinyRegister ten("O.Ten", [](const std::vector<std::string>&) { return lib_value() == 10; });\n'
O_TEST_R1 = O_TEST + 'static TinyRegister b42("O.B42", [](const std::vector<std::string>&) { return lib_b() == 42; });\n'

# The real tests/fuzz/run.sh and libs.sh of the tools under test (case 71), with a memory.cpp of the tiny project's own
REAL_FUZZ = {f: read(os.path.join(os.path.dirname(TOOLS), 'tests', 'fuzz', f)) if os.path.isfile(
    os.path.join(os.path.dirname(TOOLS), 'tests', 'fuzz', f)) else '' for f in ('run.sh', 'libs.sh')}
PACKAGES = {
    # value() 2, a new test, DESIGN.md and a page
    'pkgA': {'lib/value.h': 'inline int value() { return 2; }\nint lib_value();\n',
             'DESIGN.md': '# history\nentry of pkgA\n', 'docs/p.md': '# p\npkgA\n',
             'tests/value.cpp': '#include <tests/runner.h>\n#include <lib/value.h>\n#include <cstdio>\n'
                                'static TinyRegister two("Value.Two", [](const std::vector<std::string>&) {\n'
                                '    if (value() != 2) { std::printf("value.cpp:4: Failure\\n"); return false; }\n'
                                '    return true; });\n'},
    # a new test file
    'pkgB': {'tests/extra.cpp': '#include <tests/runner.h>\nstatic TinyRegister ex("Extra.Ok", '
                                '[](const std::vector<std::string>&) { return true; });\n'},
    # a file the tip changes too (case 41)
    'pkgC': {'lib/shared.txt': 'C\n'},
    # a library source that does not compile
    'pkgD': {'lib/c.cpp': 'int lib_c( { return 7; }\n'},
    # pages and a new header
    'pkgE': {'DESIGN.md': '# history\nentry of pkgE\n', 'docs/p.md': '# p\npkgE\n',
             'lib/e.h': 'inline int e() { return 5; }\n'},
    # lib_value() negative
    'pkgF': {'lib/a.cpp': '#include <lib/value.h>\nint lib_value() { return -value(); }\n'},
    # tools/rules_lint changed
    'pkgG': {'tools/rules_lint/lint.txt': 'lint 2\n'},
    # a page of its own alone: the pages' request (case 48)
    'pkgJ': {'tools/pages-note.txt': 'pages\n'},
    'pkgK': {'data/rel.txt': 'K1', 'helper/h.cpp': '#include <cstdio>\nint main() { std::printf("1"); }\n',
             'tests/rel/rel.cpp': REL_TEST % 'v2'},
    'pkgL': {'data/rel.txt': 'L2', 'helper/h.cpp': '#include <cstdio>\nint main() { std::printf("7"); }\n'},
    # committed: a changed library source, a new test, a removed file; case 06 adds uncommitted changes in its
    # worktree
    'pkgM': {'lib/c.cpp': 'int lib_c() { return 8; }\n', 'tests/mixed.cpp': MIXED_TEST},
    # a fix round (case 49): its first commit pkgO_r0 makes lib_value() ten times value(), its second also lib_b() 42
    'pkgO': {'lib/a.cpp': '#include <lib/value.h>\nint lib_value() { return value() * 10; }\n',
             'tests/o.cpp': O_TEST},
    'pkgP': {'CMakePresets.json': '{ "version": 3, '},
    # round 1 (D2): a package that also moves the submodule pointer external/gt (case 51)
    'pkgS': {'lib/s.txt': 's\n'},
    # DESIGN 1311: a package of tools alone (nothing for a check to read); one with a finding in each check and its
    # own rules lint stub (v2); one whose finding its own baseline holds; one adding a library source (the object
    # it leaves behind in the build directory); one whose build files write a helper list (D7 of review 1303)
    'pkgN': {'tools/notes.txt': 'notes\n'},
    'pkgV': {'lib/v.h': '// LINT_FINDING\ninline int v() { return 7; }\n',
             'lib/c.cpp': '#include <lib/v.h>\n// IWYU_FINDING\nextern const char coro_marker[];\n'
                          'const char coro_marker[] = "CORO_FINDING";\nint lib_c() { return v(); }\n',
             'tools/rules_lint.py': RULES_LINT_STUB % 'v2'},
    'pkgW': {'lib/b.cpp': '#include <lib/value.h>\n// LINT_FINDING\nint lib_b() { return value() + 1; }\n',
             'tools/rules_lint_baseline.txt': 'X1 lib/b.cpp\n'},
    'pkgX': {'CMakeLists.txt': FILES1['CMakeLists.txt'].replace('lib/c.cpp)', 'lib/c.cpp lib/x.cpp)', 1),
             'lib/x.cpp': 'extern const char x_marker[];\nconst char x_marker[] = "CORO_FINDING";\n'},
    'pkgU': {'CMakeLists.txt': FILES1['CMakeLists.txt'] + 'file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/tests/helpers/'
                                                          'tests_unlisted.txt CONTENT "$<TARGET_FILE:helper_tiny>\\n")\n'},
    # round 1 of review 1311 (D2): a header the helpers include (one outside `all`), a test unit through a header
    # by a quoted name that climbs out of its directory, a program of a subdirectory; a unit including by a macro
    'pkgH': {'lib/w.h': '// a header the helpers include, changed\n',
             'tests/chain.h': '#pragma once\n#include "../lib/w.h"\n',
             'tests/chain.cpp': '#include <tests/chain.h>\nint chain_value() { return 1; }\n',
             'tests/wild.cpp': '#define WILD_HEADER <lib/value.h>\n#include WILD_HEADER\nint wild() { return 2; }\n',
             # a target CMake compiles as one unity unit, which includes its members' sources (D5 of round 1)
             'CMakeLists.txt': FILES1['CMakeLists.txt'] + 'add_subdirectory(sub)\n'
                               'add_library(uni STATIC EXCLUDE_FROM_ALL uni/u1.cpp uni/u2.cpp)\n'
                               'set_target_properties(uni PROPERTIES UNITY_BUILD ON)\n',
             'uni/u1.cpp': '#include <lib/w.h>\nint u1() { return 1; }\n',
             'uni/u2.cpp': 'int u2() { return 2; }\n',
             # beside it an object a custom command builds from the same source (cd ... && c++ ...): no unit
             'sub/CMakeLists.txt': 'add_executable(sub_prog EXCLUDE_FROM_ALL s.cpp)\n'
                                   'add_custom_command(OUTPUT raw.o COMMAND ${CMAKE_CXX_COMPILER} -I${CMAKE_SOURCE_DIR} '
                                   '-c ${CMAKE_CURRENT_SOURCE_DIR}/s.cpp -o raw.o DEPENDS s.cpp)\n'
                                   'add_custom_target(sub_raw DEPENDS raw.o)\n',
             'sub/s.cpp': '#include <lib/w.h>\nint main() { return 0; }\n'},
    # case 71: the real tests/fuzz/run.sh and libs.sh, and a harness whose oracle is <zstd.h> (SGCL_BREW's)
    'pkgFz': {'tests/fuzz/run.sh': REAL_FUZZ['run.sh'], 'tests/fuzz/libs.sh': REAL_FUZZ['libs.sh'],
              'tests/fuzz/memory.cpp': '#include <cstddef>\n#include <cstdint>\n'
                                       'extern "C" int sgcl_fuzz_harness_one_input(const uint8_t*, size_t);\n'
                                       'extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) '
                                       '{ return sgcl_fuzz_harness_one_input(d, n); }\n',
              'tests/oz/fuzz/oz_fuzz.cpp': '#include <zstd.h>\n#include <cstddef>\n#include <cstdint>\n'
                                           'extern "C" int LLVMFuzzerTestOneInput(const uint8_t*, size_t n) '
                                           '{ return ZSTD_oracle(int(n)) == int(n) ? 0 : 0; }\n'},
    # (D3) a library unit the build refuses with a rules-lint error, as the tip's plugin does
    'pkgQ': {'lib/c.cpp': '#error rules-lint X9 a finding of the plugin\nint lib_c() { return 7; }\n'},
    # round 2 of 1316: the second member of a name rebuilt alone, later than the first
    'pkgZ': {'lib/y/d.cpp': 'int dup_y() { return 2; }  // changed\n'},
    # DESIGN 1316: a program listing helper_tiny as its helper without depending on it, so that its build does not
    # bring the helper up to date (case 34, on a tree whose build files glob)
    'pkgY': {'CMakeLists.txt': FILES1['CMakeLists.txt'] +
             'add_executable(tests_nodep tests/rel/rel.cpp)\n'
             'target_compile_definitions(tests_nodep PRIVATE ROOT="${CMAKE_SOURCE_DIR}" HELPER="$<TARGET_FILE:helper_tiny>")\n'
             'file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/tests/helpers/tests_nodep.txt '
             'CONTENT "$<TARGET_FILE:helper_tiny>\\n")\n'},
    # a header of a name git quotes without -z, included by a library unit (DESIGN 1327, the later list)
    'pkgZ2': {'lib/\u017c.h': 'inline int zz() { return 3; }  // LINT_FINDING\n',
              'lib/c.cpp': '#include <lib/\u017c.h>\nint lib_c() { return zz() + 4; }\n'},
}
REMOVED = {'pkgM': ['lib/m.txt']}   # files a package's commit removes
# a package's second commit: the fix round of pkgO
SECOND = {'pkgO': {'lib/b.cpp': '#include <lib/value.h>\nint lib_b() { return 42; }\n', 'tests/o.cpp': O_TEST_R1}}


def import_seat():
    sys.path.insert(0, os.path.dirname(SEAT))
    sys.dont_write_bytecode = True   # no __pycache__ in the tree's tools/
    try:
        import build_seat
    finally:
        sys.path.pop(0)
    return build_seat


def blob(text):
    return subprocess.run(['git', 'hash-object', '--stdin'], input=text, capture_output=True, text=True,
                          check=True).stdout.strip()


class BuildSeatTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix='build_seat_test-')
        cls.repo = os.path.join(cls.tmp, 'repo')
        os.makedirs(cls.repo)
        git(cls.repo, 'init', '-q', '-b', 'conservative-stack')
        git(cls.repo, 'config', 'user.email', 'seat@test')
        git(cls.repo, 'config', 'user.name', 'seat test')
        files = dict(FILES1, **{'DESIGN.md': '# history\n'})
        write(cls.repo, files)
        # the tip's layout asserts of sgcl/tiny/s.h, written by the real tool (DESIGN 1468): without them the tip's
        # check is out of date and the cases of the layout asserts are skipped
        cls.layout = subprocess.run([sys.executable, '-I', os.path.join(cls.repo, 'tools', 'layout_asserts.py'),
                                     cls.repo, '--cxx', shutil.which('c++') or 'clang++'], capture_output=True,
                                    text=True)
        cls.layout_ok = cls.layout.returncode == 0 and 'ABI layout' in read(os.path.join(cls.repo, 'sgcl/tiny/s.h'))
        git(cls.repo, 'add', '--', *sorted(files))
        # a submodule, as external/googletest: the repository's checkout holds its files, a worktree holds none
        git(cls.repo, 'update-index', '--add', '--cacheinfo', '160000,%s,external/gt' % blob('gt'))
        git(cls.repo, 'commit', '-q', '-m', 'tip')
        write(cls.repo, {'external/gt/gt.txt': 'the submodule\n'})
        cls.tip0 = git(cls.repo, 'rev-parse', 'HEAD')
        cls.c = {}
        for name, files in PACKAGES.items():
            git(cls.repo, 'checkout', '-q', '-b', name, cls.tip0)
            write(cls.repo, files)
            git(cls.repo, 'add', '--', *sorted(files))
            for gone in REMOVED.get(name, []):
                git(cls.repo, 'rm', '-q', '--', gone)
            git(cls.repo, 'commit', '-q', '-m', name)
            cls.c[name] = git(cls.repo, 'rev-parse', 'HEAD')
            if name in SECOND:
                cls.c[name + '_r0'] = cls.c[name]
                write(cls.repo, SECOND[name])
                git(cls.repo, 'add', '--', *sorted(SECOND[name]))
                git(cls.repo, 'commit', '-q', '-m', name + ' round 1')
                cls.c[name] = git(cls.repo, 'rev-parse', 'HEAD')
        git(cls.repo, 'checkout', '-q', 'conservative-stack')
        for name in PACKAGES:
            git(cls.repo, 'worktree', 'add', '-q', os.path.join(cls.tmp, 'wt', name), name)
        cls.queue = os.path.join(cls.tmp, 'queue')
        cls.builds = os.path.join(cls.tmp, 'builds')
        cls.bg = []

    @classmethod
    def tearDownClass(cls):
        for p in cls.bg:
            if p.poll() is None:
                p.kill()
                p.wait()
        for root, dirs, _ in os.walk(cls.tmp):   # a directory a case left read-only (an old tool's run)
            for d in dirs:
                if not os.path.islink(os.path.join(root, d)):
                    os.chmod(os.path.join(root, d), 0o700)
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def runner_cmd(self, once=True, extra=()):
        cmd = [sys.executable, '-I', SEAT, '--queue', self.queue, '--repo', self.repo, '--builds', self.builds,
               '--poll', '0.2'] + list(extra)
        return cmd + (['--once'] if once else [])

    def run_runner(self, env=None, extra=()):
        return subprocess.run(self.runner_cmd(extra=extra), capture_output=True, text=True, timeout=600,
                              env=dict(os.environ, **(env or {})))

    def start_runner(self, env=None, extra=(), idle_follow=False):
        # a runner that stays: without the follow of an empty queue unless a case asks for it (case 96), so that
        # what a case waits for is its own requests
        extra = tuple(extra) + (() if idle_follow else ('--no-idle-follow',))
        p = subprocess.Popen(self.runner_cmd(once=False, extra=extra), stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, env=dict(os.environ, **(env or {})))
        self.bg.append(p)
        return p

    def wt(self, branch):
        return os.path.join(self.tmp, 'wt', branch)

    def raw(self, **fields):
        """A request written as it is, past the client: version 3 on the first tip, with no file."""
        return dict({'version': 3, 'base': self.tip0, 'files': [], 'preset': 'tiny', 'jobs': 4, 'runs': []},
                    **fields)

    def submit(self, branch, *args, runs=None, raw=None, env=None, preset='tiny', cwd=None):
        for d in ('incoming', 'active', 'results', 'done', 'logs', 'payload'):
            os.makedirs(os.path.join(self.queue, d), exist_ok=True)
        if raw is not None:   # a request written as it is, past the client's checks
            rid = '%020d-raw-%d' % (time.time_ns(), os.getpid())
            with open(os.path.join(self.queue, 'incoming', rid + '.json'), 'w') as f:
                f.write(raw if isinstance(raw, str) else json.dumps(dict({'branch': branch}, **raw)))
            return rid
        cmd = [sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', preset, '-j', '4',
               '--no-wait'] + list(args)
        if runs is not None:
            path = os.path.join(self.tmp, 'req-%d.json' % time.time_ns())
            with open(path, 'w') as f:
                json.dump({'runs': runs}, f)
            cmd += ['--json', path]
        if cwd is None:
            cwd = self.wt(branch) if os.path.isdir(self.wt(branch)) else self.repo
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, env=dict(os.environ, **(env or {})))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout.strip().splitlines()[-1]

    def serve(self, branch, *args, runs=None, raw=None, preset='tiny', cwd=None):
        rid = self.submit(branch, *args, runs=runs, raw=raw, preset=preset, cwd=cwd)
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        return self.result(rid)

    def result(self, rid):
        with open(os.path.join(self.queue, 'results', rid + '.json')) as f:
            return json.load(f)

    def steps(self, res, kind):
        return [s for s in res['steps'] if s['kind'] == kind]

    def home(self, branch, preset='tiny', kind='package'):
        """A package's directory of a configuration (DESIGN 1343): dirs/<package>/<preset>/<kind>."""
        return os.path.join(self.builds, 'dirs', branch, preset, kind)

    def copy(self, branch, preset='tiny', kind='package'):
        """The tree of a package's directory, as it lies between requests (under its own name)."""
        return os.path.join(self.home(branch, preset, kind), 'tree')

    def bdir(self, branch, preset='tiny', kind='package'):
        """The build directory of a package's directory, as it lies between requests."""
        return os.path.join(self.home(branch, preset, kind), 'build', preset)

    def bp_bdir(self, preset='tiny'):
        """The build directory as every build of the seat names it: under the one build path."""
        return os.path.join(self.builds, 'bp', 'build', preset)

    def state(self, branch, preset='tiny', kind='package'):
        return json.loads(read(os.path.join(self.home(branch, preset, kind), 'state.json')))

    @contextlib.contextmanager
    def entered(self, branch, preset='tiny', kind='package'):
        """A package's directory under the build path, as a request holds it, for a case that reads its build
        files between requests (no runner runs then); renamed back whatever the case does."""
        bp = os.path.join(self.builds, 'bp')
        os.rename(self.home(branch, preset, kind), bp)
        try:
            yield bp
        finally:
            os.rename(bp, self.home(branch, preset, kind))

    def copy_file(self, branch, path):
        p = os.path.join(self.copy(branch), path)
        return read(p) if os.path.exists(p) else None

    def files(self, res):
        return {f['path']: f for f in res['composition']['files']}

    def held(self):
        with open(os.path.join(self.queue, 'held.json')) as f:
            return json.load(f)

    def assert_clean_copy(self, branch):
        c = self.copy(branch)
        self.assertEqual(git(c, 'diff-files', '--name-only'), '')
        self.assertEqual(git(c, 'ls-files', '--others', '--exclude-standard'), '')

    def tip_commit(self, files, message):
        """A commit on the tip (conservative-stack, the repository's checkout)."""
        write(self.repo, files)
        git(self.repo, 'add', '--', *sorted(files))
        git(self.repo, 'commit', '-q', '-m', message)
        return git(self.repo, 'rev-parse', 'HEAD')

    def run_copy(self, prog, *args):
        return subprocess.run(prog['command'] + ''.join(' ' + shlex.quote(a) for a in args), shell=True,
                              capture_output=True, text=True).stdout

    # --- the cases ---------------------------------------------------------------------------------------------

    def test_01_order_one_at_a_time_and_persistent_builds(self):
        log = os.path.join(self.tmp, 'order.log')
        ids = [self.submit('pkgB', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Log',
                                          'args': ['--log=' + log, '--tag=%d' % k]}]) for k in range(3)]
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        results = [self.result(i) for i in ids]
        for res in results:
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(read(log).split('\n')[:-1], ['start 0', 'end 0', 'start 1', 'end 1', 'start 2', 'end 2'])
        for a, b in zip(results, results[1:]):
            self.assertLessEqual(a['finished'], b['started'])
        first, second = self.steps(results[0], 'build')[0], self.steps(results[1], 'build')[0]
        # DESIGN 1343: the base is made and built first, in place under the build path, with the request's targets:
        # tests_tiny from nothing, lib/a.cpp, b.cpp, c.cpp, tests/main.cpp and basic.cpp; the package's directory,
        # made from it, compiles pkgB's extra.cpp alone
        follow = self.steps(results[0], 'follow')[0]
        self.assertEqual((follow['units'], follow['base_made'], follow['build_dir']), (5, True, self.bp_bdir()))
        self.assertEqual(first['units'], 1)
        self.assertEqual(first['links'], 1)   # the program; an archive (ar) goes through no launcher
        self.assertGreater(first['compile_user'] + first['compile_sys'], 0)
        self.assertEqual((second['units'], second['configure']), (0, 'kept'))
        self.assertEqual(self.steps(results[1], 'follow'), [])
        self.assertEqual(first['build_dir'], self.bp_bdir())
        comp = results[0]['composition']
        self.assertEqual((comp['tip'], comp['base'], comp['package'], comp['directory']),
                         (self.tip0, self.tip0, 'pkgB', self.home('pkgB')))
        self.assertEqual(comp['files'], [{'path': 'tests/extra.cpp', 'mode': '100644',
                                          'blob': git(self.repo, 'rev-parse', 'pkgB:tests/extra.cpp')}])
        # the directory: its files and index the composition, its HEAD the tip, its submodule filled from the
        # repository; the build path empty between requests
        self.assertEqual(git(self.copy('pkgB'), 'write-tree'), comp['tree'])
        self.assertEqual(git(self.copy('pkgB'), 'rev-parse', 'HEAD'), self.tip0)
        self.assertEqual(os.listdir(os.path.join(self.copy('pkgB'), 'external', 'gt')), ['gt.txt'])
        self.assertFalse(os.path.exists(os.path.join(self.builds, 'bp')))
        held = [d for d in self.held()['directories'] if d['package'] == 'pkgB' and d['preset'] == 'tiny']
        self.assertEqual([(d['kind'], d['dir'], d['requests']) for d in held], [('package', self.home('pkgB'), 3)])
        self.assert_clean_copy('pkgB')

    def test_02_what_runs_leave_in_the_copy_is_put_back(self):
        # DESIGN 1322: a run of the seat writes an untracked file into the package's copy (here tests/left.cpp, which
        # the tree's glob would compile and which does not compile); a Python tool leaves its __pycache__/; a run
        # changes a tracked file. The package's next request is neither refused for them nor built with them: each
        # is put back and named in the answer; an ignored file stays
        # a run sees its directory under the build path (DESIGN 1343); between requests it lies under its own name
        left = os.path.join(self.copy('pkgB'), 'tests', 'left.cpp')
        res = self.serve('pkgB', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Log', 'args': [
            '--log=' + os.path.join(self.builds, 'bp', 'tree', 'tests', 'left.cpp'), '--tag=x']}])
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(read(left), 'start x\nend x\n')
        write(self.copy('pkgB'), {'tools/__pycache__/t.cpython-314.pyc': 'bytecode\n',
                                  'lib/c.cpp': 'int lib_c() { return 70; }\n', 'build-mine/kept.txt': 'ignored\n'})
        res = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(sorted(res['copy_put_back']), ['removed: tests/left.cpp', 'removed: tools/__pycache__/',
                                                         'written again: lib/c.cpp'])
        self.assertTrue(any('put back before the files were laid (3 path(s)' in n for n in res['notes']), res['notes'])
        self.assertFalse(os.path.exists(left))
        self.assertFalse(os.path.exists(os.path.join(self.copy('pkgB'), 'tools', '__pycache__')))
        self.assertEqual(self.copy_file('pkgB', 'lib/c.cpp'), FILES1['lib/c.cpp'])
        self.assertEqual(self.copy_file('pkgB', 'build-mine/kept.txt'), 'ignored\n')
        self.assert_clean_copy('pkgB')
        # nothing left, nothing named
        res = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual((res['outcome'], self.steps(res, 'build')[0]['units']), ('ok', 0))
        self.assertNotIn('copy_put_back', res)
        # round 1 (D1): a run replaces the tracked directory data/ with a file and bench/ with a link to a directory
        # outside the copy. The untracked paths go first, then the tracked files are written again: every tracked
        # file is back, the outside directory untouched
        copy = self.copy('pkgB')
        outside = os.path.join(self.tmp, 'outside')
        write(outside, {'keep.txt': 'mine\n'})
        shutil.rmtree(os.path.join(copy, 'data'))
        write(copy, {'data': 'a file where a directory was\n'})
        shutil.rmtree(os.path.join(copy, 'bench'))
        os.symlink(outside, os.path.join(copy, 'bench'))
        res = self.serve('pkgB', '--hand', 'bench_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(git(copy, 'ls-files', '-d'), '')
        self.assertTrue({'removed: data', 'removed: bench', 'written again: data/rel.txt',
                         'written again: bench/b.cpp'} <= set(res['copy_put_back']), res['copy_put_back'])
        self.assertEqual(self.copy_file('pkgB', 'data/rel.txt'), FILES1['data/rel.txt'])
        self.assertFalse(os.path.islink(os.path.join(copy, 'bench')))
        self.assertEqual(sorted(os.listdir(outside)), ['keep.txt'])
        self.assertEqual(read(os.path.join(outside, 'keep.txt')), 'mine\n')
        self.assert_clean_copy('pkgB')
        # round 1 (L4): a directory a run left without write permission is removed too
        write(copy, {'tests/ro/inner/f.txt': 'x\n'})
        os.chmod(os.path.join(copy, 'tests', 'ro', 'inner'), 0o500)
        os.chmod(os.path.join(copy, 'tests', 'ro'), 0o500)
        try:
            res = self.serve('pkgB', '--hand', 'bench_tiny')
        finally:
            for d in ('tests/ro', 'tests/ro/inner'):
                if os.path.isdir(os.path.join(copy, d)):
                    os.chmod(os.path.join(copy, d), 0o700)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['copy_put_back'], ['removed: tests/ro/'])
        self.assert_clean_copy('pkgB')

    def test_03_cap_ends_the_run_and_its_children(self):
        pidfile = os.path.join(self.tmp, 'cap.pid')
        res = self.serve('pkgB', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Sleep', 'cap': 3,
                                        'args': ['--pidfile=' + pidfile]}])
        step = self.steps(res, 'test')[0]
        self.assertTrue(step['timed_out'])
        self.assertEqual(res['outcome'], 'failed')
        self.assertTrue(any('TIMEOUT' in f for f in step['failing']), step)
        child = int(read(pidfile))
        self.assertTrue(wait_until(lambda: not alive(child), 10), 'the run\'s child outlived its cap')

    def test_04_dead_runner_request_answered_not_rerun(self):
        pidfile = os.path.join(self.tmp, 'dead.pid')
        rid = self.submit('pkgB', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Sleep',
                                         'cap': 600, 'args': ['--pidfile=' + pidfile]}])
        p = self.start_runner()
        self.assertTrue(wait_until(lambda: os.path.exists(pidfile) and os.path.getsize(pidfile) > 0, 300))
        p.send_signal(signal.SIGKILL)
        p.wait()
        child = int(read(pidfile))
        os.killpg(os.getpgid(child), signal.SIGKILL)   # the orphaned run: the test's own cleanup
        os.remove(pidfile)
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'failed')
        self.assertIn('runner ended while serving', res['reason'])
        self.assertTrue(os.path.exists(os.path.join(self.queue, 'done', rid + '.json')))
        self.assertFalse(os.path.exists(pidfile), 'the request was run again')

    def test_05_second_runner_refused(self):
        p = self.start_runner()
        lock = os.path.join(self.queue, 'runner.lock')
        self.assertTrue(wait_until(lambda: os.path.exists(lock) and read(lock).strip() == str(p.pid), 30))
        r = self.run_runner()
        self.assertEqual(r.returncode, 3)
        self.assertIn('another runner serves', r.stderr)
        self.assertIn(str(p.pid), r.stderr)
        p.terminate()
        p.wait()

    def test_06_set_of_a_worktree(self):
        # DESIGN 1322: committed, pkgM changes lib/c.cpp, adds tests/mixed.cpp and removes lib/m.txt; not committed,
        # its worktree changes lib/b.cpp, adds tests/fresh.cpp (untracked) and removes docs/old.md. The request
        # carries all six as they stand when it is made: edits after it reach nothing of it
        wt = self.wt('pkgM')
        # round 1 (D3): a name holding a newline is refused by name; a name beginning with a double quote is carried
        # with its own blob, not that of the file its unquoted name gives
        write(wt, {'n\nl': 'newline\n'})
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait',
                            '--target', 'sgcl'], cwd=wt, capture_output=True, text=True)
        os.remove(os.path.join(wt, 'n\nl'))
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("'n\\nl'", r.stderr)
        write(wt, {'"q"': 'Q\n', 'q': 'X\n'})
        write(wt, {'lib/b.cpp': '#include <lib/value.h>\nint lib_b() { return value() + 40; }\n',
                   'tests/fresh.cpp': FRESH_TEST % 'true'})
        os.remove(os.path.join(wt, 'docs', 'old.md'))
        rid = self.submit('pkgM', '--test', 'tests_tiny:Mixed.*', '--test', 'tests_tiny:Fresh.*')
        write(wt, {'lib/b.cpp': '#include <lib/value.h>\nint lib_b() { return value() + 50; }\n',
                   'tests/fresh.cpp': FRESH_TEST % 'false', 'docs/old.md': '# old, again\n'})
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.files(res), {
            'lib/c.cpp': {'path': 'lib/c.cpp', 'mode': '100644', 'blob': git(self.repo, 'rev-parse', 'pkgM:lib/c.cpp')},
            'tests/mixed.cpp': {'path': 'tests/mixed.cpp', 'mode': '100644', 'blob': blob(MIXED_TEST)},
            'lib/m.txt': {'path': 'lib/m.txt', 'removed': True},
            'lib/b.cpp': {'path': 'lib/b.cpp', 'mode': '100644',
                          'blob': blob('#include <lib/value.h>\nint lib_b() { return value() + 40; }\n')},
            'tests/fresh.cpp': {'path': 'tests/fresh.cpp', 'mode': '100644', 'blob': blob(FRESH_TEST % 'true')},
            'docs/old.md': {'path': 'docs/old.md', 'removed': True},
            '"q"': {'path': '"q"', 'mode': '100644', 'blob': blob('Q\n')},
            'q': {'path': 'q', 'mode': '100644', 'blob': blob('X\n')}})
        self.assertEqual(self.copy_file('pkgM', '"q"'), 'Q\n')
        for name in ('"q"', 'q'):
            os.remove(os.path.join(wt, name))
        self.assertEqual([('ran 2, failed 0' in read(s['log']), 'ran 1, failed 0' in read(s['log']))
                          for s in self.steps(res, 'test')], [(True, False), (False, True)])
        self.assertIn('value() + 40', self.copy_file('pkgM', 'lib/b.cpp'))
        self.assertIsNone(self.copy_file('pkgM', 'lib/m.txt'))
        self.assertIsNone(self.copy_file('pkgM', 'docs/old.md'))
        # the blobs are the seat's store's now, never the repository's (DESIGN 1343), the request's payload is gone,
        # and nothing was written in the worktree
        fresh = blob(FRESH_TEST % 'true')
        self.assertEqual(subprocess.run(['git', '-C', os.path.join(self.builds, 'git'), 'cat-file', '-e',
                                         fresh]).returncode, 0)
        self.assertNotEqual(subprocess.run(['git', '-C', self.repo, 'cat-file', '-e', fresh],
                                           stderr=subprocess.DEVNULL).returncode, 0)
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'payload', rid)))
        self.assertEqual((read(os.path.join(wt, 'lib', 'b.cpp')), read(os.path.join(wt, 'docs', 'old.md'))),
                         ('#include <lib/value.h>\nint lib_b() { return value() + 50; }\n', '# old, again\n'))
        self.assert_clean_copy('pkgM')

    def test_09_failed_build_leaves_the_copy_right_for_another_package(self):
        # pkgD's build fails in its own directory; pkgB's next request, in its own, builds nothing of pkgD's
        self.assertEqual(self.serve('pkgB', '--test', 'tests_tiny:Extra.Ok')['outcome'], 'ok')
        res = self.serve('pkgD', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'failed')
        self.assertIn('build of pkgD\'s composition failed', res['reason'])
        self.assertEqual(self.copy_file('pkgD', 'lib/c.cpp'), 'int lib_c( { return 7; }\n')
        # DESIGN 1343: pkgD's failed build stays in pkgD's directory; pkgB's own, untouched, compiles nothing
        res = self.serve('pkgB', '--test', 'tests_tiny:Extra.Ok')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.steps(res, 'build')[0]['units'], 0)
        self.assertEqual(self.copy_file('pkgB', 'lib/c.cpp'), FILES1['lib/c.cpp'])
        self.assert_clean_copy('pkgB')

    def test_12_old_code(self):
        res = self.serve('pkgA', '--old-code', 'tests_tiny:Value.*', '--old-code-run')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        # both programs handed over: the requester runs them itself
        ho = res['handover']
        self.assertEqual(sorted(ho['programs']), ['new_tests_tiny', 'old_tests_tiny'])
        run = lambda p: subprocess.run([os.path.join(ho['dir'], p), '--gtest_filter=Value.*'],
                                       capture_output=True, text=True)
        self.assertEqual((run('old_tests_tiny').returncode, run('new_tests_tiny').returncode), (1, 0))
        step = [s for s in res['steps'] if s['kind'] == 'old_code' and 'verdict' in s][0]
        self.assertEqual(step['verdict'], 'failed on the old code, as expected')
        self.assertEqual(step['files'], ['tests/value.cpp'])
        self.assertTrue(any('[  FAILED  ] Value.Two' in f for f in step['failing']))
        # package 1540: the seat runs the old code without --gtest_brief, so its log names each test it started (a
        # program a signal ends prints no `[  FAILED  ]` line; progress_check reads the last `[ RUN      ]` line)
        with open(step['log']) as f:
            log = f.read()
        self.assertNotIn('--gtest_brief', log.splitlines()[0])
        self.assertIn('[ RUN      ] Value.Two\n', log)
        self.assertEqual(git(self.copy('pkgA'), 'write-tree'), res['composition']['tree'])
        self.assertIn('return 2;', self.copy_file('pkgA', 'lib/value.h'))
        self.assert_clean_copy('pkgA')
        # pkgB's test passes without pkgB's library change (it has none): as an old-code check that is not ok
        res = self.serve('pkgB', '--old-code', 'tests_tiny:Extra.*', '--old-code-run')
        self.assertEqual(res['outcome'], 'failed')
        step = [s for s in res['steps'] if s['kind'] == 'old_code' and 'verdict' in s][0]
        self.assertEqual(step['verdict'], 'the new tests PASS on the old code')

    def test_13_measure_tip_and_package(self):
        res = self.serve('pkgA', '--measure', 'bench_tiny', '--case', 'tiny=', '--field', 'ns', '--field', 'ops',
                         '--field', 'tree')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        case = self.steps(res, 'measure')[0]['cases'][0]
        self.assertEqual([r['fields']['ns'] for r in case['A']], [100.0, 100.0])
        self.assertEqual([r['fields']['ns'] for r in case['B']], [200.0, 200.0])
        # DESIGN 1311: each side runs with SGCL_TEST_SOURCE_DIR and SGCL_TEST_HELPER_DIR of its own hand-over, as
        # its command runs it (the review of 1303: under env -i the seat's runs had neither)
        self.assertEqual([r['fields']['tree'] for r in case['A'] + case['B']], [1.0] * 4)
        self.assertEqual(case['ratio_B_over_A'], {'ns': 2.0, 'ops': 1.0, 'tree': 1.0,
                                                  'maxrss': case['ratio_B_over_A']['maxrss']})
        # the two sides handed over without the seat's own runs: names of one length, in one directory
        res = self.serve('pkgA', '--measure', 'bench_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.steps(res, 'measure'), [])
        d = res['handover']['dir']
        out = [subprocess.run([os.path.join(d, side + '_bench_tiny')], capture_output=True, text=True).stdout
               for side in 'AB']
        self.assertEqual(out, ['case=tiny ns=100 ops=5 tree=0\n', 'case=tiny ns=200 ops=5 tree=0\n'])
        self.assertEqual(git(self.copy('pkgA'), 'write-tree'), res['composition']['tree'])

    def test_15_hold(self):
        # a hold runs nothing: it holds the queue until its release (or its cap); a build behind it waits
        rid = self.submit('coordinator', '--hold', '--cap', '120', '--branch', 'coordinator', env=COORDINATOR)
        behind = self.submit('pkgB', '--target', 'sgcl')
        p = self.start_runner()
        self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'active', rid + '.json')), 60))
        time.sleep(1.0)
        self.assertTrue(os.path.exists(os.path.join(self.queue, 'incoming', behind + '.json')))
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--release', rid],
                           capture_output=True, text=True, env=dict(os.environ, **COORDINATOR))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results', behind + '.json')), 300))
        p.terminate()
        p.wait()
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertTrue(res['steps'][0]['released'])
        self.assertLessEqual(res['finished'], self.result(behind)['started'])
        # a hold naming a command is refused: it runs nothing
        bad = self.serve('coordinator', raw={'version': 3, 'action': 'hold', 'cap': 5, 'command': ['sh', '-c', 'true']})
        self.assertEqual(bad['outcome'], 'refused')
        self.assertIn('unknown field(s) command', bad['reason'])

    def test_16_result_never_half_written(self):
        rid = self.submit('pkgB', '--test', 'tests_tiny:Basic.Ok')
        r = self.run_runner(env={'SGCL_BUILD_SEAT_TEST_DIE_IN_WRITE': '1'})
        self.assertEqual(r.returncode, 9)
        results = os.path.join(self.queue, 'results')
        self.assertFalse(os.path.exists(os.path.join(results, rid + '.json')))
        self.assertTrue(any(n.startswith('.tmp-') for n in os.listdir(results)))
        out = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', rid, '--wait', '2'],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 3)
        self.assertIn('in flight', out.stdout)
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'failed')
        self.assertIn('runner ended while serving', res['reason'])
        self.assertFalse(any(n.startswith('.tmp-') for n in os.listdir(results)))

    def test_17_fuzz_pages_probe(self):
        probe = os.path.join(self.tmp, 'probe.cpp')
        with open(probe, 'w') as f:
            f.write('#include <lib/value.h>\n#include <cstdio>\nint main() { std::printf("probe %d\\n", lib_value()); '
                    'return 0; }\n')
        res = self.serve('pkgB', '--fuzz', 'tests/fuzz/x_fuzz.cpp', '--pages', 'docs/a.md', '--probe', probe)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        fz = self.steps(res, 'fuzz')[0]
        self.assertEqual(fz['units'], 3)   # lib/a.cpp, b.cpp, c.cpp of the harness's library build, metered
        self.assertGreater(fz['compile_user'] + fz['compile_sys'], 0)
        self.assertIn('stub fuzz tests/fuzz/x_fuzz.cpp 0 jobs=4', read(fz['log']))
        self.assertNotIn('executed_units', read(fz['log']))   # built only: the requester runs it
        self.assertEqual(fz['program'], os.path.join(res['handover']['dir'], 'x_fuzz'))
        self.assertEqual(fz['run_with'], 'SGCL_FUZZ_BINARY=%s sh tests/fuzz/run.sh tests/fuzz/x_fuzz.cpp <seconds>'
                         % fz['program'])
        self.assertEqual(subprocess.run([fz['program'], '-x'], capture_output=True, text=True).stdout,
                         'harness x ran -x\n')
        self.assertIn('stub run_blocks docs/a.md --strict --build ' + self.bp_bdir() + ' -j 4',
                      read(self.steps(res, 'pages')[0]['log']))
        pr = self.steps(res, 'probe')[0]
        self.assertTrue(pr['ok'])
        self.assertEqual(subprocess.run([pr['program']], capture_output=True, text=True).stdout, 'probe 1\n')
        # the fuzz library's build directory lies in the package's copy, ignored: never handed over, never dirt
        self.assertTrue(os.path.isdir(os.path.join(self.copy('pkgB'), 'build-fuzz')))
        self.assert_clean_copy('pkgB')

    def test_18_handover_whole(self):
        # D1 of the review of 1303: a handed-over program reads the tree of its own composition and starts its own
        # helper, whatever the seat builds next
        res = self.serve('pkgK', '--hand', 'tests_rel', '--hand', 'bench_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        ho = res['handover']
        prog = ho['programs']['tests_rel']
        self.assertEqual(prog['from'], res['composition']['tree'])
        self.assertEqual(prog['env'], {'SGCL_TEST_SOURCE_DIR': prog['tree'], 'SGCL_TEST_HELPER_DIR': prog['helpers']})
        self.assertEqual(os.listdir(prog['helpers']), ['helper_tiny'])
        self.assertFalse(os.path.exists(os.path.join(prog['tree'], '.git')))
        self.assertTrue(os.path.exists(os.path.join(prog['tree'], 'tests', 'rel', 'rel.cpp')))
        self.assertEqual(self.run_copy(prog), 'v2: data K1, helper 1\n')
        bench = os.path.join(ho['dir'], 'bench_tiny')
        self.assertEqual(subprocess.run([bench], capture_output=True, text=True).stdout, 'case=tiny ns=100 ops=5 tree=0\n')
        with open(os.path.join(ho['dir'], 'handover.json')) as f:
            self.assertEqual(json.load(f)['programs']['tests_rel']['command'], prog['command'])
        # another package: data L2, helper 7, in its own copy
        res2 = self.serve('pkgL', '--hand', 'tests_rel')
        self.assertEqual(res2['outcome'], 'ok', json.dumps(res2, indent=1))
        self.assertEqual(self.copy_file('pkgL', 'data/rel.txt'), 'L2')
        self.assertEqual(self.run_copy(res2['handover']['programs']['tests_rel']), 'v1: data L2, helper 7\n')
        # the first copy still reads its own tree and starts its own helper
        self.assertEqual(self.run_copy(prog), 'v2: data K1, helper 1\n')
        self.assertEqual(subprocess.run([bench], capture_output=True, text=True).stdout, 'case=tiny ns=100 ops=5 tree=0\n')
        # the old-code pair: old_tests_rel runs the tip's helper over the tip's tree, new_ the package's
        res3 = self.serve('pkgK', '--old-code', 'tests_rel')
        self.assertEqual(res3['outcome'], 'ok', json.dumps(res3, indent=1))
        pr = res3['handover']['programs']
        self.assertEqual(self.run_copy(pr['old_tests_rel']), 'v2: data T0, helper 0\n')
        self.assertEqual(self.run_copy(pr['new_tests_rel']), 'v2: data K1, helper 1\n')
        self.assertNotEqual(pr['old_tests_rel']['helpers'], pr['new_tests_rel']['helpers'])
        # a program naming a helper its build files do not list is refused whole, nothing handed over
        res4 = self.serve('pkgK', '--hand', 'tests_unlisted')
        self.assertEqual(res4['outcome'], 'failed', json.dumps(res4, indent=1))
        self.assertIn('names %s' % os.path.join(self.bp_bdir(), 'helper_tiny'), res4['reason'])
        self.assertNotIn('handover', res4)
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'handover', res4['id'])))

    def test_18b_malformed_requests(self):
        # D2 of the review of 1303: a malformed request is refused, a broken package fails, and the runner goes on
        bad = [self.submit('pkgB', raw=self.raw(runs=['x'])),
               self.submit('pkgB', raw=self.raw(runs=[{'kind': 'test', 'program': 'tests_tiny', 'cap': '30'}])),
               self.submit('pkgB', raw='[1, 2'),
               self.submit('pkgB', raw=self.raw(preset='..', targets=['sgcl'])),
               self.submit('pkgB', raw=self.raw(targets=['sgcl', '--', '-C', self.tmp])),
               self.submit('pkgB', raw=self.raw(runs=[{'kind': 'pages', 'pages': ['--root', self.tmp]}])),
               self.submit('pkgB', raw=self.raw(jobs=True, targets=['sgcl'])),
               # DESIGN 1322: a file outside the tree, a blob that is no id, a removed file with a blob, a file named
               # twice, a mode no file has, a base that is no commit, nothing to build
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], files=[{'path': '../x', 'mode': '100644',
                                                                          'blob': '0' * 40}])),
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], files=[{'path': 'x', 'mode': '100644',
                                                                          'blob': 'HEAD'}])),
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], files=[{'path': 'x', 'removed': True,
                                                                          'blob': '0' * 40}])),
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], files=[{'path': 'x', 'removed': True}] * 2)),
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], files=[{'path': 'x', 'mode': '160000',
                                                                          'blob': '0' * 40}])),
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], base='1' * 40)),
               # DESIGN 1329: round 0's separate copy of a probe
               self.submit('pkgB', raw=self.raw(targets=['sgcl'], scratch=True)),
               self.submit('pkgB', raw=self.raw())]
        broken = self.submit('pkgP', '--target', 'sgcl')
        good = self.submit('pkgB', '--target', 'sgcl')
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        for rid in bad:
            res = self.result(rid)
            self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        self.assertIn('names nothing to build or run', self.result(bad[-1])['reason'])
        res = self.result(broken)
        self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        self.assertIn('CMakePresets.json of the tree does not read', res['reason'])
        self.assertEqual(self.result(good)['outcome'], 'ok')
        self.assertEqual(os.listdir(os.path.join(self.queue, 'active')), [])
        self.assertFalse(os.path.exists(os.path.join(self.tmp, 'CMakeCache.txt')))
        self.assertFalse(os.path.exists(os.path.join(os.path.dirname(self.builds), 'CMakeCache.txt')))

    def test_19_lint_package_builds_with_the_tips_plugin(self):
        tip_lint = git(self.repo, 'rev-parse', 'conservative-stack:tools/rules_lint')
        warm = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(warm['outcome'], 'ok', json.dumps(warm, indent=1))
        plugin = warm['composition']['plugin']
        self.assertEqual(plugin['source_tree'], tip_lint)
        self.assertTrue(plugin['path'].startswith(os.path.join(self.builds, 'rules-lint-src', tip_lint)))
        self.assertIn('-DSGCL_RULES_LINT_PLUGIN_PATH=' + plugin['path'],
                      read(os.path.join(self.bdir('pkgB'), 'CMakeCache.txt')).replace(
                          'SGCL_RULES_LINT_PLUGIN_PATH:FILEPATH=', '-DSGCL_RULES_LINT_PLUGIN_PATH=').replace(
                          'SGCL_RULES_LINT_PLUGIN_PATH:UNINITIALIZED=', '-DSGCL_RULES_LINT_PLUGIN_PATH='))
        # a package changing the lint builds with the tip's plugin, never its own
        res = self.serve('pkgG', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.copy_file('pkgG', 'tools/rules_lint/lint.txt'), 'lint 2\n')
        self.assertEqual(res['composition']['plugin'], plugin)
        res = self.serve('pkgG', '--test', 'tests_tiny:Basic.Ok')
        b = self.steps(res, 'build')[0]
        self.assertEqual((b['units'], b['configure']), (0, 'kept'), b)

    def test_20_restart_loses_no_request(self):
        log = os.path.join(self.tmp, 'restart.log')
        ids = [self.submit('pkgB', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Log',
                                          'args': ['--log=' + log, '--tag=' + tag]}]) for tag in ('r1', 'r2')]
        p = self.start_runner()
        self.assertTrue(wait_until(lambda: os.path.exists(log) and 'start r1' in read(log), 300))
        p.send_signal(signal.SIGTERM)
        self.assertEqual(p.wait(timeout=60), 0)
        incoming = os.listdir(os.path.join(self.queue, 'incoming'))
        self.assertEqual(sorted(incoming), sorted(i + '.json' for i in ids))
        self.assertEqual(os.listdir(os.path.join(self.queue, 'active')), [])
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'results', ids[0] + '.json')))
        self.assertEqual(self.run_runner().returncode, 0)
        for rid in ids:
            self.assertEqual(self.result(rid)['outcome'], 'ok')
        # r1 was ended at its start and served again from the start, before r2
        self.assertEqual(read(log).split('\n')[:-1], ['start r1', 'start r1', 'end r1', 'start r2', 'end r2'])

    def test_21_tip_lint_change_rebuilds_once(self):
        git(self.repo, 'merge', '-q', '--no-ff', '--no-edit', 'pkgG')
        tip_lint = git(self.repo, 'rev-parse', 'conservative-stack:tools/rules_lint')
        # DESIGN 1343: pkgB's directory does not follow the tip: it builds with its own tip's plugin, nothing again
        res = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertNotEqual(res['composition']['plugin']['source_tree'], tip_lint)
        self.assertEqual(self.steps(res, 'build')[0]['units'], 0)
        # the coordinator's remake: the base follows the tip, configured again once for the tip's plugin, and the
        # directory made from it compiles none of that again
        rid = self.submit('pkgB', '--remake', '--test', 'tests_tiny:Basic.Ok', env={'SGCL_BUILD_SEAT_COORDINATOR': '1'})
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['composition']['plugin']['source_tree'], tip_lint)
        f = self.steps(res, 'follow')[0]
        self.assertEqual(f['configure'], 're-configured (the tip\'s rules lint plugin changed)')
        self.assertGreater(f['units'], 0)
        self.assertNotEqual(self.steps(res, 'build')[0]['configure'], 're-configured (the tip\'s rules lint plugin '
                                                                       'changed)')
        res = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(self.steps(res, 'build')[0]['units'], 0)

    # --- DESIGN 1311: what a package built a directory of its own for --------------------------------------------

    def check(self, res, which):
        return [s for s in res['steps'] if s['kind'] == 'check' and s['check'] == which][0]

    def test_22_checks(self):
        three = ('--check', 'rules_lint', '--check', 'coro_stack_spill', '--check', 'include_cleaner')
        tip = git(self.repo, 'rev-parse', 'conservative-stack')
        # a package of tools alone: nothing for include_cleaner's --changed run to read, told apart from 0 findings;
        # the rules lint reads the whole tree, as the gate's run does (DESIGN 1525 point 8)
        res = self.serve('pkgN', *three)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.steps(res, 'build')[0]['targets'], ['sgcl'])
        rl, co, ic = (self.check(res, w) for w in ('rules_lint', 'coro_stack_spill', 'include_cleaner'))
        self.assertEqual((rl['exit'], rl['nothing_to_read'], rl['counts']['new'], rl['refused']), (0, False, 0, []),
                         rl)
        self.assertGreaterEqual(rl['read'], 7, rl)   # lib/a, b, c, t, x/d, y/d and the tests' units
        self.assertEqual((ic['exit'], ic['read'], ic['nothing_to_read']), (0, 0, True), ic)
        self.assertEqual((co['exit'], co['read'], co['nothing_to_read'], co['counts']),
                         (0, 3, False, {'clones_with_a_finding': 0}), co)   # lib/a.cpp, b.cpp, c.cpp
        self.assertEqual(rl['base'], tip)
        self.assertEqual(rl['tool_blob'], git(self.repo, 'rev-parse', 'conservative-stack:tools/rules_lint.py'))
        for s in (rl, co, ic):
            self.assertEqual(os.path.dirname(s['output']), res['handover']['dir'])
            self.assertTrue(os.path.exists(s['output']))
        self.assertIn('rules_lint: stub v1', read(rl['output']))
        # round 1 (D5a): the gate's one status: the commit, the outcome and the three checks
        r = self.verify(res['id'], 'pkgN', '--checks')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('the three checks ok', r.stdout)
        pkgn = res['id']
        # a package with a unit to read and nothing found: the whole tree read, 0 new
        res = self.serve('pkgB', '--check', 'rules_lint', '--check', 'include_cleaner')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        rl, ic = self.check(res, 'rules_lint'), self.check(res, 'include_cleaner')
        self.assertEqual((rl['exit'], rl['nothing_to_read'], rl['counts']['new']), (0, False, 0), rl)
        self.assertTrue(ic['nothing_to_read'])
        # a finding in each, read by the package's own stub (v2) over the whole tree of the composition
        res = self.serve('pkgV', *three)
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        rl, co, ic = (self.check(res, w) for w in ('rules_lint', 'coro_stack_spill', 'include_cleaner'))
        self.assertEqual((rl['exit'], rl['counts']['new'], rl['counts']['per_code']), (1, 1, {'X1': '1'}), rl)
        text = read(rl['output'])
        self.assertIn('rules_lint: stub v2', text)
        self.assertNotIn('stub v1', text)
        self.assertEqual(rl['tool_blob'], git(self.repo, 'rev-parse', 'pkgV:tools/rules_lint.py'))
        # what the gate refuses, named first: the new finding in the package's file
        self.assertEqual([(r['kind'], r['file'], r['line'], r['in_change']) for r in rl['refused']],
                         [('new', 'lib/v.h', 1, True)], rl)
        self.assertEqual(rl['failing'][0], 'lib/v.h:1: rules-lint X1 [NEW] a stub finding', rl['failing'])
        self.assertEqual((co['exit'], co['counts']), (1, {'clones_with_a_finding': 1}), co)
        self.assertTrue(any('lib/c.cpp.o: f.resume' in f for f in co['failing']), co['failing'])
        # DESIGN 1316: the summary line after a long output (stdout flushed in blocks, the summary on stderr) is
        # read whole, and the client prints it beside the first findings
        self.assertEqual(co['summary'], 'coro_stack_spill: 3 objects, 1 clones with a finding')
        out = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', res['id'], '--wait',
                              '5'], capture_output=True, text=True)
        self.assertEqual(out.returncode, 1, out.stdout + out.stderr)
        self.assertIn('its summary: coro_stack_spill: 3 objects, 1 clones with a finding', out.stdout)
        self.assertIn('lib/c.cpp.o: f.resume: use at 0x10', out.stdout)
        self.assertNotIn('no summary line', out.stdout)
        self.assertEqual((ic['exit'], ic['read'], ic['counts']['new']), (1, 2, 1), ic)
        r = self.verify(res['id'], 'pkgV', '--checks')
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn('the answer\'s outcome is failed, not ok', r.stdout)
        self.assertIn('the step check rules_lint is not ok', r.stdout)
        self.assertEqual(self.verify(res['id'], 'pkgV').returncode, 0)   # the same commit, without --checks
        self.assertIn('lib/c.cpp:1: remove <cstdio>', ic['failing'])
        # the package's own baseline holds its finding
        res = self.serve('pkgW', '--check', 'rules_lint')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        rl = self.check(res, 'rules_lint')
        self.assertEqual((rl['exit'], rl['counts']['new'], rl['counts']['baselined']), (0, 0, 1), rl)
        r = self.verify(res['id'], 'pkgW', '--checks')   # one check of three
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn('no step check coro_stack_spill', r.stdout)
        self.assertEqual(self.verify(pkgn, 'pkgN', '--checks').returncode, 0)
        bad = self.serve('pkgB', raw=self.raw(runs=[{'kind': 'check', 'check': 'lint_handles'}]))   # no check of it
        self.assertEqual(bad['outcome'], 'refused', json.dumps(bad, indent=1))
        self.assertIn('unknown check', bad['reason'])

    def test_23_coro_reads_this_compositions_objects(self):
        res = self.serve('pkgX', '--check', 'coro_stack_spill')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        self.assertEqual((self.check(res, 'coro_stack_spill')['read'],
                          self.check(res, 'coro_stack_spill')['counts']), (4, {'clones_with_a_finding': 1}))
        # the worktree takes lib/x.cpp out again (not committed): its object stays in the package's build directory,
        # and the check of the next composition does not read it
        wt = self.wt('pkgX')
        write(wt, {'CMakeLists.txt': FILES1['CMakeLists.txt']})
        os.remove(os.path.join(wt, 'lib', 'x.cpp'))
        try:
            res = self.serve('pkgX', '--check', 'coro_stack_spill')
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            self.assertEqual(res['composition']['files'], [])
            stale = os.path.join(self.bdir('pkgX'), 'CMakeFiles', 'sgcl.dir', 'lib', 'x.cpp.o')
            self.assertTrue(os.path.exists(stale))
            co = self.check(res, 'coro_stack_spill')
            self.assertEqual((co['read'], co['counts']), (3, {'clones_with_a_finding': 0}), co)
            self.assertNotIn(stale, read(co['objects_list']))
        finally:
            git(wt, 'checkout', '-q', 'HEAD', '--', 'CMakeLists.txt', 'lib/x.cpp')

    def test_24_compile_time(self):
        res = self.serve('pkgV', '--compile-time', 'lib/value.h', '--compile-time', 'lib/v.h',
                         '--compile-time', 'lib/c.cpp')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        b = self.steps(res, 'build')[0]
        self.assertTrue(b.get('configure_only'), b)   # nothing to build for a compile time
        ct = self.steps(res, 'compile_time')[0]
        self.assertEqual(ct['compositions'], {'before': git(self.repo, 'rev-parse', 'conservative-stack'),
                                              'after': res['composition']['tree']})
        src = ct['sources']
        for name, sides in (('lib/value.h', ('before', 'after')), ('lib/v.h', ('after',)),
                            ('lib/c.cpp', ('before', 'after'))):
            for side in sides:
                got = src[name][side]
                self.assertEqual(len(got['runs']), 2, got)
                self.assertTrue(all(r['exit'] == 0 for r in got['runs']), got)
                self.assertGreater(got['cpu'], 0, got)
                self.assertIsNotNone(got['frontend'], got)
        self.assertTrue(src['lib/v.h']['before'].get('absent'))
        form = re.compile(r'COMPILE:\s*(?P<what>\S.*?)\s+before\s+(?P<before>.+?)\s+after\s+(?P<after>.+?)\s*$')
        m = form.match(src['lib/v.h']['line'])   # tools/progress_check.py's form of the line
        self.assertEqual((m.group('what'), m.group('before')), ('lib/v.h', 'absent'), src['lib/v.h']['line'])
        self.assertRegex(m.group('after'), r'^[0-9.]+ s CPU, frontend [0-9.]+ s, backend [0-9.]+ s \(build seat')
        self.assertEqual(git(self.copy('pkgV'), 'write-tree'), res['composition']['tree'])

    def test_25_ctest(self):
        res = self.serve('pkgB', '--ctest', 'tiny_prog', '--ctest', 'tiny_install', '--ctest', 'tiny_ok')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        runs = {s['test']: s for s in self.steps(res, 'ctest')}
        self.assertTrue(all(s['passed'] for s in runs.values()), runs)
        # what each entry's command names, built by the request's one build: a program outside `all`; the files
        # the install copies
        self.assertEqual(runs['tiny_prog']['built'], ['tiny_ctest_prog'])
        self.assertIn('libtiny_inst.a', runs['tiny_install']['built'])
        self.assertEqual(runs['tiny_ok']['built'], ['tests_tiny'])
        b = self.steps(res, 'build')
        self.assertEqual(len(b), 1, b)
        self.assertTrue({'tiny_ctest_prog', 'libtiny_inst.a', 'tests_tiny'} <= set(b[0]['targets']), b[0])
        self.assertGreaterEqual(b[0]['units'], 1)
        res = self.serve('pkgB', '--ctest', 'tiny_fail')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        step = self.steps(res, 'ctest')[0]
        self.assertFalse(step['passed'])
        self.assertTrue(any('Basic.Fail' in t for t in step['tail']), step['tail'])
        res = self.serve('pkgB', '--ctest', 'no_such_entry')
        self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        self.assertIn('no_such_entry is no entry', res['reason'])
        bad = self.serve('pkgB', raw=self.raw(runs=[{'kind': 'ctest', 'name': '-R'}]))
        self.assertEqual(bad['outcome'], 'refused')
        # DESIGN 1615: a list file of the build directory the command names (as shared_exports names
        # tests/shared_exports_programs.txt): its lines that are outputs of the build are built (an object of a
        # library outside `all`, which no other command names); a list whose lines are no outputs builds nothing
        res = self.serve('pkgB', '--ctest', 'tiny_list', '--ctest', 'tiny_words')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        runs = {s['test']: s for s in self.steps(res, 'ctest')}
        listed = runs['tiny_list']['built']
        self.assertEqual(len(listed), 1, listed)
        self.assertRegex(listed[0], r'CMakeFiles/tiny_listed\.dir/lib/c\.cpp\.o$')
        self.assertEqual(runs['tiny_words']['built'], [])
        self.assertTrue(os.path.isfile(os.path.join(self.bdir('pkgB'), listed[0])), listed[0])

    def test_26_stale_helper_list(self):
        # D7 of review 1303: pkgU's build files write tests_unlisted's helper list; once its worktree no longer
        # writes it (CMakeLists.txt put back, not committed), the list a former composition left in the package's
        # build directory must not stand in for one: the hand-over is refused
        res = self.serve('pkgU', '--hand', 'tests_unlisted')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        wt = self.wt('pkgU')
        write(wt, {'CMakeLists.txt': FILES1['CMakeLists.txt']})
        try:
            res = self.serve('pkgU', '--hand', 'tests_unlisted')
            self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
            self.assertIn('names %s' % os.path.join(self.bp_bdir(), 'helper_tiny'), res['reason'])
            self.assertNotIn('handover', res)
        finally:
            git(wt, 'checkout', '-q', 'HEAD', '--', 'CMakeLists.txt')

    def test_27_hold_guard(self):
        # only the coordinator holds and releases: the client refuses both without SGCL_BUILD_SEAT_COORDINATOR=1
        env = {k: v for k, v in os.environ.items() if k != 'SGCL_BUILD_SEAT_COORDINATOR'}
        before = sorted(os.listdir(os.path.join(self.queue, 'incoming')))
        for args in (['--hold', '--cap', '30', '--branch', 'x', '--no-wait'], ['--release', 'some-id']):
            r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue] + args, cwd=self.repo,
                               capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn('SGCL_BUILD_SEAT_COORDINATOR=1', r.stderr)
        self.assertEqual(sorted(os.listdir(os.path.join(self.queue, 'incoming'))), before)
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'release', 'some-id')))

    # --- round 1 of review 1311 ------------------------------------------------------------------------------------

    def test_29_rules_lint_in_the_gates_form(self):
        # DESIGN 1525 point 8: the rules lint runs as the merge gate runs it, over the whole tree of the composition
        # (pkgH changes a header the helpers, a unity unit and a program of a subdirectory include), with the seat's
        # memo and its verification, its rows written as JSON into the hand-over; the request builds nothing
        # (configure only), and no dependency scan of the former --changed form is made
        res = self.serve('pkgH', '--check', 'rules_lint')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        b = self.steps(res, 'build')[0]
        self.assertTrue(b.get('configure_only'), b)
        rl = self.check(res, 'rules_lint')
        text = read(rl['output'])
        memo = os.path.join(self.builds, 'memo', 'rules_lint')
        self.assertIn('the whole tree: -j 4 --memo %s --memo-verify 16 --json %s' % (memo, rl['lint_rows']), text)
        self.assertNotIn('--changed', text)
        self.assertEqual(os.path.dirname(rl['lint_rows']), res['handover']['dir'])
        self.assertEqual(json.loads(read(rl['lint_rows'])), [])
        self.assertNotIn('dependency_scan', rl)
        self.assertEqual([d for d in os.listdir(self.builds) if d.startswith('seat-deps-')], [])

    def test_30_plugin_finding_stops_the_build(self):
        # D3: the tip's plugin refuses a library unit: the checks that read no build answer first, the build's
        # finding is named as a rules-lint finding, and the check that needed the build is listed as not run
        res = self.serve('pkgQ', '--check', 'rules_lint', '--check', 'coro_stack_spill')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        rl = self.check(res, 'rules_lint')
        self.assertEqual((rl['exit'], rl['counts']['new']), (0, 0), rl)
        self.assertLess(res['steps'].index(rl), res['steps'].index(self.steps(res, 'build')[0]))
        b = self.steps(res, 'build')[0]
        self.assertTrue(any('lib/c.cpp:1:2: error: rules-lint X9' in f for f in b['rules_lint_findings']), b)
        self.assertEqual(res['not_run'], ['check coro_stack_spill'])
        self.assertTrue(any('rules-lint finding of the tip\'s plugin' in n for n in res['notes']), res['notes'])
        self.assertEqual([s for s in res['steps'] if s.get('check') == 'coro_stack_spill'], [])

    def test_31_empty_submodule_refused(self):
        # D4: a repository checkout whose submodule (a gitlink) is empty is refused at the start, the fill step named
        repo = os.path.join(self.tmp, 'sub-repo')
        os.makedirs(repo)
        git(repo, 'init', '-q', '-b', 'conservative-stack')
        git(repo, 'config', 'user.email', 'seat@test')
        git(repo, 'config', 'user.name', 'seat test')
        write(repo, {'a.txt': 'a\n'})
        git(repo, 'add', '--', 'a.txt')
        git(repo, 'update-index', '--add', '--cacheinfo', '160000,%s,external/googletest' % self.tip0)
        git(repo, 'commit', '-q', '-m', 'tip with a submodule')
        tree = os.path.join(self.tmp, 'sub-seat')
        git(repo, 'worktree', 'add', '-q', '--detach', tree, 'conservative-stack')
        cmd = [sys.executable, '-I', SEAT, '--queue', os.path.join(self.tmp, 'sub-queue'), '--repo', tree,
               '--builds', os.path.join(self.tmp, 'sub-builds'), '--poll', '0.2', '--once']
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('external/googletest', r.stderr)
        self.assertIn('rsync -a --exclude .git <main checkout>/external/googletest/ %s/' % os.path.join(
            tree, 'external', 'googletest'), r.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.tmp, 'sub-queue')))
        write(tree, {'external/googletest/CMakeLists.txt': '# filled\n'})
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_32_launcher_stripped_without_a_cached_compiler(self):
        # a toolchain file sets the compiler, which the cache then does not hold (sgcl's presets): the compile time
        # still runs the compiler itself, never the build's launcher before it
        build_seat = import_seat()
        launcher = ['/usr/bin/python3', '-I', '/b/build_seat_meter.py', 'compile']
        cache = {'CMAKE_CXX_COMPILER_LAUNCHER': ';'.join(launcher)}
        entry = {'command': shlex.join(launcher + ['/opt/llvm/bin/clang++', '-DX=1', '-MD', '-MT', 'a.o', '-MF',
                                                   'a.o.d', '-o', 'a.o', '-c', '/t/a.cpp'])}
        self.assertEqual(build_seat.stripped_command(entry, cache),
                         ['/opt/llvm/bin/clang++', '-DX=1', '-c', '/t/a.cpp'])

    def test_33_debug_program_handed_over(self):
        # DESIGN 1316, 1343: a program built with debug information against a static library is handed over and runs
        # from its copy. Its debug map names its objects, the library's members (libsgcl.a(a.cpp.o)) and the
        # directories of its sources, one generated in the build directory outside CMakeFiles/: none is a helper.
        # Those objects lie under the build path only while the request runs: the copy's debug information is packed
        # beside it, <copy>.dSYM, its DWARF file named after the copy
        res = self.serve('pkgB', '--hand', 'bench_tiny', preset='tiny-debug')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        prog = res['handover']['programs']['bench_tiny']
        out = subprocess.run(prog['command'], shell=True, capture_output=True, text=True).stdout
        self.assertRegex(out, r'^case=tiny ns=\d+ ops=5 tree=1\n$')
        # bench/b.cpp.o, gen/gen.cpp.o, the library's a.cpp.o (the only member of libsgcl.a the program uses) and
        # libdup.a's two members d.cpp.o: entries, not names
        if sys.platform == 'darwin':
            packed = prog['debug_info']['packed']
            self.assertEqual([(p['copy'], p['objects'], p['from'], p['dsym']) for p in packed],
                             [('bench_tiny', 5, 'dsymutil', prog['path'] + '.dSYM')], prog)
            self.assertEqual(os.listdir(os.path.join(prog['path'] + '.dSYM', 'Contents', 'Resources', 'DWARF')),
                             ['bench_tiny'])
            uuid = lambda p: subprocess.run(['dwarfdump', '--uuid', p], capture_output=True, text=True).stdout.split()[1]
            self.assertEqual(uuid(prog['path']), uuid(prog['path'] + '.dSYM'))
            r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', res['id'], '--wait',
                                '5'], capture_output=True, text=True)
            self.assertIn('its debug information packed: %s.dSYM (dsymutil, 5 objects of its debug map)' % prog['path'],
                          r.stdout)
        res = self.serve('pkgB', '--hand', 'bench_tiny')   # Release: no debug information, nothing packed
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['handover']['programs']['bench_tiny']['debug_info']['packed'], [])
        self.assertFalse(os.path.exists(res['handover']['programs']['bench_tiny']['path'] + '.dSYM'))
        # the scan reads what the image loads: a path in its data stays, whatever its form (an object under
        # CMakeFiles/), the debug map's strings are left out; in an ELF object the debug sections' compile directory
        build_seat = import_seat()
        cxx = shutil.which('c++') or shutil.which('clang++')
        scan = os.path.join(self.tmp, 'scan')
        fake = os.path.join(scan, 'fakebuild')
        objdir = os.path.join(fake, 'CMakeFiles', 'x.dir')
        os.makedirs(objdir)
        fake = os.path.realpath(fake)
        literal = fake + '/CMakeFiles/y.dir/data.o'
        write(scan, {'p.cpp': '#include <cstdio>\nconst char* data_path = "%s";\nint main() { std::puts(data_path); }\n'
                              % literal,
                     'e.cpp': 'const char* data_path = "%s";\nint e() { return data_path[0]; }\n' % literal})
        obj = os.path.join(os.path.realpath(objdir), 'p.o')
        subprocess.run([cxx, '-g', '-c', os.path.join(scan, 'p.cpp'), '-o', obj], cwd=fake, check=True)
        prog = os.path.join(scan, 'prog')
        subprocess.run([cxx, obj, '-o', prog], cwd=scan, check=True)
        self.assertEqual(build_seat.embedded_paths(prog, [fake]), {literal})
        if sys.platform == 'darwin':
            self.assertEqual([(os.path.realpath(o), m) for o, m in build_seat.debug_map(prog)],
                             [(obj, int(os.stat(obj).st_mtime))])
        elf = os.path.join(scan, 'e.o')
        made = subprocess.run([cxx, '--target=x86_64-linux-gnu', '-g', '-c', os.path.join(scan, 'e.cpp'), '-o', elf],
                              cwd=fake, capture_output=True)
        if made.returncode == 0:
            with open(elf, 'rb') as f:   # the compile directory, in the debug sections
                self.assertIn(fake.encode(), f.read().replace(literal.encode(), b''))
            self.assertEqual(build_seat.embedded_paths(elf, [fake]), {literal})
        else:
            print('build_seat_test: no ELF target in %s: its scan unchecked' % cxx)

    def test_34_helper_current_on_a_globbing_tree(self):
        # DESIGN 1316: the tiny project globs its tests with CONFIGURE_DEPENDS, as the sgcl tree does: a dry run of
        # ninja there plans the re-check of the globbed directories and stops at it. A helper a former composition of
        # the package built, which this build does not bring up to date, is refused; built in this composition, it
        # is handed over
        wt = self.wt('pkgY')
        write(wt, {'helper/h.cpp': '#include <cstdio>\nint main() { std::printf("7"); }\n'})   # helper 7, not committed
        res = self.serve('pkgY', '--target', 'helper_tiny', '--target', 'tests_rel')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        write(wt, {'helper/h.cpp': FILES1['helper/h.cpp']})   # back to the tip's helper 0
        res = self.serve('pkgY', '--hand', 'tests_nodep')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        self.assertIn('helper_tiny, listed by the build files, are not up to date', res['reason'])
        self.assertNotIn('handover', res)
        # the same build directory: helper_tiny stale; tests_rel current, though a build of it would first rebuild
        # helper_tiny, its order-only input
        # (read under the build path, where its build files name it: the directory entered as a request enters it)
        build_seat = import_seat()
        bdir = self.bp_bdir()
        with self.entered('pkgY'):
            self.assertEqual(build_seat.not_current(bdir, [os.path.join(bdir, 'tests_rel'),
                                                           os.path.join(bdir, 'helper_tiny')]), ['helper_tiny'])
            self.assertGreater(build_seat.dry_run_edges(bdir, ['tests_rel']), 0)
        res = self.serve('pkgY', '--target', 'helper_tiny', '--hand', 'tests_nodep')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.run_copy(res['handover']['programs']['tests_nodep']), 'v1: data T0, helper 0\n')
        # the regeneration step stands in a plain dry run of this directory, and is never taken for the helper's
        with self.entered('pkgY'):
            plain = subprocess.run(['ninja', '-C', bdir, '-n', 'helper_tiny'], capture_output=True, text=True).stdout
            self.assertIn('Re-checking globbed directories', plain)
            self.assertEqual(build_seat.dry_run_edges(bdir, ['helper_tiny']), 0)

    def test_35_side_copy_debug_info_packed_before_the_package_builds(self):
        # Fix round 1 of 1316, in the form of DESIGN 1343: the measurement's side A is handed over before this request
        # builds the package's composition, which rebuilds the library member of the file the package changes (pkgF:
        # lib/a.cpp). A_'s debug information is packed at its hand-over, from the objects as they lay then: both
        # sides carry their own, each with its program's UUID
        if sys.platform != 'darwin':
            self.skipTest('debug maps and dSYMs are macOS\'s')
        res = self.serve('pkgF', '--measure', 'bench_tiny', preset='tiny-debug')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        uuid = lambda p: subprocess.run(['dwarfdump', '--uuid', p], capture_output=True, text=True).stdout.split()[1]
        for side in 'AB':
            prog = res['handover']['programs'][side + '_bench_tiny']
            self.assertEqual([(p['copy'], p['objects']) for p in prog['debug_info']['packed']],
                             [(side + '_bench_tiny', 5)], prog)
            self.assertEqual(uuid(prog['path']), uuid(prog['path'] + '.dSYM'))
        a, b = (res['handover']['programs'][side + '_bench_tiny']['path'] for side in 'AB')
        self.assertNotEqual(uuid(a), uuid(b))   # two programs: lib/a.cpp differs between them

    def test_36_members_of_one_name(self):
        # Round 2 of 1316 (R1-D1 of the re-review): libdup.a holds two members d.cpp.o; pkgZ rebuilds the second
        # alone, at a later second than the first. The copy links both: dsymutil reads each entry by its own date
        # among the members of its name, 5 entries packed, none refused
        wt = self.wt('pkgZ')
        write(wt, {'lib/y/d.cpp': FILES1['lib/y/d.cpp']})   # the tip's, not committed: the package's first build
        self.assertEqual(self.serve('pkgZ', '--hand', 'bench_tiny', preset='tiny-debug')['outcome'], 'ok')
        time.sleep(1.1)   # the second member's date apart from the first's
        git(wt, 'checkout', '-q', 'HEAD', '--', 'lib/y/d.cpp')
        res = self.serve('pkgZ', '--hand', 'bench_tiny', preset='tiny-debug')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        prog = res['handover']['programs']['bench_tiny']
        if sys.platform == 'darwin':
            self.assertEqual([p['objects'] for p in prog['debug_info']['packed']], [5], prog)
        dates = sorted(m for o, m in import_seat().debug_map(prog['path']) if o.endswith('libdup.a(d.cpp.o)'))
        self.assertEqual(len(dates), 2)
        self.assertLess(dates[0], dates[1], 'the two members were not built at different seconds')

    def test_37_inputs_with_shell_characters(self):
        # Round 2 of 1316 (R1-D2): a helper linking libraries under directories whose names hold `@` and a space,
        # its order-only input stale: ninja -t inputs quotes such paths unless given -E, and a quoted path is no
        # target; the helper is current all the same
        root = os.path.join(self.tmp, 'shell-chars')
        write(root, {'CMakeLists.txt': 'cmake_minimum_required(VERSION 3.21)\nproject(t CXX)\n'
                                       'add_library(ext STATIC "ext@3/e.cpp")\nadd_library(spc STATIC "sp ace/s.cpp")\n'
                                       'add_executable(other o.cpp)\nadd_executable(helper h.cpp)\n'
                                       'target_link_libraries(helper ext spc)\nadd_dependencies(helper other)\n',
                     'ext@3/e.cpp': 'int e() { return 1; }\n', 'sp ace/s.cpp': 'int s() { return 2; }\n',
                     'o.cpp': 'int main() { return 0; }\n', 'h.cpp': 'int e();\nint s();\nint main() { return e() + s(); }\n'})
        bdir = os.path.join(root, 'build')
        subprocess.run(['cmake', '-S', root, '-B', bdir, '-G', 'Ninja'], check=True, capture_output=True)
        subprocess.run(['ninja', '-C', bdir], check=True, capture_output=True)
        time.sleep(1.1)
        write(root, {'o.cpp': 'int main() { return 1; }\n'})   # `other` stale, an order-only input of helper
        build_seat = import_seat()
        quoted = subprocess.run(['ninja', '-C', bdir, '-t', 'inputs', 'helper'], capture_output=True, text=True).stdout
        self.assertIn("'%s'" % os.path.join(root, 'ext@3', 'e.cpp'), quoted)
        self.assertIn("'%s'" % os.path.join(root, 'sp ace', 's.cpp'), quoted)
        inputs = build_seat.edge_inputs(bdir, 'helper')
        self.assertIn(os.path.join(root, 'ext@3', 'e.cpp'), inputs)
        self.assertIn(os.path.join(root, 'sp ace', 's.cpp'), inputs)
        self.assertGreater(build_seat.dry_run_edges(bdir, ['helper']), 0)
        self.assertEqual(build_seat.not_current(bdir, [os.path.join(bdir, 'helper')]), [])
        write(root, {'sp ace/s.cpp': 'int s() { return 3; }\n'})   # now the helper's own edge is owed
        self.assertEqual(build_seat.not_current(bdir, [os.path.join(bdir, 'helper')]), ['helper'])

    # --- DESIGN 1322: the tip and one package's files, in that package's copy --------------------------------------

    def test_41_both_sides_refused_by_name(self):
        # DESIGN 1343: pkgC's directory is made at a tip that changed lib/shared.txt after pkgC's base: pkgC's own
        # lib/shared.txt is refused by name, never laid over the tip's change
        tip = self.tip_commit({'lib/shared.txt': 'T\n'}, 'the tip changes lib/shared.txt')
        res = self.serve('pkgC', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        self.assertIn('carries lib/shared.txt, which the directory\'s tip %s changed too' % tip[:12], res['reason'])
        self.assertIn('merge conservative-stack into your worktree', res['reason'])
        self.assertEqual(self.steps(res, 'build'), [])
        refusal = res['reason']
        self.assertEqual(self.copy_file('pkgC', 'lib/shared.txt'), 'T\n')   # never laid over the tip's change
        # the same content as the tip's takes nothing of the tip out: laid
        wt = self.wt('pkgC')
        write(wt, {'lib/shared.txt': 'T\n'})
        res = self.serve('pkgC', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual((res['composition']['tip'], self.copy_file('pkgC', 'lib/shared.txt')), (tip, 'T\n'))
        # round 1 (D4): committed so, the answer is the commit merged onto its tip, though the set carries a file the
        # merge takes from the tip
        git(wt, 'commit', '-q', '-a', '-m', 'pkgC takes the tip\'s line')
        res = self.serve('pkgC', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertIn('lib/shared.txt', self.files(res))
        r = self.verify(res['id'], 'pkgC', '--at-tip')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        git(wt, 'revert', '--no-edit', 'HEAD')
        # round 1 (L1): a merge in progress, not committed, is refused by the client, which says what is missing
        git(wt, 'merge', '-q', '--no-commit', '-X', 'ours', 'conservative-stack')
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait',
                            '--target', 'sgcl'], cwd=wt, capture_output=True, text=True)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('a merge is in progress', r.stderr)
        self.assertIn('commit the merge, then ask again', r.stderr)
        self.assertIn('merge conservative-stack into your worktree and commit the merge', refusal)
        # the worktree commits the merge (keeping its own line): its base is the tip, and its file is laid
        git(wt, 'commit', '-q', '--no-edit')
        res = self.serve('pkgC', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual((res['composition']['base'], self.copy_file('pkgC', 'lib/shared.txt')), (tip, 'C\n'))

    def test_42_two_packages_in_turn_compile_only_what_differs(self):
        # DESIGN 1343: pkgB adds tests/extra.cpp; pkgE adds lib/e.h and, not committed, tests/e.cpp. Each builds in a
        # directory of its own: asked in turn with unchanged sets, neither request compiles anything, and neither
        # build holds anything of the other's
        write(self.wt('pkgE'), {'tests/e.cpp': '#include <tests/runner.h>\n#include <lib/e.h>\nstatic TinyRegister '
                                               'e5("E.Five", [](const std::vector<std::string>&) '
                                               '{ return e() == 5; });\n'})
        try:
            for p in ('pkgB', 'pkgE'):
                self.assertEqual(self.serve(p, '--hand', 'tests_tiny')['outcome'], 'ok')
            for _ in range(2):
                e, b = (self.serve(p, '--hand', 'tests_tiny') for p in ('pkgE', 'pkgB'))
                for res in (b, e):
                    self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
                    self.assertEqual(self.steps(res, 'build')[0]['units'], 0, res['composition']['package'])
                    self.assertEqual(res['composition']['directory'], self.home(res['composition']['package']))
            prog = lambda r: r['handover']['programs']['tests_tiny']
            self.assertIn('ran 1, failed 0', self.run_copy(prog(b), '--gtest_filter=Extra.*'))
            self.assertIn('ran 0, failed 0', self.run_copy(prog(b), '--gtest_filter=E.*'))
            self.assertIn('ran 1, failed 0', self.run_copy(prog(e), '--gtest_filter=E.*'))
            self.assertIn('ran 0, failed 0', self.run_copy(prog(e), '--gtest_filter=Extra.*'))
            self.assertIsNone(self.copy_file('pkgB', 'lib/e.h'))
            self.assertFalse(os.path.exists(os.path.join(prog(e)['tree'], 'tests', 'extra.cpp')))
            self.assertFalse(os.path.exists(os.path.join(prog(b)['tree'], 'lib', 'e.h')))
        finally:
            os.remove(os.path.join(self.wt('pkgE'), 'tests', 'e.cpp'))

    def test_43_tip_moves_under_a_package(self):
        # DESIGN 1343: a directory does not follow the tip: pkgB builds over its own tip, compiles nothing, and the
        # answer says where the tip is now
        old = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(old['outcome'], 'ok')
        tip = self.tip_commit({'tests/main.cpp': FILES1['tests/main.cpp'] + '// the tip moved\n'}, 'the tip moves')
        res = self.serve('pkgB', '--test', 'tests_tiny:Basic.Ok')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual((res['composition']['tip'], res['composition']['tip_now']), (old['composition']['tip'], tip))
        self.assertEqual(self.steps(res, 'build')[0]['units'], 0)
        self.assertEqual(self.steps(res, 'follow'), [])
        self.assertTrue(any('does not follow the tip' in n for n in res['notes']), res['notes'])
        self.assertFalse(self.copy_file('pkgB', 'tests/main.cpp').endswith('// the tip moved\n'))
        self.assertIsNotNone(self.copy_file('pkgB', 'tests/extra.cpp'))

    def tree_with(self, tree, changes):
        """A git tree: tree with each path set to its text, or taken out where the text is None."""
        env = dict(os.environ, GIT_INDEX_FILE=os.path.join(self.tmp, 'tamper.index'))
        run = lambda *a, **k: subprocess.run(['git', '-C', self.repo] + list(a), env=env, check=True,
                                             capture_output=True, text=True, **k).stdout.strip()
        run('read-tree', tree)
        for path, text in changes.items():
            if text is None:
                run('update-index', '--force-remove', path)
            else:
                sha = run('hash-object', '-w', '--stdin', input=text)
                run('update-index', '--add', '--cacheinfo', '100644,%s,%s' % (sha, path))
        made = run('write-tree')
        os.remove(env['GIT_INDEX_FILE'])
        return made

    def verify(self, answer, commit, *more, cwd=None):
        return subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--repo', self.repo, '--verify',
                               answer, commit] + list(more), capture_output=True, text=True, cwd=cwd)

    def test_44_verify_an_answer_against_a_commit(self):
        # pkgM's worktree holds what it did not commit (case 06): its last answer is not its commit
        wt = self.wt('pkgM')
        res = self.serve('pkgM', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        # round 1 (D4): an id is read from the queue, never as a file of that name in the working directory
        with open(os.path.join(self.tmp, res['id']), 'w') as f:
            f.write('not an answer\n')
        r = self.verify(res['id'], 'pkgM', cwd=self.tmp)
        self.assertIn(r.returncode, (0, 1), r.stdout + r.stderr)
        self.assertIn('answer %s (ok, branch pkgM)' % res['id'], r.stdout)
        r = self.verify(res['id'], 'pkgM')
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        for path in ('lib/b.cpp', 'tests/fresh.cpp', 'docs/old.md'):
            self.assertIn('too many: ' + path, r.stdout)
        # committed whole, then asked again: the answer is exactly the commit on the answer's tip
        git(wt, 'add', '--', 'lib/b.cpp', 'tests/fresh.cpp', 'docs/old.md')
        git(wt, 'commit', '-q', '-m', 'pkgM whole')
        res = self.serve('pkgM', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        r = self.verify(res['id'], 'pkgM')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('the same', r.stdout)
        path = os.path.join(self.queue, 'results', res['id'] + '.json')
        self.assertEqual(self.verify(path, 'pkgM').returncode, 0)

        # an answer whose laid tree has one blob different, one file missing (the tip's), one file too many: each
        # refused by name (round 1: the tree laid is what --verify compares)
        answer = self.result(res['id'])
        laid, tip_now = answer['composition']['tree'], answer['composition']['tip']
        tampered = {
            'differs: lib/c.cpp': self.tree_with(laid, {'lib/c.cpp': 'other\n'}),
            'missing: tests/mixed.cpp': self.tree_with(laid, {'tests/mixed.cpp': None}),
            'too many: lib/zz.txt': self.tree_with(laid, {'lib/zz.txt': 'zz\n'})}
        for said, tree in tampered.items():
            bad = os.path.join(self.tmp, 'tampered.json')
            with open(bad, 'w') as f:
                json.dump(dict(answer, composition=dict(answer['composition'], tree=tree)), f)
            r = self.verify(bad, 'pkgM')
            self.assertEqual(r.returncode, 1, said + r.stdout + r.stderr)
            self.assertIn(said, r.stdout)
            self.assertIn('NOT the same: 1 difference(s)', r.stdout)
        # an answer that does not read, a commit that does not exist
        self.assertEqual(self.verify(os.path.join(self.tmp, 'no-such.json'), 'pkgM').returncode, 2)
        self.assertEqual(self.verify(res['id'], 'no-such-branch').returncode, 2)
        # --at-tip: the tip moved since the answer
        self.tip_commit({'docs/tip.md': '# the tip again\n'}, 'the tip moves again')
        r = self.verify(res['id'], 'pkgM', '--at-tip')
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn('is not the tip', r.stdout)
        self.assertEqual(self.verify(res['id'], 'pkgM').returncode, 0)

    def test_45_drop_removes_what_the_package_owns(self):
        # DESIGN 1343: a package owns its directories (every configuration and kind), its hand-over directories and
        # the payloads of its answered requests (removed when each is answered); the base is no package's and stays
        res = self.serve('pkgK', '--hand', 'tests_rel')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        handovers = [os.path.join(self.queue, 'handover', d) for d in os.listdir(os.path.join(self.queue, 'handover'))
                     if json.loads(read(os.path.join(self.queue, 'handover', d, 'handover.json')))['branch'] == 'pkgK']
        self.assertTrue(handovers)
        homes = [d['dir'] for d in self.held()['directories'] if d['package'] == 'pkgK']
        self.assertIn(self.home('pkgK'), homes)
        # a payload of pkgK's left behind (a request whose client died before writing it), and one of pkgL's
        stray = {b: os.path.join(self.queue, 'payload', '%020d-%s-1' % (time.time_ns(), b)) for b in ('pkgK', 'pkgL')}
        for d in stray.values():
            os.makedirs(os.path.join(d, 'objects'))
        listing = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--list'], capture_output=True,
                                 text=True)
        self.assertEqual(listing.returncode, 0, listing.stderr)
        self.assertRegex(listing.stdout, r'(?m)^pkgK/tiny/package\s+\d+ KB  tip [0-9a-f]{12}; its files over the tip '
                                         r'\(the tree [0-9a-f]{12}\), \d+ request\(s\); last \d{4}-')
        self.assertRegex(listing.stdout, r'(?m)^the base\s+\d+ KB  tip [0-9a-f]{12}; .*tiny built at [0-9a-f]{12}')
        self.assertRegex(listing.stdout, r'pkgK\s+\d+ KB  %d hand-over director' % len(handovers))
        status = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--status'],
                                capture_output=True, text=True).stdout
        self.assertIn('directory pkgK/tiny/package: tip ', status)
        self.assertRegex(status, r'(?m)^build path \S+: empty$')
        res = self.serve('pkgK', '--drop')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(sorted(res['removed']), sorted(homes + handovers + [stray['pkgK']]))
        self.assertFalse(any(os.path.exists(d) for d in homes + handovers + [stray['pkgK']]))
        self.assertFalse(os.path.exists(os.path.join(self.builds, 'dirs', 'pkgK')))
        self.assertTrue(os.path.isdir(stray['pkgL']))
        os.rmdir(os.path.join(stray['pkgL'], 'objects'))
        os.rmdir(stray['pkgL'])
        self.assertTrue(os.path.isdir(os.path.join(self.builds, 'base', 'tree')))   # the base stays
        self.assertEqual([d for d in self.held()['directories'] if d['package'] == 'pkgK'], [])
        listing = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--list'], capture_output=True,
                                 text=True)
        self.assertNotRegex(listing.stdout, r'(?m)^pkgK[ /]')
        res = self.serve('pkgK', '--drop')   # again: nothing held, answered ok
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertIn('holds nothing of pkgK', res['reason'])

    def test_46_a_reviewers_probe_in_the_packages_copy(self):
        # DESIGN 1329, 1343: a reviewer's probe is pkgB's committed files with the reviewer's own lib/a.cpp, built in
        # a probe directory made from pkgB's and removed after it; its answer is marked as a probe's and --verify
        # never takes it for pkgB's. pkgB's next request finds its directory as it left it: it compiles nothing and
        # hands over a program without the reviewer's change; so it does after a probe whose build failed and after a
        # probe a dead runner left (removed at the next start)
        warm = self.serve('pkgB', '--hand', 'bench_tiny')
        self.assertEqual(warm['outcome'], 'ok', json.dumps(warm, indent=1))
        bench = lambda r: subprocess.run([r['handover']['programs']['bench_tiny']['path']], capture_output=True,
                                         text=True).stdout
        reviewer = os.path.join(self.tmp, 'reviewer')
        write(reviewer, {'a.cpp': '#include <lib/value.h>\nint lib_value() { return 9; }\n',
                         'bad.cpp': 'int lib_value( {\n'})
        probe = lambda name, **k: self.serve('pkgB', '--repo', self.repo, '--revision', 'pkgB', '--file',
                                             'lib/a.cpp=' + os.path.join(reviewer, name), '--hand', 'bench_tiny',
                                             cwd=reviewer, **k)

        def authors_next():
            res = self.serve('pkgB', '--hand', 'bench_tiny')
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            self.assertFalse(res['review_probe'])
            self.assertEqual(self.steps(res, 'build')[0]['units'], 0)
            self.assertEqual(bench(res), 'case=tiny ns=100 ops=5 tree=0\n')
            self.assertEqual(self.copy_file('pkgB', 'lib/a.cpp'), FILES1['lib/a.cpp'])
            self.assertEqual(res['composition']['tree'], warm['composition']['tree'])
            self.assertEqual(self.verify(res['id'], 'pkgB').returncode, 0)
            self.assertFalse(os.path.exists(self.home('pkgB', kind='probe')))

        res = probe('a.cpp')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertTrue(res['review_probe'] and res['composition']['review_probe'])
        self.assertEqual(res['composition']['directory'], self.home('pkgB', kind='probe'))
        self.assertEqual(sorted(self.files(res)), ['lib/a.cpp', 'tests/extra.cpp'])
        self.assertEqual(self.files(res)['lib/a.cpp']['blob'], blob(read(os.path.join(reviewer, 'a.cpp'))))
        self.assertEqual(self.steps(res, 'build')[0]['units'], 1)
        self.assertEqual(bench(res), 'case=tiny ns=900 ops=5 tree=0\n')
        self.assertEqual(self.copy_file('pkgB', 'lib/a.cpp'), FILES1['lib/a.cpp'])
        for more in ((), ('--checks',)):
            r = self.verify(res['id'], 'pkgB', *more)
            self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
            self.assertIn('a reviewer\'s probe', r.stdout)
        authors_next()
        # a probe whose build fails
        res = probe('bad.cpp')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        authors_next()
        # a probe in flight when its runner dies (as case 04)
        pidfile = os.path.join(self.tmp, 'probe.pid')
        rid = self.submit('pkgB', '--repo', self.repo, '--revision', 'pkgB', '--file',
                          'lib/a.cpp=' + os.path.join(reviewer, 'a.cpp'), cwd=reviewer,
                          runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Sleep', 'cap': 600,
                                 'args': ['--pidfile=' + pidfile]}])
        p = self.start_runner()
        self.assertTrue(wait_until(lambda: os.path.exists(pidfile) and os.path.getsize(pidfile) > 0, 300))
        p.send_signal(signal.SIGKILL)
        p.wait()
        os.killpg(os.getpgid(int(read(pidfile))), signal.SIGKILL)
        self.assertEqual(self.copy_file('pkgB', 'lib/a.cpp'), FILES1['lib/a.cpp'])
        authors_next()
        self.assertEqual(self.result(rid)['outcome'], 'failed')

    def test_47_gone_forms_refused(self):
        # round 1 (L2): the former form's fields of a --json file are refused as its options are
        for fields in ({'commit': self.c['pkgB']}, {'alone': True}, {'action': 'withdraw'}):
            path = os.path.join(self.tmp, 'former.json')
            with open(path, 'w') as f:
                json.dump(dict(fields, version=2, runs=[{'kind': 'test', 'program': 'tests_tiny'}]), f)
            r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait',
                                '--json', path], cwd=self.wt('pkgB'), capture_output=True, text=True)
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn('of the former form', r.stderr)
        for flag in ('--alone', '--commit', '--scratch'):
            r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait',
                                flag] + (['HEAD'] if flag == '--commit' else []), cwd=self.wt('pkgB'),
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn('%s is gone' % flag, r.stderr)
        r = subprocess.run([sys.executable, '-I', SEAT, '--queue', self.queue, '--tree', self.repo, '--builds',
                            self.builds, '--once'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2, r.stderr)
        self.assertIn('--tree is gone', r.stderr)
        old = self.serve('pkgB', raw={'version': 2, 'commit': self.c['pkgB'], 'preset': 'tiny', 'jobs': 4, 'runs': []})
        self.assertEqual(old['outcome'], 'refused')
        self.assertIn('a request of the old form (a commit', old['reason'])
        gone = self.serve('pkgB', raw={'version': 3, 'action': 'withdraw'})
        self.assertEqual(gone['outcome'], 'refused')
        self.assertIn('a withdrawal is no request', gone['reason'])   # the client's --withdraw ID (DESIGN 1373)

    def test_48_pages_build_the_library_alone(self):
        # the pages' programs link the library and its tables: the request builds those, never every target
        # (the first request of the preset tiny-two: the base's build directory of it made and built by the follow,
        # with the request's targets alone; the package's directory made from it compiles nothing again)
        res = self.serve('pkgJ', '--pages', 'docs/a.md', preset='tiny-two')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        f, b = self.steps(res, 'follow')[0], self.steps(res, 'build')[0]
        self.assertEqual((f['targets'], b['targets']), (['sgcl', 'sgcl_tables'], ['sgcl', 'sgcl_tables']))
        self.assertEqual(f['units'], 4, f)   # lib/a.cpp, b.cpp, c.cpp and t.cpp: no test program, no benchmark
        self.assertEqual(b['units'], 0, b)
        self.assertFalse(os.path.exists(os.path.join(self.bdir('pkgJ', preset='tiny-two'), 'tests_tiny')))
        self.assertFalse(os.path.exists(os.path.join(self.builds, 'base', 'build', 'tiny-two', 'tests_tiny')))
        # a fuzz harness alone builds nothing of the build directory
        res = self.serve('pkgJ', '--fuzz', 'tests/fuzz/x_fuzz.cpp')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertTrue(self.steps(res, 'build')[0].get('configure_only'))
        # a request that names nothing to build or run
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait'],
                           cwd=self.wt('pkgJ'), capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(r.stdout.strip().splitlines()[-1])
        self.assertEqual(res['outcome'], 'refused')
        self.assertIn('names nothing to build or run', res['reason'])

    def test_49_old_code_of_a_fix_round(self):
        # pkgO's first round (pkgO_r0) makes lib_value() ten times value(); its fix round also lib_b() 42 and adds the
        # test O.B42. The old code of the fix round is the tip with the first round's files and the test files of
        # now: O.Ten passes there, O.B42 fails, as it must
        res = self.serve('pkgO', '--old-code', 'tests_tiny:O.*', '--old-revision', self.c['pkgO_r0'],
                         '--old-code-run')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        step = [s for s in res['steps'] if s['kind'] == 'old_code' and 'verdict' in s][0]
        self.assertEqual(step['verdict'], 'failed on the old code, as expected')
        self.assertEqual(step['old_code']['revision'], self.c['pkgO_r0'])
        self.assertTrue(any('[  FAILED  ] O.B42' in f for f in step['failing']), step['failing'])
        self.assertFalse(any('O.Ten' in f for f in step['failing']), step['failing'])
        old = res['handover']['programs']['old_tests_tiny']
        self.assertIn('ran 1, failed 0', self.run_copy(old, '--gtest_filter=O.Ten'))
        # without the revision the old code is the tip alone: O.Ten fails there too
        res = self.serve('pkgO', '--old-code', 'tests_tiny:O.Ten', '--old-code-run')
        step = [s for s in res['steps'] if s['kind'] == 'old_code' and 'verdict' in s][0]
        self.assertEqual(step['verdict'], 'failed on the old code, as expected')
        self.assertEqual(self.copy_file('pkgO', 'lib/b.cpp'), SECOND['pkgO']['lib/b.cpp'])
        self.assert_clean_copy('pkgO')

    def test_50_the_tips_branch_builds_the_tip_alone(self):
        # a request made in a checkout of the tip's own branch (the coordinator's integration build) carries an empty
        # set, whatever the checkout holds uncommitted; its copy and hand-over are kept as any package's
        write(self.repo, {'notes.txt': 'the coordinator\'s notes\n', 'lib/c.cpp': 'int lib_c() { return 99; }\n'})
        try:
            res = self.serve('conservative-stack', '--hand', 'bench_tiny', cwd=self.repo)
        finally:
            os.remove(os.path.join(self.repo, 'notes.txt'))
            git(self.repo, 'checkout', '-q', 'HEAD', '--', 'lib/c.cpp')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        comp = res['composition']
        tip = git(self.repo, 'rev-parse', 'conservative-stack')
        self.assertEqual((comp['files'], comp['tip'], comp['base']), ([], tip, tip))
        self.assertEqual(comp['tree'], git(self.repo, 'rev-parse', 'conservative-stack^{tree}'))
        self.assertIn('tip_alone', comp['source'])
        self.assertEqual(self.copy_file('conservative-stack', 'lib/c.cpp'), FILES1['lib/c.cpp'])
        self.assertEqual(self.serve('pkgB', '--target', 'sgcl')['outcome'], 'ok')
        self.assertTrue(os.path.isfile(res['handover']['programs']['bench_tiny']['path']))

    def test_51_a_submodule_pointer_is_never_dropped_silently(self):
        # round 1 (D2): the seat fills a copy's submodules from its checkout, so a set that moves a submodule pointer
        # is refused by name, and --verify never takes a commit that moves one for an answer that did not
        wt = self.wt('pkgS')
        res = self.serve('pkgS', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        git(wt, 'update-index', '--cacheinfo', '160000,%s,external/gt' % blob('gt moved'))
        git(wt, 'commit', '-q', '-m', 'pkgS moves external/gt')
        for args, cwd in ((['--target', 'sgcl'], wt),
                          (['--repo', self.repo, '--revision', 'pkgS', '--target', 'sgcl'], self.tmp)):
            r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait']
                               + args, cwd=cwd, capture_output=True, text=True)
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn('changes the submodule pointer of external/gt', r.stderr)
        r = self.verify(res['id'], 'pkgS')
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn('missing: external/gt', r.stdout)

    def test_52_what_a_killed_git_or_making_left(self):
        # a git killed inside the directory under the build path leaves its index.lock; a directory whose making a
        # dead runner left half done has no state.json: the next start removes the lock (the directory given back
        # by its owner) and the half-made directory, and the package's next request makes it again
        self.assertEqual(self.serve('pkgB', '--target', 'sgcl')['outcome'], 'ok')
        bp = os.path.join(self.builds, 'bp')
        os.rename(self.home('pkgB'), bp)
        import_seat().write_whole(os.path.join(self.builds, 'bp.owner'), {'home': self.home('pkgB'), 'groups': []})
        with open(os.path.join(bp, 'tree', '.git', 'index.lock'), 'w') as f:
            f.write('')
        half = self.home('pkgE', 'tiny-lock')
        os.makedirs(os.path.join(half, 'tree', 'lib'))
        write(half, {'tree/lib/a.cpp': 'half\n'})
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('a stale index.lock removed', r.stderr)
        self.assertIn('%s removed' % half, r.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.copy('pkgB'), '.git', 'index.lock')))
        self.assertFalse(os.path.exists(half))
        for branch, preset in (('pkgB', 'tiny'), ('pkgE', 'tiny-lock')):
            res = self.serve(branch, '--target', 'sgcl', preset=preset)
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['directory_made']['dir'], half)

    def test_59_run_sh_rebuilds_what_a_change_reaches(self):
        root = os.path.dirname(TOOLS)
        clang = os.path.join(os.environ.get('SGCL_LLVM', '/opt/homebrew/opt/llvm'), 'bin', 'clang++')
        if not os.access(clang, os.X_OK) or not os.path.isfile(os.path.join(root, 'tests', 'fuzz', 'run.sh')):
            self.skipTest('no clang++ of LLVM with libFuzzer, or no tests/fuzz/run.sh')
        d = os.path.join(self.tmp, 'fz59')
        write(d, {'CMakeLists.txt': 'cmake_minimum_required(VERSION 3.21)\nproject(fz CXX)\n'
                                    'add_library(sgcl STATIC lib/a.cpp)\nadd_library(sgcl_tables STATIC lib/t.cpp)\n',
                  'lib/a.cpp': 'int lib_a() { return 1; }\n', 'lib/t.cpp': 'int table_t = 2;\n',
                  'tests/fuzz/memory.cpp': '#include <cstddef>\n#include <cstdint>\n'
                                           'extern "C" int sgcl_fuzz_harness_one_input(const uint8_t*, size_t);\n'
                                           'extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) '
                                           '{ return sgcl_fuzz_harness_one_input(d, n); }\n',
                  'tests/h1/h1.h': 'inline int h1_value() { return 0; }\n',
                  'tests/h1/fuzz/h1_fuzz.cpp': '#include <tests/h1/h1.h>\n#include <cstddef>\n#include <cstdint>\n'
                                               'extern "C" int LLVMFuzzerTestOneInput(const uint8_t*, size_t) '
                                               '{ return h1_value(); }\n',
                  'tests/h2/other.txt': 'a file no harness includes\n',
                  'tests/h2/fuzz/h2_fuzz.cpp': '#include <cstddef>\n#include <cstdint>\n'
                                               'extern "C" int LLVMFuzzerTestOneInput(const uint8_t*, size_t) '
                                               '{ return 0; }\n'})
        for f in ('run.sh', 'libs.sh'):
            shutil.copy(os.path.join(root, 'tests', 'fuzz', f), os.path.join(d, 'tests', 'fuzz', f))
        out = os.path.join(d, 'build-fuzz', 'bin')
        watched = [os.path.join(out, n) for n in ('h1.o', 'h1', 'h2.o', 'h2', 'memory.lib.c++20.o')]

        def build(harness):
            r = subprocess.run(['sh', 'tests/fuzz/run.sh', harness, '0'], cwd=d, capture_output=True, text=True,
                               env=dict(os.environ, SGCL_FUZZ_BUILD_ONLY='1', SGCL_FUZZ_BUILD_JOBS='2'), timeout=900)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            return {p: os.stat(p).st_mtime_ns if os.path.exists(p) else None for p in watched}

        def changed(a, b):
            return sorted(os.path.basename(p) for p in watched if a[p] != b[p])
        # the library is configured with Ninja (DESIGN 1344): a directory an earlier run configured with Make is
        # configured again with --fresh, said in one line, and built
        lib = os.path.join(d, 'build-fuzz', 'lib')
        r = subprocess.run(['cmake', '-S', d, '-B', lib, '-G', 'Unix Makefiles'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        first = subprocess.run(['sh', 'tests/fuzz/run.sh', 'tests/h1/fuzz/h1_fuzz.cpp', '0'], cwd=d,
                               capture_output=True, text=True, timeout=900,
                               env=dict(os.environ, SGCL_FUZZ_BUILD_ONLY='1', SGCL_FUZZ_BUILD_JOBS='2'))
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        self.assertIn('was configured with Unix Makefiles: configured again with Ninja (--fresh)', first.stderr)
        self.assertIn('CMAKE_GENERATOR:INTERNAL=Ninja\n', read(os.path.join(lib, 'CMakeCache.txt')))
        s1 = build('tests/h1/fuzz/h1_fuzz.cpp')
        self.assertTrue(os.path.exists(os.path.join(lib, 'build.ninja')))
        s2 = build('tests/h2/fuzz/h2_fuzz.cpp')
        # memory.cpp's object is one per library and standard: the second harness of the set reuses it
        self.assertIsNotNone(s1[watched[4]])
        self.assertEqual(changed(s1, s2), ['h2', 'h2.o'])
        # the same harness again, then after a change of a file it does not include: nothing compiled or linked
        self.assertEqual(changed(s2, build('tests/h1/fuzz/h1_fuzz.cpp')), [])
        write(d, {'tests/h2/other.txt': 'changed\n'})
        s3 = build('tests/h1/fuzz/h1_fuzz.cpp')
        self.assertEqual(changed(s2, s3), [])
        # a header it includes changed: its object compiled and its program linked again, nothing else
        write(d, {'tests/h1/h1.h': 'inline int h1_value() { return 1 - 1; }\n'})
        self.assertEqual(changed(s3, build('tests/h1/fuzz/h1_fuzz.cpp')), ['h1', 'h1.o'])
        r = subprocess.run([os.path.join(out, 'h1'), '-runs=1'], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])

    def test_61_a_stray_worktree_entry_is_not_pruned(self):
        stray = os.path.join(self.tmp, 'stray61')
        git(self.repo, 'worktree', 'add', '-q', '--detach', stray, 'HEAD')
        os.rename(stray, stray + '-moved')   # its entry stale: no git worktree prune of the seat's may take it
        try:
            self.assertEqual(self.run_runner().returncode, 0)   # a start
            self.serve('pkgB', '--target', 'sgcl')
            self.assertEqual(self.serve('pkgB', '--drop')['outcome'], 'ok')   # a copy's removal
            listed = git(self.repo, 'worktree', 'list', '--porcelain')
            self.assertTrue(any(l[9:] in (stray, os.path.realpath(stray)) for l in listed.splitlines()
                                if l.startswith('worktree ')), listed)
        finally:
            os.rename(stray + '-moved', stray)
            git(self.repo, 'worktree', 'remove', '--force', stray)

    def test_62_a_file_from_outside_counts_against_the_cap(self):
        big = os.path.join(self.tmp, 'big62.bin')
        with open(big, 'wb') as f:
            f.truncate(300 << 20)   # sparse: no disk, 300 MB to read
        try:
            r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--no-wait',
                                '--target', 'sgcl', '--file', 'data/big.bin=' + big], cwd=self.wt('pkgB'),
                               capture_output=True, text=True)
        finally:
            os.remove(big)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('more than the 256 MB a request carries; the largest: --file data/big.bin 300 MB', r.stderr)
        self.assertEqual([n for n in os.listdir(os.path.join(self.queue, 'incoming')) if n.endswith('.json')], [])

    def test_63_checks_take_no_answer_of_another_composition(self):
        checks = ['--check', 'rules_lint', '--check', 'coro_stack_spill', '--check', 'include_cleaner']
        plain = self.serve('pkgB', '--target', 'sgcl', *checks)
        self.assertEqual(plain['outcome'], 'ok', json.dumps(plain, indent=1))
        self.assertEqual(self.verify(plain['id'], self.c['pkgB'], '--checks').returncode, 0)
        for more in (['--measure', 'bench_tiny'], ['--old-code', 'tests_tiny']):
            res = self.serve('pkgB', *(more + checks))
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            r = self.verify(res['id'], self.c['pkgB'], '--checks')
            self.assertEqual(r.returncode, 1, more + [r.stdout])
            self.assertIn('it built another composition beside the package\'s', r.stdout)

    def test_64_a_header_name_git_quotes(self):
        # the finding in the header of a name git quotes is the package's (git diff -z names it as it is)
        res = self.serve('pkgZ2', '--target', 'sgcl', '--check', 'rules_lint')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        rl = self.check(res, 'rules_lint')
        self.assertEqual([(r['file'], r['in_change']) for r in rl['refused']], [('lib/\u017c.h', True)], rl)

    def test_65_the_tools_lines_fit(self):
        for path in (SEAT, CLIENT):
            wide = [k + 1 for k, l in enumerate(read(path).splitlines()) if len(l) > 120]
            self.assertEqual(wide, [], path)

    def test_66_a_string_table_outside_linkedit_is_read(self):
        import struct
        seat = import_seat()
        path = os.path.join(self.tmp, 'macho66')

        def image(stroff, linkedit):
            head = struct.pack('<IiiIIIII', 0xfeedfacf, 0x0100000c, 0, 2, 2, 72 + 24, 0, 0)
            seg = struct.pack('<II16sQQQQiiII', 0x19, 72, b'__LINKEDIT', 0, 0x1000, linkedit[0], linkedit[1], 1, 1,
                              0, 0)
            symtab = struct.pack('<IIIIII', 0x2, 24, 0, 0, stroff, 64)
            data = bytearray(head + seg + symtab + bytes(512 - 128))
            data[stroff:stroff + 19] = b'/tiny/build/helper\x00'
            with open(path, 'wb') as f:
                f.write(bytes(data))
        image(200, (384, 128))   # the string table outside __LINKEDIT: no range, the whole file read
        self.assertEqual(seat.embedded_paths(path, ['/tiny/build']), {'/tiny/build/helper'})
        image(400, (384, 128))   # inside it: its strings left out
        self.assertEqual(seat.embedded_paths(path, ['/tiny/build']), set())

    # --- one copy per preset (DESIGN 1335) -----------------------------------------------------------------------

    def test_67_a_file_the_directory_holds_is_not_written_again(self):
        # pkgE carries tests/same.cpp and lib/same.h (not committed); its next request, which adds docs/same.md, lays
        # that file alone: the two others keep their modification time and inode, and nothing is compiled
        same = {'lib/same.h': 'inline int same() { return 3; }\n',
                'tests/same.cpp': '#include <tests/runner.h>\n#include <lib/same.h>\nstatic TinyRegister s3('
                                  '"Same.Three", [](const std::vector<std::string>&) { return same() == 3; });\n'}
        write(self.wt('pkgE'), same)
        try:
            res = self.serve('pkgE', '--target', 'tests_tiny')
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            stat = lambda: {p: (os.stat(os.path.join(self.copy('pkgE'), p)).st_mtime_ns,
                                os.stat(os.path.join(self.copy('pkgE'), p)).st_ino) for p in same}
            before = stat()
            time.sleep(0.05)
            write(self.wt('pkgE'), {'docs/same.md': '# same\n'})
            res = self.serve('pkgE', '--target', 'tests_tiny')
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            self.assertTrue(set(same) | {'docs/same.md'} <= set(self.files(res)))
            self.assertEqual(stat(), before)
            self.assertEqual(self.steps(res, 'build')[0]['units'], 0)
            self.assertEqual(self.copy_file('pkgE', 'docs/same.md'), '# same\n')
            self.assertIsNone(self.copy_file('pkgE', 'tests/extra.cpp'))
            self.assertEqual(self.copy_file('pkgE', 'lib/e.h'), PACKAGES['pkgE']['lib/e.h'])
        finally:
            for path in list(same) + ['docs/same.md']:
                os.remove(os.path.join(self.wt('pkgE'), path))

    def test_69_two_presets_do_not_disturb_each_other(self):
        # DESIGN 1343: pkgB in tiny, pkgE in tiny-two, pkgB in tiny again: each configuration a directory of its own;
        # pkgB's is as it left it (nothing compiled, nothing put back), pkgE's of tiny-two holds pkgE's files
        self.assertEqual(self.serve('pkgB', '--target', 'tests_tiny')['outcome'], 'ok')
        e = self.serve('pkgE', '--target', 'sgcl', preset='tiny-two')
        self.assertEqual(e['outcome'], 'ok', json.dumps(e, indent=1))
        self.assertEqual(e['composition']['directory'], self.home('pkgE', 'tiny-two'))
        self.assertEqual(self.steps(e, 'build')[0]['build_dir'], self.bp_bdir('tiny-two'))
        b = self.serve('pkgB', '--target', 'tests_tiny')
        self.assertEqual(b['outcome'], 'ok', json.dumps(b, indent=1))
        self.assertEqual((self.steps(b, 'build')[0]['units'], b.get('copy_put_back')), (0, None))
        self.assertIsNotNone(self.copy_file('pkgB', 'tests/extra.cpp'))
        self.assertIsNone(self.copy_file('pkgB', 'lib/e.h'))
        self.assertEqual(read(os.path.join(self.copy('pkgE', 'tiny-two'), 'lib', 'e.h')), PACKAGES['pkgE']['lib/e.h'])
        self.assertFalse(os.path.exists(os.path.join(self.home('pkgB'), 'build', 'tiny-two')))
        self.assertFalse(os.path.exists(os.path.join(self.home('pkgE', 'tiny-two'), 'build', 'tiny')))

    def test_70_checks_after_another_package_read_only_this_ones_files(self):
        # pkgV (a finding in each check, its own rules lint stub) then pkgN (tools alone), each in its own directory
        # under the one build path: pkgN's checks read nothing of pkgV's (nothing to read, the tip's stub, no clone
        # with a finding), and its hand-over holds none of pkgV's files
        three = ('--check', 'rules_lint', '--check', 'coro_stack_spill', '--check', 'include_cleaner')
        self.assertEqual(self.serve('pkgV', *three)['outcome'], 'failed')
        res = self.serve('pkgN', *three, '--hand', 'tests_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        rl, co, ic = (self.check(res, w) for w in ('rules_lint', 'coro_stack_spill', 'include_cleaner'))
        self.assertEqual((rl['exit'], rl['counts']['new'], rl['refused']), (0, 0, []), rl)
        self.assertEqual((ic['exit'], ic['nothing_to_read']), (0, True), ic)
        self.assertEqual((co['exit'], co['counts']), (0, {'clones_with_a_finding': 0}), co)
        self.assertEqual(rl['tool_blob'], git(self.repo, 'rev-parse', 'conservative-stack:tools/rules_lint.py'))
        tree = res['handover']['programs']['tests_tiny']['tree']
        self.assertFalse(os.path.exists(os.path.join(tree, 'lib', 'v.h')))
        self.assertEqual(read(os.path.join(tree, 'lib', 'c.cpp')), FILES1['lib/c.cpp'])
        self.assertEqual(self.verify(res['id'], 'pkgN').returncode, 0)

    def test_71_a_fuzz_request_of_a_harness_with_an_oracle(self):
        # The coordinator's report of 2026-11-12: a --fuzz request of a harness that includes an oracle's header
        # (<zstd.h>, from SGCL_BREW's zstd, a library of this case's own) is built by the real tests/fuzz/run.sh,
        # which reads the libraries from the harness's includes itself: the seat sets no SGCL_FUZZ_LIBS. On the tools
        # before, run.sh compiled the harness with SGCL_FUZZ_LIBS alone and the build failed ("'zstd.h' file not
        # found")
        clang = os.path.join(os.environ.get('SGCL_LLVM', '/opt/homebrew/opt/llvm'), 'bin', 'clang++')
        if not os.access(clang, os.X_OK) or not REAL_FUZZ['run.sh']:
            self.skipTest('no clang++ of LLVM with libFuzzer, or no tests/fuzz/run.sh')
        brew = os.path.join(self.tmp, 'brew71')
        write(brew, {'zstd/include/zstd.h': 'int ZSTD_oracle(int);\n',
                     'zstd/z.cpp': 'int ZSTD_oracle(int n) { return n; }\n'})
        os.makedirs(os.path.join(brew, 'zstd', 'lib'))
        obj = os.path.join(brew, 'zstd', 'z.o')
        subprocess.run([clang, '-c', os.path.join(brew, 'zstd', 'z.cpp'), '-o', obj], check=True)
        subprocess.run(['ar', 'rcs', os.path.join(brew, 'zstd', 'lib', 'libzstd.a'), obj], check=True)
        rid = self.submit('pkgFz', '--fuzz', 'tests/oz/fuzz/oz_fuzz.cpp', preset='tiny-two')
        r = self.run_runner(env={'SGCL_BREW': brew, 'SGCL_FUZZ_LIBS': ''})
        self.assertEqual(r.returncode, 0, r.stderr)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1)[-3000:])
        fz = self.steps(res, 'fuzz')[0]
        self.assertEqual(fz['program'], os.path.join(res['handover']['dir'], 'oz_fuzz'))
        run = subprocess.run([fz['program'], '-runs=1'], capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        # run.sh alone, as the page tells a requester to call it, with no SGCL_FUZZ_LIBS: the same libraries
        ninja = os.path.join(self.copy('pkgFz', 'tiny-two'), 'build-fuzz', 'ninja', 'oz.ninja')
        self.assertIn('-I%s/zstd/include' % brew, read(ninja))
        self.assertIn('-lzstd', read(ninja))

    # --- the form of DESIGN 1343: a directory per package and configuration under one build path --------------------

    def package(self, name, files, base=None):
        """A package made by the case: a branch from the tip as it is now (or base) with files committed, in a
        worktree of its own."""
        wt = self.wt(name)
        git(self.repo, 'worktree', 'add', '-q', '-b', name, wt, base or git(self.repo, 'rev-parse', 'conservative-stack'))
        write(wt, files)
        git(wt, 'add', '--', *sorted(files))
        git(wt, 'commit', '-q', '-m', name)
        return git(wt, 'rev-parse', 'HEAD')

    def build_step(self, res):
        return [s for s in res['steps'] if s['kind'] == 'build' and s['name'] == 'build'][0]

    def fresh_seat(self, name):
        """A queue and a builds directory of the case's own, holding nothing: the seat as it starts, no base (the
        state a first request of a configuration meets on a switch)."""
        self.queue = os.path.join(self.tmp, 'queue-' + name)
        self.builds = os.path.join(self.tmp, 'builds-' + name)

    def base_state(self):
        return json.loads(read(os.path.join(self.builds, 'base', 'state.json')))

    def tip_cmake(self):
        return git(self.repo, 'show', 'conservative-stack:CMakeLists.txt') + '\n'

    def assert_base_built(self, res, preset, tip, follows=1):
        """The request's follow (as many as follows) was the seat's, the base's configuration is recorded built at
        the tip with the library and never a target the tip lacks, and its directory was made from it."""
        follow = self.steps(res, 'follow')
        self.assertEqual(len(follow), follows, res['steps'])
        if follows:
            self.assertTrue(follow[0]['ok'], follow[0])
        cfg = self.base_state()['presets'][preset]
        self.assertEqual((cfg.get('built'), cfg.get('ok')), (tip, True), cfg)
        self.assertIn('sgcl', cfg['targets'])
        self.assertFalse({'tests_newprog', 'no_such_target'} & set(cfg['targets']), cfg)
        self.assertNotIn('last_follow', cfg)
        if res.get('directory_made'):
            # the field's presence is asserted by case 97g; here a tool without it (the round's old code) is judged by
            # the assertions above
            self.assertTrue(res['directory_made'].get('base_built', True), res['directory_made'])

    def fingerprint(self, root):
        """Every file under root with its size, modification time and content's hash: equal means untouched."""
        out = {}
        for d, _, fs in os.walk(root):
            for f in fs:
                p = os.path.join(d, f)
                if os.path.islink(p) or not os.path.isfile(p):
                    continue
                st = os.stat(p)
                out[os.path.relpath(p, root)] = (st.st_size, st.st_mtime_ns, blob(read(p)) if st.st_size < 1 << 20
                                                 and p.endswith(('.cpp', '.h', '.txt')) else None)
        return out

    def test_80_a_directory_made_from_the_base_compiles_nothing(self):
        # (1) a package whose files no unit reads: its directory made from the base, renamed to the build path,
        # compiles nothing and runs no configure; the base is not changed by it
        self.package('n80', {'lib/shared.txt': 'S80\n'})
        warm = self.serve('pkgB', '--target', 'sgcl', '--target', 'tests_tiny')   # the base followed, built
        self.assertEqual(warm['outcome'], 'ok', json.dumps(warm, indent=1))
        base = os.path.join(self.builds, 'base')
        before = self.fingerprint(base)
        res = self.serve('n80', '--target', 'sgcl', '--target', 'tests_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['directory_made']['from'], base)
        self.assertEqual(res['directory_made']['dir'], self.home('n80'))
        step = self.build_step(res)
        self.assertEqual((step['units'], step['configure']), (0, 'kept'), step)
        self.assertEqual(step['tree'], os.path.join(self.builds, 'bp', 'tree'))
        self.assertEqual(self.fingerprint(base), before)
        self.assertFalse(os.path.lexists(os.path.join(self.builds, 'bp')))   # empty between requests
        self.assertEqual(self.copy_file('n80', 'lib/shared.txt'), 'S80\n')
        st = self.state('n80')
        self.assertEqual((st['package'], st['preset'], st['kind'], st['tip']),
                         ('n80', 'tiny', 'package', res['composition']['tip']))
        # its tree is no worktree of the repository
        listed = git(self.repo, 'worktree', 'list', '--porcelain')
        self.assertNotIn(os.path.realpath(self.builds), listed)

    def test_81_a_first_request_compiles_only_what_its_files_reach(self):
        # (2) and (4): the first request of a package compiles only the unit its file reaches; the first lay of the
        # made directory is not refused (its index refreshed once: a copy's index carries the base's stat data)
        self.package('n81', {'lib/c.cpp': 'int lib_c() { return 81; }\n'})
        self.serve('pkgB', '--target', 'sgcl')
        res = self.serve('n81', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.build_step(res)['units'], 1, self.build_step(res))
        st = self.state('n81')
        self.assertTrue(st['refreshed'])
        self.assertIsNone(st.get('laying'))
        self.assertEqual(read(os.path.join(self.builds, 'base', 'tree', 'lib', 'c.cpp')), FILES1['lib/c.cpp'])
        # why the refresh: a copy of the directory made the same way, laid without it, is refused
        probe = os.path.join(self.tmp, 'refresh81')
        cmd = ['cp', '-c', '-p', '-R'] if sys.platform == 'darwin' else ['cp', '-a', '--reflink=auto']
        self.assertEqual(subprocess.run(cmd + [self.copy('n81'), probe]).returncode, 0)
        now = git(probe, 'write-tree')
        r = subprocess.run(['git', '-C', probe, 'read-tree', '-m', '-u', now, git(self.repo, 'rev-parse',
                                                                                 'conservative-stack^{tree}')],
                           capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('not uptodate', r.stderr)

    def test_82_a_request_after_another_packages_compiles_nothing_of_it(self):
        # (3): two packages in turn, each in its own directory: the third request compiles nothing
        self.package('n82a', {'lib/c.cpp': 'int lib_c() { return 82; }\n'})
        self.package('n82b', {'lib/b.cpp': '#include <lib/value.h>\nint lib_b() { return 82; }\n'})
        first = self.serve('n82a', '--target', 'sgcl')
        second = self.serve('n82b', '--target', 'sgcl')
        third = self.serve('n82a', '--target', 'sgcl')
        for res in (first, second, third):
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.build_step(second)['units'], 1)   # b.cpp alone, nothing of n82a's c.cpp
        self.assertEqual(self.build_step(third)['units'], 0)
        self.assertEqual(self.build_step(third)['configure'], 'kept')

    def test_84_the_tip_moves_a_directory_stays_the_base_follows_per_configuration(self):
        # (5): the tip moves; an existing directory compiles nothing of the merge; the base follows when a directory
        # is next made, in that configuration alone; a package that merged the tip is refused until the
        # coordinator's remake
        self.package('n84', {'lib/c.cpp': 'int lib_c() { return 84; }\n'})
        one = self.serve('n84', '--target', 'sgcl')
        two = self.serve('n84', '--target', 'sgcl', preset='tiny-two')
        self.assertEqual((one['outcome'], two['outcome']), ('ok', 'ok'))
        t1 = one['composition']['tip']
        t2 = self.tip_commit({'lib/b.cpp': '#include <lib/value.h>\nint lib_b() { return value() + 84; }\n'},
                             'tip 84')
        again = self.serve('n84', '--target', 'sgcl')
        self.assertEqual(again['outcome'], 'ok', json.dumps(again, indent=1))
        self.assertEqual((again['composition']['tip'], again['composition']['tip_now']), (t1, t2))
        self.assertEqual(self.build_step(again)['units'], 0)
        self.assertFalse(self.steps(again, 'follow'))
        self.package('n84b', {'lib/shared.txt': 'S84\n'})
        made = self.serve('n84b', '--target', 'sgcl')
        self.assertEqual(made['outcome'], 'ok', json.dumps(made, indent=1))
        follow = self.steps(made, 'follow')
        self.assertEqual(len(follow), 1, made['steps'])
        self.assertEqual((follow[0]['tip'], follow[0]['from_tip'], follow[0]['units']), (t2, t1, 1))
        self.assertEqual(self.build_step(made)['units'], 0)
        base = json.loads(read(os.path.join(self.builds, 'base', 'state.json')))
        self.assertEqual(base['presets']['tiny']['built'], t2)
        self.assertEqual(base['presets']['tiny-two']['built'], t1)   # followed when a directory of it is next made
        # n84 merges the tip: its base is no longer in its directory's tip
        git(self.wt('n84'), 'merge', '-q', '--no-edit', 'conservative-stack')
        refused = self.serve('n84', '--target', 'sgcl')
        self.assertEqual(refused['outcome'], 'refused')
        self.assertIn(t2[:12], refused['reason'])
        self.assertIn(t1[:12], refused['reason'])
        self.assertIn('--remake', refused['reason'])
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--remake',
                            '--target', 'sgcl', '--no-wait'], cwd=self.wt('n84'), capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)   # the coordinator's
        rid = self.submit('n84', '--remake', '--target', 'sgcl', env=COORDINATOR)
        self.assertEqual(self.run_runner().returncode, 0)
        remade = self.result(rid)
        self.assertEqual(remade['outcome'], 'ok', json.dumps(remade, indent=1))
        self.assertEqual(remade['composition']['tip'], t2)
        self.assertEqual(remade['remade']['old_tip'], t1)
        self.assertIn(self.home('n84'), remade['remade']['removed'])
        self.assertEqual(self.build_step(remade)['units'], 1)   # c.cpp of the package, over the base's t2
        self.assertEqual(self.copy_file('n84', 'lib/b.cpp'), '#include <lib/value.h>\nint lib_b() { return value() + 84; }\n')
        self.assertEqual(json.loads(read(os.path.join(self.builds, 'base', 'state.json')))['presets']['tiny-two'][
            'built'], t1)

    def test_85_a_runner_killed_in_its_lay_or_after_the_rename(self):
        # (6): a runner killed while git lays a file (held by a smudge filter of the directory's own git), and one
        # killed right after the rename: the start gives the build path back by the owner it wrote, a lay left half
        # done is finished, and the package's next request lays and builds right; names that disagree stop a start
        self.package('n85', {'lib/c.cpp': 'int lib_c() { return 85; }\n'})
        self.assertEqual(self.serve('n85', '--target', 'sgcl')['outcome'], 'ok')
        tree = self.copy('n85')
        marker = os.path.join(self.tmp, 'smudge85.pid')
        hold = os.path.join(self.tmp, 'hold85.sh')
        with open(hold, 'w') as f:
            f.write('#!/bin/sh\necho $$ > %s\nexec sleep 600\n' % shlex.quote(marker))
        os.chmod(hold, 0o755)
        os.makedirs(os.path.join(tree, '.git', 'info'), exist_ok=True)
        with open(os.path.join(tree, '.git', 'info', 'attributes'), 'w') as f:
            f.write('lib/a.cpp filter=hold\n')
        git(tree, 'config', 'filter.hold.smudge', hold)
        write(self.wt('n85'), {'lib/a.cpp': '#include <lib/value.h>\nint lib_value() { return 85; }\n'})
        rid = self.submit('n85', '--target', 'sgcl')
        p = subprocess.Popen(self.runner_cmd(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             start_new_session=True)
        self.bg.append(p)
        self.assertTrue(wait_until(lambda: os.path.exists(marker) and os.path.getsize(marker) > 0, 300))
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()
        self.assertTrue(wait_until(lambda: not alive(int(read(marker))), 30))
        bp = os.path.join(self.builds, 'bp')
        self.assertTrue(os.path.isdir(bp))
        self.assertTrue(json.loads(read(os.path.join(bp, 'state.json')))['laying'])
        os.remove(os.path.join(bp, 'tree', '.git', 'info', 'attributes'))
        git(os.path.join(bp, 'tree'), 'config', '--unset', 'filter.hold.smudge')
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('a lay left half done finished', r.stderr)
        self.assertIn('the build path given back to %s' % self.home('n85'), r.stderr)
        self.assertEqual(self.result(rid)['outcome'], 'failed')
        res = self.serve('n85', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.copy_file('n85', 'lib/a.cpp'), '#include <lib/value.h>\nint lib_value() { return 85; }\n')
        self.assertEqual(git(tree, 'write-tree'), res['composition']['tree'])
        self.assertEqual(git(tree, 'diff-files', '--name-only'), '')
        # killed right after the rename, before anything else
        rid = self.submit('n85', '--target', 'sgcl')
        r = self.run_runner(env={'SGCL_BUILD_SEAT_TEST_DIE_AFTER_ENTER': '1'})
        self.assertEqual(r.returncode, 9)
        self.assertTrue(os.path.isdir(bp) and not os.path.exists(self.home('n85')))
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(os.path.isdir(self.home('n85')) and not os.path.lexists(bp))
        self.assertEqual(self.result(rid)['outcome'], 'failed')
        # names that disagree: the start stops with a line, nothing renamed
        os.rename(self.home('n85'), bp)
        build_seat = import_seat()
        build_seat.write_whole(os.path.join(self.builds, 'bp.owner'), {'home': self.home('n80'), 'groups': []})
        r = self.run_runner()
        self.assertEqual(r.returncode, 4, r.stderr)
        self.assertIn('its owner file names %s' % self.home('n80'), r.stderr)
        self.assertTrue(os.path.isdir(bp))
        build_seat.write_whole(os.path.join(self.builds, 'bp.owner'), {'home': self.home('n85'), 'groups': []})
        self.assertEqual(self.run_runner().returncode, 0)
        self.assertTrue(os.path.isdir(self.home('n85')) and not os.path.lexists(bp))

    def test_86_a_run_left_in_the_build_path_is_ended_before_the_rename(self):
        # (7): a runner killed while its test runs (and has started a child of its own) leaves the build path held
        # and the run going on; the next start ends the run's process group, which the owner file recorded, and
        # waits for it before it renames the directory back
        self.package('n86', {'lib/shared.txt': 'S86\n'})
        pidfile = os.path.join(self.tmp, 'run86.pid')
        rid = self.submit('n86', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Sleep', 'cap': 600,
                                        'args': ['--pidfile=' + pidfile]}])
        p = self.start_runner()
        self.assertTrue(wait_until(lambda: os.path.exists(pidfile) and os.path.getsize(pidfile) > 0, 300))
        p.send_signal(signal.SIGKILL)
        p.wait()
        child = int(read(pidfile))
        self.assertTrue(alive(child))
        owner = json.loads(read(os.path.join(self.builds, 'bp.owner')))
        self.assertEqual(owner['home'], self.home('n86'))
        self.assertTrue(owner['groups'])
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(alive(child), 'the run of the dead request outlived the start')
        self.assertTrue(os.path.isdir(self.home('n86')))
        self.assertFalse(os.path.lexists(os.path.join(self.builds, 'bp')))
        self.assertEqual(self.result(rid)['outcome'], 'failed')

    def test_87_a_second_configuration_is_a_directory_of_its_own(self):
        # (8): a configuration a package asks for after its first is a directory of its own, made from the base's
        # build of that configuration (built first): the package's change is compiled there, never hidden by the
        # base's newer objects
        self.package('n87', {'lib/c.cpp': 'int lib_c() { return 87; }\n'})
        self.assertEqual(self.serve('n87', '--target', 'sgcl')['outcome'], 'ok')
        res = self.serve('n87', '--target', 'sgcl', preset='tiny-lock')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['directory_made']['dir'], self.home('n87', 'tiny-lock'))
        self.assertEqual(self.build_step(res)['units'], 1)   # c.cpp: the package's change, in this configuration
        self.assertTrue(os.path.isdir(self.bdir('n87', 'tiny-lock')))
        self.assertFalse(os.path.exists(os.path.join(self.home('n87'), 'build', 'tiny-lock')))
        self.assertEqual(sorted(os.listdir(os.path.join(self.home('n87', 'tiny-lock'), 'build'))), ['tiny-lock'])
        base = json.loads(read(os.path.join(self.builds, 'base', 'state.json')))
        self.assertEqual(base['presets']['tiny-lock']['built'], res['composition']['tip'])

    def test_88_a_handed_over_program_reads_its_own_tree_after_another_package(self):
        # (9): a program handed over reads its hand-over's tree and helper with the answer's environment, after the
        # build path held another package's directory
        self.package('n88a', {'data/rel.txt': 'A88', 'helper/h.cpp': '#include <cstdio>\nint main() { std::printf("8"); }\n'})
        self.package('n88b', {'data/rel.txt': 'B88', 'helper/h.cpp': '#include <cstdio>\nint main() { std::printf("9"); }\n'})
        a = self.serve('n88a', '--hand', 'tests_rel')
        b = self.serve('n88b', '--hand', 'tests_rel')
        self.assertEqual((a['outcome'], b['outcome']), ('ok', 'ok'))
        out = self.run_copy(a['handover']['programs']['tests_rel'])
        self.assertIn('A88', out)
        self.assertIn('helper 8', out)

    def test_89_the_seat_guard(self):
        # (9), the guard: a program compiled with SGCL_TEST_BUILD_ROOT (the seat configures SGCL_TEST_SEAT_GUARD=ON)
        # runs inside that build directory, or anywhere with both variables; elsewhere it stops with a line; a
        # program of a plain build (no definition) runs anywhere
        res = self.serve('pkgB', '--target', 'sgcl')
        cache = read(os.path.join(self.bdir('pkgB'), 'CMakeCache.txt'))
        self.assertIn('SGCL_TEST_SEAT_GUARD:UNINITIALIZED=ON', cache)
        guard = os.path.join(ROOT, 'tests', 'seat_guard.h')
        if not os.path.isfile(guard):
            self.skipTest('no tests/seat_guard.h in the tree under test')
        cxx = shutil.which('c++') or shutil.which('clang++')
        d = os.path.realpath(os.path.join(self.tmp, 'guard89'))
        built, away = os.path.join(d, 'build'), os.path.join(d, 'away')
        os.makedirs(built)
        os.makedirs(away)
        write(d, {'g.cpp': '#include <tests/seat_guard.h>\n#include <cstdio>\nint main() { std::puts("ran"); }\n'})
        prog = os.path.join(built, 'g')
        subprocess.run([cxx, '-std=c++20', '-I' + ROOT, '-DSGCL_TEST_BUILD_ROOT="%s"' % built,
                        os.path.join(d, 'g.cpp'), '-o', prog], check=True)
        plain = os.path.join(away, 'plain')
        subprocess.run([cxx, '-std=c++20', '-I' + ROOT, os.path.join(d, 'g.cpp'), '-o', plain], check=True)
        shutil.copy2(prog, os.path.join(away, 'g'))
        env = {k: v for k, v in os.environ.items() if k not in ('SGCL_TEST_SOURCE_DIR', 'SGCL_TEST_HELPER_DIR')}
        run = lambda p, **e: subprocess.run([p], capture_output=True, text=True, env=dict(env, **e))
        self.assertEqual(run(prog).stdout, 'ran\n')
        r = run(os.path.join(away, 'g'))
        self.assertEqual(r.returncode, 2)
        self.assertIn('built by the build seat in %s' % built, r.stderr)
        self.assertIn('SGCL_TEST_SOURCE_DIR=<its tree> SGCL_TEST_HELPER_DIR=<its helpers>', r.stderr)
        self.assertEqual(run(os.path.join(away, 'g'), SGCL_TEST_SOURCE_DIR=d, SGCL_TEST_HELPER_DIR=d).stdout, 'ran\n')
        self.assertEqual(run(os.path.join(away, 'g'), SGCL_TEST_SOURCE_DIR=d).returncode, 2)   # both, or none
        self.assertEqual(run(plain).stdout, 'ran\n')
        # the build directory moved away (its program run under its directory's own name): stopped
        os.rename(built, built + '-moved')
        self.assertEqual(run(os.path.join(built + '-moved', 'g')).returncode, 2)

    def test_90_the_other_compositions_in_directories_of_their_own(self):
        # (10), DESIGN 1373: side A in the package's tip directory, the old code in its old directory, each made from
        # the base and laid with its own compositions alone: each compiles only what it changes against the package's
        # tip; side A's program kept for the next measurement; the package's own directory keeps its composition
        self.package('n90', {'lib/a.cpp': '#include <lib/value.h>\nint lib_value() { return value() * 90; }\n',
                             'tests/n90.cpp': O_TEST})
        res = self.serve('n90', '--measure', 'bench_tiny', '--old-code', 'tests_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        comp = res['composition']
        self.assertEqual((comp['tip_side'], comp['old_side']), (self.home('n90', kind='tip'),
                                                                 self.home('n90', kind='old')))
        self.assertNotIn('aside', comp)
        self.assertEqual(self.side_a(res)['units'], 0, self.side_a(res))   # the base holds bench_tiny at the tip
        self.assertEqual(self.old_build(res)['units'], 1, self.old_build(res))   # tests/n90.cpp over the base's
        self.assertEqual(self.build_step(res)['units'], 2, self.build_step(res))   # a.cpp, tests/n90.cpp
        again = self.serve('n90', '--measure', 'bench_tiny', '--old-code', 'tests_tiny')
        self.assertEqual(again['outcome'], 'ok', json.dumps(again, indent=1))
        self.assertEqual((self.side_a(again)['units'], self.side_a(again)['kept']), (0, ['bench_tiny']))
        self.assertEqual(self.old_build(again)['units'], 0)
        self.assertEqual(self.build_step(again)['units'], 0)
        self.assertEqual(self.copy_file('n90', 'lib/a.cpp'), '#include <lib/value.h>\nint lib_value() { return value() * 90; }\n')
        self.assertEqual(read(os.path.join(self.copy('n90', kind='tip'), 'lib', 'a.cpp')), FILES1['lib/a.cpp'])
        self.assertEqual(read(os.path.join(self.copy('n90', kind='old'), 'lib', 'a.cpp')), FILES1['lib/a.cpp'])
        self.assertFalse(os.path.exists(self.home('n90', kind='aside')))

    def test_91_a_reviewers_probe_in_a_directory_of_its_own(self):
        # (11): a reviewer's probe built in a directory made from the package's, removed after it; the package's
        # directory untouched
        self.package('n91', {'lib/c.cpp': 'int lib_c() { return 91; }\n'})
        own = self.serve('n91', '--target', 'sgcl')
        self.assertEqual(own['outcome'], 'ok', json.dumps(own, indent=1))
        before = self.fingerprint(self.home('n91'))
        reviewer = os.path.join(self.tmp, 'c91.cpp')
        write(self.tmp, {'c91.cpp': 'int lib_c() { return 910; }\n'})
        rid = self.submit('n91', '--revision', 'n91', '--file', 'lib/c.cpp=' + reviewer, '--target', 'sgcl',
                          cwd=self.repo)
        self.assertEqual(self.run_runner().returncode, 0)
        probe = self.result(rid)
        self.assertEqual(probe['outcome'], 'ok', json.dumps(probe, indent=1))
        self.assertEqual(probe['composition']['directory'], self.home('n91', kind='probe'))
        self.assertEqual(self.build_step(probe)['units'], 1)
        self.assertFalse(os.path.exists(self.home('n91', kind='probe')))
        after = self.fingerprint(self.home('n91'))
        after.pop('state.json', None)
        before.pop('state.json', None)
        self.assertEqual(after, before)
        self.assertEqual(self.build_step(self.serve('n91', '--target', 'sgcl'))['units'], 0)

    def test_92_the_build_agent_builds_nothing_for_the_gate(self):
        # (12): an integration request is refused by the seat and by the client
        res = self.serve('conservative-stack', raw={'version': 3, 'action': 'integration',
                                                    'tip': git(self.repo, 'rev-parse', 'HEAD')})
        self.assertEqual(res['outcome'], 'refused')
        self.assertIn('builds nothing for the gate', res['reason'])
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--integration'], cwd=self.repo,
                           capture_output=True, text=True, env=dict(os.environ, **COORDINATOR))
        self.assertEqual(r.returncode, 2)
        self.assertIn('builds nothing for the gate', r.stderr)
        for gone in ('--piece-units', '--piece-harnesses'):
            r = subprocess.run(self.runner_cmd(extra=(gone, '4')), capture_output=True, text=True)
            self.assertEqual(r.returncode, 2)

    def test_93_drop_list_status_and_the_free_space_bound(self):
        # (13): --list and --status show the directories; a drop removes every directory of the package; no directory
        # is made below the free-space bound
        self.package('n93', {'lib/shared.txt': 'S93\n'})
        self.assertEqual(self.serve('n93', '--target', 'sgcl')['outcome'], 'ok')
        self.assertEqual(self.serve('n93', '--measure', 'bench_tiny')['outcome'], 'ok')
        self.assertEqual(self.serve('n93', '--target', 'sgcl', preset='tiny-two')['outcome'], 'ok')
        homes = [self.home('n93'), self.home('n93', kind='tip'), self.home('n93', 'tiny-two')]
        for h in homes:
            self.assertTrue(os.path.isdir(h), h)
        listed = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--list'], capture_output=True,
                                text=True).stdout
        self.assertRegex(listed, r'(?m)^n93/tiny/tip\s+\d+ KB  tip [0-9a-f]{12}; the tip alone, side A of bench_tiny '
                                 r'kept')
        for name in ('n93/tiny/package', 'n93/tiny/tip', 'n93/tiny-two/package', 'the base'):
            self.assertIn(name, listed)
        status = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--status'],
                                capture_output=True, text=True).stdout
        self.assertIn('build path %s: empty' % os.path.join(self.builds, 'bp'), status)
        self.assertIn('directory n93/tiny-two/package', status)
        res = self.serve('n93', '--drop')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        for h in homes:
            self.assertIn(h, res['removed'])
            self.assertFalse(os.path.exists(h))
        self.assertFalse(os.path.exists(os.path.join(self.builds, 'dirs', 'n93')))
        rid = self.submit('n93', '--target', 'sgcl')
        r = self.run_runner(extra=('--min-free-gb', '1000000'))
        self.assertEqual(r.returncode, 0, r.stderr)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'refused')
        self.assertIn('below the runner\'s bound of 1000000 GB', res['reason'])
        self.assertFalse(os.path.exists(self.home('n93')))

    def test_94_the_first_start_removes_the_former_forms(self):
        # the migration: the directories of the forms of DESIGN 1322 (packages/) and 1335 (presets/, integration/),
        # each a git worktree of the repository, removed at a start with their sizes in the log and their entries
        old = {'packages': os.path.join(self.builds, 'packages', 'pkgOld', 'tree'),
               'presets': os.path.join(self.builds, 'presets', 'tiny-gone', 'tree')}   # no preset of the cases
        for path in old.values():
            os.makedirs(os.path.dirname(path), exist_ok=True)
            git(self.repo, 'worktree', 'add', '-q', '--detach', path, 'HEAD')
            os.makedirs(os.path.join(os.path.dirname(path), 'build'))
        os.makedirs(os.path.join(self.builds, 'integration', 'build'))
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in ('packages', 'presets', 'integration'):
            self.assertFalse(os.path.exists(os.path.join(self.builds, name)), name)
        self.assertRegex(r.stderr, r'migration: .*packages/pkgOld of a former form removed \(\d+ KB by du')
        self.assertRegex(r.stderr, r'migration: .*presets/tiny-gone of a former form removed \(\d+ KB by du')
        listed = git(self.repo, 'worktree', 'list', '--porcelain')
        self.assertNotIn(os.path.realpath(self.builds), listed)
        self.assertIn('build_seat: the volume of', r.stderr)   # the copy mode said at the start

    def test_95_a_debug_program_after_the_build_path_held_another_directory(self):
        # the debug map of a program (macOS: its DWARF stays in the objects) names the objects under the build path,
        # which hold another package's files once the request has ended. The hand-over packs the debug information
        # beside the copy (<copy>.dSYM, its DWARF named after the copy): its lines are n95a's after the build path
        # held n95b's directory, where a reader of the bare copy's debug map meets n95b's object (dsymutil names its
        # timestamp). Read with dwarfdump, never atos: atos answers a program's UUID from what it read of it before
        # (a probe of this package: a program whose object was rebuilt, or removed, still gets the first line)
        if sys.platform != 'darwin' or not shutil.which('dsymutil') or not shutil.which('dwarfdump'):
            self.skipTest('macOS with dsymutil and dwarfdump')
        self.package('n95a', {'bench/gen.cpp.in': 'int generated_value() {\n    return 95;\n}\n'})
        self.package('n95b', {'bench/gen.cpp.in': '\n\n\nint generated_value() {\n    return 96;\n}\n'})
        a = self.serve('n95a', '--hand', 'bench_tiny', preset='tiny-debug')
        self.assertEqual(a['outcome'], 'ok', json.dumps(a, indent=1))
        prog = a['handover']['programs']['bench_tiny']
        packed = prog['debug_info']['packed']
        self.assertEqual(len(packed), 1, prog)
        dsym = prog['path'] + '.dSYM'
        self.assertEqual(os.listdir(os.path.join(dsym, 'Contents', 'Resources', 'DWARF')), ['bench_tiny'])
        # a debug map keeps an object's time in whole seconds: n95b's object, compiled in the second of n95a's, would
        # match the map's time (seen: 1 run in 5, the two 0.8 s apart). Its compile waits for the next second
        made = os.stat(os.path.join(self.home('n95a', 'tiny-debug'), 'build', 'tiny-debug', 'CMakeFiles',
                                    'bench_tiny.dir', 'gen', 'gen.cpp.o')).st_mtime
        self.assertTrue(wait_until(lambda: time.time() >= int(made) + 1, 5))
        b = self.serve('n95b', '--hand', 'bench_tiny', preset='tiny-debug')
        self.assertEqual(b['outcome'], 'ok', json.dumps(b, indent=1))
        addr = [l.split()[0] for l in subprocess.run(['nm', prog['path']], capture_output=True, text=True)
                .stdout.splitlines() if l.endswith('generated_valuev')][0]
        def start_line(d):
            # the line the function starts at, of gen.cpp (named bare or by its path, as the compiler wrote it)
            out = subprocess.run(['dwarfdump', '--lookup=0x' + addr, d], capture_output=True, text=True)
            m = re.search(r"Line info: file '([^']*)', line \d+, column \d+, start file '[^']*', start line (\d+)",
                          out.stdout)
            self.assertTrue(m and os.path.basename(m.group(1)) == 'gen.cpp', out.stdout[-2000:] + out.stderr)
            return int(m.group(2))
        # the build path holds n95b's directory, as during its request
        bp = os.path.join(self.builds, 'bp')
        os.rename(self.home('n95b', 'tiny-debug'), bp)
        try:
            self.assertEqual(start_line(dsym), 1)   # the packed dSYM: n95a's function, from line 1
            bare = os.path.join(self.tmp, 'bare95')
            shutil.copy2(prog['path'], bare)
            r = subprocess.run(['dsymutil', bare, '-o', bare + '.dSYM'], capture_output=True, text=True)
            objs = [os.path.join(h, 'build', 'tiny-debug', 'CMakeFiles', 'bench_tiny.dir', 'gen', 'gen.cpp.o')
                    for h in (self.home('n95a', 'tiny-debug'), bp)]
            self.assertRegex(r.stdout + r.stderr, r'timestamp mismatch.*gen\.cpp\.o|gen\.cpp\.o.*timestamp',
                             [(o, os.stat(o).st_mtime) for o in objs if os.path.exists(o)])
        finally:
            os.rename(bp, self.home('n95b', 'tiny-debug'))

    def test_96_the_base_follows_when_the_queue_is_empty_and_gives_way_to_a_request(self):
        # the tip moves; a runner with an empty queue follows it (each configuration of the base); a request arriving
        # meanwhile stops the follow's build and is served at once; the follow goes on when the queue is empty again
        self.package('n96', {'lib/shared.txt': 'S96\n'})
        self.assertEqual(self.serve('n96', '--target', 'sgcl')['outcome'], 'ok')
        t = self.tip_commit({'lib/c.cpp': 'int lib_c() { return 96; }\n'}, 'tip 96')
        marker = os.path.join(self.tmp, 'slow96')
        wrapper = os.path.join(self.tmp, 'slow96.sh')
        with open(wrapper, 'w') as f:
            f.write('#!/bin/sh\nif [ -f %s ]; then echo $$ > %s.pid; sleep 600; fi\nexec "$@"\n'
                    % (shlex.quote(marker), shlex.quote(marker)))
        os.chmod(wrapper, 0o755)
        write(self.tmp, {'slow96': 'slow\n'})
        p = self.start_runner(extra=('--wrapper', wrapper), idle_follow=True)
        try:
            self.assertTrue(wait_until(lambda: os.path.exists(marker + '.pid'), 300))   # the follow's build waits
            owner = json.loads(read(os.path.join(self.builds, 'bp.owner')))
            self.assertEqual(owner['home'], os.path.join(self.builds, 'base'))
            os.remove(marker)
            start = time.monotonic()
            rid = self.submit('n96', '--target', 'sgcl')
            self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results', rid + '.json')),
                                       300))
            self.assertLess(time.monotonic() - start, 120)   # not behind the follow's 600 s
            res = self.result(rid)
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            self.assertNotEqual(res['composition']['tip'], t)   # the directory does not follow

            def state():
                # the base's state, under its own name or, while a follow holds it, under the build path
                for d in (os.path.join(self.builds, 'base'), os.path.join(self.builds, 'bp')):
                    try:
                        return json.loads(read(os.path.join(d, 'state.json')))
                    except (OSError, ValueError):
                        continue
                return {}
            self.assertTrue(wait_until(lambda: state().get('presets', {}).get('tiny', {}).get('built') == t
                                       and not os.path.exists(os.path.join(self.builds, 'bp')), 300), state())
            self.assertEqual(state()['tip'], t)
        finally:
            p.send_signal(signal.SIGTERM)
            p.wait()

    # --- round 1 of the review of 1327: the base's follow, a dead or stopped making, two branches of one name -----

    def test_97a_a_first_request_that_names_no_target(self):
        # D1: the first request of a seat names no target (the check include_cleaner alone, as the service's first
        # request after the switch named a compile time): its outcome is its own steps' (ok); the base is made, builds
        # the library and is recorded built at the tip; a compile time as the first request of a second configuration
        # the same; the package's next request with a target compiles nothing of the library
        self.fresh_seat('97a')
        self.package('n97a', {'lib/shared.txt': 'S97a\n'})
        tip = git(self.repo, 'rev-parse', 'conservative-stack')
        res = self.serve('n97a', '--check', 'include_cleaner')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertTrue(self.steps(res, 'follow')[0]['base_made'])
        self.assert_base_built(res, 'tiny', tip)
        self.assertEqual(self.base_state()['presets']['tiny']['targets'], ['sgcl'])
        self.assertTrue(self.build_step(res).get('configure_only'))
        res = self.serve('n97a', '--compile-time', 'lib/c.cpp', preset='tiny-two')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assert_base_built(res, 'tiny-two', tip)
        res = self.serve('n97a', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.build_step(res)['units'], 0)

    def test_97b_a_first_request_for_a_target_only_the_package_adds(self):
        # D2: a package adding a program asks for it at its first request: the base builds the library, never the
        # program the tip lacks (named absent), and the request is ok; after the tip moves another package's first
        # request follows the base ok and compiles nothing in its own directory
        self.fresh_seat('97b')
        self.package('n97b', {'CMakeLists.txt': self.tip_cmake() + 'add_executable(tests_newprog helper/h.cpp)\n'})
        tip = git(self.repo, 'rev-parse', 'conservative-stack')
        res = self.serve('n97b', '--target', 'tests_newprog')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assert_base_built(res, 'tiny', tip)
        cfg = self.base_state()['presets']['tiny']
        self.assertEqual((cfg['targets'], cfg['absent']), (['sgcl'], ['tests_newprog']))
        self.assertEqual(self.build_step(res)['units'], 1)   # helper/h.cpp of tests_newprog, in its own directory
        t2 = self.tip_commit({'lib/c.cpp': 'int lib_c() { return 972; }\n'}, 'tip 97b')
        self.package('n97b2', {'lib/shared.txt': 'S97b\n'})
        res = self.serve('n97b2', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assert_base_built(res, 'tiny', t2)
        self.assertEqual(self.steps(res, 'follow')[0]['units'], 1)   # c.cpp of the tip
        self.assertEqual(self.build_step(res)['units'], 0)

    def test_97c_a_start_that_finds_the_making_of_the_base(self):
        # D3: a runner killed while it made the base leaves base.making/ (its tree half written): the next start
        # removes it, and the first request is served
        self.fresh_seat('97c')
        os.makedirs(os.path.join(self.builds, 'base.making', 'tree', '.git'))
        write(os.path.join(self.builds, 'base.making', 'tree'), {'lib/a.cpp': 'half\n'})
        self.package('n97c', {'lib/shared.txt': 'S97c\n'})
        rid = self.submit('n97c', '--target', 'sgcl')
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertIn('the making of the base was left half done', r.stderr)
        self.assertFalse(os.path.lexists(os.path.join(self.builds, 'base.making')))
        self.assert_base_built(res, 'tiny', git(self.repo, 'rev-parse', 'conservative-stack'))

    def test_97d_a_stop_during_the_bases_build(self):
        # D4: a stop (SIGTERM) while the base's build runs: the configuration is not recorded built (its last follow
        # says stopped), no directory is made from it, the request goes back to the queue; the next start follows
        # again, records the build and serves the request
        self.fresh_seat('97d')
        self.package('n97d', {'lib/shared.txt': 'S97d\n'})
        tip = git(self.repo, 'rev-parse', 'conservative-stack')
        marker = os.path.join(self.tmp, 'slow97d')
        wrapper = os.path.join(self.tmp, 'slow97d.sh')
        with open(wrapper, 'w') as f:
            f.write('#!/bin/sh\nif [ -f %s ]; then echo $$ > %s.pid; sleep 600; fi\nexec "$@"\n'
                    % (shlex.quote(marker), shlex.quote(marker)))
        os.chmod(wrapper, 0o755)
        write(self.tmp, {'slow97d': 'slow\n'})
        rid = self.submit('n97d', '--target', 'sgcl')
        p = self.start_runner(extra=('--wrapper', wrapper))
        try:
            self.assertTrue(wait_until(lambda: os.path.exists(marker + '.pid'), 300))   # the base's build waits
            owner = json.loads(read(os.path.join(self.builds, 'bp.owner')))
            self.assertEqual(owner['home'], os.path.join(self.builds, 'base'))
            p.send_signal(signal.SIGTERM)
            p.wait(timeout=120)
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
        cfg = self.base_state()['presets']['tiny']
        self.assertIsNone(cfg.get('built'), cfg)
        self.assertEqual(cfg['last_follow']['why'], 'stopped', cfg)
        self.assertFalse(os.path.exists(self.home('n97d')))
        self.assertTrue(os.path.exists(os.path.join(self.queue, 'incoming', rid + '.json')))
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'results', rid + '.json')))
        os.remove(marker)
        r = self.run_runner(extra=('--wrapper', wrapper))
        self.assertEqual(r.returncode, 0, r.stderr)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assert_base_built(res, 'tiny', tip)

    def test_97e_two_branches_of_one_directory_name(self):
        # D9: the branches n97e/x and n97e_x name one directory (dirs/n97e_x): the second is refused naming the
        # first, and its drop keeps the first's directory
        self.fresh_seat('97e')
        self.package('n97e/x', {'lib/c.cpp': 'int lib_c() { return 975; }\n'})
        self.package('n97e_x', {'lib/shared.txt': 'S97e\n'})
        self.assertEqual(self.serve('n97e/x', '--target', 'sgcl')['outcome'], 'ok')
        home = self.home('n97e_x')
        self.assertEqual(self.state('n97e_x')['package'], 'n97e/x')
        res = self.serve('n97e_x', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        self.assertIn('the package n97e/x\'s', res['reason'])
        res = self.serve('n97e_x', '--drop')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertTrue(os.path.isdir(home))
        self.assertEqual(res['kept_of_another_package'], [home])
        res = self.serve('n97e/x', '--target', 'sgcl')
        self.assertEqual((res['outcome'], self.build_step(res)['units']), ('ok', 0))

    def test_97f_every_kind_of_first_request(self):
        # the class of D1 and D2: every kind of request the client makes (each option alone, the combinations the
        # page shows, and the targets a request names: none, the tip's, only the package's, nobody's) as the first
        # request of a configuration, each in a configuration of its own (the first one also the seat's first, no
        # base): the base's follow never counts in the request's outcome, it builds the library and never a target
        # the tip lacks, and it is recorded built at the tip. The follow sees a request through its targets alone
        # (request_targets): the kinds below cover each form of them. A second request of a kind that names no target
        # in a configuration whose directory is made: no follow
        self.fresh_seat('97f')
        presets = json.loads(git(self.repo, 'show', 'conservative-stack:CMakePresets.json'))
        kinds = [
            ('target-library', ['--target', 'sgcl'], 'ok', {}),
            ('target-program', ['--target', 'tests_tiny'], 'ok', {}),
            ('target-of-the-package', ['--target', 'tests_newprog'], 'ok', {}),
            ('target-nowhere', ['--target', 'no_such_target'], 'failed', {}),   # its own build fails
            ('hand', ['--hand', 'tests_rel'], 'ok', {}),
            ('hand-of-the-package', ['--hand', 'tests_newprog'], 'ok', {}),
            ('test', ['--test', 'tests_tiny:Basic.Ok'], 'ok', {}),
            ('measure', ['--measure', 'bench_tiny'], 'ok', {}),
            ('old-code', ['--old-code', 'tests_tiny'], 'ok', {}),
            ('compile-time', ['--compile-time', 'lib/value.h'], 'ok', {}),
            ('rules-lint', ['--check', 'rules_lint'], 'ok', {}),
            ('coro-stack-spill', ['--check', 'coro_stack_spill'], 'ok', {}),
            ('include-cleaner', ['--check', 'include_cleaner'], 'ok', {}),
            ('the-gates-three-checks', ['--check', 'rules_lint', '--check', 'coro_stack_spill', '--check',
                                        'include_cleaner'], 'ok', {}),
            ('fuzz', ['--fuzz', 'tests/fz/fuzz/one_fuzz.cpp'], 'ok', {}),
            ('pages', ['--pages', 'docs/old.md'], 'ok', {}),
            ('probe', ['--probe', os.path.join(self.tmp, 'probe97f.cpp')], 'ok', {}),
            ('ctest-program', ['--ctest', 'tiny_ok'], 'ok', {}),
            ('ctest-install', ['--ctest', 'tiny_install'], 'ok', {}),
            ('remake', ['--remake', '--check', 'include_cleaner'], 'ok', {'env': COORDINATOR}),
            ('reviewers-probe', ['--revision', 'n97f', '--file', 'lib/c.cpp=' + os.path.join(self.tmp, 'c97f.cpp'),
                                 '--target', 'sgcl'], 'ok', {'cwd': self.repo}),
            ('an-authors-round', ['--hand', 'tests_tiny', '--test', 'tests_tiny:Basic.Ok', '--check', 'rules_lint',
                                  '--old-code', 'tests_tiny'], 'ok', {}),
        ]
        names = ['k%02d' % i for i in range(len(kinds))]
        presets['configurePresets'] += [{'name': n, 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build-' + n,
                                         'cacheVariables': {'CMAKE_BUILD_TYPE': 'Release'}} for n in names]
        tip = self.tip_commit({'CMakePresets.json': json.dumps(presets)}, 'presets of case 97f')
        write(self.tmp, {'probe97f.cpp': '#include <lib/value.h>\nint main() { return lib_value() == 1 ? 0 : 1; }\n',
                         'c97f.cpp': 'int lib_c() { return 9797; }\n'})
        self.package('n97f', {'CMakeLists.txt': self.tip_cmake() + 'add_executable(tests_newprog helper/h.cpp)\n',
                              'tests/n97f.cpp': O_TEST})
        bad = []   # every kind is tried, and each that fails is named with its first failure
        for (kind, args, outcome, how), preset in zip(kinds, names):
            try:
                rid = self.submit('n97f', *args, preset=preset, env=how.get('env'), cwd=how.get('cwd'))
                r = self.run_runner()
                self.assertEqual(r.returncode, 0, r.stderr)
                res = self.result(rid)
                self.assertEqual(res['outcome'], outcome, '%s %s' % (res.get('reason'), [
                    (s['name'], s['ok'], (s.get('failing') or [])[:1]) for s in res['steps'] if not s['ok']]))
                self.assertEqual(self.steps(res, 'follow')[0]['base_made'], preset == 'k00')
                self.assert_base_built(res, preset, tip)
                if kind in ('compile-time', 'include-cleaner', 'fuzz'):
                    again = self.serve('n97f', *args, preset=preset)
                    self.assertEqual(again['outcome'], 'ok', again.get('reason'))
                    self.assertFalse(self.steps(again, 'follow'))
            except AssertionError as e:
                bad.append('%s (%s): %s' % (kind, preset, str(e).splitlines()[0][:300]))
        self.assertEqual(bad, [], '\n'.join(bad))

    def test_97g_every_state_of_a_configuration(self):
        # the class of D1 and D2 against the states a configuration of the base can be in, for the three forms of a
        # request's targets (none, the tip's, only the package's): a base at an older tip; a base whose last follow
        # failed (the tip does not build: the follow keeps going past the failure, is not recorded built, the
        # request's outcome is its own, the directory is made from the base as it stands and is marked so; the next
        # first request tries again; the tip mended, the follow is recorded); a directory older than a merge, remade
        # with a request that names no target. A stopped follow: case 97d; one given up for a request: case 96
        self.fresh_seat('97g')
        cm = self.tip_cmake() + 'add_executable(tests_newprog helper/h.cpp)\n'
        self.package('g0', {'lib/shared.txt': 'G0\n'})
        self.assertEqual(self.serve('g0', '--target', 'sgcl')['outcome'], 'ok')
        # a base at an older tip, each form of targets
        for name, files, args in (('g1', {'lib/shared.txt': 'G1\n'}, ['--check', 'include_cleaner']),
                                  ('g2', {'lib/shared.txt': 'G2\n'}, ['--target', 'tests_tiny']),
                                  ('g3', {'CMakeLists.txt': cm}, ['--target', 'tests_newprog'])):
            t = self.tip_commit({'lib/c.cpp': 'int lib_c() { return 97%s; }\n' % name[1]}, 'tip of ' + name)
            self.package(name, files)
            res = self.serve(name, *args)
            self.assertEqual(res['outcome'], 'ok', '%s: %s' % (name, json.dumps(res, indent=1)))
            self.assert_base_built(res, 'tiny', t)
            self.assertNotEqual(self.steps(res, 'follow')[0]['from_tip'], t)
        # the tip does not build; a package mending it: its follow fails, its own build passes
        broken = self.tip_commit({'lib/c.cpp': 'int lib_c() { return }\n'}, 'a tip that does not build')
        self.package('g4', {'lib/c.cpp': 'int lib_c() { return 4; }\n'})
        res = self.serve('g4', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        follow = self.steps(res, 'follow')[0]
        self.assertFalse(follow['ok'])
        self.assertIn(' -- -k 0\n', read(follow['log']))   # ninja builds what the failure does not reach
        cfg = self.base_state()['presets']['tiny']
        self.assertNotEqual(cfg['built'], broken)
        self.assertEqual((cfg['last_follow']['why'], cfg['last_follow']['tip']), ('failed', broken))
        self.assertFalse(res['directory_made']['base_built'])
        self.assertTrue(any('not this request\'s' in n for n in res['notes']), res['notes'])
        self.assertEqual(self.build_step(res)['units'], 1)   # c.cpp, the package's: the rest the base built
        # the next first request tries the follow again (it fails again), its own steps ok
        self.package('g5', {'lib/shared.txt': 'G5\n'})
        res = self.serve('g5', '--check', 'include_cleaner')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertFalse(self.steps(res, 'follow')[0]['ok'])
        # the tip mended: the next first request's follow is recorded
        mended = self.tip_commit({'lib/c.cpp': 'int lib_c() { return 6; }\n'}, 'the tip builds again')
        self.package('g6', {'lib/shared.txt': 'G6\n'})
        res = self.serve('g6', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assert_base_built(res, 'tiny', mended)
        # the record round 0 wrote for a failed follow (built at the tip, ok false, no target), as the stopped service
        # left it: no build, so the next first request follows
        st = self.base_state()
        st['presets']['tiny'] = {'built': mended, 'ok': False, 'targets': [], 'units': 0, 'seconds': 0.1}
        import_seat().write_whole(os.path.join(self.builds, 'base', 'state.json'), st)
        self.package('g7', {'lib/shared.txt': 'G7\n'})
        res = self.serve('g7', '--check', 'include_cleaner')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assert_base_built(res, 'tiny', mended)
        # a directory older than a merge: refused whatever the request names, remade by the coordinator with a
        # request that names no target
        git(self.wt('g1'), 'merge', '-q', '--no-edit', 'conservative-stack')
        res = self.serve('g1', '--check', 'include_cleaner')
        self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        rid = self.submit('g1', '--remake', '--check', 'include_cleaner', env=COORDINATOR)
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['composition']['tip'], mended)
        self.assertFalse(self.steps(res, 'follow'))   # the base was built at the tip: nothing owed
        self.assertTrue(res['directory_made']['base_built'])

    def test_97h_the_coordinators_fields_and_first_requests(self):
        # D6: a --json file holding "remake", "priority" or the action "hold" passes the client only with the
        # coordinator's variable, as their options do. Point 4: a request of --priority is served before every one
        # that waits without it, each kind in the order it arrived
        self.fresh_seat('97h')
        self.package('n97h', {'lib/shared.txt': 'S97h\n'})
        for fields in ({'remake': True}, {'priority': True}, {'action': 'hold', 'cap': 5}):
            path = os.path.join(self.tmp, 'req97h.json')
            with open(path, 'w') as f:
                json.dump(fields, f)
            cmd = [sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--target', 'sgcl',
                   '--json', path, '--no-wait']
            os.makedirs(os.path.join(self.queue, 'incoming'), exist_ok=True)
            r = subprocess.run(cmd, cwd=self.wt('n97h'), capture_output=True, text=True)
            self.assertEqual(r.returncode, 2, fields)
            self.assertIn('the coordinator\'s', r.stderr)
            self.assertIn('SGCL_BUILD_SEAT_COORDINATOR=1', r.stderr)
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--priority',
                            '--target', 'sgcl', '--no-wait'], cwd=self.wt('n97h'), capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)
        first = self.submit('n97h', '--target', 'sgcl')
        second = self.submit('n97h', '--target', 'tests_tiny')
        gate = self.submit('n97h', '--priority', '--target', 'sgcl', env=COORDINATOR)
        self.assertEqual(self.run_runner().returncode, 0)
        order = sorted((self.result(rid)['started'], rid) for rid in (first, second, gate))
        self.assertEqual([rid for _, rid in order], [gate, first, second])
        self.assertTrue(self.result(gate)['priority'])

    # --- DESIGN 1373: the tip directory with its kept programs, the old directory, the benchmark files of side A, a
    # waiting request withdrawn. Each case in a seat of its own, its base built at the tip as it stands ------------

    def side_a(self, res):
        return [s for s in res['steps'] if s['name'] == 'build on the tip alone (side A)'][0]

    def old_build(self, res):
        return [s for s in res['steps'] if s['name'].startswith(('build old code', 'old code: the new tests'))][0]

    def ran(self, res, name, *args):
        prog = res['handover']['programs'][name]
        return subprocess.run([prog['path']] + list(args), capture_output=True, text=True,
                              env=dict(os.environ, **prog['env'])).stdout

    def written_kb(self, home):
        """What a directory made by a clone has written since it was made: the blocks of its files changed after
        the clone (a clone shares every other block with what it was made from), and what du counts."""
        made = self.state(*home)['made']
        kb = 0
        for d, _, fs in os.walk(self.home(*home)):
            for f in fs:
                st = os.lstat(os.path.join(d, f))
                if st.st_mtime > made:
                    kb += st.st_blocks * 512 // 1024
        return kb, import_seat().du_kb(self.home(*home))

    def test_98a_side_a_kept_across_an_old_code_check(self):
        # (1) side A is built in the package's tip directory and its program kept: a second measurement of the same
        # program compiles nothing on side A and runs no build step, with an old-code check of a fix round between the
        # two that laid other library files (in the tip's tool both lay the one aside directory, and the second side A
        # compiles lib/c.cpp again); (6) the package's own directory compiles nothing after either
        self.fresh_seat('98a')
        r0 = self.package('n98a', {'lib/c.cpp': 'int lib_c() { return 98; }\n'})
        wt = self.wt('n98a')
        write(wt, {'lib/value.h': 'inline int value() { return 3; }\nint lib_value();\n', 'tests/n98a.cpp': O_TEST})
        git(wt, 'add', '--', 'lib/value.h', 'tests/n98a.cpp')
        git(wt, 'commit', '-q', '-m', 'n98a round 1')
        first = self.serve('n98a', '--hand', 'bench_tiny')   # the base builds bench_tiny at the tip
        self.assertEqual(first['outcome'], 'ok', json.dumps(first, indent=1))
        one = self.serve('n98a', '--measure', 'bench_tiny')
        self.assertEqual(one['outcome'], 'ok', json.dumps(one, indent=1))
        old = self.serve('n98a', '--old-code', 'tests_tiny', '--old-revision', r0)
        self.assertEqual(old['outcome'], 'ok', json.dumps(old, indent=1))
        two = self.serve('n98a', '--measure', 'bench_tiny')
        self.assertEqual(two['outcome'], 'ok', json.dumps(two, indent=1))
        own = self.serve('n98a', '--hand', 'bench_tiny')
        self.assertEqual(own['outcome'], 'ok', json.dumps(own, indent=1))
        a1, a2 = self.side_a(one), self.side_a(two)
        print('build_seat_test: 98a: side A %s units %s s, the old code %s units, side A again %s units %s s, '
              'the package again %s units' % (a1.get('units'), a1.get('seconds'), self.old_build(old).get('units'),
                                              a2.get('units'), a2.get('seconds'), self.build_step(own)['units']))
        self.assertEqual(one['composition'].get('tip_side'), self.home('n98a', kind='tip'))
        self.assertEqual(old['composition'].get('old_side'), self.home('n98a', kind='old'))
        self.assertEqual((a2['units'], a2.get('kept')), (0, ['bench_tiny']), a2)
        self.assertTrue(a2['configure'].startswith('none'), a2)
        self.assertEqual(self.ran(two, 'A_bench_tiny'), 'case=tiny ns=100 ops=5 tree=1\n')
        self.assertEqual(self.ran(two, 'B_bench_tiny'), 'case=tiny ns=300 ops=5 tree=1\n')
        self.assertEqual(self.build_step(own)['units'], 0)
        self.assertEqual(git(self.copy('n98a'), 'write-tree'), own['composition']['tree'])
        # the tip directory holds the package's directory's tip, whatever the case before moved the tip to (97g's
        # lib/c.cpp), never the package's file; case 98i holds it where the base has moved past that tip
        tip = one['composition']['tip']
        self.assertEqual(read(os.path.join(self.copy('n98a', kind='tip'), 'lib', 'c.cpp')),
                         git(self.repo, 'show', tip + ':lib/c.cpp') + '\n')
        self.assertNotEqual(read(os.path.join(self.copy('n98a', kind='tip'), 'lib', 'c.cpp')),
                            'int lib_c() { return 98; }\n')

    def test_98b_the_first_side_a_of_a_package_that_changes_a_header(self):
        # (1) the tip directory is made from the base, which holds bench_tiny built at the package's tip: the first
        # side A of a package that changes lib/value.h compiles nothing (in the tip's tool it was made from the
        # package's directory and compiled the header's units back to the tip's)
        self.fresh_seat('98b')
        self.package('n98b', {'lib/value.h': 'inline int value() { return 4; }\nint lib_value();\n'})
        first = self.serve('n98b', '--hand', 'bench_tiny')
        self.assertEqual(first['outcome'], 'ok', json.dumps(first, indent=1))
        self.assertGreaterEqual(self.build_step(first)['units'], 3)   # a.cpp, b.cpp, bench/b.cpp
        res = self.serve('n98b', '--measure', 'bench_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        side = self.side_a(res)
        print('build_seat_test: 98b: the first side A %s units %s s, the package %s units' % (
            side.get('units'), side.get('seconds'), self.build_step(res)['units']))
        self.assertEqual((side['units'], side.get('kept')), (0, []), side)
        made = [m for m in res.get('directories_made', []) if m['dir'] == self.home('n98b', kind='tip')]
        self.assertEqual([m['from'] for m in made], [os.path.join(self.builds, 'base')])
        self.assertEqual(self.build_step(res)['units'], 0)
        self.assertEqual(self.ran(res, 'A_bench_tiny'), 'case=tiny ns=100 ops=5 tree=1\n')
        self.assertEqual(self.ran(res, 'B_bench_tiny'), 'case=tiny ns=400 ops=5 tree=1\n')

    def test_98c_a_second_old_code_check_compiles_the_changed_test_alone(self):
        # (2) the old code in the package's old directory, laid with old-code compositions alone and kept between
        # requests: a second check with one test changed compiles that test alone, with a measurement in each request
        # (in the tip's tool side A laid the tip in the same aside directory first, which took both tests out). The
        # old directory's start, measured: made from the base (the tool's) and from the package's directory (a test
        # hook), the first check's units of each, for a package that changes a header the tests include
        test = lambda n: ('#include <tests/runner.h>\n#include <lib/value.h>\nstatic TinyRegister c%d("C%d.Five", '
                          '[](const std::vector<std::string>&) { return value() == 5; });\n' % (n, n))
        files = {'lib/value.h': 'inline int value() { return 5; }\nint lib_value();\n', 'tests/c1.cpp': test(1),
                 'tests/c2.cpp': test(2)}
        units = {}
        for name, start in (('n98cp', 'package'), ('n98c', None)):
            self.fresh_seat(name)
            self.package(name, files)
            env = {'SGCL_BUILD_SEAT_TEST_SIDE_FROM': start} if start else {}
            self.assertEqual(self.serve(name, '--hand', 'tests_tiny')['outcome'], 'ok')
            rid = self.submit(name, '--measure', 'bench_tiny', '--old-code', 'tests_tiny')
            self.assertEqual(self.run_runner(env=env).returncode, 0)
            res = self.result(rid)
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            units[start or 'base'] = self.old_build(res).get('units')
        print('build_seat_test: 98c: the first old-code check from the base %s units, from the package\'s directory '
              '%s units' % (units['base'], units['package']))
        self.assertEqual(units['base'], 2)   # tests/c1.cpp, c2.cpp: the base holds tests_tiny built at the tip
        self.assertLess(units['base'], units['package'])
        write(self.wt('n98c'), {'tests/c1.cpp': test(1) + '// changed\n'})
        res = self.serve('n98c', '--measure', 'bench_tiny', '--old-code', 'tests_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        step = self.old_build(res)
        print('build_seat_test: 98c: the second old-code check %s units (%s) %s s' % (
            step.get('units'), step.get('units_by_dir'), step.get('seconds')))
        self.assertEqual(step['units'], 1, step)
        self.assertEqual(sorted(json.loads(l)['out'] for l in open(step['meter']) if '"compile"' in l),
                         ['CMakeFiles/tests_tiny.dir/tests/c1.cpp.o'])
        again = self.serve('n98c', '--hand', 'tests_tiny')
        self.assertEqual(self.build_step(again)['units'], 0)

    def test_98d_side_a_with_the_packages_benchmark_source(self):
        # (4) --measure-file lays a benchmark source of the set over side A: the tip's library with the package's
        # benchmark (its new case); the kept program is keyed by that file's blob: a changed benchmark file builds
        # side A again and drops the program kept for the former one, a measurement without the file another; a
        # remake drops the tip directory and what it kept
        self.fresh_seat('98d')
        self.package('n98d', {'benchmarks/bm.cpp': BM % ' extra=1',
                              'lib/a.cpp': '#include <lib/value.h>\nint lib_value() { return value() * 3; }\n'})
        with_file = ('--measure', 'bench_bm', '--measure-file', 'benchmarks/bm.cpp')
        res = self.serve('n98d', *with_file)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.ran(res, 'A_bench_bm'), 'case=bm ns=100 extra=1\n')
        self.assertEqual(self.ran(res, 'B_bench_bm'), 'case=bm ns=300 extra=1\n')
        self.assertEqual((self.side_a(res)['units'], self.side_a(res)['kept']), (1, []))   # bm.cpp over the base's
        res = self.serve('n98d', *with_file)
        self.assertEqual((self.side_a(res)['units'], self.side_a(res)['kept']), (0, ['bench_bm']))
        write(self.wt('n98d'), {'benchmarks/bm.cpp': BM % ' extra=2'})
        res = self.serve('n98d', *with_file)
        self.assertEqual((self.side_a(res)['units'], self.side_a(res)['kept']), (1, []))
        self.assertEqual(self.ran(res, 'A_bench_bm'), 'case=bm ns=100 extra=2\n')
        kept = os.path.join(self.home('n98d', kind='tip'), 'kept')
        entries = [e for e in os.listdir(kept) if os.path.isfile(os.path.join(kept, e, 'kept.json'))]
        self.assertEqual(len(entries), 1, entries)   # the program of the former file dropped
        res = self.serve('n98d', '--measure', 'bench_bm')
        self.assertEqual((self.side_a(res)['units'], self.side_a(res)['kept']), (1, []))   # the tip's bm.cpp again
        self.assertEqual(self.ran(res, 'A_bench_bm'), 'case=bm ns=100\n')
        res = self.serve('n98d', '--measure', 'bench_bm')
        self.assertEqual((self.side_a(res)['units'], self.side_a(res)['kept']), (0, ['bench_bm']))
        rid = self.submit('n98d', '--remake', '--measure', 'bench_bm', env=COORDINATOR)
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertIn(self.home('n98d', kind='tip'), res['remade']['removed'])
        self.assertEqual(self.side_a(res)['kept'], [])
        self.assertEqual(self.side_a(res)['units'], 0)   # the base holds bench_bm built at the tip

    def test_98e_side_a_takes_benchmark_sources_alone(self):
        # (4) a file of side A outside benchmarks/ is refused, by the client and by the runner, saying why; so is one
        # the set does not carry, and --measure-file without --measure
        self.fresh_seat('98e')
        self.package('n98e', {'benchmarks/bm.cpp': BM % ' extra=1', 'lib/c.cpp': 'int lib_c() { return 98; }\n'})
        client = lambda *a: subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny',
                                            '--no-wait'] + list(a), cwd=self.wt('n98e'), capture_output=True,
                                           text=True)
        os.makedirs(os.path.join(self.queue, 'incoming'), exist_ok=True)
        r = client('--measure', 'bench_bm', '--measure-file', 'lib/c.cpp')
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('lib/c.cpp is not under benchmarks/', r.stderr)
        self.assertIn('would make side A the package', r.stderr)
        r = client('--measure', 'bench_bm', '--measure-file', 'benchmarks/none.cpp')
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('benchmarks/none.cpp is no file of the set', r.stderr)
        r = client('--measure-file', 'benchmarks/bm.cpp', '--target', 'sgcl')
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('--measure-file belongs to --measure', r.stderr)
        self.assertEqual([n for n in os.listdir(os.path.join(self.queue, 'incoming')) if n.endswith('.json')], [])
        for files, why in ((['lib/c.cpp'], 'would make side A the package'),
                           (['benchmarks/none.cpp'], 'is no file the request carries')):
            res = self.serve('n98e', raw=self.raw(base=git(self.repo, 'merge-base', 'n98e', 'conservative-stack'),
                                                  runs=[{'kind': 'measure', 'program': 'bench_bm', 'files': files}]))
            self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
            self.assertIn(why, res['reason'])

    def test_98f_a_waiting_request_withdrawn_by_its_maker(self):
        # (5) --withdraw ID: a waiting request of the worktree's package removed, answered "withdrawn", nothing done;
        # another package's refused; the coordinator's any; one served or in flight refused with its state; one a stop
        # put back withdrawn again
        self.fresh_seat('98f')
        self.package('n98f', {'lib/shared.txt': 'S98f\n'})
        ids = [self.submit('n98f', '--target', 'sgcl') for _ in range(3)]

        def withdraw(rid, cwd, env=None):
            return subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--withdraw', rid], cwd=cwd,
                                  capture_output=True, text=True, env=dict(os.environ, **(env or {})))
        r = withdraw(ids[1], self.wt('n98f'))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('withdrawn', r.stdout)
        res = self.result(ids[1])
        self.assertEqual(res['outcome'], 'withdrawn', res)
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'incoming', ids[1] + '.json')))
        self.assertTrue(os.path.exists(os.path.join(self.queue, 'done', ids[1] + '.json')))
        self.assertFalse(os.path.exists(os.path.join(self.queue, 'payload', ids[1])))
        # the waiting client of a withdrawn request ends with status 4, its own (round 1, D6): not a refusal's 2
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', ids[1], '--wait', '5'],
                           cwd=self.wt('n98f'), capture_output=True, text=True)
        self.assertEqual(r.returncode, 4, r.stdout + r.stderr)
        r = withdraw(ids[0], self.wt('pkgB'))
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('another package\'s', r.stderr)
        self.assertTrue(os.path.exists(os.path.join(self.queue, 'incoming', ids[0] + '.json')))
        r = withdraw(ids[2], self.repo, env=COORDINATOR)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.run_runner().returncode, 0)
        self.assertEqual([self.result(rid)['outcome'] for rid in ids], ['ok', 'withdrawn', 'withdrawn'])
        r = withdraw(ids[0], self.wt('n98f'))
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('answered (ok)', r.stderr)
        r = withdraw('%020d-n98f-1' % time.time_ns(), self.wt('n98f'))
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('no request', r.stderr)
        pidfile = os.path.join(self.tmp, 'run98f.pid')
        rid = self.submit('n98f', runs=[{'kind': 'test', 'program': 'tests_tiny', 'filter': 'Basic.Sleep', 'cap': 600,
                                         'args': ['--pidfile=' + pidfile]}])
        p = self.start_runner()
        try:
            self.assertTrue(wait_until(lambda: os.path.exists(pidfile) and os.path.getsize(pidfile) > 0, 300))
            r = withdraw(rid, self.wt('n98f'))
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn('in flight', r.stderr)
            p.send_signal(signal.SIGTERM)   # the stop puts the request back into incoming/
            p.wait(timeout=120)
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
        self.assertTrue(os.path.exists(os.path.join(self.queue, 'incoming', rid + '.json')))
        r = withdraw(rid, self.wt('n98f'))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.result(rid)['outcome'], 'withdrawn')
        self.assertFalse(alive(int(read(pidfile))))

    def test_98g_a_drop_removes_every_kind(self):
        # (7) a request with a measurement, an old-code check and a compile time makes the package's directory, its
        # tip directory, its old directory and its aside directory; a drop removes the four. What each costs on disk:
        # the blocks it wrote since its clone, and what du counts
        self.fresh_seat('98g')
        self.package('n98g', {'lib/value.h': 'inline int value() { return 7; }\nint lib_value();\n',
                              'tests/n98g.cpp': O_TEST})
        res = self.serve('n98g', '--measure', 'bench_tiny', '--old-code', 'tests_tiny', '--compile-time',
                         'lib/value.h')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        kinds = ('package', 'tip', 'old', 'aside')
        for kind in kinds:
            self.assertTrue(os.path.isfile(os.path.join(self.home('n98g', kind=kind), 'state.json')), kind)
            print('build_seat_test: 98g: the %s directory wrote %d KB since its clone, du counts %d KB' % (
                (kind,) + self.written_kb(('n98g', 'tiny', kind))))
        print('build_seat_test: 98g: the base, du counts %d KB' % import_seat().du_kb(os.path.join(self.builds,
                                                                                                    'base')))
        res = self.serve('n98g', '--drop')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        for kind in kinds:
            self.assertIn(self.home('n98g', kind=kind), res['removed'])
        self.assertFalse(os.path.exists(os.path.join(self.builds, 'dirs', 'n98g')))

    def test_98h_a_runner_killed_while_it_makes_a_tip_or_old_directory(self):
        # (8) a runner killed while it makes the tip or the old directory (after the clone, before its state.json), and
        # one killed while it keeps a program of side A (under the build path, before the kept entry's rename): the
        # next start removes what each left and gives the build path back; the package's next request is served
        self.fresh_seat('98h')
        self.package('n98h', {'lib/shared.txt': 'S98h\n', 'tests/n98h.cpp': O_TEST})
        self.assertEqual(self.serve('n98h', '--target', 'sgcl')['outcome'], 'ok')
        for kind, args in (('tip', ('--measure', 'bench_tiny')), ('old', ('--old-code', 'tests_tiny'))):
            rid = self.submit('n98h', *args)
            r = self.run_runner(env={'SGCL_BUILD_SEAT_TEST_DIE_IN_MAKE': kind})
            self.assertEqual(r.returncode, 9, r.stderr)
            home = self.home('n98h', kind=kind)
            self.assertTrue(os.path.isdir(home) and not os.path.exists(os.path.join(home, 'state.json')))
            r = self.run_runner()
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn('%s removed' % home, r.stderr)
            self.assertEqual(self.result(rid)['outcome'], 'failed')
            res = self.serve('n98h', *args)
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            self.assertTrue(os.path.isfile(os.path.join(home, 'state.json')))
        rid = self.submit('n98h', '--measure', 'bench_bm')
        r = self.run_runner(env={'SGCL_BUILD_SEAT_TEST_DIE_IN_KEEP': '1'})
        self.assertEqual(r.returncode, 9, r.stderr)
        self.assertTrue(os.path.isdir(os.path.join(self.builds, 'bp')))
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        kept = os.path.join(self.home('n98h', kind='tip'), 'kept')
        self.assertEqual([e for e in os.listdir(kept) if e.startswith('.making')], [])
        self.assertIn('a kept program\'s making was left half done', r.stderr)
        self.assertEqual(self.result(rid)['outcome'], 'failed')
        res = self.serve('n98h', '--measure', 'bench_bm')
        self.assertEqual((res['outcome'], self.side_a(res)['kept']), ('ok', []))
        res = self.serve('n98h', '--measure', 'bench_bm')
        self.assertEqual((res['outcome'], self.side_a(res)['kept']), ('ok', ['bench_bm']))

    def test_98i_side_a_at_the_packages_tip_when_the_base_moved_on(self):
        # (1) the tip directory and its kept programs belong to the package's directory's tip, not the base's: the
        # tip moves (lib/value.h) and the base follows it for another package's first request; the package's next
        # side A is made from the base, now past the package's tip, and laid back at the package's tip (the files the
        # move changed compiled again), its program prints the package's tip's value, and the second measurement hands
        # over the kept copy of that tip
        self.fresh_seat('98i')
        t1 = git(self.repo, 'rev-parse', 'conservative-stack')
        self.package('n98i', {'lib/c.cpp': 'int lib_c() { return 98; }\n'})
        first = self.serve('n98i', '--hand', 'bench_tiny')
        self.assertEqual(first['outcome'], 'ok', json.dumps(first, indent=1))
        v1 = int(re.search(r'return (\d+);', git(self.repo, 'show', t1 + ':lib/value.h')).group(1))
        t2 = self.tip_commit({'lib/value.h': 'inline int value() { return %d; }\nint lib_value();\n' % (v1 + 8)},
                             'the tip moves on (98i)')
        self.package('n98j', {'lib/shared.txt': 'S98j\n'})
        other = self.serve('n98j', '--hand', 'bench_tiny')   # the base follows to t2 before its directory is made
        self.assertEqual(other['outcome'], 'ok', json.dumps(other, indent=1))
        self.assertEqual(self.base_state()['tip'], t2)
        one = self.serve('n98i', '--measure', 'bench_tiny')
        self.assertEqual(one['outcome'], 'ok', json.dumps(one, indent=1))
        side = self.side_a(one)
        print('build_seat_test: 98i: side A from a base past the package\'s tip %s units %s s' % (
            side.get('units'), side.get('seconds')))
        self.assertEqual(one['composition']['tip'], t1)
        made = [m for m in one.get('directories_made', []) if m['dir'] == self.home('n98i', kind='tip')]
        self.assertEqual([(m['from'], m['from_tip']) for m in made], [(os.path.join(self.builds, 'base'), t2)])
        self.assertEqual(json.loads(read(os.path.join(self.home('n98i', kind='tip'), 'state.json')))['tip'], t1)
        self.assertGreater(side['units'], 0, side)   # the units of lib/value.h laid back at t1
        self.assertEqual(read(os.path.join(self.copy('n98i', kind='tip'), 'lib', 'value.h')),
                         git(self.repo, 'show', t1 + ':lib/value.h') + '\n')
        self.assertIn('ns=%d ' % (v1 * 100), self.ran(one, 'A_bench_tiny'))
        self.assertIn('ns=%d ' % (v1 * 100), self.ran(one, 'B_bench_tiny'))
        two = self.serve('n98i', '--measure', 'bench_tiny')
        self.assertEqual(two['outcome'], 'ok', json.dumps(two, indent=1))
        again = self.side_a(two)
        print('build_seat_test: 98i: side A again %s units, kept %s' % (again.get('units'), again.get('kept')))
        self.assertEqual((again['units'], again.get('kept')), (0, ['bench_tiny']), again)
        self.assertIn('ns=%d ' % (v1 * 100), self.ran(two, 'A_bench_tiny'))
        self.assertEqual(self.build_step(two)['units'], 0)

    def big_tip(self):
        """The tip with BIG files under data/big/ (once): a tree whose removal takes long enough that a case can kill
        the runner inside it (DESIGN 1373, round 1)."""
        if not os.path.isdir(os.path.join(self.repo, 'data', 'big')):
            self.tip_commit({'data/big/f%05d.txt' % k: '%d\n' % k for k in range(BIG)}, 'a large tree (98j-98l)')

    def count(self, d):
        try:
            return len(os.listdir(d))
        except OSError:
            return None

    def kill_inside_removal(self, proc, home, sub):
        """The runner proc SIGKILLed while it removes home: once home is under the marked name of a removal begun
        (the tools of DESIGN 1373 round 1), or once fewer than BIG files are left in home/sub (a removal in place,
        the tools before). True when it was caught inside the removal."""
        marked = os.path.join(os.path.dirname(home), '.removing-' + os.path.basename(home))
        deadline = time.monotonic() + 300
        while proc.poll() is None and time.monotonic() < deadline:
            left = self.count(os.path.join(home, sub))
            if os.path.lexists(marked) or (left is not None and left < BIG):
                os.kill(proc.pid, signal.SIGKILL)
                proc.wait()
                return True
            time.sleep(0.001)
        if proc.poll() is None:
            proc.kill()
        proc.wait()
        return False

    def runner_popen(self, env=None):
        p = subprocess.Popen(self.runner_cmd(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             env=dict(os.environ, **(env or {})))
        self.bg.append(p)
        return p

    def test_98j_a_kept_tree_whose_removal_a_kill_cut_short(self):
        # (D1 of the review) a kept tree no kept program names any more is removed by keep(); a runner killed inside
        # that removal leaves, in the tools before, a half tree under its own name, which the next keep() takes as
        # whole and a later side A hands over. Measure with F1 (kept, tree x1), without it (x1 orphaned and removed:
        # the kill), with F1 (built and kept again), with F1 once more (handed over from the kept tree): its A-tree/
        # holds every file of the composition
        self.fresh_seat('98j')
        self.big_tip()
        self.package('n98jkept', {'benchmarks/bm.cpp': BM % ' extra=9'})
        one = self.serve('n98jkept', '--measure', 'bench_bm', '--measure-file', 'benchmarks/bm.cpp')
        self.assertEqual(one['outcome'], 'ok', json.dumps(one, indent=1))
        kept = os.path.join(self.home('n98jkept', kind='tip'), 'kept')
        trees = [e for e in os.listdir(kept) if e.startswith('tree-')]
        self.assertEqual(len(trees), 1, trees)
        rid = self.submit('n98jkept', '--measure', 'bench_bm')
        caught = self.kill_inside_removal(self.runner_popen(), os.path.join(self.builds, 'bp', 'kept', trees[0]),
                                          os.path.join('data', 'big'))
        self.assertTrue(caught, 'the runner ended before the removal of the orphaned kept tree was caught')
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.result(rid)['outcome'], 'failed')
        self.assertIn('.removing-%s removed' % trees[0], r.stderr)
        self.assertIn('its removal was left half done', r.stderr)
        self.assertFalse(os.path.lexists(os.path.join(kept, trees[0])))
        again = self.serve('n98jkept', '--measure', 'bench_bm', '--measure-file', 'benchmarks/bm.cpp')
        self.assertEqual(again['outcome'], 'ok', json.dumps(again, indent=1))
        last = self.serve('n98jkept', '--measure', 'bench_bm', '--measure-file', 'benchmarks/bm.cpp')
        self.assertEqual(last['outcome'], 'ok', json.dumps(last, indent=1))
        self.assertEqual(self.side_a(last)['kept'], ['bench_bm'])
        a_tree = os.path.join(last['handover']['dir'], 'A-tree')
        print('build_seat_test: 98j: the kept tree handed over holds %s of %d files' % (
            self.count(os.path.join(a_tree, 'data', 'big')), BIG))
        self.assertEqual(self.count(os.path.join(a_tree, 'data', 'big')), BIG)
        self.assertEqual(read(os.path.join(a_tree, 'benchmarks', 'bm.cpp')), BM % ' extra=9')
        self.assertTrue(os.path.isfile(os.path.join(a_tree, 'data', 'rel.txt')))
        self.assertIn('ns=', self.ran(last, 'A_bench_bm'))

    def test_98k_a_tip_and_an_old_directory_whose_removal_a_kill_cut_short(self):
        # (D1 of the review) a remake at an unmoved tip removes the package's, the tip and the old directories; a
        # runner killed inside the removal of the tip (then of the old) directory leaves, in the tools before, a half
        # directory under its own name, its state.json there or not as the listing's order falls, which the next
        # request reuses at the same tip. The next start finishes the removal and names it; the next request makes
        # the directory again, and what it hands over holds every file
        for kind, args, tree in (('tip', ('--measure', 'bench_tiny'), 'A-tree'),
                                 ('old', ('--old-code', 'tests_tiny'), 'old-tree')):
            name = 'n98k' + kind
            self.fresh_seat(name)
            self.big_tip()
            self.package(name, {'lib/c.cpp': 'int lib_c() { return 98; }\n', 'tests/%s.cpp' % name: O_TEST})
            self.assertEqual(self.serve(name, *args)['outcome'], 'ok')
            home = self.home(name, kind=kind)
            rid = self.submit(name, '--remake', '--target', 'sgcl', env=COORDINATOR)
            caught = self.kill_inside_removal(self.runner_popen(), home, os.path.join('tree', 'data', 'big'))
            self.assertTrue(caught, 'the runner ended before the removal of the %s directory was caught' % kind)
            r = self.run_runner()
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.result(rid)['outcome'], 'failed')
            self.assertIn('.removing-%s removed' % kind, r.stderr)
            self.assertFalse(os.path.lexists(home))
            res = self.serve(name, *args)
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
            self.assertIn(home, [m['dir'] for m in res.get('directories_made', [])])
            handed = os.path.join(res['handover']['dir'], tree)
            print('build_seat_test: 98k: the %s directory made again, its hand-over holds %s of %d files' % (
                kind, self.count(os.path.join(handed, 'data', 'big')), BIG))
            self.assertEqual(self.count(os.path.join(handed, 'data', 'big')), BIG)
            self.assertEqual(self.count(os.path.join(home, 'tree', 'data', 'big')), BIG)

    # --- DESIGN 1468: the author's four checks that start a compiler over the headers, the real tools ----------------

    def tip_file(self, path):
        return git(self.repo, 'show', 'conservative-stack:' + path) + '\n'

    def package_without(self, name, files, gone):
        """A package that also removes files of the tip (its second commit)."""
        self.package(name, files)
        git(self.wt(name), 'rm', '-q', '--', *gone)
        git(self.wt(name), 'commit', '-q', '-m', name + ' removes ' + ' '.join(gone))

    def client_says(self, rid):
        return subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', rid, '--wait', '5'],
                              capture_output=True, text=True)

    def test_98m_layout_asserts_and_the_lines_handed_over(self):
        # --check layout_asserts with the compiler and flags of the ctest layout_asserts_check, after the configure
        # alone: green on a package that leaves the layout alone; red on one that adds a field without its asserts, the
        # regenerated lines handed over as a patch, the directory's tree as laid and nothing left beside it; the patch
        # laid in the worktree, the next request green; a table naming a type no header defines stops the tool with
        # status 1 and no summary line: no verdict, not passed. The gate's --verify --checks takes none of them
        if not self.layout_ok:
            self.skipTest('the real layout_asserts.py wrote no asserts at the start: %s' % self.layout.stderr[-300:])
        self.fresh_seat('98m')
        s = self.tip_file('sgcl/tiny/s.h')
        self.package('lay1', {'sgcl/tiny.h': '#pragma once\n// lay1\n#include <sgcl/tiny/s.h>\n'})
        res = self.serve('lay1', '--check', 'layout_asserts')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        la = self.check(res, 'layout_asserts')
        self.assertEqual((la['exit'], la['read'], la['counts']['structs'], la['counts']['out_of_date']), (0, 1, 1, 0),
                         la)
        self.assertEqual(la['compiler_from'], 'ctest layout_asserts_check')
        self.assertTrue(self.build_step(res).get('configure_only'))
        self.assertNotIn('patch', la)
        r = self.verify(res['id'], 'lay1', '--checks')
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn('no step check rules_lint', r.stdout)
        wider = s.replace('    int b;\n', '    int b;\n    int c;\n')
        self.assertNotEqual(wider, s)
        self.package('lay2', {'sgcl/tiny/s.h': wider})
        res = self.serve('lay2', '--check', 'layout_asserts')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        la = self.check(res, 'layout_asserts')
        self.assertEqual((la['exit'], la['counts']['out_of_date'], la['stale']), (1, 1, ['sgcl/tiny/s.h']), la)
        self.assertNotIn('no_verdict', la)
        self.assertIn('OUT OF DATE sgcl/tiny/s.h:', la['failing'])
        patch = read(la['patch'])
        self.assertIn('-    static_assert(sizeof(sgcl::pair_s) == 8);', patch)
        self.assertIn('+    static_assert(sizeof(sgcl::pair_s) == 12);', patch)
        self.assertIn('+    static_assert(offsetof(sgcl::pair_s, c) == 8);', patch)
        self.assertEqual(os.path.dirname(la['patch']), res['handover']['dir'])
        self.assertEqual(self.copy_file('lay2', 'sgcl/tiny/s.h'), wider)
        self.assertEqual([d for d in os.listdir(self.builds) if d.startswith('seat-layout-')], [])
        out = self.client_says(res['id'])
        self.assertIn('lay them: git apply', out.stdout)
        wt = self.wt('lay2')
        r = subprocess.run(['git', '-C', wt, 'apply', la['patch']], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        res = self.serve('lay2', '--check', 'layout_asserts')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        la = self.check(res, 'layout_asserts')
        self.assertEqual((la['exit'], la['counts']['out_of_date']), (0, 0), la)
        self.assertEqual(self.files(res)['sgcl/tiny/s.h']['blob'], blob(read(os.path.join(wt, 'sgcl/tiny/s.h'))))
        self.package('lay3', {'tools/move_bodies.d/tiny.py': 'LAYOUT_STRUCTS = [("sgcl/tiny/s.h", "pair_s"), '
                                                              '("sgcl/tiny/s.h", "no_such_s")]\n'})
        res = self.serve('lay3', '--check', 'layout_asserts')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        la = self.check(res, 'layout_asserts')
        self.assertEqual((la['exit'], la['summary']), (1, None), la)
        self.assertEqual(la['no_verdict'], 'layout_asserts exited 1 without its summary line', la)
        self.assertNotIn('patch', la)
        out = self.client_says(res['id'])
        self.assertEqual(out.returncode, 1, out.stdout + out.stderr)
        self.assertIn('no verdict: layout_asserts exited 1 without its summary line', out.stdout)

    def gcc(self):
        named = os.environ.get('SGCL_GCC')
        if named:
            return shutil.which(named)
        return shutil.which('/opt/homebrew/bin/g++-16') or next(
            (shutil.which('g++-%d' % n) for n in range(20, 12, -1) if shutil.which('g++-%d' % n)), None)

    def test_98n_gcc_check_with_the_seats_memo(self):
        # --check gcc_check over every public header with the seat's memo: without GCC (a $SGCL_GCC that is not there)
        # the tool's status 77 is no verdict, not passed; with it a clean package green, its second request answered
        # by the memo for every header, a header with a warning a new finding, red, its line in the answer
        self.fresh_seat('98m')
        self.package('gc0', {'sgcl/tiny/g0.h': '#pragma once\ninline int g0() { return 0; }\n'})
        rid = self.submit('gc0', '--check', 'gcc_check')
        r = self.run_runner(env={'SGCL_GCC': os.path.join(self.tmp, 'no-such-g++')})
        self.assertEqual(r.returncode, 0, r.stderr)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        gc = self.check(res, 'gcc_check')
        self.assertEqual(gc['exit'], 77, gc)
        self.assertEqual(gc['no_verdict'], 'gcc_check exited 77 without its summary line', gc)
        if not self.gcc():
            self.skipTest('no GCC: the green and red cases of gcc_check need one')
        res = self.serve('gc0', '--check', 'gcc_check')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        gc = self.check(res, 'gcc_check')
        headers = gc['read']
        self.assertGreaterEqual(headers, 3, gc)   # sgcl/tiny.h, sgcl/tiny/s.h, sgcl/tiny/g0.h
        self.assertEqual((gc['exit'], gc['counts']['new'], gc['counts']['findings']), (0, 0, 0), gc)
        self.assertEqual(gc['memo_dir'], os.path.join(self.builds, 'memo', 'gcc_check'))
        self.assertEqual(gc['memo']['hits'] + gc['memo']['misses'], headers, gc)
        res = self.serve('gc0', '--check', 'gcc_check')
        gc = self.check(res, 'gcc_check')
        self.assertEqual((res['outcome'], gc['memo']['hits'], gc['memo']['misses']), ('ok', headers, 0), gc)
        self.package('gc1', {'sgcl/tiny/w.h': '#pragma once\ninline int w(int x) {\n    int unused = 0;\n'
                                              '    return x;\n}\n'})
        res = self.serve('gc1', '--check', 'gcc_check')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        gc = self.check(res, 'gcc_check')
        self.assertEqual((gc['exit'], gc['counts']['new']), (1, 1), gc)
        self.assertNotIn('no_verdict', gc)
        self.assertTrue(any(f.startswith('sgcl/tiny/w.h:3:') and f.endswith('[NEW]') for f in gc['failing']),
                        gc['failing'])

    def test_98o_header_budget_of_the_headers_a_change_reaches(self):
        # --check header_budget with the compiler of the ctest header_budget: a changed header and the header that
        # includes it read, their rows with the table's budget, green; a header past its row's lines red, its line in
        # the answer; a changed row reads its header alone; a change with no header nor table reads nothing; a line of
        # the table that is no row reads every checked header; a composition without the tool gives no verdict
        self.fresh_seat('98m')
        s = self.tip_file('sgcl/tiny/s.h')
        self.package('hb1', {'sgcl/tiny/s.h': s.replace('struct pair_s {', '// hb1\nstruct pair_s {')})
        res = self.serve('hb1', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertEqual(hb['headers_named'], ['sgcl/tiny.h', 'sgcl/tiny/s.h'], hb)
        rows = {r['header']: r for r in hb['rows']}
        self.assertEqual(sorted(rows), ['sgcl/tiny.h', 'sgcl/tiny/s.h'], hb)
        self.assertEqual(rows['sgcl/tiny/s.h']['budget_lines'], '400', hb)
        self.assertLess(rows['sgcl/tiny/s.h']['lines'], 400, hb)
        self.assertIsNotNone(rows['sgcl/tiny/s.h']['ms'], hb)
        self.assertEqual((hb['exit'], hb['read'], hb['counts']['failed']), (0, 2, 0), hb)
        self.assertEqual(hb['compiler_from'], 'ctest header_budget')
        self.assertEqual(hb['jobs'], '3', hb)   # the entry's -j, not the request's J
        self.assertIn('header_budget: 1 headers of sgcl/ changed or removed, 1 headers include them', hb['selection'])
        self.package('hb2', {'sgcl/tiny/s.h': s.replace('#pragma once\n', '#pragma once\n#include <vector>\n')})
        res = self.serve('hb2', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertEqual((hb['exit'], hb['counts']['failed']), (1, 1), hb)
        self.assertTrue({r['header']: r for r in hb['rows']}['sgcl/tiny/s.h']['fail'], hb)
        self.assertTrue(any('preprocessed lines, budget 400' in f for f in hb['failing']), hb['failing'])
        self.package('hb3', {'tools/header_budget.txt': 'check sgcl/**/*.h\nsgcl/tiny/s.h 3 -\n'})
        res = self.serve('hb3', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertEqual(hb['headers_named'], ['sgcl/tiny/s.h'], hb)
        self.assertIn('header_budget: 1 rows of the table changed: sgcl/tiny/s.h', hb['selection'])
        self.assertTrue(any('preprocessed lines, budget 3' in f for f in hb['failing']), hb['failing'])
        self.package('hb4', {'lib/shared.txt': 'S98o\n'})
        res = self.serve('hb4', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertEqual((hb['nothing_to_read'], hb['read'], hb['exit']), (True, 0, None), hb)
        out = self.client_says(res['id'])
        self.assertIn('[ok] check header_budget: nothing to read, no run, ', out.stdout)
        self.assertNotIn('exit None', out.stdout)
        self.package('hb5', {'tools/header_budget.txt': 'check sgcl/**/*.h\nflags -DTINY_FLAG\nsgcl/tiny/s.h 400 -\n'})
        res = self.serve('hb5', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertEqual((hb['headers_named'], hb['read']), (None, 3), hb)
        # the public header drops its include of a checked detail header: the header no public header reaches now is
        # read, and the tool's structure rule fails it, as the whole table does (review of round 0, D1)
        self.package('hb7', {'sgcl/tiny.h': '#pragma once\n#include <sgcl/tiny/s.h>\n'})
        res = self.serve('hb7', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertIn('sgcl/tiny/detail/k.h', hb['headers_named'], hb)
        self.assertIn('header_budget: 1 headers no public header reaches since the change: sgcl/tiny/detail/k.h',
                      hb['selection'])
        self.assertTrue(any('sgcl/tiny/detail/k.h: no public header includes it' in f for f in hb['failing']),
                        hb['failing'])
        self.package_without('hb6', {'lib/shared.txt': 'S98o6\n'}, ['tools/header_budget.py'])
        res = self.serve('hb6', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        hb = self.check(res, 'header_budget')
        self.assertEqual(hb['no_verdict'], 'the composition has no tools/header_budget.py', hb)
        # a row over its milliseconds alone (1 ms, which no parse meets) with its lines inside: the client shows the
        # failing row first and says it failed on time alone (review of round 0, M5)
        self.package('hb8', {'tools/header_budget.txt': 'check sgcl/**/*.h\nsgcl/tiny/s.h 400 1\n',
                             'sgcl/tiny/s.h': s.replace('struct pair_s {', '// hb8\nstruct pair_s {')})
        res = self.serve('hb8', '--check', 'header_budget')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        out = self.client_says(res['id'])
        rows = [l.strip() for l in out.stdout.splitlines() if l.strip().startswith('row ')]
        self.assertEqual(len(rows), 2, out.stdout)   # sgcl/tiny.h, read before sgcl/tiny/s.h, shown after it
        self.assertTrue(rows and rows[0].startswith('row sgcl/tiny/s.h: ') and
                        rows[0].endswith('(budget 1), FAIL on time alone'), out.stdout)

    def test_98p_inline_audit_of_the_changed_headers(self):
        # --check inline_audit over each changed header of sgcl/: a long body that is neither a template nor constexpr
        # named, green, its list handed over; a header under detail/ clang does not read alone read through its
        # module's umbrella; a public header clang does not read red; a tool that exits with a status it does not give
        # no verdict; a change with no header of sgcl/ reads nothing
        self.fresh_seat('98m')
        five = 'inline int five(int x) {\n    int y = x;\n    y += 1;\n    y *= 2;\n    return y;\n}\n'
        self.package('ia1', {'sgcl/tiny/i.h': '#pragma once\nnamespace sgcl::inline v1 {\n' + five +
                                              'inline int two() { return 2; }\n}\n'})
        res = self.serve('ia1', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        # one row: clang's dump gives two()'s body, all on one line, no line of its own, and the tool writes no row for
        # a body without its lines (inline_audit.py, its main)
        self.assertEqual((ia['exit'], ia['read'], ia['counts']), (0, 1, {'bodies': 1, 'long_bodies': 1,
                                                                         'coroutine_bodies': 0}), ia)
        self.assertEqual(ia['selection'], ['sgcl/tiny/i.h:3: five: a body of 6 lines, neither a template nor '
                                           'constexpr'], ia)
        self.assertTrue(os.path.isfile(os.path.join(ia['lists'], 'sgcl__tiny__i.h.tsv')), ia)
        self.package('ia2', {'sgcl/tiny/detail/x.h': '#pragma once\nnamespace sgcl::inline v1::detail {\n'
                                                     'inline int px(const pair_s& p) {\n    return p.a;\n}\n}\n',
                             'sgcl/tiny.h': '#pragma once\n#include <sgcl/tiny/s.h>\n#include <sgcl/tiny/detail/x.h>\n'})
        res = self.serve('ia2', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        self.assertEqual(ia['umbrellas'], {'sgcl/tiny.h': 'sgcl/tiny.h', 'sgcl/tiny/detail/x.h': 'sgcl/tiny.h'}, ia)
        self.assertEqual((ia['exit'], ia['counts']['bodies'], ia['counts']['long_bodies']), (0, 1, 0), ia)
        self.package('ia3', {'sgcl/tiny/bad.h': '#pragma once\ninline int bad() { return undeclared_name; }\n'})
        res = self.serve('ia3', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        self.assertEqual(ia['exit'], 1, ia)
        self.assertNotIn('no_verdict', ia)
        self.assertEqual(ia['failing'], ['sgcl/tiny/bad.h: clang reports an error reading it (sgcl/tiny/bad.h)'], ia)
        self.package('ia4', {'sgcl/tiny/i4.h': '#pragma once\n', 'tools/inline_audit.py': 'import sys\nsys.exit(3)\n'})
        res = self.serve('ia4', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        self.assertEqual((ia['exit'], ia['no_verdict']), (3, 'inline_audit exited with a status that is no list of '
                                                              'sgcl/tiny/i4.h'), ia)
        # a header under detail/ clang does not read alone, which its module's umbrella does not include: not read,
        # red, never read through that umbrella with 0 bodies (review of round 0, M1)
        self.package('ia6', {'sgcl/tiny/detail/y.h': '#pragma once\nnamespace sgcl::inline v1::detail {\n'
                                                     'inline int py(const pair_s& p) {\n    return p.b;\n}\n}\n'})
        res = self.serve('ia6', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        self.assertEqual((ia['exit'], ia['read'], ia['umbrellas']), (1, 0, {}), ia)
        self.assertEqual(ia['failing'], ['sgcl/tiny/detail/y.h: clang reports an error reading it '
                                         '(sgcl/tiny/detail/y.h); sgcl/tiny.h does not include it'], ia)
        # status 1 without the tool's line of clang's error (no clang++ to start, a traceback): no verdict, never a
        # finding of the header (review of round 0, M2)
        self.package('ia7', {'sgcl/tiny/i7.h': '#pragma once\n',
                             'tools/inline_audit.py': 'import sys\nsys.stderr.write("Traceback: no clang++\\n")\n'
                                                      'sys.exit(1)\n'})
        res = self.serve('ia7', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        self.assertEqual((ia['exit'], ia['no_verdict']), (1, 'inline_audit exited with a status that is no list of '
                                                              'sgcl/tiny/i7.h'), ia)
        self.assertIn('sgcl/tiny/i7.h: inline_audit exited 1 through sgcl/tiny/i7.h without its line of clang\'s error',
                      ia['failing'])
        self.assertFalse(any('clang reports an error reading it' in f for f in ia['failing']), ia)
        self.package('ia5', {'lib/shared.txt': 'S98p\n'})
        res = self.serve('ia5', '--check', 'inline_audit')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        ia = self.check(res, 'inline_audit')
        self.assertEqual((ia['nothing_to_read'], ia['exit']), (True, None), ia)

    # --- DESIGN 1524, 1525: single requests only. The base builds what the request that makes a directory names,
    # never all; a request for all split into the configurations of its build graph, one queued at a time among the
    # other packages' requests, the rest cancelled at the first that fails, the main configuration last; the decisions
    # log merged with the tip's; the rules lint in the gate's form. Each case in a seat of its own -----------------

    def variants(self, names, broken=(), gate=None):
        """The tiny project's build files with a build of the library per name (sgcl_<name> beside its
        sgcl_<name>_tables, as sgcl_add_library makes every build of sgcl, both outside all) and a program linking
        it (tests_<name>, in all): all reaches each variant only through its program. A variant in broken compiles a
        source that does not; gate (a variant, a file) makes that variant's build wait until the file exists."""
        text = self.tip_cmake()
        for n in names:
            text += ('add_library(sgcl_{n} STATIC EXCLUDE_FROM_ALL lib/a.cpp lib/b.cpp lib/c.cpp{bad})\n'
                     'target_include_directories(sgcl_{n} PUBLIC ${{CMAKE_SOURCE_DIR}})\n'
                     'target_compile_definitions(sgcl_{n} PRIVATE TINY_VARIANT_{n}=1)\n'
                     'add_library(sgcl_{n}_tables STATIC EXCLUDE_FROM_ALL lib/t.cpp)\n'
                     'add_executable(tests_{n} vtests/v.cpp)\n'
                     'target_link_libraries(tests_{n} sgcl_{n} sgcl_{n}_tables)\n').format(
                         n=n, bad=' lib/broken.cpp' if n in broken else '')
        if gate:
            n, flag = gate
            text += ('add_custom_command(OUTPUT ${{CMAKE_BINARY_DIR}}/gate_{n}.txt COMMAND sh '
                     '${{CMAKE_SOURCE_DIR}}/vtests/gate.sh {flag} ${{CMAKE_BINARY_DIR}}/gate_{n}.txt)\n'
                     'add_custom_target(gate_{n} DEPENDS ${{CMAKE_BINARY_DIR}}/gate_{n}.txt)\n'
                     'add_dependencies(sgcl_{n} gate_{n})\n').format(n=n, flag=flag)
        files = {'CMakeLists.txt': text,
                 'vtests/v.cpp': 'int lib_value();\nint main() { return lib_value() > 0 ? 0 : 1; }\n'}
        if broken:
            files['lib/broken.cpp'] = 'int broken( { return 0; }\n'
        if gate:
            files['vtests/gate.sh'] = 'while [ ! -f "$1" ]; do sleep 0.1; done\ntouch "$2"\n'
        return files

    def queued(self, kind):
        d = os.path.join(self.queue, kind)
        return sorted(n[:-5] for n in os.listdir(d) if n.endswith('.json') and not n.startswith('.')) \
            if os.path.isdir(d) else []

    def pieces_of(self, res):
        return [p['configuration'] for p in res.get('pieces', [])]

    def test_98q_all_split_into_its_configurations_the_main_one_last(self):
        # Points 1, 2, 3 and 6 of DESIGN 1525. A request for all with a program to hand over: the seat reads the
        # configurations from the build graph (two variants, then sgcl with every other program), queues them one
        # at a time as single requests, the programs with the main one, last; after it nothing of all is left. The
        # base builds the library and what the request named, never all, and keeps nothing of it for another
        # request: the next package's first request after the tip moved follows the library alone
        self.fresh_seat('98q')
        self.package('q1', self.variants(('v1', 'v2')))
        rid = self.submit('q1', '--target', 'all', '--hand', 'tests_tiny')
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.pieces_of(res), ['sgcl_v1', 'sgcl_v2', 'sgcl'])
        self.assertEqual((res['split']['built'], res['split']['cancelled'], res['split']['failed']),
                         (['sgcl_v1', 'sgcl_v2', 'sgcl'], [], None))
        split = self.steps(res, 'split')[0]
        self.assertEqual([(c['configuration'], c['main']) for c in split['configurations']],
                         [('sgcl_v1', False), ('sgcl_v2', False), ('sgcl', True)])
        done = self.steps(res, 'complete')
        self.assertEqual([(s['ok'], s['edges_left'], s['configuration']) for s in done], [(True, 0, 'sgcl')], done)
        self.assertIn('tests_tiny', res['handover']['programs'])
        # each piece a single request of one configuration, in done/ as it was queued
        reqs = [json.loads(read(os.path.join(self.queue, 'done', p['id'] + '.json'))) for p in res['pieces']]
        self.assertEqual(reqs[0]['targets'], ['sgcl_v1', 'sgcl_v1_tables', 'tests_v1'])
        self.assertEqual((reqs[0]['hand'], reqs[0]['runs'], reqs[1]['hand']), ([], [], []))
        self.assertEqual(reqs[2]['hand'], ['tests_tiny'])
        self.assertNotIn('all', [t for r in reqs for t in r['targets']])
        self.assertTrue({'sgcl', 'tests_tiny', 'bench_tiny'} <= set(reqs[2]['targets']), reqs[2])
        self.assertFalse({'tests_v1', 'tests_v2', 'sgcl_v1'} & set(reqs[2]['targets']), reqs[2])
        self.assertEqual([r['piece']['index'] for r in reqs], [0, 1, 2])
        self.assertEqual([r['piece']['last'] for r in reqs], [False, False, True])
        # a piece's own answer names the request it is a piece of, and the client says so
        first = self.result(res['pieces'][0]['id'])
        self.assertEqual((first['piece']['of'], first['piece']['configuration']), (rid, 'sgcl_v1'))
        out = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', res['pieces'][0]['id'],
                              '--wait', '5'], capture_output=True, text=True)
        self.assertIn('a piece of all: the configuration sgcl_v1, 1 of 3; its request %s' % rid, out.stdout)
        self.assertEqual(self.queued('incoming') + self.queued('split'), [])
        # point 1: what the base was asked and keeps
        follow = self.steps(res, 'follow')[0]
        self.assertNotIn('all', follow['asked'])
        cfg = self.base_state()['presets']['tiny']
        self.assertNotIn('all', cfg['targets'] + cfg.get('absent', []))
        self.tip_commit({'lib/shared.txt': 'S98q\n'}, 'the tip moves (98q)')
        self.package('q2', {'lib/s98q.txt': 'q2\n'})
        res2 = self.serve('q2', '--target', 'sgcl')
        self.assertEqual(res2['outcome'], 'ok', json.dumps(res2, indent=1))
        self.assertEqual(self.steps(res2, 'follow')[0]['asked'], ['sgcl'])
        self.assertEqual(self.base_state()['presets']['tiny']['targets'], ['sgcl'])
        # the tree gains a variant and loses one: the configurations follow the graph, all complete again
        files = self.variants(('v1', 'v3'))
        write(self.wt('q1'), files)
        git(self.wt('q1'), 'add', '--', *sorted(files))
        git(self.wt('q1'), 'commit', '-q', '-m', 'v2 out, v3 in')
        rid = self.submit('q1', '--target', 'all')
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.pieces_of(res), ['sgcl_v1', 'sgcl_v3', 'sgcl'])
        self.assertEqual([s['edges_left'] for s in self.steps(res, 'complete')], [0])
        # the client prints the configurations and each piece's line
        out = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--wait-id', rid, '--wait', '5'],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertIn('all in 3 configuration(s), the main one last: built sgcl_v1, sgcl_v3, sgcl', out.stdout)
        self.assertIn('[ok] sgcl: nothing of all left', out.stdout)

    def test_98r_another_packages_request_waits_for_one_piece_at_most(self):
        # Point 4: a request of another package that arrives while a piece of an all is served is served right after
        # that piece, before the next one; the all answers once, after its last piece
        self.fresh_seat('98r')
        flag = os.path.join(self.tmp, 'flag98r')
        self.package('r1', self.variants(('v1', 'v2'), gate=('v1', flag)))
        self.package('r2', {'lib/s98r.txt': 'r2\n'})
        p = self.start_runner()
        try:
            rid = self.submit('r1', '--target', 'all')

            def in_flight():
                try:
                    cur = json.loads(read(os.path.join(self.queue, 'split', rid + '.json')))['current']['id']
                except (OSError, ValueError, KeyError):
                    return None
                return cur if cur in self.queued('active') else None
            self.assertTrue(wait_until(lambda: in_flight() is not None, 300))
            first = in_flight()
            other = self.submit('r2', '--target', 'sgcl')
            write(self.tmp, {'flag98r': 'go\n'})
            self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results', rid + '.json')),
                                       600))
        finally:
            p.send_signal(signal.SIGTERM)
            p.wait()
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['pieces'][0]['id'], first)
        b = self.result(other)
        self.assertEqual(b['outcome'], 'ok', json.dumps(b, indent=1))
        p0, p1 = res['pieces'][0], res['pieces'][1]
        self.assertLessEqual(p0['finished'], b['started'])
        self.assertLessEqual(b['finished'], p1['started'])
        self.assertGreaterEqual(p1['queued'], b['started'] - 1)   # the next piece queued after the other arrived

    def test_98s_a_failing_configuration_cancels_the_rest(self):
        # Point 5: the second variant does not build: the all is answered at once, failed, naming the configuration
        # built, the one that failed with its failing lines, and the one cancelled (never queued); the package's
        # directory is sound for its next request
        self.fresh_seat('98s')
        self.package('s1', self.variants(('v1', 'v2'), broken=('v2',)))
        rid = self.submit('s1', '--target', 'all', '--hand', 'tests_tiny')
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        # the hand-over went with the main configuration, cancelled: the answer names it as not run (round 1, D7)
        self.assertEqual(res.get('not_run'), ['hand tests_tiny'], json.dumps(res, indent=1))
        self.assertEqual((res['split']['built'], res['split']['failed'], res['split']['cancelled']),
                         (['sgcl_v1'], 'sgcl_v2', ['sgcl']))
        self.assertEqual(self.pieces_of(res), ['sgcl_v1', 'sgcl_v2'])
        self.assertIn('the configuration sgcl_v2 failed', res['reason'])
        self.assertIn('cancelled: sgcl', res['reason'])
        bad = [s for s in res['steps'] if s.get('configuration') == 'sgcl_v2' and s['kind'] == 'build']
        self.assertTrue(bad and not bad[0]['ok'], res['steps'])
        self.assertTrue(any('broken.cpp' in f for f in bad[0]['failing']), bad[0])
        self.assertLess(res['finished'] - res['pieces'][1]['finished'], 10)
        self.assertEqual(self.queued('incoming') + self.queued('split'), [])
        self.assertEqual(len([n for n in self.queued('done') if n != rid]), 2)   # two pieces, nothing of sgcl
        nxt = self.serve('s1', '--target', 'sgcl', '--hand', 'tests_tiny')
        self.assertEqual(nxt['outcome'], 'ok', json.dumps(nxt, indent=1))

    def test_98t_the_decisions_log_merged_with_the_tips(self):
        # Point 7: the package appends its entry to DESIGN.md, the tip changes the file's head after the package's
        # base: the composition holds the three-way merge, the request goes on, and --verify takes it for the commit
        # merged onto the tip; a change of the same lines on both sides is refused as before, naming the conflict
        self.fresh_seat('98t')
        # a log of entries at the tip, so that a change at its head and one at its end lie apart
        head = ''.join('## %d. entry %d\n\ntext of %d\n\n' % (k, k, k) for k in range(1, 9))
        self.tip_commit({'DESIGN.md': head}, 'the log of 98t')
        mine = head + '## 9. entry of t1\n'
        self.package('t1', {'DESIGN.md': mine, 'lib/s98t.txt': 't1\n'})
        self.package('t2', {'DESIGN.md': 'THE HEAD OF t2\n' + head.split('\n', 1)[1]})
        tip = self.tip_commit({'DESIGN.md': 'the tip\'s head\n' + head.split('\n', 1)[1]}, 'the tip edits the log')
        res = self.serve('t1', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(res['composition']['tip'], tip)
        merged = 'the tip\'s head\n' + mine.split('\n', 1)[1]
        self.assertEqual(self.copy_file('t1', 'DESIGN.md'), merged)
        self.assertEqual(self.files(res)['DESIGN.md']['blob'], blob(merged))
        self.assertEqual([(m['path'], m['blob']) for m in res['merged']], [('DESIGN.md', blob(merged))])
        self.assertTrue(any('merged with the tip' in n for n in res['notes']), res['notes'])
        r = self.verify(res['id'], 't1', '--at-tip')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        res = self.serve('t2', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
        self.assertIn('DESIGN.md (merged with the tip\'s and refused: 1 conflicting hunk(s))', res['reason'])
        # round 1, D7: an all of a package that appends to the log, the tip having changed its head since: the one
        # answer carries "merged" and the note once, not once a piece
        log0 = read(os.path.join(self.repo, 'DESIGN.md'))   # as it is, its last blank line kept
        files = self.variants(('v1',))
        files['DESIGN.md'] = log0 + '## 10. entry of t3\n'
        self.package('t3', files)
        self.tip_commit({'DESIGN.md': 'the tip\'s second head\n' + log0.split('\n', 1)[1]},
                        'the tip edits the log again')
        rid = self.submit('t3', '--target', 'all')
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.pieces_of(res), ['sgcl_v1', 'sgcl'])
        merged = 'the tip\'s second head\n' + files['DESIGN.md'].split('\n', 1)[1]
        self.assertEqual([(m['path'], m['blob']) for m in res.get('merged', [])], [('DESIGN.md', blob(merged))],
                         json.dumps(res, indent=1))
        self.assertEqual(len([n for n in res.get('notes', []) if 'merged with the tip' in n]), 1, res.get('notes'))

    def test_98u_a_mark_with_no_finding_refused_as_the_gate_refuses_it(self):
        # Point 8: a mark whose line holds no finding passes a run of --changed (the form before) and is refused by
        # the gate's run over the whole tree, which the check now is: named, the package's file first
        self.fresh_seat('98u')
        self.package('u1', {'lib/c.cpp': 'int lib_c() { return 7; }  // rules-lint: ok its finding is gone\n'})
        res = self.serve('u1', '--check', 'rules_lint')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        rl = self.check(res, 'rules_lint')
        self.assertEqual([(r['kind'], r['file'], r['line'], r['in_change']) for r in rl['refused']],
                         [('mark', 'lib/c.cpp', 1, True)], rl)
        self.assertEqual((rl['refused_in_change'], rl['refused_elsewhere']), (1, 0))
        self.assertIn('lib/c.cpp:1: a rules-lint mark with no finding on its line (its finding is gone)',
                      rl['failing'][0])
        r = self.verify(res['id'], 'u1', '--checks')
        self.assertEqual(r.returncode, 1, r.stdout)
        # the mark over a finding passes
        write(self.wt('u1'), {'lib/c.cpp': '// rules-lint: ok a stub finding below\n'
                                           'int lib_c() { return 7; }  // LINT_FINDING\n'})
        res = self.serve('u1', '--check', 'rules_lint')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.check(res, 'rules_lint')['counts']['marked'], 1)

    def test_98v_a_split_all_withdrawn_or_dropped(self):
        # A request for all is withdrawn by withdrawing its waiting piece (the request itself is refused with its
        # state, naming the piece), and a drop of its package answers it at once; neither leaves a piece queued.
        # The client refuses the seat's own field "piece" in a --json file
        self.fresh_seat('98v')
        self.package('v1p', self.variants(('v1',)))
        path = os.path.join(self.tmp, 'req98v.json')
        with open(path, 'w') as f:
            json.dump({'piece': {'of': 'x', 'index': 0, 'count': 1, 'configuration': 'x', 'last': True}}, f)
        os.makedirs(os.path.join(self.queue, 'incoming'), exist_ok=True)
        r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--preset', 'tiny', '--target',
                            'sgcl', '--json', path, '--no-wait'], cwd=self.wt('v1p'), capture_output=True, text=True)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn('"piece", the seat\'s own field', r.stderr)
        for how in ('withdraw', 'drop'):
            hold = self.submit('coordinator', '--hold', '--cap', '300', '--branch', 'coordinator', env=COORDINATOR)
            rid = self.submit('v1p', '--target', 'all')
            p = self.start_runner()
            try:
                # the hold is served first and the all waits behind it; a second hold arrives, and after the release
                # the all is split and its first piece queued behind the second hold, where it waits
                self.assertTrue(wait_until(lambda: hold in self.queued('active'), 120))
                hold2 = self.submit('coordinator', '--hold', '--cap', '300', '--branch', 'coordinator',
                                    env=COORDINATOR)
                subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--release', hold],
                               capture_output=True, text=True, env=dict(os.environ, **COORDINATOR), check=True)
                self.assertTrue(wait_until(lambda: hold2 in self.queued('active'), 300))
                rec = json.loads(read(os.path.join(self.queue, 'split', rid + '.json')))
                piece = rec['current']['id']
                self.assertIn(piece, self.queued('incoming'))
                if how == 'withdraw':
                    r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--withdraw', rid],
                                       cwd=self.wt('v1p'), capture_output=True, text=True)
                    self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
                    self.assertIn('served in pieces', r.stderr)
                    self.assertIn(piece, r.stderr)
                    r = subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--withdraw', piece],
                                       cwd=self.wt('v1p'), capture_output=True, text=True)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                else:
                    drop = self.submit('v1p', '--drop', '--priority', env=COORDINATOR)
                subprocess.run([sys.executable, '-I', CLIENT, '--queue', self.queue, '--release', hold2],
                               capture_output=True, text=True, env=dict(os.environ, **COORDINATOR), check=True)
                self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results',
                                                                               rid + '.json')), 300))
                if how == 'drop':
                    self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results',
                                                                                   drop + '.json')), 300))
            finally:
                p.send_signal(signal.SIGTERM)
                p.wait()
            res = self.result(rid)
            self.assertEqual(res['outcome'], 'withdrawn', json.dumps(res, indent=1))
            # the first piece was queued behind the second hold and taken out while it waited: nothing built, the
            # main configuration cancelled
            self.assertEqual((res['split']['built'], res['split']['failed'], res['split']['cancelled']),
                             ([], 'sgcl_v1', ['sgcl']))
            self.assertEqual([p['outcome'] for p in res['pieces']], ['withdrawn'])
            self.assertEqual(self.queued('incoming') + self.queued('split'), [])
            if how == 'drop':
                self.assertEqual(self.result(drop)['outcome'], 'ok')

    def test_98w_a_priority_all_brings_its_split_alone_forward(self):
        # Round 1, D1: an all asked with --priority; no piece carries the priority, so a request of another package
        # that arrives while the first piece is served is served right after it, before the next piece
        self.fresh_seat('98w')
        flag = os.path.join(self.tmp, 'flag98w')
        self.package('w1', self.variants(('v1', 'v2'), gate=('v1', flag)))
        self.package('w2', {'lib/s98w.txt': 'w2\n'})
        p = self.start_runner()
        try:
            rid = self.submit('w1', '--target', 'all', '--priority', env=COORDINATOR)

            def in_flight():
                try:
                    cur = json.loads(read(os.path.join(self.queue, 'split', rid + '.json')))['current']['id']
                except (OSError, ValueError, KeyError):
                    return None
                return cur if cur in self.queued('active') else None
            self.assertTrue(wait_until(lambda: in_flight() is not None, 300))
            other = self.submit('w2', '--target', 'sgcl')
            write(self.tmp, {'flag98w': 'go\n'})
            self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results', rid + '.json')),
                                       600))
        finally:
            p.send_signal(signal.SIGTERM)
            p.wait()
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        b = self.result(other)
        self.assertEqual(b['outcome'], 'ok', json.dumps(b, indent=1))
        p0, p1 = res['pieces'][0], res['pieces'][1]
        self.assertLessEqual(p0['finished'], b['started'])
        self.assertLessEqual(b['finished'], p1['started'])
        pieces = [json.loads(read(os.path.join(self.queue, 'done', q['id'] + '.json'))) for q in res['pieces']]
        self.assertEqual([q.get('priority') for q in pieces], [None, None, None])

    def test_98x_the_base_follows_the_library_and_the_request_alone(self):
        # Round 1, D3 (point 1 of DESIGN 1525 on its own): a package's request for a test program makes the base
        # build it; after the tip moves, another package's first request for the library alone makes the base follow
        # the library alone and keep only it, never the program an earlier request named
        self.fresh_seat('98x')
        self.package('xa', {'lib/s98xa.txt': 'xa\n'})
        res = self.serve('xa', '--target', 'tests_tiny')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.tip_commit({'lib/shared.txt': 'S98x\n'}, 'the tip moves (98x)')
        self.package('xb', {'lib/s98xb.txt': 'xb\n'})
        res = self.serve('xb', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        follow = self.steps(res, 'follow')
        self.assertEqual(len(follow), 1, res['steps'])
        self.assertEqual(follow[0]['asked'], ['sgcl'], follow[0])
        self.assertEqual(self.base_state()['presets']['tiny']['targets'], ['sgcl'])

    def test_98y_a_piece_withdrawn_is_never_queued_again(self):
        # Round 1, D2: the client withdraws a waiting piece by renaming it into done/ and writes its answer after;
        # a runner's loop top between the two never queues the piece again, and answers it itself (and so its
        # request) once the file has stood there WITHDRAW_GRACE seconds with no answer of the client's
        self.fresh_seat('98y')
        seat = import_seat()
        for d in ('incoming', 'active', 'results', 'done', 'split', 'payload', 'logs'):
            os.makedirs(os.path.join(self.queue, d), exist_ok=True)
        now = time.time_ns()
        rid, pid = '%020d-y1-%d' % (now, os.getpid()), '%020d-y1-%d' % (now + 1000, os.getpid())
        req = {'id': rid, 'branch': 'y1', 'base': self.tip0, 'preset': 'tiny', 'targets': ['all'], 'hand': [],
               'runs': [], 'files': [], 'jobs': 4, 'version': 3}
        piece = dict(req, id=pid, targets=['sgcl_v1'], piece={'of': rid, 'index': 0, 'count': 2,
                                                              'configuration': 'sgcl_v1', 'last': False})
        record = {'id': rid, 'request': req, 'head': {'id': rid, 'branch': 'y1', 'preset': 'tiny', 'steps': []},
                  'configurations': [{'configuration': 'sgcl_v1', 'library': 'sgcl_v1', 'targets': ['sgcl_v1'],
                                      'main': False},
                                     {'configuration': 'sgcl', 'library': 'sgcl', 'targets': ['sgcl'], 'main': True}],
                  'pieces': [{'id': pid, 'configuration': 'sgcl_v1', 'index': 0, 'queued': time.time()}],
                  'current': piece}
        write(self.queue, {'split/%s.json' % rid: json.dumps(record), 'done/%s.json' % pid: json.dumps(piece)})
        r = self.run_runner()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.queued('incoming') + self.queued('active'), [])
        self.assertEqual(self.queued('results'), [])
        self.assertEqual(self.queued('split'), [rid])
        # the client died between its two steps: past the grace the seat answers the piece, then the request
        old = time.time() - getattr(seat, 'WITHDRAW_GRACE', 60) - 5
        os.utime(os.path.join(self.queue, 'done', pid + '.json'), (old, old))
        for _ in range(2):
            self.assertEqual(self.run_runner().returncode, 0)
        self.assertEqual(self.result(pid)['outcome'], 'withdrawn')
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'withdrawn', json.dumps(res, indent=1))
        self.assertEqual((res['split']['built'], res['split']['failed'], res['split']['cancelled']),
                         ([], 'sgcl_v1', ['sgcl']))
        self.assertEqual(self.queued('incoming') + self.queued('split'), [])

    def test_98z_a_request_of_the_same_package_between_pieces_named(self):
        # Round 1, D4: while the first piece of an all is served, the package asks again with a changed source; that
        # request lays its composition between the pieces, the next piece lays the all's back, and the objects of
        # the first piece are older than their sources: the step "nothing of all left" fails, and the answer names
        # the request that changed the directory, never an output the configurations missed
        self.fresh_seat('98z')
        flag = os.path.join(self.tmp, 'flag98z')
        self.package('z1', self.variants(('v1', 'v2'), gate=('v1', flag)))
        p = self.start_runner()
        try:
            rid = self.submit('z1', '--target', 'all')

            def in_flight():
                try:
                    cur = json.loads(read(os.path.join(self.queue, 'split', rid + '.json')))['current']['id']
                except (OSError, ValueError, KeyError):
                    return None
                return cur if cur in self.queued('active') else None
            self.assertTrue(wait_until(lambda: in_flight() is not None, 300))
            write(self.wt('z1'), {'lib/a.cpp': read(os.path.join(self.wt('z1'), 'lib/a.cpp')) + '// z1 again\n'})
            other = self.submit('z1', '--target', 'sgcl')
            write(self.tmp, {'flag98z': 'go\n'})
            self.assertTrue(wait_until(lambda: os.path.exists(os.path.join(self.queue, 'results', rid + '.json')),
                                       600))
        finally:
            p.send_signal(signal.SIGTERM)
            p.wait()
        self.assertEqual(self.result(other)['outcome'], 'ok')
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        self.assertIn('the package\'s directory changed under the split', res['reason'])
        self.assertIn('%s (another composition of the package laid there)' % other, res['reason'])
        self.assertNotIn('missed', res['reason'])

    def test_98za_a_graph_the_split_cannot_read_refused_a_custom_target_carried(self):
        # Round 1, D5 and D6: a tree whose all names no build of the library itself has no main configuration: the
        # split is refused with that reason, nothing queued; a custom target in all (one of its own commands, one
        # making a generated file) goes with the main configuration under its target's name
        self.fresh_seat('98za')
        text = self.tip_cmake()
        lone = text.replace('add_library(sgcl STATIC lib/a.cpp', 'add_library(sgcl STATIC EXCLUDE_FROM_ALL lib/a.cpp')
        self.assertNotEqual(lone, text)
        self.package('za1', {'CMakeLists.txt': lone})
        res = self.serve('za1', '--target', 'all')
        self.assertEqual(res['outcome'], 'failed', json.dumps(res, indent=1))
        self.assertIn('was not split: no build of the library that all names itself', res['reason'])
        self.assertEqual(self.queued('incoming') + self.queued('split'), [])
        files = self.variants(('v1',))
        files['CMakeLists.txt'] += (
            'add_custom_target(own98za ALL COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/own98za.txt)\n'
            'add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/made98za.txt COMMAND ${CMAKE_COMMAND} -E touch '
            '${CMAKE_BINARY_DIR}/made98za.txt)\n'
            'add_custom_target(made98za ALL DEPENDS ${CMAKE_BINARY_DIR}/made98za.txt)\n')
        self.package('za2', files)
        rid = self.submit('za2', '--target', 'all')
        self.assertEqual(self.run_runner().returncode, 0)
        res = self.result(rid)
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(self.pieces_of(res), ['sgcl_v1', 'sgcl'])
        main = json.loads(read(os.path.join(self.queue, 'done', res['pieces'][-1]['id'] + '.json')))
        self.assertTrue({'own98za', 'made98za'} <= set(main['targets']), main['targets'])
        self.assertEqual([t for t in main['targets'] if '/' in t], [])
        self.assertEqual([s['edges_left'] for s in self.steps(res, 'complete')], [0])
        for name in ('own98za.txt', 'made98za.txt'):
            self.assertTrue(os.path.exists(os.path.join(self.bdir('za2'), name)), name)

    def test_98zb_the_mode_of_the_log_merged_as_git_merges_it(self):
        # Round 1, the sentence of RULES section 8 ("refused only on a conflict"): the mode of DESIGN.md merges as git
        # merges it; a mode changed on one side is taken, modes changed on both sides to different modes are a conflict
        self.fresh_seat('98zb')
        log1 = ''.join('## %d. entry %d\n\ntext of %d\n\n' % (k, k, k) for k in range(1, 9))
        self.tip_commit({'DESIGN.md': 'the log of 98zb\n' + log1}, 'the log of 98zb')
        log1 = read(os.path.join(self.repo, 'DESIGN.md'))   # as it is, its last blank line kept
        self.package('t4', {'DESIGN.md': log1 + '## 11. entry of t4\n'})
        os.chmod(os.path.join(self.wt('t4'), 'DESIGN.md'), 0o755)
        git(self.wt('t4'), 'commit', '-q', '-a', '-m', 't4 makes the log executable')
        self.tip_commit({'DESIGN.md': 'the tip\'s third head\n' + log1.split('\n', 1)[1]}, 'the tip edits the log (t4)')
        res = self.serve('t4', '--target', 'sgcl')
        self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        merged = 'the tip\'s third head\n' + (log1 + '## 11. entry of t4\n').split('\n', 1)[1]
        self.assertEqual([(m['path'], m['mode'], m['blob']) for m in res['merged']],
                         [('DESIGN.md', '100755', blob(merged))])
        self.assertTrue(os.access(os.path.join(self.copy('t4'), 'DESIGN.md'), os.X_OK))
        # modes changed on both sides to different modes (the package's executable, the tip's a link) are a
        # conflict, as git counts it: refused, named
        log2 = read(os.path.join(self.repo, 'DESIGN.md'))   # as it is, its last blank line kept
        self.package('t5', {'DESIGN.md': log2 + '## 12. entry of t5\n'})
        os.chmod(os.path.join(self.wt('t5'), 'DESIGN.md'), 0o755)
        git(self.wt('t5'), 'commit', '-q', '-a', '-m', 't5 makes the log executable')
        os.remove(os.path.join(self.repo, 'DESIGN.md'))
        os.symlink('CMakeLists.txt', os.path.join(self.repo, 'DESIGN.md'))
        git(self.repo, 'add', '--', 'DESIGN.md')
        git(self.repo, 'commit', '-q', '-m', 'the tip makes the log a link')
        try:
            res = self.serve('t5', '--target', 'sgcl')
            self.assertEqual(res['outcome'], 'refused', json.dumps(res, indent=1))
            self.assertIn('its mode changed on both sides to different modes', res['reason'])
        finally:   # the log a file again at the tip, for the cases after this one
            os.remove(os.path.join(self.repo, 'DESIGN.md'))
            self.tip_commit({'DESIGN.md': log2}, 'the log a file again')

    def test_99_drop_every_package(self):
        # every package's drop removes what it owns: its directories and its hand-overs; nothing is left of any
        owners = set()
        for rid in os.listdir(os.path.join(self.queue, 'handover')):
            meta = os.path.join(self.queue, 'handover', rid, 'handover.json')
            if os.path.exists(meta):
                owners.add(json.loads(read(meta))['branch'])
        dirs = os.path.join(self.builds, 'dirs')
        owners |= set(os.listdir(dirs)) if os.path.isdir(dirs) else set()
        for branch in sorted(owners):
            res = self.serve(branch, '--drop', cwd=self.repo) if branch == 'conservative-stack' else \
                self.serve(branch, '--drop')
            self.assertEqual(res['outcome'], 'ok', json.dumps(res, indent=1))
        self.assertEqual(os.listdir(dirs) if os.path.isdir(dirs) else [], [])
        self.assertEqual(self.held()['directories'], [])
        copies = [l for l in git(self.repo, 'worktree', 'list', '--porcelain').splitlines()
                  if l.startswith('worktree ') and l[9:].startswith(os.path.realpath(self.builds))]
        self.assertEqual(copies, [])
        self.assertEqual(os.listdir(os.path.join(self.queue, 'payload')), [])


if __name__ == '__main__':
    if not shutil.which('cmake') or not shutil.which('ninja'):
        print('build_seat_test: no cmake or ninja, skipped')
        sys.exit(77)
    unittest.main(verbosity=2, failfast=False)
