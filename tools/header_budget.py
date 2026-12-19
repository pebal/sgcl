#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The headers' budget (DESIGN 571 addendum: a public header includes only
what its inline code and its API need; the heavy standard headers and other
modules' implementations go to the library's sources). Every header the
table names is compiled alone and checked for three things:

  alone     it compiles by itself, in a translation unit of nothing else
            (with libc++, under _LIBCPP_REMOVE_TRANSITIVE_INCLUDES: the
            standard headers bring only what the standard says, so a
            missing include shows here before another library shows it)
  forbidden no heavy standard header in its include tree (FORBIDDEN below:
            <format>, the streams, the locales, <regex>, <filesystem>,
            <chrono>'s time zones), unless the table allows it: for the
            one header (its row), or for every header through one edge of
            the tree (`via`: a library header that needs a standard
            header that brings one, with the reason)
  budget    its preprocessed lines and the CPU time of its parse
            (-fsyntax-only, the least of a few runs) within the row's
            numbers, in the program's own mode (C++20, the standard
            library's transitive includes as they are)
  reachable every checked header is reachable through the includes from
            the public API (the headers under sgcl/ outside every detail/
            directory, of all modules): a header nothing public includes is
            the library's own and lives in src/ under the same path
  no src    no header under sgcl/ (all of them) includes a file of src/:
            only sgcl/ is installed
  inline    no body of a function that is neither a template, constexpr
            nor consteval is longer than 3 lines (DESIGN 572: such a body
            is parsed by every translation unit and belongs in the
            library's source), unless the table allows it with a reason (a
            hot path per element, an awaiter); read from clang's AST of the
            library's declarations (-ast-dump-filter), one translation unit
            per module of its checked headers, the lines from the
            declaration's name to its body's end; a dump clang fails (or
            crashes in) is split and redone, a header whose own dump fails
            is an error

The table (tools/header_budget.txt, module-agnostic: each module adds its
lines):

  check <glob>...                    the headers compiled alone (fnmatch
                                     globs from the root, ** any depth)
  <header> <lines> <ms> [allow]      a budget row: the most preprocessed
                                     lines and parse milliseconds (- for no
                                     limit), the forbidden headers allowed
                                     for this header (comma-separated, -
                                     for none); the reason after #
  via <header> <std header> # reason the edge <header> -> <std header> may
                                     bring forbidden headers
  inline <header> <function> # reason a body over 3 lines allowed (* for
                                     any header or any function)
  hot <MACRO>... # reason            a body marked with one of these (on its
                                     line or the two above) is a hot path
                                     the marker itself decided (DESIGN 452)
  flags <compiler flags>...          added to every compile

Lines and milliseconds are the reference toolchain's (Apple clang, libc++,
arm64): with another standard library only `alone` and `forbidden` are
checked.

    python3 -I tools/header_budget.py [--root DIR] [--table FILE] [--cxx CXX]
        [-j N] [--runs N] [--no-time] [--no-inline] [--report] [--rows]
        [--inline-list] [header...]

