#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/include_spelling.py (DESIGN 1024).

A scratch tree of sgcl/, src/, tests/ (a fixture tree of the rules lint
among them), benchmarks/, docs/ and README.md whose include lines are in
every form the tool meets: relative to the including file, quoted from the
root, beside the file, with a trailing comment, spaced (`#  include`), in a
comment, in a string literal, through a macro, of a third-party header, of a
name that resolves to two files, of a fixture tree's own file, in angle
brackets with `..`; in a page, in a program, in a names block with its
remark, in a list's indented block, in prose, of a header the program's
build makes; a file with CRLF line ends and one with a byte order mark.
Every line the tool must report carries its kind in EXPECT; then:

  check        the whole tree: status 1, exactly the expected lines and kinds;
               docs/STYLE.md and docs/tools/ are left out
  write        --write: every quoted line respelled, the files byte for byte
               as WANT says (the CRLF and the byte order mark kept, a
               trailing comment kept, a page's remark respelled, prose
               not), status 1 for the ambiguous line and the relative one
               in angle brackets, both left; no file but those changed
  again        a second --write changes nothing; a check then reports the
               ambiguous line and the relative one in angle brackets alone
  named        --write over one named file of a fresh tree: that file
               written, every other one as it was; a named docs/STYLE.md is read
  assertion    a respelling that would add a line, or change a line that is
               no include line, writes nothing and raises (the tool's
               write_checked, called with a forged finding)
  bad calls    a tree without sgcl/, a path that does not exist, an unknown
               option: status 2

  tests/tools/include_spelling_test.py [--tool PATH] [--keep DIR]

