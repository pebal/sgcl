#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/proof_mutants.py (DESIGN 1298, part 6).

A scratch tree holds a small header (sgcl/core/tiny.h: a sum held to a cap,
under an if; a double whose branch for a constant evaluation is apart from
the one at run time), a test of it that checks three values and leaves the
case of a sum equal to the cap out, a constant-expression test of the double
(compiled only), and a build directory of its own: a build.ninja in the form
CMake writes (objects under tests/CMakeFiles/<program>.dir/, a main.cpp
object linked with the program's), so that the tool takes each command from
`ninja -t commands` as it does from the tree's build. The test wants,
exactly:

  make     every operator the header's code admits, one change a mutant, the table naming each: ten (the cap's if
           removed, its condition negated, `>` to `<=` and to `>=`, each `+` to `-`; the double's if removed and
           negated, each of its `+` to `-`)
  run      every mutant in results.tsv, through the run-time suite and the constant one, with --unchanged; the
           test's values end the mutants that break them; the comparison moved to `>=` survives (a sum equal to
           the cap gives the cap either way); the double's constant branch changed is ended by the constant suite
           alone, its run-time suite recorded as unchanged objects and not run: no mutant is ever called equivalent
           by an object (DESIGN 1298, fix round 1: a constant-evaluated path has no object code)
  resume   a second run does nothing (every mutant done)
  one      the original header as the front: status 0; a killed mutant's header: status 1, its failure named
  summary  status 0, the survivors listed
  refused  make into a directory that exists: status 2
  missing  run over a directory whose table names a mutant it does not hold: status 2, nothing run (the front
           would be the tree's own header, its result the original's)

