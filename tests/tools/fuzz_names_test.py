#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tests/fuzz/run.sh's rule of one name a harness (DESIGN 1616).

The runner names a harness's program, object, build file, corpus and crashes after the file's name alone
(tests/<module>/fuzz/<name>_fuzz.cpp is <name>), so it refuses a harness whose name another source of the tree
would be built under. Each case copies the runner (run.sh and libs.sh) into a scratch tree of its own; the
runner finds the tree from its own place, so it reads and writes nothing else. No compiler is started: ninja,
cmake and the clang++ of SGCL_LLVM are stand-ins that only leave a mark, and so is the program of
SGCL_FUZZ_BINARY.

  pair        two harnesses of one name in two modules: the runner refuses each, in every form of a run (the
              build, SGCL_FUZZ_BUILD_ONLY=1, SGCL_FUZZ_BINARY, SGCL_FUZZ_SANITIZER default, overflow,
              overflow-census and a value it does not know), with status 2 and a line naming both paths,
              before it makes a directory, takes the library's lock or starts a stand-in
  suffix      tests/fuzz/<name>.cpp, a program the runner builds alike without the suffix, beside a
              <name>_fuzz.cpp of a module: each refused, naming both
  renamed     the pair with one of them renamed: both go past the check to their runs (the stand-in program
              run over build-fuzz/corpus/<name> of each), and so do a harness whose name begins with another's
              (x_clone beside x), and x beside a seed file named x_fuzz.cpp (a seeds/ directory holds
              inputs, never sources)
  case        (the review's D1: the volume folds case) Graph_fuzz.cpp beside graph_fuzz.cpp in another module:
              Graph refused for its name's characters, graph refused naming Graph's path, in every form and
              under LC_ALL=C and en_US.UTF-8 (where a range a-z of a shell pattern may take capitals); x[y],
              a name of a find pattern's characters, refused for its characters
  dot         (D2) x.overflow_fuzz.cpp beside x_fuzz.cpp, whose program under SGCL_FUZZ_SANITIZER=overflow is
              x.overflow: x.overflow refused for its name's characters, in every form
  path        (D3) a harness named by its absolute path, and a path that is not there beside a harness of its
              name (math's old graph_fuzz.cpp after the rename): refused as no such file in the tree, never
              as two sources of one name, in every form
  real tree   a tree of empty files of the names of every file under this tree's tests/, the runner copied
              into it: every harness and every program of tests/fuzz/ goes past the check (to the refusal
              of SGCL_FUZZ_SANITIZER=unknown, the cheapest stop after it): no two sources of the real tree
              give one name

  tests/tools/fuzz_names_test.py [--runner DIR] [--keep DIR]

--runner DIR takes run.sh and libs.sh from DIR (another copy of the runner: the one of conservative-stack for
the check on the old code); --keep DIR leaves the scratch trees in DIR. The exit status is 0 when every case
passes, 1 otherwise."""

import argparse
import concurrent.futures
import os
import shutil
import stat
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

FORMS = (
    ("build", {}),
    ("build only", {"SGCL_FUZZ_BUILD_ONLY": "1"}),
    ("binary", {"SGCL_FUZZ_BINARY": None}),          # the stand-in program, filled in per tree
    ("sanitizer default", {"SGCL_FUZZ_SANITIZER": "default"}),
    ("sanitizer overflow", {"SGCL_FUZZ_SANITIZER": "overflow"}),
    ("sanitizer overflow-census", {"SGCL_FUZZ_SANITIZER": "overflow-census"}),
    ("sanitizer unknown", {"SGCL_FUZZ_SANITIZER": "unknown"}),
)
SANITIZER_REFUSAL = "SGCL_FUZZ_SANITIZER='unknown' is neither"

FAILURES = []


def check(ok, what):
    if not ok:
        FAILURES.append(what)
        print("FAIL: " + what)


def write(path, text="", mode=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)
    if mode is not None:
        os.chmod(path, mode)


def stand_in(path, mark):
    # a program that leaves a line with its arguments in the mark file and succeeds
    write(path, '#!/bin/sh\nprintf \'%%s\\n\' "$0 $*" >> "%s"\nexit 0\n' % mark,
          stat.S_IRWXU | stat.S_IRGRP | stat.S_IXGRP | stat.S_IROTH | stat.S_IXOTH)


class Scratch:
    """A tree with the runner, an empty bounds file and the stand-ins."""

    def __init__(self, base, runner):
        self.root = base
        for f in ("run.sh", "libs.sh"):
            os.makedirs(os.path.join(base, "tests", "fuzz"), exist_ok=True)
            shutil.copyfile(os.path.join(runner, f), os.path.join(base, "tests", "fuzz", f))
        write(os.path.join(base, "tests", "fuzz", "memory_bounds.txt"))
        self.tools = os.path.join(base, "stand-ins")
        self.mark = os.path.join(self.tools, "started")
        for tool in ("ninja", "cmake"):
            stand_in(os.path.join(self.tools, "bin", tool), self.mark)
        stand_in(os.path.join(self.tools, "llvm", "bin", "clang++"), self.mark)
        self.binary = os.path.join(self.tools, "harness")
        stand_in(self.binary, self.mark)

    def add(self, rel):
        write(os.path.join(self.root, rel))

    def run(self, src, env_extra):
        env = dict(os.environ)
        for k in ("SGCL_FUZZ_BUILD_ONLY", "SGCL_FUZZ_BINARY", "SGCL_FUZZ_SANITIZER", "SGCL_FUZZ_STD",
                  "SGCL_FUZZ_MAX_LEN", "SGCL_BUILD_WRAPPER"):
            env.pop(k, None)
        env["PATH"] = os.path.join(self.tools, "bin") + os.pathsep + env.get("PATH", "")
        env["SGCL_LLVM"] = os.path.join(self.tools, "llvm")
        for k, v in env_extra.items():
            env[k] = self.binary if v is None else v
        return subprocess.run(["sh", "tests/fuzz/run.sh", src, "1"], cwd=self.root, env=env,
                              capture_output=True, text=True, timeout=120)

    def started(self):
        if not os.path.exists(self.mark):
            return []
        with open(self.mark) as f:
            return f.read().splitlines()

    def clean(self):
        shutil.rmtree(os.path.join(self.root, "build-fuzz"), ignore_errors=True)
        if os.path.exists(self.mark):
            os.remove(self.mark)


BOTH = "built as build-fuzz/bin/"
NO_FILE = "no such file in"
CHARACTERS = "is not of lower-case letters, digits and _ alone"


def refused(t, src, other, case, needles=(BOTH,), absent=(), locales=("",)):
    """src refused in every form (and under every locale given): status 2, the line holding src, other (when
    given) and each needle, none of absent, nothing made and nothing started."""
    for locale in locales:
        for form, env in FORMS:
            t.clean()
            p = t.run(src, dict(env, LC_ALL=locale) if locale else env)
            what = "%s: %s (%s%s)" % (case, src, form, ", LC_ALL=" + locale if locale else "")
            check(p.returncode == 2, what + ": status %d, not 2" % p.returncode)
            check(src in p.stderr and (other is None or other in p.stderr) and all(n in p.stderr for n in needles)
                  and not any(a in p.stderr for a in absent),
                  what + ": not the refusal asked for: " + p.stderr.strip()[-300:])
            check(not os.path.exists(os.path.join(t.root, "build-fuzz")),
                  what + ": a directory was made before the refusal (build-fuzz/)")
            check(t.started() == [], what + ": a stand-in was started: %s" % t.started())


def case_pair(base, runner):
    t = Scratch(base, runner)
    t.add("tests/a/fuzz/x_fuzz.cpp")
    t.add("tests/b/fuzz/x_fuzz.cpp")
    refused(t, "tests/a/fuzz/x_fuzz.cpp", "tests/b/fuzz/x_fuzz.cpp", "pair")
    refused(t, "tests/b/fuzz/x_fuzz.cpp", "tests/a/fuzz/x_fuzz.cpp", "pair")


def case_suffix(base, runner):
    t = Scratch(base, runner)
    t.add("tests/fuzz/timeout_check.cpp")
    t.add("tests/m/fuzz/timeout_check_fuzz.cpp")
    refused(t, "tests/fuzz/timeout_check.cpp", "tests/m/fuzz/timeout_check_fuzz.cpp", "suffix")
    refused(t, "tests/m/fuzz/timeout_check_fuzz.cpp", "tests/fuzz/timeout_check.cpp", "suffix")


def case_renamed(base, runner):
    t = Scratch(base, runner)
    for rel in ("tests/a/fuzz/x_fuzz.cpp", "tests/b/fuzz/b_x_fuzz.cpp", "tests/a/fuzz/x_clone_fuzz.cpp",
                "tests/c/fuzz/xy_fuzz.cpp", "tests/c/fuzz/seeds/other/x_fuzz.cpp"):
        t.add(rel)
    for src, name in (("tests/a/fuzz/x_fuzz.cpp", "x"), ("tests/b/fuzz/b_x_fuzz.cpp", "b_x"),
                      ("tests/a/fuzz/x_clone_fuzz.cpp", "x_clone"), ("tests/c/fuzz/xy_fuzz.cpp", "xy")):
        t.clean()
        p = t.run(src, {"SGCL_FUZZ_BINARY": None})
        what = "renamed: %s (binary)" % src
        check(p.returncode == 0, what + ": status %d, not 0: %s" % (p.returncode, p.stderr.strip()[-300:]))
        corpus = os.path.join(t.root, "build-fuzz", "corpus", name)
        runs = [line for line in t.started() if line.startswith(t.binary + " ")]
        check(len(runs) == 1 and runs[0].split()[-1] == corpus,
              what + ": the program was not run over %s: %s" % (corpus, t.started()))
        t.clean()
        p = t.run(src, {"SGCL_FUZZ_SANITIZER": "unknown"})
        check(p.returncode == 2 and SANITIZER_REFUSAL in p.stderr and "built as build-fuzz/bin/" not in p.stderr,
              "renamed: %s (sanitizer unknown): not past the check: %s" % (src, p.stderr.strip()[-300:]))


def case_case(base, runner):
    t = Scratch(base, runner)
    for rel in ("tests/a/fuzz/Graph_fuzz.cpp", "tests/b/fuzz/graph_fuzz.cpp", "tests/c/fuzz/x[y]_fuzz.cpp",
                "tests/c/fuzz/xy_fuzz.cpp"):
        t.add(rel)
    locales = ("C", "en_US.UTF-8")
    refused(t, "tests/a/fuzz/Graph_fuzz.cpp", None, "case", needles=(CHARACTERS,), locales=locales)
    refused(t, "tests/b/fuzz/graph_fuzz.cpp", "tests/a/fuzz/Graph_fuzz.cpp", "case", locales=locales)
    refused(t, "tests/c/fuzz/x[y]_fuzz.cpp", None, "case", needles=(CHARACTERS,))


def case_dot(base, runner):
    t = Scratch(base, runner)
    t.add("tests/a/fuzz/x_fuzz.cpp")
    t.add("tests/b/fuzz/x.overflow_fuzz.cpp")
    refused(t, "tests/b/fuzz/x.overflow_fuzz.cpp", None, "dot", needles=(CHARACTERS,))


def case_path(base, runner):
    t = Scratch(base, runner)
    t.add("tests/a/fuzz/x_fuzz.cpp")
    t.add("tests/b/fuzz/graph_fuzz.cpp")
    refused(t, os.path.join(t.root, "tests/a/fuzz/x_fuzz.cpp"), None, "path", needles=(NO_FILE,), absent=(BOTH,))
    refused(t, "tests/m/fuzz/graph_fuzz.cpp", None, "path", needles=(NO_FILE,), absent=(BOTH,))


def case_real_tree(base, runner):
    t = Scratch(base, runner)
    sources = []
    tests = os.path.join(TREE, "tests")
    for d, dirs, files in os.walk(tests):
        rel_dir = os.path.relpath(d, TREE)
        for f in files:
            rel = os.path.join(rel_dir, f)
            if rel in ("tests/fuzz/run.sh", "tests/fuzz/libs.sh", "tests/fuzz/memory_bounds.txt"):
                continue
            t.add(rel)
            if f.endswith("_fuzz.cpp") or (rel_dir == os.path.join("tests", "fuzz") and f.endswith(".cpp")):
                sources.append(rel)
    check(len(sources) > 300, "real tree: only %d harnesses and programs found under %s" % (len(sources), tests))

    def one(src):
        return src, t.run(src, {"SGCL_FUZZ_SANITIZER": "unknown"})

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        for src, p in pool.map(one, sorted(sources)):
            check(p.returncode == 2 and SANITIZER_REFUSAL in p.stderr,
                  "real tree: %s does not go past the check: %s" % (src, p.stderr.strip()[-400:]))
    print("real tree: %d harnesses and programs, each with a name of its own" % len(sources))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runner", default=os.path.join(TREE, "tests", "fuzz"))
    ap.add_argument("--keep")
    args = ap.parse_args()
    runner = os.path.abspath(args.runner)
    # the real path: the runner names its root by `pwd`, which resolves a link (/var is /private/var on macOS)
    base = os.path.realpath(args.keep or tempfile.mkdtemp(prefix="fuzz_names_"))
    try:
        for name, case in (("pair", case_pair), ("suffix", case_suffix), ("renamed", case_renamed),
                           ("case", case_case), ("dot", case_dot), ("path", case_path), ("real", case_real_tree)):
            before = len(FAILURES)
            case(os.path.join(base, name), runner)
            print("%s: %s" % (name, "ok" if len(FAILURES) == before else "FAILED"))
    finally:
        if not args.keep:
            shutil.rmtree(base, ignore_errors=True)
    if FAILURES:
        print("%d failures" % len(FAILURES))
        return 1
    print("all cases pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