--tool runs another version of the tool on the same cases. The exit status
is 0 when every case passes."""

import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

FILES = {
    "sgcl/core/a.h": "#pragma once\n",
    "sgcl/io/detail/c.h": "#pragma once\n",
    "sgcl/io/b.h": (
        "#pragma once\n"
        '#include "../core/a.h"\n'                       # 2 quoted: relative to the file
        '#include "detail/c.h"   // the reason\n'        # 3 quoted: beside, a trailing comment kept
        '#  include   "sgcl/core/a.h"\n'                 # 4 quoted: from the root, spaced
        "#include <sgcl/core/a.h>\n"                     # 5 in the form
        "#include <vector>\n"                            # 6 a standard header
        '#include "third_party.h"\n'                     # 7 unresolved: left
        "#include <../core/a.h>\n"                       # 8 relative in angle brackets
        '// #include "sgcl/core/a.h"\n'                  # 9 in a comment: a note
        '/* #include "sgcl/core/a.h" */\n'               # 10 in a comment: a note
        'inline constexpr char s[] = "#include \\"sgcl/core/a.h\\"";\n'   # 11 in a string: a note
    ),
    "src/io/x_state.h": "#pragma once\n#include \"sgcl/io/b.h\"\n",      # 2 quoted
    "src/io/x.cpp": '#include "sgcl/io/b.h"\n#include "x_state.h"\n#include FROM_A_MACRO\n',   # 1, 2 quoted
    "tests/h.h": "#pragma once\n",
    "tests/sub/amb.h": "#pragma once\n",
    "amb.h": "#pragma once\n",
    "tests/sub/t.cpp": '#include "../../sgcl/core/a.h"\r\n#include "tests/h.h"\r\n#include "amb.h"\r\nint main() {}\r\n',
    "tests/tools/rules_lint/fixtures/sgcl/fixture/f.hxx": "#pragma once\n",
    "tests/tools/rules_lint/fixtures/src/f.cxx": '#include "../sgcl/fixture/f.hxx"\n#include "sgcl/core/a.h"\n',
    "benchmarks/bom.cpp": '\ufeff#include "sgcl/core/a.h"\nint main() {}\n',
    "docs/sgcl/io/b.md": (
        "# sgcl::io::b\n"
        "\n"
        "```cpp\n"
        '#include "sgcl/io/b.h"   // or "sgcl/core/a.h"\n'          # 4 quoted, the remark too
        "```\n"
        "\n"
        'Prose naming `#include "sgcl/io/b.h"` is left.\n'          # 7 in prose: a note
        "\n"
        "1. A step:\n"
        "\n"
        "   ```cpp\n"
        '   #include "sgcl/core/a.h"\n'                               # 12 quoted, indented
        '   #include "site_files.h"\n'                                # 13 unresolved: left
        "   #include <print>\n"
        "   int main() {}\n"
        "   ```\n"
        "\n"
        "```cpp\n"
        "#include <sgcl/io/b.h>   // namespace sgcl::io; or \"sgcl/core/a.h\"\n"   # 19 the remark alone
        "```\n"
    ),
    "docs/STYLE.md": '```cpp\n#include "sgcl/core/a.h"\n```\n',
    "docs/tools/t.md": '```cpp\n#include "sgcl/core/a.h"\n```\n',
    "README.md": '# x\n\n```cpp\n#include "sgcl/core/a.h"\nint main() {}\n```\n',
}

EXPECT = {
    ("sgcl/io/b.h", 2, "quoted"), ("sgcl/io/b.h", 3, "quoted"), ("sgcl/io/b.h", 4, "quoted"),
    ("sgcl/io/b.h", 8, "relative"),
    ("src/io/x_state.h", 2, "quoted"), ("src/io/x.cpp", 1, "quoted"), ("src/io/x.cpp", 2, "quoted"),
    ("tests/sub/t.cpp", 1, "quoted"), ("tests/sub/t.cpp", 2, "quoted"), ("tests/sub/t.cpp", 3, "ambiguous"),
    ("tests/tools/rules_lint/fixtures/src/f.cxx", 2, "quoted"),
    ("benchmarks/bom.cpp", 1, "quoted"),
    ("docs/sgcl/io/b.md", 4, "quoted"), ("docs/sgcl/io/b.md", 12, "quoted"), ("docs/sgcl/io/b.md", 19, "quoted"),
    ("README.md", 4, "quoted"),
}

NOTES = {
    ("sgcl/io/b.h", 7, "unresolved"), ("sgcl/io/b.h", 9, "in a comment"), ("sgcl/io/b.h", 10, "in a comment"),
    ("sgcl/io/b.h", 11, "in a string"), ("src/io/x.cpp", 3, "macro"),
    ("tests/tools/rules_lint/fixtures/src/f.cxx", 1, "own"),
    ("docs/sgcl/io/b.md", 7, "in prose"), ("docs/sgcl/io/b.md", 13, "unresolved"),
}

# the files --write changes, as they must read after it
WANT = {
    "sgcl/io/b.h": FILES["sgcl/io/b.h"]
    .replace('#include "../core/a.h"\n', "#include <sgcl/core/a.h>\n")
    .replace('#include "detail/c.h"   // the reason\n', "#include <sgcl/io/detail/c.h>   // the reason\n")
    .replace('#  include   "sgcl/core/a.h"\n', "#  include   <sgcl/core/a.h>\n"),
    "src/io/x_state.h": "#pragma once\n#include <sgcl/io/b.h>\n",
    "src/io/x.cpp": "#include <sgcl/io/b.h>\n#include <src/io/x_state.h>\n#include FROM_A_MACRO\n",
    "tests/sub/t.cpp": '#include <sgcl/core/a.h>\r\n#include <tests/h.h>\r\n#include "amb.h"\r\nint main() {}\r\n',
    "tests/tools/rules_lint/fixtures/src/f.cxx": '#include "../sgcl/fixture/f.hxx"\n#include <sgcl/core/a.h>\n',
    "benchmarks/bom.cpp": "\ufeff#include <sgcl/core/a.h>\nint main() {}\n",
    "docs/sgcl/io/b.md": FILES["docs/sgcl/io/b.md"]
    .replace('#include "sgcl/io/b.h"   // or "sgcl/core/a.h"\n', "#include <sgcl/io/b.h>   // or <sgcl/core/a.h>\n")
    .replace('   #include "sgcl/core/a.h"\n', "   #include <sgcl/core/a.h>\n")
    .replace('or "sgcl/core/a.h"\n```\n', "or <sgcl/core/a.h>\n```\n"),
    "README.md": "# x\n\n```cpp\n#include <sgcl/core/a.h>\nint main() {}\n```\n",
}

failures = []


def check(name, ok, detail=""):
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else ": " + detail))
    if not ok:
        failures.append(name)


def write_tree(d):
    for rel, text in FILES.items():
        p = os.path.join(d, rel)
        os.makedirs(os.path.dirname(p) or d, exist_ok=True)
        with open(p, "wb") as f:
            f.write(text.encode("utf-8"))


def read_tree(d):
    out = {}
    for rel in FILES:
        with open(os.path.join(d, rel), "rb") as f:
            out[rel] = f.read().decode("utf-8")
    return out


def run(tool, root, *args):
    r = subprocess.run([sys.executable, "-I", tool, "--root", root] + list(args), capture_output=True, text=True,
                       timeout=120)
    return r.returncode, r.stdout, r.stderr


def lines_of(out, notes=False):
    found = set()
    for line in out.splitlines():
        parts = line.split(": ", 3)
        if len(parts) < 2 or ":" not in parts[0]:
            continue
        rel, n = parts[0].rsplit(":", 1)
        if not n.isdigit():
            continue
        if parts[1] == "note":
            if notes:
                found.add((rel, int(n), parts[2]))
        elif not notes:
            found.add((rel, int(n), parts[1]))
    return found


def fresh(base, name):
    d = os.path.join(base, name)
    if os.path.exists(d):
        shutil.rmtree(d)
    os.makedirs(d)
    write_tree(d)
    return d


def main(argv):
    tool = os.path.join(TREE, "tools", "include_spelling.py")
    keep = None
    args = list(argv[1:])
    while args:
        a = args.pop(0)
        if a == "--tool" and args:
            tool = os.path.abspath(args.pop(0))
        elif a == "--keep" and args:
            keep = os.path.abspath(args.pop(0))
        else:
            print(__doc__)
            return 2
    base = keep or tempfile.mkdtemp(prefix="include_spelling_test.")
    try:
        # check
        d = fresh(base, "check")
        status, out, err = run(tool, d)
        found = lines_of(out)
        check("check", status == 1 and found == EXPECT,
              "status %d, missed %s, extra %s %s" % (status, sorted(EXPECT - found), sorted(found - EXPECT), err))
        status, out, err = run(tool, d, "--notes")
        notes = lines_of(out, notes=True)
        check("check_notes", notes == NOTES, "missed %s, extra %s" % (sorted(NOTES - notes), sorted(notes - NOTES)))
        check("check_writes_nothing", read_tree(d) == FILES, "the check changed a file")

        # write
        d = fresh(base, "write")
        status, out, err = run(tool, d, "--write")
        now = read_tree(d)
        bad = [rel for rel in FILES if now[rel] != WANT.get(rel, FILES[rel])]
        check("write", status == 1 and not bad, "status %d, files not as wanted: %s %s" % (status, bad, err))
        check("write_reports_left", ("tests/sub/t.cpp", 3, "ambiguous") in lines_of(out),
              "the ambiguous line is not reported:\n" + out)

        # again
        status, out, err = run(tool, d, "--write")
        check("again_idempotent", read_tree(d) == now, "a second write changed a file")
        status, out, err = run(tool, d)
        found = lines_of(out)
        check("again_check", status == 1 and found == {("tests/sub/t.cpp", 3, "ambiguous"), ("sgcl/io/b.h", 8, "relative")},
              "status %d, %s" % (status, sorted(found)))

        # named
        d = fresh(base, "named")
        status, out, err = run(tool, d, "--write", "src/io/x.cpp", "docs/STYLE.md")
        now = read_tree(d)
        changed = sorted(rel for rel in FILES if now[rel] != FILES[rel])
        check("named", status == 0 and changed == ["docs/STYLE.md", "src/io/x.cpp"]
              and now["src/io/x.cpp"] == WANT["src/io/x.cpp"]
              and now["docs/STYLE.md"] == '```cpp\n#include <sgcl/core/a.h>\n```\n',
              "status %d, changed %s %s" % (status, changed, err))

        # assertion
        d = fresh(base, "assertion")
        spec = importlib.util.spec_from_file_location("include_spelling_under_test", tool)
        mod = importlib.util.module_from_spec(spec)
        sys.dont_write_bytecode = True
        spec.loader.exec_module(mod)
        rel = "src/io/x.cpp"
        text = FILES[rel]
        for what, finding in (("a line added", mod.Finding(rel, 1, "quoted", "", "#include <sgcl/io/b.h>\n// more")),
                              ("a line that is no include", mod.Finding(rel, 3, "quoted", "", "int x;"))):
            try:
                mod.write_checked(d, rel, text, [finding])
                raised = False
            except AssertionError:
                raised = True
            check("assertion: " + what, raised and read_tree(d)[rel] == FILES[rel],
                  "raised %s, file kept %s" % (raised, read_tree(d)[rel] == FILES[rel]))

        # bad calls
        empty = os.path.join(base, "empty")
        os.makedirs(empty, exist_ok=True)
        check("no_sgcl", run(tool, empty)[0] == 2, "a tree without sgcl/ is not refused")
        check("missing_path", run(tool, d, "no/such/file.h")[0] == 2, "a missing path is not refused")
        check("unknown_option", run(tool, d, "--frobnicate")[0] == 2, "an unknown option is not refused")
    finally:
        if not keep:
            shutil.rmtree(base, ignore_errors=True)
    if failures:
        print("%d case(s) failed" % len(failures))
        return 1
    print("all cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
