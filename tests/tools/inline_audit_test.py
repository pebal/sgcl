#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/inline_audit.py (DESIGN 664).

A scratch tree (sgcl/a.h with an inline function and a template, sgcl/b.h,
sgcl/bad.h that does not compile, src/x.h, sgcl/self.h that includes itself
again through sgcl/detail/self_part.h) is read by the tool with good
arguments and with the arguments it must refuse; every refusal must exit
with status 2 and leave every file as it was:

  usage        no arguments: status 2 and the usage line
  list         <tree> sgcl/a.h <new file>: status 0, the two bodies of a.h,
               each row naming <tree>/sgcl/a.h
  rerun        the same over the list it wrote: status 0, the same list
  swapped      <tree> <out> sgcl/b.h, the arguments in the wrong order (the
               run that emptied a library header): refused, b.h kept
  header_out   <tree> sgcl/a.h sgcl/b.h: an output under sgcl/: refused
  src_out      <tree> sgcl/a.h src/x.h: an output under src/: refused
  own_tree     an output under the sgcl/ of the tree the tool lies in, the
               fixture being another tree: refused, nothing created
  foreign      an output that exists and is not the tool's list: refused
  no_header    an umbrella that is not in the tree: refused
  no_tree      a first argument that holds no sgcl/: refused
  clang_error  sgcl/bad.h: status 1, nothing written
  self         <tree> sgcl/self.h <new file> (package 1540; the form of
               sgcl/encoding/cbor.h and json.h): status 0, its body of 5
               lines named in <tree>/sgcl/self.h, self_part.h's body in its
               own file and none of it charged to self.h (the tool before
               1540 read self.h as clang's main file: status 1, nothing
               written)

  tests/tools/inline_audit_test.py [--tool PATH] [--keep DIR]

