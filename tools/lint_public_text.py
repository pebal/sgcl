#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""No private path and no reference to an outside issue in the files that go public (DESIGN 862, 1165, 1182).

The public repository receives the tracked tree but the history of decisions at
the root (DESIGN.md, which stays private and is exempt by its path). This tool
reads every file `git ls-files` lists, as it stands in the work tree: sources,
tests, test data, tools, scripts, CMake files, pages, NOTICE; a symbolic link
is read as its target's text (the text git stores); a submodule is no file.
Untracked files are never read. The text is read as written: a comment, a
string and a page's prose are read like code. A file whose first 8 KB hold a
NUL byte is binary (an object file, a fuzz seed, an image): its bytes are read
for both codes too (DESIGN 1182, the owner's decision after the review found a
home path in sixteen fuzz seeds), each run of printable ASCII bytes around one
of the search's words read as a line would be; a binary file takes no mark.

  Y1   a private path: an absolute path under a user's home with the
       account's name spelled out (/Users/<name>, /home/<name>; a drive's
       Users directory, C:\\Users\\<name> or C:/Users/<name>, any number of
       slashes or backslashes, as an escaped string spells them; also right
       after a one-letter option, -I/Users/<name>, -L/home/<name>), or a
       directory of the agents' harness: a session's or scratch directory
       under /tmp or /private/tmp whose name starts with claude- (with the
       directories under it, a session's UUID among them) and a path under
       .claude/projects. Not findings: ~/..., $HOME/..., %USERPROFILE%, a
       name that is a placeholder (PLACEHOLDERS, the names the tree uses as
       examples), a directory of the system under a home's root (Shared,
       Public, Default, Guest), a system path without a user (/usr/...,
       /opt/homebrew/..., /private/tmp alone), a home's root alone, and a
       home path inside a longer path or an address (example.com/home/x,
       a/home/x: a JSON pointer or a URL's path, no file of a machine)
  Y2   a reference to an outside issue or pull request: OWNER/REPO#N (N a
       number from 1, the form a code host links) and an address of an
       issue, a pull or merge request or a discussion of a code host
       (github.com, gitlab.com or a gitlab host, any subdomain: an API
       address too; a GitLab group's subgroups and the /-/ part read). The
       spelling in words, "LLVM issue 236815", is the accepted one and no
       finding. A bare #N is no finding in a file (colours, preprocessor
       lines and list numbers would drown it); it is one in a commit's
       description (--message)
  Y3   the name of the account that runs the tool, as a word of its own in
       any case (no letter, digit or _ beside it; in a binary file a digit
       may stand before it, as a tar header's version field does before its
       owner's name) outside a home path: a tar
       header's owner, a slug of the harness, a log line (DESIGN 1193). The
       name comes from --account NAME, else the environment's USER, else
       LOGNAME, else the system's record of the user; Y3 is off, with a note
       on the summary, where there is none, where it is shorter than four
       characters, or where it is a placeholder's or a service account's
       (GENERIC_ACCOUNTS: root, runner, ubuntu, jenkins, ...). Not caught:
       another person's name, the name in another spelling (a copyright
       line's "First Last"), the name inside compressed bytes (a wrapped
       archive's headers: tools/fuzz_seed_owners.py reads those), the name
       on a machine whose account is another; not read in --message

Y1 and Y2 are gate codes (DESIGN 1182: they entered as information, DESIGN
1050, and the owner promoted them after seeing the tree's two findings, both
frozen in the baseline): a finding neither marked nor frozen is printed as
`path:line: error: lint-public-text Y1: ...` and fails the run. Y3 has two
kinds (DESIGN 1225). Where the name is given by --account NAME it is a gate
code: its finding is printed as `path:line: error: lint-public-text Y3: ...`
and fails the run (the coordinator's merge gate and integration lints pass
the account of the machine the project is made on). Under the default name
(USER, LOGNAME, the user record: the ctest on anybody's machine) it is an
information code, as in tools/lint_rules_grep.py: printed as `path:line:
info: lint-public-text Y3: ...`, counted, the exit status left alone, so that
nobody's run is refused for a word that happens to be his account's name.
--account with a name Y3 cannot read (shorter than four characters, a
placeholder's or a service account's, other characters) is a bad call,
status 2: a gate asked for and silently off would pass anything; --account ''
turns Y3 off. In both kinds Y3 takes no baseline row and no mark (a name in a
tracked file is taken out, not accepted): a mark covers Y1 and Y2 findings
only, so a mark on a line whose only finding is Y3 covers nothing, under every
account alike. The summary line ends in "Y3 gate", "Y3 information" or "Y3
off". --gate is still accepted, so that a command line written before the
promotion of Y1 and Y2 works, and changes nothing; --no-info leaves out the
information lines (counted still).

--message FILE checks a text that is no file of the tree, a commit's
description (the public squash's, a moved commit's, a tag's), in the strict
form: Y2 with a bare #N (a number after # that no word, & or # precedes) and
GH-N (both linked by the code host in a description), and Y1. No mark and no
baseline apply; exit status 1 on any finding. The coordinator runs it before a
public commit.

The baseline, tools/lint_public_text_baseline.txt, freezes findings: one row
per finding, the code, the file and a hash (SHA-256, its first 16 hexadecimal
digits), tab-separated, so the baseline itself, a public file, never spells
what it freezes. In a text file the hash is of the finding's line with its
white space collapsed, so an edit above a line does not move it; in a binary
file, which has no lines, of the finding's text (what its line names, the
home path or the reference) after the word "binary", so a change elsewhere in
the file does not move it and one row freezes every occurrence of that text.
A row may end in a tab and a note, which --update-baseline keeps. A run counts
a frozen finding without printing it and, over the whole tree, reports a row
nothing matches any more as fixed (a note, not a failure).

A binary file's finding is printed with the file and no line,
`path: error: lint-public-text Y1: ... (a binary file, at byte N, K times)`:
one finding per code and text, its first offset and how often it stands
there, and no byte of the file beyond what a text file's finding names.

A deliberate case in a text file is marked in a comment of any syntax (//, #,
/*, <!--, --, ;), the mark's words `lint-public-text: ok` followed by the
reason. A mark covers the findings of one line: its own line when that holds
a finding; else, when the mark stands on a comment line, the first line below
it that holds a finding, passing over the rest of the comment. A second
finding needs a mark of its own: lines that only start like a comment (a
Markdown list or heading, #define, *p) are no comment one mark spans. A mark
with no reason, a mark whose reason holds a finding (it would accept itself),
and on a run over the whole tree a mark that covers no finding, fail the run.
Y3 is never covered by a mark, nor counted in its reason (DESIGN 1225).

  tools/lint_public_text.py                    the whole tracked tree
  tools/lint_public_text.py PATH ...           the tracked files under the paths given (relative to the root)
  tools/lint_public_text.py --root TREE        another work tree
  tools/lint_public_text.py --gate             accepted, no effect (Y1 and Y2 are gate codes; Y3's kind is --account's)
  tools/lint_public_text.py --account NAME     Y3 a gate code for this account's name (an empty NAME turns Y3 off;
                                               a name Y3 cannot read is a bad call, status 2)
  tools/lint_public_text.py --baselined        print the frozen findings too
  tools/lint_public_text.py --no-info          leave out the information lines (Y3's; counted still)
  tools/lint_public_text.py --update-baseline  freeze today's findings (the whole tree)
  tools/lint_public_text.py --message FILE     check a commit's description (- reads the standard input)
  tools/lint_public_text.py --list-codes       the codes and their meanings

Exit status: 0 clean, 1 a gate finding (Y1, Y2; Y3 under --account), a bad
mark or a finding of --message, 2 a bad call (no such path, an unreadable
message, an --account name Y3 cannot read), 77 a tree that is not the
top of a git work tree (nothing lists its tracked files).
"""

import collections
import hashlib
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True

BASELINE_NAME = os.path.join("tools", "lint_public_text_baseline.txt")
# The files of the tracked tree that stay private, by their path from the root
EXEMPT = frozenset(("DESIGN.md",))
CODES = collections.OrderedDict([
    ("Y1", "a private path: a home directory with the account's name spelled out, or a session's or scratch directory of "
           "the agents' harness (DESIGN 1165)"),
    ("Y2", "a reference to an outside issue or pull request: OWNER/REPO#N or a code host's address of one; spell it in "
           "words, LLVM issue 236815 (DESIGN 862, 1165)"),
    ("Y3", "the name of the account running the tool, as a word of its own outside a home path (a tar header's "
           "owner, a log line, a slug), text or binary (DESIGN 1193)"),
])
# The codes of the account's name: never baselined and never covered by a mark (a name in a tracked file is taken
# out, not accepted; a mark would cover it under one account and be a bad mark under every other), a gate code where
# the name is given by --account, an information code (printed and counted, the exit status left alone, DESIGN 1050)
# under the default name (DESIGN 1193, 1225). Y1 and Y2 entered as information and were promoted to gate codes by the
# owner (DESIGN 1182).
ACCOUNT_CODES = frozenset(("Y3",))

# Y3: the account's name, from --account, else the environment's USER, else LOGNAME, else the system's record of
# the user running the tool. Off (no Y3 finding, a note on the summary) when there is none, when it is shorter than
# four characters, or when it is a name of no person: a placeholder, a system's or a build service's account.
GENERIC_ACCOUNTS = frozenset(("root", "admin", "administrator", "user", "users", "runner", "ubuntu", "debian",
                              "build", "builder", "buildbot", "buildkite", "jenkins", "travis", "circleci",
                              "appveyor", "vsts", "vagrant", "docker", "nobody", "daemon", "guest", "test", "tester",
                              "testuser", "dev", "developer", "ec2-user", "centos", "fedora", "gitlab-runner",
                              "github", "runneradmin", "default", "public", "shared", "sgcl", "home"))
ACCOUNT = {"name": "", "rx": None, "rx_binary": None, "off": "not set", "gate": False}


def set_account(name):
    """Turn Y3 on for name, or off with the reason."""
    name = (name or "").strip()
    low = name.lower()
    ACCOUNT["name"], ACCOUNT["rx"], ACCOUNT["rx_binary"], ACCOUNT["gate"] = "", None, None, False
    if not name:
        ACCOUNT["off"] = "no account name (--account, USER, LOGNAME and the user record give none)"
    elif len(name) < 4:
        ACCOUNT["off"] = "the account's name is shorter than four characters"
    elif low in GENERIC_ACCOUNTS or low in PLACEHOLDERS:
        ACCOUNT["off"] = "the account's name is a placeholder or a service account's"
    elif not re.fullmatch(r"[A-Za-z0-9._-]+", name):
        ACCOUNT["off"] = "the account's name holds characters a name of a home directory does not"
    else:
        ACCOUNT["name"], ACCOUNT["off"] = low, ""
        # ASCII case-blindness alone, as the quick search's lower() of an ASCII name finds it: in Unicode mode re.I
        # would also take U+017F for s and U+212A for k, which the quick search does not let through (RULES section 5
        # "Fast paths": the expression accepts no more than the search lets through)
        ACCOUNT["rx"] = re.compile(r"(?<![A-Za-z0-9_])" + re.escape(name) + r"(?![A-Za-z0-9_])", re.I | re.A)
        # in a binary file a fixed-width field may abut a digit (a tar header's uname follows the version "00")
        ACCOUNT["rx_binary"] = re.compile(r"(?<![A-Za-z_])" + re.escape(name) + r"(?![A-Za-z0-9_])", re.I | re.A)


def account_of_run():
    for var in ("USER", "LOGNAME"):
        if os.environ.get(var):
            return os.environ[var]
    try:
        import pwd
        return pwd.getpwuid(os.getuid()).pw_name
    except (ImportError, KeyError, OSError):
        return ""

# The names the tree uses as a home's example, read from a run over it (DESIGN 1182), compared in lower case: a
# placeholder (me, you, user, username, someone), a made-up person (alice, bob, ann, ada), a test's own home
# (sgcl, sgcl-test-home, fuzz, u, f, x; up and v in the SFTP server's binary fuzz seeds), the TOML
# specification's example (nodejs), the keys of a JSON pointer that starts at a field named home (city, zip) and the
# account of a simulated machine (sim, /home/sim: sim::machine_options' default, DESIGN 1585). A real account's name
# is never added here: it is fixed.
PLACEHOLDERS = frozenset(("me", "you", "user", "username", "someone", "alice", "bob", "ann", "ada", "sgcl",
                          "sgcl-test-home", "fuzz", "u", "f", "x", "nodejs", "city", "zip", "up", "v", "sim"))
# The directories of the system under a home's root, no account
SYSTEM_HOMES = frozenset(("shared", "public", "default", "guest", "all"))

NAME = r"([A-Za-z0-9._-]+)"
# a home at the start of an absolute path: after the start, a space, a quote, a = or a scheme's slashes (file:///),
# or right after a one-letter option at the start of a word (-I/Users/x, -L/home/x; a drive also after /I, as MSVC
# spells it), never after a host or a directory (example.com/home/x, a/home/x)
OPTION = r"(?<=(?<![\w-])-[A-Za-z])"
HOME = re.compile(r"(?:(?<![\w.%~$/-])|" + OPTION + r")/+(?:Users|home)/" + NAME)
WINDOWS_HOME = re.compile(r"(?:(?<![A-Za-z0-9])|(?<=(?<![\w-])[-/][A-Za-z]))[A-Za-z]:[\\/]+Users[\\/]+" + NAME, re.I)
HARNESS = re.compile(r"(?<![\w.-])(?:/private)?/tmp/claude-[\w.-]+|(?<![\w-])\.claude/projects/[\w.-]+")
REFERENCE = re.compile(r"(?<![\w./@-])[A-Za-z0-9][\w.-]*/[\w.-]+#[1-9]\d*(?!\w)")
ADDRESS = re.compile(r"(?:github\.com|gitlab\.com|gitlab(?:\.[\w-]+)+)/[\w.-]+/[\w.-]+(?:/[\w.-]+)*?/(?:-/)?"
                     r"(?:issues|pull|pulls|merge_requests|discussions)/\d+", re.I)
BARE = re.compile(r"(?<![\w&#])#\d+(?!\w)")
GH = re.compile(r"(?<![\w-])GH-\d+(?!\w)", re.I)
# The lines the expressions read: those holding one of these words in any case (RULES section 5 "Fast paths": the
# search lets through a superset of what the expressions accept, some of which ignore case), and for Y2 a # before a
# digit. A text is searched by str.find over its lower-case copy, which runs at memory speed, when that copy keeps every
# offset (its length equal: no character became two, as U+0130 does); any other text by one case-blind expression of
# the same words. The expressions then run over the candidate lines alone.
HOME_WORDS = ("users", "/home/", "/tmp/claude-", ".claude/projects/")
HOST_WORDS = ("github", "gitlab")
STRICT_WORDS = ("gh-",)
HASH_NUMBER = re.compile(r"#\d")
WORDS_ANY_CASE = {strict: re.compile("|".join(re.escape(w) for w in HOME_WORDS + HOST_WORDS + (STRICT_WORDS if strict
                                                                                                    else ())), re.I)
                  for strict in (False, True)}

MARK_WORDS = "lint-public-text" + ": ok"
MARK_RE = re.compile(r"(?://|#|/\*|<!--|--|;)\s*lint-public-text:\s*ok\b(.*)$")
COMMENT_LEADERS = ("//", "#", "/*", "*", "<!--", "--", ";")


def home_findings(text):
    """[(offset, what)] of Y1 in a text."""
    out = []
    for m in HOME.finditer(text):
        if private_name(m.group(1)):
            out.append((m.start(), "a home directory with an account's name: %s" % m.group(0)))
    for m in WINDOWS_HOME.finditer(text):
        if private_name(m.group(1)):
            out.append((m.start(), "a home directory with an account's name: %s" % m.group(0)))
    for m in HARNESS.finditer(text):
        out.append((m.start(), "a directory of the agents' harness: %s" % m.group(0)))
    return out


# The steps of account_findings' walk (the spans of homes and the name's matches it passes), summed over a run: the
# test reads it to hold the walk linear (DESIGN 1193, the review's R1)
WORK = {"y3_steps": 0}


def account_findings(text, binary=False):
    """[(offset, what)] of Y3 in a text: the account's name as a word of its own, outside a home path (Y1's); in a
    binary file's run a digit may stand before it. One walk of the two lists in order: the home spans sorted by
    their start (the two expressions' lists merged), the name's matches in the order they are found; a match lies
    in a home when the farthest end of the spans starting at or before it is past it. O(n log n) in the text, however
    many names and homes one line holds."""
    rx = ACCOUNT["rx_binary" if binary else "rx"]
    if rx is None:
        return []
    homes = sorted((m.start(), m.end()) for r in (HOME, WINDOWS_HOME) for m in r.finditer(text))
    out = []
    j, reach = 0, -1
    for m in rx.finditer(text):
        at = m.start()
        while j < len(homes) and homes[j][0] <= at:
            reach = max(reach, homes[j][1])
            j += 1
        WORK["y3_steps"] += 1
        if at >= reach:
            out.append((at, "the name of the account running the tool, as a word of its own"))
    WORK["y3_steps"] += j
    return out


def private_name(name):
    n = name.lower()
    return not (n.strip(".") == "" or n in PLACEHOLDERS or n in SYSTEM_HOMES)


def reference_findings(text, strict):
    """[(offset, what)] of Y2 in a text; strict adds a bare #N and GH-N (a commit's description)."""
    out = []
    taken = []
    for m in ADDRESS.finditer(text):
        out.append((m.start(), "an address of an outside issue or pull request: %s" % m.group(0)))
        taken.append((m.start(), m.end()))
    for m in REFERENCE.finditer(text):
        out.append((m.start(), "a reference to an outside issue: %s (spell it in words)" % m.group(0)))
        taken.append((m.start(), m.end()))
    if strict:
        for m in BARE.finditer(text):
            if not any(a <= m.start() < b for a, b in taken):
                out.append((m.start(), "a bare %s, which the code host links to an issue of the repository" % m.group(0)))
        for m in GH.finditer(text):
            out.append((m.start(), "%s, which the code host links to an issue of the repository" % m.group(0)))
    return out


def candidate_lines(text, strict):
    """{offset of a line's start: offset of its end} of the lines holding a word the expressions start from."""
    spans = {}

    def take(i):
        a = text.rfind("\n", 0, i) + 1
        b = text.find("\n", i)
        b = len(text) if b < 0 else b
        spans[a] = b
        return b

    low = text.lower()
    if len(low) == len(text):   # one character for one: the offsets of the text
        for w in HOME_WORDS + HOST_WORDS + (STRICT_WORDS if strict else ()):
            i = low.find(w)
            while i >= 0:
                i = low.find(w, take(i))
    else:
        words, pos = WORDS_ANY_CASE[strict], 0
        while True:
            m = words.search(text, pos)
            if not m:
                break
            pos = take(m.start())
    if ACCOUNT["rx"] is not None and not strict:
        if len(low) == len(text):
            i = low.find(ACCOUNT["name"])
            while i >= 0:
                i = low.find(ACCOUNT["name"], take(i))
        else:
            pos = 0
            while True:
                m = ACCOUNT["rx"].search(text, pos)
                if not m:
                    break
                pos = take(m.start())
    pos = 0
    while True:
        m = HASH_NUMBER.search(text, pos)
        if not m:
            break
        pos = take(m.start())
    return spans


def findings_of(text, strict=False):
    """[(code, line, what)], one per code and line, in the order of the lines."""
    out = []
    line, at = 1, 0
    for a, b in sorted(candidate_lines(text, strict).items()):
        line += text.count("\n", at, a)
        at = a
        piece = text[a:b]
        for code, found in (("Y1", home_findings(piece)), ("Y2", reference_findings(piece, strict)),
                            ("Y3", [] if strict else account_findings(piece))):
            if found:
                out.append((code, line, min(found)[1]))
    out.sort(key=lambda f: (f[1], f[0]))
    return out


def marks_of(lines):
    """{line: reason} of the marks in a file."""
    marks = {}
    for n, line in enumerate(lines, 1):
        m = MARK_RE.search(line)
        if m:
            reason = m.group(1).strip()
            for closer in ("-->", "*/"):
                if reason.endswith(closer):
                    reason = reason[:-len(closer)].strip()
            marks[n] = reason
    return marks


def reason_holds_finding(reason):
    """A mark's reason that spells a finding would accept itself: such a mark is bad and covers nothing. Y3 does not
    count: whether a reason holds the account's name depends on who runs the tool, and the mark's own line reports
    Y3 anyway (no mark covers it)."""
    return any(code not in ACCOUNT_CODES for code, _, _ in findings_of(reason, strict=False))


def marks_reach(lines, marks, finding_lines):
    """{line of findings: line of the mark covering them}. A good mark (a reason, no finding in it) covers one line:
    its own when that line holds a finding; else, when its line is a comment line, the first line below it that holds
    a finding, passing over comment lines without one (the rest of the comment); never a second line. Each further
    finding needs its own mark: a run of lines that only start like a comment (a Markdown list or heading, #define,
    *p) is no comment that one mark may cover."""
    reach = {}
    for k, reason in marks.items():
        if not reason or reason_holds_finding(reason):
            continue
        if k in finding_lines:
            reach[k] = k
        elif lines[k - 1].strip().startswith(COMMENT_LEADERS):
            j = k + 1
            while j <= len(lines):
                if j in finding_lines:
                    reach.setdefault(j, k)
                    break
                if not lines[j - 1].strip().startswith(COMMENT_LEADERS):
                    break
                j += 1
    return reach


def binary_hash(what):
    """The baseline's hash of a binary file's finding: of its text (what the finding line names), no line there."""
    return hashlib.sha256(("binary\0" + what).encode("ascii", "backslashreplace")).hexdigest()[:16]


def collapsed_hash(line):
    return hashlib.sha256(" ".join(line.split()).encode("utf-8", "surrogateescape")).hexdigest()[:16]


# ---------------------------------------------------------------- the files

def tracked(root):
    """[(path, mode)] of the index, or None when root is not the top of a git work tree."""
    try:
        top = subprocess.run(["git", "-C", root, "rev-parse", "--show-toplevel"], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, check=False)
        if top.returncode != 0 or os.path.realpath(top.stdout.decode().strip()) != os.path.realpath(root):
            return None
        p = subprocess.run(["git", "-C", root, "ls-files", "-s", "-z"], stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, check=False)
    except OSError:
        return None
    if p.returncode != 0:
        return None
    out = []
    for entry in p.stdout.split(b"\0"):
        if not entry:
            continue
        meta, _, path = entry.partition(b"\t")
        mode = meta.split(b" ", 1)[0].decode()
        rel = path.decode("utf-8", "surrogateescape")
        if out and out[-1][0] == rel:
            continue   # the stages of a conflict list a path more than once
        out.append((rel, mode))
    return out


def read_tracked(root, rel, mode):
    """The text of a tracked file (a str), its bytes when it is binary, None for a submodule or a file gone from the
    work tree."""
    full = os.path.join(root, rel)
    if mode == "160000":
        return None
    try:
        if mode == "120000" or os.path.islink(full):
            return os.readlink(full)
        with open(full, "rb") as f:
            data = f.read()
    except OSError:
        return None
    if b"\0" in data[:8192]:
        return data
    return data.decode("utf-8", "surrogateescape")


# A binary file: the runs of printable ASCII bytes (and tabs) that hold a word of the search, each read as a line;
# a run longer than BINARY_RUN bytes is read from BINARY_RUN bytes before the word (its start no start of a path)
NOT_PRINTABLE = re.compile(rb"[^\t\x20-\x7e]")
BINARY_RUN = 4096
BINARY_WORDS = tuple(w.encode() for w in HOME_WORDS + HOST_WORDS)
HASH_NUMBER_BYTES = re.compile(rb"#\d")


def binary_runs(data, low, words, hash_number):
    """[[start, end]] of the printable runs holding one of words (and a # before a digit where hash_number), each from
    at most BINARY_RUN bytes before its word, merged where they overlap: each byte read once, a finding counted once
    however many words lead to its run."""
    runs = {}

    def take(i):
        m = NOT_PRINTABLE.search(data, i)
        b = m.start() if m else len(data)
        a = i
        while a > 0 and i - a < BINARY_RUN and not NOT_PRINTABLE.match(data, a - 1):
            a -= 1
        runs[a] = max(runs.get(a, a), b)
        return max(b, i + 1)

    for w in words:
        i = low.find(w)
        while i >= 0:
            i = low.find(w, take(i))
    pos = 0
    while hash_number:
        m = HASH_NUMBER_BYTES.search(data, pos)
        if not m:
            break
        pos = take(m.start())
    merged = []
    for a, b in sorted(runs.items()):
        if merged and a <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    return merged


def binary_findings(data):
    """[(code, offset of the first, what, times)] of a binary file, one per code and finding's text, in the order of
    the bytes; what names the finding as a text file's line does, and no other byte of the file. Y3 reads runs of its
    own, started by the account's name alone: where Y1's and Y2's runs start, and so what they report and the digest
    of a baseline row, is the same under every account and with Y3 off (DESIGN 1193, the review's D2)."""
    low = data.lower()   # ASCII alone: every offset kept
    pieces = [(a, b, (("Y1", home_findings), ("Y2", lambda t: reference_findings(t, False))))
              for a, b in binary_runs(data, low, BINARY_WORDS, True)]
    if ACCOUNT["rx"] is not None:
        pieces += [(a, b, (("Y3", lambda t: account_findings(t, binary=True)),))
                   for a, b in binary_runs(data, low, (ACCOUNT["name"].encode(),), False)]
    seen = collections.OrderedDict()
    for a, b, readers in sorted(pieces, key=lambda p: p[0]):
        piece = data[a:b].decode("ascii")
        for code, read in readers:
            found = read(piece)
            for off, what in sorted(found):
                key = (code, what)
                if key in seen:
                    seen[key][1] += 1
                else:
                    seen[key] = [a + off, 1]
    return [(code, at, what, n) for (code, what), (at, n) in seen.items()]


def read_baseline(path):
    entries, notes = collections.Counter(), {}
    if not os.path.exists(path):
        return entries, notes
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t", 3)
            if len(parts) >= 3:
                key = tuple(parts[:3])
                entries[key] += 1
                if len(parts) == 4:
                    notes[key] = parts[3]
    return entries, notes


def write_baseline(path, keys, notes):
    with open(path, "w", encoding="utf-8") as f:
        f.write("# The findings of tools/lint_public_text.py frozen: a run passes over them (DESIGN 1182).\n")
        f.write("# One row per finding: code, file and the first 16 hexadecimal digits of the SHA-256 of its line, white\n")
        f.write("# space collapsed (in a binary file: of the finding's text after the word binary), tab-separated, so\n")
        f.write("# this public file never spells what it freezes; a row may end in a tab and a note, which\n")
        f.write("# --update-baseline keeps. A fix leaves its row to --update-baseline.\n")
        for k in sorted(keys.elements()):
            f.write("\t".join(k) + (("\t" + notes[k]) if k in notes else "") + "\n")


# ---------------------------------------------------------------- the runs

def check_message(path):
    try:
        if path == "-":
            text = sys.stdin.buffer.read().decode("utf-8", "surrogateescape")
        else:
            with open(path, "rb") as f:
                text = f.read().decode("utf-8", "surrogateescape")
    except OSError as e:
        print("lint_public_text: cannot read the message %s: %s" % (path, e), file=sys.stderr)
        return 2
    found = findings_of(text, strict=True)
    for code, line, what in found:
        print("%s:%d: error: lint-public-text %s: %s" % (path, line, code, what))
    print("lint_public_text: the message %s: %d findings" % (path, len(found)))
    return 1 if found else 0


USAGE = ("usage: tools/lint_public_text.py [--root TREE] [--gate] [--baseline FILE] [--update-baseline] [--baselined] "
         "[--no-info] [--list-codes] [--account NAME] [--message FILE] [PATH ...]")


def under(rel, paths):
    for p in paths:
        if p in ("", ".") or rel == p or rel.startswith(p.rstrip("/") + "/"):
            return True
    return False


def main(argv):
    root = os.path.dirname(HERE)
    paths, baseline_path, message = [], None, None
    gate_given = update = show_baselined = no_info = False
    account = None
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in ("--root", "--baseline", "--message", "--account"):
            if i + 1 >= len(argv):
                print(USAGE, file=sys.stderr)
                return 2
            v = argv[i + 1]
            if a == "--root":
                root = os.path.abspath(v)
            elif a == "--baseline":
                baseline_path = os.path.abspath(v)
            elif a == "--account":
                account = v
            else:
                message = v
            i += 2
            continue
        if a == "--gate":
            gate_given = True   # no effect on the kinds (Y1 and Y2 gate codes, Y3's kind --account's); an older command line works
        elif a == "--update-baseline":
            update = True
        elif a == "--baselined":
            show_baselined = True
        elif a == "--no-info":
            no_info = True
        elif a == "--list-codes":
            for c, meaning in CODES.items():
                print("%-3s %s%s" % (c, meaning, " (a gate code under --account NAME, else information)"
                                     if c in ACCOUNT_CODES else ""))
            return 0
        elif a.startswith("-") and a != "-":
            print(USAGE, file=sys.stderr)
            return 2
        else:
            paths.append(a)
        i += 1
    set_account(account if account is not None else account_of_run())
    if account is not None and account.strip():
        if ACCOUNT["off"]:
            # a gate asked for by name and silently off would pass anything: refuse the call (DESIGN 1225)
            print("lint_public_text: --account: Y3 cannot read this name (%s): give another, or --account '' to turn "
                  "Y3 off" % ACCOUNT["off"], file=sys.stderr)
            return 2
        ACCOUNT["gate"] = True
    if message is not None:
        if paths or update or gate_given:
            print("lint_public_text: --message checks one text alone (no PATH, --gate or --update-baseline)", file=sys.stderr)
            return 2
        return check_message(message)
    whole = not paths
    if update and not whole:
        print("lint_public_text: --update-baseline needs the whole tree (no PATH)", file=sys.stderr)
        return 2
    started = time.monotonic()
    index = tracked(root)
    if index is None:
        print("lint_public_text: %s is not the top of a git work tree: nothing lists its tracked files" % root, file=sys.stderr)
        return 77
    rels = [os.path.normpath(p).replace(os.sep, "/") for p in paths]
    rels = ["" if r == "." else r for r in rels]
    for p, r in zip(paths, rels):
        if os.path.isabs(r) or r == ".." or r.startswith("../"):
            print("%s: error: a path outside the tree %s (give it relative to the root, inside it)" % (p, root), file=sys.stderr)
            return 2
        if not os.path.exists(os.path.join(root, r)):
            print("%s: error: no such file or directory under %s" % (p, root), file=sys.stderr)
            return 2
    baseline_path = baseline_path or os.path.join(root, BASELINE_NAME)
    frozen, notes = read_baseline(baseline_path)
    remaining = collections.Counter(frozen)
    current = collections.Counter()
    new, baselined, marked, info, bad = [], [], [], [], []
    account_new = []   # Y3 under --account: errors, never frozen, so --update-baseline does not clear them
    per_code, per_top = collections.Counter(), collections.Counter()
    read = binary = 0
    for rel, mode in index:
        if rel in EXEMPT or (rels and not under(rel, rels)):
            continue
        text = read_tracked(root, rel, mode)
        if text is None:
            continue
        read += 1
        if isinstance(text, bytes):
            binary += 1
            for code, at, what, times in binary_findings(text):
                per_code[code] += 1
                per_top[(code, rel.split("/", 1)[0] if "/" in rel else ".")] += 1
                said = "%s (a binary file, at byte %d%s)" % (what, at, ", %d times" % times if times > 1 else "")
                if code in ACCOUNT_CODES:
                    (account_new if ACCOUNT["gate"] else info).append((rel, None, code, said))
                    continue
                key = (code, rel, binary_hash(what))
                current[key] += 1
                if remaining[key] > 0:
                    remaining[key] -= 1
                    baselined.append((rel, None, code, said))
                else:
                    new.append((rel, None, code, said))
            continue
        found = findings_of(text)
        has_mark = MARK_WORDS in text or "lint-public-text:" in text
        if not found and not has_mark:
            continue
        lines = text.split("\n")
        marks = marks_of(lines) if has_mark else {}
        covered = set()
        reach = marks_reach(lines, marks, {f[1] for f in found if f[0] not in ACCOUNT_CODES}) if marks else {}
        for code, line, what in found:
            per_code[code] += 1
            per_top[(code, rel.split("/", 1)[0] if "/" in rel else ".")] += 1
            if code in ACCOUNT_CODES:   # no mark, no baseline (DESIGN 1225)
                (account_new if ACCOUNT["gate"] else info).append((rel, line, code, what))
                continue
            k = reach.get(line)
            if k is not None:
                covered.add(k)
                marked.append((rel, line, code, what))
                continue
            key = (code, rel, collapsed_hash(lines[line - 1] if line <= len(lines) else ""))
            current[key] += 1
            if remaining[key] > 0:
                remaining[key] -= 1
                baselined.append((rel, line, code, what))
            else:
                new.append((rel, line, code, what))
        for k, reason in sorted(marks.items()):
            if not reason:
                bad.append((rel, k, "a lint-public-text mark without its reason (the mark's words, then the reason)"))
            elif reason_holds_finding(reason):
                bad.append((rel, k, "a lint-public-text mark whose reason holds a finding (it would accept itself)"))
            elif k not in covered and whole:
                bad.append((rel, k, "a lint-public-text mark with no finding on its line or the first finding line below its comment"))
    elapsed = time.monotonic() - started
    if update:
        write_baseline(baseline_path, current, notes)
        print("lint_public_text: baseline written, %d entries (%s)" % (sum(current.values()), os.path.relpath(baseline_path, root)))
        new = []
    new = new + account_new

    def where(rel, line):
        return rel if line is None else "%s:%d" % (rel, line)

    for rel, line, code, what in new:
        print("%s: error: lint-public-text %s: %s" % (where(rel, line), code, what))
    for rel, line, what in bad:
        print("%s:%d: error: %s" % (rel, line, what))
    if not no_info:
        for rel, line, code, what in info:
            print("%s: info: lint-public-text %s: %s" % (where(rel, line), code, what))
    if show_baselined:
        for rel, line, code, what in baselined:
            print("%s: baselined: lint-public-text %s: %s" % (where(rel, line), code, what))
    if whole and not update:
        for (code, rel, digest), v in sorted(remaining.items()):
            if v > 0:
                print("%s: note: baseline entry of %s matches nothing any more (fixed: run --update-baseline): %s" % (rel, code, digest))
    if ACCOUNT["off"]:
        print("lint_public_text: Y3 off: %s" % ACCOUNT["off"])
    print("lint_public_text: %d files (%d binary) in %.2f s, %d new, %d baselined, %d marked, %d information, %d bad marks; per code: %s; per directory: %s; Y3 %s" % (
        read, binary, elapsed, len(new), len(baselined), len(marked), len(info), len(bad),
        " ".join("%s %d" % (c, per_code[c]) for c in CODES if per_code[c]) or "none",
        " ".join("%s %s/ %d" % (c, t, n) for (c, t), n in sorted(per_top.items())) or "none",
        "off" if ACCOUNT["off"] else "gate" if ACCOUNT["gate"] else "information"))
    return 1 if (new or bad) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
