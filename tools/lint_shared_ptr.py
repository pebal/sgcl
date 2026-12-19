#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The standard library's shared ownership in the tree, found in the source without compiling it (DESIGN 666, 680, 695).

The owner's rule (RULES section 1, DESIGN 680 with its addendum 2): no
std::shared_ptr, std::weak_ptr, std::make_shared, std::allocate_shared or
std::enable_shared_from_this in sgcl/, src/ and tests/. What one would hold is
held as RULES section 3 says for its case: a managed object by tracked_ptr
when it is shared (or may be on a cycle, or holds tracked words),
sgcl::unique_ptr or a value for one owner, a std::unique_ptr or a value for
plain data of one owner, a root only where section 3.4 allows one; a test's
own shared state is make_tracked too. The exceptions:

  sgcl/, src/   the interop with foreign code, tracked_ptr::to_shared and
                box_ptr::to_shared (DESIGN 71), in the two headers listed in
                ALLOWED below; no mark is honoured there
  tests/        a test that checks the library against std (to_shared, how
                the collector treats a type holding a std::shared_ptr), each
                use marked on its line `// std-shared: <what it checks>`; the
                reason runs to the end of the line or to a next `//`
  benchmarks/   not read: std::shared_ptr is the reference point of the
                measurements there

One line per finding, `path:line: error: what`:

  std     a name of the standard library's shared ownership spelled with its
          namespace (std::shared_ptr, std::weak_ptr, std::make_shared,
          std::allocate_shared, the _for_overwrite forms,
          std::enable_shared_from_this, std::atomic_shared_ptr), a
          using-declaration of one included
  bare    shared_ptr, make_shared, allocate_shared or enable_shared_from_this
          with its template arguments and without a namespace (after
          `using namespace std`): the library has no templates of its own
          so named (a weak_ptr without std:: is sgcl's own and is not
          reported); a member of something (`x.shared_ptr`,
          `T::make_shared<int>`) and a name without `<` (a field, a
          function of that name) are not one; nor is shared_ptr deduced
          from its argument without std:: (`shared_ptr p = ...`), which the
          tool does not tell from a variable
  mark    a `// std-shared:` mark with no reason (the use on its line stays a
          finding), a mark on a line with no use (nothing to excuse), a mark
          outside tests/ (not honoured: the use stays a finding)

Comments and literals are not read, but for the marks, which are read only in
a `//` comment (a mark inside a string or a block comment is none). Every file
of sgcl/, src/ and tests/ with a C, C++ or Objective-C extension is read
(scripts are not); a path given reads that file or the files under it, but
for benchmarks/, never read.

  tools/lint_shared_ptr.py                 sgcl/, src/ and tests/ of the tree the tool lies in
  tools/lint_shared_ptr.py --root TREE     the same of another tree
  tools/lint_shared_ptr.py PATH ...        those files, or the files under PATH (relative to the root)

Exit status: 0 clean, 1 a finding, 2 nothing to read (no such path, a tree
without one of the three directories, or only benchmarks/ given: never a pass
that read nothing).
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True   # no __pycache__ left in tools/
sys.path.insert(0, HERE)
from lint_std_hash import blank_comments_and_literals  # noqa: E402  the same reading of comments and literals

# (file, the reason): the interop's headers; nothing of tests/ is a file
# exception, a use there is passed by its line's mark only
ALLOWED = [
    ("sgcl/core/tracked_ptr.h", "tracked_ptr::to_shared: the object held from foreign code as a std::shared_ptr (DESIGN 71)"),
    ("sgcl/core/box_ptr.h", "box_ptr::to_shared: the same interop (DESIGN 71)"),
]

DIRECTORIES = ["sgcl", "src", "tests"]
SKIPPED = "benchmarks"   # std::shared_ptr is the reference point of the measurements there (DESIGN 680 addendum 2)
MARKED = "tests"         # the one directory whose marks are honoured

