#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The test of the GCC check, tools/gcc_check.py (DESIGN 737).

A scratch tree of two public headers and one of detail: sgcl/clean.h, which
GCC accepts without a word; sgcl/warn.h, with a known warning (an unused
parameter, -Wextra) and a known error (a name never declared), and
sgcl/detail/hidden.h, a header of detail with an error, which the check never
compiles alone. The tool is run over the tree:

  1. with no baseline: exactly the two findings of warn.h, exit 1;
  2. the clean header alone: no finding, exit 0;
  3. --write-baseline with the error there: exit 1 and no file; a baseline
     holding the error: exit 2, the entry named, nothing compiled; the error
     made a second warning, --write-baseline, then a run: both baselined, exit 0;
  4. three lines inserted above the findings: still baselined, exit 0;
  5. a new warning added: one NEW finding, named, exit 1;
  6. the second warning removed: exit 0, its entry reported as fixed;
  7. a compiler that does not exist: exit 77;
  8. a template whose warning names the instantiation in quotes ('W<int>', outside
     [with ...]): two instantiations are one finding, and a third, in a header that
     was not edited where the warning lies, is not a new one, nor is one whose
     argument is itself a template ('W<W<int> >');
  9. a message of the fields-struct kind (-Wmissing-field-initializers) is not a
     finding, and a header under sgcl/sim/ is compiled with SGCL_SIMULATION=1;
 10. --memo (DESIGN 1341): a run with an empty memo and one with the full memo
     give the findings and the exit status of a run without it, the first
     compiling every header, the second none; a warning added to a header of
     detail that sgcl/clean.h includes (no header compiled alone) makes the
     memo compile clean.h again and report the new warning, as the run without
     the memo does; altered entries are found by --memo-verify, which drops
     the memo and exits 2; --memo-verify without --memo exits 2.

  tests/tools/gcc_check_test.py [--keep DIR] [--cxx CXX]