--report prints the measured numbers of every checked header; --rows prints
budget rows for them (the lines and milliseconds measured plus a margin:
the numbers to start a module's rows from). Headers named on the command
line restrict the run to them; --inline-list prints every body the inline
rule finds (allowed ones marked). Exit status 1 when a check fails.
"""
import argparse
import concurrent.futures
import fnmatch
import os
import re
import subprocess
import sys
import time

# The heavy standard headers, by the names an include tree shows: the
# public header, and libc++'s internal ones that bring it in part (the
# formatters of <chrono> and <thread> include the formatting engine,
# __format/format_functions.h, not <format>; the small traits of __format/
# that <string> and <vector> include are not counted)
FORBIDDEN = {
    "format": "format", "__format/format_functions.h": "format",
    "__chrono/formatter.h": "format", "__thread/formatter.h": "format",
    "iostream": "iostream",
    "ostream": "ostream", "__ostream/": "ostream",
    "istream": "istream",
    "sstream": "sstream",
    "fstream": "fstream",
    "iomanip": "iomanip",
    "locale": "locale", "__locale": "locale", "__locale_dir/": "locale",
    "regex": "regex",
    "filesystem": "filesystem", "__filesystem/": "filesystem",
    "__chrono/zoned_time.h": "chrono-tz", "__chrono/tzdb.h": "chrono-tz",
    "__chrono/tzdb_list.h": "chrono-tz", "__chrono/time_zone.h": "chrono-tz",
    "__chrono/time_zone_link.h": "chrono-tz",
}

STD_MARKERS = ("/c++/v1/", "/include/c++/", "/MSVC/")


def std_name(path):
    """The standard header's name (vector, __format/parser_std_format_spec.h), or None"""
    p = path.replace("\\", "/")
    for m in STD_MARKERS:
        if m in p:
            rest = p.split(m, 1)[1]
            if m == "/include/c++/":   # libstdc++: <version>/name
                rest = rest.split("/", 1)[1] if "/" in rest else rest
            return rest
    return None


def forbidden_name(name):
    if name in FORBIDDEN:
        return FORBIDDEN[name]
    for key, value in FORBIDDEN.items():
        if key.endswith("/") and name.startswith(key):
            return value
    return None


def glob_match(pattern, path):
    """fnmatch where ** spans directories and * does not"""
    rx = ""
    i = 0
    while i < len(pattern):
        c = pattern[i]
        if pattern.startswith("**/", i):
            rx += "(?:.*/)?"
            i += 3
        elif pattern.startswith("**", i):
            rx += ".*"
            i += 2
        elif c == "*":
            rx += "[^/]*"
            i += 1
        elif c == "?":
            rx += "[^/]"
            i += 1
        else:
            rx += re.escape(c)
            i += 1
    return re.fullmatch(rx, path) is not None


class Table:
    def __init__(self, path):
        self.checks = []
        self.rows = {}      # header -> (lines or None, ms or None, set of allowed, reason)
        self.via = {}       # (header, std header) -> reason
        self.flags = []
        self.inline = {}    # (header or *, function or *) -> reason
        self.hot = []       # the markers of hot functions
        # the main table and every module's table in tools/header_budget.d/*.txt
        # (a module package adds its own file, so packages never edit one file)
        extra = os.path.join(os.path.dirname(path), "header_budget.d")
        paths = [path] + (sorted(os.path.join(extra, f) for f in os.listdir(extra) if f.endswith(".txt")) if os.path.isdir(extra) else [])
        for path, number, raw in ((p, n, r) for p in paths for n, r in enumerate(open(p, encoding="utf-8"), 1)):
            line, _, comment = raw.partition("#")
            words = line.split()
            if not words:
                continue
            reason = comment.strip()
            if words[0] == "check":
                self.checks += words[1:]
            elif words[0] == "inline":
                if len(words) != 3 or not reason:
                    sys.exit("%s:%d: inline <header> <function> # reason" % (path, number))
                self.inline[(words[1], words[2])] = reason
            elif words[0] == "hot":
                if not reason:
                    sys.exit("%s:%d: hot <MACRO>... # reason" % (path, number))
                self.hot += words[1:]
            elif words[0] == "flags":
                self.flags += words[1:]
            elif words[0] == "via":
                if len(words) != 3 or not reason:
                    sys.exit("%s:%d: via <header> <std header> # reason" % (path, number))
                self.via[(words[1], words[2])] = reason
            else:
                if len(words) not in (3, 4):
                    sys.exit("%s:%d: <header> <lines> <ms> [allow]" % (path, number))
                limit = lambda w: None if w == "-" else int(w)
                allow = set() if len(words) < 4 or words[3] == "-" else set(words[3].split(","))
                if allow and not reason:
                    sys.exit("%s:%d: an allowed forbidden header needs a reason" % (path, number))
                self.rows[words[0]] = (limit(words[1]), limit(words[2]), allow, reason)


def compile_args(cxx, root, flags, extra):
    return [cxx, "-std=c++20", "-x", "c++", "-I", root, *flags, *extra, "-"]


def run(args, source, cwd):
    return subprocess.run(args, input=source, capture_output=True, text=True, cwd=cwd)


def cpu_ms(args, source, cwd):
    """the compiler's CPU time (user and system) in milliseconds: less of the
    machine's load in it than in the wall time; None when it fails"""
    if not hasattr(os, "wait4"):
        start = time.time()
        p = run(args, source, cwd)
        return None if p.returncode else int(round((time.time() - start) * 1000))
    p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         cwd=cwd, text=True)
    p.stdin.write(source)
    p.stdin.close()
    _, status, usage = os.wait4(p.pid, 0)
    p.returncode = os.waitstatus_to_exitcode(status)
    if p.returncode:
        return None
    return int(round((usage.ru_utime + usage.ru_stime) * 1000))


