#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/generators_check.py (DESIGN 917).

A scratch git repository holding the tree's tools/ (every source file, so that
the listings of the check are whole) and the outputs of two generators of the
table that need nothing but Python, tools/plist_oracle.py
(tests/encoding/plist_tests.h) and tools/ed448_table.py
(src/crypto/detail/ed448_table.inc and ed448_odd.inc), copied from this tree,
and sgcl/math/detail/ziggurat.h, the orphan of the list until DESIGN 1181 and an
output of tools/gen_ziggurat.py since. Each case changes the scratch tree
and runs the check with --only plist_oracle,ed448_table:

  clean            the outputs as committed: status 0, both reproduced
  drift            a line of plist_tests.h changed and committed: status 1, the
                   entry DIFF and the line in the diff
  unlisted tool    tools/new_oracle.py, untracked: status 1, "not listed"
  generated file   tests/x_tests.h saying tools/plist_oracle.py generated it
                   (do not edit): status 1, "no entry writes it"
  extra write      ed448_table.py also writing src/crypto/detail/extra.inc:
                   status 1, "which no output of the entry names"
  failing run      plist_oracle.py ending with status 3: status 1, ERROR and
                   "failed (status 3)"
  not in the tree  ed448_odd.inc removed from the tree: status 1, the file
                   named as written by the run and not in the tree
  deleted tool     tools/plist_oracle.py deleted, its entry and plist_tests.h
                   left: status 1, the entry an ERROR and the tool "listed but
                   not in the tree" (never a skip)
  orphaned file    tools/plist_oracle.py and its entry deleted, plist_tests.h
                   left (--only ed448_table): status 1, the file "says
                   tools/plist_oracle.py generated it, and no entry writes it"
  not written      tools/html_entities.py, which writes its files itself,
                   made a script that writes nothing (--only html_entities):
                   status 1, "did not write src/txt/detail/html_entities.h"
  known drift      the drift of plist_tests.h with the pair in the copy's
                   KNOWN_DRIFT: status 0, "known plist_oracle"; the pair listed
                   and the file as committed: status 0 and the note that it
                   reproduces now; a pair naming no output: a listing error
  sanitizer        --lib a library whose build directory's CMakeCache.txt
                   names SGCL_SANITIZER (address,undefined; thread, the cache
                   a directory above the library), --cxx a stand-in compiler
                   that fails (--only ini_oracle): status 1, the command line
                   of the failed run carries -fsanitize= of the build (and for
                   the address sanitizer the real stack for locals); a cache
                   naming no sanitizer and a library without a cache: no
                   -fsanitize on the line; the sanitizer in --cxx-flags
                   (-fsanitize=undefined -fno-sanitize-recover=undefined, with
                   --only ini_oracle,time_parse_oracle): on the library's
                   driver's line, not on the oracle's, the other flags on both
  oracle python    (DESIGN 1140) ini_oracle and toml_oracle, whose oracle is
                   the Python library of the version their committed header
                   names, run with a stand-in compiler whose programs print
                   nothing and stand-in interpreters on the PATH that answer a
                   version and note their calls: with python3.<minor> of the
                   header's version and a python3 of another version, the
                   oracles run under python3.<minor> (the run's DIFF, the
                   stand-in writing nothing); with only a python3 of the
                   header's minor version, under python3; with only a
                   python3 of another version, both entries skipped, "needs
                   python3.<minor> on the PATH", status 0
  oracle versions  tools/toml_oracle.py and tools/ini_oracle.py under every
                   python3.10 to python3.16 on the PATH: written under the
                   versions their text names (3.11-3.14, 3.12-3.15), refused
                   with "is not the oracle", status 1 and nothing on stdout,
                   under another; with none of those names on the PATH, a
                   note saying so (the condition stated, no failure). The
                   sanitizer cases run under a stand-in python<minor> as well,
                   so that they pass on a machine without python3.14
  listed twice     tools/table_split.py, a module of NOT_GENERATORS, also
                   named among the tools of plist_oracle's entry: status 1,
                   "tools/table_split.py: listed in NOT_GENERATORS and table"
                   (DESIGN 1181: a module the generators import is named
                   once, in NOT_GENERATORS)
  unicode python   (DESIGN 1181) a scratch entry of unicode=True added to the
                   copy's table, its tool tools/unicode_scratch.py, run with
                   stand-in interpreters that answer a unicodedata version:
                   with a python3 of another Unicode and a python3.<minor> of
                   the tree's (tools/unicode_version.py), the entry runs under
                   python3.<minor> (DIFF, the stand-in writing nothing) and the
                   other is never called; with only the other, the entry is
                   skipped, "needs a python3 on the PATH whose unicodedata is
                   Unicode <version>", status 0, nothing called
  unicode refusal  tools/unicode_version.py's mismatch() both ways; every
                   python3.10 to python3.16 on the PATH whose unicodedata is of
                   another version runs tools/unicode_tables.py --core in a
                   scratch directory: status 1, the refusal naming both
                   versions, nothing written (no download, no table); with no
                   such interpreter, a note saying so
  icu              (package 1663) a scratch entry of icu= whose committed
                   output names ICU 77, under a stand-in opt directory of
                   kegs answering a version by unicode/uvernum.h: without
                   icu4c@77 (icu4c and icu4c@78 there), skipped, "needs
                   <opt>/icu4c@77/include/unicode/uvernum.h of ICU 77",
                   status 0; an icu4c@77 answering 78, skipped; one answering
                   77, the entry runs with {icu} that keg's prefix and
                   reproduces; an output naming no ICU, skipped
  whatwg           (package 1663) a .ucd/whatwg/ holding no single byte index:
                   encoding_single_byte_oracle skipped, "needs
                   <tree>/.ucd/whatwg/index-ibm866.txt" (where go and
                   golang.org/x/text are on the machine), status 0
  calls            --list (status 0, the entries, the skipped and the other
                   tools), --only of an unknown entry, -j 0 and a root that is
                   no git tree (status 2)

  tests/tools/generators_check_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
