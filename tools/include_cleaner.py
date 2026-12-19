#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Unused and missing includes of sgcl/ and src/, decided by clang-include-cleaner (DESIGN 1020, 1097).

RULES section 5: a header includes only what its inline code and API need,
and compiles alone. header_budget.py checks the second half; this tool the
first, and the other side of it: a name a file uses is included by the file
itself, never reached through another header by chance.

Every header of sgcl/ and src/ is analysed as its own main file (as a
header, -x c++-header, so that its #pragma once holds when an include cycle
reaches it again), and every unit (.cpp) of src/, by clang-include-cleaner
(LLVM's clang-tools-extra; by default the one beside the agents' clang,
/opt/homebrew/opt/llvm/bin, or $SGCL_INCLUDE_CLEANER) with the library's
flags: `-std=gnu++20 -I<root> -DNDEBUG` and the build's compiler flags
(--cxx-flags, the SGCL_TOOL_CXX_FLAGS of CMake: under tools/brew_clang.cmake
the system's libc++ and its SDK). Every unit of the library target has these
flags and no other (its compile database: one set for all of them), so one
command line serves headers and units alike; the files of sgcl::sim (sgcl/sim/,
src/sim/, sgcl/sim.h) add -DSGCL_SIMULATION=1, the variant they belong to. A
file a generator of tools/ writes whole is not read: its includes are the
generator's (generators_check.py holds the file to the generator's output).

What it decides, and what not:

  decides   an include of a header of the repository (sgcl/, src/) and of a
            standard library header (C++ and C), removed when the file uses
            nothing of it, added when the file uses a name it reaches only
            through another header
  leaves    a platform header (POSIX, Mach, Windows, intrinsics, frameworks):
            its uses lie often in a branch of #if this machine does not
            compile (Windows, Linux, x86), where the tool cannot see them; a
            libc++ internal header (<__...>), which is never named
  honours   `// IWYU pragma: keep` (the line stays whatever the tool sees)
            and `// IWYU pragma: export` (the line stays, and what it
            includes counts as included by the file: an umbrella), and
            `// IWYU pragma: no_include <x>` on a line of its own (x is never
            added to the file: a lighter header of the file declares the
            name, as <memory> declares std::hash without <functional>'s
            4000 lines; clang-include-cleaner itself does not read it); each
            pragma of the tree carries its reason on its line

A macro the file's own #if, #elif, #ifdef or #ifndef tests is a use of the
header that defines it (the first definition the preprocessor meets), which
clang-include-cleaner does not count: without it a removal turns a branch
silently, and a layout or an ABI with it (sgcl/crypto/detail/paths.h's
SGCL_CRYPTO_LAYOUT_ARM64 decides the AES keys' layout). Such a header is
never removed, and added where the file reaches it through another one; only
headers of the repository and the standard library's (<version>'s feature-test
macros) are named, a macro of the command line or the compiler none. A
placement new-expression (`::new (p) T(...)`, `new (std::nothrow) T`) is a
use of <new> by the same rule, which clang-include-cleaner does not count
either: <new> is never removed from such a file and added where it reaches
<new> through another header (`operator new(...)`, a comment and a string
literal are none).

