#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The test of the coroutine-frame check, tools/coro_stack_spill.py (DESIGN 823).

The fixtures in tests/tools/coro_stack_spill/:

  1. udp_wait.cpp (the program of the LLVM report, the UDP receive's shape) and
     browse.cpp with browse_parts.cpp (the DNS-SD browser's shape), each with
     its helper inline and, -DHELPER_NOINLINE, out of line, built at -O2 and
     -O3 with Apple's clang (/usr/bin/clang++) and Homebrew's
     (/opt/homebrew/opt/llvm/bin/clang++ over the system libc++), and run: the
     program prints OK or WRONG, the oracle, and the tool's verdict on the
     coroutine's object must be the same (a finding in the coroutine's resume
     clone exactly when the program read another stack's bytes). Across the
     builds both verdicts must occur;
  2. frames.s, assembled: the clones of nine small coroutines, of which the
     tool reports `_keep.resume` and `_swapat.resume` (a stale address as an
     atomic swap's memory operand), and with --at-load also `_number.resume`,
     `_tagged.resume` and `_swapped.resume` (the loads it only reads as data,
     or overwrites by the swap's load);
     `_restored.resume` is smtp's `authenticate` in miniature (a slot written
     again before every read: a linear scan's false positive), never reported;
  3. --allow: an allow line for the finding makes the run clean, one that
     matches nothing is an error, one without a reason stops it (exit 2);
  4. a path that does not exist, a file that is not an arm64 Mach-O object, an
     llvm-objdump that does not exist: exit 2.

  tests/tools/coro_stack_spill_test.py [--keep DIR]

Exit status 0 when every check passes, 77 (a skip for ctest) without an
llvm-objdump (tools/coro_stack_spill.py's default) or without a clang.
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, "tools", "coro_stack_spill.py")
FIXTURES = os.path.join(HERE, "coro_stack_spill")
sys.path.insert(0, os.path.join(TREE, "tools"))
sys.dont_write_bytecode = True   # no tools/__pycache__ left in the tree by the test
import coro_stack_spill  # noqa: E402

APPLE = "/usr/bin/clang++"
BREW = "/opt/homebrew/opt/llvm/bin/clang++"

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print("FAIL: " + what)


def run(*args):
    r = subprocess.run([sys.executable, "-I", TOOL, "-j", "2"] + list(args), capture_output=True, text=True,
                       timeout=300)
    clones = set()
    for line in r.stdout.splitlines():
        if not line.startswith(" ") and ": " in line:
            clones.add(line.split(": ")[1])
    return r.returncode, clones, r.stdout + r.stderr


def compilers():
    """[(tag, argv prefix)] of the clangs on this machine."""
    out = []
    sdk = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True).stdout.strip()
    if os.path.exists(APPLE):
        out.append(("apple", [APPLE]))
    if os.path.exists(BREW) and sdk:
        out.append(("brew", [BREW, "-nostdinc++", "-isystem", sdk + "/usr/include/c++/v1", "-isysroot", sdk]))
    return out


def build(cc, src, obj, flags):
    r = subprocess.run(cc + ["-std=c++20"] + flags + ["-c", src, "-o", obj], capture_output=True, text=True,
                       timeout=300)
    return r.returncode == 0, r.stderr


def reproducers(work, ccs):
    verdicts = set()
    cases = [("udp_wait", ["udp_wait.cpp"], "__Z7receiveP4socki.resume"),
             ("browse", ["browse.cpp", "browse_parts.cpp"], "__Z6browseP5inbox.resume")]
    for tag, cc in ccs:
        for opt in ("-O2", "-O3"):
            for name, srcs, clone in cases:
                for variant, defs in (("inline", []), ("noinline", ["-DHELPER_NOINLINE"])):
                    stem = os.path.join(work, f"{name}_{tag}{opt}_{variant}")
                    objs = []
                    ok = True
                    for src in srcs:
                        obj = stem + "_" + os.path.splitext(src)[0] + ".o"
                        built, err = build(cc, os.path.join(FIXTURES, src), obj, [opt] + defs)
                        check(built, f"{name} {tag} {opt} {variant}: {src} compiles: {err[-300:]}")
                        ok = ok and built
                        objs.append(obj)
                    if not ok:
                        continue
                    r = subprocess.run(cc + objs + ["-o", stem], capture_output=True, text=True, timeout=300)
                    check(r.returncode == 0, f"{name} {tag} {opt} {variant}: links: {r.stderr[-300:]}")
                    if r.returncode != 0:
                        continue
                    p = subprocess.run([stem], capture_output=True, text=True, timeout=60)
                    wrong = p.stdout.startswith("WRONG")
                    check(wrong or p.stdout.startswith("OK"), f"{name} {tag} {opt} {variant}: the program "
                          f"answers OK or WRONG: {p.stdout!r}")
                    code, found, text = run(objs[0])
                    verdict = code == 1 and clone in found
                    check(code in (0, 1), f"{name} {tag} {opt} {variant}: the tool runs: {text[-300:]}")
                    check(verdict == wrong, f"{name} {tag} {opt} {variant}: the tool says "
                          f"{'a finding' if verdict else 'clean'}, the program {'WRONG' if wrong else 'OK'}"
                          f": {text[-600:]}")
                    check(found <= {clone}, f"{name} {tag} {opt} {variant}: no finding but in {clone}: {found}")
                    print(f"{name} {tag} {opt} {variant}: {'WRONG' if wrong else 'OK'}, "
                          f"{'finding' if verdict else 'clean'}")
                    verdicts.add(wrong)
    check(verdicts == {True, False}, f"the reproducers give both verdicts across the builds: {verdicts}")


def frames(work, cc):
    obj = os.path.join(work, "frames.o")
    r = subprocess.run([cc[0], "-c", os.path.join(FIXTURES, "frames.s"), "-o", obj], capture_output=True, text=True,
                       timeout=300)
    check(r.returncode == 0, "frames.s assembles: " + r.stderr[-300:])
    if r.returncode != 0:
        return None
    code, found, text = run(obj)
    check(code == 1 and found == {"_keep.resume", "_swapat.resume"},
          f"frames.s: _keep.resume and _swapat.resume alone: {code} {found} {text[-600:]}")
    code, found, text = run("--at-load", obj)
    check(code == 1 and found == {"_keep.resume", "_number.resume", "_tagged.resume", "_swapped.resume",
                                  "_swapat.resume"},
          f"frames.s --at-load: the loads too: {code} {found}")
    return obj


def allow_files(work, obj):
    good = os.path.join(work, "allow.txt")
    with open(good, "w") as f:
        f.write("# the fixture's own defects\n_keep.resume  kept on purpose by the fixture\n"
                "_swapat.resume  kept on purpose by the fixture\n")
    code, found, text = run("--allow", good, obj)
    check(code == 0, f"--allow: the allowed finding is not one: {code} {text[-300:]}")
    stray = os.path.join(work, "stray.txt")
    with open(stray, "w") as f:
        f.write("_keep.resume  kept on purpose\n_swapat.resume  kept on purpose\n_number.resume  matches nothing\n")
    code, found, text = run("--allow", stray, obj)
    check(code == 1 and "matches no finding" in text, f"--allow: a line that matches nothing: {code} {text[-300:]}")
    bad = os.path.join(work, "bad.txt")
    with open(bad, "w") as f:
        f.write("_keep.resume\n")
    code, found, text = run("--allow", bad, obj)
    check(code == 2 and "without a reason" in text, f"--allow: a line without a reason: {code} {text[-300:]}")


def bad_inputs(work, obj):
    code, _found, text = run(os.path.join(work, "no-such.o"))
    check(code == 2, f"a path that does not exist: exit 2: {code} {text[-200:]}")
    plain = os.path.join(work, "plain.o")
    with open(plain, "w") as f:
        f.write("not an object\n")
    code, _found, text = run(plain)
    check(code == 2 and "no arm64 Mach-O object" in text, f"a file that is not an object: exit 2: {code} {text}")
    code, _found, text = run("--objdump", os.path.join(work, "no-objdump"), obj)
    check(code == 2, f"an llvm-objdump that does not exist: exit 2: {code} {text[-200:]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--keep", help="build in this directory and keep it")
    args = ap.parse_args()
    if coro_stack_spill.find_tool(coro_stack_spill.OBJDUMP_CANDIDATES) is None:
        print("coro_stack_spill_test: no llvm-objdump (brew install llvm): skipped")
        return 77
    ccs = compilers()
    if not ccs:
        print("coro_stack_spill_test: no clang: skipped")
        return 77
    work = args.keep or tempfile.mkdtemp(prefix="coro_stack_spill_test.")
    os.makedirs(work, exist_ok=True)
    try:
        reproducers(work, ccs)
        obj = frames(work, ccs[0][1])
        if obj:
            allow_files(work, obj)
            bad_inputs(work, obj)
    finally:
        if not args.keep:
            shutil.rmtree(work, ignore_errors=True)
    if failures:
        print(f"coro_stack_spill_test: {len(failures)} failures")
        return 1
    print("coro_stack_spill_test: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
