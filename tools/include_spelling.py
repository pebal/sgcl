#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The spelling of the includes of the repository's headers (RULES section 5, DESIGN 1020, 1024).

Every header of the repository is included by its path from the root in
angle brackets, `#include <sgcl/core/slice.h>`, `#include <src/io/file_state.h>`,
`#include <tests/types.h>`: never relative to the including file, never in
quotes. This tool lists every include line not in that form (the check) and
respells them (--write).

A quoted name is resolved as the compiler resolves it: the including file's
directory first, then the root (the include path of every target of the
build). The name it finds becomes the path from the root, in angle brackets;
the rest of the line (a trailing comment) stays as it is. A name that
resolves to no file of the tree (a third-party header, a header the build
generates) is reported and left; one that would resolve to two different
files (beside the including file and from the root) is reported, left, and
a finding.

What is read:

  code   the C, C++ and Objective-C files (.h .hh .hpp .hxx .inl .ipp .inc
         .c .cc .cpp .cxx .m .mm) under sgcl/, src/, tests/, benchmarks/,
         tools/ and lldb/: the #include, #import and #include_next lines of
         the code; one in a comment, in a string literal or through a macro
         is listed as a note (--notes) and never written. The fixture trees
         of the rules lint (tests/tools/rules_lint/fixtures and sim_fixtures)
         are trees of their own, copied by their test into a scratch root and
         compiled with -I on the repository's root: an include that resolves
         inside the fixture tree is the fixture's own and stays as written; one
         that resolves from the root is respelled
  pages  the pages of docs/ (but docs/STYLE.md and docs/tools/, unless named)
         and README.md: the include lines of their code blocks, a name
         resolved from the root alone (a page's program is compiled from the
         root), and in the trailing comment of such a line every quoted name
         of a file of the tree (the remark of a names block,
         `// or <sgcl/net/http.h>`); prose is never read nor written, and a
         quoted include in it is a note

The write is line for line: no line added, removed or moved. For every file
it writes, the tool asserts that the count of lines is unchanged and that only
include lines differ (in a page: the include lines of its code blocks); a
breach writes nothing and stops the run with status 2.

  tools/include_spelling.py                    check the whole tree
  tools/include_spelling.py PATH ...           check the files given, or the files under PATH
  tools/include_spelling.py --write [PATH ...] respell (the whole tree, or the files given)
  tools/include_spelling.py --notes            also list the notes (unresolved names, includes in
                                               comments, strings, prose and through a macro)
  tools/include_spelling.py --root TREE        another tree (default: the tree of this script)

A path is relative to the root (or absolute inside it). The fix packages run
`python3 -I tools/include_spelling.py --write <their changed files>` after
merging this spelling.

Exit status: 0 every include line in the form (after --write: every line it
could respell was written and none is left ambiguous); 1 a line not in the
form, or an ambiguous one; 2 a bad call (no such path, a tree without sgcl/)
or a write whose result broke the line-for-line assertion.
"""

import bisect
import os
import re
import sys
import time

sys.dont_write_bytecode = True   # no __pycache__ left in tools/

HERE = os.path.dirname(os.path.abspath(__file__))

CODE_TOP = ("sgcl", "src", "tests", "benchmarks", "tools", "lldb")
CODE_EXT = (".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".inc", ".c", ".cc", ".cpp", ".cxx", ".m", ".mm")
PAGE_EXT = (".md",)
# pages the whole-tree run leaves out (the docs agent's); named on the command line they are read
PAGES_LEFT = ("docs/STYLE.md",)
PAGE_DIRS_LEFT = ("docs/tools",)
# trees of their own inside tests/: their includes that resolve inside them stay as written
OWN_ROOTS = ("tests/tools/rules_lint/fixtures", "tests/tools/rules_lint/sim_fixtures")
SKIP_DIRS = (".git",)

# Comments, string and character literals (raw ones too), as tools/lint_rules_grep.py reads them: every branch
# starts with a literal character; a ' right after a word character is a digit separator unless the word is a
# literal's prefix (u8, u, U, L).
TOKENS = re.compile(r"""//[^\n]*|/\*.*?(?:\*/|\Z)|R"([^()\\\s"]{0,16})\(.*?(?:\)\1"|\Z)|"(?:\\.|[^"\\\n])*"?|'(?:(?<!\w')|(?<=\bu8')|(?<=\b[uUL]'))(?:\\.|[^'\\\n]){1,8}'""", re.S)
NOT_NEWLINE = re.compile(r"[^\n]")