A class whose members are defined in a source of the tree's library
(DESIGN 1337): sgcl/core/purse.h declares `purse` (add() kept to limit(), an
inline member of the header the test never calls itself), src/core/purse.cpp
defines add() and a helper of its unnamed namespace that nothing calls; the
build makes a library of that source (src/libpurse.a) and links the program
with it, as the tree's build does:

  src_make     the source's mutants, each the whole source in <out>/<k>/src/core/purse.cpp: eleven (add's if removed
               and negated, its `>` to `<=` and `>=`, each `+` to `-`, each assignment removed; the unused helper's
               `+` to `-` and its literal to 0 and 2)
  src_run      every source mutant through the run-time suite with --unchanged: the suite's own object is the
               build's, the source compiled once a mutant and linked in front of the library; add's mutants that
               break the test's values ended (seven); the `>=` one survives as unchanged objects (the compiler gives
               the sum equal to the limit the limit either way: the same object, reported so and never called
               equivalent), and so do the unused helper's three, none of them linked or run
  src_header   the header's mutant of limit() (10 to 11) through the suite with --source src/core/purse.cpp:
               ended (the library's source compiled again with the mutant header); without --source it
               survives, the library's object being the tree's
  src_one      `one` with a front holding a source mutant that the suite ends, and --source: status 1
  src_missing  run over a directory whose table names a source mutant it does not hold: status 2, nothing run
  cut_by_time  a source mutant whose add() never ends, run with --unchanged, --cap-run 20 and --cap-floor 2: cut at
               the cap derived from the original's run (8 times it, at least 2 s; DESIGN 1337, fix round 1: --cap-run
               cut it), then run again alone under 4 times it, cut again: killed-by-time, both caps named in
               results.tsv, caps.tsv and summary (DESIGN 1337, fix round 2: a cut run was a kill)
  cut_survivor a source mutant whose add() sleeps past any cap on its first run (a mark file tells it) and is
               otherwise the original, in the same run: cut at the same cap, then ended alone and passed: survived,
               never a kill
  cap_resumed  the run resumed with one mutant more (the original source) under --cap-floor 3: one row more, at its
               cap derived with a floor of 3 s, and caps.tsv keeps the earlier rows; summary names every cap
  The caps are read from caps.tsv, each checked against the derivation (DESIGN 1337, fix round 3: the literals 2 s and
  8 s held only while the original ran under 0.25 s); where the cap reached --cap-run (the original's run over 2.4 s)
  both mutants must be killed-by-time at once, with no cap left to run them again under. The test runs under a budget
  of 270 s: the build and each call of the tool get the time left of it, each named before it starts and answered as
  it ends; the SDK probe is capped at 60 s (a stall fails the test, never skips it).

  tests/tools/proof_mutants_test.py [--cxx CXX] [--keep DIR]

The exit status is 0 when every case passes, 77 (skipped) without a clang or ninja."""
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, "tools", "proof_mutants.py")

HEADER = """#pragma once
namespace sgcl {
    template<class T>
    struct tiny {
        T a = 0;
        T capped_add(T b, T cap) const {
            if (a + b > cap) {
                return cap;
            }
            return a + b;
        }
        constexpr T twice() const {
            if (__builtin_is_constant_evaluated()) {
                return a + a;
            }
            return a + a;
        }
    };
}
"""

TEST = """#include <sgcl/core/tiny.h>
#include <cstdio>
int run_tests() {
    int failed = 0;
    sgcl::tiny<int> t{1};
    if (t.capped_add(2, 10) != 3) { std::printf("[  FAILED  ] Tiny.Below\\n"); ++failed; }
    sgcl::tiny<int> u{5};
    if (u.capped_add(6, 10) != 10) { std::printf("[  FAILED  ] Tiny.Above\\n"); ++failed; }
    if (t.twice() != 2) { std::printf("[  FAILED  ] Tiny.Twice\\n"); ++failed; }
    return failed;
}
"""

MAIN = """int run_tests();
int main() { return run_tests() == 0 ? 0 : 1; }
"""

P_HEADER = """#pragma once
namespace sgcl {
    struct purse {
        int coins = 0;
        int limit() const noexcept { return 10; }
        int add(int n);
    };
}
"""

P_SOURCE = """#include <sgcl/core/purse.h>
namespace sgcl {
    namespace {
        int spare(int x) {
            return x + 1;
        }
    }

    int purse::add(int n) {
        if (coins + n > limit()) {
            coins = limit();
        } else {
            coins = coins + n;
        }
        return coins;
    }
}
"""

P_TEST = """#include <sgcl/core/purse.h>
#include <cstdio>
int run_tests() {
    int failed = 0;
    sgcl::purse p;
    if (p.add(3) != 3) { std::printf("[  FAILED  ] Purse.Below\\n"); ++failed; }
    if (p.add(20) != 10) { std::printf("[  FAILED  ] Purse.Above\\n"); ++failed; }
    sgcl::purse q;
    if (q.add(11) != 10) { std::printf("[  FAILED  ] Purse.JustAbove\\n"); ++failed; }
    return failed;
}
"""

CONSTANT = """#include <sgcl/core/tiny.h>
static_assert(sgcl::tiny<int>{3}.twice() == 6);
"""


def write(root, rel, text):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w") as f:
        f.write(text)


def ninja_file(root, cxx):
    o = "tests/CMakeFiles/tiny_tests.dir/"
    p = "tests/CMakeFiles/purse_tests.dir/"
    return """rule cxx
  command = {cxx} -std=c++20 -O1 -I{root} -o $out -c $in
rule link
  command = {cxx} $in -o $out
rule ar
  command = rm -f $out && ar qc $out $in && ranlib $out
build {o}main.cpp.o: cxx {root}/tests/main.cpp
build {o}tiny_test.cpp.o: cxx {root}/tests/tiny_test.cpp
build {o}tiny_constant.cpp.o: cxx {root}/tests/tiny_constant.cpp
build tests/tiny_tests: link {o}main.cpp.o {o}tiny_test.cpp.o {o}tiny_constant.cpp.o
build src/CMakeFiles/purse.dir/core/purse.cpp.o: cxx {root}/src/core/purse.cpp
build src/libpurse.a: ar src/CMakeFiles/purse.dir/core/purse.cpp.o
build {p}main.cpp.o: cxx {root}/tests/main.cpp
build {p}purse_test.cpp.o: cxx {root}/tests/purse_test.cpp
build tests/purse_tests: link {p}main.cpp.o {p}purse_test.cpp.o src/libpurse.a
""".format(cxx=cxx, root=root, o=o, p=p)


# the test's own budget, below the ctest's 300 s: every wait of the test (the build, each call of the tool) gets the
# time left of it, so that one that does not end is a failed case with its output, never a test killed without one
BUDGET = 270
DEADLINE = [time.time() + BUDGET]
# --cap-run of the runs with a mutant that never ends: the pool's run and each run again end within it
LOOP_CAP = 20


def left():
    return max(1.0, DEADLINE[0] - time.time())


def text_of(b):
    return b.decode("utf-8", "replace") if isinstance(b, bytes) else (b or "")


def waited(what, argv, cwd=None):
    """argv run under the time left of the budget, named before it starts and answered as it ends; (rc, output), rc
    "timeout" when it did not end"""
    cap = left()
    print("  %s: %s (cap %.0f s)" % (what, " ".join(argv), cap), flush=True)
    t0 = time.time()
    # a group of its own, ended whole at the cap: a child left behind would hold the pipes open
    p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=cwd,
                         start_new_session=True)
    try:
        o, e = p.communicate(timeout=cap)
        rc, out = p.returncode, o + e
    except subprocess.TimeoutExpired:
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            o, e = p.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            o, e = "", "(its output not read: a pipe still open)"
        rc, out = "timeout", "did not end within %.0f s: %s\n%s%s" % (cap, " ".join(argv), text_of(o), text_of(e))
        print("  " + out, flush=True)
    print("  %s: rc %s, %.0f s" % (what, rc, time.time() - t0), flush=True)
    return rc, out


def tool(args, cwd):
    rc, out = waited("tool " + args[0], [sys.executable, "-I", TOOL] + args, cwd)
    # the caps the tool derived, as the call ends
    for l in out.splitlines():
        if "runs under a cap of" in l:
            print("    " + l, flush=True)
    return rc, out


def main():
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in sys.argv[1:]), [])
    DEADLINE[0] = time.time() + BUDGET
    cxx, keep = None, None
    while args:
        a = args.pop(0)
        if a == "--cxx" and args:
            cxx = args.pop(0)
        elif a == "--keep" and args:
            keep = os.path.abspath(args.pop(0))
        else:
            sys.exit("usage: proof_mutants_test.py [--cxx CXX] [--keep DIR]")
    sys.path.insert(0, os.path.join(TREE, "tools"))
    sys.dont_write_bytecode = True
    import proof_ast
    print("  the compiler and its SDK (cap %d s)" % proof_ast.PROBE_CAP, flush=True)
    try:
        cmd = proof_ast.compiler(cxx, None)
    except proof_ast.Refused:
        print("proof_mutants_test: no clang: skipped")
        return 77
    except proof_ast.Stalled as e:
        print("proof_mutants_test: %s: failed" % e, flush=True)
        return 1
    if not shutil.which("ninja"):
        print("proof_mutants_test: no ninja: skipped")
        return 77
    work = keep or tempfile.mkdtemp(prefix="proof_mutants_test.")
    root, build = os.path.join(work, "tree"), os.path.join(work, "build")
    write(root, "sgcl/core/tiny.h", HEADER)
    write(root, "tests/tiny_test.cpp", TEST)
    write(root, "tests/main.cpp", MAIN)
    write(root, "tests/tiny_constant.cpp", CONSTANT)
    write(root, "sgcl/core/purse.h", P_HEADER)
    write(root, "src/core/purse.cpp", P_SOURCE)
    write(root, "tests/purse_test.cpp", P_TEST)
    flags = " ".join(cmd[1:])
    write(build, "build.ninja", ninja_file(root, cmd[0] + (" " + flags if flags else "")))
    failures = []

    def case(name, ok, detail=""):
        print("%-8s %s" % (name, "ok" if ok else "FAILED"), flush=True)
        if not ok:
            failures.append("%s:\n%s" % (name, detail))

    rc, out = waited("ninja", ["ninja", "-C", build, "tests/CMakeFiles/tiny_tests.dir/main.cpp.o", "tests/purse_tests"])
    if rc != 0:
        print(out)
        return 1
    mdir = os.path.join(work, "mutants")
    common = ["--root", root] + (["--cxx", cxx] if cxx else [])
    rc, out = tool(["make", "sgcl/core/tiny.h", mdir, "--filter", "tiny"] + common, work)
    table = [l.split("\t") for l in proof_ast.read(os.path.join(mdir, "table.tsv")).splitlines()[1:] if l.strip()] if rc == 0 else []
    ops = {r[2] for r in table}
    case("make", rc == 0 and ops == {"REL", "AOR", "NEG", "SDL"} and len(table) == 10, out + "\noperators: %s" % sorted(ops))
    suite = "S=tiny_tests:tests/tiny_test.cpp"
    constant = "C=tiny_tests:@tests/tiny_constant.cpp"
    rc, out = tool(["run", mdir, build, "--suite", suite, "--suite", constant, "--jobs", "4", "--unchanged", "--root", root], work)
    res = {}
    if rc == 0:
        for l in proof_ast.read(os.path.join(mdir, "results.tsv")).splitlines()[1:]:
            if l.strip():
                c = l.split("\t")
                res[int(c[0])] = c
    states = {k: c[2] for k, c in res.items()}
    cstates = {k: c[5] for k, c in res.items() if len(c) > 5}
    by_change = {r[4]: int(r[0]) for r in table}
    ge = next((k for ch, k in by_change.items() if ch.endswith("`>=`") or "-> >=" in ch or "`>` -> `>=`" in ch), None)
    # the double's first `+` (the constant branch): the line of `return a + a;` under the if
    lines = HEADER.splitlines()
    const_line = next(i + 1 for i, l in enumerate(lines) if "__builtin_is_constant_evaluated" in l) + 1
    const_mut = [int(r[0]) for r in table if int(r[1]) == const_line and r[2] == "AOR"]
    killed = [k for k, s in states.items() if s == "killed"]
    every = [s for c in res.values() for s in c[2::3]]
    ok = (rc == 0 and len(res) == len(table) and killed and ge is not None and states.get(ge) == "survived"
          and "equivalent" not in every and len(const_mut) == 1
          and states.get(const_mut[0]) == "survived" and "unchanged" in res[const_mut[0]][3]
          and cstates.get(const_mut[0]) == "killed")
    case("run", ok, out + "\nresults: %s\nconstant suite: %s\nthe `>=` mutant: %s; the constant branch's: %s"
         % (states, cstates, ge, const_mut))
    rc, out = tool(["run", mdir, build, "--suite", suite, "--jobs", "4", "--root", root], work)
    case("resume", rc == 0 and "0 mutants run" in out, out)
    orig = os.path.join(work, "front_original")
    os.makedirs(orig)
    rc0, out0 = tool(["one", orig, build, "--suite", suite, "--root", root], work)
    k = killed[0] if killed else 0
    rc1, out1 = tool(["one", os.path.join(mdir, str(k)), build, "--suite", suite, "--root", root], work)
    case("one", rc0 == 0 and rc1 == 1 and "Tiny." in out1, out0 + out1)
    rc, out = tool(["summary", mdir], work)
    case("summary", rc == 0 and "surviv" in out, out)
    rc, out = tool(["make", "sgcl/core/tiny.h", mdir, "--filter", "tiny"] + common, work)
    case("refused", rc == 2, out)
    part = os.path.join(work, "part")
    os.makedirs(part)
    for f in ("table.tsv", "header.txt"):
        shutil.copyfile(os.path.join(mdir, f), os.path.join(part, f))
    shutil.copytree(os.path.join(mdir, "0"), os.path.join(part, "0"))
    rc, out = tool(["run", part, build, "--suite", suite, "--jobs", "2", "--root", root], work)
    case("missing", rc == 2 and not os.path.exists(os.path.join(part, "results.tsv")), out)
    # a class whose members are defined in the library's source (DESIGN 1337)
    sdir = os.path.join(work, "src_mutants")
    rc, out = tool(["make", "src/core/purse.cpp", sdir, "--filter", "purse", "--filter", "(anonymous namespace)"] + common, work)
    stable = [l.split("\t") for l in proof_ast.read(os.path.join(sdir, "table.tsv")).splitlines()[1:] if l.strip()] if rc == 0 else []
    held = all(os.path.exists(os.path.join(sdir, r[0], "src/core/purse.cpp")) for r in stable)
    case("src_make", rc == 0 and len(stable) == 11 and held, out + "\n" + "\n".join("\t".join(r) for r in stable))
    psuite = "P=purse_tests:tests/purse_test.cpp"
    rc, out = tool(["run", sdir, build, "--suite", psuite, "--jobs", "4", "--unchanged", "--root", root], work)
    sres = {}
    if rc == 0:
        for l in proof_ast.read(os.path.join(sdir, "results.tsv")).splitlines()[1:]:
            if l.strip():
                c = l.split("\t")
                sres[int(c[0])] = c
    spare = [int(r[0]) for r in stable if r[3].startswith("spare")]
    sge = [int(r[0]) for r in stable if r[3].startswith("add") and r[4] == "> -> >="]
    ok = (rc == 0 and len(sres) == len(stable) and len(spare) == 3 and len(sge) == 1
          and all(sres[k][2] == "survived" and "unchanged" in sres[k][3] for k in spare + sge)
          and sum(1 for c in sres.values() if c[2] == "killed") == len(stable) - 4)
    case("src_run", ok, out + "\n" + "\n".join("\t".join(c) for c in sres.values()))
    hdir = os.path.join(work, "hdr_mutants")
    rc, out = tool(["make", "sgcl/core/purse.h", hdir, "--filter", "purse"] + common, work)
    htable = [l.split("\t") for l in proof_ast.read(os.path.join(hdir, "table.tsv")).splitlines()[1:] if l.strip()] if rc == 0 else []
    lim = [int(r[0]) for r in htable if r[3].startswith("limit") and r[4] == "10 -> 11"]
    rc1, out1 = tool(["run", hdir, build, "--suite", psuite, "--ids"] + [str(k) for k in lim] + ["--source", "src/core/purse.cpp", "--root", root], work)
    with_src = proof_ast.read(os.path.join(hdir, "results.tsv")).splitlines()[1:] if rc1 == 0 else []
    os.remove(os.path.join(hdir, "results.tsv")) if os.path.exists(os.path.join(hdir, "results.tsv")) else None
    rc2, out2 = tool(["run", hdir, build, "--suite", psuite, "--ids"] + [str(k) for k in lim] + ["--root", root], work)
    without = proof_ast.read(os.path.join(hdir, "results.tsv")).splitlines()[1:] if rc2 == 0 else []
    case("src_header", len(lim) == 1 and rc1 == 0 and rc2 == 0 and with_src and with_src[0].split("\t")[2] == "killed"
         and without and without[0].split("\t")[2] == "survived", out + out1 + out2 + "\n%s\n%s" % (with_src, without))
    killed_src = [k for k, c in sres.items() if c[2] == "killed"]
    rc, out = tool(["one", os.path.join(sdir, str(killed_src[0] if killed_src else 0)), build, "--suite", psuite,
                    "--source", "src/core/purse.cpp", "--root", root], work)
    case("src_one", rc == 1 and "Purse." in out, out)
    spart = os.path.join(work, "src_part")
    os.makedirs(spart)
    for f in ("table.tsv", "header.txt"):
        shutil.copyfile(os.path.join(sdir, f), os.path.join(spart, f))
    shutil.copytree(os.path.join(sdir, "0"), os.path.join(spart, "0"))
    rc, out = tool(["run", spart, build, "--suite", psuite, "--jobs", "2", "--root", root], work)
    case("src_missing", rc == 2 and not os.path.exists(os.path.join(spart, "results.tsv")), out)
    # a mutant that never ends is cut at the cap derived from the original's run, not at --cap-run (DESIGN 1337,
    # fix round 1); a cut run is no kill by itself: run again alone under 4 times the cap, at most --cap-run, it is
    # killed by time if cut again, else classed by its result (DESIGN 1337, fix round 2). The caps follow from how
    # long the original's run takes on this machine now, so every expectation reads them from caps.tsv and checks
    # them against the derivation the page states; --cap-run bounds the runs whatever that time (DESIGN 1337, fix
    # round 3: the caps were literals, right only while the original ran under 0.25 s, and --cap-run 600 let the
    # run last up to about 3000 s)
    loop = os.path.join(work, "loop_mutants")
    os.makedirs(loop)
    for f in ("table.tsv", "header.txt"):
        shutil.copyfile(os.path.join(sdir, f), os.path.join(loop, f))
    write(loop, "0/src/core/purse.cpp", P_SOURCE.replace("    int purse::add(int n) {\n",
                                                         "    int purse::add(int n) {\n        volatile int spin = 1;\n"
                                                         "        while (spin) {\n        }\n"))
    # its first run makes a mark and sleeps far past any cap; its run again finds the mark and adds as the original
    # does, whatever cap the first run was cut at
    mark = json.dumps(os.path.join(work, "loop_mark"))
    write(loop, "1/src/core/purse.cpp", P_SOURCE.replace("#include <sgcl/core/purse.h>\n",
                                                         "#include <sgcl/core/purse.h>\n#include <chrono>\n#include <cstdio>\n"
                                                         "#include <thread>\n")
          .replace("    int purse::add(int n) {\n",
                   "    int purse::add(int n) {\n        if (std::FILE* f = std::fopen(%s, \"r\")) {\n"
                   "            std::fclose(f);\n        } else {\n"
                   "            if (std::FILE* g = std::fopen(%s, \"w\")) {\n                std::fclose(g);\n            }\n"
                   "            std::this_thread::sleep_for(std::chrono::seconds(%d));\n        }\n" % (mark, mark, 10 * LOOP_CAP)))
    write(loop, "2/src/core/purse.cpp", P_SOURCE)

    def cap_of(rows, k, phase):
        return next((int(c[3]) for c in rows if c[:3] == [k, "P", phase]), None)

    def original_of(rows, k):
        return next((c[4] for c in rows if c[:3] == [k, "P", "first"]), None)

    def derives(cap, o, floor):
        # the page: 8 times the original's longest run, at least --cap-floor, at most --cap-run, whole seconds; caps.tsv
        # gives the run to a tenth of a second, so the cap lies between the two ends of that tenth
        if cap is None or o is None:
            return False
        lo, hi = max(0.0, float(o) - 0.05), float(o) + 0.05
        return int(min(LOOP_CAP, max(floor, 8 * lo + 0.999))) <= cap <= int(min(LOOP_CAP, max(floor, 8 * hi + 0.999)))

    t0 = time.time()
    rc, out = tool(["run", loop, build, "--suite", psuite, "--ids", "0", "1", "--jobs", "2", "--unchanged",
                    "--cap-run", str(LOOP_CAP), "--cap-floor", "2", "--root", root], work)
    took = time.time() - t0
    lres = {l.split("\t")[0]: l.split("\t") for l in proof_ast.read(os.path.join(loop, "results.tsv")).splitlines()[1:]
            if l.strip()} if rc == 0 else {}
    caps1 = proof_ast.read(os.path.join(loop, "caps.tsv")).splitlines()[1:] if rc == 0 else []
    rcs, outs = tool(["summary", loop], work)
    r0, r1 = lres.get("0", [""] * 5), lres.get("1", [""] * 5)
    rows = [c.split("\t") for c in caps1]
    first, again = cap_of(rows, "0", "first"), cap_of(rows, "0", "again")
    derived = (rc == 0 and derives(first, original_of(rows, "0"), 2) and cap_of(rows, "1", "first") == first
               and original_of(rows, "1") == original_of(rows, "0"))
    shown = "\n%s\n%s\n%.0f s" % (lres, caps1, took)
    if derived and first < LOOP_CAP:
        print("    the run's cap %d s, again %d s (the original's run %s s)" % (first, again, original_of(rows, "0")), flush=True)
        case("cut_by_time", again == min(4 * first, LOOP_CAP) and cap_of(rows, "1", "again") == again
             and r0[2] == "killed-by-time" and "cut at %d s and again, alone, at %d s" % (first, again) in r0[3]
             and rcs == 0 and "killed by time 1" in outs and "0 line" in outs
             and "P: cut at %d s and again at %d s: killed by time" % (first, again) in outs, out + outs + shown)
        case("cut_survivor", r1[2] == "survived" and "cut at %d s, ended alone under %d s" % (first, again) in r1[3]
             and "ended alone 1" in outs and "P: cut at %d s, ended alone under %d s: survived" % (first, again) in outs
             and "killed by P: 1 of 2" in outs, out + outs + shown)
    else:
        # the original's run took so long (over 2.4 s) that its cap reached --cap-run: no longer cap to run a cut
        # mutant again under, and each is killed by time at once, as the page says
        print("    the run's cap reached --cap-run %d s (the original's run %s s): no run again" % (LOOP_CAP, original_of(rows, "0")),
              flush=True)
        case("cut_by_time", derived and again is None and r0[2] == "killed-by-time"
             and "cut at %d s, no longer cap to run it under" % first in r0[3], out + outs + shown)
        case("cut_survivor", derived and r1[2] == "killed-by-time"
             and "cut at %d s, no longer cap to run it under" % first in r1[3], out + outs + shown)
    rc, out = tool(["run", loop, build, "--suite", psuite, "--ids", "0", "1", "2", "--unchanged", "--cap-run",
                    str(LOOP_CAP), "--cap-floor", "3", "--root", root], work)
    caps2 = proof_ast.read(os.path.join(loop, "caps.tsv")).splitlines()[1:] if rc == 0 else []
    rcs, outs = tool(["summary", loop], work)
    added = [c.split("\t") for c in caps2[len(caps1):]]
    groups = {}
    for c in [c.split("\t") for c in caps2]:
        if len(c) == 6 and c[2] == "first":
            groups[(c[3], c[4], c[5])] = groups.get((c[3], c[4], c[5]), 0) + 1
    case("cap_resumed", rc == 0 and caps2[:len(caps1)] == caps1 and caps1 and len(added) == 1
         and added[0][:3] == ["2", "P", "first"] and derives(int(added[0][3]), added[0][4], 3)
         and rcs == 0 and groups and all("%s s on %d rows" % (cap, n) in outs for (cap, _, _), n in groups.items()),
         out + outs + "\n%s\n%s" % (caps1, caps2))
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    for f in failures:
        print(f)
    print("proof_mutants_test: %d of 15 cases failed" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
