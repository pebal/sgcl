#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The test of the memo of a unit's output, tools/unit_memo.py (DESIGN 1341).

A scratch tree: a unit u.cpp including a.h, which includes b.h in one branch of #if and c.h in the other, and probes
a name with __has_include; an include directory of its own given by -I and another by -isystem (a directory outside
the toolchain, as Homebrew's libraries of the oracles are); and a directory standing for the toolchain's own, which
the walk leaves to the toolchain's identity. The unit's key is taken once, then after each change below, and must
change (a miss) or stay (a hit) as the list says:

  1. nothing changed: the same key (hit);
  2. a.h, which the unit includes, changed: another key;
  3. b.h, in the #if branch the compiler does not take, changed: another key;
  4. a file named as an included one appears in an earlier -I directory: another key;
  5. the name __has_include probes appears: another key;
  6. the unit's command changes (another -D): another key;
  7. the salt changes (another tool binary, another SDK's settings): another key;
  8. a header in the -isystem directory outside the toolchain changes: another key (correction 2 of DESIGN 1344);
  9. a header in the toolchain's directory changes: the same key (the toolchain's identity stands for it);
 10. a computed #include and an #embed make the walk report the unit as not to be memoized;
 11. put, get, a cut entry (a miss, never half an output), prune of an old entry and of a temporary file, drop;
 12. a memo directory holding other files, or another check's memo, is refused;
 13. toolchain_identity names the SDK's real path and the compiler directories' real paths;
 14. a computed #include of one macro (tests/types.h's form): followed to the file the command's -D names (a change
     of that file or of the -D is another key), naming nothing where the command leaves the macro undefined, and
     not memoizable where a file of the walk defines the macro or the -D names no file; a file of -include is walked
     (its change is another key); a macro whose value names a file found nowhere makes the unit not memoizable;
 15. a compile database's "command" read as a shell reads it: CMake's quoted -D names the umbrella, and a header
     reached only through it changes the key (review D1);
 16. `..` through a linked directory, a relative -include searched in the working directory, `#/**/include`,
     `%:include` and a continued `#`: walked, or the unit not memoizable (review D7; the continued `#` walked since
     package 1379);
 17. a variable of the environment the compilers read changes the key (review D8);
 18. the SDK a compiler reports (`compiler_sysroot`) stands in the identity in place of xcrun's (review D4).
 19. every spelling of a directive the compiler reads (review of 1341, L1): a comment before the `#` (on its line or
     ending there), a line splice inside `include` or before the name, a byte-order mark before a first-line
     `#include`, a form feed or a vertical tab before the `#`, the trigraphs `??=` and `??/`, `#include_next`,
     `#import`, `__has_include_next`, a CRLF line, the pragmas `include_alias` and `GCC dependency`, a NUL before
     or after the sign, a trigraph inside an included or probed name (and, 14j, in a -D value): the file walked,
     or the unit not memoizable.
 20. the walk's rule (package 1379, round 1), generated: every combination of what stands before the sign, the
     sign, what stands between the sign and the name, the name (a splice inside it too) and what stands between
     the name and its operand, and of the gaps around a `__has_include`'s parenthesis. A model of the compiler's
     phases 1 to 4 written apart from the walk (trigraphs on, as a command may turn them on) says what each text
     is: a directive that reads the file (20a: the file in the key, or the unit not memoizable), that defines or
     removes the macro (the macro known, or not memoizable), an #embed (not memoizable), or no such directive
     (20c: the walk's answer is that of the text without the line). 20b: the walk reads exactly the rule's read
     forms and leaves every other directive not memoizable.
 21. the characters the standard does not decide (round 2), from the compilers' answers held as data
     (ALPHABET_READ, made by tools/unit_memo_alphabet.py with clang 23.1.2 and g++ 16.2.0, -E, without and
     with -trigraphs): every byte 0 to 255 and the Unicode white spaces before the sign, after it, inside the name
     and after the name, the nine trigraphs there and inside a quoted name, 1161 texts. 21a: where the walk keys
     the unit, every file a compiler read is in the key. 21b: the walk answers what the rule says. 21c: what the
     rule reads, both compilers read.

  tests/tools/unit_memo_test.py [--keep DIR]

Exit status 0 when every check passes.
"""

import argparse
import itertools
import os
import re
import shutil
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(TREE, "tools"))
sys.dont_write_bytecode = True   # no tools/__pycache__ left in the tree by the test
import unit_memo  # noqa: E402
import unit_memo_alphabet  # noqa: E402

FILES = {
    "src/u.cpp": '#include "a.h"\n#include <ext/lib.h>\n#include <sys/tool.h>\nint main() { return 0; }\n',
    "src/a.h": '#pragma once\n#if FEATURE\n#include "b.h"\n#else\n#include "c.h"\n#endif\n'
               '#if __has_include(<probe/later.h>)\n#include <probe/later.h>\n#endif\n',
    "src/b.h": "#pragma once\nint b();\n",
    "src/c.h": "#pragma once\nint c();\n",
    "inc/README": "an include directory with no a.h yet\n",
    "oracle/include/ext/lib.h": "#pragma once\nint lib_v1();\n",
    "toolchain/include/sys/tool.h": "#pragma once\nint tool_v1();\n",
}

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print("FAIL: " + what)
    else:
        print("ok: " + what)


def write(root, rel, text):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write(text)


class Unit:
    """The key of src/u.cpp as a driver takes it: a fresh walk and a fresh hash cache, as each run has."""

    def __init__(self, root, memo_dir):
        self.root = root
        self.memo_dir = memo_dir
        self.args = ["clang++", "-std=c++20", "-I" + os.path.join(root, "inc"),
                     "-isystem", os.path.join(root, "oracle/include"),
                     "-isystem", os.path.join(root, "toolchain/include"), "-c", "src/u.cpp"]
        self.salt = {"tool": "t1", "toolchain": {"sdk_settings": "s1"}}

    def key(self):
        walk = unit_memo.IncludeWalk(skip=[os.path.join(self.root, "toolchain") + "/"])
        dirs = unit_memo.search_dirs(self.args, self.root)
        files, clear = walk.closure(os.path.join(self.root, "src/u.cpp"), dirs)
        memo = unit_memo.Memo(self.memo_dir, "test", self.salt)
        return memo.key({"directory": self.root, "arguments": self.args}, files), clear, files


# Case 20: what may stand in a directive's gaps. Each a text of its own; BOM only where the text starts (the
# first line), or between the sign and the name, where it is a character of the line (see `compiler_reads`).
GAPS = {"nothing": "", "spaces": "  ", "form feed": "\f", "vertical tab": "\v", "a comment": "/* c */",
        "two comments": "/* a */ /* b */", "a comment's end from the line before": "/* a\n b */", "a splice": "\\\n"}
BEFORE = dict(GAPS, **{"a byte-order mark": "﻿"})
BETWEEN = BEFORE
SIGNS = ("#", "%:", "??=")
NAMES = ("include", "include_next", "import", "embed", "define", "undef")
OPERAND = {"include": '"x.h"', "include_next": '"x.h"', "import": '"x.h"', "embed": '"x.h"',
           "define": 'M "x.h"', "undef": "M"}
# The rule's read forms (tools/unit_memo.py, above HIDDEN), written from its sentence: white space or nothing
# (a splice removed, a leading mark dropped) before `#` and between it and the name; for an include, the same
# before the operand; for a define or undef, white space before the macro's name.
PLAIN = ("nothing", "spaces", "form feed", "vertical tab", "a splice")
PLAIN_BEFORE = PLAIN + ("a byte-order mark",)
WHITE = ("spaces", "form feed", "vertical tab")


# Phase 1's nine trigraphs (C++14 [lex.trigraph]), the model's own table
TRIGRAPHS = {"=": "#", "/": "\\", "'": "^", "(": "[", ")": "]", "!": "|", "<": "{", ">": "}", "-": "~"}
# What both compilers ignore as white space beyond the standard's, from their answers (ALPHABET below)
COMPILERS_IGNORE = "\0"


def compiler_reads(text):
    """What the compiler takes the text's lines for, by the phases of translation (C++ [lex.phases] 1-4,
    [cpp.pre] 1), written apart from the walk's patterns. Phase 1: a U+FEFF that is the first character is
    deleted, a U+FEFF elsewhere stays a character (no white space, no identifier character under C++23's XID
    rules; under C11's ranges it would join the identifier, which no case here depends on); the nine trigraphs
    are replaced as a command may turn them on. Phase 2: every backslash-newline removed. Phase 3: each comment one
    space (its new-lines with it); a string literal copied whole; white space is the standard's (space, tab, form
    feed, vertical tab) and what the compilers' answers show them ignoring (`COMPILERS_IGNORE`, a NUL). Phase 4: a
    line whose first token is `#` or `%:` is a directive; its name is the identifier after it, white space skipped (a
    directive's name run into the next word is another name). The answer: a list of (kind, operand), kind one of
    'file' (include, include_next, import of a quoted name), 'resource' (embed), 'macro' (define, undef of an
    identifier), 'probe' (__has_include or __has_include_next of a quoted name)."""
    if text.startswith("﻿"):
        text = text[1:]
    text = re.sub(r"\?\?[=/'()!<>-]", lambda m: TRIGRAPHS[m.group(0)[2]], text).replace("\\\n", "")
    out, i, n = [], 0, len(text)
    while i < n:
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            out.append(" ")
            i = n if end < 0 else end + 2
        elif text.startswith("//", i):
            end = text.find("\n", i)
            out.append(" ")
            i = n if end < 0 else end
        elif text[i] == '"':
            end = text.find('"', i + 1)
            end = n - 1 if end < 0 else end
            out.append(text[i:end + 1])
            i = end + 1
        else:
            out.append(text[i])
            i += 1
    ws = " \t\f\v" + COMPILERS_IGNORE
    found = []
    for line in "".join(out).split("\n"):
        probe = re.search(r'__has_include(?:_next)?(?![A-Za-z0-9_])[ \t\f\v]*\([ \t\f\v]*"([^"]*)"', line)
        if probe:
            found.append(("probe", probe.group(1)))
        s = line.lstrip(ws)
        if s.startswith("#"):
            rest = s[1:].lstrip(ws)
        elif s.startswith("%:"):
            rest = s[2:].lstrip(ws)
        else:
            continue
        m = re.match(r"[A-Za-z_][A-Za-z0-9_]*", rest)
        name = m.group(0) if m else ""
        operand = rest[len(name):].lstrip(ws)
        if name in ("include", "include_next", "import") and operand.startswith('"'):
            found.append(("file", operand[1:operand.index('"', 1)]))
        elif name == "embed":
            found.append(("resource", operand))
        elif name in ("define", "undef") and re.match(r"[A-Za-z_]", operand):
            found.append(("macro", re.match(r"[A-Za-z_][A-Za-z0-9_]*", operand).group(0)))
    return found


def rule_matrix(root):
    """Case 20. Each text is one line of the matrix followed by `#include M` (the command gives -DM="y.h"), so a
    define or undef of M the walk knows makes the unit not memoizable, as a computed #include's macro defined in the
    walk does (case 14f)."""
    d = os.path.join(root, "rule")
    write(root, "rule/x.h", "#pragma once\n")
    write(root, "rule/y.h", "#pragma once\n")
    u = os.path.join(d, "u.cpp")
    x = os.path.join(d, "x.h")
    walk = unit_memo.IncludeWalk()
    macros = {"M": '"y.h"'}

    def ask(text):
        with open(u, "w", encoding="utf-8", newline="") as f:
            f.write(text)
        walk.scans.pop(u, None)
        files, clear = walk.closure(u, [d], macros)
        _, _, opaque, defined = walk.scan(u)
        return files, clear, opaque, defined

    base = ask("#include M\n")[:2]
    texts = []
    for b, sign, w, name, a, spliced in itertools.product(BEFORE, SIGNS, BETWEEN, NAMES, GAPS, (False, True)):
        spelled = name[:3] + "\\\n" + name[3:] if spliced else name
        line = BEFORE[b] + sign + BETWEEN[w] + spelled + GAPS[a] + OPERAND[name] + "\n"
        reads = (b in PLAIN_BEFORE and sign == "#" and w in PLAIN and
                 (name in ("include", "include_next", "import") and a in PLAIN or
                  name in ("define", "undef") and a in WHITE))
        texts.append(((b, sign, w, name + (" (a splice inside)" if spliced else ""), a), line, reads))
    for g1, g2, op in itertools.product(GAPS, GAPS, ("__has_include", "__has_include_next")):
        line = "#if " + op + GAPS[g1] + "(" + GAPS[g2] + '"x.h")\n#endif\n'
        texts.append(((op, g1, g2), line, g1 in PLAIN and g2 in PLAIN))

    counts = {"read": 0, "not memoizable": 0, "no directive": 0}
    neither, inexact, changed = [], [], []
    for what, line, reads in texts:
        kinds = compiler_reads(line)
        files, clear, opaque, defined = ask(line + "#include M\n")
        if not kinds:
            counts["no directive"] += 1
            if (files, clear) != base:
                changed.append(what)
            continue
        kind, operand = kinds[0]
        if kind in ("file", "probe"):
            followed = clear and x in files
            unmemoized = not clear
        elif kind == "macro":
            followed = operand in defined and not opaque
            unmemoized = not clear
        else:   # an #embed: the walk cannot name what it reads
            followed, unmemoized = False, not clear
        if not followed and not unmemoized:
            neither.append(what)
        exact = (followed and not opaque) if reads else opaque
        if not exact:
            inexact.append(what)
        counts["read" if followed and not opaque else "not memoizable"] += 1
    print("case 20: %d texts: %s" % (len(texts), ", ".join("%s %d" % kv for kv in counts.items())))
    check(not neither, "20a. every directive is followed or leaves the unit not memoizable, never neither: "
                       "%d neither %s" % (len(neither), neither[:6]))
    check(not inexact, "20b. the walk reads exactly the rule's read forms, every other directive not memoizable: "
                       "%d otherwise %s" % (len(inexact), inexact[:6]))
    check(not changed, "20c. a text the compiler takes as no such directive changes nothing: %d changed %s"
                       % (len(changed), changed[:6]))


# Case 21: the compilers' answers for every character the standard does not decide, held as data. Generated by
# tools/unit_memo_alphabet.py (its texts are case 21's: `unit_memo_alphabet.texts`, 1161 one-line texts, every byte
# 0 to 255 written raw and the Unicode white spaces before the sign, between it and the name, inside the name and
# after the name, the nine trigraphs and `??/` before a new line in those places, the nine inside a quoted name),
# 2026-11-13, with Homebrew clang 23.1.2 and g++-16 (Homebrew GCC 16.2.0), -E -P -std=c++20, without and with
# -trigraphs; its --check makes the table again and compares it with these rows. The rows where a compiler read a
# file; every other text read none in all four columns. Columns: clang, clang -trigraphs, g++, g++ -trigraphs; x the
# file x.h, tri the name with the trigraph replaced, lit the name as written.
ALPHABET_READ = """
    byte 00 before x x x x
    byte 00 between x x x x
    byte 00 after x x x x
    byte 09 before x x x x
    byte 09 between x x x x
    byte 09 after x x x x
    byte 0a before x x x x
    byte 0b before x x x x
    byte 0b between x x x x
    byte 0b after x x x x
    byte 0c before x x x x
    byte 0c between x x x x
    byte 0c after x x x x
    byte 0d before x x x x
    byte 20 before x x x x
    byte 20 between x x x x
    byte 20 after x x x x
    unicode feff before x x x x
    trigraph tri3d header lit tri lit tri
    trigraph tri2f header lit tri lit tri
    trigraph tri27 header lit tri lit tri
    trigraph tri28 header lit tri lit tri
    trigraph tri29 header lit tri lit tri
    trigraph tri21 header lit tri lit tri
    trigraph tri3c header lit tri lit tri
    trigraph tri3e header lit tri lit tri
    trigraph tri2d header lit tri lit tri
    trigraph tri-nl before x x x x
    trigraph tri-nl between - x - x
    trigraph tri-nl inname - x - x
    trigraph tri-nl after - x - x
"""


def alphabet_rule(kind, code, place):
    """What the walk's rule says of a text of case 21, from the rule's sentences alone: 'read' (x.h in the key),
    'opaque' (the unit not memoizable) or 'nothing' (the text's answer is an empty text's)."""
    if kind == "trigraph":
        # `??/` ending a line; a trigraph on a line the walk reads (after `#include`, inside its name)
        return "opaque" if code == "tri-nl" or place in ("after", "header") else "nothing"
    c = chr(int(code, 16))
    if c == "\0":
        return "opaque"                                  # the second sentence: a NUL anywhere
    white, newline = " \t\f\v", "\n\r"                   # a lone CR is a new line to the walk's reading
    if place == "before":
        return "read" if c in white + newline or c == "﻿" else "nothing"
    if place == "between":
        return "read" if c in white else "nothing"
    if place == "inname":
        return "nothing"
    # after `#include`: white space reads; a new line or an identifier's character makes no include; anything
    # else is an include the read form does not take
    if c in white:
        return "read"
    if c in newline or (c.isascii() and (c.isalnum() or c == "_")):
        return "nothing"
    return "opaque"


def alphabet_case(root):
    """Case 21. 21a: where the walk gives a key, every file a compiler read (ALPHABET_READ) is in it. 21b: the
    walk answers what the rule says (`alphabet_rule`). 21c: what the rule reads, both compilers read in both modes."""
    d = os.path.join(root, "alphabet")
    write(root, "alphabet/x.h", "#pragma once\n")
    u = os.path.join(d, "u.cpp")
    marks = {"x": lambda code: "x.h", "lit": lambda code: "a??%sb.h" % chr(int(code[3:], 16)),
             "tri": lambda code: "a%sb.h" % TRIGRAPHS[chr(int(code[3:], 16))]}
    read = {}
    for line in ALPHABET_READ.split("\n"):
        if line.strip():
            kind, code, place, *cols = line.split()
            read[(kind, code, place)] = {marks[c](code) for c in cols if c != "-"}
    walk = unit_memo.IncludeWalk()

    def ask(data):
        with open(u, "wb") as f:
            f.write(data)
        walk.scans.pop(u, None)
        files, clear = walk.closure(u, [d], {})
        return files, clear, walk.scan(u)[2]

    base = ask(b"")[:2]
    texts = unit_memo_alphabet.texts()
    unsound, inexact, unread = [], [], []
    counts = {"read": 0, "opaque": 0, "nothing": 0}
    for kind, code, place, data in texts:
        files, clear, opaque = ask(data)
        wanted = {os.path.join(d, n) for n in read.get((kind, code, place), ())}
        if clear and not wanted <= files:
            unsound.append((kind, code, place))
        says = alphabet_rule(kind, code, place)
        counts[says] += 1
        if says == "read":
            exact = clear and os.path.join(d, "x.h") in files and not opaque
            if read.get((kind, code, place)) != {"x.h"}:
                unread.append((kind, code, place))
        elif says == "opaque":
            exact = not clear
        else:
            exact = (files, clear) == base
        if not exact:
            inexact.append((kind, code, place))
    print("case 21: %d texts (%d rows with a file read): %s" % (len(texts), len(read),
                                                                 ", ".join("%s %d" % kv for kv in counts.items())))
    check(len(texts) == 1161, "21. the texts are the run's 1161")
    check(not unsound, "21a. where the walk keys the unit, every file a compiler read is in the key: %d not %s"
                       % (len(unsound), unsound[:6]))
    check(not inexact, "21b. the walk answers what the rule says: %d otherwise %s" % (len(inexact), inexact[:6]))
    check(not unread, "21c. what the rule reads, both compilers read in both modes: %d not %s"
                      % (len(unread), unread[:6]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", help="keep the scratch tree in this directory")
    args = ap.parse_args()
    root = args.keep or tempfile.mkdtemp(prefix="sgcl-unit-memo-")
    root = os.path.realpath(root)
    try:
        for rel, text in FILES.items():
            write(root, rel, text)
        memo_dir = os.path.join(root, "memo")
        u = Unit(root, memo_dir)
        k0, clear, files = u.key()
        check(clear, "the unit's walk is clear (no computed include, no #embed)")
        rels = sorted(os.path.relpath(f, root) for f in files)
        check(rels == ["oracle/include/ext/lib.h", "src/a.h", "src/b.h", "src/c.h", "src/u.cpp"],
              "the walk takes both #if branches and the -isystem file outside the toolchain, not the toolchain's: %s"
              % rels)

        # 1. nothing changed
        check(u.key()[0] == k0, "1. an unchanged unit keeps its key")

        # 2. an included file changes
        write(root, "src/a.h", FILES["src/a.h"] + "// changed\n")
        k2 = u.key()[0]
        check(k2 != k0, "2. a change of an included file changes the key")

        # 3. the branch the compiler does not take
        write(root, "src/b.h", FILES["src/b.h"] + "int b2();\n")
        k3 = u.key()[0]
        check(k3 != k2, "3. a change in the #if branch not taken changes the key")

        # 4. a file named as an included one appears in an earlier -I directory
        write(root, "inc/c.h", "#pragma once\nint c_shadow();\n")
        k4 = u.key()[0]
        check(k4 != k3, "4. a file appearing in an -I directory under an included name changes the key")

        # 5. the probed name appears
        write(root, "inc/probe/later.h", "#pragma once\n")
        k5 = u.key()[0]
        check(k5 != k4, "5. the name __has_include probes appearing changes the key")

        # 6. the command
        u.args.insert(1, "-DFEATURE=1")
        k6 = u.key()[0]
        check(k6 != k5, "6. another -D in the command changes the key")

        # 7. the salt: another tool, another SDK
        u.salt = {"tool": "t2", "toolchain": {"sdk_settings": "s1"}}
        k7 = u.key()[0]
        check(k7 != k6, "7a. another tool binary changes the key")
        u.salt = {"tool": "t2", "toolchain": {"sdk_settings": "s2"}}
        k7b = u.key()[0]
        check(k7b != k7, "7b. another SDK's settings change the key")

        # 8. correction 2: a header of an -isystem directory outside the toolchain
        write(root, "oracle/include/ext/lib.h", "#pragma once\nint lib_v2();\n")
        k8 = u.key()[0]
        check(k8 != k7b, "8. a changed header in an -isystem directory outside the toolchain is a miss")

        # 9. the toolchain's own directory is left to its identity
        write(root, "toolchain/include/sys/tool.h", "#pragma once\nint tool_v2();\n")
        check(u.key()[0] == k8, "9. a header of the toolchain's directory does not change the key")

        # 10. computed include and #embed
        write(root, "src/computed.cpp", '#define H "a.h"\n#include H\n')
        walk = unit_memo.IncludeWalk()
        check(not walk.closure(os.path.join(root, "src/computed.cpp"), [])[1],
              "10a. a computed #include makes the unit not memoizable")
        write(root, "src/embed.h", "#pragma once\nconst char data[] = {\n#embed \"blob.bin\"\n};\n")
        write(root, "src/embedder.cpp", '#include "embed.h"\n')
        check(not walk.closure(os.path.join(root, "src/embedder.cpp"), [])[1],
              "10b. an #embed in an included header makes the unit not memoizable")
        write(root, "src/probe_embed.cpp", "#if __has_embed(\"x\")\n#endif\n")
        check(not walk.closure(os.path.join(root, "src/probe_embed.cpp"), [])[1],
              "10c. __has_embed makes the unit not memoizable")
        names, opaque = unit_memo.parse_includes('#  include_next <x.h>\n#import "y.h"\n'
                                                 'bool b = __has_include("z.h");\n')
        check(names == [(False, "x.h"), (True, "y.h"), (True, "z.h")] and not opaque,
              "10d. #include_next, #import and __has_include are read: %s" % names)

        # 11. storage
        m = unit_memo.Memo(memo_dir, "test", None)
        m.put(k8, {"code": 0, "out": "one\ntwo\n"})
        check(m.get(k8) == {"code": 0, "out": "one\ntwo\n"}, "11a. a stored output reads back")
        p = os.path.join(memo_dir, k8[:2], k8 + ".memo")
        with open(p, "rb") as f:
            whole = f.read()
        with open(p, "wb") as f:
            f.write(whole[:len(whole) // 2])
        check(m.get(k8) is None, "11b. a cut entry is a miss")
        m.put(k8, {"code": 0, "out": "x"})
        other = "f" * 64
        m.put(other, {"code": 0, "out": "y"})
        old = time.time() - (unit_memo.PRUNE_DAYS + 1) * 86400
        os.utime(os.path.join(memo_dir, other[:2], other + ".memo"), (old, old))
        tmp = os.path.join(memo_dir, k8[:2], k8 + ".memo.123.tmp")
        with open(tmp, "wb") as f:
            f.write(b"half")
        check(m.prune() == 2, "11c. prune removes the entry unused for PRUNE_DAYS and the temporary file")
        check(m.get(k8) is not None and m.get(other) is None, "11d. prune keeps the entry in use")
        check(m.drop() == 1 and m.get(k8) is None, "11e. drop removes every entry")
        check(os.path.isfile(os.path.join(memo_dir, unit_memo.MARKER)), "11f. drop keeps the marker")

        # 12. what is not a memo directory
        foreign = os.path.join(root, "foreign")
        write(root, "foreign/keep.txt", "a file of the program\n")
        try:
            unit_memo.Memo(foreign, "test", None)
            check(False, "12a. a directory holding other files is refused")
        except SystemExit:
            check(True, "12a. a directory holding other files is refused")
        try:
            unit_memo.Memo(memo_dir, "another", None)
            check(False, "12b. another check's memo is refused")
        except SystemExit:
            check(True, "12b. another check's memo is refused")

        # 13. the toolchain's identity
        ident = unit_memo.toolchain_identity([os.path.join(root, "toolchain")])
        check(ident["compiler_dirs"] == [os.path.join(root, "toolchain")],
              "13a. the compiler directories are named by their real paths")
        sdk = unit_memo.sdk_path()
        if sdk:
            check(ident["sdk"] == os.path.realpath(sdk) and len(ident.get("sdk_settings", "")) == 64,
                  "13b. the SDK is named by its real path and the hash of its SDKSettings.json")
            dirs = unit_memo.toolchain_dirs([])
            check(os.path.realpath(sdk).rstrip("/") + "/" in dirs, "13c. the SDK's real path is a toolchain directory")
        else:
            print("skip: 13b, 13c (no SDK: xcrun --show-sdk-path failed)")

        # 14. computed includes of one macro, and -include
        write(root, "m/types.h", "#pragma once\n#if defined(MODULE_HEADER)\n#include MODULE_HEADER\n#endif\n")
        write(root, "m/mod_a.h", "#pragma once\nint a();\n")
        write(root, "m/mod_b.h", "#pragma once\nint b();\n")
        write(root, "m/t.cpp", '#include "types.h"\n')
        write(root, "m/forced.h", "#pragma once\n")
        mdir = os.path.join(root, "m")

        def mkey(cmd, salt="m"):
            w = unit_memo.IncludeWalk()
            files, clear = w.closure(os.path.join(mdir, "t.cpp"), unit_memo.search_dirs(cmd, mdir), unit_memo.defines(cmd),
                                     unit_memo.forced_includes(cmd))
            m = unit_memo.Memo(memo_dir, "test", salt)
            return m.key(cmd, files), clear, sorted(os.path.basename(f) for f in files)

        with_a = ["c++", "-I" + mdir, "-DMODULE_HEADER=<mod_a.h>", "-c", "t.cpp"]
        ka, clear, names = mkey(with_a)
        check(clear and names == ["mod_a.h", "t.cpp", "types.h"], "14a. the macro's file is walked: %s" % names)
        write(root, "m/mod_a.h", "#pragma once\nint a2();\n")
        check(mkey(with_a)[0] != ka, "14b. a change of the file the macro names changes the key")
        kb, clear, names = mkey(["c++", "-I" + mdir, "-DMODULE_HEADER=<mod_b.h>", "-c", "t.cpp"])
        check(clear and "mod_b.h" in names and kb != ka, "14c. another -D walks another file: %s" % names)
        _, clear, names = mkey(["c++", "-I" + mdir, "-c", "t.cpp"])
        check(clear and names == ["t.cpp", "types.h"], "14d. an undefined macro names nothing: %s" % names)
        _, clear, _ = mkey(["c++", "-I" + mdir, "-DMODULE_HEADER=1", "-c", "t.cpp"])
        check(not clear, "14e. a -D that names no file makes the unit not memoizable")
        write(root, "m/types.h", "#pragma once\n#define MODULE_HEADER <mod_b.h>\n#include MODULE_HEADER\n")
        _, clear, _ = mkey(with_a)
        check(not clear, "14f. a file of the walk defining the macro makes the unit not memoizable")
        forced = ["c++", "-I" + mdir, "-include", "forced.h", "-c", "t.cpp"]
        kf, clear, names = mkey(forced)
        check("forced.h" in names, "14g. the file of -include is walked: %s" % names)
        write(root, "m/forced.h", "#pragma once\nint forced();\n")
        check(mkey(forced)[0] != kf, "14h. a change of the file of -include changes the key")
        quoted = ["c++", "-I" + mdir, '-DMODULE_HEADER="<mod_a.h>"', "-c", "t.cpp"]
        write(root, "m/types.h", "#pragma once\n#if defined(MODULE_HEADER)\n#include MODULE_HEADER\n#endif\n")
        _, clear, names = mkey(quoted)
        check(not clear, "14i. a macro whose value names a file the walk finds nowhere (the shell's quotes kept) "
                         "makes the unit not memoizable: %s" % names)
        write(root, "m/mod_a??!.h", "#pragma once\n")
        _, clear, names = mkey(["c++", "-I" + mdir, "-DMODULE_HEADER=<mod_a??!.h>", "-c", "t.cpp"])
        check(not clear, "14j. a -D value holding a trigraph (another file where trigraphs are on) makes the unit "
                         "not memoizable: %s" % names)

        # 15. the rules lint reads a compile database's "command" as a shell does (review D1): CMake's
        # -DSGCL_TEST_MODULE_HEADER="<sgcl/core.h>" (in the shell's quotes) names the umbrella, and a header reached
        # only through it is in the key
        import rules_lint  # noqa: E402
        write(root, "d/tests/types.h", "#pragma once\n#include SGCL_TEST_MODULE_HEADER\n")
        write(root, "d/tests/u.cpp", '#include "types.h"\n')
        write(root, "d/sgcl/core.h", "#pragma once\n#include <sgcl/part.h>\n")
        write(root, "d/sgcl/part.h", "#pragma once\nint part_v1();\n")
        droot = os.path.join(root, "d")
        entry = {"directory": droot, "file": os.path.join(droot, "tests/u.cpp"),
                 "command": 'c++ -I%s -DSGCL_TEST_MODULE_HEADER="<sgcl/core.h>" -c tests/u.cpp' % droot}
        cargs = rules_lint.command_args(entry)
        check('-DSGCL_TEST_MODULE_HEADER=<sgcl/core.h>' in cargs,
              "15a. the command's quotes are the shell's: %s" % cargs)
        check(rules_lint.command_args({"arguments": ["c++", "-DX=\"y\""]}) == ["c++", "-DX=\"y\""],
              "15b. the arguments form is taken as given")

        def dkey():
            w = unit_memo.IncludeWalk()
            files, clear = w.closure(entry["file"], unit_memo.search_dirs(cargs, droot), unit_memo.defines(cargs),
                                     unit_memo.forced_includes(cargs), droot)
            return unit_memo.Memo(memo_dir, "test", "d").key(entry, files), clear, files
        kd, clear, files = dkey()
        check(clear and os.path.join(droot, "sgcl/part.h") in files,
              "15c. a header reached only through the umbrella is walked: %s" % sorted(files))
        write(root, "d/sgcl/part.h", "#pragma once\nint part_v2();\n")
        check(dkey()[0] != kd, "15d. a change of a header reached only through the umbrella changes the key")

        # 16. the walk's gaps of the review (D7): each walked or never a hit
        write(root, "l/real/b.h", "#pragma once\nint b_real();\n")
        write(root, "l/real/sub/a.h", '#pragma once\n#include "../b.h"\n')
        write(root, "l/tree/b.h", "#pragma once\nint b_tree();\n")
        os.symlink(os.path.join(root, "l/real/sub"), os.path.join(root, "l/tree/sub"))
        write(root, "l/tree/u.cpp", '#include "sub/a.h"\n')
        lw = unit_memo.IncludeWalk()
        files, clear = lw.closure(os.path.join(root, "l/tree/u.cpp"), [])
        check(clear and os.path.realpath(os.path.join(root, "l/real/b.h")) in files
              and os.path.join(root, "l/tree/b.h") not in files,
              "16a. `..` through a linked directory climbs from the link's target: %s" % sorted(files))
        write(root, "w/pre.h", "#pragma once\n")
        write(root, "w/src/u.cpp", "int u();\n")
        files, clear = unit_memo.IncludeWalk().closure(os.path.join(root, "w/src/u.cpp"), [], {}, ["pre.h"],
                                                       os.path.join(root, "w"))
        check(os.path.join(root, "w/pre.h") in files, "16b. a relative -include is searched in the working directory")
        for name, text in (("16c", '#/**/include "x.h"\n'), ("16d", '%:include "x.h"\n')):
            write(root, "h/%s.cpp" % name, text)
            check(not unit_memo.IncludeWalk().closure(os.path.join(root, "h/%s.cpp" % name), [])[1],
                  "%s. a directive the walk cannot read (%r) makes the unit not memoizable" % (name, text))
        # a `#` continued on the next line is read as the compiler reads it once the splice is removed (package 1379)
        check(unit_memo.scan_text('#\\\ninclude "x.h"\n')[0:3] == ([(True, "x.h")], [], False),
              "16e. a `#` continued on the next line: the directive read with the splice removed")

        # 17. the environment the compilers read is in the key (review D8)
        k_env = unit_memo.Memo(memo_dir, "test", "e").key("u", [])
        saved = os.environ.get("CPATH")
        os.environ["CPATH"] = os.path.join(root, "elsewhere")
        try:
            check(unit_memo.Memo(memo_dir, "test", "e").key("u", []) != k_env, "17. another CPATH changes the key")
        finally:
            if saved is None:
                del os.environ["CPATH"]
            else:
                os.environ["CPATH"] = saved

        # 18. the SDK a compiler reads, given to the toolchain's identity (review D4: GCC's is not xcrun's)
        write(root, "gsdk/SDKSettings.json", '{"Version": "1"}\n')
        gsdk = os.path.join(root, "gsdk")
        gid = unit_memo.toolchain_identity([], gsdk)
        check(gid["sdk"] == os.path.realpath(gsdk) and len(gid.get("sdk_settings", "")) == 64,
              "18a. the identity names the SDK given: %s" % gid.get("sdk"))
        write(root, "gsdk/SDKSettings.json", '{"Version": "2"}\n')
        check(unit_memo.toolchain_identity([], gsdk) != gid, "18b. that SDK's settings changing changes the identity")
        check(os.path.realpath(gsdk) + "/" in unit_memo.toolchain_dirs([], gsdk), "18c. the SDK given is left to it")
        write(root, "bin/fake-gcc", "#!/bin/sh\n[ \"$1\" = -print-sysroot ] && echo %s\n" % gsdk)
        os.chmod(os.path.join(root, "bin/fake-gcc"), 0o755)
        check(unit_memo.compiler_sysroot(os.path.join(root, "bin/fake-gcc")) == gsdk,
              "18d. compiler_sysroot reads what the compiler reports")

        # 19. every spelling of a directive the compiler reads (review of 1341, L1; package 1379): the file it names
        # is walked (its change changes the key), or the unit is not memoizable; never a key without it
        def spelled(name, text, want):
            d = os.path.join(root, "s", name)
            write(root, "s/%s/x.h" % name, "#pragma once\nint x_v1();\n")
            with open(os.path.join(d, "u.cpp"), "w", encoding="utf-8", newline="") as f:
                f.write(text)
            def skey():
                files, clear = unit_memo.IncludeWalk().closure(os.path.join(d, "u.cpp"), [d], {})
                return unit_memo.Memo(memo_dir, "test", "s").key("u", files), clear, files
            k, clear, files = skey()
            if want == "walked":
                write(root, "s/%s/x.h" % name, "#pragma once\nint x_v2();\n")
                check(clear and os.path.join(d, "x.h") in files and skey()[0] != k,
                      "%s. %r: the file is walked and its change changes the key" % (name, text))
            else:
                check(not clear, "%s. %r: the unit is not memoizable" % (name, text))
        spelled("19a", '/* a comment */ #include "x.h"\n', "not")
        spelled("19b", '#inc\\\nlude "x.h"\n', "walked")
        spelled("19c", '\ufeff#include "x.h"\n', "walked")
        spelled("19d", '\f#include "x.h"\n', "walked")
        spelled("19e", '\v#include "x.h"\n', "walked")
        spelled("19f", '??=include "x.h"\n', "not")
        spelled("19g", '#inc??/\nlude "x.h"\n', "not")
        spelled("19h", '/* a comment\n   of two lines */ #include "x.h"\n', "not")
        spelled("19i", '#include \\\n "x.h"\n', "walked")
        spelled("19j", '#include_next "x.h"\n', "walked")
        spelled("19k", '#import "x.h"\n', "walked")
        spelled("19l", '#if __has_include_next("x.h")\n#endif\n', "walked")
        spelled("19m", '#include "x.h"\r\n', "walked")
        spelled("19n", '#pragma include_alias("y.h", "x.h")\n#include "y.h"\n', "not")
        spelled("19o", '#pragma GCC dependency "x.h"\n', "not")
        spelled("19p", '_Pragma("GCC /* c */ dependency \\"x.h\\"")\n', "not")
        spelled("19q", '#if __has_include /* c */ ("x.h")\n#endif\n', "not")
        # the rule's second sentence (round 2): a NUL anywhere, a trigraph on a line the walk reads
        spelled("19r", '\0#include "x.h"\n', "not")
        spelled("19s", '#\0include "x.h"\n', "not")
        spelled("19t", '#include "x??!.h"\n', "not")
        spelled("19u", '#include <x.h??>\n', "not")
        spelled("19v", '#if __has_include("x??!.h")\n#endif\n', "not")

        # 20. the walk's rule, generated (package 1379, round 1)
        rule_matrix(root)

        # 21. the compilers' answers for every byte, the Unicode white spaces and the trigraphs (round 2)
        alphabet_case(root)
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)
    if failures:
        print("%d FAILED" % len(failures))
        return 1
    print("all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
