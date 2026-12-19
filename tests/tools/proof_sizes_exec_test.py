#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/proof_sizes_exec.py (DESIGN 1384).

  same_seed     the same seed twice gives the same files byte for byte; another seed gives other files
  both_truths   every form gives a case true by construction and one false
  every_kind    a site of every kind but the assert is planted false somewhere in seed 1, and every site the
                generator makes is in the plain text the tool reads and in the run text the driver runs
  matching      a line of the tool's output finds its site by its file, its line and its text, and a line whose text
                is another site's does not
  unlisted      a site the tool prints nothing for, where a run stops, is a wrong proof ("listed nowhere"); one where
                no run stops is counted as unlisted; neither, for a case the tool failed on (a tool error)
  loop_line     the tool's refusal of a loop's invariant in its own words makes the invariant's sites on its line
                untranslated, and nothing else there: a difference in the loop's condition on the same line that the
                tool printed nothing for stays listed nowhere, a wrong proof where a run stops there
  no_runtime    a compiler without the sanitizers' runtime (a stand-in script refusing every -fsanitize link): status
                77 and one line, nothing checked; skipped with a line where z3 is absent
  old_tool      the forms of round 7's defects (h.region, h.class) against round 7's tool, 0c6272d2f, read from the
                history: status 1, a wrong proof at `m[i]` of `T m[2][3]` checked below 3 (R7-D1) and at an index
                below the size of a tiny at another N (R7-D2); skipped with a line where the history does not hold
                that commit, or where clang or z3 is absent

All but the last run no compiler (--offline runs them alone); the last runs the generated cases' tool and driver,
through the script's own caps.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SCRIPT = os.path.join(ROOT, "tools", "proof_sizes_exec.py")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.dont_write_bytecode = True
import proof_sizes_exec as X  # noqa: E402

OLD = "0c6272d2f"
failures = []


def check(name, ok, words=""):
    print("%-12s %s%s" % (name, "ok" if ok else "FAILED", (": " + words) if words and not ok else ""))
    if not ok:
        failures.append(name)


def tree(d):
    out = {}
    for base, _, files in os.walk(d):
        for f in files:
            p = os.path.join(base, f)
            with open(p, "rb") as h:
                out[os.path.relpath(p, d)] = h.read()
    return out


def emit(d, seed):
    r = subprocess.run([sys.executable, "-I", SCRIPT, "--emit", d, "--seeds", str(seed)], capture_output=True, text=True)
    return r.returncode, tree(d)


