#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_shared_ptr.py (DESIGN 666, 680, 695).

A scratch tree of sgcl/, src/, tests/ and benchmarks/ (RULES section 1,
DESIGN 680 with its addendum 2) whose files each hold the forms the tool must
report or must pass over, every line of a finding marked at its end with
`// FINDING` (the marks are comments, which the tool does not read but for
its own `// std-shared:` mark, whose reason ends at the next `//`):

  sgcl/core/tracked_ptr.h, sgcl/core/box_ptr.h   to_shared's std::shared_ptr: allowed, no finding
  sgcl/a.h        std::shared_ptr, std::weak_ptr, std::make_shared, ::std::shared_ptr,
                  std :: allocate_shared, std::enable_shared_from_this, a using-declaration:
                  each a finding; sgcl's own weak_ptr<T> and to_shared(): none
  sgcl/marked.h   a std-shared mark in the library: not honoured (the use and the mark findings)
  src/b.cpp       make_shared and shared_ptr after `using namespace std`: findings;
                  x.shared_ptr, p->make_shared, T::make_shared, is_shared_ptr: none
  src/c.mm        an Objective-C++ file: read
  src/quiet.cpp   the names in comments, strings, raw strings and character literals: none
  sgcl/notes.txt  not a source file: not read
  tests/x.cpp     std::allocate_shared, std::enable_shared_from_this in a test, unmarked: findings
  tests/core/tracked_ptr.cpp   to_shared's own tests: marked uses, two on one line, and a
                  bare make_shared, all passed; no longer a file exception
  tests/marks.cpp  a mark without a reason, a mark on a line with no use, a mark in a
                  string literal and one in a block comment (no mark): findings
  benchmarks/b.cpp  a shared_ptr baseline and a weak_ptr in a benchmark: not read, no finding
  benchmarks/run.sh  a script: not read

then the run over the whole scratch tree (status 1, exactly the marked
lines), a run over one clean file, a marked test and an allowed header
(status 0), over benchmarks/ alone (status 2: never a pass that read
nothing), a missing path and a tree with no sgcl/, src/ or tests/ (status 2).
The tool over the library itself is the ctest lint_shared_ptr.

  tests/tools/lint_shared_ptr_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

FILES = {
    "sgcl/core/tracked_ptr.h": """#pragma once
#include <memory>
namespace sgcl {
    template<class T> struct tracked_ptr {
        std::shared_ptr<T> to_shared() const;
    };
}
""",
    "sgcl/core/box_ptr.h": """#pragma once
#include <memory>
namespace sgcl {
    template<class T> struct box_ptr {
        std::shared_ptr<T> to_shared() const { return std::make_shared<T>(); }
    };
}
""",
    "sgcl/a.h": """#pragma once
#include <memory>
namespace sgcl {
    struct A {
        std::shared_ptr<int> p;   // FINDING
        std::weak_ptr<int> w;   // FINDING
        ::std::shared_ptr<const int> q;   // FINDING
        weak_ptr<int> own;
        tracked_ptr<int> t;
    };
    inline auto make() { return std::make_shared<int>(1); }   // FINDING
    inline auto alloc() { return std :: allocate_shared<int>(std::allocator<int>()); }   // FINDING
    struct B : std::enable_shared_from_this<B> {};   // FINDING
    using std::shared_ptr;   // FINDING
    inline auto shared(const tracked_ptr<int>& p) { return p.to_shared(); }
}
""",
    "src/b.cpp": """#include <memory>
using namespace std;
namespace {
    auto x = make_shared<int>(2);   // FINDING
    shared_ptr<int> y;   // FINDING
    struct S { int shared_ptr = 0; int make_shared = 0; } s;
    int a = s.shared_ptr;
    S* ps = &s;
    int b = ps->make_shared;
    struct T { static int make_shared(); };
    int c = T::make_shared();
    template<class> struct is_shared_ptr {};
    is_shared_ptr<int> d;
}
""",
    "src/c.mm": """#include <memory>
static std::shared_ptr<int> objc;   // FINDING
""",
    "src/quiet.cpp": """// std::shared_ptr<int> in a comment
/* std::make_shared<int>() in a block comment,
   std::weak_ptr<int> on its second line */
const char* s = "std::shared_ptr<int>";
const char* r = R"x(std::make_shared<int>() "quoted" )x";
const char c = 'x';
int n = 1'000'000;
""",
    "sgcl/notes.txt": "std::shared_ptr<int> in a file that is not source\n",
    "sgcl/marked.h": """#pragma once
#include <memory>
inline std::shared_ptr<int> lib;   // std-shared: no mark is honoured in the library   // FINDING
""",
    "tests/x.cpp": """#include <memory>
static auto made = std::allocate_shared<int>(std::allocator<int>(), 3);   // FINDING
struct E : std::enable_shared_from_this<E> {};   // FINDING
""",
    "tests/core/tracked_ptr.cpp": """#include <memory>
using namespace std;
static std::shared_ptr<int> to_shared_tested;   // std-shared: to_shared's result held as std holds it
static std::shared_ptr<int> a, b = std::make_shared<int>(1);   //std-shared:two uses on one line, one mark
static auto c = make_shared<int>(2);   // std-shared: the bare form passed by the mark too
""",
    "tests/marks.cpp": """#include <memory>
static std::shared_ptr<int> no_reason;   // std-shared:   // FINDING
static int no_use = 0;   // std-shared: nothing on this line to excuse   // FINDING
static std::shared_ptr<int> in_string; static const char* s = "// std-shared: in a string";   // FINDING
static std::shared_ptr<int> in_block; /* // std-shared: in a block comment */   // FINDING
""",
    "benchmarks/b.cpp": """#include <memory>
static std::shared_ptr<int> baseline;
static auto w = std::weak_ptr<int>(baseline);
""",
    "benchmarks/run.sh": "echo '| sgcl | std::shared_ptr |'\n",
}