DIRECTIVE = re.compile(r"^\ufeff?[ \t]*#[ \t]*(?:include_next|include|import)\b", re.M)
# an include line: the lead, the name with its delimiters, the rest kept as it is
INCLUDE = re.compile(r'^(?P<lead>﻿?[ \t]*#[ \t]*(?:include_next|include|import)[ \t]*)'
                     r'(?:"(?P<q>[^"\n]*)"|<(?P<a>[^>\n]*)>)(?P<rest>[^\n]*)$')
ANY_INCLUDE = re.compile(r'#[ \t]*(?:include_next|include|import)\b')
QUOTED_IN_REST = re.compile(r'"([^"\n]+)"')
FENCE = re.compile(r"^[ \t]*(`{3,}|~{3,})(.*)$")


class Tree:
    """The files of a tree, looked up by their exact names (the file system of macOS ignores case; the compiler's
    -Wnonportable-include-path does not)."""

    def __init__(self, root):
        self.root = root
        self.listing = {}

    def _names(self, rel_dir):
        names = self.listing.get(rel_dir)
        if names is None:
            try:
                names = frozenset(os.listdir(os.path.join(self.root, rel_dir) if rel_dir else self.root))
            except OSError:
                names = frozenset()
            self.listing[rel_dir] = names
        return names

    def is_file(self, rel):
        """whether rel (normalised, '/'-separated, inside the root) names a file of the tree, every part as spelled"""
        if not rel or rel.startswith("../") or rel == ".." or rel.startswith("/"):
            return False
        parts = rel.split("/")
        d = ""
        for p in parts:
            if p not in self._names(d):
                return False
            d = p if not d else d + "/" + p
        return os.path.isfile(os.path.join(self.root, rel))


def normal(path):
    p = os.path.normpath(path).replace("\\", "/")
    return "" if p == "." else p


def own_root(rel):
    for r in OWN_ROOTS:
        if rel.startswith(r + "/"):
            return r
    return None


def resolve_quoted(tree, rel, name):
    """(kind, target): how the compiler finds the quoted `name` included by the file `rel`.

    kind is 'tree' (target the path from the root), 'own' (resolves inside the fixture tree the file lies in: stays),
    'ambiguous' (beside and from the root, two files; target names both), 'unresolved' (no file of the tree)."""
    n = name.replace("\\", "/")
    if n.startswith("/") or re.match(r"^[A-Za-z]:", n):
        return "unresolved", None
    beside = normal(os.path.join(os.path.dirname(rel), n))
    from_root = normal(n)
    b = tree.is_file(beside)
    r = tree.is_file(from_root)
    own = own_root(rel)
    if b and own and beside.startswith(own + "/"):
        return "own", beside
    if b and r and beside != from_root:
        return "ambiguous", beside + " and " + from_root
    if b:
        return "tree", beside
    if r:
        return "tree", from_root
    return "unresolved", None


def blank(text):
    def sub(m):
        s = m.group(0)
        return NOT_NEWLINE.sub(" ", s) if "\n" in s else " " * len(s)
    return TOKENS.sub(sub, text)


def line_starts(text):
    starts = [0]
    i = text.find("\n")
    while i >= 0:
        starts.append(i + 1)
        i = text.find("\n", i + 1)
    return starts


class Finding:
    __slots__ = ("rel", "line", "kind", "text", "new")

    def __init__(self, rel, line, kind, text, new=None):
        self.rel, self.line, self.kind, self.text, self.new = rel, line, kind, text, new


# kinds that are findings (status 1 in a check); the others are notes
FINDINGS = ("quoted", "ambiguous", "relative")


def scan_code(tree, rel, text):
    """[Finding] of a C, C++ or Objective-C file; a 'quoted' finding carries the line respelled"""
    out = []
    if "include" not in text and "import" not in text:
        return out
    lines = text.split("\n")
    code = blank(text)
    starts = line_starts(code)
    directive_lines = {bisect.bisect_right(starts, m.start()) - 1 for m in DIRECTIVE.finditer(code)}
    for n, line in enumerate(lines):
        if n in directive_lines:
            m = INCLUDE.match(line)
            if not m:
                out.append(Finding(rel, n + 1, "macro", line.strip()))
                continue
            if m.group("a") is not None:
                a = m.group("a").replace("\\", "/")
                if a.startswith(("./", "../")) or "/../" in a or "/./" in a:
                    out.append(Finding(rel, n + 1, "relative", line.strip()))
                continue
            kind, target = resolve_quoted(tree, rel, m.group("q"))
            if kind == "tree":
                new = m.group("lead") + "<" + target + ">" + m.group("rest")
                out.append(Finding(rel, n + 1, "quoted", line.strip(), new))
            elif kind == "ambiguous":
                out.append(Finding(rel, n + 1, "ambiguous", line.strip() + "   [" + target + "]"))
            elif kind == "own":
                out.append(Finding(rel, n + 1, "own", line.strip()))
            else:
                out.append(Finding(rel, n + 1, "unresolved", line.strip()))
        elif ANY_INCLUDE.search(line):
            # an include the code does not read: in a comment (a usage example) or a string literal
            at = ANY_INCLUDE.search(line)
            if '"' not in line[at.end():]:
                continue
            before = line[:at.start()]
            comment = "//" in before or "/*" in before or line.lstrip().startswith("*")
            out.append(Finding(rel, n + 1, "in a comment" if comment else "in a string", line.strip()))
    return out


