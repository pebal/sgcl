#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The Lean project of the classes' proofs, built and run (DESIGN 1546).

    python3 -I tools/proof_lean.py build  --project DIR --work DIR [--mb M] [--seconds S]
    python3 -I tools/proof_lean.py check  --project DIR --work DIR --proof FILE [--root DIR] [--cxx C] [--cxx-flags F]
    python3 -I tools/proof_lean.py oracle --project DIR --work DIR --cxx C [--cxx-flags F] [--cxx-defs D] --lib LIB
                                          [--root DIR] --inputs SCRIPT [--side PATH]
    python3 -I tools/proof_lean.py scan   --project DIR
    python3 -I tools/proof_lean.py digest --project DIR

The project (tests/proof_lean/) names no package and pins its toolchain in lean-toolchain. Every form but
`scan` first looks for that toolchain where elan installs it ($ELAN_HOME, or ~/.elan, then
toolchains/<the pin with / as -- and : as --->/bin), and runs its own `lean`, `leanchecker` and `leanc`, never
elan's and never `lake`: so nothing is fetched, whatever the pin, and no lakefile runs. Without Lean (no elan, no
lean, no toolchains directory) or without the pinned toolchain it says so in one line and exits 77.

build   refuses a project outside its closed form (form_findings, a reading of the sources: the words, forms,
        attributes and `#` commands that run a program of the project or go around the kernel, and a file the
        reading cannot read as Lean does) or with a module of Sgcl/ the root file Sgcl.lean does not import; refuses
        on a machine where the project's code cannot be confined (macOS's sandbox-exec, see `confined`); holds the
        toolchain to its files (every file under its directory hashed, the digest compared with the line
        lean-toolchain.sha256 records for the pin and the platform); then, in a new directory <work>/run.* of this
        run alone (removed at its end, with any an earlier run left: nothing an earlier run wrote enters), copies
        the project's files, writes the parser's reading (Parse.lean), the reader (Axioms.lean) and the probe
        (Probe.lean), and runs, each step confined (no write but into a new directory of that step, no process
        started, no network) and under tools/run_capped.py's caps (8192 MiB, 900 s, by default; each file 256 MiB,
        each step's directory 1024 MiB): the probe, which must find its write outside and its process refused;
        `lean --run Parse.lean`, the toolchain's own parser over every file of the project read as data, nothing of
        it elaborated, whose reading must stand in the closed form (parsed_form: every kind of syntax on
        PARSE_KINDS, no forbidden word, the attributes, the `variable`s, no scoped `open`, the imports, the
        declarations the same as this tool's reading, every file read to its end; round 6), so that no code of
        the project runs in a compile and the declarations are the ones Lean elaborates from the text; the
        toolchain's `lean` over each
        module of the library in the order of its imports, the module it writes copied by the tool into the run's
        lib (where no step writes); the toolchain's leanchecker over every module of the library (the kernel's
        replay, the toolchain's lib first in its search path); and `lean --run Axioms.lean`. Each step's output is
        read through a pipe, and a panic of the toolchain's runtime ends its step (LEAN_ABORT_ON_PANIC). A build
        whose output says that a declaration uses `sorry` is refused, and so is a compile that leaves anything but
        its module. The reader is a program that imports Lean alone, so no command, macro or notation of the
        project is elaborated with it: it imports the toolchain's modules the library imports (Init alone) from the
        toolchain's lib alone and prints each with its file; it reads each module file of the library in import
        order as data and replays the declarations of its constant array in the kernel (refusing a file whose names
        differ from its constants, whose imports are not Init or a module before it, or whose declaration the
        kernel refuses), and prints from the declarations the kernel accepted, never through a file's lookup table,
        for every public theorem and definition its axioms, its binders, its statement (an instance of a toolchain
        class at toolchain types other than the toolchain's own noted), and any module of the library holding an
        `init` attribute or constant the environment lacks. After the reader the toolchain's digest is taken again
        and the run's modules and the tool's programs compared with what the tool wrote. A module of the library
        the reader did not replay or found anywhere but the run's lib, any other from anywhere but the toolchain's
        lib or outside its Init, an `init` attribute, a missing constant or a difference after the reader is
        refused (rounds 2 to 6). Only when all pass is <work>/axioms.log written, its first lines the replay's and
        the reader's, and a run refused leaves none. One build at a time: <work>/lock is held (flock) for the whole
        run. The figures of each step are printed and appended to <work>/runs.log; each step's output is saved in
        <work> for the reader of the run, and no check reads it back.
check   build, then tools/proof_check.py over the proof file with --lean-axioms <work>/axioms.log; its
        status is proof_check's.
oracle  build (the check), then in another new directory <work>/oracle.* the C++ side and the models as programs:
        the C++ side, <project>/<--side> (oracle/money.cpp by default; DESIGN 1574), compiled by --cxx with
        --cxx-flags (a string, split as a shell does), the definitions of --cxx-defs (split so too: the library's interface definitions), -std=c++20
        -O2, the tree's root (--root, by default the directory two above the project) as the include path, linked
        with --lib (the built library; a shared one found by its rpath) and the system's libraries the library
        needs, under the caps of a step (round 8: the program is built by the tool, never a target of the build,
        so the entry runs where only the library and the tests were built; a compile that fails refuses the run
        with its output's tail, never a skip); the models' program (the one place
        the project's code runs as a program, after the check's end): every module and the program's root compiled
        to C by confined compiles as in the check, the C compiled and linked by the toolchain's leanc (confined,
        processes of the toolchain's programs allowed), the inputs written by the script (run by this Python, -I),
        both programs given them on their standard input under caps (2048 MiB, --seconds), the models' program
        confined, and their outputs, read through pipes, compared whole: the count of lines per kind (the first
        field) and every line that differs, the first 20 printed. --side is a path relative to the project and
        --inputs a path (relative to the project or absolute) of a file inside it: each refused before anything is
        built when it is absolute (--side), holds a `..` component, leaves the project through a symbolic link
        (resolved first), is a directory or is not there; the named side takes the constant's place and nothing
        else changes (the same command, caps, directory and comparison). Neither the C++ side's compile nor its run
        is confined (no code of the project in either): the compile reads what the compiler reads, the side's
        source, the tree under --root, the library and the system's headers and libraries.
scan    reads the project's sources alone (no Lean): the declarations, the tie lines and `-- untied:` marks with
        the definition each stands above, the words a proof must not hold and the other findings of the closed
        form by this tool's own reading (proof_check's K13; the build decides the form by the toolchain's parser);
        prints them. Starts nothing.
digest  prints the line lean-toolchain.sha256 holds for the installed pinned toolchain on this platform:
        `<pin> <platform> <files> <sha256>` (the coordinator records it once, from a toolchain as elan installed it).

Exit: 0 done; 1 the build or the run refused, a finding or a difference; 2 a call it cannot answer; 77 Lean
or the pinned toolchain absent.
"""
import fcntl
import json
import os
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import tomllib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import run_capped  # noqa: E402

PROJECT_FILES = ("lakefile.toml", "lean-toolchain", "lake-manifest.json")
LIBRARY = "Sgcl"
EXE = "oracle"
# the C++ side of the oracle, under the project (round 8), and the system's libraries the library links with
CXX_SIDE = os.path.join("oracle", "money.cpp")
CXX_EXE = "money_lean_oracle"
FRAMEWORKS = ("ImageIO", "CoreGraphics", "CoreFoundation", "Accelerate", "Security", "CoreServices", "Foundation")
STANDARD_AXIOMS = frozenset(("propext", "Classical.choice", "Quot.sound"))
# The words a file of the project must not hold as a word of Lean (outside comments and strings). The brief's
# seven (DESIGN 1545): sorry and admit close a goal with no proof; native_decide trusts the compiler; axiom adds
# one; unsafe, implemented_by and extern give a constant a body the kernel does not check. Two more, each a way
# around the kernel for a model cited by its own name: partial (a partial definition is an opaque constant to the
# kernel, so the proofs inside its body reach no axioms read), skipKernelTC (the option that adds a
# declaration without the kernel's check).
FORBIDDEN = ("sorry", "admit", "native_decide", "axiom", "unsafe", "implemented_by", "extern", "partial",
             "skipKernelTC",
             # round 1 (the review's D1): more ways to a declaration the kernel does not see as written. sorryAx and
             # stop (the rest of a proof admitted) and native, ofReduceBool, ofReduceNat (`decide +native`, the
             # compiler trusted) reach the axioms of a cited name, so K11 sees them there too; opaque hands a model's
             # work to a constant with no body to check, as partial does; debug is every `set_option debug.*`
             # (byAsSorry, skipKernelTC); elab, elab_rules, run_tac, run_cmd, run_elab, initialize and
             # builtin_initialize run a program of the project at elaboration (with `import Lean`, which the closed
             # form refuses too); include puts a hypothesis into a theorem that its statement does not show
             "sorryAx", "stop", "native", "ofReduceBool", "ofReduceNat", "opaque", "debug", "elab", "elab_rules",
             "run_tac", "run_cmd", "run_elab", "initialize", "builtin_initialize", "include",
             # round 2 (R1-1): every form of syntax a project could give a command, a term or a printer of its
             # own (a macro's body is a program run at elaboration: it builds names from strings that no list
             # of words sees); `variable` stands only in VARIABLE's form (R1-3)
             "macro_rules", "syntax", "notation", "infix", "infixl", "infixr", "prefix", "postfix",
             "declare_syntax_cat", "app_unexpander", "binder_predicate",
             # round 6 (R5-1): `macro` in every form, the tactic macro of rounds 2 to 5 included (it adds a token,
             # so the text after it is read by a parser the file itself changed); reduceBool and reduceNat, whose
             # reduction by the kernel or the elaborator runs the compiled code of the project
             "macro", "reduceBool", "reduceNat")
# The one form of `variable` (round 2, R1-3): implicit binders of types, `{D : Type}`, which a theorem takes only
# where its statement names them; an instance binder (`[C]`, taken by every later theorem), an explicit one or a
# hypothesis would stand in no theorem's line.
VARIABLE = re.compile(r"^variable(?:\s+\{[A-Za-z_][\w']*(?:\s+[A-Za-z_][\w']*)*\s*:\s*Type\})+\s*$")
# What may start the line of code after a `variable` line: a new command, so that it does not continue on the
# next line.
COMMANDS = ("theorem", "def", "abbrev", "private", "protected", "noncomputable", "instance", "structure",
            "inductive", "class", "namespace", "end", "section", "open", "variable", "set_option", "attribute",
            "universe", "example", "import", "mutual", "@[", "#check", "#print")
# The `#` commands a file may hold (round 3): the two that only print. Every other one is refused, `#eval` first
# (a program of the project run at elaboration), and `#guard`, `#reduce`, `#synth` with it: no list of the
# evaluating ones is kept, the printing ones are.
HASH_COMMAND = re.compile(r"(?<![\w#'.])#([A-Za-z_][A-Za-z0-9_]*)")
HASH_COMMANDS = ("check", "print")
# The attributes a declaration may carry, in `@[...]` and `attribute [...]` (round 3, R2-1): the ones that steer
# the elaborator's rewriting, unfolding and inlining. Every other one is refused: `init` and `builtin_init` run a
# program of the project at every import of its module (in the build's later compiles), and the rest hand the
# compiler or the elaborator code of the project (`extern`, `export`, `csimp`, `macro`, `term_elab`, `tactic`,
# `command_elab`, `delab`, `instance` written as an attribute).
ATTRIBUTES = ("simp", "inline", "noinline", "macro_inline", "reducible", "irreducible", "semireducible",
              "specialize")
ATTRIBUTE_ARGS = re.compile(r"^(?:\s+(?:←|<-|↓|↑|high|low|mid|default|\d+))*\s*$")
# The closed form of lakefile.toml (round 1, D1): every key and value the tool allows; anything else, a
# lakefile.lean, a package in lake-manifest.json or an import of no module of the library is a finding, since an
# option given there (`moreLeanArgs = ["-Ddebug.skipKernelTC=true"]`) or a program of another module changes what
# the build checks without a word in a .lean file.
LAKEFILE_TOP = ("name", "version", "defaultTargets", "leanOptions", "lean_lib", "lean_exe")
LEAN_OPTIONS = {"relaxedAutoImplicit": False, "autoImplicit": False}


class Refused(Exception):
    pass


# ----------------------------------------------------------------------------- reading Lean sources
#
# One lexer (round 4, R3-1 (a), R3-2). Every earlier round read the project's text with lexers of its own and
# each time a form of text was found where they and Lean disagreed about where a string or a comment ends, so
# that code Lean ran was blank to the reading. This lexer reads a file once and gives two readings that share
# every boundary: `plain`, where every comment, string and character literal is blank, and `interp`, the same
# with the text between a string's `{` and its `}` kept as code (the term of an interpolated string). Whether Lean
# reads a string as interpolated depends on what stands before it, which a lexer cannot know; the file is held
# to a form in which both answers end the string at the same place, and the findings of both readings count.
# Where this reading cannot tell how Lean lexes a place, the file is refused with the place named (`problems`),
# never read one way: what Lean did with each form was learned by running the pinned toolchain over it
# (docs/tools/proof_lean.md, "The reading of the sources"). These refusals keep the reading honest; they are no
# longer what keeps the project's code from changing the check (the confinement is, `confined` below).

# The escapes Lean reads in a string and a character literal (the pinned toolchain refuses `\{` in a plain
# string, `\u{...}` and every other letter, and goes on lexing inside the string after the error: so any other
# escape is a refusal here)
ESCAPE = re.compile(r'\\(?:[\\"\'ntr]|x[0-9a-fA-F]{2}|u[0-9a-fA-F]{4}|\n)')
CHAR_LITERAL = re.compile(r"'(?:\\(?:[\\\"'ntr]|x[0-9a-fA-F]{2}|u[0-9a-fA-F]{4})|[^\\'\n])'")
# what Lean may take for a character literal it then fails to read
CHAR_SHAPE = re.compile(r"'(?:\\[^'\n]{1,10}|[^\\'\n])'")
RAW_START = re.compile(r'r(#*)"')
# what an interpolated term may not hold: each would let Lean end the term, or the string, elsewhere than the
# first `}`
TERM_BAD = ('"', "'", "\\", "{", "«", "`", "--", "/-")


def _ascii_ident(c):
    return c.isascii() and (c.isalnum() or c in "_'!?")


def _token_start(text, i):
    """whether Lean starts a token at i (a `'` or an `r` there): "yes", "no" (i continues an identifier), or None
    where this reading cannot tell: after a character outside ASCII (Lean's identifiers take some of them, its
    operators the others), after `.`, after a number (`1'"'` is a number and a character literal to Lean)"""
    if i == 0:
        return "yes"
    p = text[i - 1]
    if not p.isascii() or p == ".":
        return None
    j = i
    while j > 0 and _ascii_ident(text[j - 1]):
        j -= 1
    if j == i:
        return "yes"
    return "no" if text[j].isalpha() or text[j] == "_" else None


def lex(text):
    """(plain, interp, problems) of a file's text: the two readings (line breaks kept, every other character of a
    blank region a space; `«name»` read as the name) and [(line, what)] of the places this reading cannot tell how
    Lean lexes"""
    n, plain, interp, problems = len(text), [], [], []

    def blank(a, b):
        s = re.sub(r"[^\n]", " ", text[a:b])
        plain.append(s)
        interp.append(s)

    def keep(s):
        plain.append(s)
        interp.append(s)

    def problem(at, what):
        problems.append((text.count("\n", 0, at) + 1, what))

    i = 0
    while i < n:
        c = text[i]
        if text.startswith("--", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
        elif text.startswith("/-", i):
            # nested, a doc comment's too; `/--` and `/-!` open with three characters (`/--/` opens one)
            depth, j = 1, (i + 3 if text.startswith(("/--", "/-!"), i) else i + 2)
            while j < n and depth:
                if text.startswith("/-", j):
                    depth, j = depth + 1, j + 2
                elif text.startswith("-/", j):
                    depth, j = depth - 1, j + 2
                else:
                    j += 1
            if depth:
                problem(i, "a comment with no end")
            blank(i, j)
            i = j
        elif c == "r" and RAW_START.match(text, i) and _token_start(text, i) != "no":
            if _token_start(text, i) is None:
                problem(i, "a raw string after `%s`: Lean may read it as raw or as an identifier and a string"
                        % text[i - 1])
            m = RAW_START.match(text, i)
            end = text.find('"' + m.group(1), m.end())
            if end < 0:
                problem(i, "a raw string with no end")
                j = n
            else:
                j = end + 1 + len(m.group(1))
            blank(i, j)
            i = j
        elif c == '"':
            j, terms = i + 1, []
            while j < n and text[j] != '"':
                if text[j] == "\\":
                    m = ESCAPE.match(text, j)
                    if m:
                        j = m.end()
                    else:
                        problem(j, "the escape `\\%s`, which Lean does not read in a string (it lexes on inside the "
                                   "string after the error)" % text[j + 1:j + 2].replace("\n", ""))
                        j += 2
                elif text[j] == "{":
                    # the term of an interpolated string: to the first `}`, holding nothing that could end it or
                    # the string elsewhere for Lean
                    k = j + 1
                    while k < n and text[k] not in '}"':
                        k += 1
                    term = text[j + 1:k]
                    if k >= n or text[k] != "}":
                        problem(j, "a `{` in a string with no `}` before the string's end: Lean reads the string as "
                                   "plain or as interpolated, and the two end it in different places")
                        j += 1
                    elif any(b in term for b in TERM_BAD):
                        problem(j, "a `{...}` in a string holding %s: as an interpolated term Lean may end it, or "
                                   "the string, elsewhere" % ", ".join("`%s`" % b for b in TERM_BAD if b in term))
                        j = k + 1
                    else:
                        terms.append((j + 1, k))
                        j = k + 1
                else:
                    j += 1
            if j >= n:
                problem(i, "a string with no end (Lean lexes on inside it after the error)")
                end = n
            else:
                end = j + 1
            s = re.sub(r"[^\n]", " ", text[i:end])
            plain.append(s)
            at = i
            for a, b in terms:
                interp.append(s[at - i:a - i])
                interp.append(text[a:b])
                at = b
            interp.append(s[at - i:])
            i = end
        elif c == "'":
            ts = _token_start(text, i)
            m = CHAR_LITERAL.match(text, i)
            shaped = m is not None or CHAR_SHAPE.match(text, i) is not None or text[i + 1:i + 2] in ('"', "«", "\\")
            if ts is None and shaped:
                problem(i, "a `'` after `%s`: Lean may read a character literal there or not" % text[i - 1])
            if ts != "no" and m:
                blank(i, m.end())
                i = m.end()
            else:
                if ts == "yes" and text[i + 1:i + 2] in ('"', "«", "\\"):
                    problem(i, "a character literal Lean does not read (it lexes on inside it after the error)")
                keep(c)
                i += 1
        elif c == "«":   # «an identifier»: its text is a word
            j = text.find("»", i)
            if j < 0:
                problem(i, "a `«` with no `»`")
                j = n
            keep(" " + re.sub(r"[^\S\n]", "_", text[i + 1:j]) + " ")
            i = j + 1
        else:
            keep(c)
            i += 1
    return "".join(plain), "".join(interp), problems


def strip(text, interp=True):
    """one reading of the text (lex): the interpolated one, or with interp=False the plain one"""
    p, q, _ = lex(text)
    return q if interp else p


DECL = re.compile(r"^\s*(?:@\[[^\]]*\]\s*)*((?:(?:private|protected|noncomputable|partial|unsafe|nonrec)\s+)*)"
                  r"(theorem|def|abbrev|instance|structure|inductive|class|opaque)\s+([^\s:({\[]+)")
TIE = re.compile(r"^\s*--\s*tie:\s*(\S+)\s*\|\s*(.+?)\s*\|\s*([0-9a-f]{12})\s*$")
UNTIED = re.compile(r"^\s*--\s*untied:\s*\S")
UNTIED_END = re.compile(r"--\s*untied:\s*\S")
WORD = re.compile(r"[A-Za-z_\u00c0-\uffff][A-Za-z0-9_'!?\u00c0-\uffff]*(?:\.[A-Za-z_\u00c0-\uffff][A-Za-z0-9_'!?\u00c0-\uffff]*)*")


def forbidden_words(code):
    """{line: [word]} of the words a proof must not hold in a reading of the file"""
    out = {}
    for no, line in enumerate(code.splitlines(), 1):
        for w in WORD.findall(line):
            for part in w.split("."):
                if part in FORBIDDEN:
                    out.setdefault(no, []).append(part)
    return out


def statement_words(lines, no, name_end):
    """the words of a declaration's statement: its text from after its name to the first `:=`, `where` or line
    beginning with `|` that stands outside brackets"""
    text = "\n".join(lines[no - 1:])[name_end:]
    depth, i, n = 0, 0, len(text)
    while i < n:
        c = text[i]
        if c in "([{\u27e8\u2983":
            depth += 1
        elif c in ")]}\u27e9\u2984":
            depth -= 1
        elif depth <= 0 and (text.startswith(":=", i) or re.match(r"\bwhere\b", text[i:])
                             and (i == 0 or not re.match(r"[\w'.]", text[i - 1]))
                             or c == "\n" and re.match(r"\n\s*\|", text[i:])):
            break
        i += 1
    return set(p for w in WORD.findall(text[:i]) for p in [w] + w.split("."))


def attribute_findings(code):
    """[(line, text)] of the attributes outside ATTRIBUTES in a file's plain reading: every `@[...]` and
    `attribute [...]`, each of its comma-separated entries (after `local`, `scoped` and `-`) named by its first word,
    the rest of the entry only of ATTRIBUTE_ARGS (round 3, R2-1)"""
    out = []
    for m in re.finditer(r"@\[|(?<![\w'.])attribute\s*\[", code):
        depth, k = 1, m.end()
        while k < len(code) and depth:
            depth += {"[": 1, "]": -1}.get(code[k], 0)
            k += 1
        body, no = code[m.end():k - 1], code.count("\n", 0, m.start()) + 1
        parts, depth, at = [], 0, 0
        for j, c in enumerate(body):
            depth += {"[": 1, "(": 1, "]": -1, ")": -1}.get(c, 0)
            if c == "," and depth == 0:
                parts.append(body[at:j])
                at = j + 1
        parts.append(body[at:])
        for part in parts:
            e = re.sub(r"^\s*(?:(?:local|scoped)\s+)?-?\s*", "", part)
            w = WORD.match(e)
            if not w or w.group(0) not in ATTRIBUTES or not ATTRIBUTE_ARGS.match(e[w.end():]):
                out.append((no, "the attribute `%s`: only %s are allowed (`init` runs a program of the project at "
                                "every import of its module; the others hand the compiler or the elaborator code "
                                "of the project)" % (" ".join(part.split()), ", ".join("`%s`" % a for a in ATTRIBUTES))))
    return out


def read_file(path, rel):
    """{rel, decls: [(full name, kind, line, private)], ties: [(proof, key, stamp, line)], words: [(word, line)],
    imports: [(module, line)], refs: {full name: set of the words of its text}, tied: {tie line: full name of the
    definition it stands above, or None}, untied: {full name: line of its `-- untied: <why>` mark}, marks: {mark
    line: full name or None}, heads: {full name: the words of its statement}, form: [(line, text)] of the closed
    form's findings of this file's code} of one .lean file"""
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except (OSError, UnicodeDecodeError) as e:
        raise Refused("%s: cannot read: %s" % (rel, e))
    # two readings that share every boundary (round 4, lex): every string plain; every string's {...} read as
    # code. The words and the closed form's findings of both count (R3-1 (a): round 3 read attributes and `#`
    # commands from the plain one alone); the declarations and references come from the plain one, the boundaries
    # being the same; a place where this reading cannot tell how Lean lexes is a finding of the form
    code, icode, problems = lex(text)
    R = {"rel": rel, "decls": [], "ties": [], "words": [], "imports": [], "refs": {}, "tied": {}, "untied": {},
         "marks": {}, "heads": {}, "form": []}
    R["form"] += [(no, "%s: the file can be read two ways" % what) for no, what in problems]
    readings = [forbidden_words(code), forbidden_words(icode)]
    for no in sorted(set().union(*readings)):
        ws = []
        for found in readings:
            for w in found.get(no, []):
                if found[no].count(w) > ws.count(w):
                    ws.append(w)
        R["words"] += [(w, no) for w in ws]
    raw = text.splitlines()
    for no, line in enumerate(raw, 1):
        m = TIE.match(line)
        if m:
            R["ties"].append((m.group(1), m.group(2), m.group(3), no))
        elif UNTIED.match(line):
            R["marks"][no] = None
    lines = code.splitlines()
    # the closed form of a file's code (round 2, R1-3): `variable` only as VARIABLE, followed by a new command; no
    # `#eval` (a program of the project run at elaboration); no macro (round 6: FORBIDDEN); read in both readings,
    # the findings united (round 4)
    found = []
    for reading in (code, icode):
        rlines = reading.splitlines()
        for no, line in enumerate(rlines, 1):
            s = line.strip()
            parts = set(p for w in WORD.findall(line) for p in w.split("."))
            if "variable" in parts:
                ok = VARIABLE.match(s) is not None
                if ok:
                    nxt = next((l.strip() for l in rlines[no:] if l.strip()), None)
                    ok = nxt is None or any(nxt == c or nxt.startswith(c + " ") or c == "@[" and nxt.startswith(c)
                                            for c in COMMANDS)
                if not ok:
                    found.append((no, "a `variable` other than implicit binders of types (`variable {D : Type}`): an "
                                      "instance or a hypothesis there stands in no theorem's line"))
            for m in HASH_COMMAND.finditer(line):
                if m.group(1) not in HASH_COMMANDS:
                    found.append((no, "`#%s`: a command other than %s (`#eval` and its kind run a program of the "
                                      "project at elaboration)" % (m.group(1), ", ".join("`#%s`" % c for c in HASH_COMMANDS))))
        found += attribute_findings(reading)
    for f in found:
        if f not in R["form"]:
            R["form"].append(f)
    spaces = []   # each entry a list of components; a section is []
    for no, line in enumerate(lines, 1):
        s = line.strip()
        m = re.match(r"^import\s+(.+)$", s)
        if m:
            R["imports"] += [(x, no) for x in m.group(1).split()]
            continue
        m = re.match(r"^namespace\s+(\S+)", s)
        if m:
            spaces.append(m.group(1).split("."))
            continue
        m = re.match(r"^(?:noncomputable\s+)?section\b\s*(\S*)", s)
        if m:
            spaces.append([] if not m.group(1) else ["#section"])
            continue
        m = re.match(r"^end\b\s*(\S*)", s)
        if m:
            if spaces:
                spaces.pop()
            continue
        m = DECL.match(line)
        if m:
            name = m.group(3)
            prefix = [p for e in spaces for p in e if p != "#section"]
            full = name[len("_root_."):] if name.startswith("_root_.") else ".".join(prefix + [name])
            R["decls"].append((full, m.group(2), no, "private" in m.group(1).split()))
            R["heads"][full] = m.end(3)
    # each declaration's text runs to the next one; the words of it, in both readings, are what it may refer to
    # (DESIGN 1546, round 1: K12 follows them from a cited name to every model it rests on)
    ilines = icode.splitlines()
    for k, (full, kind, no, _) in enumerate(R["decls"]):
        end = R["decls"][k + 1][2] - 1 if k + 1 < len(R["decls"]) else len(lines)
        words = set(w for line in lines[no - 1:end] + ilines[no - 1:end] for w in WORD.findall(line))
        if kind in ("structure", "class"):
            # a field's name declared in the structure is no reference to a definition of that name
            words -= {m.group(1) for line in lines[no:end] for m in [re.match(r"^\s+([A-Za-z_][\w']*)\s*:", line)] if m}
        R["refs"][full] = words
        # the words of its statement, which proof_check holds against the statement the kernel holds (round 2, R1-3)
        R["heads"][full] = statement_words(lines[:end], no, R["heads"][full])
        # a `-- untied: <why>` mark at the end of its first line (round 2, R1-4)
        mm = UNTIED_END.search(raw[no - 1]) if no <= len(raw) else None
        if mm and not lines[no - 1][mm.start():mm.start() + 2].strip():
            R["untied"][full] = no
    # a tie line, or a `-- untied: <why>` mark, stands directly above the definition it speaks of: between them only
    # other such lines, comments, doc comments, blank lines and attributes
    starts = {no: full for full, _, no, _ in R["decls"]}

    def above(no):
        for j in range(no + 1, len(lines) + 1):
            if j in starts:
                return starts[j]
            if lines[j - 1].strip() and not re.match(r"^\s*@\[[^\]]*\]\s*$", lines[j - 1]):
                return None
        return None
    for proof, key, stamp, no in R["ties"]:
        R["tied"][no] = above(no)
    for no in R["marks"]:
        R["marks"][no] = above(no)
        if R["marks"][no]:
            R["untied"].setdefault(R["marks"][no], no)
    return R


def module_of(rel):
    return rel[:-len(".lean")].replace(os.sep, ".")


def read_project(project):
    """{files: {rel: read_file}, decls: {full name: (rel, kind, line)} of the library's public theorems and
    definitions, modules: [module of the library]}"""
    if not os.path.isfile(os.path.join(project, "lakefile.toml")):
        raise Refused("%s: no lakefile.toml: not the proofs' Lean project" % project)
    files = {}
    for d, dirs, names in os.walk(project):
        dirs[:] = sorted(x for x in dirs if not x.startswith("."))
        for name in sorted(names):
            if name.endswith(".lean"):
                path = os.path.join(d, name)
                rel = os.path.relpath(path, project)
                if rel == "Axioms.lean":
                    continue
                files[rel] = read_file(path, rel)
    decls = {}   # the library's alone: the oracle's program (Oracle.lean) holds no model a proof cites
    for rel, R in files.items():
        if not (rel == LIBRARY + ".lean" or rel.startswith(LIBRARY + os.sep)):
            continue
        for full, kind, no, private in R["decls"]:
            if not private and kind in ("theorem", "def", "abbrev"):
                decls.setdefault(full, (rel, kind, no))
    modules = sorted(module_of(rel) for rel in files if rel == LIBRARY + ".lean" or rel.startswith(LIBRARY + os.sep))
    return {"files": files, "decls": decls, "modules": modules}


def unimported(P):
    """the library's modules its root does not import"""
    root = P["files"].get(LIBRARY + ".lean")
    if root is None:
        return [LIBRARY + ".lean (the library's root is missing)"]
    seen, stack = set(), [LIBRARY]
    while stack:
        m = stack.pop()
        if m in seen:
            continue
        seen.add(m)
        R = P["files"].get(m.replace(".", os.sep) + ".lean")
        if R:
            stack.extend(x for x, _ in R["imports"])
    return [m for m in P["modules"] if m not in seen]


def form_findings(project, P):
    """[(file, line, text)]: what of the project stands outside its closed form (round 1, D1; rounds 2 and 3): a
    forbidden word (a macro in any form among them, round 6), a `variable` other than implicit binders of types,
    a `#` command other than `#check` and `#print`, an attribute outside ATTRIBUTES, a key or value of lakefile.toml
    the tool does not allow, a lakefile.lean, a package in lake-manifest.json, an import of no module of the
    library"""
    out = []
    for rel, R in sorted(P["files"].items()):
        for w, no in R["words"]:
            out.append((rel, no, "`%s`, a word a proof must not hold" % w))
        for no, what in R["form"]:
            out.append((rel, no, what))
        for mod, no in R["imports"]:
            if mod not in P["modules"]:
                out.append((rel, no, "`import %s`: a module outside the library (a program of another module can "
                                     "add what no word of the project shows)" % mod))
    if os.path.exists(os.path.join(project, "lakefile.lean")):
        out.append(("lakefile.lean", 1, "a lakefile in Lean: the project's lakefile is lakefile.toml in its closed form"))
    path = os.path.join(project, "lakefile.toml")
    try:
        with open(path, "rb") as f:
            L = tomllib.load(f)
    except (OSError, tomllib.TOMLDecodeError) as e:
        return out + [("lakefile.toml", 1, "cannot be read: %s" % e)]

    def bad(what):
        out.append(("lakefile.toml", 1, what))
    for k, v in L.items():
        if k not in LAKEFILE_TOP:
            bad("the key `%s` is outside the closed form (%s)" % (k, ", ".join(LAKEFILE_TOP)))
        elif k in ("name", "version") and not isinstance(v, str):
            bad("`%s` is no string" % k)
        elif k == "defaultTargets" and v != [LIBRARY]:
            bad("`defaultTargets` is not [\"%s\"]" % LIBRARY)
        elif k == "leanOptions":
            if not isinstance(v, dict):
                bad("`leanOptions` is no table")
                continue
            for o, x in v.items():
                if o not in LEAN_OPTIONS or x != LEAN_OPTIONS[o]:
                    bad("`leanOptions.%s = %r` is outside the closed form (%s)"
                        % (o, x, ", ".join("%s = false" % y for y in LEAN_OPTIONS)))
        elif k == "lean_lib":
            if not isinstance(v, list) or len(v) != 1 or v[0] != {"name": LIBRARY}:
                bad("`[[lean_lib]]` is not the one library `name = \"%s\"` with no other key" % LIBRARY)
        elif k == "lean_exe":
            for e in (v if isinstance(v, list) else [v]):
                if not isinstance(e, dict) or set(e) - {"name", "root"} or not all(isinstance(x, str) for x in e.values()):
                    bad("a `[[lean_exe]]` with a key other than `name` and `root`: %r" % (e,))
                elif e.get("root", e.get("name", "")).split(".")[0] == LIBRARY:
                    bad("a `[[lean_exe]]` rooted in the library")
    if "name" not in L or "lean_lib" not in L:
        bad("no `name` or no `[[lean_lib]]`")
    man = os.path.join(project, "lake-manifest.json")
    if os.path.exists(man):
        try:
            with open(man) as f:
                packages = json.load(f).get("packages")
        except (OSError, ValueError, AttributeError) as e:
            packages = "unreadable: %s" % e
        if packages != []:
            out.append(("lake-manifest.json", 1, "the manifest names packages (%r): the project names none" % (packages,)))
    return out


REPLAYED = re.compile(r"^proof_lean: leanchecker replayed (\d+) modules \(([^)]*)\): status 0$", re.M)


def replayed(text):
    """the modules the log says leanchecker replayed with status 0, or None"""
    m = REPLAYED.search(text)
    return set(m.group(2).split()) if m else None


READ = re.compile(r"^proof_lean: built by tools/proof_lean\.py, each step confined \(writes into its own directory "
                  r"alone, no process started, the confinement probed in this run\); every file of the project read by "
                  r"the toolchain's own parser before any compile, each kind of its syntax on the closed form's list, "
                  r"so that no code of the project ran in a compile and the declarations below are the ones Lean "
                  r"elaborates from its text: "
                  r"(\d+) files; every fact below read from the "
                  r"declarations the kernel accepted in the reader's own replay of the library's module files, never "
                  r"from a file's lookup table: (\d+) modules of the library replayed from its build over (\d+) of the "
                  r"toolchain's Init from its files \(digest ([0-9a-f]{12}) before the build and after the reader\)$",
                  re.M)


def read_by_reader(text):
    """whether the log says that the reader, not a command of the project, wrote its answers, from modules held to
    their files (round 3), every step confined and the toolchain's digest taken again after the reader (round 4),
    every fact from the declarations the kernel accepted in the reader's own replay of the module files (round 5),
    every file read by the toolchain's parser and held to the closed form before any compile (round 6)"""
    return READ.search(text) is not None


def reader_lines(text):
    """[(kind, name, value)] of the reader's lines, `<kind>\\t<name>[\\t<value>]`: module (the file it was found
    in), missing, init, unknown, axioms, binders, statement, instance (the type and the argument, a tab between)"""
    out = []
    for line in text.splitlines():
        parts = line.split("\t")
        if parts[0] in ("missing", "init", "unknown") and len(parts) == 2:
            out.append((parts[0], parts[1], ""))
        elif parts[0] in ("module", "axioms", "binders", "statement") and len(parts) == 3:
            out.append(tuple(parts))
        elif parts[0] == "instance" and len(parts) == 4:
            out.append((parts[0], parts[1], parts[2] + "\t" + parts[3]))
    return out


def parse_instances(text):
    """{full name: [(the instance's type, the argument)]} of the reader's `instance` lines: an instance argument of a
    statement, at a type of the toolchain's alone, that is not the one the toolchain gives (round 3, R2-2)"""
    out = {}
    for kind, name, value in reader_lines(text):
        if kind == "instance":
            out.setdefault(name, []).append(tuple(value.split("\t", 1)))
    return out


def parse_axioms_log(text):
    """{full name: frozenset of axioms} of the reader's answers (two answers for one name: their union)"""
    out = {}
    for kind, name, value in reader_lines(text):
        if kind == "axioms":
            out[name] = out.get(name, frozenset()) | frozenset(a.strip() for a in value.split(",") if a.strip())
    return out


def parse_statements(text):
    """{full name: (binders [(kind, name, class)], statement)} of the reader's answers; a binder line it cannot read
    gives the binder (`?`, the text, `?`), which no statement shows"""
    binders, statements = {}, {}
    for kind, name, value in reader_lines(text):
        if kind == "binders":
            got = []
            for b in [x for x in value.split("; ") if x]:
                p = b.split(" ")
                got.append(tuple(p) if len(p) == 3 else ("?", b, "?"))
            binders[name] = got
        elif kind == "statement":
            statements[name] = value
    return {n: (binders.get(n, [("?", "no binders line", "?")]), s) for n, s in statements.items()}


# The reader of the axioms and statements (round 2, R1-1, R1-3; round 3, R2-1, R2-2; round 5, R4-1): elaborated by
# the toolchain's `lean --run` with `import Lean` alone, so no command, macro or notation of the project takes part in
# its elaboration, and it runs no code of the project. Its search path is the toolchain's lib alone: it imports the
# toolchain's modules the library imports (Init and its modules only), and prints each with the file it was found in,
# which the tool holds to its place. The library's modules it never imports: it reads each module's file as data, in
# the order the tool gives, and hands the declarations of the file's constant array to the kernel
# (Kernel.Environment.replay), over the toolchain's environment and the modules replayed before it; a file whose
# names differ from its constants, whose imports are not the toolchain's Init or a module of the library before it,
# or a declaration the kernel refuses ends the reader with a `refused` line. Every fact it prints comes from that
# environment of the kernel's declarations (Environment.ofKernelEnv: the constants alone, no table or extension of a
# file of the library): the file's lookup table, its extensions' entries (but for the names of the init attributes,
# read as data) and its other parts are never read. It reads each name's constant there and prints the statement
# by its own printer over the kernel's term (Lean's pretty printer would run the project's unexpanders): an
# application is printed with every argument (`@f.{u} a b`), but for an infix operator of a fixed table, `Not` and a
# numeral, whose implicit arguments are one base type and whose instances are each the one the toolchain itself
# gives for its class (synthesized in an environment of the toolchain's modules alone); an instance argument whose
# type is the toolchain's alone and that is not that one is printed and noted on an `instance` line. A binder that
# shadows another or a constant is printed with a mark, so two terms never print as one.
READER = r'''-- Generated by tools/proof_lean.py at each run (DESIGN 1546, rounds 2, 3 and 5), never committed: the
-- reader of the library's axioms, binders and statements. It imports Lean alone; it elaborates no command of the
-- project and runs none of its code; it replays the library's module files in the kernel and reads its facts from
-- that replay.
import Lean
open Lean Meta

namespace ProofLeanReader

def esc (s : String) : String :=
  s.foldl (fun acc c => acc ++ (if c == '\n' then "\\n" else if c == '\t' then "\\t" else c.toString)) ""

def nameText (n : Name) : String :=
  n.eraseMacroScopes.toString ++ (if n.hasMacroScopes then "✝" else "")

def opening : BinderInfo → String
  | .implicit => "{" | .strictImplicit => "⦃" | .instImplicit => "[" | _ => "("

def closing : BinderInfo → String
  | .implicit => "}" | .strictImplicit => "⦄" | .instImplicit => "]" | _ => ")"

partial def levelText : Level → String
  | .zero => "0"
  | .succ l => match (Level.succ l).toNat with
    | some k => toString k
    | none => s!"({levelText l}+1)"
  | .max a b => s!"(max {levelText a} {levelText b})"
  | .imax a b => s!"(imax {levelText a} {levelText b})"
  | .param n => n.toString
  | .mvar _ => "?"

def levelsText (ls : List Level) : String :=
  if ls.isEmpty then "" else ".{" ++ ", ".intercalate (ls.map levelText) ++ "}"

def sortText (u : Level) : String :=
  match u.toNat with
  | some 0 => "Prop"
  | some 1 => "Type"
  | some k => s!"Type {k - 1}"
  | none => s!"Sort {levelText u}"

def infixOf (n : Name) : Option String :=
  if n == ``HAdd.hAdd then some "+" else if n == ``HSub.hSub then some "-"
  else if n == ``HMul.hMul then some "*" else if n == ``HDiv.hDiv then some "/"
  else if n == ``HMod.hMod then some "%" else if n == ``HPow.hPow then some "^"
  else if n == ``HAppend.hAppend then some "++" else if n == ``Eq then some "="
  else if n == ``Ne then some "≠" else if n == ``LT.lt then some "<"
  else if n == ``LE.le then some "≤" else if n == ``GT.gt then some ">"
  else if n == ``GE.ge then some "≥" else if n == ``And then some "∧"
  else if n == ``Or then some "∨" else if n == ``Iff then some "↔" else none

-- the types an infix operator or a numeral may leave out: constants of the toolchain no two of which are the same
-- type to the kernel
def baseTypes : List Name :=
  [``Nat, ``Int, ``String, ``Char, ``Bool, ``UInt8, ``UInt16, ``UInt32, ``UInt64, ``USize]

structure Ctx where
  env : Environment
  env0 : Environment
  library : Name
  cache : IO.Ref (List (Expr × Option Expr))
  odd : IO.Ref (Array (String × String))

-- a constant the toolchain's modules do not hold: one the reader replayed from the library, or none
def inLibrary (c : Ctx) (n : Name) : Bool :=
  !c.env0.contains n

def toolchainOnly (c : Ctx) (e : Expr) : Bool :=
  e.getUsedConstants.all (fun n => !inLibrary c n)

-- the instance the toolchain gives for a closed type of its own constants, synthesized among its modules alone
def canonical (c : Ctx) (ty : Expr) : IO (Option Expr) := do
  match (← c.cache.get).find? (fun p => p.1 == ty) with
  | some p => return p.2
  | none =>
    let r ← try
        let (r, _, _) ← (do
            match ← synthInstance? ty with
            | some x => return some (← instantiateMVars x)
            | none => return none : MetaM (Option Expr)).toIO { fileName := "", fileMap := default } { env := c.env0 }
        pure r
      catch _ => pure none
    c.cache.modify ((ty, r) :: ·)
    return r

-- each argument's binder kind and, where it is closed, its binder's type
def slots : Expr → List Expr → List (BinderInfo × Option Expr)
  | _, [] => []
  | .forallE _ t b bi, a :: as => (bi, if t.hasLooseBVars then none else some t) :: slots (b.instantiate1 a) as
  | .mdata _ e, as => slots e as
  | _, as => as.map (fun _ => (BinderInfo.default, none))

def fresh (c : Ctx) (ctx : List String) (n : Name) : String :=
  let s := nameText n
  if ctx.contains s || c.env.contains n then s ++ "⁺" ++ toString ctx.length else s

mutual
partial def pr (c : Ctx) (ctx : List String) (e : Expr) : IO String := do
  match e with
  | .bvar i => return ctx.getD i s!"#{i}"
  | .sort u => return sortText u
  | .const n ls => return n.toString ++ levelsText ls
  | .lit (.natVal k) => return toString k
  | .lit (.strVal s) => return s.quote
  | .mdata _ b => pr c ctx b
  | .proj s i b => return s!"({← pr c ctx b}).{s}.{i}"
  | .letE n t v b _ =>
    let nm := fresh c ctx n
    return s!"(let {nm} : {← pr c ctx t} := {← pr c ctx v}; {← pr c (nm :: ctx) b})"
  | .lam n t b bi =>
    let nm := fresh c ctx n
    return s!"(fun {opening bi}{nm} : {← pr c ctx t}{closing bi} => {← pr c (nm :: ctx) b})"
  | .forallE n t b bi =>
    let nm := fresh c ctx n
    if bi == .default && !b.hasLooseBVar 0 then return s!"({← pr c ctx t} → {← pr c (nm :: ctx) b})"
    else return s!"(∀ {opening bi}{nm} : {← pr c ctx t}{closing bi}, {← pr c (nm :: ctx) b})"
  | .app .. => prApp c ctx e
  | _ => return "?"

partial def prApp (c : Ctx) (ctx : List String) (e : Expr) : IO String := do
  let f := e.getAppFn
  let args := e.getAppArgs.toList
  let mut shown : Array String := #[]
  for a in args do
    shown := shown.push (← pr c ctx a)
  match f with
  | .const n ls =>
    let sl := match c.env.find? n with
      | some ci => slots (ci.instantiateTypeLevelParams ls) args
      | none => args.map (fun _ => (BinderInfo.default, none))
    let pairs := args.zip sl
    -- every instance argument at a closed type of the toolchain's alone is the toolchain's own, or noted
    let mut canon := true
    for (a, bi, t?) in pairs do
      if bi == .instImplicit then
        match t? with
        | some t =>
          if toolchainOnly c t then
            if (← canonical c t) != some a then
              canon := false
              c.odd.modify (·.push ((← pr c [] t), (← pr c ctx a)))
          else canon := false
        | none => canon := false
    let types := pairs.filter (fun p => p.2.1 != .default && p.2.1 != .instImplicit) |>.map (·.1)
    let base := match types.head? with
      | some (.const m []) => if baseTypes.contains m && types.all (· == Expr.const m []) then some m else none
      | _ => none
    let explicit := (shown.toList.zip pairs).filter (fun p => p.2.2.1 == .default) |>.map (·.1)
    let hidden := pairs.any (fun p => p.2.1 != .default)
    let full := "(@" ++ n.toString ++ levelsText ls ++ " " ++ " ".intercalate shown.toList ++ ")"
    if n == ``OfNat.ofNat && canon then
      match base, args with
      | some t, [_, .lit (.natVal k), _] => return s!"({k} : {t})"
      | _, _ => return full
    else if let some op := infixOf n then
      if !hidden && args.length == 2 then return s!"({shown.getD 0 ""} {op} {shown.getD 1 ""})"
      else if canon && base.isSome && explicit.length == 2 then
        return s!"({explicit.getD 0 ""} {op} {explicit.getD 1 ""})"
      else return full
    else if n == ``Not && args.length == 1 then return s!"¬{shown.getD 0 ""}"
    else if hidden then return full
    else return "(" ++ n.toString ++ levelsText ls ++ " " ++ " ".intercalate shown.toList ++ ")"
  | _ => return "(" ++ " ".intercalate ((← pr c ctx f) :: shown.toList) ++ ")"
end

-- the constants the given ones reach through their types and values that the environment does not hold (a name a
-- module built over another file of the toolchain's name refers to): collectAxioms passes over them
def unknownFrom (env : Environment) (start : Array Name) : Array Name := Id.run do
  let mut seen : NameSet := {}
  let mut todo := start
  let mut out := #[]
  while !todo.isEmpty do
    let n := todo.back!
    todo := todo.pop
    if seen.contains n then continue
    seen := seen.insert n
    match env.find? n with
    | none => out := out.push n
    | some ci =>
      todo := todo ++ ci.type.getUsedConstants
      match ci.value? (allowOpaque := true) with
      | some v => todo := todo ++ v.getUsedConstants
      | none => pure ()
  return out

def binderKind : BinderInfo → String
  | .implicit => "implicit"
  | .strictImplicit => "strict"
  | .instImplicit => "inst"
  | _ => "default"

def binderClass (bi : BinderInfo) (t : Expr) : String :=
  if bi == .instImplicit then (t.getAppFn.constName?.map toString).getD "?" else "-"

def binders : Expr → List String
  | .forallE n t b bi => s!"{binderKind bi} {nameText n} {binderClass bi t}" :: binders b
  | .mdata _ b => binders b
  | _ => []

end ProofLeanReader

-- unsafe: enableInitializersExecution is, which loading the toolchain's instances needs
open ProofLeanReader in
unsafe def main (args : List String) : IO UInt32 := do
  let tclib := args.headD ""
  let lib := args.getD 1 ""
  let mods := ((args.getD 2 "").splitOn ",").filter (· != "") |>.map String.toName
  let names := args.drop 3
  if tclib.isEmpty || lib.isEmpty || mods.isEmpty then
    IO.eprintln "usage: lean --run Axioms.lean <the toolchain's lib/lean> <the library's olean directory> <its modules, in import order, a comma between> <name>..."
    return 2
  -- the toolchain's lib alone: no module is looked up in the library's build
  searchPathRef.set [⟨tclib⟩]
  -- each module file of the library read once, as data, in import order: its names its constants', its imports the
  -- toolchain's Init or a module of the library before it
  let mut files : Array (Name × System.FilePath × ModuleData) := #[]
  let mut tcImports : Array Import := #[{ module := `Init }]
  let mut before : NameSet := {}
  for m in mods do
    let path := modToFilePath ⟨lib⟩ m "olean"
    let (d, _) ← readModuleData path
    if d.constNames != d.constants.map (·.name) then
      IO.println s!"refused\t{esc m.toString}: the names of its file differ from the names of its constants"
      return 1
    for i in d.imports do
      if mods.contains i.module then
        if !before.contains i.module then
          IO.println s!"refused\t{esc m.toString}: its file imports {esc i.module.toString}, a module of the library not replayed before it"
          return 1
      else if i.module == `Init || (`Init).isPrefixOf i.module then
        tcImports := tcImports.push { module := i.module }
      else
        IO.println s!"refused\t{esc m.toString}: its file imports {esc i.module.toString}, neither the toolchain's Init nor a module of the library"
        return 1
    before := before.insert m
    files := files.push (m, path, d)
  -- the toolchain's modules alone, their extensions loaded (the instances): only the toolchain's initializers run
  enableInitializersExecution
  let env0 ← importModules tcImports {} 0 #[] false true
  for m in env0.header.moduleNames do
    IO.println s!"module\t{esc m.toString}\t{esc (← findOLean m).toString}"
  -- the library's declarations, module by module, through the kernel: the constant array of each file, nothing else
  let mut kenv := env0.toKernelEnv
  for (m, path, d) in files do
    let mut consts : Std.HashMap Name ConstantInfo := {}
    for ci in d.constants do
      if consts.contains ci.name then
        IO.println s!"refused\t{esc m.toString}: its file holds {esc ci.name.toString} twice"
        return 1
      consts := consts.insert ci.name ci
    try
      kenv ← kenv.replay consts
    catch e =>
      IO.println s!"refused\t{esc m.toString}: the kernel refused a declaration of its file: {esc (toString e)}"
      return 1
    IO.println s!"module\t{esc m.toString}\t{esc path.toString}"
    -- a declaration of the library that runs at an import (an `init` attribute in any form), read from the names of
    -- the file's entries alone
    for (ext, es) in d.entries do
      if (ext == ``regularInitAttr || ext == ``builtinInitAttr) && es.size > 0 then
        IO.println s!"init\t{esc m.toString}"
  -- every fact below from the kernel's declarations: the toolchain's and the library's replayed ones, no table or
  -- extension of a file of the library
  let env := Environment.ofKernelEnv kenv
  for n in unknownFrom env (names.toArray.map String.toName |>.filter env.contains) do
    IO.println s!"unknown\t{esc n.toString}"
  let c : Ctx := { env := env, env0 := env0, library := `%(library)s, cache := ← IO.mkRef [], odd := ← IO.mkRef #[] }
  let mut missing := 0
  for a in names do
    let n := a.toName
    match env.find? n with
    | none =>
      IO.println s!"missing\t{esc a}"
      missing := missing + 1
    | some ci =>
      let (axs, _) ← (collectAxioms n : CoreM (Array Name)).toIO { fileName := "", fileMap := default } { env := env }
      IO.println s!"axioms\t{esc a}\t{esc (",".intercalate (axs.toList.map toString))}"
      IO.println s!"binders\t{esc a}\t{esc ("; ".intercalate (binders ci.type))}"
      c.odd.set #[]
      let text ← pr c [] ci.type
      IO.println s!"statement\t{esc a}\t{esc text}"
      for (t, x) in ← c.odd.get do
        IO.println s!"instance\t{esc a}\t{esc t}\t{esc x}"
  return if missing == 0 then 0 else 1
'''


# ----------------------------------------------------------------------------- the closed form read by Lean's parser
#
# Round 6 (R5-1). The kernel checks that the declarations of a module file agree with each other; it does not check
# that they are the declarations of the file's text. A compile in which the project's code runs (an `#eval`, an
# initializer) may write its own module's file from any text it likes, and every later step then checks that
# file's declarations faithfully. So the link from a model's text to the declaration the log speaks of holds only
# while no code of the project runs in a compile: the closed form. Every earlier round decided it by a reading of
# the tool's own, and each time a text was found that the reading and Lean took differently. Here it is decided by
# the toolchain's own parser: PARSER, a program of the tool that imports Lean alone, run confined before any
# compile, reads each file of the project as data and parses it with Lean's parser (Lean.Parser.parseHeader and
# parseCommand) over the environment of the toolchain's Init, the one a compile of a file of the project parses in
# (the library adds no syntax: every command that could, a macro, a syntax, a notation, is outside the list and
# refused in every file). It elaborates nothing. It prints, per file: every kind of syntax node of the parse
# (commands, terms, tactics, attributes) with the line it first stands on, every word (each component of an
# identifier, each keyword), the name of every simple attribute, the form of every `variable`, the imports, every
# declaration's full name and line, every namespace an `open` or a `namespace` could activate syntax of, the
# parser's errors and places it could not read, and where its last command ended against the file's end. The tool
# holds that to the closed form (parsed_form). A reading by the parser a compile uses cannot disagree with the
# compile's about where a string, a comment or a command ends.
#
# What can still move the parse between this program and a compile: a token or a parser the file or an imported
# module adds (refused: no kind that declares syntax is on the list, so neither a file nor the library adds one),
# a scoped syntax of the toolchain an `open` or a `namespace` activates (the parser's tables hold scoped syntax
# for some namespaces of Init: `Int`, `List`, `Array`, `String.Internal`, ...; an `open` or `namespace` any of
# whose possible namespaces holds such syntax is refused, the scopes followed as Lean keeps them: one a part of a
# `namespace` or `section` name, closed a part by `end`, each `open` looked up under every prefix and every
# namespace opened before it; round 7), and an option (no `set_option` is on the list; the lakefile's two
# options are passed as the compiles get them).
#
# The kinds a file may hold: the ones the money proof's models, theorems and the oracle's program use, each read
# for whether it runs code of the project at elaboration or changes how a later text is read (none does: the
# declarations, `namespace`, `end`, `open` of a namespace, `variable`, `#check`, `#print`, the attribute `simp` and
# the simple attributes of ATTRIBUTES, the terms, the tactics that rewrite, split, decide by the kernel's or the
# elaborator's reduction and close by linear arithmetic). Everything else is refused, `#eval` first: a new kind a
# model needs is added here, read so, in the change that needs it.
PARSE_KINDS = frozenset((
    "Lean.Parser.Module.header", "Lean.Parser.Module.import",
    "Lean.Parser.Command.abbrev", "Lean.Parser.Command.check", "Lean.Parser.Command.commentBody",
    "Lean.Parser.Command.ctor", "Lean.Parser.Command.declId", "Lean.Parser.Command.declModifiers",
    "Lean.Parser.Command.declSig", "Lean.Parser.Command.declValEqns", "Lean.Parser.Command.declValSimple",
    "Lean.Parser.Command.declaration", "Lean.Parser.Command.definition", "Lean.Parser.Command.derivingClass",
    "Lean.Parser.Command.docComment", "Lean.Parser.Command.end", "Lean.Parser.Command.eoi",
    "Lean.Parser.Command.inductive", "Lean.Parser.Command.moduleDoc", "Lean.Parser.Command.namespace",
    "Lean.Parser.Command.open", "Lean.Parser.Command.openSimple", "Lean.Parser.Command.optDeclSig",
    "Lean.Parser.Command.optDeriving", "Lean.Parser.Command.print", "Lean.Parser.Command.structFields",
    "Lean.Parser.Command.structSimpleBinder", "Lean.Parser.Command.structure", "Lean.Parser.Command.structureTk",
    "Lean.Parser.Command.theorem", "Lean.Parser.Command.variable",
    "Lean.Parser.Attr.simp", "Lean.Parser.Attr.simple",
    "Lean.Parser.Term.anonymousCtor", "Lean.Parser.Term.app", "Lean.Parser.Term.arrow",
    "Lean.Parser.Term.attrInstance", "Lean.Parser.Term.attrKind", "Lean.Parser.Term.attributes",
    "Lean.Parser.Term.basicFun", "Lean.Parser.Term.byTactic", "Lean.Parser.Term.byTactic'", "Lean.Parser.Term.cdot",
    "Lean.Parser.Term.depArrow", "Lean.Parser.Term.do", "Lean.Parser.Term.doExpr", "Lean.Parser.Term.doIdDecl",
    "Lean.Parser.Term.doIf", "Lean.Parser.Term.doIfProp", "Lean.Parser.Term.doLet", "Lean.Parser.Term.doLetArrow",
    "Lean.Parser.Term.doReturn", "Lean.Parser.Term.doSeqIndent", "Lean.Parser.Term.doSeqItem",
    "Lean.Parser.Term.dotIdent", "Lean.Parser.Term.explicitBinder", "Lean.Parser.Term.forall",
    "Lean.Parser.Term.fromTerm", "Lean.Parser.Term.fun", "Lean.Parser.Term.have", "Lean.Parser.Term.hole",
    "Lean.Parser.Term.hygienicLParen", "Lean.Parser.Term.implicitBinder", "Lean.Parser.Term.instBinder",
    "Lean.Parser.Term.let", "Lean.Parser.Term.letConfig", "Lean.Parser.Term.letDecl", "Lean.Parser.Term.letEqnsDecl",
    "Lean.Parser.Term.letId", "Lean.Parser.Term.letIdDecl", "Lean.Parser.Term.letPatDecl",
    "Lean.Parser.Term.letRecDecl", "Lean.Parser.Term.letRecDecls", "Lean.Parser.Term.letrec",
    "Lean.Parser.Term.match", "Lean.Parser.Term.matchAlt", "Lean.Parser.Term.matchAlts",
    "Lean.Parser.Term.matchAltsWhereDecls", "Lean.Parser.Term.matchDiscr", "Lean.Parser.Term.nestedAction",
    "Lean.Parser.Term.optEllipsis", "Lean.Parser.Term.paren", "Lean.Parser.Term.proj", "Lean.Parser.Term.prop",
    "Lean.Parser.Term.show", "Lean.Parser.Term.structInst", "Lean.Parser.Term.structInstField",
    "Lean.Parser.Term.structInstFieldDef", "Lean.Parser.Term.structInstFields", "Lean.Parser.Term.structInstLVal",
    "Lean.Parser.Term.syntheticHole", "Lean.Parser.Term.tuple", "Lean.Parser.Term.type",
    "Lean.Parser.Term.typeAscription", "Lean.Parser.Term.typeSpec",
    "Lean.Parser.Termination.decreasingBy", "Lean.Parser.Termination.suffix", "Lean.Parser.Termination.terminationBy",
    "Lean.Parser.Tactic.allGoals", "Lean.Parser.Tactic.apply", "Lean.Parser.Tactic.cases",
    "Lean.Parser.Tactic.constructor", "Lean.Parser.Tactic.contradiction", "Lean.Parser.Tactic.decide",
    "Lean.Parser.Tactic.elimTarget", "Lean.Parser.Tactic.exact", "Lean.Parser.Tactic.first",
    "Lean.Parser.Tactic.induction", "Lean.Parser.Tactic.inductionAlt", "Lean.Parser.Tactic.inductionAltLHS",
    "Lean.Parser.Tactic.inductionAlts", "Lean.Parser.Tactic.intro", "Lean.Parser.Tactic.location",
    "Lean.Parser.Tactic.locationHyp", "Lean.Parser.Tactic.locationType", "Lean.Parser.Tactic.locationWildcard",
    "Lean.Parser.Tactic.obtain", "Lean.Parser.Tactic.omega", "Lean.Parser.Tactic.optConfig",
    "Lean.Parser.Tactic.paren", "Lean.Parser.Tactic.rcases", "Lean.Parser.Tactic.rcasesPatLo",
    "Lean.Parser.Tactic.rcasesPatMed", "Lean.Parser.Tactic.refine", "Lean.Parser.Tactic.repeat'",
    "Lean.Parser.Tactic.rintro", "Lean.Parser.Tactic.rwRule", "Lean.Parser.Tactic.rwRuleSeq",
    "Lean.Parser.Tactic.rwSeq", "Lean.Parser.Tactic.simp", "Lean.Parser.Tactic.simpArgs",
    "Lean.Parser.Tactic.simpLemma", "Lean.Parser.Tactic.simpPre", "Lean.Parser.Tactic.simpa",
    "Lean.Parser.Tactic.simpaArgsRest", "Lean.Parser.Tactic.split", "Lean.Parser.Tactic.subst",
    "Lean.Parser.Tactic.tacticHave__", "Lean.Parser.Tactic.tacticRfl", "Lean.Parser.Tactic.tacticSeq",
    "Lean.Parser.Tactic.tacticSeq1Indented", "Lean.Parser.Tactic.tacticTry_", "Lean.Parser.Tactic.unfold",
    "Lean.Parser.Tactic.«tacticNext_=>_»", "Lean.Parser.Tactic.«tactic_<;>_»",
    "Lean.Parser.Tactic.rcasesPat.one", "Lean.Parser.Tactic.rcasesPat.tuple",
    "Lean.Parser.Tactic.rintroPat.one",
    "Lean.binderIdent", "Lean.cdot", "Lean.cdotTk", "Lean.«binderPred∈_»", "Lean.«term∀__,_»",
    "char", "fieldIdx", "group", "hygieneInfo", "interpolatedStrKind", "interpolatedStrLitKind", "null", "num",
    "patternIgnore", "str", "term!_", "termDepIfThenElse", "termIfThenElse", "termS!_", "token.«⊢»",
    "«tacticBy_cases_:_»", "«term-_»", "«term[_]»", "«term_!=_»", "«term_%_»", "«term_&&_»", "«term_*_»",
    "«term_++_»", "«term_+_»", "«term_-_»", "«term_/_»", "«term_::_»", "«term_<_»", "«term_=_»", "«term_>_»",
    "«term_^_»", "«term__[_]'_»", "«term__[_]»", "«term_||_»", "«term_×_»", "«term_↔_»", "«term_∈_»", "«term_∉_»",
    "«term_∧_»", "«term_∨_»", "«term_≠_»", "«term_≤_»", "«term_≥_»", "«term{_:_//_}»", "«term¬_»",))


def parsed_form(text, P):
    """[(file, line, what)] of the closed form's findings from the toolchain's parser's reading of the project's files
    (PARSER's output, `<kind>\\t<file>\\t...`): a file it did not read, or not to its end; an error of the parser or
    a place it could not read; a kind of syntax outside PARSE_KINDS; a word of FORBIDDEN; a simple attribute outside
    ATTRIBUTES or with arguments; a `variable` other than implicit binders of `Type`; an `open` or `namespace` that
    may activate a scoped syntax of the toolchain (the scopes followed as Lean keeps them, round 7); an `end` that
    does not close the innermost scopes; an import of no module of the library; a declaration this
    reading and the tool's (read_file) do not both see, at the same line; a line of no form it knows"""
    out = []
    files, ended, decls, count = set(), {}, {}, None
    for line in text.splitlines():
        p = line.split("\t")
        k = p[0]
        if k == "file" and len(p) == 2:
            files.add(p[1])
        elif k == "end" and len(p) == 5:
            ended[p[1]] = (p[2], p[3], p[4])
        elif k == "parsed" and len(p) == 2 and p[1].isdigit():
            count = int(p[1])
        elif k == "error" and len(p) == 4:
            out.append((p[1], int(p[2]), "the toolchain's parser refuses it: %s" % p[3]))
        elif k == "missing" and len(p) == 3:
            out.append((p[1], int(p[2]), "a place the toolchain's parser could not read"))
        elif k == "kind" and len(p) == 4:
            if p[3] not in PARSE_KINDS:
                out.append((p[1], int(p[2]), "`%s`, a kind of command, term, tactic or attribute outside the closed "
                                            "form's list (as the toolchain's parser reads the file)" % p[3]))
        elif k == "word" and len(p) == 4:
            if p[3] in FORBIDDEN:
                out.append((p[1], int(p[2]), "`%s`, a word a proof must not hold (as the toolchain's parser reads the "
                                            "file)" % p[3]))
        elif k == "attr" and len(p) == 5:
            if p[3] not in ATTRIBUTES or p[4] != "0":
                out.append((p[1], int(p[2]), "the attribute `%s`%s: only %s, with no argument, are allowed (as the "
                                            "toolchain's parser reads the file)"
                            % (p[3], " with arguments" if p[4] != "0" else "", ", ".join("`%s`" % a for a in ATTRIBUTES))))
        elif k == "variable" and len(p) == 4:
            if p[3] != "ok":
                out.append((p[1], int(p[2]), "a `variable` other than implicit binders of `Type` (as the toolchain's "
                                            "parser reads the file)"))
        elif k == "scoped" and len(p) == 4:
            out.append((p[1], int(p[2]), "an `open` or `namespace` that may activate the syntax the toolchain scopes "
                                        "to `%s`, which would change how the rest of the file is read" % p[3]))
        elif k == "unpaired" and len(p) == 3:
            out.append((p[1], int(p[2]), "an `end` that does not close the innermost scopes as Lean pairs them (one a "
                                        "part of a `namespace` or `section` name): the reading cannot follow what an "
                                        "`open` resolves to after it"))
        elif k == "import" and len(p) == 4:
            if p[3] not in P["modules"]:
                out.append((p[1], int(p[2]), "`import %s`: a module outside the library (as the toolchain's parser "
                                            "reads the file)" % p[3]))
        elif k == "decl" and len(p) == 4 and p[2].isdigit():
            decls.setdefault(p[1], set()).add((p[3], int(p[2])))
        else:
            out.append(("(the parser's output)", 0, "a line of no form the tool reads: %r" % line[:200]))
    for rel, R in sorted(P["files"].items()):
        if rel not in files:
            out.append((rel, 0, "a file the toolchain's parser did not read"))
            continue
        e = ended.get(rel)
        if e is None or e[0] != "Lean.Parser.Command.eoi" or e[1] != e[2]:
            out.append((rel, 0, "the toolchain's parser did not read the file to its end (%s)"
                        % ("no end" if e is None else "it stopped at %s of %s bytes, by `%s`" % (e[1], e[2], e[0]))))
        lean = decls.get(rel, set())
        mine = set((full, no) for full, _, no, _ in R["decls"])
        for full, no in sorted(lean - mine, key=lambda x: x[1]):
            out.append((rel, no, "the declaration `%s`, which the toolchain's parser reads here and the tool's reading "
                                 "does not" % full))
        for full, no in sorted(mine - lean, key=lambda x: x[1]):
            out.append((rel, no, "the declaration `%s`, which the tool's reading finds here and the toolchain's parser "
                                 "does not" % full))
    for rel in sorted(files - set(P["files"])):
        out.append((rel, 0, "a file the toolchain's parser read that the project does not hold"))
    if count is None or count != len(files):
        out.append(("(the parser's output)", 0, "no last line counting the files it read (%s): the output is not "
                    "whole" % count))
    return out


# The reading of the project's files by the toolchain's parser (round 6, above): elaborated by `lean --run` with
# `import Lean` alone, so nothing of the project takes part in its elaboration; it reads each file as data, parses
# it, and elaborates no command of it.
PARSER = r'''-- Generated by tools/proof_lean.py at each run (DESIGN 1546, round 6), never committed: the reading of the
-- project's files by the toolchain's own parser. It imports Lean alone; it reads each file as data, parses it over
-- the environment of the toolchain's Init and elaborates nothing of it.
import Lean
open Lean Parser

namespace ProofLeanParse

def esc (s : String) : String :=
  s.foldl (fun acc c => acc ++ (if c == '\n' then "\\n" else if c == '\t' then "\\t" else c.toString)) ""

structure Seen where
  kinds : Std.HashMap Name Nat := {}
  words : Std.HashMap String Nat := {}
  lines : Array String := #[]

-- a keyword that is a word (letters, digits, `_`, `'`, `!`, `?`, a letter among them)
def wordLike (s : String) : Bool :=
  s.any Char.isAlpha && s.all (fun c => c.isAlphanum || c == '_' || c == '\'' || c == '!' || c == '?')

def comps : Name → List String
  | .str p s => s :: comps p
  | .num p _ => comps p
  | .anonymous => []

def lineOf (fm : FileMap) (line : Nat) (stx : Syntax) : Nat :=
  match stx.getPos? (canonicalOnly := false) with
  | some p => (fm.toPosition p).line
  | none => line

partial def kindsAtoms (stx : Syntax) : List Name × List String :=
  match stx with
  | .node _ k args => args.foldl (fun (ks, as) a => let (k2, a2) := kindsAtoms a; (ks ++ k2, as ++ a2)) ([k], [])
  | .atom _ v => ([], [v])
  | _ => ([], [])

-- a binder of `variable`: implicit, of the type `Type` alone
def typeBinder (b : Syntax) : Bool :=
  let (ks, as) := kindsAtoms b
  b.getKind == ``Lean.Parser.Term.implicitBinder
    && ks.all (fun k => [``Lean.Parser.Term.implicitBinder, nullKind, ``Lean.Parser.Term.type, ``Lean.binderIdent].contains k)
    && as.all (fun a => ["{", "}", ":", "Type"].contains a) && as.contains "Type"

partial def walk (rel : String) (fm : FileMap) (line : Nat) (stx : Syntax) : StateM Seen Unit := do
  let line := lineOf fm line stx
  match stx with
  | .node _ k args =>
    modify fun s => if s.kinds.contains k then s else { s with kinds := s.kinds.insert k line }
    if k == ``Lean.Parser.Attr.simple then
      let more := args.size > 1 && !(args[1]!.getArgs.isEmpty)
      let n := if args.size > 0 then args[0]!.getId.toString false else "?"
      modify fun s => { s with lines := s.lines.push s!"attr\t{esc rel}\t{line}\t{esc n}\t{if more then 1 else 0}" }
    if k == ``Lean.Parser.Command.variable then
      -- its binders, the last of its parts (its modifiers and the keyword before them)
      let bs := if args.isEmpty then #[] else args[args.size - 1]!.getArgs
      let ok := !bs.isEmpty && bs.all typeBinder
      modify fun s => { s with lines := s.lines.push s!"variable\t{esc rel}\t{line}\t{if ok then "ok" else "refused"}" }
    for a in args do walk rel fm line a
  | .atom _ v =>
    if wordLike v then
      modify fun s => if s.words.contains v then s else { s with words := s.words.insert v line }
  | .ident _ _ n _ =>
    for c in comps n do
      modify fun s => if s.words.contains c then s else { s with words := s.words.insert c line }
  | .missing => modify fun s => { s with lines := s.lines.push s!"missing\t{esc rel}\t{line}" }

partial def declId? (stx : Syntax) : Option Syntax :=
  if stx.getKind == ``Lean.Parser.Command.declId then some stx
  else stx.getArgs.findSome? declId?

def identsOf (stx : Syntax) : Array Name :=
  (stx.getArgs.toList.flatMap (fun a => if a.isIdent then [a.getId]
    else (a.getArgs.toList.filter Syntax.isIdent).map Syntax.getId)).toArray

def prefixes : Name → List Name
  | .anonymous => [.anonymous]
  | .str p s => .str p s :: prefixes p
  | .num p k => .num p k :: prefixes p

def rooted (ns x : Name) : Name :=
  if x.getRoot == `_root_ then x.replacePrefix `_root_ .anonymous else ns ++ x

-- the parts of a name, outermost first
def parts (n : Name) : List String :=
  (n.components.map (fun c => c.toString false))

-- A scope as Lean keeps one (round 7, R6-1, learned by running the toolchain): `namespace A.B` and `section A.B`
-- open one scope a part, `end X.Y` closes one a part (across commands: `namespace A`, `namespace C`, `end A.C`),
-- `end` with no name an anonymous section; a scope keeps the namespace and the namespaces opened in it, and an
-- `open` lasts to the end of the scope it stands in.
structure Scope where
  header : String
  ns : Name
  opens : List Name

end ProofLeanParse

-- unsafe: enableInitializersExecution is, which loading the toolchain's parsers needs
open ProofLeanParse in
unsafe def main (args : List String) : IO UInt32 := do
  let tclib := args.headD ""
  let src := args.getD 1 ""
  let rels := args.drop 2
  if tclib.isEmpty || src.isEmpty then
    IO.eprintln "usage: lean --run Parse.lean <the toolchain's lib/lean> <the project's sources> <file>..."
    return 2
  -- the toolchain's lib alone, its Init alone: the environment a compile of a file of the project parses in
  searchPathRef.set [⟨tclib⟩]
  enableInitializersExecution
  let env ← importModules #[{ module := `Init }] {} 0 #[] false true
  let scopedMap := (parserExtension.ext.getState env).scopedEntries.map
  let hasScoped (n : Name) : Bool := (scopedMap.find? n).isSome
  let opts : Options := (Options.empty.setBool `autoImplicit false).setBool `relaxedAutoImplicit false
  for rel in rels do
    let text ← IO.FS.readFile (System.FilePath.mk src / rel)
    let ictx := mkInputContext text rel
    let fm := ictx.fileMap
    IO.println s!"file\t{esc rel}"
    let (hdr, st0, msgs0) ← parseHeader ictx
    let mut seen : Seen := ((walk rel fm 1 hdr).run {}).2
    for imp in hdr.raw.getArgs.toList.flatMap (fun a => a.getArgs.toList) do
      if imp.getKind == ``Lean.Parser.Module.import then
        let m := match imp.getArgs.find? Syntax.isIdent with
          | some i => i.getId.toString false
          | none => "?"
        IO.println s!"import\t{esc rel}\t{lineOf fm 1 imp}\t{esc m}"
    let mut st := st0
    let mut msgs := msgs0
    -- innermost first; the last is the file's own, never closed
    let mut scopes : List Scope := [{ header := "", ns := .anonymous, opens := [] }]
    repeat
      let top := scopes.headD { header := "", ns := .anonymous, opens := [] }
      let ns := top.ns
      let pm : ParserModuleContext := { env := env, options := opts, currNamespace := ns }
      let (cmd, st', msgs') := parseCommand ictx pm st msgs
      st := st'
      msgs := msgs'
      seen := ((walk rel fm 1 cmd).run seen).2
      let line := lineOf fm 1 cmd
      let k := cmd.getKind
      if k == ``Lean.Parser.Command.namespace then
        -- `namespace X` is never resolved through an `open` (the toolchain, run: `open A` then `namespace B`
        -- leaves A.B's scoped syntax off)
        let x := cmd[1].getId
        let new := rooted ns x
        for c in prefixes new do
          if c != .anonymous && hasScoped c then
            IO.println s!"scoped\t{esc rel}\t{line}\t{esc (c.toString false)}"
        let base := if x.getRoot == `_root_ then Name.anonymous else ns
        let mut cur := base
        for part in parts (x.replacePrefix `_root_ .anonymous) do
          cur := Name.str cur part
          scopes := { header := part, ns := cur, opens := (scopes.headD top).opens } :: scopes
      else if k == ``Lean.Parser.Command.section then
        let hs := match (identsOf cmd).toList with
          | i :: _ => parts i
          | [] => [""]
        for h in hs do
          scopes := { header := h, ns := ns, opens := (scopes.headD top).opens } :: scopes
      else if k == ``Lean.Parser.Command.end then
        -- the parts close the innermost scopes, the last part the innermost; anything else Lean refuses, and so
        -- does this reading, since what follows it could not be followed
        let hs := match (identsOf cmd).toList with
          | i :: _ => parts i
          | [] => [""]
        let open_ := scopes.take hs.length |>.map (·.header)
        if scopes.length > hs.length && open_ == hs.reverse then
          scopes := scopes.drop hs.length
        else
          IO.println s!"unpaired\t{esc rel}\t{line}"
      else if k == ``Lean.Parser.Command.open then
        -- each name in turn under every prefix of the namespace and every namespace opened before it in the scopes
        -- in effect, the names before it in the same command among them (the toolchain, run: `namespace A.C`,
        -- `end C`, `open B` and `open A`, `open B` both open A.B); every candidate counts as opened, a superset of
        -- what Lean opens
        let mut opened := top.opens
        for x in identsOf cmd[1] do
          let cands := if x.getRoot == `_root_ then [x.replacePrefix `_root_ .anonymous]
            else (prefixes ns).map (· ++ x) ++ opened.map (· ++ x)
          for c in cands do
            if hasScoped c then
              IO.println s!"scoped\t{esc rel}\t{line}\t{esc (c.toString false)}"
          opened := opened ++ cands.filter (fun c => !opened.contains c)
        scopes := match scopes with
          | s :: rest => { s with opens := opened } :: rest
          | [] => []
      else if k == ``Lean.Parser.Command.declaration then
        match declId? cmd[1] with
        | some d =>
          IO.println s!"decl\t{esc rel}\t{lineOf fm line d[0]}\t{esc ((rooted ns d[0].getId).toString false)}"
        | none => pure ()
      if isTerminalCommand cmd then
        IO.println s!"end\t{esc rel}\t{k}\t{st.pos.byteIdx}\t{ictx.endPos.byteIdx}"
        break
    for m in msgs.toList do
      IO.println s!"error\t{esc rel}\t{m.pos.line}\t{esc (← m.data.toString)}"
    for l in seen.lines do
      IO.println l
    for (k, l) in seen.kinds.toList do
      IO.println s!"kind\t{esc rel}\t{l}\t{k}"
    for (w, l) in seen.words.toList do
      IO.println s!"word\t{esc rel}\t{l}\t{esc w}"
  IO.println s!"parsed\t{rels.length}"
  return 0
'''


def reader_file():
    return READER.replace("%(library)s", LIBRARY)


SORRY = re.compile(r"declaration uses [`']sorry[`']")


def sorry_warnings(text):
    """the lines of a build's output that say a declaration uses `sorry` (round 2, R1-1: a refusal by itself); the
    output as the tool read it from the compiles' pipe (round 4), never a file a compile could write"""
    return [l for l in text.splitlines() if SORRY.search(l)]


# The probe of the confinement (round 4): run at every build, confined as a compile is, before any code of the
# project; each act must end as PROBE_WANT says, or the build is refused. It makes the confinement a fact of this
# run on this machine, not a reading of the profile language.
PROBE = r'''-- Generated by tools/proof_lean.py at each run (DESIGN 1546, round 4), never committed: the probe of the
-- confinement. Each act prints its name and whether it was done.
def attempt (what : String) (act : IO Unit) : IO Unit := do
  try
    act
    IO.println s!"{what}\tdone"
  catch _ =>
    IO.println s!"{what}\trefused"

def main (args : List String) : IO UInt32 := do
  attempt "write-inside" (IO.FS.writeFile (args.getD 0 "") "x")
  attempt "write-outside" (IO.FS.writeFile (args.getD 1 "") "x")
  attempt "write-temp" (IO.FS.writeFile (args.getD 2 "") "x")
  attempt "spawn" (do let _ ← IO.Process.output { cmd := (← IO.appPath).toString, args := #["--version"] }; pure ())
  return 0
'''
PROBE_WANT = ["write-inside\tdone", "write-outside\trefused", "write-temp\trefused", "spawn\trefused"]


# ----------------------------------------------------------------------------- the toolchain

def toolchain(project):
    """(pin, bin directory) of the pinned toolchain, or raises Absent"""
    try:
        with open(os.path.join(project, "lean-toolchain")) as f:
            pin = f.read().strip()
    except OSError:
        raise Refused("%s: no lean-toolchain" % project)
    if not re.match(r"^[\w.-]+/[\w.-]+:[\w.+-]+$", pin):
        raise Refused("%s/lean-toolchain: `%s` is not a toolchain of elan's form" % (project, pin))
    home = os.environ.get("ELAN_HOME") or os.path.join(os.path.expanduser("~"), ".elan")
    bindir = os.path.join(home, "toolchains", pin.replace("/", "--").replace(":", "---"), "bin")
    if all(os.access(os.path.join(bindir, x), os.X_OK) for x in ("lean", "leanchecker")):
        return pin, bindir
    if not os.path.isdir(os.path.join(home, "toolchains")) and not shutil.which("elan") and not shutil.which("lean"):
        raise Absent("Lean is absent (no elan, no lean on the PATH, no toolchains of elan): skipped")
    raise Absent("the pinned Lean toolchain %s is not installed (installing it is the coordinator's, "
                 "`elan toolchain install %s`; this tool fetches nothing): skipped" % (pin, pin))


class Absent(Exception):
    pass


def step_env(tc, lean_path=None, tmp=None):
    """the environment of a confined step: the toolchain's programs first, its root named (LEAN_SYSROOT: leanchecker
    otherwise starts `lean` to find it), the search path given, nothing of the caller's but HOME; a panic of the
    toolchain's runtime ends the program (LEAN_ABORT_ON_PANIC: status 134) instead of going on with a default value
    and ending with status 0 (round 5: leanchecker, given a module file its import cannot finish, panicked and
    answered 0)"""
    env = {"PATH": os.path.join(tc, "bin") + os.pathsep + "/usr/bin:/bin", "HOME": os.environ.get("HOME", "/"),
           "LEAN_SYSROOT": tc, "LEAN_ABORT_ON_PANIC": "1"}
    if lean_path:
        env["LEAN_PATH"] = lean_path
    if tmp:
        env["TMPDIR"] = tmp
    return env


# The toolchain held to its files (round 3, R2-1): every file under the toolchain's directory (its programs, the
# libraries they load, the compiled modules of Lean's own library) hashed, the manifest of (path, digest) hashed
# again, and that digest held to the line the project records for the pin and the platform in
# lean-toolchain.sha256. Taken before the build and again after the reader, never cached (round 4, R3-1 (b)): the
# confinement keeps every step of the check from writing there, and the second digest shows that it did.
DIGESTS = "lean-toolchain.sha256"


def platform_tag():
    return "%s-%s" % (sys.platform, os.uname().machine)


def toolchain_digest(root):
    """(files, sha256 hex) of the toolchain's directory: every regular file's content and every link's target, by
    its path relative to root, in path order; another kind of entry raises Refused"""
    import hashlib
    manifest, files = hashlib.sha256(), 0
    for d, dirs, names in os.walk(root):
        dirs.sort()
        entries = sorted(names + [x for x in dirs if os.path.islink(os.path.join(d, x))])
        for name in entries:
            path = os.path.join(d, name)
            rel = os.path.relpath(path, root)
            st = os.lstat(path)
            if stat.S_ISLNK(st.st_mode):
                line = "l %s %s\n" % (rel, os.readlink(path))
            elif stat.S_ISREG(st.st_mode):
                with open(path, "rb") as f:
                    line = "f %s %s\n" % (rel, hashlib.file_digest(f, "sha256").hexdigest())
            else:
                raise Refused("%s: neither a file nor a link in the toolchain" % path)
            manifest.update(line.encode("utf-8", "surrogateescape"))
            files += 1
    return files, manifest.hexdigest()


def recorded_digests(project):
    """{(pin, platform): (files, digest)} of the project's lean-toolchain.sha256"""
    out = {}
    try:
        with open(os.path.join(project, DIGESTS)) as f:
            for no, line in enumerate(f, 1):
                if not line.strip() or line.lstrip().startswith("#"):
                    continue
                p = line.split()
                if len(p) != 4 or not p[2].isdigit() or not re.match(r"^[0-9a-f]{64}$", p[3]):
                    raise Refused("%s/%s:%d: not `<pin> <platform> <files> <sha256>`" % (project, DIGESTS, no))
                out[(p[0], p[1])] = (int(p[2]), p[3])
    except OSError:
        pass
    return out


def verify_toolchain(project, pin, bindir):
    """the toolchain's digest, taken now, when it is the one recorded for the pin and this platform; raises Refused
    otherwise"""
    root = os.path.realpath(os.path.dirname(bindir))
    want = recorded_digests(project).get((pin, platform_tag()))
    if want is None:
        raise Refused("%s records no digest of %s on %s: the toolchain is not held to its files; the line is the "
                      "coordinator's to record, printed by `proof_lean.py digest`" % (DIGESTS, pin, platform_tag()))
    got = toolchain_digest(root)
    if got != want:
        raise Refused("the toolchain %s differs from the digest %s records (%d files, %s; it holds %d files, %s)"
                      % (root, DIGESTS, want[0], want[1][:12], got[0], got[1][:12]))
    return got[1]


# ----------------------------------------------------------------------------- the confinement
#
# Every step that runs a program over the project (round 4, R3-1): the compile of each module, where the project's
# code may run (an `#eval`, an initializer of an imported module), the replay, the reader, and in `oracle` the
# models' program, runs confined by macOS's sandbox (sandbox-exec(1)): no write but into a new directory of that
# step alone and /dev/null, no process started (so nothing outlives the step's caps), no network, no lookup of a
# system service, no signal to or inspection of another process, no program executed but the step's own. What a
# step may change is bounded by the system, not by a reading of the project's text. A machine where it cannot be
# set up (no sandbox-exec, another system, a probe that does not end as PROBE_WANT) refuses the build: never a
# pass, never a skip.

SANDBOX = "/usr/bin/sandbox-exec"
FSIZE_MB = 256          # a file a confined step writes (RLIMIT_FSIZE): the largest module of the money proof is 0.5 MB
DISK_MB = 1024          # a step's own directory, sampled every quarter second
DISK_ENTRIES = 10000


def confinement_missing():
    """why the project's code cannot be confined on this machine, or None"""
    if sys.platform != "darwin":
        return ("the project's code runs only confined, and this tool confines it on macOS alone (sandbox-exec); a "
                "confinement of %s is owed" % sys.platform)
    if not os.access(SANDBOX, os.X_OK):
        return "the project's code runs only confined, by %s, which this machine lacks" % SANDBOX
    return None


def _sbpl(path):
    if any(c in path for c in '"\\\n'):
        raise Refused("a path the confinement's profile cannot name: %r" % path)
    return '"%s"' % path


def profile(program, writable=(), fork=False, execs=()):
    """the confinement of one step, in the profile language of sandbox-exec: writes refused but into the
    directories of `writable` and /dev/null; no network, no system service, no other process signalled or
    inspected; only `program` executed, and with fork=True processes started, of the programs under `execs`"""
    rules = ["(version 1)", "(allow default)", "(deny network*)", "(deny mach-lookup)", "(deny mach-register)",
             "(deny mach-priv*)", "(deny ipc-posix*)", "(deny ipc-sysv*)", "(deny signal (target others))",
             "(deny process-info* (target others))", "(deny process-exec)",
             "(allow process-exec (literal %s))" % _sbpl(os.path.realpath(program))]
    if fork:
        rules += ["(allow process-exec (subpath %s))" % _sbpl(os.path.realpath(d)) for d in execs]
    else:
        rules.append("(deny process-fork)")
    rules.append("(deny file-write*)")
    rules.append("(allow file-write* (literal \"/dev/null\")%s)"
                 % "".join(" (subpath %s)" % _sbpl(os.path.realpath(w)) for w in writable))
    return "\n".join(rules)


def confined(label, cmd, cwd, env, work, mb, seconds, writable=(), fork=False, execs=(), stdin=None, output_mb=64):
    """runs cmd confined (profile) under run_capped's caps, its output read into memory; returns (status, figures
    with "output", the bytes)"""
    watch = (writable[0], DISK_MB, DISK_ENTRIES) if writable else None
    return run_capped.run([SANDBOX, "-p", profile(cmd[0], writable, fork, execs)] + cmd, mb, seconds, cwd=cwd,
                          label=label, log=os.path.join(work, "runs.log"), env=env,
                          stdin=stdin if stdin is not None else subprocess.DEVNULL, capture=True, output_mb=output_mb,
                          fsize_mb=FSIZE_MB, watch=watch)


def probe(run, tool, tc, work, mb, seconds):
    """the confinement tried in this run (PROBE), confined as a compile; None, or why the build is refused"""
    inside = os.path.join(run, "probe")
    os.makedirs(inside)
    outside = os.path.join(run, "probe-outside")
    temp = os.path.join(tempfile.gettempdir(), "proof_lean_probe.%d" % os.getpid())
    try:
        status, fig = confined("confinement probe", [os.path.join(tc, "bin", "lean"), "--run", "Probe.lean",
                                                    os.path.join(inside, "w"), outside, temp],
                               tool, step_env(tc), work, mb, seconds, writable=[inside])
    finally:
        left = os.path.exists(temp)
        if left:
            os.remove(temp)
    got = fig["output"].decode("utf-8", "replace").splitlines()
    if status != 0 or got != PROBE_WANT or os.path.exists(outside) or left:
        return ("the confinement does not hold on this machine (the probe's status %d, its lines %s, a write outside "
                "%s)" % (status, got[:8], "done" if os.path.exists(outside) or left else "refused"))
    return None


# ----------------------------------------------------------------------------- the build

def sync(project, dest):
    """copies the project's files into a new directory dest"""
    os.makedirs(dest)
    want = set()
    for name in PROJECT_FILES:
        src = os.path.join(project, name)
        if not os.path.isfile(src):
            raise Refused("%s: no %s" % (project, name))
        want.add(name)
    for d, dirs, names in os.walk(project):
        dirs[:] = [x for x in dirs if not x.startswith(".")]
        for name in names:
            if name.endswith(".lean"):
                want.add(os.path.relpath(os.path.join(d, name), project))
    want.discard("Axioms.lean")
    for rel in sorted(want):
        dst = os.path.join(dest, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(os.path.join(project, rel), "rb") as f:
            data = f.read()
        with open(dst, "wb") as f:
            f.write(data)


def lean_options(project):
    """the `-D` options of lakefile.toml's leanOptions (its closed form: LEAN_OPTIONS alone)"""
    with open(os.path.join(project, "lakefile.toml"), "rb") as f:
        L = tomllib.load(f)
    return ["-D%s=%s" % (k, "true" if v else "false") for k, v in sorted(L.get("leanOptions", {}).items())
            if k in LEAN_OPTIONS and v == LEAN_OPTIONS[k]]


def exe_root(project):
    """the root module of the oracle's program (lakefile.toml's `[[lean_exe]]` named EXE)"""
    with open(os.path.join(project, "lakefile.toml"), "rb") as f:
        L = tomllib.load(f)
    for e in L.get("lean_exe", []):
        if isinstance(e, dict) and e.get("name") == EXE:
            return e.get("root", EXE)
    raise Refused("lakefile.toml names no `[[lean_exe]]` `%s`" % EXE)


def module_order(P, modules):
    """the modules ordered so that each comes after the modules of the list it imports (read from the sources'
    import lines: an order that is wrong fails a compile, it admits nothing); raises Refused on a cycle"""
    out, state = [], {}
    for start in sorted(modules):
        stack = [(start, False)]
        while stack:
            m, done = stack.pop()
            if done:
                state[m] = 2
                out.append(m)
                continue
            if state.get(m) == 2:
                continue
            if state.get(m) == 1:
                raise Refused("the modules import each other in a cycle through %s" % m)
            state[m] = 1
            stack.append((m, True))
            R = P["files"].get(m.replace(".", os.sep) + ".lean")
            for x, _ in reversed(R["imports"] if R else []):
                if x in modules and state.get(x) != 2:
                    if state.get(x) == 1:
                        raise Refused("the modules import each other in a cycle through %s" % x)
                    stack.append((x, False))
    return out


def file_sha256(path):
    import hashlib
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def compile_modules(src, lib, outs, order, tc, options, work, mb, seconds, c_dir=None):
    """compiles the modules in order, each by the toolchain's lean in a confined step of its own (no process, writes
    only into a new directory of that step), and copies what it wrote into lib (the .olean, at its module's path,
    where the next compiles find it; the tool writes there, no step does) and c_dir (the .c); returns (status, the
    output of every compile, {module: sha256 of its .olean in lib}, what refused it, [the figures of each compile])"""
    lean = os.path.join(tc, "bin", "lean")
    env = step_env(tc, lean_path=os.path.join(tc, "lib", "lean") + os.pathsep + lib)
    text, digests, figs = [], {}, []
    for k, m in enumerate(order):
        out = os.path.join(outs, str(k))
        os.makedirs(out)
        rel = m.replace(".", os.sep) + ".lean"
        want = [m + ".olean"] + ([m + ".c"] if c_dir else [])
        cmd = [lean, "-o", os.path.join(out, want[0])] + (["-c", os.path.join(out, want[1])] if c_dir else []) \
            + options + [rel]
        status, fig = confined("lean " + rel, cmd, src, env, work, mb, seconds, writable=[out])
        text.append(fig["output"].decode("utf-8", "replace"))
        figs.append(fig)
        if status != 0:
            return 1, "".join(text), digests, "the compile of %s refused or stopped (status %d, cap %s)" \
                % (rel, status, fig["cap"]), figs
        got = sorted(os.listdir(out))
        odd = [x for x in got if x not in want] + ["%s (missing)" % x for x in want if x not in got]
        for x in want:
            st = os.lstat(os.path.join(out, x)) if x in got else None
            if st is not None and (not stat.S_ISREG(st.st_mode) or st.st_nlink != 1):
                odd.append("%s (no file of its own)" % x)
        if odd:
            return 1, "".join(text), digests, "the compile of %s left %s beside its module" \
                % (rel, ", ".join(odd[:20])), figs
        dst = os.path.join(lib, rel[:-len(".lean")] + ".olean")
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(os.path.join(out, want[0]), dst)
        digests[m] = file_sha256(dst)
        if c_dir:
            shutil.copyfile(os.path.join(out, want[1]), os.path.join(c_dir, want[1]))
    return 0, "".join(text), digests, None, figs


def tail_of(text, n=60):
    keep = [l for l in text.splitlines() if not re.match(r"^(✔|ℹ|⚠) \[|^Build completed|Replayed", l)]
    return "\n".join(keep[-n:])


def save(work, name, text):
    """a step's output, written by the tool for the reader of the run (no check reads it back)"""
    with open(os.path.join(work, name), "w") as f:
        f.write(text)
    return os.path.join(work, name)


def fresh_dir(work, prefix):
    """a new directory under work for one run; the runs an earlier one left (killed before its end) removed first.
    The caller holds work's lock, so no other run uses them. shutil.rmtree removes a link, never what it names."""
    for name in os.listdir(work):
        path = os.path.join(work, name)
        if name.startswith(prefix) and os.path.isdir(path) and not os.path.islink(path):
            shutil.rmtree(path)
    return tempfile.mkdtemp(prefix=prefix, dir=work)


def build(project, work, mb, seconds):
    """builds the library in a new directory of this run and checks it; returns (status, the axioms log's path)"""
    pin, bindir = toolchain(project)
    P = read_project(project)
    missing = unimported(P)
    if missing:
        for m in missing:
            print("proof_lean: the module %s is not imported by %s.lean: it would not be built" % (m, LIBRARY))
        return 1, None
    form = form_findings(project, P)
    if form:
        for rel, no, text in form:
            print("proof_lean: %s:%d: %s" % (rel, no, text))
        print("proof_lean: the project stands outside its closed form: not built")
        return 1, None
    log = os.path.join(work, "axioms.log")
    if os.path.exists(log):
        os.remove(log)   # a refused build leaves no log of an earlier one
    why = confinement_missing()
    if why:
        print("proof_lean: %s: refused" % why)
        return 1, None
    try:
        digest = verify_toolchain(project, pin, bindir)
    except Refused as e:
        print("proof_lean: %s: refused" % e)
        return 1, None
    # a new directory for every run (round 3, R2-1): nothing an earlier run left in a work directory, a compiled
    # module above all, enters this check
    run = fresh_dir(work, "run.")
    try:
        return checked_build(project, work, run, P, pin, bindir, digest, mb, seconds, log)
    finally:
        shutil.rmtree(run, ignore_errors=True)


def checked_build(project, work, run, P, pin, bindir, digest, mb, seconds, log):
    tc = os.path.realpath(os.path.dirname(bindir))
    tclib = os.path.join(tc, "lib", "lean")
    # the run's directory: src the project's files (read by every step, written by none), lib the compiled modules
    # (written by the tool alone), out/<k> what the k-th compile may write, tool the reader and the probe
    src, lib, outs, tool = (os.path.join(run, x) for x in ("src", "lib", "out", "tool"))
    sync(project, src)
    for d in (lib, outs, tool):
        os.makedirs(d)
    programs = {"Axioms.lean": reader_file(), "Probe.lean": PROBE, "Parse.lean": PARSER}
    for name, text in programs.items():
        with open(os.path.join(tool, name), "w") as f:
            f.write(text)
    why = probe(run, tool, tc, work, mb, seconds)
    if why:
        print("proof_lean: %s: refused" % why)
        return 1, None
    # the closed form read by the toolchain's own parser (round 6, R5-1), before any compile: every file of the
    # project as data, nothing of it elaborated; the step confined as the reader is (no write, no process)
    rels = sorted(P["files"])
    status, figp = confined("lean --run Parse.lean", [os.path.join(tc, "bin", "lean"), "--run", "Parse.lean", tclib,
                                                    src] + rels, tool, step_env(tc), work, mb, seconds)
    parsed = figp["output"].decode("utf-8", "replace")
    save(work, "parse.out", parsed)
    if status != 0:
        print(tail_of(parsed))
        print("proof_lean: the toolchain's parser refused or stopped (status %d, cap %s)" % (status, figp["cap"]))
        return 1, None
    found = parsed_form(parsed, P)
    if found:
        for rel, no, what in found:
            print("proof_lean: %s:%d: %s" % (rel, no, what))
        print("proof_lean: the project stands outside its closed form as the toolchain's parser reads it: not built")
        return 1, None
    order = module_order(P, P["modules"])
    status, text, digests, why, figs = compile_modules(src, lib, outs, order, tc, lean_options(project), work, mb,
                                                       seconds)
    out = save(work, "build.out", text)
    if status:
        print(tail_of(text))
        print("proof_lean: %s; the whole output: %s" % (why, out))
        return 1, None
    # a declaration that uses `sorry` is refused by the build's own word (round 2, R1-1), whatever the axioms say
    said = sorry_warnings(text)
    if said:
        print("\n".join(said[:20]))
        print("proof_lean: the build says that a declaration uses `sorry`: refused; the whole output: %s" % out)
        return 1, None
    # every module of the library replayed in the kernel by the toolchain's own checker (round 1, D1), from the
    # modules the tool copied out of the compiles, the toolchain's lib first in its search path (round 3, R2-1)
    status, fig3 = confined("leanchecker", [os.path.join(tc, "bin", "leanchecker")] + P["modules"], lib,
                            step_env(tc, lean_path=tclib + os.pathsep + lib), work, mb, seconds)
    chk = fig3["output"].decode("utf-8", "replace")
    save(work, "leanchecker.out", chk)
    if status != 0:
        print(tail_of(chk))
        print("proof_lean: leanchecker refused the build or stopped (status %d, cap %s)" % (status, fig3["cap"]))
        return 1, None
    # the reader (round 2, R1-1; round 5, R4-1): `lean --run` of the tool's own program, elaborated with Lean alone;
    # it replays the module files the tool copied, in import order, in the kernel and takes every fact it prints from
    # the declarations the kernel accepted, never through importing a file of the library or its lookup table; no
    # LEAN_PATH, so the program's own `import Lean` finds the toolchain's modules only; its answers read from its pipe
    names = sorted(P["decls"])
    status, fig2 = confined("lean --run Axioms.lean", [os.path.join(tc, "bin", "lean"), "--run", "Axioms.lean", tclib,
                                                     lib, ",".join(order)] + names, tool, step_env(tc), work, mb,
                            seconds)
    text = fig2["output"].decode("utf-8", "replace")
    save(work, "axioms.out", text)
    if status != 0:
        print(tail_of(text))
        print("proof_lean: the reader refused or stopped (status %d, cap %s)" % (status, fig2["cap"]))
        return 1, None
    # after the reader (round 4, R3-1 (b)): the toolchain's digest taken again, the modules the replay loaded and the
    # reader read, and the tool's programs as the tool wrote them
    try:
        verify_toolchain(project, pin, bindir)
    except Refused as e:
        print("proof_lean: after the reader, %s: refused" % e)
        return 1, None
    changed = [m for m, d in sorted(digests.items())
               if file_sha256(os.path.join(lib, m.replace(".", os.sep) + ".olean")) != d]
    held = set(os.path.join(m.replace(".", os.sep) + ".olean") for m in digests)
    for d, dirs, files in os.walk(lib):
        for x in files:
            if os.path.relpath(os.path.join(d, x), lib) not in held:
                changed.append(os.path.relpath(os.path.join(d, x), lib))
    for name, want in programs.items():
        with open(os.path.join(tool, name)) as f:
            if f.read() != want:
                changed.append(name)
    if changed:
        print("proof_lean: after the reader, files the check loaded differ from what the tool wrote: %s: refused"
              % ", ".join(changed[:20]))
        return 1, None
    got = reader_lines(text)
    # every module of the environment the reader built is held to its file (round 3, R2-1): one of the library from
    # the tool's lib, every other one from the toolchain's lib, whose files the digest holds, and of Lean's core
    # library (Init) alone, the closed form's imports (round 4: the reader's word, not the sources'); every module of
    # the library replayed by the reader (round 5)
    tc_real, lib_real = os.path.realpath(tclib), os.path.realpath(lib)
    mods = [(n, v) for k, n, v in got if k == "module"]
    wrong = ["%s, a module of the library the reader did not replay" % m
             for m in P["modules"] if m not in set(n for n, _ in mods)]
    for name, path in mods:
        base = lib_real if name in P["modules"] else tc_real
        want = os.path.join(base, *name.split(".")) + ".olean"
        if os.path.realpath(path) != want or not os.path.isfile(want) or os.path.islink(path):
            wrong.append("%s from %s" % (name, path))
        elif name not in P["modules"] and name != "Init" and not name.startswith("Init."):
            wrong.append("%s, a module of the toolchain outside Init" % name)
    if wrong or not mods:
        print("proof_lean: the library's environment holds %s, neither a module of the library from its build nor "
              "one of the toolchain's Init from its files: refused" % ("; ".join(wrong[:20]) if wrong else
                                                                      "no module (the reader printed none)"))
        return 1, None
    inits = [n for k, n, _ in got if k == "init"]
    if inits:
        print("proof_lean: the library declares what runs at an import (an `init` attribute) in %s: refused"
              % ", ".join(inits[:20]))
        return 1, None
    unknown = [n for k, n, _ in got if k == "unknown"]
    if unknown:
        print("proof_lean: the library refers to constants its environment does not hold: %s: refused"
              % ", ".join(unknown[:20]))
        return 1, None
    axioms = parse_axioms_log(text)
    statements = parse_statements(text)
    lost = [n for n in names if n not in axioms or n not in statements]
    if lost:
        print("proof_lean: the reader gave no answer for %s: refused" % ", ".join(lost[:20]))
        return 1, None
    own = sum(1 for n, _ in mods if n in P["modules"])
    with open(log, "w") as f:
        f.write("proof_lean: leanchecker replayed %d modules (%s): status 0\n" % (len(P["modules"]), " ".join(P["modules"])))
        f.write("proof_lean: built by tools/proof_lean.py, each step confined (writes into its own directory alone, no "
                "process started, the confinement probed in this run); every file of the project read by the "
                "toolchain's own parser before any compile, each kind of its syntax on the closed form's list, so "
                "that no code of the project ran in a compile and the declarations below are the ones Lean "
                "elaborates from its text: %d files; "
                "every fact below read from the declarations the kernel accepted in the reader's own replay of the "
                "library's module files, never from a file's lookup table: %d modules of the library replayed from "
                "its build over %d of the toolchain's Init from its files (digest %s before the build and after the "
                "reader)\n" % (len(rels), own, len(mods) - own, digest[:12]))
        f.write("".join("%s\t%s\t%s\n" % x for x in got if x[0] != "module"))
    # each step's max_one_mb is its own process's (run_capped reaps each by wait4; round 6)
    print("proof_lean: %s, %d modules, %d declarations, %d in the axioms log; parser %.1f s, %d MB; %d compiles "
          "%.1f s, %.1f s of CPU, largest process %d MB; leanchecker %.1f s, %d MB; reader %.1f s, %d MB"
          % (pin, len(P["modules"]), len(P["decls"]), len(axioms), figp["wall"], figp["max_one_mb"], len(figs),
             sum(f["wall"] for f in figs), sum(f["cpu"] for f in figs), max(f["max_one_mb"] for f in figs),
             fig3["wall"], fig3["max_one_mb"], fig2["wall"], fig2["max_one_mb"]))
    return 0, log


def locked(work):
    os.makedirs(work, exist_ok=True)
    f = open(os.path.join(work, "lock"), "w")
    fcntl.flock(f, fcntl.LOCK_EX)
    return f


# ----------------------------------------------------------------------------- the oracle

def compare(a_lines, b_lines):
    """(per-kind counts, differing [(line number, a, b)]) of two outputs"""
    kinds, diffs = {}, []
    for i in range(max(len(a_lines), len(b_lines))):
        a = a_lines[i] if i < len(a_lines) else "<missing>"
        b = b_lines[i] if i < len(b_lines) else "<missing>"
        kind = a.split(" ", 1)[0]
        kinds[kind] = kinds.get(kind, 0) + 1
        if a != b:
            diffs.append((i + 1, a, b))
    return kinds, diffs


def cxx_side_command(cxx, flags, defs, root, lib, src, exe):
    """the compile and link of the oracle's C++ side (round 8): the build's compiler and flags, the library's
    interface definitions, the tree's root as the include path, the library and the system's libraries it needs"""
    cmd = [cxx] + shlex.split(flags or "") + ["-D" + d for d in shlex.split(defs or "")]
    cmd += ["-std=c++20", "-O2", "-I", root, src, lib]
    if lib.endswith((".dylib", ".so")):
        cmd.append("-Wl,-rpath," + os.path.dirname(lib))
    if sys.platform == "darwin":
        for f in FRAMEWORKS:
            cmd += ["-framework", f]
    else:
        cmd.append("-pthread")   # UNTESTED off macOS
    return cmd + ["-o", exe]


def project_file(project, path, what, relative):
    """the path of a file the oracle takes from the project (DESIGN 1574): `path` relative to the project (or,
    where not `relative`, absolute), with no `..` component, lying inside the project once every symbolic link is
    resolved, a file that is there; refused with a plain message before anything is built. The path returned is the
    project's joined with `path`, unresolved, as the tool named its file before the option (the default's command
    stays byte for byte); the check above holds it to what it resolves to"""
    if os.path.isabs(path) and relative:
        raise Refused("%s %s is an absolute path: it is named relative to the project" % (what, path))
    if ".." in re.split(r"[\\/]", path):
        raise Refused("%s %s holds a `..` component" % (what, path))
    root = os.path.realpath(project)
    full = path if os.path.isabs(path) else os.path.join(project, path)
    real = os.path.realpath(full)
    if os.path.commonpath([real, root]) != root:
        raise Refused("%s %s lies outside the project %s once its links are resolved (%s)" % (what, path, project, real))
    if os.path.isdir(real):
        raise Refused("%s %s is a directory, not a file" % (what, path))
    if not os.path.isfile(real):
        raise Refused("%s %s is not there" % (what, path))
    return os.path.abspath(full)


def oracle(project, work, cxx, flags, defs, lib, tree, inputs, mb, seconds, side=CXX_SIDE):
    """the check (build), then the C++ side compiled against the library (round 8) and the models as a program, both
    built and run in a directory of their own (round 3, R2-1), every step over the project's code confined (round
    4): the program is the project's code and runs after the check's end, never where a check reads; both sides'
    outputs read into the tool's memory"""
    status, _ = build(project, work, mb, seconds)
    if status:
        return status
    if not os.path.isfile(lib):
        raise Refused("the library %s is not a file" % lib)
    src_cxx = project_file(project, side, "the C++ side", True)
    r = subprocess.run([sys.executable, "-I", inputs], capture_output=True, timeout=300)
    if r.returncode:
        raise Refused("the inputs' script %s ended with status %d" % (inputs, r.returncode))
    data = os.path.join(work, "oracle.in")
    with open(data, "wb") as f:
        f.write(r.stdout)
    pin, bindir = toolchain(project)
    tc = os.path.realpath(os.path.dirname(bindir))
    P = read_project(project)
    root = exe_root(project)
    run = fresh_dir(work, "oracle.")
    try:
        src, lib_dir, outs, ir, obj, bindst, tmp, cxx_dir = (
            os.path.join(run, x) for x in ("src", "lib", "out", "ir", "obj", "bin", "tmp", "cxx"))
        sync(project, src)
        for d in (lib_dir, outs, ir, obj, bindst, tmp, cxx_dir):
            os.makedirs(d)
        # the C++ side (round 8): the library's own program, built here from the tree's source by the build's
        # compiler, under the caps of a step, not confined (no code of the project in it)
        cxx_side = os.path.join(cxx_dir, CXX_EXE)
        st, fig = run_capped.run(cxx_side_command(cxx, flags, defs, tree, lib, src_cxx, cxx_side), mb, seconds,
                                 cwd=cxx_dir, label="oracle cxx compile", log=os.path.join(work, "runs.log"),
                                 capture=True)
        save(work, "oracle.cxx.build.out", fig["output"].decode("utf-8", "replace"))
        if st != 0 or not os.access(cxx_side, os.X_OK):
            print(tail_of(fig["output"].decode("utf-8", "replace")))
            print("proof_lean: the C++ side's compile of %s refused or stopped (status %d, cap %s): no oracle"
                  % (side, st, fig["cap"]))
            return 1
        # the modules and the program's root compiled to C, each confined as in the check (the project's code may
        # run there)
        order = module_order(P, P["modules"] + [root])
        status, text, _, why, _ = compile_modules(src, lib_dir, outs, order, tc, lean_options(project), work, mb,
                                                  seconds, c_dir=ir)
        save(work, "oracle.build.out", text)
        if status:
            print(tail_of(text))
            print("proof_lean: %s" % why)
            return 1
        # the C compiled and linked by the toolchain's leanc (it starts clang, clang the linker: processes allowed,
        # of the toolchain's programs alone); no code of the project runs here, and these steps too write only into
        # obj, bin and tmp
        leanc = os.path.join(tc, "bin", "leanc")
        env = step_env(tc, tmp=tmp)
        objs = []
        for m in order:
            o = os.path.join(obj, m + ".o")
            st, fig = confined("leanc " + m, [leanc, "-c", "-o", o, os.path.join(ir, m + ".c"), "-O3", "-DNDEBUG"],
                               run, env, work, mb, seconds, writable=[obj, tmp], fork=True, execs=[os.path.join(tc, "bin")])
            if st != 0:
                print(tail_of(fig["output"].decode("utf-8", "replace")))
                print("proof_lean: leanc of %s refused or stopped (status %d, cap %s)" % (m, st, fig["cap"]))
                return 1
            objs.append(o)
        exe = os.path.join(bindst, EXE)
        st, fig = confined("leanc -o " + EXE, [leanc, "-o", exe] + objs, run, env, work, mb, seconds,
                           writable=[bindst, tmp], fork=True, execs=[os.path.join(tc, "bin")])
        if st != 0:
            print(tail_of(fig["output"].decode("utf-8", "replace")))
            print("proof_lean: the link of %s refused or stopped (status %d, cap %s)" % (EXE, st, fig["cap"]))
            return 1
        # the two sides given the same inputs: the C++ side, the library's own program (not confined); the models,
        # the project's code, confined with no write and no process; each output read from its pipe (O14)
        outs_of = {}
        for side in ("cxx", "lean"):
            with open(data, "rb") as fin:
                if side == "cxx":
                    st, fig = run_capped.run([cxx_side], 2048, seconds, cwd=run, label="oracle cxx",
                                             log=os.path.join(work, "runs.log"), stdin=fin, capture=True, output_mb=1024)
                else:
                    st, fig = confined("oracle lean", [exe], run, step_env(tc), work, 2048, seconds, stdin=fin,
                                       output_mb=1024)
            if st != 0:
                print("proof_lean: the %s side ended with status %d (cap %s)" % (side, st, fig["cap"]))
                return 1
            text = fig["output"].decode("utf-8", "replace")
            save(work, "oracle.%s.out" % side, text)
            outs_of[side] = (text.splitlines(), fig)
    finally:
        shutil.rmtree(run, ignore_errors=True)
    lines = r.stdout.decode("utf-8", "replace").count("\n")
    kinds, diffs = compare(outs_of["cxx"][0], outs_of["lean"][0])
    for no, a, b in diffs[:20]:
        print("differs at line %d:\n  C++:  %s\n  Lean: %s" % (no, a, b))
    print("proof_lean: oracle: %d inputs, %d lines compared (%s), %d differing; C++ %.1f s, Lean %.1f s"
          % (lines, sum(kinds.values()), ", ".join("%s %d" % kv for kv in sorted(kinds.items())), len(diffs),
             outs_of["cxx"][1]["wall"], outs_of["lean"][1]["wall"]))
    return 1 if diffs or len(outs_of["cxx"][0]) != lines else 0


# ----------------------------------------------------------------------------- the forms

def options(argv, names):
    opts = dict.fromkeys(names)
    args = list(argv)
    while args:
        a = args.pop(0)
        if "=" in a and a.split("=", 1)[0] in opts:
            k, v = a.split("=", 1)
            opts[k] = v
        elif a in opts and args:
            opts[a] = args.pop(0)
        else:
            raise Refused("unknown argument `%s`" % a)
    return opts


def main(argv):
    if not argv or argv[0] not in ("build", "check", "oracle", "scan", "digest"):
        print(__doc__, file=sys.stderr)
        return 2
    form = argv[0]
    try:
        o = options(argv[1:], ("--project", "--work", "--proof", "--root", "--cxx", "--cxx-flags", "--cxx-defs",
                               "--lib", "--inputs", "--side", "--mb", "--seconds"))
        if not o["--project"]:
            raise Refused("--project names the Lean project")
        project = os.path.abspath(o["--project"])
        mb, seconds = int(o["--mb"] or 8192), float(o["--seconds"] or 900)
        if form == "digest":
            pin, bindir = toolchain(project)
            files, digest = toolchain_digest(os.path.realpath(os.path.dirname(bindir)))
            print("%s %s %d %s" % (pin, platform_tag(), files, digest))
            return 0
        if form == "scan":
            P = read_project(project)
            for name, (rel, kind, no) in sorted(P["decls"].items()):
                print("%s %s %s:%d" % (kind, name, rel, no))
            for R in P["files"].values():
                for proof, key, stamp, no in R["ties"]:
                    print("tie %s:%d %s | %s | %s -> %s" % (R["rel"], no, proof, key, stamp, R["tied"][no] or "no definition"))
                for name, no in sorted(R["untied"].items(), key=lambda x: x[1]):
                    print("untied %s:%d -> %s" % (R["rel"], no, name))
                for no, d in sorted(R["marks"].items()):
                    if d is None:
                        print("untied %s:%d -> no definition" % (R["rel"], no))
                for w, no in R["words"]:
                    print("word %s:%d `%s`" % (R["rel"], no, w))
            form = [f for f in form_findings(project, P) if "a word a proof must not hold" not in f[2]]
            for rel, no, text in form:
                print("form %s:%d %s" % (rel, no, text))
            for m in unimported(P):
                print("unimported %s" % m)
            bad = any(R["words"] for R in P["files"].values()) or unimported(P) or form
            return 1 if bad else 0
        if not o["--work"]:
            raise Refused("--work names the directory the build is made in")
        work = os.path.abspath(o["--work"])
        if os.path.commonpath([work, project]) == project:
            raise Refused("the work directory lies inside the project: the build is never made in the source tree")
        lock = locked(work)
        try:
            if form == "build":
                return build(project, work, mb, seconds)[0]
            if form == "check":
                if not o["--proof"]:
                    raise Refused("--proof names the proof file")
                status, log = build(project, work, mb, seconds)
                if status:
                    return status
                cmd = [sys.executable, "-I", os.path.join(HERE, "proof_check.py"), o["--proof"], "--lean-axioms", log]
                for k in ("--root", "--cxx", "--cxx-flags"):
                    if o[k]:
                        cmd.append(k + "=" + o[k])   # a value may start with `-` (the flags)
                return subprocess.run(cmd).returncode
            if not o["--cxx"] or not o["--lib"] or not o["--inputs"]:
                raise Refused("oracle needs --cxx, --lib and --inputs")
            root = os.path.abspath(o["--root"] or os.path.dirname(os.path.dirname(project)))
            side = o["--side"] or CXX_SIDE
            project_file(project, side, "the C++ side", True)
            inputs = project_file(project, o["--inputs"], "the inputs' script", False)
            return oracle(project, work, o["--cxx"], o["--cxx-flags"], o["--cxx-defs"], os.path.abspath(o["--lib"]),
                          root, inputs, mb, seconds, side)
        finally:
            lock.close()
    except Absent as e:
        print("proof_lean: %s" % e)
        return 77
    except (Refused, ValueError) as e:
        print("proof_lean: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