def write_tree(d):
    for rel, text in FILES.items():
        p = os.path.join(d, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)


def expected_findings():
    out = set()
    for rel, text in FILES.items():
        for k, line in enumerate(text.split("\n"), 1):
            if "// FINDING" in line:
                out.add("%s:%d" % (rel, k))
    return out


def run(tool, *args):
    r = subprocess.run([sys.executable, "-I", tool] + list(args), capture_output=True, text=True, timeout=600)
    return r.returncode, r.stdout, r.stderr


def findings_of(stdout):
    return {m.group(1) for m in re.finditer(r"^(\S+:\d+): error:", stdout, re.M)}


def main(argv):
    tool = os.path.join(TREE, "tools", "lint_shared_ptr.py")
    keep = None
    i = 0
    while i < len(argv):
        if argv[i] == "--tool":
            tool = os.path.abspath(argv[i + 1])
            i += 2
        elif argv[i] == "--keep":
            keep = os.path.abspath(argv[i + 1])
            i += 2
        else:
            print(__doc__)
            return 2
    d = keep or tempfile.mkdtemp(prefix="lint_shared_ptr_test_")
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail and not ok else ""))
        if not ok:
            failures.append(name)

    try:
        write_tree(d)
        status, out, err = run(tool, "--root", d)
        want = expected_findings()
        got = findings_of(out)
        check("tree", status == 1 and got == want,
              "status %d, missed %s, extra %s" % (status, sorted(want - got), sorted(got - want)))
        status, out, err = run(tool, "--root", d, "src/quiet.cpp")
        check("clean_file", status == 0 and not findings_of(out), "status %d: %s" % (status, out.strip()))
        status, out, err = run(tool, "--root", d, "tests/core/tracked_ptr.cpp")
        check("marked_test", status == 0 and not findings_of(out), "status %d: %s" % (status, out.strip()))
        status, out, err = run(tool, "--root", d, "benchmarks")
        check("benchmarks_skipped", status == 2 and not findings_of(out), "status %d: %s" % (status, out.strip()))
        status, out, err = run(tool, "--root", d, "benchmarks/b.cpp", "src/quiet.cpp")
        check("benchmark_file_skipped", status == 0 and not findings_of(out), "status %d: %s" % (status, out.strip()))
        for sub in ("sgcl", "src"):   # no tests/: the tree is not whole
            os.makedirs(os.path.join(d, "partial", sub), exist_ok=True)
            with open(os.path.join(d, "partial", sub, "a.h"), "w") as f:
                f.write("#pragma once\n")
        status, out, err = run(tool, "--root", os.path.join(d, "partial"))
        check("partial_tree", status == 2, "status %d" % status)
        status, out, err = run(tool, "--root", d, "sgcl/core/box_ptr.h")
        check("allowed_file", status == 0 and not findings_of(out), "status %d: %s" % (status, out.strip()))
        status, out, err = run(tool, "--root", d, "src/none.cpp")
        check("missing_path", status == 2, "status %d" % status)
        empty = os.path.join(d, "empty")
        os.makedirs(empty, exist_ok=True)
        status, out, err = run(tool, "--root", empty)
        check("no_tree", status == 2, "status %d" % status)
    finally:
        if not keep:
            shutil.rmtree(d, ignore_errors=True)
    print("%d case(s) failed" % len(failures) if failures else "all cases passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