def main(argv):
    # --offline: the four checks that run no compiler alone
    offline = "--offline" in argv
    flags = [x for x in argv if x != "--offline"]
    work = tempfile.mkdtemp(prefix="proof_sizes_exec_test.")
    try:
        a = emit(os.path.join(work, "a"), 1)
        b = emit(os.path.join(work, "b"), 1)
        c = emit(os.path.join(work, "c"), 2)
        check("same_seed", a[0] == 0 and a[1] and a[1] == b[1] and
              {k.replace("seed2", "seed1"): v for k, v in c[1].items()} != a[1],
              "status %s, %d files, equal to the second %s" % (a[0], len(a[1]), a[1] == b[1]))

        G = X.generate(1, False)
        forms = {}
        for case in G.cases:
            forms.setdefault(case.form, set()).add(case.truth)
        lacking = [f for f, t in forms.items() if f != "shared" and t != {True, False}]
        check("both_truths", not lacking and len(forms) > 20, "forms without both truths: %s" % lacking)

        planted = {s.kind for s in G.sites if s.truth is False}
        missing = [k for k in X.KINDS if k != "assert" and k not in planted]
        bs = X.batches_of(G, 40)
        placed, runs = {}, []
        for fam, ns, cases, shared in bs:
            files, run, pl = X.header_batch(G, cases, shared) if fam == "h" else X.source_batch(G, cases)
            placed.update(pl)
            runs.append(run)
        run_text = "\n".join(runs)
        unplaced = [s.id for s in G.sites if s.id not in placed]
        unrun = [s.id for s in G.sites if not re.search(r"[(, ]%d\)" % s.id, run_text)]
        check("every_kind", not missing and not unplaced and not unrun,
              "kinds never planted false %s, sites not in the plain text %s, not in the run text %s"
              % (missing, unplaced[:5], unrun[:5]))

        s = next(x for x in G.sites if x.kind == "idx" and x.case.fam == "h")
        f, line, t = placed[s.id]
        good = "holds  line %4d %s: %s: within the region" % (line, s.case.members[-1].name, t)
        bad = "holds  line %4d %s: %sX: within the region" % (line, s.case.members[-1].name, t)
        v1, u1 = X.tool_verdicts(good, placed, "sgcl/core/tiny.h")
        v2, u2 = X.tool_verdicts(bad, placed, "sgcl/core/tiny.h")
        check("matching", v1.get(s.id) == "holds" and not u1 and s.id not in v2 and len(u2) == 1,
              "%r %r / %r %r" % (v1, u1, v2, u2))

        # a site the tool prints nothing for, where a run stops, is a wrong proof (the tool's exit 0 claims it holds);
        # one where no run stops is only counted; a case the tool failed on (a tool error) is neither
        Gn = X.generate(1, False, ["s.narrow"])
        bs_n = X.batches_of(Gn, 40)
        cases_n = [c for fam, ns, cases, shared in bs_n for c in cases]
        planted = [x for x in Gn.sites if x.truth is False]
        stops = {x.id: "first" for x in planted}
        T = X.Tally()
        empty, _ = X.tool_verdicts("", {}, "sgcl/core/note.h")
        X.compare(Gn, T, empty, [], stops, {}, {x.id: 1 for x in Gn.sites}, [], cases_n)
        T2 = X.Tally()
        T2.errored = {(1, c.name) for c in cases_n}
        X.compare(Gn, T2, empty, [], stops, {}, {x.id: 1 for x in Gn.sites}, [], cases_n)
        check("unlisted", planted and len(T.wrong) == len(planted) and all(w[5] == "listed nowhere" for w in T.wrong)
              and T.by_kind.get(("unlisted", "conv"), 0) == len([x for x in Gn.sites if x.truth is not False])
              and not T2.wrong,
              "%d planted false, %d wrong proofs, %r, errored: %d wrong" % (len(planted), len(T.wrong), T.by_kind, len(T2.wrong)))

        # the tool's refusal of a loop's invariant speaks for the invariant's sites on its line alone: a difference in
        # the loop's condition on the same line, which the tool printed nothing for, stays listed nowhere and, where a
        # run stops there, is a wrong proof
        Gx = X.generate(1, False, ["s.cond"])
        bs_x = X.batches_of(Gx, 40)
        placed_x = {}
        for fam, ns, cases, shared in bs_x:
            placed_x.update(X.source_batch(Gx, cases)[2])
        inv = next(x for x in Gx.sites if x.kind == "inv" and x.case.truth is False)
        dif = next(x for x in Gx.sites if x.kind == "sub" and x.case is inv.case)
        f, line, t = placed_x[inv.id]
        same_line = placed_x[dif.id][:2] == (f, line)
        v3, u3 = X.tool_verdicts("     %s:%d pick: a loop: not translated: an invariant over a loop with a jump" % (f, line),
                                 placed_x, "sgcl/core/note.h")
        T3 = X.Tally()
        X.compare(Gx, T3, v3, u3, {dif.id: "first"}, {}, {x.id: 1 for x in Gx.sites}, [],
                  [c for fam, ns, cases, shared in bs_x for c in cases])
        check("loop_line", same_line and v3.get(inv.id) == "S2" and dif.id not in v3 and len(u3) == 1
              and any(w[1] == dif.case.name and w[5] == "listed nowhere" for w in T3.wrong),
              "same line %s, %r %r %r, wrong %r" % (same_line, v3.get(inv.id), v3.get(dif.id), u3, T3.wrong[:2]))

        # a compiler whose sanitizers' runtime is absent: one line and status 77, nothing checked (a stand-in that
        # refuses every link with -fsanitize, as a clang without compiler-rt does, and builds anything else)
        fake = os.path.join(work, "fakecxx")
        with open(fake, "w") as h:
            h.write('#!/bin/sh\ncase "$*" in\n  *-fsanitize*) echo "ld: library not found for -lclang_rt.asan" >&2; '
                    'exit 1;;\nesac\nexit 0\n')
        os.chmod(fake, 0o755)
        r = subprocess.run([sys.executable, "-I", SCRIPT, "--seeds", "1", "--cxx", fake, "--cxx-flags="],
                           capture_output=True, text=True, timeout=120)
        lines = r.stdout.strip().splitlines()
        if r.returncode == 77 and lines and "no z3" in lines[-1]:
            print("no_runtime   skipped: %s" % lines[-1])
        else:
            check("no_runtime", r.returncode == 77 and len(lines) == 1 and "sanitizers' runtime is absent" in lines[0],
                  "status %s: %r" % (r.returncode, lines[-3:]))

        old = os.path.join(work, "old")
        os.makedirs(old)
        got = True
        for f in ("proof_sizes.py", "proof_ast.py"):
            r = subprocess.run(["git", "-C", ROOT, "show", "%s:tools/%s" % (OLD, f)], capture_output=True, text=True)
            if r.returncode != 0:
                got = False
                break
            with open(os.path.join(old, f), "w") as h:
                h.write(r.stdout)
        if offline:
            print("old_tool     skipped: --offline")
        elif not got:
            print("old_tool     skipped: the history holds no %s (a checkout without the private history)" % OLD)
        else:
            r = subprocess.run([sys.executable, "-I", SCRIPT, "--seeds", "1", "--only", "h.region,h.class", "--tool", old,
                                ] + flags, capture_output=True, text=True, timeout=560)
            if r.returncode == 77:
                print("old_tool     skipped: %s" % r.stdout.strip().splitlines()[-1:])
            else:
                wrong = [l for l in r.stdout.splitlines() if l.startswith("WRONG PROOF")]
                d1 = any("(h.region)" in l and "below 3 (R7-D1" in l for l in wrong)
                d2 = any("(h.class)" in l and "M = N + 1" in l for l in wrong)
                check("old_tool", r.returncode == 1 and d1 and d2,
                      "status %s, R7-D1 %s, R7-D2 %s:\n%s" % (r.returncode, d1, d2, "\n".join(r.stdout.splitlines()[-30:])))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("proof_sizes_exec_test: %d failed" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