def include_tree(stderr):
    """[(depth, path)] of clang's -H output"""
    out = []
    for line in stderr.splitlines():
        m = re.match(r"^(\.+) (.*)$", line)
        if m:
            out.append((len(m.group(1)), os.path.normpath(m.group(2))))
    return out


def library_name(path, root):
    p = os.path.normpath(path).replace("\\", "/")
    r = os.path.normpath(root).replace("\\", "/") + "/"
    if p.startswith(r):
        return p[len(r):]
    i = p.find("sgcl/")
    return p[i:] if i >= 0 else p


def check_forbidden(header, tree, table, root):
    """the forbidden headers of the tree that nothing allows: [(name, chain)]"""
    found = []
    row = table.rows.get(header)
    allowed = row[2] if row else set()
    stack = []
    for depth, path in tree:
        stack = stack[:depth - 1]
        stack.append(path)
        name = std_name(path)
        if name is None:
            continue
        what = forbidden_name(name)
        if what is None or what in allowed:
            continue
        # the edge that brought it: the last library header of the chain and
        # the standard header it included
        edge = None
        for i in range(len(stack) - 1, 0, -1):
            if std_name(stack[i - 1]) is None:
                edge = (library_name(stack[i - 1], root), std_name(stack[i]))
                break
        if edge and edge in table.via:
            continue
        chain = [library_name(p, root) if std_name(p) is None else "<%s>" % std_name(p) for p in stack]
        found.append((what, edge, chain))
    # one report per forbidden name and edge
    seen = set()
    out = []
    for what, edge, chain in found:
        if (what, edge) not in seen:
            seen.add((what, edge))
            out.append((what, edge, chain))
    return out


def measure(header, table, args):
    root = args.root
    source = '#include <%s>\n' % header
    result = {"header": header, "errors": []}
    strict = ["-D_LIBCPP_REMOVE_TRANSITIVE_INCLUDES"] if args.libcxx else []
    p = run(compile_args(args.cxx, root, table.flags, strict + ["-fsyntax-only", "-H"]), source, root)
    if p.returncode:
        first = [l for l in p.stderr.splitlines() if "error:" in l][:3]
        result["errors"].append("does not compile alone: " + " | ".join(first))
        return result
    for what, edge, chain in check_forbidden(header, include_tree(p.stderr), table, root):
        result["errors"].append("brings <%s> through %s: %s" % (
            what, "%s -> <%s>" % edge if edge else "?", " -> ".join(chain)))
    if not args.libcxx:
        return result
    row = table.rows.get(header)
    want_lines = args.report or args.rows or (row and row[0] is not None)
    want_ms = not args.no_time and (args.report or args.rows or (row and row[1] is not None))
    if want_lines:
        p = run(compile_args(args.cxx, root, table.flags, ["-E", "-P"]), source, root)
        result["lines"] = p.stdout.count("\n")
    if want_ms:
        times = [cpu_ms(compile_args(args.cxx, root, table.flags, ["-fsyntax-only"]), source, root) for _ in range(args.runs)]
        times = [t for t in times if t is not None]
        result["ms"] = min(times) if times else None
    if row:
        lines, ms, _, _ = row
        if lines is not None and result.get("lines") is not None and result["lines"] > lines:
            result["errors"].append("%d preprocessed lines, budget %d" % (result["lines"], lines))
        if ms is not None and result.get("ms") is not None and result["ms"] > ms:
            result["errors"].append("%d ms to parse, budget %d" % (result["ms"], ms))
    return result

DECL = re.compile(r"^(?P<ind>[ |`-]*)(?P<kind>FunctionDecl|CXXMethodDecl|CXXConstructorDecl|CXXDestructorDecl|"
                  r"CXXConversionDecl|FunctionTemplateDecl|ClassTemplateDecl|ClassTemplatePartialSpecializationDecl|"
                  r"ClassTemplateSpecializationDecl|VarTemplateDecl|VarTemplateSpecializationDecl|VarTemplatePartialSpecializationDecl|"
                  r"CompoundStmt|CoroutineBodyStmt|LambdaExpr)\b(?P<rest>.*)$")