Exit status 0 when every check passes, 77 (a skip for ctest) without a GCC
(tools/gcc_check.py's default, $SGCL_GCC or a g++-NN on the PATH).
"""

import argparse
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
TOOL = os.path.join(TREE, "tools", "gcc_check.py")
sys.path.insert(0, os.path.join(TREE, "tools"))
sys.dont_write_bytecode = True   # no tools/__pycache__ left in the tree by the test
import gcc_check  # noqa: E402

FILES = {
    "sgcl/clean.h": "#pragma once\n#include <cstddef>\nnamespace sgcl {\n    inline std::size_t twice(std::size_t n) { return 2 * n; }\n}\n",
    "sgcl/warn.h": "#pragma once\n#include <cstddef>\nnamespace sgcl {\n"
                   "    inline int unused(int used, int never) { return used; }\n"
                   "    inline int undeclared() { return never_declared_name; }\n}\n",
    "sgcl/sim/world.h": "#pragma once\n#if !SGCL_SIMULATION\n#error \"simulation variant only\"\n#endif\n",
    "sgcl/detail/hidden.h": "#pragma once\nint hidden() { return never_declared_either; }\n",
}

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print("FAIL: " + what)


def run(root, cxx, *extra):
    cmd = [sys.executable, "-I", TOOL, "--root", root, "--cxx", cxx, "-j", "2",
           "--baseline", os.path.join(root, "baseline.txt")] + list(extra)
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    rows = [l for l in r.stdout.splitlines() if l.startswith("sgcl/") or l.startswith("<")]
    return r.returncode, r.stdout + r.stderr, rows


def edit(path, change):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    with open(path, "w", encoding="utf-8") as f:
        f.write(change(text))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", help="keep the scratch tree in this directory")
    ap.add_argument("--cxx", help="the GCC to test with")
    a = ap.parse_args()
    cxx = gcc_check.find_compiler(a.cxx)
    if cxx is None:
        print("SKIP: no GCC to test with")
        return 77

    scratch = a.keep or tempfile.mkdtemp(prefix="sgcl-gcc-check-test-")
    root = os.path.join(os.path.realpath(scratch), "tree")
    if os.path.exists(root):
        shutil.rmtree(root)
    for rel, text in FILES.items():
        os.makedirs(os.path.dirname(os.path.join(root, rel)), exist_ok=True)
        with open(os.path.join(root, rel), "w", encoding="utf-8") as f:
            f.write(text)
    warn = os.path.join(root, "sgcl", "warn.h")
    try:
        # 1. the findings, exactly
        code, text, rows = run(root, cxx)
        check(code == 1, "a run with new findings exits 1 (got %d)\n%s" % (code, text))
        check(len(rows) == 2, "two findings (got %d)\n%s" % (len(rows), text))
        check(any(r.startswith("sgcl/warn.h:4: warning:") and "-Wunused-parameter" in r and r.endswith("[NEW]") for r in rows),
              "the unused parameter of warn.h:4 is a new warning\n" + text)
        check(any(r.startswith("sgcl/warn.h:5: error:") and "never_declared_name" in r and r.endswith("[NEW]") for r in rows),
              "the undeclared name of warn.h:5 is a new error\n" + text)
        check("hidden.h" not in text, "a header of detail is not compiled alone\n" + text)
        check("unit failed" not in text, "a header with an error is a unit read, not a failed one\n" + text)
        print("1. %d findings, exit %d" % (len(rows), code))

        # 2. the clean header alone
        code, text, rows = run(root, cxx, "sgcl/clean.h")
        check(code == 0 and not rows, "the clean header alone gives nothing (exit %d, %d rows)\n%s" % (code, len(rows), text))
        print("2. clean.h alone: exit %d" % code)

        # 3. frozen by the baseline: warnings alone
        baseline = os.path.join(root, "baseline.txt")
        code, text, _ = run(root, cxx, "--write-baseline")
        check(code == 1 and not os.path.exists(baseline) and "baseline not written" in text,
              "an error is not written into a baseline (exit %d)\n%s" % (code, text))
        with open(baseline, "w", encoding="utf-8") as f:
            f.write("sgcl/warn.h\twarning\tunused parameter 'never' [-Wunused-parameter]\t"
                    "inline int unused(int used, int never) { return used; }\n"
                    "sgcl/warn.h\terror\t'never_declared_name' was not declared in this scope\t"
                    "inline int undeclared() { return never_declared_name; }\n")
        code, text, rows = run(root, cxx)
        check(code == 2 and not rows and "an error in the baseline: sgcl/warn.h: 'never_declared_name'" in text and "never'" not in text,
              "a baseline holding an error is refused, the error alone named (exit %d)\n%s" % (code, text))
        os.remove(baseline)
        edit(warn, lambda t: t.replace("return never_declared_name;", "int never_used = 0; return 0;", 1))
        code, text, _ = run(root, cxx, "--write-baseline")
        check(code == 0 and os.path.exists(os.path.join(root, "baseline.txt")), "the baseline is written (exit %d)\n%s" % (code, text))
        code, text, rows = run(root, cxx)
        check(code == 0 and len(rows) == 2 and all(r.endswith("[baselined]") for r in rows),
              "a run with every finding baselined exits 0 (got %d)\n%s" % (code, text))
        print("3. baselined: exit %d" % code)

        # 4. lines inserted above: the baseline holds
        edit(warn, lambda t: t.replace("namespace sgcl {", "\n\n\nnamespace sgcl {", 1))
        code, text, rows = run(root, cxx)
        check(code == 0 and all(r.endswith("[baselined]") for r in rows),
              "lines inserted above the findings keep them baselined (exit %d)\n%s" % (code, text))
        print("4. lines inserted above: exit %d" % code)

        # 5. a new finding
        edit(warn, lambda t: t.replace("    inline int undeclared()", "    inline int more(int spare) { return 1; }\n    inline int undeclared()", 1))
        code, text, rows = run(root, cxx)
        new = [r for r in rows if r.endswith("[NEW]")]
        check(code == 1 and len(new) == 1 and "sgcl/warn.h:8: warning:" in new[0] and "'spare'" in new[0],
              "one new warning fails the run and is named (exit %d, new %s)\n%s" % (code, new, text))
        edit(warn, lambda t: t.replace("    inline int more(int spare) { return 1; }\n", "", 1))
        print("5. a new finding: exit %d" % code)

        # 6. a fix leaves its entry to --write-baseline, without failing
        edit(warn, lambda t: t.replace("int never_used = 0; ", "", 1))
        code, text, rows = run(root, cxx)
        check(code == 0 and "nothing any more" in text and "never_used" in text,
              "a fixed finding is reported, not failed (exit %d)\n%s" % (code, text))
        print("6. a fixed finding: exit %d" % code)

        # 7. no compiler
        code, text, _ = run(root, os.path.join(root, "no-such-g++"))
        check(code == 77, "a compiler that does not exist stops the run with 77 (got %d)\n%s" % (code, text))
        print("7. no compiler: exit %d" % code)

        # 8. one more instantiation of a template named in a quoted message is not new
        inst = os.path.join(root, "sgcl", "inst.h")
        with open(inst, "w", encoding="utf-8") as f:
            f.write("#pragma once\ntemplate<class T> struct [[nodiscard]] W { };\n"
                    "template<class T> inline W<T> mk() { return W<T>(); }\n"
                    "template<class T> inline int g() {\n    mk<T>();\n    return 1;\n}\n"
                    "inline int use() { return g<int>() + g<long>(); }\n")
        code, text, _ = run(root, cxx, "--write-baseline")
        check(code == 0, "the baseline with inst.h is written (exit %d)\n%s" % (code, text))
        code, text, rows = run(root, cxx)
        mine = [r for r in rows if r.startswith("sgcl/inst.h:")]
        check(code == 0 and len(mine) == 1 and mine[0].endswith("[baselined]"),
              "two instantiations at one line are one baselined finding (exit %d, rows %s)\n%s" % (code, mine, text))
        edit(inst, lambda t: t + "inline int more() { return g<char>() + g<short>() + g<W<int>>(); }\n")
        code, text, rows = run(root, cxx)
        mine = [r for r in rows if r.startswith("sgcl/inst.h:")]
        check(code == 0 and len(mine) == 1 and not any(r.endswith("[NEW]") for r in rows),
              "a further instantiation of the template is not a new finding (exit %d, rows %s)\n%s" % (code, mine, text))
        print("8. a further instantiation: exit %d" % code)

        # 9. the fields-struct warning is off; the sim header gets SGCL_SIMULATION=1
        with open(os.path.join(root, "sgcl", "fields.h"), "w", encoding="utf-8") as f:
            f.write("#pragma once\nstruct Fields { int a; int b; };\ninline Fields make_fields() { return Fields{.a = 1}; }\n")
        code, text, rows = run(root, cxx, "sgcl/fields.h", "sgcl/sim/world.h")
        check(code == 0 and not rows, "no finding for a fields struct or for a sim header (exit %d)\n%s" % (code, text))
        print("9. fields struct and sim header: exit %d" % code)

        # 10. the memo
        memo = os.path.join(root, "..", "memo")

        def counts(text):
            m = re.search(r"^gcc_check: memo \S+: (\d+) hits, (\d+) misses, (\d+) not memoized, (\d+) stored", text, re.M)
            return tuple(int(x) for x in m.groups()) if m else None

        plain = run(root, cxx)
        empty = run(root, cxx, "--memo", memo)
        full = run(root, cxx, "--memo", memo)
        check(empty[0] == plain[0] and empty[2] == plain[2] and full[0] == plain[0] and full[2] == plain[2],
              "10. the memo's runs give the findings of the run without it\n%s\n----\n%s" % (full[1], plain[1]))
        ce, cf = counts(empty[1]), counts(full[1])
        check(ce and cf and ce[0] == 0 and ce[1] > 0 and ce[3] == ce[1] and cf == (ce[1], 0, 0, 0),
              "10. the empty memo compiles and stores every header, the full one none: %s, %s" % (ce, cf))
        deep = os.path.join(root, "sgcl", "detail", "deep.h")
        with open(deep, "w", encoding="utf-8") as f:
            f.write("#pragma once\nnamespace sgcl::detail { inline int deep(int a) { return a; } }\n")
        edit(os.path.join(root, "sgcl", "clean.h"), lambda t: t.replace("#include <cstddef>", "#include <cstddef>\n#include <sgcl/detail/deep.h>", 1))
        run(root, cxx, "--memo", memo)
        edit(deep, lambda t: t.replace("inline int deep(int a) { return a; }", "inline int deep(int a, int unused) { return a; }", 1))
        after = run(root, cxx, "--memo", memo)
        plain = run(root, cxx)
        ca = counts(after[1])
        check(after[0] == plain[0] == 1 and after[2] == plain[2] and any("deep.h" in r and "[NEW]" in r for r in after[2]),
              "10. a warning added in a header of detail is found through the memo as without it (exit %d/%d)\n%s" % (
                  after[0], plain[0], after[1]))
        check(ca and ca[1] == 1 and ca[0] == cf[0] - 1, "10. only clean.h is compiled again: %s" % (ca,))
        altered = 0
        for d, _, files in os.walk(memo):
            for name in files:
                if name.endswith(".memo"):
                    p = os.path.join(d, name)
                    with open(p, "rb") as f:
                        value = json.loads(zlib.decompress(f.read()))
                    value["stderr"] += "an altered entry\n"
                    with open(p, "wb") as f:
                        f.write(zlib.compress(json.dumps(value).encode()))
                    altered += 1
        code, text, _ = run(root, cxx, "--memo", memo, "--memo-verify", "100")
        left = sum(1 for d, _, files in os.walk(memo) for n in files if n.endswith(".memo"))
        check(altered and code == 2 and "differ from the memo" in text and left == 0,
              "10. --memo-verify finds the altered entries and drops the memo (exit %d, %d left)\n%s" % (code, left, text))
        bad = run(root, cxx, "--memo-verify", "2")[0]
        check(bad == 2, "10. --memo-verify without --memo exits 2 (got %d)" % bad)
        print("10. memo: empty %s, full %s, after a deep change %s; altered: exit %d" % (ce, cf, ca, code))
    finally:
        if not a.keep:
            shutil.rmtree(scratch, ignore_errors=True)

    if failures:
        print("%d check(s) failed" % len(failures))
        return 1
    print("all checks passed (%s)" % cxx)
    return 0


if __name__ == "__main__":
    sys.exit(main())