EXTENSIONS = (".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".c", ".cc", ".cpp", ".cxx", ".m", ".mm")
NAMES = r"(shared_ptr|weak_ptr|make_shared|allocate_shared|make_shared_for_overwrite|allocate_shared_for_overwrite|enable_shared_from_this|atomic_shared_ptr)"
QUALIFIED = re.compile(r"(?<![\w:])(?:::\s*)?std\s*::\s*" + NAMES + r"\b")
BARE = re.compile(r"(?<![\w.:>])(shared_ptr|make_shared|allocate_shared|enable_shared_from_this)\s*<")
MEMBER_BEFORE = re.compile(r"(::|\.|->)\s*$")
MARK = re.compile(r"//\s*std-shared:(.*)$", re.M)


def line_of(code, pos):
    return code.count("\n", 0, pos) + 1


def uses(code):
    """The uses in code read without comments and literals: (line, what)."""
    found = []
    taken = set()
    for m in QUALIFIED.finditer(code):
        found.append((line_of(code, m.start()), "std::%s: the standard library's shared ownership outside the to_shared interop" % m.group(1)))
        taken.add(m.start(1))
    for m in BARE.finditer(code):
        if m.start(1) in taken or MEMBER_BEFORE.search(code[max(0, m.start() - 8):m.start()]):
            continue
        found.append((line_of(code, m.start()), "%s without std:: (after a using-directive): the standard library's shared ownership" % m.group(1)))
    return found


def marks(text):
    """{line: the reason} of every `// std-shared:` mark in a // comment of the text ('' for none)."""
    kept = blank_comments_and_literals(text, keep_line_comments=True)
    out = {}
    for m in MARK.finditer(kept):
        out[line_of(kept, m.start())] = m.group(1).split("//")[0].strip()
    return out


def scan(path, honour_marks=False):
    """The findings of one file: (line, what). With honour_marks, a use on a line marked with a reason passes."""
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    found = uses(blank_comments_and_literals(text))
    marked = marks(text) if "std-shared" in text else {}   # the second reading only where a mark may be
    lines = {line for line, _ in found}
    out = []
    for line, what in found:
        if honour_marks and marked.get(line):
            continue
        out.append((line, what))
    for line, reason in marked.items():
        if not honour_marks:
            out.append((line, "a std-shared mark outside %s/: not honoured here (DESIGN 680 addendum 2)" % MARKED))
        elif line not in lines:
            out.append((line, "a std-shared mark on a line with no use of the standard library's shared ownership"))
        elif not reason:
            out.append((line, "a std-shared mark without its reason: `// std-shared: <what the test checks against std>`"))
    return sorted(out)


def files_under(root, paths):
    """The files to read, the paths given that do not exist, and whether a path under benchmarks/ was passed over."""
    out, missing, skipped = [], [], False
    for p in paths:
        rel = os.path.normpath(p).replace(os.sep, "/")
        if rel == SKIPPED or rel.startswith(SKIPPED + "/"):
            skipped = True
            continue
        full = os.path.join(root, p)
        if os.path.isfile(full):
            out.append(full)
        elif os.path.isdir(full):
            for d, dirs, fs in os.walk(full):
                dirs.sort()
                for name in sorted(fs):
                    if name.endswith(EXTENSIONS):
                        out.append(os.path.join(d, name))
        else:
            missing.append(p)
    return out, missing, skipped


def main(argv):
    root = os.path.dirname(HERE)
    paths = []
    i = 0
    while i < len(argv):
        if argv[i] == "--root" and i + 1 < len(argv):
            root = os.path.abspath(argv[i + 1])
            i += 2
            continue
        if argv[i].startswith("--"):
            print("usage: tools/lint_shared_ptr.py [--root TREE] [PATH ...]", file=sys.stderr)
            return 2
        paths.append(argv[i])
        i += 1
    if not paths:
        paths = list(DIRECTORIES)
    files, missing, skipped = files_under(root, paths)
    for p in missing:
        print("%s: error: no such file or directory under %s" % (p, root), file=sys.stderr)
    if missing or not files:
        if not files:
            print("lint_shared_ptr: nothing to read under %s%s" % (root, " (%s/ is not read: DESIGN 680 addendum 2)" % SKIPPED if skipped else ""), file=sys.stderr)
        return 2
    allowed = {f for f, _ in ALLOWED}
    errors = 0
    for path in files:
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        if rel in allowed:
            continue
        for line, what in scan(path, honour_marks=rel.startswith(MARKED + "/")):
            errors += 1
            print("%s:%d: error: %s" % (rel, line, what))
    if errors:
        print("%d finding(s) of the standard library's shared ownership: hold the object as RULES section 3 says "
              "(DESIGN 666, 680); the exceptions are to_shared in %s and, in %s/, a test that checks the library "
              "against std, marked `// std-shared: <what it checks>` on the line" % (errors, " and ".join(sorted(allowed)), MARKED))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
