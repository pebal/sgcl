#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The test of tools/run_blocks.py's choice of the library the programs link (DESIGN 570, 924).

A scratch tree holds a page with one program, which calls a function of the
library and prints what it returns, and its answer block, and two build
directories, each with a CMakeCache.txt and a libsgcl.a of its own (an archive
of one object compiled here, whose function answers the directory's name).
SGCL_BUILD_WRAPPER names a script that writes down the build command it is
given and runs nothing, so no library is built:

  1. without --build: the build command names <root>/build-docs, and the
     program prints build-docs, which the page does not show: one DIFFERS,
     exit status 1;
  2. --build other, relative to the current directory: the build command
     names the absolute other, and the program prints other: ok, bad 0, exit
     status 0;
  3. --build a directory with no CMakeCache.txt: refused with exit status 2,
     the directory named, nothing built.
  4. a page with no program (prose and a block without `int main(`), and a
     page whose one program --skip leaves out: nothing built, the run says
     so, exit status 0 (DESIGN 1149);
  5. a program that starts a child and then waits for ever, under --cap 2: a
     bad block named by its page, the line of its block and its number, exit
     status 1, the run ended in well under a minute, and the child it started
     gone (DESIGN 1149).
  6. a program that ends its lines in CRLF (as iCalendar's and vCard's
     to_string() do) against an output block of plain line ends: ok, bad 0,
     exit status 0, a CRLF being a line end; a lone carriage return, or a
     line the block lacks, still DIFFERS (package 1274).

  tests/tools/run_blocks_test.py

Exit status 0 when every check passes, 77 (a skip for ctest) when there is no
clang++ or ar to compile the scratch libraries with.
"""

import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
RUN_BLOCKS = os.path.join(TREE, 'tools', 'run_blocks.py')

NO_PROGRAM = '''# A page of prose

```cpp
struct a_fragment {};
```
'''

WAITS = '''# A page

```cpp
#include <cstdio>
#include <unistd.h>

int main() {
    if (fork() == 0) {
        std::FILE* f = std::fopen("child.pid", "w");
        std::fprintf(f, "%d\\n", int(getpid()));
        std::fclose(f);
        for (;;)
            pause();
    }
    while (access("child.pid", F_OK) != 0)
        usleep(1000);
    for (;;)
        pause();
}
```

Output:

```text
never
```
'''

CRLF = '''# A page

```cpp
#include <cstdio>

int main() {
    std::fputs("BEGIN:VTODO\\r\\nUID:1\\r\\nEND:VTODO\\r\\n", stdout);
}
```

Output:

```text
BEGIN:VTODO
UID:1
END:VTODO
```

```cpp
#include <cstdio>

int main() {
    std::fputs("BEGIN:VTODO\\rUID:1\\r\\n", stdout);
}
```

Output:

```text
BEGIN:VTODO
UID:1
```
'''

PAGE = '''# A page

```cpp
#include <cstdio>

extern "C" const char* run_blocks_test_library();

int main() {
    std::puts(run_blocks_test_library());
}
```

Output:

```text
other
```
'''

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print('FAIL: ' + what)


def library(build, name):
    """A build directory with a CMakeCache.txt and a libsgcl.a whose function answers `name`"""
    os.makedirs(build)
    with open(os.path.join(build, 'CMakeCache.txt'), 'w') as f:
        f.write('# a scratch build directory of run_blocks_test\n')
    src = os.path.join(build, 'lib.cpp')
    with open(src, 'w') as f:
        f.write('extern "C" const char* run_blocks_test_library() { return "%s"; }\n' % name)
    obj = os.path.join(build, 'lib.o')
    c = subprocess.run(['clang++', '-c', src, '-o', obj], capture_output=True, text=True)
    if c.returncode != 0:
        raise OSError('clang++: ' + c.stderr)
    c = subprocess.run(['ar', 'rcs', os.path.join(build, 'libsgcl.a'), obj], capture_output=True, text=True)
    if c.returncode != 0:
        raise OSError('ar: ' + c.stderr)


def main():
    if not shutil.which('clang++') or not shutil.which('ar'):
        print('SKIP: no clang++ or ar on the PATH')
        return 77
    scratch = tempfile.mkdtemp(prefix='sgcl-run-blocks-test-')
    try:
        root = os.path.join(os.path.realpath(scratch), 'tree')
        os.makedirs(root)
        page = os.path.join(root, 'page.md')
        with open(page, 'w') as f:
            f.write(PAGE)
        library(os.path.join(root, 'build-docs'), 'build-docs')
        library(os.path.join(root, 'other'), 'other')
        os.makedirs(os.path.join(root, 'unconfigured'))
        log = os.path.join(os.path.realpath(scratch), 'builds.txt')
        wrapper = os.path.join(os.path.realpath(scratch), 'wrapper.sh')
        with open(wrapper, 'w') as f:
            f.write('#!/bin/sh\necho "$@" >> "$RUN_BLOCKS_TEST_LOG"\n')
        env = dict(os.environ, SGCL_BUILD_WRAPPER='sh ' + wrapper, RUN_BLOCKS_TEST_LOG=log)

        def run(*extra, page='page.md'):
            if os.path.exists(log):
                os.remove(log)
            r = subprocess.run([sys.executable, '-I', RUN_BLOCKS, '--root', root, page] + list(extra),
                               cwd=root, env=env, capture_output=True, text=True, timeout=600)
            builds = open(log).read().strip().split('\n') if os.path.exists(log) else []
            return r.returncode, r.stdout + r.stderr, builds

        # 1. the default: build-docs of the root
        code, text, builds = run()
        want = 'cmake --build %s -j 4 --target sgcl sgcl_tables' % os.path.join(root, 'build-docs')
        check(builds == [want], '1. the build command names build-docs: %s' % builds)
        check(code == 1 and 'DIFFERS' in text and '--- program\nbuild-docs\n' in text and 'bad 1' in text,
              '1. the program linked build-docs\' library (exit %d)\n%s' % (code, text))
        print('1. no --build: %s, exit %d' % (builds, code))

        # 2. --build names the directory, relative to the current one
        code, text, builds = run('--build', 'other', '-j', '3')
        want = 'cmake --build %s -j 3 --target sgcl sgcl_tables' % os.path.join(root, 'other')
        check(builds == [want], '2. the build command names --build\'s directory: %s' % builds)
        check(code == 0 and 'page_0 ok' in text and 'bad 0' in text,
              '2. the program linked the library of --build (exit %d)\n%s' % (code, text))
        print('2. --build other: %s, exit %d' % (builds, code))

        # 3. a directory that was never configured is refused, not configured
        code, text, builds = run('--build', 'unconfigured')
        check(code == 2 and 'no CMakeCache.txt' in text and os.path.join(root, 'unconfigured') in text,
              '3. an unconfigured --build is refused with 2 (exit %d)\n%s' % (code, text))
        check(builds == [] and os.listdir(os.path.join(root, 'unconfigured')) == [],
              '3. nothing is built or configured: %s' % builds)
        print('3. --build unconfigured: exit %d' % code)

        # 4. nothing to compile: nothing built
        with open(os.path.join(root, 'prose.md'), 'w') as f:
            f.write(NO_PROGRAM)
        code, text, builds = run(page='prose.md')
        check(code == 0 and builds == [] and 'the library is not built' in text and 'bad 0' in text,
              '4. a page with no program builds nothing (exit %d, builds %s)\n%s' % (code, builds, text))
        code, text, builds = run('--skip', '0')
        check(code == 0 and builds == [] and 'the library is not built' in text and 'page_0 skipped' in text,
              '4. a page whose one program is skipped builds nothing (exit %d, builds %s)\n%s' % (code, builds, text))
        print('4. nothing to compile: builds %s, exit %d' % (builds, code))

        # 5. a program that waits for ever, and its child, under --cap 2
        with open(os.path.join(root, 'waits.md'), 'w') as f:
            f.write(WAITS)
        started = time.time()
        code, text, builds = run('--build', 'other', '--cap', '2', page='waits.md')
        took = time.time() - started
        check(code == 1 and 'waits.md:3: program 0 (waits_0) TIMEOUT' in text and 'bad 1' in text,
              '5. the program is a bad block named by page, line and number (exit %d)\n%s' % (code, text))
        # what the kill reaches, said as it is: the program's group (fix round 1, D5)
        check('killed with every process of its group' in text, '5. the line says the group is killed\n%s' % text)
        check(took < 60, '5. the run ended within a minute: %.1f s' % took)
        pid_file = os.path.join(root, 'child.pid')
        gone = False
        if os.path.exists(pid_file):
            pid = int(open(pid_file).read())
            for _ in range(100):   # a killed child is reaped by its new parent
                try:
                    os.kill(pid, 0)
                except ProcessLookupError:
                    gone = True
                    break
                time.sleep(0.05)
            if not gone:
                os.kill(pid, signal.SIGKILL)
        check(gone, '5. the child the program started is gone (pid file %s)' % os.path.exists(pid_file))
        print('5. --cap 2: exit %d, %.1f s, the child gone %s' % (code, took, gone))

        # 6. CRLF line ends against plain ones: equal; a lone CR is not a line end
        with open(os.path.join(root, 'crlf.md'), 'w') as f:
            f.write(CRLF)
        code, text, builds = run('--build', 'other', page='crlf.md')
        check('crlf_0 ok' in text, '6. a program printing CRLF lines matches a block of plain lines\n%s' % text)
        check('crlf_1 DIFFERS' in text and 'bad 1' in text and code == 1,
              '6. a lone carriage return still differs (exit %d)\n%s' % (code, text))
        print('6. CRLF: exit %d' % code)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    if failures:
        print('%d check(s) failed' % len(failures))
        return 1
    print('all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
