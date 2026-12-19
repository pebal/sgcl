#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/include_cleaner.py (DESIGN 1097).

A scratch tree of sgcl/ and src/ whose files hold every case the tool meets:
an include nothing uses (removed), a name reached only through another header
(its header added, in the block of the repository's includes where its name
falls), a standard header unused (removed) and one used but reached through a
library header (added, in a new block of standard includes), a platform header
nothing uses (left: the tool does not decide it), `// IWYU pragma: keep`, an
umbrella's `// IWYU pragma: export` and `// IWYU pragma: no_include` (all
honoured), two headers that include
each other (each analysed as a header, so that its #pragma once holds), a
file a generator writes whole (not read), an include used only
under `#ifndef NDEBUG` (the gate's configuration would remove it; --fix keeps
it with the mark naming the build with assertions), one only the build with
assertions wants (added with a keep mark), one only x86-64 wants (a note, not
added), a macro an #if tests (its header kept
where included, added where reached through another), a placement
new-expression (<new> kept where included, added where reached through
another), a unit of src/; then:

  check      --check: status 1, exactly the expected findings
  fix        --fix: the files byte for byte as WANT says, no other file changed
  again      --check after the fix: status 0, nothing found
  baseline   a fresh tree: --update-baseline, then --check: status 0, every
             finding baselined; a baseline row of a fixed finding fails nothing
  broken     a header that does not compile alone: status 1 and its error line
  changed    --changed BASE over a git tree of the files (package 1149): nothing
             changed reads nothing (status 0); a header changed after the
             commit, a unit changed in a commit and an untracked header: those
             and the files including the header directly are read, and their
             findings alone are reported; --build reads the flags from a build
             directory's CMakeCache.txt; a BASE that is no commit, a PATH beside
             --changed, a directory without a cache and --update-baseline with
             --changed: status 2; a .inc changed alone: its unit is read; a
             header deleted and one renamed: their includers are read and
             fail (fix round 1)
  memo       --memo (DESIGN 1341) over a chain f.h -> a.h -> b.h, f.h naming a
             type of b.h, and a unit including f.h: an empty and a full memo
             give the run without it (status, findings), the full one
             analysing nothing; b.h then
             takes the type from a new c.h: --changed reads b.h, c.h and their
             direct includers, never f.h, and so keeps no finding of f.h, while
             the memo analyses f.h again and finds what the run without it
             finds (add c.h); altered entries: --memo-verify drops the memo,
             status 2; --memo beside --fix and --memo-verify without --memo:
             status 2
  bad calls  a tree without sgcl/, an unknown option, no mode, no such path,
             a path outside the tree, -j not a number of at least 1:
             status 2; a clang-include-cleaner that does not exist: status 77

  tests/tools/include_cleaner_test.py [--tool PATH] [--keep DIR]

