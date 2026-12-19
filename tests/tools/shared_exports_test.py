#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/shared_exports.py (DESIGN 574, 659, 664).

A scratch tree whose sgcl/x.h declares two functions, one exported
(visibility default) and one not, both defined in an object built with
-fvisibility=hidden, and the headers of the simulation variant the tool
leaves out (VARIANT_ONLY). The tool must find the hidden one, from any
working directory:

  from_root     run in the tree: status 1, sgcl::hidden_fn() named, 1 hidden
  from_decoy    run in another directory whose own sgcl/x.h declares
                nothing (the old tool read that one, declared 0 and passed):
                the same as from_root
  no_header     a tree with no header but the variant's: an error naming
                the missing headers, never "0 hidden"
  no_function   a tree whose headers declare no function: an error, never
                "0 hidden"
  called        (DESIGN 1105) a test program's object calls sgcl::hook_fn(),
                declared in a private header under src/ (which the first
                check never reads) and defined hidden: with --program-objects
                naming the object, status 1 and hook_fn named as called by a
                test program; exported_fn, also called, not named
  called_skip   the same list with a "skip" line for the object (a source
                the shared build moves into a white-box program): hook_fn
                not named, "1 objects ... read" absent ("0 objects")
  called_skip_ninja  (DESIGN 1140) the same skip line, the object spelled
                as the Ninja generator spells it (tests_x.dir/./prog.cpp.o,
                the Makefile generator's path has no "/./"): left out as
                well (the tool before 1140 read it and named hook_fn)
  unbuilt       (DESIGN 1291) --objects naming the library's object and one
                that was never built (the ctest names the shared variant's
                objects whether or not a target built them): an error naming
                the objects not built, never "0 hidden" (the tool before 1291
                read nothing of the missing one and passed over it)

  tests/tools/shared_exports_test.py [--tool PATH] [--keep DIR]

--tool runs another version of the tool on the same cases (the version
before DESIGN 664 passes from_root and fails the other three, each with
status 0). The exit status is 0 when every case passes, 77 (skipped)
without clang++."""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

HEADER = """#pragma once
namespace sgcl {
    __attribute__((visibility("default"))) void exported_fn();
    void hidden_fn();
}
"""
SOURCE = """#include <sgcl/x.h>
#include <src/y.h>
namespace sgcl {
    void exported_fn() {}
    void hidden_fn() {}
    void hook_fn() {}
}
"""
PRIVATE = """#pragma once
namespace sgcl {
    void hook_fn();
}
"""
PROGRAM = """#include <sgcl/x.h>
#include <src/y.h>
int main() {
    sgcl::exported_fn();
    sgcl::hook_fn();
}
"""
VARIANT = {"sgcl/sim.h": "#error the simulation variant\n", "sgcl/sim/options.h": "#error the simulation variant\n"}


def write(root, files):
    for rel, text in files.items():
        os.makedirs(os.path.dirname(os.path.join(root, rel)), exist_ok=True)
        with open(os.path.join(root, rel), "w") as f:
            f.write(text)


def main():
    args = sys.argv[1:]
    tool = os.path.join(TREE, "tools", "shared_exports.py")
    keep = None
    while args:
        a = args.pop(0)
        if a == "--tool":
            tool = os.path.abspath(args.pop(0))
        elif a == "--keep":
            keep = os.path.abspath(args.pop(0))
        else:
            sys.exit("usage: shared_exports_test.py [--tool PATH] [--keep DIR]")
    cxx = shutil.which("clang++")
    if not cxx:
        print("shared_exports_test: no clang++: skipped")
        return 77
    work = keep or tempfile.mkdtemp(prefix="shared_exports_test.")
    tree = os.path.join(work, "tree")
    write(tree, {"sgcl/x.h": HEADER, "src/y.h": PRIVATE, "lib.cpp": SOURCE, "prog.cpp": PROGRAM, **VARIANT})
    objects = os.path.join(work, "objects")
    os.makedirs(objects, exist_ok=True)
    subprocess.run([cxx, "-std=gnu++20", "-fvisibility=hidden", "-I", tree, "-c", os.path.join(tree, "lib.cpp"),
                    "-o", os.path.join(objects, "lib.o")], check=True, timeout=300)
    program = os.path.join(work, "programs", "tests_x.dir", "prog.cpp.o")
    os.makedirs(os.path.dirname(program), exist_ok=True)
    subprocess.run([cxx, "-std=gnu++20", "-I", tree, "-c", os.path.join(tree, "prog.cpp"), "-o", program], check=True, timeout=300)
    listing = os.path.join(work, "programs.txt")
    with open(listing, "w") as f:
        f.write(program + "\n" + os.path.join(work, "programs", "not_built.o") + "\n")
    skipping = os.path.join(work, "programs_skip.txt")
    with open(skipping, "w") as f:
        f.write("skip tests_x.dir/prog.cpp\n" + program + "\n")
    ninja = os.path.join(work, "ninja", "tests_x.dir", "prog.cpp.o")
    os.makedirs(os.path.dirname(ninja), exist_ok=True)
    shutil.copyfile(program, ninja)
    skipping_ninja = os.path.join(work, "programs_skip_ninja.txt")
    with open(skipping_ninja, "w") as f:
        f.write("skip tests_x.dir/prog.cpp\n" + os.path.join(work, "ninja", "tests_x.dir", ".", "prog.cpp.o") + "\n")
    decoy = os.path.join(work, "decoy")
    write(decoy, {"sgcl/x.h": "#pragma once\n"})
    empty = os.path.join(work, "variant_only")
    write(empty, VARIANT)
    silent = os.path.join(work, "no_function")
    write(silent, {"sgcl/x.h": "#pragma once\nnamespace sgcl {}\n", **VARIANT})

    def run(root, cwd, extra=()):
        r = subprocess.run([sys.executable, "-I", tool, "--root", root, "--cxx", cxx, "--objects", objects, *extra],
                           capture_output=True, text=True, timeout=300, cwd=cwd)
        return r.returncode, r.stdout + r.stderr

    failures = []
    for name, cwd in (("from_root", tree), ("from_decoy", decoy)):
        code, out = run(tree, cwd)
        if code != 1 or "sgcl::hidden_fn() is defined by the library but not exported" not in out \
                or "exported_fn" in out or ", 1 hidden" not in out:
            failures.append(f"{name}: status {code} (1 expected), output: {out.strip()[-300:]}")
    for name, root, words in (("no_header", empty, "no header under"), ("no_function", silent, "declare no function")):
        code, out = run(root, root)
        if code == 0 or words not in out or "0 hidden" in out:
            failures.append(f"{name}: status {code} (an error expected, '{words}'), output: {out.strip()[-300:]}")

    code, out = run(tree, tree, ("--program-objects", listing))
    if code != 1 or "sgcl::hook_fn() is called by a test program" not in out \
            or "exported_fn() is called" in out or "1 objects of the test programs read (1 not built), 1 hidden" not in out:
        failures.append(f"called: status {code} (1 expected), output: {out.strip()[-400:]}")
    code, out = run(tree, tree, ("--program-objects", skipping))
    if "hook_fn() is called" in out or "0 objects of the test programs read (0 not built), 0 hidden" not in out:
        failures.append(f"called_skip: status {code}, output: {out.strip()[-400:]}")
    code, out = run(tree, tree, ("--program-objects", skipping_ninja))
    if "hook_fn() is called" in out or "0 objects of the test programs read (0 not built), 0 hidden" not in out:
        failures.append(f"called_skip_ninja: status {code}, output: {out.strip()[-400:]}")

    missing = os.path.join(work, "objects_unbuilt", "never_built.cpp.o")
    r = subprocess.run([sys.executable, "-I", tool, "--root", tree, "--cxx", cxx, "--objects",
                        os.path.join(objects, "lib.o"), missing],
                       capture_output=True, text=True, timeout=300, cwd=tree)
    out = r.stdout + r.stderr
    if r.returncode == 0 or "1 of 2 objects of the library not built" not in out or "0 hidden" in out:
        failures.append(f"unbuilt: status {r.returncode} (an error expected), output: {out.strip()[-300:]}")

    if not keep:
        shutil.rmtree(work)
    for f in failures:
        print("FAIL " + f)
    print(f"shared_exports_test: {8 - len(failures)} of 8 cases passed ({tool})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