def page_lines(text):
    """the indices of the lines inside fenced code blocks"""
    inside = set()
    fence = None
    for n, line in enumerate(text.split("\n")):
        m = FENCE.match(line)
        if m:
            if fence is None:
                fence = (m.group(1)[0], len(m.group(1)))
                continue
            if m.group(1)[0] == fence[0] and len(m.group(1)) >= fence[1] and not m.group(2).strip():
                fence = None
                continue
        if fence is not None:
            inside.add(n)
    return inside


def respell_rest(tree, rest):
    """the trailing part of a page's include line with every quoted name of a file of the tree in its comment
    respelled (the remark of a names block: `// or <sgcl/net/http.h>`)"""
    c = rest.find("//")
    if c < 0:
        return rest
    head, comment = rest[:c], rest[c:]

    def sub(m):
        name = normal(m.group(1))
        return "<" + name + ">" if tree.is_file(name) else m.group(0)
    return head + QUOTED_IN_REST.sub(sub, comment)


def page_line(tree, line):
    """(kind, new line) of a line of a page's code block: ('quoted', the line respelled) for an include line not in
    the form, ('unresolved', None) for a quoted name of no file of the tree, (None, None) for any other line"""
    m = INCLUDE.match(line)
    if not m:
        return None, None
    if m.group("a") is not None:
        new = m.group("lead") + "<" + m.group("a") + ">" + respell_rest(tree, m.group("rest"))
        return ("quoted", new) if new != line else (None, None)
    name = normal(m.group("q"))
    if tree.is_file(name):
        return "quoted", m.group("lead") + "<" + name + ">" + respell_rest(tree, m.group("rest"))
    return "unresolved", None


def scan_page(tree, rel, text):
    out = []
    if "include" not in text:
        return out
    inside = page_lines(text)
    for n, line in enumerate(text.split("\n")):
        if "include" not in line:
            continue
        if n not in inside:
            if ANY_INCLUDE.search(line) and '"' in line:
                out.append(Finding(rel, n + 1, "in prose", line.strip()))
            continue
        kind, new = page_line(tree, line)
        if kind is not None:
            out.append(Finding(rel, n + 1, kind, line.strip(), new))
    return out


def is_page(rel):
    return rel.endswith(PAGE_EXT)


def is_code(rel):
    return rel.endswith(CODE_EXT)


def whole_tree(root):
    """the files of the whole-tree run, relative to the root"""
    files = []
    for top in CODE_TOP:
        base = os.path.join(root, top)
        for d, dirs, fs in os.walk(base):
            dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS)
            for f in sorted(fs):
                if f.endswith(CODE_EXT):
                    files.append(normal(os.path.relpath(os.path.join(d, f), root)))
    for d, dirs, fs in os.walk(os.path.join(root, "docs")):
        dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS)
        rd = normal(os.path.relpath(d, root))
        if any(rd == x or rd.startswith(x + "/") for x in PAGE_DIRS_LEFT):
            continue
        for f in sorted(fs):
            rel = normal(os.path.join(rd, f))
            if f.endswith(PAGE_EXT) and rel not in PAGES_LEFT:
                files.append(rel)
    if os.path.isfile(os.path.join(root, "README.md")):
        files.append("README.md")
    return files


def named_files(root, paths):
    files = []
    for p in paths:
        full = p if os.path.isabs(p) else os.path.join(root, p)
        full = os.path.normpath(full)
        rel = normal(os.path.relpath(full, root))
        if rel.startswith("../") or rel == "..":
            raise ValueError("outside the tree: " + p)
        if os.path.isfile(full):
            if is_code(rel) or is_page(rel):
                files.append(rel)
        elif os.path.isdir(full):
            for d, dirs, fs in os.walk(full):
                dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS)
                for f in sorted(fs):
                    r = normal(os.path.relpath(os.path.join(d, f), root))
                    if is_code(r) or is_page(r):
                        files.append(r)
        else:
            raise ValueError("no such path: " + p)
    return files