Skipped (status 77) without clang-include-cleaner (/opt/homebrew/opt/llvm/bin
or $SGCL_INCLUDE_CLEANER). The exit status is 0 when every case passes."""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
CLEANER = os.environ.get("SGCL_INCLUDE_CLEANER", "/opt/homebrew/opt/llvm/bin/clang-include-cleaner")

FILES = {
    "sgcl/a/x.h": "#pragma once\n\n#define SGCL_TEST_X 1\n\nstruct X {};\n",
    "sgcl/a/y.h": "#pragma once\n\n#include <sgcl/a/x.h>\n\nstruct Y { X x; };\n",
    "sgcl/a/z.h": "#pragma once\n\n#include <cstdint>\n\nstruct Z { std::uint32_t n; };\n",
    # an umbrella: its include is an export, never removed
    "sgcl/a.h": "#pragma once\n\n#include <sgcl/a/y.h>   // IWYU pragma: export (the umbrella)\n",
    # x.h unused, <string> unused, <unistd.h> unused but a platform header
    "sgcl/b/unused.h": (
        "#pragma once\n"
        "\n"
        "#include <sgcl/a/x.h>\n"
        "#include <sgcl/a/y.h>   // Y\n"
        "\n"
        "#include <string>\n"
        "#include <unistd.h>\n"
        "\n"
        "inline Y make_y() { return {}; }\n"),
    # X used, reached through y.h: x.h added before y.h; uint32_t through z.h: <cstdint> in a new block
    "sgcl/b/transitive.h": (
        "#pragma once\n"
        "\n"
        "#include <sgcl/a/y.h>\n"
        "#include <sgcl/a/z.h>\n"
        "\n"
        "inline X from(const Y& y, const Z&) { return y.x; }\n"
        "inline std::uint32_t count(const Z& z) { return z.n; }\n"),
    # a no_include pragma honoured: std::uint32_t reached through z.h, <cstdint> never added (without the line,
    # the finding transitive.h has)
    "sgcl/b/noinc.h": ("#pragma once\n\n#include <sgcl/a/z.h>\n"
                       "// IWYU pragma: no_include <cstdint> (the test: a header of the file gives it)\n\n"
                       "inline std::uint32_t n2(const Z& z) { return z.n; }\n"),
    # a keep pragma honoured
    "sgcl/b/keep.h": "#pragma once\n\n#include <sgcl/a/x.h>   // IWYU pragma: keep (the Windows branch)\n",
    # used under #ifndef NDEBUG alone: the gate removes it, --fix keeps it with its reason
    "sgcl/b/debug.h": (
        "#pragma once\n"
        "\n"
        "#include <sgcl/a/x.h>   // X\n"
        "\n"
        "#ifndef NDEBUG\n"
        "inline X checked() { return {}; }\n"
        "#endif\n"),
    # X used under #ifndef NDEBUG alone, reached through y.h: the build with assertions wants x.h, --fix adds it
    # with a keep mark (the gate's configuration alone would remove it again)
    "sgcl/b/branch.h": ("#pragma once\n\n#include <sgcl/a/y.h>\n\ninline Y y0() { return {}; }\n"
                        "#ifndef NDEBUG\ninline X x0() { return {}; }\n#endif\n"),
    # X used in an x86-64 branch alone: x86-64 wants x.h, --fix lists it as a note and adds nothing
    "sgcl/b/x86.h": ("#pragma once\n\n#include <sgcl/a/y.h>\n\ninline Y y2() { return {}; }\n"
                     "#if defined(__x86_64__)\ninline X x2() { return {}; }\n#endif\n"),
    # a macro an #if tests is a use of the header that defines it: kept where included, added where reached
    # through another header (clang-include-cleaner alone would remove the first and not add the second)
    "sgcl/b/macro.h": "#pragma once\n\n#include <sgcl/a/x.h>\n\n#if defined(SGCL_TEST_X)\nstruct F {};\n#endif\n",
    "sgcl/b/macro2.h": ("#pragma once\n\n#include <sgcl/a/y.h>\n\ninline Y y1() { return {}; }\n"
                        "#ifdef SGCL_TEST_X\nstruct G {};\n#endif\n"),
    # an include cycle: each header analysed alone as a header, its #pragma once holding (no redefinition)
    # (in a unit of its own, -x c++, p.h would be read twice: q.h's include of it would define P before p.h does);
    # q.h's include, at its end, is one nothing uses
    "sgcl/c/p.h": "#pragma once\n\n#include <sgcl/c/q.h>\n\nstruct P { Q q; };\n",
    "sgcl/c/q.h": "#pragma once\n\nstruct Q { int n; };\n\n#include <sgcl/c/p.h>\n",
    # a file a generator writes whole: not read (an include nothing uses stays)
    "sgcl/g/tables.h": ("#pragma once\n// The tables. Generated by tools/x_tables.py: do not edit.\n\n"
                        "#include <sgcl/a/x.h>\n\ninline constexpr int T[] = {1, 2};\n"),
    # a placement new-expression is a use of <new>, which clang-include-cleaner does not count: <new> kept where
    # included (pnew.h; clang-include-cleaner alone would remove it), added where reached through another header
    # (pnew2.h, through n.h, which uses <new> itself: std::launder)
    "sgcl/a/n.h": ("#pragma once\n\n#include <new>\n\nstruct N { int n; };\n"
                   "inline N* at(void* p) { return std::launder(static_cast<N*>(p)); }\n"),
    "sgcl/b/pnew.h": ("#pragma once\n\n#include <new>\n\n"
                      "template<class T> inline T* make_at(void* p) { return ::new (p) T(); }\n"),
    "sgcl/b/pnew2.h": ("#pragma once\n\n#include <sgcl/a/n.h>\n\n"
                       "// a comment's new (p) and operator new(n) are no placement new\n"
                       "inline N* make_n(void* p) { return new (p) N{}; }\n"),
    # a unit of src/: x.h unused, transitive.h used
    "src/b/unit.cpp": (
        "#include <sgcl/b/transitive.h>\n"
        "\n"
        "#include <sgcl/a/x.h>\n"
        "#include <sgcl/a/y.h>\n"
        "#include <sgcl/a/z.h>\n"
        "\n"
        "std::uint32_t total(const Y& y, const Z& z) { return count(z) + (from(y, z), 0u); }\n"),
}

EXPECT = {
    ("sgcl/b/unused.h", 3, "remove", "sgcl/a/x.h"),
    ("sgcl/b/unused.h", 6, "remove", "string"),
    ("sgcl/b/transitive.h", 3, "add", "sgcl/a/x.h"),
    ("sgcl/b/transitive.h", 5, "add", "cstdint"),
    ("sgcl/b/debug.h", 3, "remove", "sgcl/a/x.h"),
    ("src/b/unit.cpp", 3, "remove", "sgcl/a/x.h"),
    ("src/b/unit.cpp", 6, "add", "cstdint"),
    ("sgcl/c/q.h", 5, "remove", "sgcl/c/p.h"),
    ("sgcl/b/macro2.h", 3, "add", "sgcl/a/x.h"),
    ("sgcl/b/pnew2.h", 4, "add", "new"),
}

WANT = {
    "sgcl/b/branch.h": ("#pragma once\n\n#include <sgcl/a/x.h>   // IWYU pragma: keep (needed by the build with assertions)\n"
                        "#include <sgcl/a/y.h>\n\ninline Y y0() { return {}; }\n"
                        "#ifndef NDEBUG\ninline X x0() { return {}; }\n#endif\n"),
    "sgcl/b/macro2.h": ("#pragma once\n\n#include <sgcl/a/x.h>\n#include <sgcl/a/y.h>\n\ninline Y y1() { return {}; }\n"
                        "#ifdef SGCL_TEST_X\nstruct G {};\n#endif\n"),
    "sgcl/c/q.h": "#pragma once\n\nstruct Q { int n; };\n",
    "sgcl/b/pnew2.h": ("#pragma once\n\n#include <sgcl/a/n.h>\n\n#include <new>\n\n"
                       "// a comment's new (p) and operator new(n) are no placement new\n"
                       "inline N* make_n(void* p) { return new (p) N{}; }\n"),
    "sgcl/b/unused.h": (
        "#pragma once\n"
        "\n"
        "#include <sgcl/a/y.h>   // Y\n"
        "\n"
        "#include <unistd.h>\n"
        "\n"
        "inline Y make_y() { return {}; }\n"),
    "sgcl/b/transitive.h": (
        "#pragma once\n"
        "\n"
        "#include <sgcl/a/x.h>\n"
        "#include <sgcl/a/y.h>\n"
        "#include <sgcl/a/z.h>\n"
        "\n"
        "#include <cstdint>\n"
        "\n"
        "inline X from(const Y& y, const Z&) { return y.x; }\n"
        "inline std::uint32_t count(const Z& z) { return z.n; }\n"),
    "sgcl/b/debug.h": (
        "#pragma once\n"
        "\n"
        "#include <sgcl/a/x.h>   // IWYU pragma: keep (needed by the build with assertions); X\n"
        "\n"
        "#ifndef NDEBUG\n"
        "inline X checked() { return {}; }\n"
        "#endif\n"),
    "src/b/unit.cpp": (
        "#include <sgcl/b/transitive.h>\n"
        "\n"
        "#include <sgcl/a/y.h>\n"
        "#include <sgcl/a/z.h>\n"
        "\n"
        "#include <cstdint>\n"
        "\n"
        "std::uint32_t total(const Y& y, const Z& z) { return count(z) + (from(y, z), 0u); }\n"),
}

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print("FAIL: " + what)


# the case "changed"'s second tree (fix round 1, D4): a .inc a unit includes, a header to delete and a header to
# rename, each with an includer of its own
CHANGED_MORE = {
    "src/d/table.inc": "1,\n2,\n3,\n",
    "src/d/tables.cpp": ("static const int table[] = {\n#include <src/d/table.inc>\n};\n\n"
                         "int first() { return table[0]; }\n"),
    "sgcl/d/gone.h": "#pragma once\n\nstruct Gone { int n; };\n",
    "sgcl/d/user.h": "#pragma once\n\n#include <sgcl/d/gone.h>\n\ninline int used(Gone g) { return g.n; }\n",
    "sgcl/d/old.h": "#pragma once\n\nstruct Old { int n; };\n",
    "sgcl/d/old_user.h": "#pragma once\n\n#include <sgcl/d/old.h>\n\ninline int used(Old o) { return o.n; }\n",
}


def make_tree(base, files):
    for rel, text in files.items():
        p = os.path.join(base, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(text)


def snapshot(base):
    out = {}
    for dp, _, fns in os.walk(base):
        for fn in fns:
            p = os.path.join(dp, fn)
            with open(p, encoding="utf-8", newline="") as f:
                out[os.path.relpath(p, base).replace(os.sep, "/")] = f.read()
    return out


def flags():
    try:
        sdk = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True, timeout=60).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        sdk = ""
    if sdk and os.path.isfile(os.path.join(sdk, "usr/include/c++/v1/__config")):
        return "-nostdinc++ -isystem %s/usr/include/c++/v1 -isysroot %s" % (sdk, sdk)
    return ""


def run(tool, root, *args):
    r = subprocess.run([sys.executable, "-I", tool, "--root", root, "--cxx-flags", flags(), "-j", "4"] + list(args),
                       capture_output=True, text=True, timeout=600)
    return r.returncode, r.stdout + r.stderr


def findings(out):
    got = set()
    for line in out.splitlines():
        parts = line.split(": ", 1)
        if len(parts) != 2 or ":" not in parts[0]:
            continue
        path, num = parts[0].rsplit(":", 1)
        words = parts[1].split(" ")
        if words[0] in ("remove", "add") and num.isdigit():
            got.add((path, int(num), words[0], words[1].strip("<>")))
    return got


def main(argv):
    tool = os.path.join(TREE, "tools", "include_cleaner.py")
    keep = None
    i = 0
    while i < len(argv):
        if argv[i] == "--tool" and i + 1 < len(argv):
            tool = os.path.abspath(argv[i + 1])
            i += 2
        elif argv[i] == "--keep" and i + 1 < len(argv):
            keep = os.path.abspath(argv[i + 1])
            i += 2
        else:
            print(__doc__.splitlines()[-3])
            return 2
    if not os.access(CLEANER, os.X_OK):
        print("include_cleaner_test: no clang-include-cleaner at %s: skipped" % CLEANER)
        return 77
    work = keep or tempfile.mkdtemp(prefix="include_cleaner_test.")
    try:
        # check
        root = os.path.join(work, "check")
        make_tree(root, FILES)
        status, out = run(tool, root, "--check")
        check(status == 1, "check: status %d, want 1\n%s" % (status, out))
        got = findings(out)
        check(got == EXPECT, "check: findings %s, missing %s" % (sorted(got - EXPECT), sorted(EXPECT - got)))
        check(snapshot(root) == FILES, "check: a file changed")

        # fix, then again
        status, out = run(tool, root, "--fix")
        check(status == 0, "fix: status %d, want 0\n%s" % (status, out))
        check("sgcl/b/x86.h: note: <sgcl/a/x.h> wanted by x86-64 alone: not added" in out,
              "fix: the note of x86.h\n%s" % out)
        after = snapshot(root)
        for rel, text in FILES.items():
            want = WANT.get(rel, text)
            check(after.get(rel) == want, "fix: %s is\n%s\nwant\n%s" % (rel, after.get(rel), want))
        check(set(after) == set(FILES), "fix: files %s" % sorted(set(after) ^ set(FILES)))
        status, out = run(tool, root, "--check")
        check(status == 0 and not findings(out), "again: status %d, findings %s" % (status, findings(out)))

        # baseline
        root = os.path.join(work, "baseline")
        make_tree(root, FILES)
        os.makedirs(os.path.join(root, "tools"))
        status, out = run(tool, root, "--update-baseline")
        check(status == 0, "baseline: --update-baseline status %d\n%s" % (status, out))
        with open(os.path.join(root, "tools", "include_cleaner_baseline.txt"), encoding="utf-8") as f:
            rows = [l for l in f.read().splitlines() if l and not l.startswith("#")]
        check(len(rows) == len(EXPECT), "baseline: %d rows, want %d" % (len(rows), len(EXPECT)))
        status, out = run(tool, root, "--check")
        check(status == 0 and "0 new, 10 baselined" in out, "baseline: check status %d\n%s" % (status, out))
        status, out = run(tool, root, "--update-baseline", "sgcl")
        check(status == 2, "baseline: --update-baseline with a path, status %d, want 2" % status)
        # a fixed finding's row fails nothing; a new finding fails the check
        with open(os.path.join(root, "sgcl/b/unused.h"), "w", encoding="utf-8") as f:
            f.write(WANT["sgcl/b/unused.h"])
        with open(os.path.join(root, "sgcl/b/keep.h"), "w", encoding="utf-8") as f:
            f.write("#pragma once\n\n#include <sgcl/a/x.h>\n")
        status, out = run(tool, root, "--check")
        check(status == 1 and findings(out) >= {("sgcl/b/keep.h", 3, "remove", "sgcl/a/x.h")},
              "baseline: a new finding, status %d\n%s" % (status, out))
        check("1 new, 8 baselined" in out, "baseline: counts\n%s" % out)

        # broken
        root = os.path.join(work, "broken")
        make_tree(root, dict(FILES, **{"sgcl/b/broken.h": "#pragma once\n#include <sgcl/a/missing.h>\n"}))
        status, out = run(tool, root, "--check", "sgcl/b/broken.h")
        check(status == 1 and "sgcl/b/broken.h:0: error: does not compile alone" in out,
              "broken: status %d\n%s" % (status, out))

        # changed (package 1149): a git tree of FILES, committed; one header changed after the commit, a unit
        # changed and committed, a new untracked header: --changed reads those, the files including the changed
        # header directly and nothing else, the findings EXPECT holds for them
        root = os.path.join(work, "changed")
        make_tree(root, FILES)
        def git(*args):
            return subprocess.run(["git", "-C", root, "-c", "user.name=test", "-c", "user.email=test@invalid"] +
                                  list(args), capture_output=True, text=True, timeout=60)
        git("init", "-q")
        git("add", "-A")
        git("commit", "-q", "-m", "base")
        base = git("rev-parse", "HEAD").stdout.strip()
        status, out = run(tool, root, "--check", "--changed", base)
        check(status == 0 and "nothing to read" in out and not findings(out), "changed: nothing changed, status %d\n%s"
              % (status, out))
        with open(os.path.join(root, "src/b/unit.cpp"), "a", encoding="utf-8") as f:
            f.write("// changed\n")
        git("commit", "-q", "-am", "a unit")
        with open(os.path.join(root, "sgcl/a/x.h"), "a", encoding="utf-8") as f:
            f.write("// changed, not committed\n")
        with open(os.path.join(root, "sgcl/b/fresh.h"), "w", encoding="utf-8") as f:
            f.write("#pragma once\n\n#include <sgcl/a/z.h>\n")
        # the files including x.h directly, but the generated one, which the tool never reads
        includers = {rel for rel, text in FILES.items() if "#include <sgcl/a/x.h>" in text and rel != "sgcl/g/tables.h"}
        read = {"src/b/unit.cpp", "sgcl/a/x.h", "sgcl/b/fresh.h"} | includers
        want = {x for x in EXPECT if x[0] in read} | {("sgcl/b/fresh.h", 3, "remove", "sgcl/a/z.h")}
        status, out = run(tool, root, "--check", "--changed", base)
        check(status == 1 and findings(out) == want, "changed: status %d, findings %s, missing %s\n%s"
              % (status, sorted(findings(out) - want), sorted(want - findings(out)), out))
        check("3 files of the change, %d that include one of them directly" % len(includers - {"src/b/unit.cpp"}) in out,
              "changed: the counts\n%s" % out)
        check("include_cleaner: %d files," % len(read) in out, "changed: %d files read\n%s" % (len(read), out))
        # --build: the flags of a build directory's cache, as CMakeLists.txt forms them
        cache = os.path.join(work, "build")
        os.makedirs(cache)
        sdk_flags = flags()
        sysroot = sdk_flags.split("-isysroot ")[-1] if "-isysroot " in sdk_flags else ""
        with open(os.path.join(cache, "CMakeCache.txt"), "w", encoding="utf-8") as f:
            f.write("CMAKE_CXX_FLAGS:STRING=%s\nCMAKE_OSX_SYSROOT:PATH=%s\n"
                    % (sdk_flags.split(" -isysroot ")[0] if sysroot else sdk_flags, sysroot))
        r = subprocess.run([sys.executable, "-I", tool, "--root", root, "--build", cache, "-j", "4", "--check",
                            "--changed", base], capture_output=True, text=True, timeout=600)
        check(r.returncode == 1 and findings(r.stdout) == want, "changed: --build, status %d\n%s"
              % (r.returncode, r.stdout + r.stderr))
        # changed, fix round 1 (D4): the includers of every path the change names. A .inc the tool never reads, its
        # unit unchanged: the unit is read. A header deleted and one renamed away, their includers unchanged: read,
        # and neither compiles alone any more
        root = os.path.join(work, "changed_more")
        make_tree(root, dict(FILES, **CHANGED_MORE))
        git("init", "-q")
        git("add", "-A")
        git("commit", "-q", "-m", "base")
        base = git("rev-parse", "HEAD").stdout.strip()
        with open(os.path.join(root, "src/d/table.inc"), "a", encoding="utf-8") as f:
            f.write("4,\n")
        git("commit", "-q", "-am", "a table")
        status, out = run(tool, root, "--check", "--changed", base)
        check(status == 0 and not findings(out) and "0 files of the change, 1 that include one of them directly" in out
              and "include_cleaner: 1 files," in out, "changed: a .inc's unit read, status %d\n%s" % (status, out))
        git("rm", "-q", "sgcl/d/gone.h")
        git("mv", "sgcl/d/old.h", "sgcl/d/renamed.h")
        status, out = run(tool, root, "--check", "--changed", base)
        check(status == 1 and "sgcl/d/user.h:0: error: does not compile alone" in out and
              "sgcl/d/old_user.h:0: error: does not compile alone" in out and
              "1 files of the change, 3 that include one of them directly" in out,
              "changed: the includers of a deleted and a renamed header, status %d\n%s" % (status, out))
        for args in (("--changed", "no-such-commit"), ("--changed", base, "sgcl"), ("--build", os.path.join(work, "none")),
                     ("--update-baseline", "--changed", base)):
            r = subprocess.run([sys.executable, "-I", tool, "--root", root, "-j", "4"] +
                               (["--check"] if "--update-baseline" not in args else []) + list(args),
                               capture_output=True, text=True, timeout=600)
            check(r.returncode == 2 and "Traceback" not in r.stderr, "changed: %s, status %d\n%s"
                  % (" ".join(args), r.returncode, r.stdout + r.stderr))

        # memo (DESIGN 1341): a change two includes deep, which --changed cannot follow
        root = os.path.join(work, "memo")
        make_tree(root, {
            "sgcl/m/b.h": "#pragma once\n\nstruct Deep { int n; };\n",
            "sgcl/m/a.h": "#pragma once\n\n#include <sgcl/m/b.h>\n\nstruct Mid { Deep d; };\n",
            "sgcl/m/f.h": "#pragma once\n\n#include <sgcl/m/a.h>\n\ninline int f(Mid m, Deep d) { return m.d.n + d.n; }\n",
            "src/m/unit.cpp": "#include <sgcl/m/f.h>\n\nint g() { return f(Mid{}, Deep{}); }\n",
        })
        memo = os.path.join(work, "memo-dir")
        def git(*args):
            return subprocess.run(["git", "-C", root, "-c", "user.name=test", "-c", "user.email=test@invalid"] +
                                  list(args), capture_output=True, text=True, timeout=60)
        git("init", "-q")
        git("add", "-A")
        git("commit", "-q", "-m", "base")
        base = git("rev-parse", "HEAD").stdout.strip()

        def counts(out):
            m = re.search(r"^include_cleaner: memo \S+: (\d+) hits, (\d+) misses, (\d+) not memoized, (\d+) stored",
                          out, re.M)
            return tuple(int(x) for x in m.groups()) if m else None

        plain = run(tool, root, "--check")
        empty_run = run(tool, root, "--check", "--memo", memo)
        full = run(tool, root, "--check", "--memo", memo)
        add_b = ("sgcl/m/f.h", 4, "add", "sgcl/m/b.h")  # the line below the last include
        check(plain[0] == 1 and add_b in findings(plain[1]), "memo: the run without it finds f.h's add of b.h, status %d\n%s"
              % (plain[0], plain[1]))
        for name, r in (("an empty", empty_run), ("the full", full)):
            check(r[0] == plain[0] and findings(r[1]) == findings(plain[1]),
                  "memo: %s memo gives the run without it, status %d\n%s" % (name, r[0], r[1]))
        ce, cf = counts(empty_run[1]), counts(full[1])
        check(ce and cf and ce[0] == 0 and ce[1] == ce[3] == 4 and cf == (4, 0, 0, 0),
              "memo: the empty memo analyses and stores the four files, the full one none: %s, %s" % (ce, cf))
        with open(os.path.join(root, "sgcl/m/c.h"), "w", encoding="utf-8") as f:
            f.write("#pragma once\n\nstruct Deep { int n; };\n")
        with open(os.path.join(root, "sgcl/m/b.h"), "w", encoding="utf-8") as f:
            f.write("#pragma once\n\n#include <sgcl/m/c.h>\n")
        plain = run(tool, root, "--check")
        after = run(tool, root, "--check", "--memo", memo)
        part = run(tool, root, "--check", "--changed", base)
        add_c = ("sgcl/m/f.h", 4, "add", "sgcl/m/c.h")
        check(add_c in findings(plain[1]) and after[0] == plain[0] and findings(after[1]) == findings(plain[1]),
              "memo: after the deep change the memo finds what the run without it finds, status %d\n%s\n----\n%s"
              % (after[0], after[1], plain[1]))
        check(not any(x[0] == "sgcl/m/f.h" for x in findings(part[1])),
              "memo: --changed does not read f.h, which includes neither changed file\n%s" % part[1])
        ca = counts(after[1])
        check(ca and ca[1] == 5 and ca[0] == 0, "memo: the unit, f.h, a.h, b.h and the new c.h analysed again: %s"
              % (ca,))
        altered = 0
        for dp, _, fns in os.walk(memo):
            for fn in fns:
                if fn.endswith(".memo"):
                    p = os.path.join(dp, fn)
                    with open(p, "rb") as f:
                        value = json.loads(zlib.decompress(f.read()))
                    value["message"] += "an altered entry"
                    with open(p, "wb") as f:
                        f.write(zlib.compress(json.dumps(value).encode()))
                    altered += 1
        status, out = run(tool, root, "--check", "--memo", memo, "--memo-verify", "100")
        left = sum(1 for dp, _, fns in os.walk(memo) for fn in fns if fn.endswith(".memo"))
        check(altered and status == 2 and "differ from the memo" in out and left == 0,
              "memo: --memo-verify drops the altered memo, status %d, %d left\n%s" % (status, left, out))
        for args in (("--fix", "--memo", memo), ("--check", "--memo-verify", "2"),
                     ("--check", "--memo", memo, "--memo-verify", "-1")):
            status, out = run(tool, root, *args)
            check(status == 2 and "Traceback" not in out, "memo: %s, status %d\n%s" % (" ".join(args), status, out))

        # bad calls
        empty = os.path.join(work, "empty")
        os.makedirs(empty)
        status, _ = run(tool, empty, "--check")
        check(status == 2, "bad calls: a tree without sgcl/, status %d" % status)
        status, _ = run(tool, os.path.join(work, "check"), "--check", "--nothing")
        check(status == 2, "bad calls: an unknown option, status %d" % status)
        status, _ = run(tool, os.path.join(work, "check"))
        check(status == 2, "bad calls: no mode, status %d" % status)
        status, _ = run(tool, os.path.join(work, "check"), "--check", "sgcl/none.h")
        check(status == 2, "bad calls: no such path, status %d" % status)
        status, out = run(tool, os.path.join(work, "check"), "--check", "/etc/hosts")
        check(status == 2 and "lies outside the tree" in out, "bad calls: a path outside the tree, status %d\n%s"
              % (status, out))
        for j in ("abc", "0", "-3"):
            status, out = run(tool, os.path.join(work, "check"), "--check", "-j", j)
            check(status == 2 and "Traceback" not in out, "bad calls: -j %s, status %d\n%s" % (j, status, out))
        status, _ = run(tool, os.path.join(work, "check"), "--check", "--cleaner", os.path.join(work, "none"))
        check(status == 77, "bad calls: no clang-include-cleaner, status %d" % status)
    finally:
        if keep is None:
            shutil.rmtree(work, ignore_errors=True)
    print("include_cleaner_test: %s" % ("%d failures" % len(failures) if failures else "all cases passed"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