SOURCES = (".py", ".go", ".c", ".cpp", ".m", ".swift", ".java", ".ts", ".sh")
OUTPUTS = ["tests/encoding/plist_tests.h", "src/crypto/detail/ed448_table.inc", "src/crypto/detail/ed448_odd.inc",
           "sgcl/math/detail/ziggurat.h", "tests/encoding/ini_tests.h", "tests/encoding/toml_tests.h"]
ONLY = ["--only", "plist_oracle,ed448_table"]


def git(d, *args):
    subprocess.run(["git", "-C", d] + list(args), check=True, capture_output=True)


def make_tree(base, name, tool, known=None, extra=None, edit=None):
    d = os.path.join(base, name)
    os.makedirs(os.path.join(d, "tools"))
    for f in sorted(os.listdir(os.path.join(TREE, "tools"))):
        if f.endswith(SOURCES) and os.path.isfile(os.path.join(TREE, "tools", f)):
            shutil.copy2(os.path.join(TREE, "tools", f), os.path.join(d, "tools", f))
    text = open(tool, encoding="utf-8").read()
    if known:
        text = text.replace("KNOWN_DRIFT = {\n", "KNOWN_DRIFT = {\n    %r: \"a known drift of the test\",\n" % (known,), 1)
    if extra:
        text = text.replace("GENERATORS = [\n", "GENERATORS = [\n" + extra, 1)
    if edit:
        assert edit[0] in text, edit[0]
        text = text.replace(edit[0], edit[1], 1)
    open(os.path.join(d, "tools", "generators_check.py"), "w", encoding="utf-8").write(text)
    for f in OUTPUTS:
        os.makedirs(os.path.dirname(os.path.join(d, f)), exist_ok=True)
        shutil.copy2(os.path.join(TREE, f), os.path.join(d, f))
    git(d, "init", "-q")
    git(d, "add", ".")
    git(d, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "scratch")
    return d