Six configurations are analysed: the gate's (arm64, C++20, NDEBUG), the
build with assertions (no NDEBUG), x86-64 (a syntax check, nothing built),
C++23, the simulation variant (SGCL_SIMULATION=1) and the library's other
variants together (the portable paths, the diagnostics, the log level 3, the
shared library). --check runs the gate's alone; --fix all six (--configs gate keeps it to one): an include is
removed only when every configuration that compiles the file finds it
unused, and added when the gate's wants it. One the gate finds unused and
another needs (code under `#ifndef NDEBUG`, in an assertion's argument, an x86,
a C++23, a simulation or a variant's branch) is not removed but marked `// IWYU pragma:
keep (needed by <the configurations>)`; so is every include the gate's
configuration would remove from a file another configuration does not
compile alone (it cannot say the include is unused there). An include only the
build with assertions, the simulation or the variants want is added with that
mark (an assertion's argument, which reaches its header through another file
today, loses it when that file's include goes); one only x86-64 or C++23 wants
is listed as a note and not added: it is the need of a branch (an x86 path, a
C++23 form), which at the top of the file every configuration would pay.

The fixes are spelled in the tree's form (RULES section 5, lint_rules_grep
I7): `#include <sgcl/core/slice.h>`, `#include <src/io/file_state.h>`,
`#include <cstdint>`; a header of the repository is added to the file's block
of repository includes, a standard one to its block of standard includes, each
where its name falls alphabetically among the lines it meets (the block is not
re-sorted); a file without such a block gets one, the repository's before the
standard's.

A finding is a candidate: a removal in a file with a branch of #if that this
machine does not compile (Windows, Linux, x86 outside the x86-64
configuration) is read by hand before it is applied, and an include such a
branch needs gets `keep` with its reason (--fix prints these files).

  tools/include_cleaner.py --check [PATH ...]       the gate: every removal and addition the tool
                                                    wants that the baseline does not hold
  tools/include_cleaner.py --fix [PATH ...]         rewrite the files
  tools/include_cleaner.py --update-baseline        freeze today's findings (the whole tree)
  tools/include_cleaner.py --check --changed BASE   the files of sgcl/ and src/ the tree changed since BASE (a
                                                    commit: the committed and uncommitted changes, the untracked
                                                    files git does not ignore, a deleted file left out) and every
                                                    file that includes directly a path the change names (a header,
                                                    a .inc, a file deleted or renamed away): a merge gate's run
                                                    over one package (package 1149)
  --root TREE          another tree (default: the tree of this script)
  --cleaner PATH       the clang-include-cleaner to run
  --cxx PATH           the clang++ that preprocesses for the macros (default: beside the cleaner)
  --cxx-flags FLAGS    the build's compiler flags (one string, as CMake's)
  --build DIR          the flags of a configured build directory instead: its CMAKE_CXX_FLAGS and, on macOS,
                       -isysroot with its CMAKE_OSX_SYSROOT, as CMakeLists.txt forms SGCL_TOOL_CXX_FLAGS
  --configs gate|all   the configurations (default: gate for --check, all for --fix)
  --memo DIR           with --check: a memo of every analysis keyed by what the file's analysis reads
                       (tools/unit_memo.py, DESIGN 1341: the cleaner's and the clang's binaries, the flags, the SDK,
                       every file the file's #include lines can reach with the hash of its content); an analysis
                       whose key holds a result is not run again, so a run over the whole tree is a run without the
                       memo, its closure followed where --changed reads the direct includers alone
  --memo-verify N      with --memo: analyse N files the memo answered again; a difference drops the memo, exit 2
  --baseline FILE      default tools/include_cleaner_baseline.txt
  -j N                 parallel analyses (default: the number of CPUs)

A PATH is a file or a directory relative to the root (or absolute inside it).
A finding is printed `path:line: remove <include>` or `path:line: add
<include>` (the line where it would be inserted). The baseline holds a
finding as `remove|add<TAB>path<TAB><include>`, without its line, so that an
edit above it does not move it; this package left it empty.

Exit status: 0 nothing new; 1 a finding the baseline does not hold, or a file
the gate's configuration does not compile alone; 2 a bad call (no tree, an
unknown option, no mode, a path that does not exist or lies outside the tree,
-j not a number of at least 1, --changed with a PATH or with a BASE that is
no commit, --build with --cxx-flags or of a directory without CMakeCache.txt,
--update-baseline with --changed); 77 no clang-include-cleaner (the ctest's
skip). A --changed run whose change holds no file the tool reads and no
path any such file includes exits 0.

