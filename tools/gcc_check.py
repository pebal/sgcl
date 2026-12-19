#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""A syntax check of the public headers with GCC (DESIGN 737): a second compiler
as a tool and a merge gate, on the pattern of tools/rules_lint.py.

Every public header under sgcl/ (every header outside a detail/ directory:
the umbrellas sgcl/sgcl.h and sgcl/<module>.h among them) is compiled alone,
in a translation unit of nothing else, with

    g++ -std=c++20 -fsyntax-only -Wall -Wextra -Wno-missing-field-initializers -I <tree>

(-Wno-missing-field-initializers because the fields structs, DESIGN 535, are
initialized by designated initializers on purpose; the headers of the
simulation, sgcl/sim.h and sgcl/sim/*.h, get -DSGCL_SIMULATION=1 as well, as
the library's simulation variant gives it to the programs that include them,
DESIGN 609) and every error and warning GCC prints is a finding: the file and line of
the diagnostic and its first line (the message, with the warning's flag).
The same diagnostic from several translation units is one finding. The
findings are sorted and compared with the baseline, tools/gcc_check_baseline.txt,
one line per finding: the file, the kind, the message and the text of the
source line with its white space collapsed, tab-separated (not the line
number, so that edits above a finding do not move it; a message's
instantiation details are left out, `[with ...]`, `{aka ...}` and the
template arguments inside its quoted names (`'task<int>'` is `'task<>'`),
and a key counts once per source line, so that one more instantiation of a
template is not a new finding: the baseline's count of a line is the number
of source lines that carry it). A finding the
baseline holds is listed as baselined and does not fail the run; a baseline
entry that matches nothing any more is reported as fixed (rewrite the file
with --write-baseline). The baseline holds warnings alone: a frozen warning is
a decision, a frozen error is a header no program compiled with GCC can
include. A baseline with an error in it is refused (exit 2, the entries
named, nothing compiled), and --write-baseline writes none while there is an
error (exit 1, the file as it was). A diagnostic inside the standard library (an
instantiation a header of the tree causes) is a finding of that header of
libstdc++, shown as <bits/x.h>:line, keyed by GCC's text: a new GCC moves
such lines, and the baseline is rewritten with it.

The headers' budget (tools/header_budget.py) checks the same self-containment
with clang and libc++; this tool is GCC's and libstdc++'s view of it, and
takes the header listing and the compile line from header_budget.py (its
table's `flags` lines are added here too). The compiler is
/opt/homebrew/bin/g++-16 by default, or --cxx, or $SGCL_GCC; without one the
run stops with status 77.

  tools/gcc_check.py                         every public header
  tools/gcc_check.py sgcl/net/*.h sgcl/net.h   the headers named (globs from the root, ** any depth)
  tools/gcc_check.py --write-baseline        freeze today's findings (the whole tree only)
  tools/gcc_check.py -j 8                    8 compiles at once (default: half the cores)
  tools/gcc_check.py --summary               the counts per module and per cause
  tools/gcc_check.py --log DIR               keep every translation unit's full diagnostics in DIR
  tools/gcc_check.py --memo DIR [--memo-verify N]   every header, GCC run only where its unit's inputs changed

--memo DIR (DESIGN 1341) keeps every header's diagnostics in DIR under a key
of what its unit reads (tools/unit_memo.py: GCC's binary and version, the
compile line, the SDK, every file the header's #include lines can reach with
the hash of its content; GCC's own directories, its libstdc++ among them,
stand in its identity). A header whose key holds an output is not compiled:
its stored diagnostics are read as GCC's, so the findings, their count per
line and the baseline are those of a run without the memo. --memo-verify N
compiles N headers the memo answered again; a difference drops the memo and
exits 2.

Exit status: 0 nothing new, 1 a new finding, 2 a header the compiler could
not read as a unit (a crash, a fatal error without a diagnostic) or a baseline
holding an error, 77 no compiler. The run time of the whole check is printed on the last line.
Not wired into the build; its own test is the ctest gcc_check_test.
"""

import argparse
import collections
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True   # no tools/__pycache__ left in the tree by a run of the gate
import header_budget  # noqa: E402  (the header listing, the compile line, the table, the names of std headers)
import unit_memo  # noqa: E402  (the memo of a unit's output, DESIGN 1341)

DEFAULT_CXX = "/opt/homebrew/bin/g++-16"
FLAGS = ["-fsyntax-only", "-Wall", "-Wextra", "-Wno-missing-field-initializers"]
SIM_FLAGS = ["-DSGCL_SIMULATION=1"]   # sgcl/sim.h and sgcl/sim/*.h: the simulation variant (DESIGN 609)
DIAGNOSTIC = re.compile(r"^(?P<file>[^:\n]+):(?P<line>\d+):(?:\d+:)? (?P<kind>fatal error|error|warning): (?P<text>.*)$")
# the parts of a message that name one instantiation: left out of the key
INSTANTIATION = re.compile(r" \[with .*?\]| \{aka .*?\}")
QUOTED = re.compile(r"'[^']*'")
TEMPLATE_ARGS = re.compile(r"(?<=\w)<[^<>]*>")


def without_arguments(text):
    """the message with the template arguments of its quoted names left out, innermost first, whatever the depth:
    'a<b<c> >' is 'a<>' (a stripped list is a placeholder until the end, so that the list around it is next)"""
    def strip(m):
        name = m.group(0)
        while True:
            shorter = TEMPLATE_ARGS.sub("\0", name)
            if shorter == name:
                return name.replace("\0", "<>")
            name = shorter
    return QUOTED.sub(strip, text)


def collapse(text):
    return " ".join(text.split())


def find_compiler(cxx):
    """the compiler to use: the one given (--cxx, else $SGCL_GCC), which is not replaced by another when it is
    missing; without one, the default, or any g++-NN on the PATH; None when there is none"""
    named = cxx or os.environ.get("SGCL_GCC")
    if named:
        return named if shutil.which(named) else None
    if shutil.which(DEFAULT_CXX):
        return DEFAULT_CXX
    for n in range(20, 12, -1):
        found = shutil.which("g++-%d" % n)
        if found:
            return found
    return None


def public_headers(root):
    """every header under sgcl/ outside a detail/ directory, root-relative, sorted"""
    out = []
    for dirpath, _, files in os.walk(os.path.join(root, "sgcl")):
        for f in files:
            if f.endswith(".h"):
                rel = os.path.relpath(os.path.join(dirpath, f), root).replace("\\", "/")
                if "detail" not in rel.split("/"):
                    out.append(rel)
    return sorted(out)


def shown_name(path, root):
    """sgcl/net/dns.h for a header of the tree, <bits/x.h> for one of the standard library, the path otherwise"""
    full = os.path.normpath(os.path.join(root, path)) if not os.path.isabs(path) else os.path.normpath(path)
    rel = os.path.relpath(full, root).replace("\\", "/")
    if not rel.startswith(".."):
        return rel, full
    std = header_budget.std_name(full)
    if std is not None:
        return "<%s>" % std, full
    return full, full


def parse(stderr, root):
    """{(shown file, full path, line, kind, message)} of GCC's diagnostics"""
    out = set()
    for line in stderr.splitlines():
        m = DIAGNOSTIC.match(line)
        if not m or m.group("file") in ("<stdin>", "cc1plus"):
            continue
        shown, full = shown_name(m.group("file"), root)
        kind = "error" if m.group("kind") == "fatal error" else m.group("kind")
        out.add((shown, full, int(m.group("line")), kind, m.group("text").strip()))
    return out


def header_args(cxx, root, flags, header):
    simulation = header == "sgcl/sim.h" or header.startswith("sgcl/sim/")
    return header_budget.compile_args(cxx, root, flags, FLAGS + (SIM_FLAGS if simulation else []))


def run_one(cxx, root, flags, header):
    """GCC over the header alone: (its diagnostics, its exit status, the seconds it took)"""
    start = time.time()
    p = subprocess.run(header_args(cxx, root, flags, header), input='#include <%s>\n' % header, capture_output=True,
                       text=True, cwd=root, errors="replace")
    return p.stderr, p.returncode, time.time() - start


def compile_one(cxx, root, flags, header, log_dir, stored=None):
    """One header: GCC's run, or the output a memo stored for the same inputs (stored: {'stderr', 'code'})"""
    if stored is not None:
        stderr, code, elapsed = stored["stderr"], stored["code"], 0.0
    else:
        stderr, code, elapsed = run_one(cxx, root, flags, header)
    if log_dir:
        with open(os.path.join(log_dir, header.replace("/", "__") + ".log"), "w", encoding="utf-8") as f:
            f.write(stderr)
    findings = parse(stderr, root)
    failed = None
    if code not in (0, 1) or (code == 1 and not any(k == "error" for _, _, _, k, _ in findings)):
        last = [l for l in stderr.splitlines() if l.strip()]
        failed = "exit %d: %s" % (code, last[-1] if last else "")
    return header, findings, failed, elapsed, stderr, code


class Sources:
    def __init__(self):
        self.files = {}

    def line(self, path, n):
        if path not in self.files:
            try:
                with open(path, encoding="utf-8", errors="replace") as f:
                    self.files[path] = f.read().split("\n")
            except OSError:
                self.files[path] = []
        lines = self.files[path]
        return lines[n - 1] if 0 < n <= len(lines) else ""


def key_of(sources, finding):
    shown, full, line, kind, text = finding
    return (shown, kind, collapse(without_arguments(INSTANTIATION.sub("", text))), collapse(sources.line(full, line)))


def read_baseline(path):
    entries = collections.Counter()
    if not os.path.exists(path):
        return entries
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t", 3)
            if len(parts) == 4:
                entries[tuple(parts)] += 1
    return entries


def frozen_errors(entries):
    """the baseline's entries that are errors, which it may not hold"""
    return sorted(k for k in entries if k[1] != "warning")


def write_baseline(path, keys, cxx_version):
    with open(path, "w", encoding="utf-8") as f:
        f.write("# The GCC check's findings frozen on the day the check came (tools/gcc_check.py, DESIGN 737).\n")
        f.write("# One line per finding: file, kind, message and the text of its line, white space collapsed,\n")
        f.write("# tab-separated. A finding listed here does not fail the check; a fix leaves its line to\n")
        f.write("# --write-baseline. Warnings alone: an error is refused here. Compiler: %s.\n" % cxx_version)
        for k in sorted(keys.elements()):
            f.write("\t".join(k) + "\n")


def module_of(shown):
    if shown.startswith("<"):
        return "libstdc++"
    return header_budget.module_of(shown)


def cause_of(kind, text):
    """the warning's flag, or the first words of an error"""
    m = re.search(r"\[(-W[^\]]+)\]$", text)
    if m:
        return m.group(1)
    if kind == "warning":
        return "warning"
    for pattern, cause in (
        (r"was not declared in this scope|does not name a type|is not a member of|has not been declared", "error: not declared"),
        (r"static assertion failed", "error: static assertion"),
        (r"need 'typename'|dependent-name", "error: typename"),
        (r"expected primary-expression|expected '>'|'template' keyword", "error: template keyword"),
    ):
        if re.search(pattern, text):
            return cause
    return "error: other"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=TREE, help="the tree (default: the one this script lies in)")
    ap.add_argument("--cxx", default=None, help="the GCC to use (default: %s, or $SGCL_GCC)" % DEFAULT_CXX)
    ap.add_argument("--table", default=None, help="the header budget's table, for its flags (default: tools/header_budget.txt of the tree)")
    ap.add_argument("--baseline", default=None, help="the baseline file (default: tools/gcc_check_baseline.txt of the tree)")
    ap.add_argument("--write-baseline", action="store_true", help="write today's findings as the baseline")
    ap.add_argument("-j", "--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    ap.add_argument("--summary", action="store_true", help="the counts per module and per cause")
    ap.add_argument("--log", help="keep every unit's full diagnostics in this directory")
    ap.add_argument("--memo", metavar="DIR", help="a memo of every header's diagnostics keyed by what its unit reads "
                    "(tools/unit_memo.py, DESIGN 1341): a header whose inputs a run already read is not compiled again")
    ap.add_argument("--memo-verify", metavar="N", type=int, default=0,
                    help="with --memo: compile N headers the memo answered again and compare; a difference drops the "
                    "memo and exits 2")
    ap.add_argument("headers", nargs="*", help="the headers to check (globs from the root); default: every public header")
    a = ap.parse_args()
    if a.memo_verify < 0 or (a.memo_verify and not a.memo):
        sys.stderr.write("gcc_check: --memo-verify takes a number of at least 0, and --memo beside it\n")
        return 2

    root = os.path.abspath(a.root)
    baseline_path = a.baseline or os.path.join(root, "tools", "gcc_check_baseline.txt")
    table_path = a.table or os.path.join(root, "tools", "header_budget.txt")
    if a.write_baseline and a.headers:
        sys.stderr.write("gcc_check: --write-baseline needs the whole tree (no headers named)\n")
        return 2
    frozen = [] if a.write_baseline else frozen_errors(read_baseline(baseline_path))
    if frozen:
        for k in frozen:
            print("gcc_check: an error in the baseline: %s: %s: %s" % (k[0], k[2], k[3]))
        print("gcc_check: %s holds %d %s: fix the header; no error is frozen" % (
            baseline_path, len(frozen), "error" if len(frozen) == 1 else "errors"))
        return 2
    cxx = find_compiler(a.cxx)
    if cxx is None:
        sys.stderr.write("gcc_check: no GCC: %s, $SGCL_GCC, --cxx or a g++-NN on the PATH\n" % DEFAULT_CXX)
        return 77
    version = subprocess.run([cxx, "--version"], capture_output=True, text=True).stdout.split("\n")[0].strip()
    flags = header_budget.Table(table_path).flags if os.path.exists(table_path) else []

    headers = public_headers(root)
    if a.headers:
        headers = [h for h in headers if h in a.headers or any(header_budget.glob_match(g, h) for g in a.headers)]
    if not headers:
        sys.stderr.write("gcc_check: no public header to check under %s\n" % root)
        return 2
    if a.log:
        os.makedirs(a.log, exist_ok=True)

    start = time.time()
    findings = set()
    failed = []
    times = []
    memo, keys, stored, key_seconds = None, {}, {}, 0.0
    if a.memo:
        # the compiler's own directories (its libstdc++ among them) stand in its identity; GCC is Homebrew's, its
        # Cellar path naming the version
        prefix = os.path.dirname(os.path.dirname(os.path.realpath(shutil.which(cxx) or cxx)))
        # the SDK GCC reads is the one it reports (the Command Line Tools' it was configured with), not xcrun's
        sdk = unit_memo.compiler_sysroot(cxx)
        memo = unit_memo.Memo(a.memo, "gcc_check", {
            "cxx": unit_memo.binary_identity(shutil.which(cxx) or cxx), "version": version, "root": root,
            "toolchain": unit_memo.toolchain_identity([prefix], sdk)})
        walk = unit_memo.IncludeWalk(unit_memo.toolchain_dirs([prefix], sdk))
        for h in headers:
            args = header_args(cxx, root, flags, h)
            files, clear = walk.closure(os.path.join(root, h), unit_memo.search_dirs(args, root), unit_memo.defines(args),
                                        unit_memo.forced_includes(args), root)
            if not clear:
                memo.opaque += 1
                continue
            keys[h] = memo.key({"header": h, "args": args}, files)
            got = memo.get(keys[h])
            if got is None:
                memo.misses += 1
            else:
                memo.hits += 1
                stored[h] = got
        key_seconds = time.time() - start
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as pool:
        for header, found, fail, elapsed, stderr, code in pool.map(
                lambda h: compile_one(cxx, root, flags, h, a.log, stored.get(h)), headers):
            findings |= found
            times.append((elapsed, header))
            if fail:
                failed.append((header, fail))
            elif memo and header in keys and header not in stored:
                memo.put(keys[header], {"stderr": stderr, "code": code})
        verified, differ = 0, []
        if memo and a.memo_verify:
            again = unit_memo.sample(sorted(stored), a.memo_verify)
            for h, (stderr, code, _) in zip(again, pool.map(lambda h: run_one(cxx, root, flags, h), again)):
                verified += 1
                if stderr != stored[h]["stderr"] or code != stored[h]["code"]:
                    differ.append(h)
    elapsed = time.time() - start
    if differ:
        dropped = memo.drop()
        print("gcc_check: --memo-verify: %d of %d headers differ from the memo (%s): the memo dropped (%d entries); "
              "run again without it" % (len(differ), verified, ", ".join(differ[:5]), dropped))
        return 2
    if memo:
        print("gcc_check: memo %s: %s; %d verified; keys %.1f s; %d pruned" % (
            memo.dir, memo.summary(), verified, key_seconds, memo.prune()))

    sources = Sources()
    baseline = read_baseline(baseline_path)
    remaining = collections.Counter(baseline)
    current = collections.Counter()
    lines_seen = set()
    rows = []   # (shown, line, kind, text, state)
    for finding in sorted(findings, key=lambda f: (f[0], f[2], f[3], f[4])):
        shown, full, line, kind, text = finding
        key = key_of(sources, finding)
        if (key, full, line) in lines_seen:   # one more instantiation at a line already counted
            continue
        lines_seen.add((key, full, line))
        current[key] += 1
        if remaining[key] > 0:
            remaining[key] -= 1
            state = "baselined"
        else:
            state = "NEW"
        rows.append((shown, line, kind, text, state))

    for shown, line, kind, text, state in rows:
        print("%s:%d: %s: %s [%s]" % (shown, line, kind, text, state))
    fixed = sum(remaining.values())
    if fixed and not a.headers:
        print("== %d baseline %s nothing any more (fixed: run --write-baseline)" % (
            fixed, "entry matches" if fixed == 1 else "entries match"))
        for k in sorted(remaining.elements()):
            print("  %s: %s: %s" % (k[0], k[1], k[2]))
    for header, why in sorted(failed):
        print("== unit failed: %s: %s" % (header, why))
    if a.summary:
        by_module = collections.Counter(module_of(r[0]) for r in rows)
        by_cause = collections.Counter((module_of(r[0]), cause_of(r[2], r[3])) for r in rows)
        print("== per module: " + " ".join("%s=%d" % (m, n) for m, n in sorted(by_module.items())))
        for (m, c), n in sorted(by_cause.items()):
            print("  %-12s %4d  %s" % (m, n, c))
        print("== slowest: " + ", ".join("%s %.1f s" % (h, t) for t, h in sorted(times, reverse=True)[:5]))

    unfrozen = a.write_baseline and bool(frozen_errors(current))
    if unfrozen:
        print("gcc_check: baseline not written: an error is not frozen, fix the header")
    elif a.write_baseline and not failed:
        write_baseline(baseline_path, current, version)
        print("gcc_check: baseline written, %d entries" % sum(current.values()))
    new = sum(1 for r in rows if r[4] == "NEW")
    errors = sum(1 for r in rows if r[2] == "error")
    print("gcc_check: %d headers, %d findings (%d errors, %d warnings; %d new, %d baselined, %d fixed) in %.0f s (-j %d, %s)" % (
        len(headers), len(rows), errors, len(rows) - errors, new, len(rows) - new, fixed, elapsed, a.jobs, version))
    if failed:
        return 2
    if unfrozen or (new and not a.write_baseline):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