def commit(d):
    git(d, "add", "-A")
    git(d, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "change")


def run(tool, root, *args, env=None):
    p = subprocess.run([sys.executable, "-I", tool, "--root", root] + list(args), capture_output=True, text=True, env=env)
    return p.returncode, p.stdout + p.stderr


def header_python(name):
    """The Python version the tree's committed header names ("3.14")."""
    import re
    text = open(os.path.join(TREE, name), encoding="utf-8").read(4096)
    return re.search(r"\(Python ([0-9.]+) ", text).group(1)


def main(argv):
    tool = os.path.join(TREE, "tools", "generators_check.py")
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
            print(__doc__)
            return 2
    base = keep or tempfile.mkdtemp(prefix="generators_check_test-")
    os.makedirs(base, exist_ok=True)
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail[-1500:]) if detail and not ok else ""))
        if not ok:
            failures.append(name)

    try:
        d = make_tree(base, "clean", tool)
        st, out = run(tool, d, *ONLY)
        check("clean", st == 0 and "2 reproduced" in out and "0 listing errors" in out, out)

        d = make_tree(base, "drift", tool)
        p = os.path.join(d, "tests/encoding/plist_tests.h")
        lines = open(p, encoding="utf-8").read().split("\n")
        k = next(i for i, l in enumerate(lines) if l.startswith("    {"))
        lines[k] = lines[k] + " // changed"
        open(p, "w", encoding="utf-8").write("\n".join(lines))
        commit(d)
        st, out = run(tool, d, *ONLY)
        check("drift", st == 1 and "DIFF  plist_oracle" in out and "// changed" in out and "ok    ed448_table" in out, out)

        d = make_tree(base, "unlisted", tool)
        open(os.path.join(d, "tools", "new_oracle.py"), "w").write("print('x')\n")
        st, out = run(tool, d, *ONLY)
        check("unlisted tool", st == 1 and "tools/new_oracle.py: not listed" in out, out)

        d = make_tree(base, "generated", tool)
        os.makedirs(os.path.join(d, "tests"), exist_ok=True)
        open(os.path.join(d, "tests", "x_tests.h"), "w").write("// Generated by tools/plist_oracle.py: do not edit.\n")
        commit(d)
        st, out = run(tool, d, *ONLY)
        check("generated file", st == 1 and "tests/x_tests.h: says tools/plist_oracle.py generated it" in out, out)

        d = make_tree(base, "extra", tool)
        with open(os.path.join(d, "tools", "ed448_table.py"), "a") as f:
            f.write("\nopen('src/crypto/detail/extra.inc', 'w').write('x')\n")
        commit(d)
        st, out = run(tool, d, *ONLY)
        check("extra write", st == 1 and "wrote src/crypto/detail/extra.inc, which no output of the entry names" in out, out)

        d = make_tree(base, "failing", tool)
        p = os.path.join(d, "tools", "plist_oracle.py")
        open(p, "w").write("import sys\nsys.exit(3)\n" + open(p).read())
        commit(d)
        st, out = run(tool, d, *ONLY)
        check("failing run", st == 1 and "ERROR plist_oracle" in out and "failed (status 3)" in out, out)

        d = make_tree(base, "missing", tool)
        os.unlink(os.path.join(d, "src/crypto/detail/ed448_odd.inc"))
        commit(d)
        st, out = run(tool, d, *ONLY)
        check("not in the tree", st == 1 and "src/crypto/detail/ed448_odd.inc: written by the run, not in the tree" in out, out)

        d = make_tree(base, "deleted", tool)
        os.unlink(os.path.join(d, "tools", "plist_oracle.py"))
        commit(d)
        st, out = run(tool, d, *ONLY)
        check("deleted tool", st == 1 and "ERROR plist_oracle: tools/plist_oracle.py not in the tree" in out
              and "tools/plist_oracle.py: listed but not in the tree" in out and "skip  plist_oracle" not in out, out)

        d = make_tree(base, "orphaned", tool)
        os.unlink(os.path.join(d, "tools", "plist_oracle.py"))
        own = os.path.join(d, "tools", "generators_check.py")
        text = open(own, encoding="utf-8").read()
        entry = ('    Gen("plist_oracle", ["plist_oracle.py"],\n'
                 '        ["python3 -I tools/plist_oracle.py > tests/encoding/plist_tests.h"],\n'
                 '        ["tests/encoding/plist_tests.h"]),\n')
        open(own, "w", encoding="utf-8").write(text.replace(entry, "", 1))
        commit(d)
        st, out = run(own, d, "--only", "ed448_table")
        check("orphaned file", entry in text and st == 1
              and "tests/encoding/plist_tests.h: says tools/plist_oracle.py generated it, and no entry writes it" in out, out)

        d = make_tree(base, "unwritten", tool)
        open(os.path.join(d, "tools", "html_entities.py"), "w").write("pass\n")
        commit(d)
        st, out = run(tool, d, "--only", "html_entities")
        check("not written", st == 1 and "did not write src/txt/detail/html_entities.h" in out, out)

        pair = ("plist_oracle", "tests/encoding/plist_tests.h")
        d = make_tree(base, "known", tool, pair)
        p = os.path.join(d, "tests/encoding/plist_tests.h")
        lines = open(p, encoding="utf-8").read().split("\n")
        k = next(i for i, l in enumerate(lines) if l.startswith("    {"))
        lines[k] = lines[k] + " // changed"
        open(p, "w", encoding="utf-8").write("\n".join(lines))
        commit(d)
        own = os.path.join(d, "tools", "generators_check.py")
        st, out = run(own, d, *ONLY)
        check("known drift", st == 0 and "known plist_oracle" in out and "a known drift of the test" in out
              and "// changed" not in out, out)
        d = make_tree(base, "known-fixed", tool, pair)
        st, out = run(os.path.join(d, "tools", "generators_check.py"), d, *ONLY)
        check("known drift reproduced", st == 0 and "ok    plist_oracle" in out
              and "note: tests/encoding/plist_tests.h reproduces now" in out, out)
        d = make_tree(base, "known-wrong", tool, ("plist_oracle", "tests/encoding/other.h"))
        st, out = run(os.path.join(d, "tools", "generators_check.py"), d, *ONLY)
        check("known drift of no output", st == 1 and "KNOWN_DRIFT names tests/encoding/other.h of plist_oracle" in out, out)

        # a build directory of the library, its cache naming the sanitizer
        # (or none), and a compiler that answers clang's --version and fails
        # every compile: the entry's failed line is the command it built
        cxx = os.path.join(base, "fake-cxx")
        open(cxx, "w").write('#!/bin/sh\nif [ "$1" = --version ]; then echo "clang version 0 (stand-in)"; exit 0; fi\n'
                             'echo "stand-in compiler: $*" >&2\nexit 1\n')
        os.chmod(cxx, 0o755)

        def library(name, sanitizer, sub=""):
            build = os.path.join(base, name)
            os.makedirs(os.path.join(build, sub), exist_ok=True)
            if sanitizer is not None:
                open(os.path.join(build, "CMakeCache.txt"), "w").write(
                    "# This is the CMakeCache file.\nCMAKE_BUILD_TYPE:STRING=Debug\n"
                    "SGCL_SANITIZER:STRING=%s\nSGCL_SHARED:BOOL=OFF\n" % sanitizer)
            lib = os.path.join(build, sub, "libsgcl.a")
            open(lib, "wb").close()
            return lib

        def ini_line(out):
            return next((l for l in out.splitlines() if "failed (status 1)" in l and "ini_written.cpp" in l), "")

        # the oracle's Python (DESIGN 1140): stand-in interpreters on a PATH of
        # their own; ini_oracle, which the sanitizer cases below use for the
        # stand-in compiler's line, runs only where python<minor> is found, so
        # they run under a stand-in of it too (never called: the compiler
        # fails first), on a machine without python3.14 as on this one
        made = header_python("tests/encoding/toml_tests.h")
        minor = ".".join(made.split(".")[:2])
        other = minor.split(".")[0] + "." + str(int(minor.split(".")[1]) + 1) + ".0"
        calls = os.path.join(base, "python-calls")
        quiet = os.path.join(base, "quiet-cxx")
        open(quiet, "w").write('#!/bin/sh\nout=\nwhile [ $# -gt 0 ]; do if [ "$1" = -o ]; then out=$2; fi; shift; done\n'
                               'printf \'#!/bin/sh\\nexit 0\\n\' > "$out" && chmod +x "$out"\n')
        os.chmod(quiet, 0o755)

        def interpreters(name, *pairs):
            d = os.path.join(base, name)
            os.makedirs(d, exist_ok=True)
            for exe, version in pairs:
                p = os.path.join(d, exe)
                open(p, "w").write('#!/bin/sh\nif [ "$1" = -I ] && [ "$2" = -c ]; then echo %s; exit 0; fi\n'
                                   'echo "%s $*" >> %s\nexit 0\n' % (version, exe, calls))
                os.chmod(p, 0o755)
            env = dict(os.environ)
            env["PATH"] = d + ":/usr/bin:/bin"
            return env

        def called():
            if not os.path.exists(calls):
                return ""
            text = open(calls).read()
            os.unlink(calls)
            return text

        sanitizer_env = interpreters("bin-sanitizer", ("python" + minor, minor))

        d = make_tree(base, "sanitizer", tool)
        lib = library("build-asan", "address,undefined")
        st, out = run(tool, d, "--only", "ini_oracle", "--cxx", cxx, "--lib", lib, env=sanitizer_env)
        line = ini_line(out)
        check("sanitizer address", st == 1 and "ERROR ini_oracle" in out and lib in line
              and " -fsanitize=address,undefined " in line and "-fsanitize-address-use-after-return=never" in line
              and "built with a sanitizer (SGCL_SANITIZER=address,undefined" in out, out)
        lib = library("build-tsan", "thread", "lib")
        st, out = run(tool, d, "--only", "ini_oracle", "--cxx", cxx, "--lib", lib, env=sanitizer_env)
        line = ini_line(out)
        check("sanitizer thread, the cache above", st == 1 and lib in line and " -fsanitize=thread " in line
              and "use-after-return" not in line, out)
        lib = library("build-rel", "")
        st, out = run(tool, d, "--only", "ini_oracle", "--cxx", cxx, "--lib", lib, env=sanitizer_env)
        line = ini_line(out)
        check("no sanitizer", st == 1 and lib in line and "-fsanitize" not in out, out)
        lib = library("build-none", None)
        st, out = run(tool, d, "--only", "ini_oracle", "--cxx", cxx, "--lib", lib, env=sanitizer_env)
        line = ini_line(out)
        check("no cache", st == 1 and lib in line and "-fsanitize" not in out, out)

        lib = library("build-ubsan", "")
        ub = "-fsanitize=undefined -fno-sanitize-recover=undefined"
        st, out = run(tool, d, "--only", "ini_oracle,time_parse_oracle", "--cxx", cxx, "--cxx-flags", "-DKEEP=1 " + ub,
                      "--lib", lib, env=sanitizer_env)
        line = ini_line(out)
        oracle = next((l for l in out.splitlines() if "failed (status 1)" in l and "time_parse_oracle.cpp" in l), "")
        oracle_ok = ("skip  time_parse_oracle" in out) or ("-DKEEP=1" in oracle and "sanitize" not in oracle)
        check("sanitizer in --cxx-flags", st == 1 and "-DKEEP=1" in line and (" " + ub + " ") in line and oracle_ok
              and "built with a sanitizer (--cxx-flags)" in out, out)

        d = make_tree(base, "oracle-python", tool)
        lib = library("build-python", "")
        py = ["--only", "ini_oracle,toml_oracle", "--cxx", quiet, "--lib", lib]
        st, out = run(tool, d, *py, env=interpreters("bin-both", ("python" + minor, made), ("python3", other)))
        got = called()
        check("oracle python found", st == 1 and "DIFF  toml_oracle" in out and "DIFF  ini_oracle" in out
              and ("python%s -I tools/toml_oracle.py" % minor) in got and ("python%s -I tools/ini_oracle.py" % minor) in got
              and "python3 -I" not in got, out + got)
        st, out = run(tool, d, *py, env=interpreters("bin-plain", ("python3", minor + ".99")))
        got = called()
        check("oracle python as python3", st == 1 and "python3 -I tools/toml_oracle.py" in got
              and "python3 -I tools/ini_oracle.py" in got, out + got)
        st, out = run(tool, d, *py, env=interpreters("bin-other", ("python3", other)))
        got = called()
        need = "needs python%s on the PATH (tests/encoding/%%s_tests.h was made by Python %s)" % (minor, made)
        check("oracle python missing", st == 0 and ("skip  toml_oracle: " + need % "toml") in out
              and ("skip  ini_oracle: " + need % "ini") in out and "2 skipped" in out and got == "", out + got)

        # the oracles' own versions: written under theirs, refused under another
        corpus = {"toml_oracle.py": ("tests/encoding/toml/corpus.toml-list", (3, 11), (3, 14)),
                  "ini_oracle.py": ("tests/encoding/ini/corpus.ini-list", (3, 12), (3, 15))}
        seen = []
        for n in range(10, 17):
            exe = shutil.which("python3.%d" % n)
            if not exe:
                continue
            for oracle, (data, low, high) in sorted(corpus.items()):
                p = subprocess.run([exe, "-I", os.path.join(TREE, "tools", oracle), os.path.join(TREE, data)],
                                   capture_output=True, text=True, timeout=300)
                inside = low <= (3, n) <= high
                seen.append((oracle, inside))
                ok = (p.returncode == 0 and "Generated by tools/" in p.stdout) if inside else \
                     (p.returncode == 1 and p.stdout == "" and "is not the oracle" in p.stderr)
                check("oracle versions %s under python3.%d" % (oracle, n), ok, p.stdout[-300:] + p.stderr[-300:])
        if not seen:
            # the condition stated, not a failure: a machine with no versioned
            # interpreter by name (Windows; a distribution's python3 alone)
            print("note oracle versions: no python3.10 to python3.16 on the PATH by name: the oracles' own version "
                  "check is not exercised on this machine")

        d = make_tree(base, "listed-twice", tool,
                      edit=('Gen("plist_oracle", ["plist_oracle.py"]', 'Gen("plist_oracle", ["plist_oracle.py", "table_split.py"]'))
        st, out = run(os.path.join(d, "tools", "generators_check.py"), d, *ONLY)   # the copy, whose table was edited
        check("listed twice", st == 1 and "tools/table_split.py: listed in NOT_GENERATORS and table" in out, out)

        # the tree's Unicode (DESIGN 1181): an entry of unicode=True runs under
        # a python3 whose unicodedata is of the version tools/unicode_version.py
        # names, found on the PATH; none found is a need that is missing
        sys.path.insert(0, os.path.join(TREE, "tools"))
        import unicode_version
        want = unicode_version.VERSION
        newer = want.split(".")[0] + "." + str(int(want.split(".")[1]) + 1) + ".0"
        entry = ('    Gen("unicode_scratch", ["unicode_scratch.py"], ["{python} -I tools/unicode_scratch.py > tests/unicode_scratch.h"],\n'
                 '        ["tests/unicode_scratch.h"], unicode=True),\n')
        d = make_tree(base, "unicode-python", tool, extra=entry)
        open(os.path.join(d, "tools", "unicode_scratch.py"), "w").write(
            "import sys\nsys.path.insert(0, 'tools')\nimport unicode_version\nunicode_version.require('unicode_scratch')\n"
            "print('// Generated by tools/unicode_scratch.py: do not edit.')\n")
        open(os.path.join(d, "tests", "unicode_scratch.h"), "w").write("// Generated by tools/unicode_scratch.py: do not edit.\n")
        commit(d)
        copied = os.path.join(d, "tools", "generators_check.py")   # the copy, whose table holds the scratch entry
        st, out = run(copied, d, "--only", "unicode_scratch", env=interpreters("bin-unicode-both", ("python3", newer), ("python3.99", want)))
        got = called()
        check("unicode python found", st == 1 and "DIFF  unicode_scratch" in out
              and "python3.99 -I tools/unicode_scratch.py" in got and "python3 -I" not in got, out + got)
        st, out = run(copied, d, "--only", "unicode_scratch", env=interpreters("bin-unicode-other", ("python3", newer)))
        got = called()
        check("unicode python missing", st == 0 and "skip  unicode_scratch: needs a python3 on the PATH whose unicodedata is "
              "Unicode %s (tools/unicode_version.py)" % want in out and "1 skipped" in out and got == "", out + got)
        check("unicode refusal text", unicode_version.mismatch("t", want, "x") is None
              and ("the tree's tables are of Unicode %s and this interpreter's unicodedata is of Unicode %s" % (want, newer))
              in (unicode_version.mismatch("t", newer, "x") or ""))
        refused = 0
        for n in range(10, 17):
            exe = shutil.which("python3.%d" % n)
            if not exe:
                continue
            got = subprocess.run([exe, "-I", "-c", "import unicodedata; print(unicodedata.unidata_version)"],
                                 capture_output=True, text=True, timeout=60).stdout.strip()
            if got == want:
                continue
            w = os.path.join(base, "unicode-refusal-%d" % n)
            shutil.copytree(os.path.join(TREE, "tools"), os.path.join(w, "tools"))
            p = subprocess.run([exe, "-I", os.path.join("tools", "unicode_tables.py"), "--core"], cwd=w,
                               capture_output=True, text=True, timeout=300)
            left = sorted(os.listdir(w))
            check("unicode refusal under python3.%d (Unicode %s)" % (n, got), p.returncode == 1 and p.stdout == ""
                  and ("unicode_tables: the tree's tables are of Unicode %s and this interpreter's unicodedata is of "
                       "Unicode %s" % (want, got)) in p.stderr and left == ["tools"], p.stdout[-300:] + p.stderr[-300:])
            refused += 1
        if not refused:
            print("note unicode refusal: no python3.10 to python3.16 on the PATH whose unicodedata is of another Unicode "
                  "than %s: tools/unicode_tables.py's refusal is not exercised on this machine" % want)

        # the ICU of an entry (package 1663): the keg icu4c@<major> of the major
        # version its committed output names, under a stand-in opt directory
        # whose kegs answer a version by their unicode/uvernum.h
        opt = os.path.join(base, "opt")

        def keg(name, major):
            os.makedirs(os.path.join(opt, name, "include", "unicode"), exist_ok=True)
            open(os.path.join(opt, name, "include", "unicode", "uvernum.h"), "w").write(
                "#define U_ICU_VERSION_MAJOR_NUM %d\n" % major)

        entry = ('    Gen("icu_scratch", ["icu_scratch.py"], ["python3 -I tools/icu_scratch.py {icu} > tests/icu_scratch.h"],\n'
                 '        ["tests/icu_scratch.h"], icu="tests/icu_scratch.h"),\n')
        d = make_tree(base, "icu", tool, extra=entry, edit=('HOMEBREW_OPT = "/opt/homebrew/opt"', 'HOMEBREW_OPT = %r' % opt))
        open(os.path.join(d, "tools", "icu_scratch.py"), "w").write(
            "import os, sys\nprint('// Generated by tools/icu_scratch.py: do not edit. ICU 77')\n"
            "print('// ' + os.path.basename(sys.argv[1]))\n")
        open(os.path.join(d, "tests", "icu_scratch.h"), "w").write(
            "// Generated by tools/icu_scratch.py: do not edit. ICU 77\n// icu4c@77\n")
        commit(d)
        copied = os.path.join(d, "tools", "generators_check.py")   # the copy, whose table holds the scratch entry
        keg("icu4c@78", 78)
        keg("icu4c", 78)                                            # the newest, as Homebrew's icu4c follows it
        st, out = run(copied, d, "--only", "icu_scratch")
        check("icu keg missing", st == 0 and ("skip  icu_scratch: needs %s/include/unicode/uvernum.h of ICU 77 "
              "(tests/icu_scratch.h was made by ICU 77)" % os.path.join(opt, "icu4c@77")) in out and "1 skipped" in out, out)
        keg("icu4c@77", 78)
        st, out = run(copied, d, "--only", "icu_scratch")
        check("icu keg of another version", st == 0 and "skip  icu_scratch: needs" in out and "1 skipped" in out, out)
        keg("icu4c@77", 77)
        st, out = run(copied, d, "--only", "icu_scratch")
        check("icu keg found", st == 0 and "ok    icu_scratch" in out and "1 reproduced" in out, out)
        open(os.path.join(d, "tests", "icu_scratch.h"), "w").write("// Generated by tools/icu_scratch.py: do not edit.\n")
        commit(d)
        st, out = run(copied, d, "--only", "icu_scratch")
        check("icu version unnamed", st == 0 and "skip  icu_scratch: needs the line naming its ICU's version in "
              "tests/icu_scratch.h" in out, out)

        # the indexes encoding_single_byte_oracle reads (package 1663): a
        # .ucd/whatwg/ without them skips the entry naming the first one
        d = make_tree(base, "whatwg", tool)
        os.makedirs(os.path.join(d, ".ucd", "whatwg"))
        open(os.path.join(d, ".ucd", "whatwg", "index-big5.txt"), "w").write("")
        st, out = run(tool, d, "--only", "encoding_single_byte_oracle")
        if shutil.which("go") and os.path.isdir(os.path.join(os.path.expanduser("~"), "go", "pkg", "mod", "golang.org", "x",
                                                             "text@v0.42.0")):
            want = "skip  encoding_single_byte_oracle: needs %s" % os.path.join(d, ".ucd", "whatwg", "index-ibm866.txt")
        else:
            want = "skip  encoding_single_byte_oracle: needs "      # go or golang.org/x/text missing: named first
        check("whatwg index missing", st == 0 and want in out and "1 skipped" in out, out)

        d = make_tree(base, "calls", tool)
        st, out = run(tool, d, "--list")
        check("--list", st == 0 and "plist_oracle" in out and "skipped  tools/unicode_tables.py" in out
              and "other    tools/lint_handles.py" in out and "gen_ziggurat" in out and "orphan " not in out, out)   # ORPHANS empty (DESIGN 1181)
        st, out = run(tool, d, "--only", "no_such_entry")
        check("--only unknown", st == 2 and "no entry no_such_entry" in out, out)
        st, out = run(tool, d, "-j", "0")
        check("-j 0", st == 2, out)
        nogit = os.path.join(base, "nogit")
        os.makedirs(os.path.join(nogit, "tools"), exist_ok=True)
        st, out = run(tool, nogit)
        check("no git tree", st == 2 and "no git tree" in out, out)
    finally:
        if not keep:
            shutil.rmtree(base, ignore_errors=True)
    print("%d case(s) failed" % len(failures) if failures else "all cases passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