# a location of the dump: line:L:C and col:C stay in the file named last; a
# file (a header, <scratch space>, <built-in>...) changes it, as clang's
# printer does (it names a file only where it changes)
LOC = re.compile(r"(?:line:(?P<l>\d+):\d+|col:\d+|(?P<file><scratch space>|<built-in>|<command line>|[^\s<>,:'()]+):(?P<fl>\d+):\d+)")
NODE = re.compile(r"^([ |`-]*)[A-Za-z<]")
RECORD = re.compile(r"CXXRecordDecl (0x[0-9a-f]+)")
ADDRESS = re.compile(r"\s*(0x[0-9a-f]+)")
PARENT = re.compile(r"\bparent (0x[0-9a-f]+)")
FUNCTIONS = ("FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl", "CXXDestructorDecl", "CXXConversionDecl")
TEMPLATES = ("FunctionTemplateDecl", "ClassTemplateDecl", "ClassTemplatePartialSpecializationDecl",
             "ClassTemplateSpecializationDecl", "VarTemplateDecl", "VarTemplateSpecializationDecl",
             "VarTemplatePartialSpecializationDecl")


# what the dump prints inside a type's name: '...' (the type itself) and a
# "(lambda at FILE:L:C)" / "(anonymous union at FILE:L:C)" outside the quotes;
# clang's printer does not move the file its locations are read in for them,
# so they are dropped before the locations are read
QUOTED = re.compile(r"'[^']*'")
AT_LOCATION = re.compile(r"\([^()]* at [^\s()]+:\d+:\d+\)")
# the dump is restricted to the library's declarations: those whose qualified
# name contains this (the namespace sgcl and everything in it, a global name
# with sgcl in it); each one is printed on its own, its first location naming
# its file, so a declaration of another file never moves the file of the next
DUMP_FILTER = "sgcl"


def _inline_bodies_once(args, table, headers):
    """(clang's exit status, [(header, line, lines, name)]) of one AST dump of `headers` together"""
    source = "".join('#include <%s>\n' % h for h in headers)
    p = subprocess.Popen(compile_args(args.cxx, args.root, table.flags, ["-fsyntax-only", "-Xclang", "-ast-dump",
                         "-Xclang", "-ast-dump-filter=" + DUMP_FILTER, "-fno-color-diagnostics"]),
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, cwd=args.root, text=True, errors="replace")
    p.stdin.write(source)
    p.stdin.close()
    wanted = set(headers)
    current = [None]   # the file the dump's locations are in: it names one only where it changes
    stack = []         # (depth, kind, info)
    found = {}

    def locations(text):
        out = []
        text = AT_LOCATION.sub("", QUOTED.sub("", text))
        for m in LOC.finditer(text):
            if m.group("file"):
                current[0] = m.group("file")
                out.append((current[0], int(m.group("fl"))))
            elif m.group("l"):
                out.append((current[0], int(m.group("l"))))
            else:
                out.append((current[0], None))
        return out

    templated = set()  # the records of templates (a class template's, a nested class's): their members' out-of-class bodies are templates

    def in_template():
        return any(k == "LambdaExpr" or (k in TEMPLATES and i["template"]) for _, k, i in stack)

    for line in p.stdout:
        if line.startswith("Dumping "):
            # a declaration of its own follows: the printer starts afresh
            current[0] = None
            stack = []
            continue
        m = DECL.match(line)
        if not m:
            # any other node ends the subtrees at its depth and below (a
            # namespace after a function template is not inside it)
            n = NODE.match(line)
            if n:
                depth = len(n.group(1)) // 2
                while stack and stack[-1][0] >= depth:
                    stack.pop()
                r = RECORD.match(line, len(n.group(1)))
                if r and in_template():
                    templated.add(r.group(1))
            if ":" in line:
                locations(line)
            continue
        depth = len(m.group("ind")) // 2
        kind = m.group("kind")
        rest = m.group("rest")
        while stack and stack[-1][0] >= depth:
            stack.pop()
        locs = locations(rest)
        info = None
        if kind in TEMPLATES:
            # an explicit (full) specialization is not a template: its
            # members are ordinary functions, parsed by every translation
            # unit (a partial specialization is one, whatever kind it prints)
            info = {"template": "Partial" in kind or "explicit_specialization" not in rest}
            if info["template"] or in_template():
                a = ADDRESS.match(rest)
                if a:
                    templated.add(a.group(1))
        elif kind in FUNCTIONS:
            head = rest.split("'", 1)[0]
            words = head.split()
            name = words[-1] if words else "?"
            # the name's location, not the range's start (a macro before the
            # declaration, SGCL_NO_SANITIZE, starts it at the macro's definition)
            begin = locs[2] if len(locs) > 2 else (None, None)
            end = locs[1] if len(locs) > 1 else (None, None)
            info = {"file": begin[0], "begin": begin[1],
                    "end": end[1] if end[0] == begin[0] and end[1] and begin[1] and end[1] >= begin[1] else None,
                    "name": name,
                    "skip": in_template()
                            or (PARENT.search(head) is not None and PARENT.search(head).group(1) in templated)
                            or any(w in ("constexpr", "consteval", "implicit", "default", "delete") for w in words)
                            or "implicit_instantiation" in rest}
        elif kind in ("CompoundStmt", "CoroutineBodyStmt") and stack and stack[-1][0] == depth - 1:
            parent = stack[-1][2]
            if parent and not parent["skip"] and parent["file"] and parent["begin"] and parent["end"]:
                header = library_name(os.path.join(args.root, parent["file"]), args.root)
                if header in wanted:
                    found[(header, parent["begin"])] = (header, parent["begin"], parent["end"] - parent["begin"] + 1,
                                                       parent["name"])
        stack.append((depth, kind, info))
    rc = p.wait()
    return rc, sorted(found.values())