def read(root, rel):
    with open(os.path.join(root, rel), "rb") as f:
        return f.read().decode("utf-8", "surrogateescape")


def write_checked(root, rel, text, findings):
    """the file with every 'quoted' finding's line replaced; asserts line for line before writing"""
    lines = text.split("\n")
    new_lines = list(lines)
    allowed = set()
    for f in findings:
        if f.kind == "quoted" and f.new is not None:
            new_lines[f.line - 1] = f.new
            allowed.add(f.line - 1)
    new_text = "\n".join(new_lines)
    # the assertion, from the texts alone: the same count of lines, and only the lines found as include lines differ,
    # each still an include line of the same name read from the root
    old_split, new_split = text.split("\n"), new_text.split("\n")
    if len(old_split) != len(new_split):
        raise AssertionError("%s: the count of lines would change (%d -> %d)" % (rel, len(old_split), len(new_split)))
    inside = page_lines(text) if is_page(rel) else None
    for n, (a, b) in enumerate(zip(old_split, new_split)):
        if a == b:
            continue
        ma, mb = INCLUDE.match(a), INCLUDE.match(b)
        if n not in allowed or not ma or not mb or mb.group("a") is None or (inside is not None and n not in inside):
            raise AssertionError("%s:%d: a line that is no include line would change" % (rel, n + 1))
        if ma.group("lead") != mb.group("lead"):
            raise AssertionError("%s:%d: the directive would change" % (rel, n + 1))
        if inside is None and ma.group("rest") != mb.group("rest"):
            raise AssertionError("%s:%d: the rest of the line would change" % (rel, n + 1))
    if new_text == text:
        return False
    path = os.path.join(root, rel)
    tmp = path + ".include_spelling.tmp"
    with open(tmp, "wb") as f:
        f.write(new_text.encode("utf-8", "surrogateescape"))
    os.chmod(tmp, os.stat(path).st_mode & 0o7777)
    os.replace(tmp, path)
    return True


def main(argv):
    args = list(argv)
    root = os.path.dirname(HERE)
    write = notes = False
    paths = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--root" and i + 1 < len(args):
            root = os.path.abspath(args[i + 1])
            i += 2
            continue
        if a == "--write":
            write = True
        elif a == "--notes":
            notes = True
        elif a in ("-h", "--help"):
            print(__doc__)
            return 0
        elif a.startswith("-"):
            print("include_spelling: unknown option %s" % a, file=sys.stderr)
            return 2
        else:
            paths.append(a)
        i += 1
    if not os.path.isdir(os.path.join(root, "sgcl")):
        print("include_spelling: %s is no tree of sgcl (no sgcl/)" % root, file=sys.stderr)
        return 2
    started = time.time()
    try:
        files = named_files(root, paths) if paths else whole_tree(root)
    except ValueError as e:
        print("include_spelling: %s" % e, file=sys.stderr)
        return 2
    tree = Tree(root)
    counts = {}
    written = 0
    lines_written = 0
    bad = 0
    for rel in files:
        text = read(root, rel)
        found = scan_page(tree, rel, text) if is_page(rel) else scan_code(tree, rel, text)
        for f in found:
            counts[f.kind] = counts.get(f.kind, 0) + 1
            if f.kind in FINDINGS and not (write and f.kind == "quoted"):
                bad += 1
                print("%s:%d: %s: %s%s" % (f.rel, f.line, f.kind, f.text,
                                          ("   ->   " + f.new.strip()) if f.new else ""))
            elif f.kind not in FINDINGS and (notes or (write and f.kind in ("unresolved",))):
                print("%s:%d: note: %s: %s" % (f.rel, f.line, f.kind, f.text))
        if write and any(f.kind == "quoted" for f in found):
            try:
                if write_checked(root, rel, text, found):
                    written += 1
                    lines_written += sum(1 for f in found if f.kind == "quoted")
            except AssertionError as e:
                print("include_spelling: %s; nothing of it written" % e, file=sys.stderr)
                return 2
    summary = ", ".join("%s %d" % (k, counts[k]) for k in sorted(counts))
    if write:
        print("include_spelling: %d files read, %d lines respelled in %d files%s%s, %.1f s" % (
            len(files), lines_written, written, "; " if summary else "", summary, time.time() - started))
    else:
        print("include_spelling: %d files read, %d lines not in the form%s%s, %.1f s" % (
            len(files), bad, "; " if summary else "", summary, time.time() - started))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