What --changed does not see: a file that reaches a changed header only through
another header (an includer of an includer), whose missing include the change
may have made; the whole tree's --check (the ctest include_cleaner) at the
close of a stage reads it. The base is the branch's merge base, so the run
belongs in the branch's worktree: run on conservative-stack itself, the
merge base is HEAD and the change holds only what is not committed.
"""

import concurrent.futures
import os
import re
import shlex
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True   # no tools/__pycache__ left in the tree by a run of the gate
import unit_memo  # noqa: E402  (the memo of a unit's output, DESIGN 1341)

BASELINE_NAME = os.path.join("tools", "include_cleaner_baseline.txt")
DEFAULT_CLEANER = "/opt/homebrew/opt/llvm/bin/clang-include-cleaner"
TIMEOUT = 600   # one analysis of one file; the largest header takes a few seconds

# name, the flags it adds to the common ones, the reason a keep mark gives
CONFIGS = {
    "gate": (["-std=gnu++20", "-DNDEBUG"], None),
    "debug": (["-std=gnu++20"], "the build with assertions"),
    "x86": (["-std=gnu++20", "-DNDEBUG", "-arch", "x86_64"], "x86-64"),
    "cxx23": (["-std=gnu++23", "-DNDEBUG"], "C++23"),
    "sim": (["-std=gnu++20", "-DNDEBUG", "-DSGCL_SIMULATION=1"], "the simulation variant"),
    # the library's other variants (CMakeLists.txt: the portable paths, the diagnostics, the log levels, whose
    # tests are all `>= n` or `> 0`, the shared library), all at once: each tests its own setting
    "variants": (["-std=gnu++20", "-DNDEBUG", "-DSGCL_CRYPTO_PORTABLE", "-DSGCL_HASH_PORTABLE", "-DSGCL_CODEC_PORTABLE",
                  "-DSGCL_TIME_NO_SYSTEM_ZONEINFO", "-DSGCL_DIAGNOSTICS=1", "-DSGCL_LOG_PRINT_LEVEL=3", "-DSGCL_SHARED",
                  "-DSGCL_BUILDING_LIBRARY"], "the library's portable, diagnostic, logging or shared variant"),
}

# The standard library's headers: C++ (C++23's included) and C's, in both spellings
STD_HEADERS = set("""
algorithm any array atomic barrier bit bitset charconv chrono codecvt compare complex concepts condition_variable
coroutine deque exception execution expected filesystem flat_map flat_set format forward_list fstream functional
future generator initializer_list iomanip ios iosfwd iostream istream iterator latch limits list locale map mdspan
memory memory_resource mutex new numbers numeric optional ostream print queue random ranges ratio regex
scoped_allocator semaphore set shared_mutex source_location span spanstream sstream stack stacktrace stdexcept
stdfloat stop_token streambuf string string_view strstream syncstream system_error thread tuple type_traits
typeindex typeinfo unordered_map unordered_set utility valarray variant vector version
cassert cctype cerrno cfenv cfloat cinttypes ciso646 climits clocale cmath csetjmp csignal cstdarg cstdbool cstddef
cstdint cstdio cstdlib cstring ctgmath ctime cuchar cwchar cwctype
assert.h ctype.h errno.h fenv.h float.h inttypes.h iso646.h limits.h locale.h math.h setjmp.h signal.h stdalign.h
stdarg.h stdatomic.h stdbool.h stddef.h stdint.h stdio.h stdlib.h string.h tgmath.h time.h uchar.h wchar.h wctype.h
""".split())

INCLUDE_RE = re.compile(r'^(\s*#\s*include\s*)([<"])([^>"]+)[>"](.*)$')
COND_OPEN_RE = re.compile(r'^\s*#\s*(if|ifdef|ifndef)\b')
COND_CLOSE_RE = re.compile(r'^\s*#\s*endif\b')
# a branch of #if this machine does not compile: Windows, Linux and the BSDs, x86 (outside its configuration)
PLATFORM_BRANCH_RE = re.compile(r'^\s*#\s*(if|ifdef|ifndef|elif)\b.*\b(_WIN32|_WIN64|_MSC_VER|__linux__|__ANDROID__|'
                                r'__FreeBSD__|__OpenBSD__|__NetBSD__|__unix__|__MINGW32__|__CYGWIN__)\b')
REMOVE_RE = re.compile(r'^- ([<"])([^>"]+)[>"] @Line:(\d+)$')
ADD_RE = re.compile(r'^\+ ([<"])([^>"]+)[>"]$')


def kind_of(name):
    """repo, std, or platform (left to the program's author)"""
    if name.startswith(("sgcl/", "src/", "tests/")):
        return "repo"
    if name in STD_HEADERS:
        return "std"
    return "platform"


def decided(name):
    return kind_of(name) in ("repo", "std")


# The umbrellas the generators write whole, without a line that says so (tools/cldr_tables.py,
# dictionary_tables.py, unicode_tables.py)
GENERATED_UMBRELLAS = {"sgcl/txt/names/all.h", "sgcl/txt/spell/all.h", "sgcl/txt/dictionaries/all.h",
                       "sgcl/txt/encodings/all.h", "sgcl/txt/collation/all.h"}


def generated(root, rel):
    """A file a generator of tools/ writes whole: its includes are the generator's (generators_check.py compares
    the file with the generator's output byte for byte), so the tool neither checks nor fixes them. Known by the
    lines it starts with: "do not edit" with the generator's name (not a block "from here to" its end), or the
    head of the tables tools/table_split.py moves into the library."""
    if rel in GENERATED_UMBRELLAS:
        return True
    try:
        with open(os.path.join(root, rel), encoding="utf-8") as f:
            head = "".join(f.readline() for _ in range(25))
    except (OSError, UnicodeDecodeError):
        return False
    if re.search(r"do not\s+edit", head, re.I) and "tools/" in head and "from here to" not in head:
        return True
    return bool(re.search(r"^// (The data of \S+ \(DESIGN 571: constant data|The tables of \S+ \(DESIGN 570: )"
                          r"|^// the arrays are declared here, defined in ", head, re.M))


def collect(root, paths):
    """The files the tool reads: headers of sgcl/ and src/, units of src/"""
    def wanted(rel):
        top = rel.split("/", 1)[0]
        if top not in ("sgcl", "src"):
            return False
        return (rel.endswith(".h") or (top == "src" and rel.endswith(".cpp"))) and not generated(root, rel)
    out = []
    for p in paths or ["sgcl", "src"]:
        full = p if os.path.isabs(p) else os.path.join(root, p)
        full = os.path.normpath(full)
        if not full.startswith(root + os.sep) and full != root:
            print("include_cleaner: %s lies outside the tree %s" % (p, root), file=sys.stderr)
            sys.exit(2)
        if os.path.isfile(full):
            rel = os.path.relpath(full, root).replace(os.sep, "/")
            if wanted(rel):
                out.append(rel)
        elif os.path.isdir(full):
            for dp, dns, fns in os.walk(full):
                dns.sort()
                for fn in sorted(fns):
                    rel = os.path.relpath(os.path.join(dp, fn), root).replace(os.sep, "/")
                    if wanted(rel):
                        out.append(rel)
        else:
            print("include_cleaner: no such path: %s" % p, file=sys.stderr)
            sys.exit(2)
    return sorted(set(out))


COND_RE = re.compile(r'^\s*#\s*(if|elif|ifdef|ifndef|elifdef|elifndef)\b(.*)$')
NOT_MACROS = {"defined", "__has_include", "__has_include_next", "__has_builtin", "__has_feature", "__has_attribute",
              "__has_cpp_attribute", "__has_extension", "__has_warning", "__is_identifier", "true", "false"}


def tested_macros(lines):
    """The names the file's own #if, #elif, #ifdef and #ifndef lines test (an include guard aside)"""
    names, guard = set(), None
    for i, l in enumerate(lines):
        m = COND_RE.match(l)
        if not m:
            continue
        expr = re.sub(r'//.*$|/\*.*?\*/', '', m.group(2))
        expr = re.sub(r'"[^"]*"|<[^>]*>', '', expr) if "__has_include" in expr else expr
        if guard is None and m.group(1) == "ifndef" and i + 1 < len(lines) and \
                re.match(r'^\s*#\s*define\s+' + re.escape(expr.strip()) + r'\s*$', lines[i + 1]):
            guard = expr.strip()
            continue
        guard = guard or ""
        names |= {n for n in re.findall(r'\b[A-Za-z_]\w*\b', expr) if n not in NOT_MACROS}
    return names


def macro_providers(cxx, root, rel, lang, flags):
    """The headers that define the macros the file's conditionals test: an #if, #ifdef or `defined` of a macro is a
    use of the header defining it, which clang-include-cleaner does not count (a removal would turn the branch
    silently, a layout with it). Read from the preprocessor's -dD output: the file that first defines each name;
    only headers of the repository and the standard library's (<version>'s feature-test macros) are named."""
    path = os.path.join(root, rel)
    tested = tested_macros(read_lines(path))
    if not tested:
        return set()
    try:
        r = subprocess.run([cxx, "-E", "-dD", "-x", lang, "-I" + root] + flags + [path], cwd=root, capture_output=True,
                           text=True, timeout=TIMEOUT)
    except subprocess.TimeoutExpired:
        return set()
    if r.returncode != 0:
        return set()
    std_dirs = [os.path.normpath(flags[i + 1]) for i, f in enumerate(flags[:-1]) if f == "-isystem"]
    definer, cur = {}, None
    for l in r.stdout.split("\n"):
        if l.startswith("# "):
            m = re.match(r'^# \d+ "([^"]+)"', l)
            if m:
                cur = m.group(1)
            continue
        if l.startswith("#define "):
            m = re.match(r'^#define ([A-Za-z_]\w*)', l)
            if m and m.group(1) in tested and m.group(1) not in definer:
                definer[m.group(1)] = cur
    out = set()
    for name, f in definer.items():
        if not f or f.startswith("<") or os.path.normpath(f) == os.path.normpath(path):
            continue
        f = os.path.normpath(f)
        if f.startswith(root + os.sep):
            spelled = os.path.relpath(f, root).replace(os.sep, "/")
            if kind_of(spelled) == "repo":
                out.add(spelled)
            continue
        for d in std_dirs:
            if f.startswith(d + os.sep):
                spelled = os.path.relpath(f, d).replace(os.sep, "/")
                if kind_of(spelled) == "std":
                    out.add(spelled)
    return out


PLACEMENT_NEW_RE = re.compile(r'(?<![\w.>])new\s*\(')


def uses_placement_new(lines):
    """Whether the file holds a placement new-expression (`::new (p) T(...)`, `new (std::nothrow) T`): a use of
    <new>, which clang-include-cleaner does not count (it reports <new> unused where such an expression is its only
    use, and the file then reaches <new> only through another header). `operator new(...)`, a comment and a string
    literal are none."""
    text = "\n".join(lines)
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    text = re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', text)
    text = re.sub(r'\boperator\s+new\b', ' ', text)
    return bool(PLACEMENT_NEW_RE.search(text))


def sim_flags(rel):
    """The simulation's files are analysed in their variant"""
    return ["-DSGCL_SIMULATION=1"] if rel == "sgcl/sim.h" or rel.startswith(("sgcl/sim/", "src/sim/")) else []


def to_memo(result):
    """An analysis as the memo keeps it (JSON): the providers sorted"""
    ok, removals, additions, message, providers = result
    return {"ok": ok, "removals": [list(r) for r in removals], "additions": list(additions), "message": message,
            "providers": sorted(providers)}


def from_memo(value):
    return (value["ok"], [tuple(r) for r in value["removals"]], list(value["additions"]), value["message"],
            set(value["providers"]))


def analyse(cleaner, root, rel, flags, cxx=None):
    """One run: (ok, removals [(line, name)], additions [name], message, macro providers)"""
    # a header as a header: its #pragma once holds when an include cycle reaches it again
    lang = "c++-header" if rel.endswith(".h") else "c++"
    sim = sim_flags(rel)
    cmd = [cleaner, "--print=changes", os.path.join(root, rel), "--", "-x", lang, "-I" + root] + flags + sim
    try:
        r = subprocess.run(cmd, cwd=root, capture_output=True, text=True, timeout=TIMEOUT)
    except subprocess.TimeoutExpired:
        return False, [], [], "timed out after %d s" % TIMEOUT, set()
    removals, additions = [], []
    for line in r.stdout.splitlines():
        m = REMOVE_RE.match(line)
        if m:
            removals.append((int(m.group(3)), m.group(2)))
            continue
        m = ADD_RE.match(line)
        if m:
            additions.append(m.group(2))
    if r.returncode != 0:
        first = next((l for l in r.stderr.splitlines() if "error" in l), r.stderr.strip()[:300])
        return False, [], [], first, set()
    providers = macro_providers(cxx, root, rel, lang, flags + sim) if cxx else set()
    # a placement new-expression is a use of <new>, as a tested macro is of its header
    if uses_placement_new(read_lines(os.path.join(root, rel))):
        providers.add("new")
    return True, removals, additions, "", providers


def read_lines(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read().split("\n")


def include_lines(lines):
    """[(index, name, depth)] of the include lines, depth counted below a guard"""
    out, depth, guard = [], 0, False
    for i, l in enumerate(lines):
        if COND_OPEN_RE.match(l):
            # an include guard (#ifndef X / #define X before any code) does not count as a branch
            if not out and not guard and re.match(r'^\s*#\s*ifndef\s+(\w+)', l) and i + 1 < len(lines) and \
                    re.match(r'^\s*#\s*define\s+' + re.escape(re.match(r'^\s*#\s*ifndef\s+(\w+)', l).group(1)) + r'\b',
                             lines[i + 1]):
                guard = True
                continue
            depth += 1
        elif COND_CLOSE_RE.match(l):
            depth = max(0, depth - 1)
        m = INCLUDE_RE.match(l)
        if m:
            out.append((i, m.group(3), depth))
    return out


def insertion_index(lines, name):
    """Where an added include goes: (index of the line before which it is inserted, a blank line needed before/after)"""
    incs = include_lines(lines)
    top = [x for x in incs if x[2] == min((y[2] for y in incs), default=0)]
    groups = []   # runs of consecutive include lines at the top depth
    for i, n, _ in top:
        if groups and groups[-1][-1][0] == i - 1:
            groups[-1].append((i, n))
        else:
            groups.append([(i, n)])
    want = kind_of(name)

    def fits(g):
        kinds = {kind_of(n) for _, n in g}
        if want == "repo":
            return "repo" in kinds and kinds <= {"repo"}
        return "std" in kinds and "repo" not in kinds
    cands = [g for g in groups if fits(g)]
    if cands:
        g = max(cands, key=lambda g: (len(g), g[0][0]))
        for i, n in g:
            if n > name:
                return i, None
        return g[-1][0] + 1, None
    # no block of that kind: a new one, the repository's before the standard's
    if want == "std":
        if groups:
            return groups[-1][-1][0] + 1, "before"
    else:
        stdg = [g for g in groups if any(kind_of(n) == "std" for _, n in g)]
        if stdg:
            return stdg[0][0][0], "after"
        if groups:
            return groups[-1][-1][0] + 1, "before"
    # no include at all: after #pragma once (or the guard's #define), else after the leading comment
    for i, l in enumerate(lines):
        if re.match(r'^\s*#\s*pragma\s+once\b', l):
            return i + 1, "before"
    for i, l in enumerate(lines):
        if not l.startswith("//") and l.strip():
            return i, "after"
    return len(lines), "before"


def keep_mark(line, reason):
    m = INCLUDE_RE.match(line)
    rest = m.group(4).strip()
    head = line[:len(line) - len(m.group(4))]
    note = "// IWYU pragma: keep (%s)" % reason
    if rest.startswith("//"):
        note += "; " + rest[2:].strip()
    return head + "   " + note


NO_INCLUDE = re.compile(r'^\s*//\s*IWYU pragma:\s*no_include\s+([<"][^>"]+[>"])')


def no_includes(lines):
    """The headers the file's `// IWYU pragma: no_include <x> (reason)` lines refuse: never added to it"""
    return {m.group(1)[1:-1] for m in (NO_INCLUDE.match(l) for l in lines) if m}


def plan_file(rel, results, configs, lines=None):
    """From the configurations' results: removals [(line, name, keep_reason or None)], additions [(name, keep_reason)]"""
    gate = results.get("gate")
    if gate is None or not gate[0]:
        return None
    _, g_rem, g_add, _, g_macros = gate
    others = [(c, results[c]) for c in configs if c != "gate" and results.get(c) and results[c][0]]
    # a header whose macro the file's #if tests is used: never removed (in any configuration), added when not
    # included directly
    macro_users = set(g_macros)
    for _, r in others:
        macro_users |= r[4]
    # a configuration that does not compile the file cannot say an include is unused there: none is removed
    failed = [c for c in configs if c != "gate" and results.get(c) and not results[c][0]]
    removals = []
    for line, name in g_rem:
        if not decided(name) or name in macro_users:
            continue
        needed_by = [CONFIGS[c][1] for c, r in others if not any(n == name for _, n in r[1])]
        needed_by += ["%s (not decided: it does not compile the file alone)" % CONFIGS[c][1] for c in failed]
        removals.append((line, name, ", ".join(needed_by) or None))
    direct = {n for _, n, _ in include_lines(lines)} if lines is not None else set()
    refused = no_includes(lines) if lines is not None else set()
    wanted = list(g_add) + sorted(n for n in g_macros if n not in direct and n not in g_add)
    additions = [(n, None) for n in wanted if decided(n) and n not in refused
                 and not (rel.startswith("sgcl/") and n.startswith("src/"))]
    # what another configuration alone wants: the build with assertions, the simulation and the library's variants
    # compile what the gate's does on the same target and standard, so their wants are added with a keep mark (an
    # assertion's argument loses its header when another file's include goes); x86-64's and C++23's are the needs
    # of a branch (an x86 path, a C++23 form) that would cost every configuration at the top of the file: listed
    seen = {n for n, _ in additions}
    extra, noted = {}, {}
    for c, r in others:
        for n in r[2]:
            if decided(n) and n not in seen and n not in refused and not (rel.startswith("sgcl/") and n.startswith("src/")):
                (noted if c in ("x86", "cxx23") else extra).setdefault(n, []).append(CONFIGS[c][1])
    additions += [(n, "needed by " + ", ".join(cs)) for n, cs in sorted(extra.items())]
    return removals, additions, sorted((n, ", ".join(cs)) for n, cs in noted.items() if n not in extra)


def apply_plan(root, rel, removals, additions):
    path = os.path.join(root, rel)
    lines = read_lines(path)
    for line, name, keep in sorted(removals, reverse=True):
        i = line - 1
        m = INCLUDE_RE.match(lines[i]) if 0 <= i < len(lines) else None
        if not m or m.group(3) != name:
            raise SystemExit("include_cleaner: %s:%d is not the include of %s the tool named" % (rel, line, name))
        if keep:
            lines[i] = keep_mark(lines[i], "needed by " + keep)
        else:
            del lines[i]
            # a block left empty between two blank lines takes one of them with it
            if 0 < i < len(lines) and lines[i - 1].strip() == "" and lines[i].strip() == "":
                del lines[i]
    for name, keep in additions:
        at, blank = insertion_index(lines, name)
        text = "#include <%s>" % name
        if keep:
            text += "   // IWYU pragma: keep (%s)" % keep
        new = [text]
        if blank == "before":
            new = [""] + new
        elif blank == "after":
            new = new + [""]
        lines[at:at] = new
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("\n".join(lines))


def read_baseline(path):
    rows = set()
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            for l in f:
                l = l.rstrip("\n")
                if l and not l.startswith("#"):
                    rows.add(tuple(l.split("\t")[:3]))
    return rows


def write_baseline(path, rows):
    with open(path, "w", encoding="utf-8") as f:
        f.write("# The findings of tools/include_cleaner.py frozen (DESIGN 1097): one per line, remove or add,\n")
        f.write("# the file and the included name, tab-separated, without the line so an edit above it does not\n")
        f.write("# move it. The pass of DESIGN 1097 left it empty; a row here does not fail the gate.\n")
        for r in sorted(rows):
            f.write("\t".join(r) + "\n")


USAGE = ("usage: tools/include_cleaner.py (--check | --fix | --update-baseline) [--root TREE] [--cleaner PATH] "
         "[--cxx PATH] [--cxx-flags FLAGS | --build DIR] [--configs gate|all] [--baseline FILE] [--changed BASE] "
         "[--memo DIR [--memo-verify N]] [-j N] [PATH ...]")


# --changed BASE (package 1149): the files a branch changed against a merge base, and the files that include one of
# them directly, so that a merge gate reads a package's own files in seconds rather than the tree in minutes
def git(root, *args):
    return subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True)


def changed_files(root, base):
    """The files of sgcl/ and src/ the tree changed since BASE, as (present, named): present, the committed and the
    uncommitted changes of the tracked files that still stand (a deleted file left out) and the untracked files git
    does not ignore; named, every path of sgcl/ and src/ the change names, a deleted file, both names of a renamed one
    and a file the tool does not read itself (a .inc a unit includes) among them, whose includers the run reads too
    (the review of package 1149, D4). None when BASE is no commit or the root is no git work tree."""
    if git(root, "rev-parse", "--verify", "--quiet", base + "^{commit}").returncode != 0:
        return None
    diff = git(root, "diff", "--name-only", "--diff-filter=d", "-z", base, "--", "sgcl", "src")
    every = git(root, "diff", "--name-only", "--no-renames", "-z", base, "--", "sgcl", "src")
    new = git(root, "ls-files", "--others", "--exclude-standard", "-z", "--", "sgcl", "src")
    if diff.returncode != 0 or every.returncode != 0 or new.returncode != 0:
        return None
    present = sorted({n for n in (diff.stdout + new.stdout).split("\0") if n})
    named = sorted({n for n in (every.stdout + new.stdout).split("\0") if n})
    return present, named


def direct_includers(root, headers):
    """The files the tool reads (collect) whose own #include line names one of the headers, as the tree spells
    them: <sgcl/...> and <src/...> from the root (RULES 5, lint_rules_grep I7)."""
    if not headers:
        return set()
    out = set()
    for rel in collect(root, []):
        try:
            with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        if "#" not in text:
            continue
        for line in text.split("\n"):
            m = INCLUDE_RE.match(line)
            if m and m.group(3) in headers:
                out.add(rel)
                break
    return out


def build_flags(build):
    """The flags CMakeLists.txt gives the tools (SGCL_TOOL_CXX_FLAGS) from a configured build directory: its
    CMAKE_CXX_FLAGS, and -isysroot with its CMAKE_OSX_SYSROOT on macOS; None without a CMakeCache.txt."""
    cache = os.path.join(build, "CMakeCache.txt")
    if not os.path.isfile(cache):
        return None
    values = {}
    with open(cache, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"^(CMAKE_CXX_FLAGS|CMAKE_OSX_SYSROOT):[A-Z]+=(.*)$", line.rstrip("\n"))
            if m:
                values[m.group(1)] = m.group(2)
    out = values.get("CMAKE_CXX_FLAGS", "")
    if sys.platform == "darwin" and values.get("CMAKE_OSX_SYSROOT"):
        out += " -isysroot " + values["CMAKE_OSX_SYSROOT"]
    return out.strip()


def main(argv):
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    cleaner = os.environ.get("SGCL_INCLUDE_CLEANER", DEFAULT_CLEANER)
    cxx = None
    cxx_flags, configs, baseline, jobs, mode, paths = "", None, None, os.cpu_count() or 4, None, []
    changed, build = None, None
    memo_dir, memo_verify = None, 0
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in ("--check", "--fix", "--update-baseline"):
            if mode:
                print(USAGE, file=sys.stderr)
                return 2
            mode = a[2:]
        elif a in ("--root", "--cleaner", "--cxx", "--cxx-flags", "--configs", "--baseline", "--changed", "--build",
                   "--memo", "--memo-verify", "-j") and i + 1 < len(argv):
            i += 1
            v = argv[i]
            if a == "--root":
                root = os.path.abspath(v)
            elif a == "--cleaner":
                cleaner = v
            elif a == "--cxx":
                cxx = v
            elif a == "--cxx-flags":
                cxx_flags = v
            elif a == "--configs":
                if v not in ("gate", "all"):
                    print(USAGE, file=sys.stderr)
                    return 2
                configs = v
            elif a == "--baseline":
                baseline = os.path.abspath(v)
            elif a == "--changed":
                changed = v
            elif a == "--build":
                build = os.path.abspath(v)
            elif a == "--memo":
                memo_dir = os.path.abspath(v)
            elif a == "--memo-verify":
                memo_verify = int(v) if re.fullmatch(r"[0-9]+", v) else -1
                if memo_verify < 0:
                    print("include_cleaner: --memo-verify takes a number of at least 0, not %s" % v, file=sys.stderr)
                    return 2
            else:
                jobs = int(v) if re.fullmatch(r"[0-9]+", v) else 0
                if jobs < 1:
                    print("include_cleaner: -j takes a number of at least 1, not %s" % v, file=sys.stderr)
                    return 2
        elif "=" in a and a.split("=", 1)[0] in ("--root", "--cleaner", "--cxx", "--cxx-flags", "--configs", "--baseline",
                                                  "--changed", "--build", "--memo", "--memo-verify"):
            k, v = a.split("=", 1)
            argv[i:i + 1] = [k, v]
            continue
        elif a.startswith("-"):
            print(USAGE, file=sys.stderr)
            return 2
        else:
            paths.append(a)
        i += 1
    if not mode:
        print(USAGE, file=sys.stderr)
        return 2
    if not os.path.isdir(os.path.join(root, "sgcl")):
        print("include_cleaner: %s holds no sgcl/" % root, file=sys.stderr)
        return 2
    if not (os.path.isfile(cleaner) and os.access(cleaner, os.X_OK)):
        print("include_cleaner: no clang-include-cleaner at %s (brew install llvm, or $SGCL_INCLUDE_CLEANER): skipped"
              % cleaner)
        return 77
    cxx = cxx or os.path.join(os.path.dirname(cleaner), "clang++")
    if not (os.path.isfile(cxx) and os.access(cxx, os.X_OK)):
        print("include_cleaner: no clang++ at %s for the macros' preprocessing (--cxx)" % cxx, file=sys.stderr)
        return 2
    if mode == "update-baseline" and (paths or changed is not None):
        print("include_cleaner: --update-baseline needs the whole tree (no PATH, no --changed)", file=sys.stderr)
        return 2
    if changed is not None and paths:
        print("include_cleaner: --changed reads the change's files: no PATH beside it", file=sys.stderr)
        return 2
    if (memo_dir is not None and mode != "check") or (memo_verify and memo_dir is None):
        print("include_cleaner: --memo is read with --check alone, --memo-verify with --memo beside it", file=sys.stderr)
        return 2
    if build is not None:
        if cxx_flags:
            print("include_cleaner: --build gives the flags: no --cxx-flags beside it", file=sys.stderr)
            return 2
        cxx_flags = build_flags(build)
        if cxx_flags is None:
            print("include_cleaner: %s holds no CMakeCache.txt (--build names a configured build directory)" % build,
                  file=sys.stderr)
            return 2
    configs = (["gate"] if mode != "fix" else list(CONFIGS)) if configs is None else \
        (["gate"] if configs == "gate" else list(CONFIGS))
    baseline = baseline or os.path.join(root, BASELINE_NAME)
    if changed is not None:
        touched = changed_files(root, changed)
        if touched is None:
            print("include_cleaner: --changed %s: not a commit of the tree's repository" % changed, file=sys.stderr)
            return 2
        present = [t for t in touched[0] if os.path.isfile(os.path.join(root, t))]
        mine = set(collect(root, present)) if present else set()   # collect reads the whole tree for no path
        # the includers of every path the change names: a header, a .inc, a header deleted or renamed away (its
        # includers no longer compile alone), not only of the headers that still stand
        includers = direct_includers(root, set(touched[1])) - mine
        files = sorted(mine | includers)
        print("include_cleaner: --changed %s: %d files of the change, %d that include one of them directly"
              % (changed, len(mine), len(includers)))
        if not files:
            print("include_cleaner: the change touches no header of sgcl/ or src/ and no unit of src/: nothing to read")
            return 0
    else:
        files = collect(root, paths)
    common = shlex.split(cxx_flags)

    results = {f: {} for f in files}
    memo = None
    keys, hits, verified, differ = {}, [], 0, []
    if memo_dir is not None:
        start = time.time()
        prefix = os.path.realpath(os.path.dirname(os.path.dirname(cleaner)))
        memo = unit_memo.Memo(memo_dir, "include_cleaner", {
            "cleaner": unit_memo.binary_identity(cleaner), "cxx": unit_memo.binary_identity(cxx), "root": root,
            "toolchain": unit_memo.toolchain_identity([prefix])})
        walk = unit_memo.IncludeWalk(unit_memo.toolchain_dirs([prefix]))
        for f in files:
            for c in configs:
                flags = common + CONFIGS[c][0] + sim_flags(f)
                found, clear = walk.closure(os.path.join(root, f), unit_memo.search_dirs(["-I" + root] + flags, root),
                                            unit_memo.defines(flags), unit_memo.forced_includes(flags), root)
                if not clear:
                    memo.opaque += 1
                    continue
                keys[(f, c)] = memo.key({"file": f, "flags": flags}, found)
                got = memo.get(keys[(f, c)])
                if got is None:
                    memo.misses += 1
                else:
                    memo.hits += 1
                    hits.append((f, c))
                    results[f][c] = from_memo(got)
        key_seconds = time.time() - start
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futs = {pool.submit(analyse, cleaner, root, f, common + CONFIGS[c][0], cxx): (f, c)
                for f in files for c in configs if c not in results[f]}
        for fut in concurrent.futures.as_completed(futs):
            f, c = futs[fut]
            results[f][c] = fut.result()
            if memo and (f, c) in keys and results[f][c][0]:
                memo.put(keys[(f, c)], to_memo(results[f][c]))
        if memo and memo_verify:
            # the memo's self-test: a sample of its answers analysed again and compared
            again = unit_memo.sample(hits, memo_verify)
            runs = {pool.submit(analyse, cleaner, root, f, common + CONFIGS[c][0], cxx): (f, c) for f, c in again}
            for fut in concurrent.futures.as_completed(runs):
                f, c = runs[fut]
                verified += 1
                if to_memo(fut.result()) != to_memo(results[f][c]):
                    differ.append(f)
    if differ:
        print("include_cleaner: --memo-verify: %d of %d files differ from the memo (%s): the memo dropped (%d entries); "
              "run again without it" % (len(differ), verified, ", ".join(sorted(differ)[:5]), memo.drop()))
        return 2
    if memo:
        print("include_cleaner: memo %s: %s; %d verified; keys %.1f s; %d pruned" % (
            memo.dir, memo.summary(), verified, key_seconds, memo.prune()))

    frozen = read_baseline(baseline)
    findings, broken, fixed_files, hand, notes = [], [], 0, [], []
    for f in files:
        gate = results[f]["gate"]
        if not gate[0]:
            broken.append((f, gate[3]))
            continue
        lines = read_lines(os.path.join(root, f))
        removals, additions, branch_only = plan_file(f, results[f], configs, lines)
        for name, cs in branch_only:
            notes.append("%s: note: <%s> wanted by %s alone: not added (the branch reaches it through another header)"
                         % (f, name, cs))
        for line, name, keep in removals:
            if keep and mode == "fix":
                continue
            findings.append((f, line, "remove", name, keep))
        for name, keep in additions:
            at, _ = insertion_index(lines, name)
            findings.append((f, at + 1, "add", name, keep))
        if mode == "fix" and (removals or additions):
            if any(not k for _, _, k in removals) and any(PLATFORM_BRANCH_RE.match(l) for l in lines):
                hand.append(f)
            apply_plan(root, f, removals, additions)
            fixed_files += 1

    if mode == "update-baseline":
        rows = {(k, f, n) for f, _, k, n, _ in findings}
        write_baseline(baseline, rows)
        print("include_cleaner: baseline written, %d rows (%s)" % (len(rows), os.path.relpath(baseline, root)))
        return 0
    new = [x for x in findings if (x[2], x[0], x[3]) not in frozen]
    for f, line, k, n, keep in findings:
        note = " (keep: needed by %s)" % keep if keep and k == "remove" else (" (with keep: %s)" % keep if keep else "")
        state = "" if (k, f, n) not in frozen else " [baselined]"
        print("%s:%d: %s <%s>%s%s" % (f, line, k, n, note, state))
    for f, why in broken:
        print("%s:0: error: does not compile alone in the gate's configuration: %s" % (f, why))
    for n in notes:
        print(n)
    for f in hand:
        print("%s: check by hand: an include removed from a file with a branch of #if this machine does not compile" % f)
    removes = sum(1 for x in findings if x[2] == "remove")
    adds = len(findings) - removes
    print("include_cleaner: %d files, configurations %s; %d removals, %d additions, %d new, %d baselined, "
          "%d not compiling%s" % (len(files), "+".join(configs), removes, adds, len(new), len(findings) - len(new),
                                  len(broken), ("; %d files rewritten" % fixed_files) if mode == "fix" else ""))
    if mode == "fix":
        return 1 if broken else 0
    return 1 if new or broken else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