def _inline_bodies_checked(args, table, headers):
    """[(header, line, lines, name)] of one set of headers. clang may fail (or
    crash, its dumper did on an unsatisfied compound requirement) on an AST of
    many headers: a failed dump is split in halves and redone, so a set never
    passes because its dump stopped early; a single header whose dump fails is
    reported as a body of its own (line 0) so the check fails loudly"""
    rc, found = _inline_bodies_once(args, table, headers)
    if rc == 0:
        return found
    if len(headers) == 1:
        return found + [(headers[0], 0, 0, "<the AST dump failed: exit %d>" % rc)]
    half = len(headers) // 2
    return _inline_bodies_checked(args, table, headers[:half]) + _inline_bodies_checked(args, table, headers[half:])


def module_of(header):
    """sgcl/net/http/client.h -> net, sgcl/net.h -> net, sgcl/sgcl.h -> sgcl"""
    parts = header.split("/")
    return parts[1] if len(parts) > 2 else os.path.splitext(parts[-1])[0]


def inline_bodies(args, table, headers):
    """[(header, line, lines, name)] of the bodies the inline rule counts in
    `headers`: one dump per module (the module's checked headers in one
    translation unit, bodies read only in them), the modules in parallel
    processes (the reading of a dump is Python's own work)"""
    groups = {}
    for h in headers:
        groups.setdefault(module_of(h), []).append(h)
    # the largest first: they set the run's length
    order = sorted(groups.values(), key=len, reverse=True)
    with concurrent.futures.ProcessPoolExecutor(max_workers=max(1, args.j)) as pool:
        parts = list(pool.map(_inline_bodies_checked, [args] * len(order), [table] * len(order), order))
    return sorted(b for part in parts for b in part)

def hot_marked(table, root, header, line, cache={}):
    if header not in cache:
        cache[header] = open(os.path.join(root, header), encoding="utf-8", errors="replace").read().split("\n")
    text = " ".join(cache[header][max(0, line - 3):line])
    return any(re.search(r"\b%s\b" % re.escape(m), text) for m in table.hot)


def inline_allowed(table, header, name):
    for key in ((header, name), ("*", name), (header, "*")):
        if key in table.inline:
            return table.inline[key]
    return None

INCLUDE = re.compile(r'^\s*#\s*include\s*(?:"([^"]+)"|<([^>]+)>)', re.M)


def include_graph(root, headers):
    """header -> the files of the tree its includes name (resolved as the
    compiler does: a quoted name beside the header first, then from the root;
    an angled one from the root alone, a standard header named so left out)"""
    graph = {}
    for h in headers:
        text = open(os.path.join(root, h), encoding="utf-8", errors="replace").read()
        out = []
        for m in INCLUDE.finditer(text):
            if m.group(2) is not None:
                name = os.path.normpath(m.group(2)).replace("\\", "/")
                if os.path.isfile(os.path.join(root, name)):
                    out.append(name)
                continue
            name = m.group(1)
            beside = os.path.normpath(os.path.join(os.path.dirname(h), name))
            if os.path.exists(os.path.join(root, beside)):
                out.append(beside.replace("\\", "/"))
            else:
                out.append(os.path.normpath(name).replace("\\", "/"))
        graph[h] = out
    return graph


