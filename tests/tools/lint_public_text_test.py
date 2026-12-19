#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_public_text.py (DESIGN 1182).

A scratch git work tree whose tracked files (sources, pages, CMake, Python,
JSON, a shell script, NOTICE, a symbolic link) hold every spelling of a private
path (Y1) and of a reference to an outside issue (Y2) the tool must report and
every spelling it must pass over; each line is written with the code it must
give, or none. The forbidden spellings are built here from pieces (adjacent
literals and sums), so this file itself holds none of them and the whole-tree
run reads it clean; the account names are made up. Then:

  tree        the plain run over the whole tree: Y1 and Y2 are gate codes (DESIGN 1182), status 1, exactly
              the expected lines as errors, no information line; a binary file's findings by file, offset
              and count, a placeholder's home in another binary none; the exempt DESIGN.md at the root and
              an untracked file not read; the marks (on the line, on a comment line above, in a page's
              comment) cover one finding line each, never a run of lines that only start like a comment
  gate        --gate and --no-info, accepted from before the promotion: the same lines, the same status
  baseline    --update-baseline writes every finding, by a hash, never the spelling (with --gate the
              same file); the next plain run is clean; lines inserted above keep it clean; a new finding
              fails alone; a fixed one is a note; a binary file changed elsewhere stays frozen, a new home
              in it fails alone
  promoted    per code, a plain run with the tree's findings frozen: a new finding fails it (status 1, that
              line alone); the same finding marked, or frozen by --update-baseline, passes (status 0)
  marks       a mark without its reason and a mark with no finding: bad marks, status 1;
              a run over one file does not report the mark with no finding
  partial     a run over docs/ reads docs/ alone
  message     --message: a bare #N, OWNER/REPO#N, an address, GH-N and a private path are findings, status 1;
              a clean text (the issue in words) status 0; the standard input; an unreadable file status 2
  bad calls   a tree that is no git work tree, or a directory inside one: 77; --update-baseline with a path, an unknown option, a
              missing path, --message beside --gate: 2
  account     Y3, the run's account name as a word of its own (DESIGN 1193, 1225): under the default name
              (USER) lines and a binary file's tar-like owner fields are information, the status left
              alone; under --account NAME the same rows are errors, status 1, never frozen by
              --update-baseline; inside a longer word, in a home path (Y1's) and after a digit in a text
              file none; --no-info, --account '' (off), a placeholder or service account or a short name
              off with a note under USER and a bad call (2) under --account; --message not read; Y3 takes
              no mark: a mark on a line whose only finding is Y3 is a bad mark in a whole-tree run under
              the default name, under --account and under another account alike (the same status), and
              Y3 on a line a mark covers for Y1 is still reported; a reason naming the account is no
              reason holding a finding; the summary ends in "Y3 gate", "Y3 information" or "Y3 off"
  y3 work     (the review's R1) one line, and one binary run, of n and 4n home paths of the account each
              followed by the name: the steps of Y3's walk (the tool's WORK counter) grow 4 times, and the
              time of 4n, measured in this process (best of three), stays under 8 times that of n (a
              linear walk gives about 4, the old test of every match against every home 14 to 16)
  y3 runs     (the review's D2) a binary file whose Y2 finding the account's word would start 6000 bytes
              earlier: frozen under another account, the run under the account is still clean
  y3 ascii    (the review's D4) U+017F and U+212A before the rest of a name give no Y3 row, in a file
              whose lower case changes its length (the expression's branch) as in one where it does not
  list        --list-codes prints Y1 and Y2 as gate codes, Y3 as a gate code under --account, else information

  tests/tools/lint_public_text_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

# The pieces of the forbidden spellings, never written whole in this file
U = "/Us" "ers/"
H = "/ho" "me/"
BS = "\\"
WIN = "C:" + BS + "Us" "ers" + BS
WIN2 = "C:" + BS + BS + "Us" "ers" + BS + BS
WIN3 = "D:/" "Us" "ers/"
TMP = "/private/tmp/cla" "ude-"
TMP2 = "/tmp/cla" "ude-"
PROJECTS = ".claude/pro" "jects/"
UUID = "4f0c9a1e-7b2d-4c3a-9e8f-0a1b2c3d4e5f"
SHARP = "#"
REF = "acme/widgets" + SHARP + "17"
GITHUB = "git" "hub.com/"
GITLAB = "git" "lab.com/"
MARK = "lint-public-" "text: ok"
# made-up account names
A, B, C, D = "zorvak", "quillen", "mbrandt", "tessaly"

# path -> [(line, code or None)]
FILES = {
    "src/a.cpp": [
        ("// SGCL: a C++20 application platform", None),
        ('const char* p = "' + U + A + '/project/x.h";', "Y1"),
        ("// see " + H + B + "/.config/sgcl", "Y1"),
        ('auto u = "file://' + U + C + '/x";', "Y1"),
        ('auto w = "' + WIN2 + A + BS + BS + 'x.txt";', "Y1"),
        ("auto v = R\"(" + WIN + D + BS + "x)\";", "Y1"),
        ('auto d = "' + WIN3 + B + '/x";', "Y1"),
        ('auto s = "' + TMP + "501/-Us" "ers-" + A + "-Programming/" + UUID + '/scratchpad/x";', "Y1"),
        ('auto t = "' + TMP2 + 'abc/x";', "Y1"),
        ('auto q = "~/' + PROJECTS + '-x/memory";', "Y1"),
        ("auto o = \"~/Programming/oracles\", e = \"$HOME/Programming\", w2 = \"%USERPROFILE%\\\\x\";", None),
        ('auto r = "' + U + 'me/x", y = "' + H + 'user/x", z = "' + U + '<name>/x";', None),
        ('auto ss = "' + U + 'Shared/x", g = "' + WIN + 'Public' + BS + 'x";', None),
        ('auto l = "/usr/local/lib", b = "/opt/homebrew/bin", pt = "/private/tmp/", po = "/private/tmp/other";', None),
        ('auto root = "' + U + '", dots = "' + U + './x", twice = "' + U + '/x";', None),
        ('auto url = "https://example.com' + H + A + '", rel = "a' + H + A + '", ptr = "' + H + 'city";', None),
        ("// fixed upstream, " + REF, "Y2"),
        ("// see https://" + GITHUB + "acme/widgets/iss" "ues/7", "Y2"),
        ("// and https://" + GITHUB + "acme/widgets/pu" "ll/3#discussion_r1", "Y2"),
        ("// https://api." + GITHUB + "repos/acme/widgets/iss" "ues/9", "Y2"),
        ("// https://" + GITLAB + "grp/sub/proj/-/merge_req" "uests/5", "Y2"),
        ("// https://git" "lab.example.org/a/b/-/iss" "ues/2", "Y2"),
        ("// LLVM issue 236815 is the spelling in words", None),
        ("#include <x.h>", None),
        ("// colour " + SHARP + "ffffff, item " + SHARP + "2, " + SHARP + "123", None),
        ("// https://" + GITHUB + "acme/widgets and " + GITHUB + "acme/widgets/blob/main/x.md" + SHARP + "L12", None),
        ("// arm/2" + SHARP + "0 is a name of the rules lint", None),
        # after a one-letter option (fix round, finding 2)
        ("cflags = -I" + U + A + "/inc", "Y1"),
        ("ldflags = -L" + H + B + "/lib", "Y1"),
        ("msvc = /IC:" + BS + "Us" "ers" + BS + C + BS + "inc", "Y1"),
        ("opts = -I" + WIN3 + D + "/inc", "Y1"),
        ("no = x-I" + U + A + "/inc", None),
        # in another case than the quick search's words (fix round, finding 4)
        ("// see https://git" "Hub.com/acme/widgets/iss" "ues/1", "Y2"),
        ("// https://GIT" "LAB.com/acme/widgets/-/iss" "ues/1", "Y2"),
        ('auto c = "C:' + BS + 'uSE' 'RS' + BS + A + '";', "Y1"),
    ],
    "docs/page.md": [
        ("# A page", None),
        ("", None),
        ("The key is in `" + U + A + "/.ssh/id`.", "Y1"),
        ("Reported as " + REF + " upstream.", "Y2"),
        ("The home is `~/x`, the example `" + H + "ann/x`.", None),
    ],
    "docs/DESIGN.md": [
        ("A page named like the history, under docs/: read. " + U + B, "Y1"),
    ],
    "DESIGN.md": [
        ("The history of decisions stays private: " + U + A + " and " + REF, None),
    ],
    "CMakeLists.txt": [
        ("set(ORACLE " + H + C + "/oracles)", "Y1"),
        ("# a comment " + REF, "Y2"),
        ("set(FINE $ENV{HOME}/oracles)", None),
    ],
    "tools/gen.py": [
        ("# SGCL: a C++20 application platform", None),
        ("DATA = '" + TMP + "501/x/" + UUID + "'", "Y1"),
        ("URL = 'https://" + GITHUB + "acme/widgets/pul" "ls/4'", "Y2"),
        ("HOME = os.path.expanduser('~')", None),
    ],
    "tests/data/fixture.json": [
        ('{"path": "' + WIN2 + B + BS + BS + 'cv.pdf", "pointer": "' + H + 'zip"}', "Y1"),
    ],
    "tools/run.sh": [
        ("#!/bin/sh", None),
        ("cd " + U + D + "/Programming || exit 1", "Y1"),
        ('cd "$HOME/Programming"', None),
    ],
    "NOTICE": [
        ("Some data, its issue " + REF, "Y2"),
    ],
    # the marks: on the line, on a comment line directly above, in a page's comment
    "src/marked.cpp": [
        ('auto m = "' + U + A + '";   // ' + MARK + " the fixture's made-up home", None),
        ("// " + MARK + " a third party's test data", None),
        ("// the data follow", None),
        ('auto n = "' + WIN3 + B + '/x";', None),
    ],
    "docs/marked.md": [
        ("<!-- " + MARK + " the example of a page that keeps it -->", None),
        ("See " + REF + ".", None),
    ],
    # a mark covers the first finding below it, never a run of lines that start like a comment (fix round, finding 3)
    "docs/marks.md": [
        ("<!-- " + MARK + " the first item's made-up home -->", None),
        ("* " + U + "qux/1", None),
        ("* " + U + A + "/2", "Y1"),
        ("# heading " + U + B + "/x", "Y1"),
    ],
    # a text whose lower-case copy is longer (U+0130 becomes two characters): the case-blind expression's path
    "docs/dotted.md": [
        ("\u0130stanbul, see https://git" "Hub.com/acme/widgets/iss" "ues/4", "Y2"),
        ("\u0130 then GIT" "HUB.com/acme/widgets/pu" "ll/2", "Y2"),
        ("\u0130 and C:/uSE" "RS/" + B + "/x", "Y1"),
    ],
    "src/m.cpp": [
        ("// " + MARK + " a made-up define", None),
        ('#define HOME_A "' + U + C + '"', None),
        ('#define HOME_B "' + U + D + '"', "Y1"),
        ('*p = "' + U + A + '";', "Y1"),
    ],
}
MARKED = 5
LINK = ("tests/link", U + A + "/target", "Y1")   # a symbolic link: its target's text
# binary files (a NUL in the first 8 KB): read for Y1 and Y2 as bytes (fix round, review finding 1), one finding per
# code and text, at its first offset, with how often it stands there; a placeholder's home is none there either
BLOB = (b"\0\1\2" + (U + A).encode() + b"\0" + (U + A + "/x").encode() + b"\0\xff\xfe https://" + GITHUB.encode()
        + b"acme/widgets/iss" b"ues/9\0\x01cc -L" + (H + B + "/lib").encode() + b"\0" + (U + "me/x").encode() + b"\0")
BINARY = ("tests/data/blob.bin", BLOB)
BINARY_WANT = {("tests/data/blob.bin", "Y1", 3, 2),
               ("tests/data/blob.bin", "Y2", BLOB.find(GITHUB.encode()), 1),
               ("tests/data/blob.bin", "Y1", BLOB.find((H + B).encode()), 1)}
# a printable run longer than the 4096 bytes read before a word, two words in it: each finding counted once (the
# re-review's D1: the runs the two words lead to overlapped, a finding in both counted twice)
LONG = (b"\0" + b"z" * 5000 + (" " + U + A + "/a https://" + GITHUB + "acme/w/iss" "ues/1 ").encode() + b"\0"
        + (U + A + "/a").encode() + b"\0")
LONG_BINARY = ("tests/data/long.bin", LONG)
BINARY_WANT |= {("tests/data/long.bin", "Y1", LONG.find((U + A).encode()), 2),
                ("tests/data/long.bin", "Y2", LONG.find(GITHUB.encode()), 1)}
CLEAN_BINARY = ("tests/data/clean.bin", b"\0" + (U + "me/x").encode() + b"\0" + (H + "up").encode() + b"\0")
UNTRACKED = ("src/untracked.cpp", 'auto p = "' + U + A + '";\n')
BAD_MARKS = ("src/bad_marks.cpp", [
    ('auto m = "' + U + A + '";   // ' + MARK, "Y1"),   # no reason: a bad mark, the finding stays
    ("int x = 0;   // " + MARK + " a reason, but nothing on the line", None),
    ("int y = 0;   // " + MARK + " see " + U + B + " here", "Y1"),   # a reason holding a finding: bad, the finding stays
])


def text_of(lines):
    return "".join(t + "\n" for t, _ in lines)


def write(path, data):
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())


def git(d, *args):
    subprocess.run(["git", "-C", d] + list(args), check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def write_tree(d):
    for rel, lines in FILES.items():
        write(os.path.join(d, rel), text_of(lines))
    write(os.path.join(d, BINARY[0]), BINARY[1])
    write(os.path.join(d, CLEAN_BINARY[0]), CLEAN_BINARY[1])
    write(os.path.join(d, LONG_BINARY[0]), LONG_BINARY[1])
    os.symlink(LINK[1], os.path.join(d, LINK[0]))
    git(d, "init", "-q")
    git(d, "add", "-A")
    write(os.path.join(d, UNTRACKED[0]), UNTRACKED[1])   # after the add: untracked


def expected_total():
    return len(expected()) + len(BINARY_WANT)


def expected():
    out = set()
    for rel, lines in FILES.items():
        if rel == "DESIGN.md":
            continue
        for n, (_, code) in enumerate(lines, 1):
            if code:
                out.add((rel, n, code))
    out.add((LINK[0], 1, LINK[2]))
    return out


# the account Y3 reads, a made-up name the tree holds nowhere but where the account cases put it
ACCOUNT = "qorvelind"


def run(tool, *args, stdin=None, account=ACCOUNT):
    env = dict(os.environ, USER=account, LOGNAME=account)
    p = subprocess.run([sys.executable, "-I", tool] + list(args), input=stdin, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, text=True, env=env)
    return p.returncode, p.stdout, p.stderr


LINE = re.compile(r"^(.+?):(\d+): (info|error): lint-public-text (Y\d):", re.M)


def reported(out, kind):
    return {(m.group(1), int(m.group(2)), m.group(4)) for m in LINE.finditer(out) if m.group(3) == kind}


BINARY_LINE = re.compile(r"^([^:\n]+): (info|error|baselined): lint-public-text (Y\d): .*\(a binary file, at byte (\d+)"
                         r"(?:, (\d+) times)?\)$", re.M)


def reported_binary(out, kind):
    return {(m.group(1), m.group(3), int(m.group(4)), int(m.group(5) or 1)) for m in BINARY_LINE.finditer(out)
            if m.group(2) == kind}


def bad_marks(out):
    return {(m.group(1), int(m.group(2))) for m in re.finditer(r"^(.+?):(\d+): error: a lint-public-text mark", out, re.M)}


def main(argv):
    tool = os.path.join(TREE, "tools", "lint_public_text.py")
    keep = None
    i = 0
    while i < len(argv):
        if argv[i] == "--tool" and i + 1 < len(argv):
            tool = os.path.abspath(argv[i + 1])
            i += 2
        elif argv[i] == "--keep" and i + 1 < len(argv):
            keep = os.path.abspath(argv[i + 1])
            i += 2
        else:
            print(__doc__.split("\n\n")[-2].strip(), file=sys.stderr)
            return 2
    if shutil.which("git") is None:
        print("lint_public_text_test: no git: skipped")
        return 77
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("PASS" if ok else "FAIL", name, "" if ok else ": " + str(detail)))
        if not ok:
            failures.append(name)

    d = keep or tempfile.mkdtemp(prefix="lint_public_text_test_")
    try:
        if keep:
            os.makedirs(keep, exist_ok=True)
        write_tree(d)
        want = expected()
        TOTAL = expected_total()

        # tree
        st, out, err = run(tool, "--root", d)
        got = reported(out, "error")
        check("tree: status 1", st == 1, "status %d %s" % (st, err))
        check("tree: exactly the expected lines as errors", got == want,
              "missing %s, extra %s" % (sorted(want - got), sorted(got - want)))
        check("tree: the marks cover their findings", ("%d marked" % MARKED) in out, out.splitlines()[-1:])
        check("tree: no information line, no bad mark", not reported(out, "info") and not bad_marks(out) and
              ("%d new" % TOTAL) in out and "0 information" in out, out)
        check("tree: the summary counts per code and directory", "per code: Y1 " in out and "per directory:" in out, out)
        check("tree: the binary file's findings, file and offset, no line", reported_binary(out, "error") == BINARY_WANT,
              "got %s" % sorted(reported_binary(out, "error")))
        check("tree: the binary files counted", "(3 binary)" in out, out.splitlines()[-1:])

        # gate
        for flag in ("--gate", "--no-info"):
            st, out, _ = run(tool, "--root", d, flag)
            check("%s: accepted, the same lines and status 1" % flag,
                  st == 1 and reported(out, "error") == want and not reported(out, "info"),
                  "status %d, missing %s, extra %s" % (st, sorted(want - reported(out, "error")),
                                                       sorted(reported(out, "error") - want)))

        # partial
        st, out, _ = run(tool, "--root", d, "docs")
        check("partial: docs/ alone", st == 1 and reported(out, "error") == {w for w in want if w[0].startswith("docs/")}, out)
        st, out, err = run(tool, "--root", d, "nowhere")
        check("partial: a missing path is status 2", st == 2, "status %d" % st)
        # a path outside the root reads nothing: refused (fix round, finding 5)
        for outside in (os.path.join(d, "src"), "src/../..", ".."):
            st, out, err = run(tool, "--root", d, outside)
            check("partial: %s outside the root is status 2" % ("an absolute path" if os.path.isabs(outside) else outside),
                  st == 2 and "0 files" not in out, "status %d %s" % (st, out))

        # baseline
        bl = os.path.join(d, "tools", "lint_public_text_baseline.txt")
        st, out, _ = run(tool, "--root", d, "--update-baseline")
        check("baseline: written", st == 0 and os.path.exists(bl) and ("%d entries" % TOTAL) in out, out)
        text = open(bl).read() if os.path.exists(bl) else ""
        check("baseline: no spelling it freezes", all(n not in text for n in (A, B, C, D, "acme", "Users", "home")), text)
        st, out, _ = run(tool, "--root", d, "--gate", "--update-baseline")
        check("baseline: with --gate the same file", st == 0 and os.path.exists(bl) and open(bl).read() == text, out)
        st, out, _ = run(tool, "--root", d)
        check("baseline: the next plain run is clean", st == 0 and ("%d baselined" % TOTAL) in out, out)
        a_cpp = os.path.join(d, "src", "a.cpp")
        original = open(a_cpp).read()
        write(a_cpp, "// two lines\n// above\n" + original)
        st, out, _ = run(tool, "--root", d)
        check("baseline: lines inserted above keep it clean", st == 0, out)
        write(a_cpp, original + 'auto added = "' + U + "newname" + '";\n')
        st, out, _ = run(tool, "--root", d)
        n_added = len(FILES["src/a.cpp"]) + 1
        check("baseline: a new finding fails alone", st == 1 and reported(out, "error") == {("src/a.cpp", n_added, "Y1")}, out)
        write(a_cpp, original.replace(REF, "LLVM issue 1"))
        st, out, _ = run(tool, "--root", d)
        check("baseline: a fixed finding is a note", st == 0 and "matches nothing any more" in out, out)
        write(a_cpp, original)
        blob = os.path.join(d, BINARY[0])
        write(blob, BLOB + b"other bytes\0" + bytes(range(256)))
        st, out, _ = run(tool, "--root", d)
        check("baseline: a binary file changed elsewhere stays frozen", st == 0 and ("%d baselined" % TOTAL) in out, out)
        write(blob, BLOB + (U + "newname").encode() + b"\0")
        st, out, _ = run(tool, "--root", d)
        check("baseline: a new finding in a binary file fails alone",
              st == 1 and reported_binary(out, "error") == {(BINARY[0], "Y1", len(BLOB), 1)} and not reported(out, "error"),
              out)
        write(blob, BLOB)

        # promoted: a new finding of each code against the frozen tree
        for code, spelling in (("Y1", 'auto p = "' + U + "newname" + '/x";'), ("Y2", "// fixed in " + REF)):
            rel = "src/new_" + code + ".cpp"
            full = os.path.join(d, rel)
            write(full, "int first = 0;\n" + spelling + "\n")
            git(d, "add", rel)
            st, out, _ = run(tool, "--root", d)
            check("promoted: a new %s fails a plain run" % code,
                  st == 1 and reported(out, "error") == {(rel, 2, code)} and not reported(out, "info"), out)
            write(full, "int first = 0;\n" + spelling + "   // " + MARK + " a made-up case of the test\n")
            st, out, _ = run(tool, "--root", d)
            check("promoted: the %s marked passes" % code,
                  st == 0 and ("%d marked" % (MARKED + 1)) in out and not reported(out, "error"), out)
            write(full, "int first = 0;\n" + spelling + "\n")
            st, out, _ = run(tool, "--root", d, "--update-baseline")
            st, out, _ = run(tool, "--root", d)
            check("promoted: the %s frozen passes" % code,
                  st == 0 and ("%d baselined" % (TOTAL + 1)) in out and not reported(out, "error"), out)
            git(d, "rm", "-q", "-f", rel)
            write(bl, text)
        os.remove(bl)

        # marks
        write(os.path.join(d, BAD_MARKS[0]), text_of(BAD_MARKS[1]))
        git(d, "add", BAD_MARKS[0])
        st, out, _ = run(tool, "--root", d)
        check("marks: three bad marks, status 1",
              st == 1 and bad_marks(out) == {(BAD_MARKS[0], 1), (BAD_MARKS[0], 2), (BAD_MARKS[0], 3)}, out)
        check("marks: a mark without its reason covers nothing", (BAD_MARKS[0], 1, "Y1") in reported(out, "error"), out)
        check("marks: a mark whose reason holds a finding covers nothing",
              (BAD_MARKS[0], 3, "Y1") in reported(out, "error"), out)
        st, out, _ = run(tool, "--root", d, BAD_MARKS[0])
        check("marks: a run over one file reports the marks without a reason or with a finding in it alone",
              st == 1 and bad_marks(out) == {(BAD_MARKS[0], 1), (BAD_MARKS[0], 3)}, out)

        # message
        msgs = {
            "bare": ("Fix the leak (" + SHARP + "12)\n", 1),
            "reference": ("The squash.\n\nAs " + REF + " says.\n", 1),
            "address": ("See https://" + GITHUB + "acme/widgets/iss" "ues/7\n", 1),
            "gh": ("Closes G" "H-4\n", 1),
            "private": ("Built in " + TMP + "501/x\n", 1),
            "option": ("Built with -I" + U + A + "/inc\n", 1),
            "gh-case": ("see g" "H-4\n", 1),
            "clean": ("The workaround for LLVM issue 236815; C" + SHARP + " and &" + SHARP + "38; are no issues.\n", 0),
        }
        for name, (body, status) in msgs.items():
            p = os.path.join(d, "msg-" + name + ".txt")
            write(p, body)
            st, out, _ = run(tool, "--message", p)
            check("message: %s status %d" % (name, status), st == status, "status %d %s" % (st, out))
        st, out, _ = run(tool, "--message", "-", stdin=msgs["bare"][0])
        check("message: the standard input", st == 1 and "error: lint-public-text Y2" in out, out)
        st, _, _ = run(tool, "--message", os.path.join(d, "no-such-message.txt"))
        check("message: an unreadable file is status 2", st == 2, "status %d" % st)

        # bad calls
        plain = tempfile.mkdtemp(prefix="lint_public_text_plain_")
        try:
            st, _, _ = run(tool, "--root", plain)
            check("bad calls: no git work tree is 77", st == 77, "status %d" % st)
        finally:
            os.rmdir(plain)
        inner = os.path.join(d, "docs")
        st, _, _ = run(tool, "--root", inner)
        check("bad calls: a directory inside a work tree is 77", st == 77, "status %d" % st)
        for args in (["--update-baseline", "src"], ["--bogus"], ["--message", "x", "--gate"]):
            st, _, _ = run(tool, "--root", d, *args)
            check("bad calls: %s is status 2" % " ".join(args), st == 2, "status %d" % st)

        # account (Y3: information under the default name, a gate code under --account; no mark; DESIGN 1193, 1225)
        acc = os.path.join(d, "src", "account.txt")
        lines = ["owner " + ACCOUNT + " wrote it",            # 1: a word of its own: Y3
                 "built by " + ACCOUNT.upper() + "@host",     # 2: in another case, before @: Y3
                 "a " + ACCOUNT + "x and x" + ACCOUNT + " and " + ACCOUNT + "_1",   # 3: inside longer words: none
                 "in " + U + ACCOUNT + "/x",                 # 4: in a home path: Y1 alone
                 "2026" + ACCOUNT + " in text",               # 5: a digit before it in a text file: none
                 "-Us" "ers-" + ACCOUNT + "-Programming-sgcl"]   # 6: a slug of the harness: Y3
        write(acc, "\n".join(lines) + "\n")
        tar_like = b"\0" * 8 + b"ustar\x0000" + ACCOUNT.encode() + b"\0" * 20 + b"wheel\0" + ACCOUNT.encode() + b"\0"
        write(os.path.join(d, "tests", "data", "owner.tar"), tar_like)
        git(d, "add", "src/account.txt", "tests/data/owner.tar")
        want_lines = {("src/account.txt", 1), ("src/account.txt", 2), ("src/account.txt", 6)}
        want_binary = {("tests/data/owner.tar", "Y3", tar_like.find(ACCOUNT.encode()), 2)}
        st, out, _ = run(tool, "--root", d, "src/account.txt", "tests/data/owner.tar")
        y3 = {(f, n) for f, n, c in reported(out, "info") if c == "Y3"}
        check("account, default name: Y3 on its lines alone, as information, status as Y1 makes it",
              y3 == want_lines and not any(c == "Y3" for _, _, c in reported(out, "error"))
              and ("src/account.txt", 4, "Y1") in reported(out, "error") and st == 1 and out.rstrip().endswith("Y3 information"), out)
        check("account, default name: in a binary file after a digit (a tar header's owner), counted",
              reported_binary(out, "info") == want_binary, out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "tests/data/owner.tar", "--account", ACCOUNT, account="other" "name")
        y3 = {(f, n) for f, n, c in reported(out, "error") if c == "Y3"}
        check("account, --account: the same rows as errors, no information line, status 1",
              y3 == want_lines and reported_binary(out, "error") >= want_binary and not reported(out, "info")
              and not reported_binary(out, "info") and st == 1 and out.rstrip().endswith("Y3 gate"), out)
        write(acc, "owner " + ACCOUNT + " wrote it\n")
        st, out, _ = run(tool, "--root", d, "src/account.txt")
        check("account, default name: Y3 leaves the status alone", st == 0 and "1 information" in out, out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "--account", ACCOUNT)
        check("account, --account: Y3 alone fails the run", st == 1 and "1 new" in out and "0 information" in out
              and ("src/account.txt", 1, "Y3") in reported(out, "error"), out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "--account", ACCOUNT.upper())
        check("account, --account: the name in another case is the same name", st == 1 and "1 new" in out, out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "--no-info")
        check("account: --no-info leaves the Y3 line out, counted", st == 0 and not reported(out, "info")
              and "1 information" in out, out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "--no-info", "--account", ACCOUNT)
        check("account: --no-info does not hide Y3 under --account (an error)", st == 1
              and ("src/account.txt", 1, "Y3") in reported(out, "error"), out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "--account", "")
        check("account: --account '' turns Y3 off, said", st == 0 and "0 information" in out and "Y3 off:" in out
              and out.rstrip().endswith("Y3 off"), out)
        for name in ("root", "runner", "abc"):
            st, out, _ = run(tool, "--root", d, "src/account.txt", account=name)
            check("account: %s as the default name gives no Y3, said" % name, st == 0 and "0 information" in out
                  and "Y3 off:" in out, out)
            st, out, err = run(tool, "--root", d, "src/account.txt", "--account", name)
            check("account: --account %s is a bad call, said (a gate asked for is never silently off)" % name,
                  st == 2 and "--account: Y3 cannot read this name" in err and "0 new" not in out, out + err)
        st, out, _ = run(tool, "--root", d, "src/account.txt", "--account", "some-" + "other")
        check("account: --account chooses the name", st == 0 and "0 new" in out and "0 information" in out
              and "Y3 off" not in out and out.rstrip().endswith("Y3 gate"), out)
        st, out, _ = run(tool, "--root", d, "src/account.txt", account="")
        check("account: no USER or LOGNAME: the user record's name, or Y3 off, said",
              st == 0 and ("Y3 off:" in out or "0 information" in out), out)
        msg = os.path.join(d, "msg-account.txt")
        write(msg, "Made by " + ACCOUNT + ".\n")
        st, out, _ = run(tool, "--message", msg)
        check("account: --message does not read Y3", st == 0, out)
        st, out, _ = run(tool, "--message", msg, "--account", ACCOUNT)
        check("account: --message does not read Y3 under --account either", st == 0, out)

        # Y3 takes no mark: a tree of its own, so a whole-tree run sees only these lines
        mt = os.path.join(d, "marktree")
        write(os.path.join(mt, "src", "only.txt"), "owner " + ACCOUNT + "   # " + MARK + " a made-up owner of the fixture\n")
        write(os.path.join(mt, "src", "both.txt"),
              "# " + MARK + " a made-up home of the fixture\n" + "in " + U + "someone" "else/x by " + ACCOUNT + "\n")
        write(os.path.join(mt, "src", "reason.txt"),
              "in " + U + "someone" "else/y   # " + MARK + " the fixture of " + ACCOUNT + "\n")
        git(mt, "init", "-q")
        git(mt, "add", "-A")
        runs = {"default name": run(tool, "--root", mt),
                "--account": run(tool, "--root", mt, "--account", ACCOUNT, account="other" "name"),
                "another account": run(tool, "--root", mt, account="other" "name"),
                "Y3 off": run(tool, "--root", mt, "--account", "")}
        for how, (st, out, _) in runs.items():
            check("account, no mark (%s): the mark on the Y3-only line is a bad mark, status 1" % how,
                  st == 1 and bad_marks(out) == {("src/only.txt", 1)} and "2 marked" in out, out)
        st, out, _ = runs["default name"]
        check("account, no mark (default name): Y3 still reported on the marked lines, as information",
              {(f, n) for f, n, c in reported(out, "info") if c == "Y3"}
              == {("src/only.txt", 1), ("src/both.txt", 2), ("src/reason.txt", 1)}, out)
        st, out, _ = runs["--account"]
        check("account, no mark (--account): Y3 still reported on the marked lines, as errors",
              {(f, n) for f, n, c in reported(out, "error") if c == "Y3"}
              == {("src/only.txt", 1), ("src/both.txt", 2), ("src/reason.txt", 1)}, out)

        # Y3 under --account is never frozen: --update-baseline writes no row of it and still reports it
        ft = os.path.join(d, "freezetree")
        write(os.path.join(ft, "src", "owner.txt"), "owner " + ACCOUNT + "\n" + "in " + U + "someone" "else/z\n")
        write(os.path.join(ft, "tools", "README"), "the baseline's directory\n")
        git(ft, "init", "-q")
        git(ft, "add", "-A")
        st, out, _ = run(tool, "--root", ft, "--update-baseline", "--account", ACCOUNT)
        rows = open(os.path.join(ft, "tools", "lint_public_text_baseline.txt")).read()
        check("account, --account: --update-baseline freezes Y1 and no Y3 row, Y3 still fails the run",
              st == 1 and ("src/owner.txt", 1, "Y3") in reported(out, "error") and "Y1\tsrc/owner.txt" in rows
              and "Y3" not in rows and "baseline written, 1 entries" in out, out + rows)
        st, out, _ = run(tool, "--root", ft, "--account", ACCOUNT)
        check("account, --account: the next run fails on Y3 alone", st == 1 and "1 new" in out and "1 baselined" in out, out)

        # y3 work (R1): Y3's walk over n and 4n names in home paths, one line and one binary run
        sys.dont_write_bytecode = True   # the import leaves no __pycache__ beside the tool
        spec = importlib.util.spec_from_file_location("lint_public_text_under_test", tool)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        module.set_account(ACCOUNT)

        def line_of(n):
            return " ".join(U + ACCOUNT + "/p%d %s" % (i, ACCOUNT) for i in range(n))

        def work(read, data):
            steps = getattr(module, "WORK", None)
            before = steps["y3_steps"] if steps else 0
            best = None
            for _ in range(3):
                t = time.perf_counter()
                found = read(data)
                t = time.perf_counter() - t
                best = t if best is None else min(best, t)
            return (steps["y3_steps"] - before) // 3 if steps else None, best, found

        n = 2000
        for kind, read, wrap in (("a text line", lambda t: module.findings_of(t), lambda t: t),
                                 ("a binary run", lambda b: module.binary_findings(b), lambda t: b"\0" + t.encode() + b"\0")):
            s1, t1, f1 = work(read, wrap(line_of(n)))
            s4, t4, f4 = work(read, wrap(line_of(4 * n)))
            check("y3 work, %s: the walk's steps grow as the input (n %d, 4n %d)" % (kind, n, 4 * n),
                  s1 is not None and s1 > 0 and s4 <= 4 * s1 + 8, "steps %s and %s" % (s1, s4))
            check("y3 work, %s: 4n's time under 8 times n's (linear gives about 4)" % kind,
                  t4 < 8 * t1, "%.4f s and %.4f s, ratio %.1f" % (t1, t4, t4 / t1))
            codes = {f[0] for f in f4}
            check("y3 work, %s: Y3 found beside Y1 (the free names), none inside the homes" % kind,
                  codes == {"Y1", "Y3"} and (kind == "a text line" or
                                             [f[3] for f in f4 if f[0] == "Y3"] == [4 * n]), f4[:4])

        # y3 runs (D2): Y1 and Y2 read the same runs under every account
        rt = os.path.join(d, "runtree")
        far = b"\0" + ACCOUNT.encode() + b" " + b"a" * 6000 + b"/r#1 \0"
        write(os.path.join(rt, "tests", "data", "far.bin"), far)
        write(os.path.join(rt, "tools", "README"), "the baseline's directory\n")
        git(rt, "init", "-q")
        git(rt, "add", "-A")
        st, out, _ = run(tool, "--root", rt, "--update-baseline", account="other" "name")
        check("y3 runs: the Y2 finding frozen under another account", st == 0 and "1 entries" in out, out)
        st, out, _ = run(tool, "--root", rt)
        check("y3 runs: under the account the frozen row still matches (status 0, 1 baselined, Y3 information)",
              st == 0 and "0 new" in out and "1 baselined" in out and "1 information" in out, out)

        # y3 ascii (D4): letters outside ASCII that fold to s and k are no spelling of the name
        at = os.path.join(d, "src", "fold.txt")
        for name, fold in (("sorvakel", "\u017forvakel"), ("korvasel", "\u212aorvasel")):
            for extra in ("", "\u0130 changes the length of lower()\n"):
                write(at, extra + "made by " + fold + "\n")
                git(d, "add", "src/fold.txt")
                st, out, _ = run(tool, "--root", d, "src/fold.txt", "--account", name)
                check("y3 ascii: %r is not %s (%s)" % (fold[0], name, "the expression's branch" if extra else
                                                       "the quick search's branch"),
                      st == 0 and "0 new" in out, out)

        # list
        st, out, _ = run(tool, "--list-codes")
        check("list: Y1 and Y2 gate codes, Y3 a gate code under --account, else information",
              st == 0 and re.search(r"^Y1 ", out, re.M) and re.search(r"^Y2 ", out, re.M)
              and not re.search(r"^Y[12] .*\((information|a gate code)", out, re.M)
              and re.search(r"^Y3 .*\(a gate code under --account NAME, else information\)$", out, re.M), out)
    finally:
        if not keep:
            shutil.rmtree(d, ignore_errors=True)
    print("lint_public_text_test: %d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