--tool runs another version of the tool on the same cases (the script used
before, .agent/handoff/int-scripts/inline_audit.py, writes an empty list
over b.h, src/x.h and the foreign file and fails 9 of the 11 cases of its
time; the tool before package 1540 fails `self`). The
exit status is 0 when every case passes, 77 (skipped) without clang++."""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

FILES = {
    "sgcl/a.h": "#pragma once\ninline int f() {\n    return 1;\n}\ntemplate<class T>\nT g(T t) {\n    return t;\n}\n",
    "sgcl/b.h": "#pragma once\n// b.h: a library header the tool must never write\nint h();\n",
    "sgcl/bad.h": "#pragma once\ninline int broken( { return 1; }\n",
    "src/x.h": "#pragma once\n// src/x.h: a private header\n",
    # a header that reaches itself again through a header it includes, at its end, as sgcl/encoding/cbor.h does
    "sgcl/self.h": "#pragma once\ninline int self_long() {\n    int x = 1;\n    x += 2;\n    return x;\n}\n"
                   "#include <sgcl/detail/self_part.h>\n",
    "sgcl/detail/self_part.h": "#pragma once\n#include <sgcl/self.h>\ninline int part_body() {\n"
                               "    return self_long() + 1;\n}\n",
}


def snapshot(root):
    out = {}
    for d, _, fs in os.walk(root):
        for f in fs:
            p = os.path.join(d, f)
            with open(p, "rb") as fh:
                out[os.path.relpath(p, root)] = fh.read()
    return out


def main():
    args = sys.argv[1:]
    tool = os.path.join(TREE, "tools", "inline_audit.py")
    keep = None
    while args:
        a = args.pop(0)
        if a == "--tool":
            tool = os.path.abspath(args.pop(0))
        elif a == "--keep":
            keep = os.path.abspath(args.pop(0))
        else:
            sys.exit("usage: inline_audit_test.py [--tool PATH] [--keep DIR]")
    if not shutil.which("clang++"):
        print("inline_audit_test: no clang++: skipped")
        return 77
    work = keep or tempfile.mkdtemp(prefix="inline_audit_test.")
    tree = os.path.join(work, "tree")
    outs = os.path.join(work, "out")
    os.makedirs(outs, exist_ok=True)
    for rel, text in FILES.items():
        os.makedirs(os.path.dirname(os.path.join(tree, rel)), exist_ok=True)
        with open(os.path.join(tree, rel), "w") as f:
            f.write(text)
    listed = os.path.join(outs, "a.tsv")
    foreign = os.path.join(outs, "notes.txt")
    with open(foreign, "w") as f:
        f.write("notes kept by hand\n")
    # a path under the sgcl/ of the tree the tool lies in, which must not exist
    own = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(tool))), "sgcl", "inline_audit_test.tsv")
    if os.path.exists(own):
        sys.exit(f"inline_audit_test: {own} exists already")

    def run(*argv):
        r = subprocess.run([sys.executable, "-I", tool, *argv], capture_output=True, text=True, timeout=300, cwd=work)
        return r.returncode, r.stdout, r.stderr

    failures = []

    def refused(name, argv, created=None):
        before = snapshot(work)
        code, _, err = run(*argv)
        after = snapshot(work)
        changed = sorted(k for k in set(before) | set(after) if before.get(k) != after.get(k))
        if code != 2 or changed or (created and os.path.exists(created)):
            failures.append(f"{name}: status {code} (2 expected), changed {changed or 'nothing'}"
                            + (f", created {created}" if created and os.path.exists(created) else "")
                            + (f"; stderr: {err.strip()[:200]}" if err.strip() else ""))

    code, _, err = run()
    if code != 2 or "inline_audit.py <tree> <umbrella.h> <out.tsv>" not in err:
        failures.append(f"usage: status {code}, stderr: {err.strip()[:200]}")

    code, out, err = run(tree, "sgcl/a.h", listed)
    rows = open(listed).read().splitlines() if os.path.exists(listed) else []
    names = sorted(r.split("\t")[4] + ":" + r.split("\t")[5] for r in rows if len(r.split("\t")) == 9)
    heads = sorted({r.split("\t")[0] for r in rows})
    if code != 0 or out.strip() != "2" or names != ["f:0", "g:1"] or heads != [tree + "/sgcl/a.h"]:
        failures.append(f"list: status {code}, printed {out.strip()!r}, rows {names} in {heads} (f:0, g:1 in "
                        f"{tree}/sgcl/a.h expected); {err.strip()[:200]}")

    first = open(listed).read() if os.path.exists(listed) else None
    code, _, err = run(tree, "sgcl/a.h", listed)
    if code != 0 or first is None or open(listed).read() != first:
        failures.append(f"rerun: status {code} over its own list (0 expected); {err.strip()[:200]}")

    refused("swapped", [tree, os.path.join(outs, "b.tsv"), os.path.join(tree, "sgcl/b.h")])
    refused("header_out", [tree, "sgcl/a.h", os.path.join(tree, "sgcl/b.h")])
    refused("src_out", [tree, "sgcl/a.h", os.path.join(tree, "src/x.h")])
    refused("own_tree", [tree, "sgcl/a.h", own], created=own)
    refused("foreign", [tree, "sgcl/a.h", foreign])
    refused("no_header", [tree, "sgcl/none.h", os.path.join(outs, "none.tsv")])
    refused("no_tree", [outs, "sgcl/a.h", os.path.join(outs, "none.tsv")])

    bad_out = os.path.join(outs, "bad.tsv")
    code, _, err = run(tree, "sgcl/bad.h", bad_out)
    if code != 1 or os.path.exists(bad_out):
        failures.append(f"clang_error: status {code} (1 expected), "
                        + ("a list written" if os.path.exists(bad_out) else "nothing written"))

    # package 1540: a header that includes itself again through another is read, each body charged to its own file
    self_out = os.path.join(outs, "self.tsv")
    code, out, err = run(tree, "sgcl/self.h", self_out)
    rows = [r.split("\t") for r in open(self_out).read().splitlines()] if os.path.exists(self_out) else []
    got = sorted((r[0], r[4], r[3]) for r in rows if len(r) == 9)
    want = [(tree + "/sgcl/detail/self_part.h", "part_body", "3"), (tree + "/sgcl/self.h", "self_long", "5")]
    if code != 0 or got != want:
        failures.append(f"self: status {code} (0 expected), rows {got} ({want} expected); {err.strip()[:300]}")

    if os.path.exists(own):
        os.remove(own)   # left by a version of the tool that does not refuse it
    if not keep:
        shutil.rmtree(work)
    for f in failures:
        print("FAIL " + f)
    print(f"inline_audit_test: {12 - len(failures)} of 12 cases passed ({tool})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