def structure_errors(root, all_headers, checked):
    """{header: [error]}: headers of sgcl/ that include src/, checked headers
    no public header reaches"""
    graph = include_graph(root, all_headers)
    errors = {}
    for h, targets in graph.items():
        for t in targets:
            if t.startswith("src/") or "/src/" in t:
                errors.setdefault(h, []).append("includes %s: only sgcl/ is installed" % t)
    roots = [h for h in all_headers if "detail" not in h.split("/")]
    seen = set()
    stack = list(roots)
    while stack:
        h = stack.pop()
        if h in seen:
            continue
        seen.add(h)
        stack.extend(t for t in graph.get(h, []) if t in graph)
    for h in checked:
        if h not in seen:
            errors.setdefault(h, []).append("no public header includes it: the library's own, to src/%s" % h[len("sgcl/"):])
    return errors


def is_libcxx(cxx, root, flags):
    p = run(compile_args(cxx, root, flags, ["-E", "-dM"]), "#include <version>\n", root)
    return "_LIBCPP_VERSION" in p.stdout


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=os.path.dirname(here))
    ap.add_argument("--table", default=os.path.join(here, "header_budget.txt"))
    ap.add_argument("--cxx", default=os.environ.get("CXX", "clang++"))
    ap.add_argument("-j", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    ap.add_argument("--runs", type=int, default=3, help="parses timed per header (the least counts)")
    ap.add_argument("--no-time", action="store_true", help="no parse times (lines and the rest only)")
    ap.add_argument("--no-inline", action="store_true", help="no inline rule")
    ap.add_argument("--inline-list", action="store_true")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("--rows", action="store_true")
    ap.add_argument("headers", nargs="*")
    args = ap.parse_args()
    args.root = os.path.abspath(args.root)
    table = Table(args.table)

    all_headers = []
    for dirpath, _, files in os.walk(os.path.join(args.root, "sgcl")):
        for f in files:
            if f.endswith(".h"):
                all_headers.append(os.path.relpath(os.path.join(dirpath, f), args.root).replace("\\", "/"))
    checked = sorted(h for h in all_headers if any(glob_match(g, h) for g in table.checks))
    for h in table.rows:
        if h not in all_headers:
            print("header_budget: %s: a row for a header that does not exist" % h)
            return 1
        if h not in checked:
            checked.append(h)
    if args.headers:
        checked = [h for h in checked if h in args.headers or any(glob_match(g, h) for g in args.headers)]

    args.libcxx = is_libcxx(args.cxx, args.root, table.flags)
    if not args.libcxx:
        print("header_budget: not libc++: lines and times not checked (the table's numbers are libc++'s)")

    start = time.time()
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.j) as pool:
        results = list(pool.map(lambda h: measure(h, table, args), checked))
    if not args.no_inline:
        by_header = {r["header"]: r for r in results}
        alone = [r["header"] for r in results if not any(e.startswith("does not compile") for e in r["errors"])]
        for header, line, lines, name in inline_bodies(args, table, alone):
            if line == 0:   # the AST dump of this header failed: the rule could not be checked
                by_header[header]["errors"].append("inline rule: %s" % name)
                continue
            if lines <= 3:
                continue
            reason = inline_allowed(table, header, name)
            if not reason and hot_marked(table, args.root, header, line):
                reason = "hot"
            if args.inline_list:
                print("%5d  %s:%d  %s%s" % (lines, header, line, name, "  (allowed: %s)" % reason if reason else ""))
            if not reason:
                by_header[header]["errors"].append("%s:%d: %s: a body of %d lines that is not a template (DESIGN 572: "
                                                   "to the library's source, or a reason in the table)" % (header, line, name, lines))
    for h, errs in structure_errors(args.root, all_headers, checked).items():
        r = next((r for r in results if r["header"] == h), None)
        if r is None:
            r = {"header": h, "errors": []}
            results.append(r)
        r["errors"] += errs
    failed = [r for r in results if r["errors"]]

    if args.report or args.rows:
        for r in results:
            if args.rows:
                lines = r.get("lines")
                ms = r.get("ms")
                print("%-48s %7s %6s" % (r["header"],
                      "-" if lines is None else (lines * 105 // 100 + 99) // 100 * 100,
                      "-" if ms is None else max(100, (ms * 3 // 2 + 49) // 50 * 50)))
            else:
                print("%-48s %7s lines %6s ms%s" % (r["header"], r.get("lines", "-"), r.get("ms", "-"),
                      "  FAIL" if r["errors"] else ""))
    for r in failed:
        for e in r["errors"]:
            print("header_budget: %s: %s" % (r["header"], e))
    print("header_budget: %d headers, %d failed (%.0f s)" % (len(results), len(failed), time.time() - start))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
