#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The mutants of a class's header and what ends each (DESIGN 1293, 1298 part
6): one change per mutant, made from the compiler's syntax tree of the header,
each compiled into the suites named and run; a mutant no suite ends is a
survivor to class as equivalent or as a gap of the contracts or of the tests.

    python3 -I tools/proof_mutants.py make <header or source> <out dir> [--root DIR] [--filter NAME]... [--cxx CXX] [--cxx-flags FLAGS]
    python3 -I tools/proof_mutants.py run <mutants dir> <build dir> --suite SPEC... [--jobs J] [--ids K...] [--source PATH...]
                                          [--root DIR] [--unchanged] [--opt -O<n>] [--cap-build S] [--cap-run S]
                                          [--cap-floor S]
    python3 -I tools/proof_mutants.py one <front dir> <build dir> --suite SPEC... [--source PATH...] [--root DIR] [--opt -O<n>]
    python3 -I tools/proof_mutants.py summary <mutants dir>

make: the sites are nodes of the function bodies, the requires-clauses and the
variable templates the header defines whose name holds a --filter (the class's
name by default), never text found by a pattern; a site inside a macro's
expansion (assert, compiled out under NDEBUG) is left out. Operators:
  REL  a comparison replaced: < <= > >= == != each by its negation and by its bound's neighbour
  AOR  + <-> -, ++ <-> --, && <-> ||
  OBO  an integer literal k -> k + 1, k - 1; size() -> size() + 1, size() - 1; an index i -> i + 1
  NEG  a condition negated: if, for, while, ?:, a requires-clause; !x -> x
  SDL  a statement removed (an expression, an if, a loop, a throw); declarations and returns kept
  EXC  a try with its handlers replaced by the try's body
Each mutant is <out>/<k>/<header path>; <out>/table.tsv lists them (id, line, operator, function, change).
A source file of the library (src/..., a .cpp) is mutated the same way (DESIGN 1337): its sites are the bodies
in that file of the declarations the filters name (the class's name for its members defined there; `(anonymous
namespace)` for the file's own helpers; a friend's or free function's name), each mutant the whole source at
<out>/<k>/<source path>.

run: each mutant through each suite in the order given, at most --jobs mutants at once (each compile is one
process, so --jobs is the number of compilers running). A suite is NAME=TARGET:SOURCE[,SOURCE...][:FILTER]: the
sources of the build's program TARGET compiled again with the mutant's directory in front of the include path (the
build's own command for each, from `ninja -t commands`, without its precompiled header and its compiler plugin),
linked with the program's main.cpp object and libraries alone (an object of the program that is not recompiled is
left out, so no old inline body is kept by the linker), and run with --gtest_filter=FILTER; --opt adds an
optimisation level after the build's (cheaper to compile, slower to run). A source given as
`@SOURCE` is only compiled (-fsyntax-only): a constant-expression suite. A suite's sources are built and run one
by one, and the first that ends the mutant ends the suite (a `-` before its name, `-NAME=...`, runs every one).
--unchanged first runs the original header through every suite (each must pass, else status 2), then compiles each
run-time source against the original once; a mutant's object of a source that is byte for byte the original's (both
compiled alike, the front directory's path mapped to one name) is neither linked nor run: that program is the
original's, which passed. A suite whose run-time sources all gave the original's objects and whose `@` sources all
compiled is `survived` (detail: unchanged objects): what the tool may say is that the suite cannot tell, never that
the mutant is equivalent; a constant-evaluated path has no object code and an uncalled function none either
(DESIGN 1298, fix round 1). Per mutant and suite:
killed (a test or a contract failed, the program crashed, a static_assert or a constant expression failed at compile
time), nocompile (an error of another kind), survived, or cut and then classed again (below); written to
<mutants dir>/results.tsv as each mutant ends (a run stopped and started again goes on where it was). A mutant of
the run (the table's every row, or --ids) without its header in the directory is refused, status 2, before anything
runs: the include path would give the tree's own header in its place.

The run cap (DESIGN 1337, fix round 1): with --unchanged, each suite's run of a mutant is cut at 8 times the longest
program run of the original in that suite (measured in the same build, a sanitizer's included, before the mutants
start), at least --cap-floor seconds (30), at most --cap-run (600); without --unchanged at --cap-run. A run the cap
cut is no kill by itself (DESIGN 1337, fix round 2): its suite's state is `cut`, and once every mutant of the run
has ended, each mutant with a cut run is run again alone (nothing else of the tool running), in each suite that cut
it, under RERUN_FACTOR (4) times the cap that cut it, at most --cap-run: cut again, the suite's state is
`killed-by-time`, both caps named in the detail; ended by itself, the state is the run's own (killed, survived,
nocompile), the first cap named. Where 4 times the cap is no more than --cap-run allows over it (no --unchanged), a
cut is `killed-by-time` at once. <mutants dir>/caps.tsv gets a row for each mutant and suite as it ends (id, suite,
`first` or `again`, the cap it ran under, the original's longest run, --cap-run), never rewritten, so that a run
resumed under another cap keeps what each earlier row ran under; the caps are printed, and summary names each
suite's caps, the cut runs by mutant and suite, and how each was classed.

A source mutant (DESIGN 1337) changes the library, not the suites: its file is compiled once per suite by the
build's own command for that source (from the same `ninja -t commands`, without PCH or plugin, the mutant's file
in place of the tree's) and linked in front of the library, where it stands for the library's object of that
source, which the linker then leaves out (a static library: an archive's member is taken only for a symbol not yet
defined); the suite's sources are not compiled again, their objects are the build's own, and a constant suite
(an `@` source) has nothing of the source to see. --unchanged compiles the original source once: a mutant whose
object is byte for byte the original's is neither linked nor run (survived, detail: unchanged objects). A header
mutant of a class with source files (`--source PATH...`) compiles each of them with the mutant header in front
and links them alike, so that a body of the source using an inline member of the header sees the mutant. The
cost of one mutant: a header mutant compiles every source of each suite (and the class's sources), a source
mutant one source per suite and a link: about a tenth of the compiles for a suite of ten sources.

one: the suites against one directory in front of the include path (the known answers: a header of an older
commit, or with --source a source file of one), every failure listed.

summary: the counts per function and in total, the survivors, the mutants one suite alone ended.
"""
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import proof_ast  # noqa: E402

REL = {"<": ["<=", ">="], "<=": ["<", ">"], ">": [">=", "<="], ">=": [">", "<"], "==": ["!="], "!=": ["=="]}
AOR = {"+": ["-"], "-": ["+"], "&&": ["||"], "||": ["&&"]}
STMT_KINDS = {"CallExpr", "CXXMemberCallExpr", "CXXOperatorCallExpr", "BinaryOperator", "CompoundAssignOperator",
              "UnaryOperator", "IfStmt", "ForStmt", "WhileStmt", "CXXThrowExpr", "CXXTryStmt", "ExprWithCleanups",
              "CXXUnresolvedConstructExpr", "CXXDependentScopeMemberExpr", "UnresolvedMemberExpr"}
STATIC = re.compile(r"static assertion|constant expression|static_assert|constexpr")
# A mutant's run of a suite is cut at RUN_CAP_FACTOR times the original's longest program run in that suite, at least
# RUN_CAP_FLOOR seconds, at most --cap-run (DESIGN 1337, fix round 1). From money's first source run (415 mutants, 10
# jobs, load 19 to 53): the runs that ended by themselves took at most 8.1 s in the class's tests and 40.4 s in the
# domain, whose run alone takes about 11 s, so 3.7 times the lone run under that load; 8 leaves twice that again for a
# load twice as high; the floor keeps a suite whose lone run is a second (the class's tests) from a cap the start-up
# noise of a loaded machine reaches. The four runs that hung there were cut at 603 s each, 23 % of the run's
# job-seconds; under these caps at 30 s and about 90 s.
RUN_CAP_FACTOR = 8
RUN_CAP_FLOOR = 30
# A cut run is run again alone under RERUN_FACTOR times its cap (DESIGN 1337, fix round 2): alone, the load of the
# other jobs that slowed it is gone, and four times the cap is 32 times the original's run; a mutant that only slows
# the program (a fast path or a shortcut taken out) and ends within that is classed by its result, so it is not
# hidden among the kills. A run that hangs costs its cap and four times it: in money's first source run 30 + 120 s in
# the class's tests and about 88 + 352 s in the domain, where the fixed cap took 603 s.
RERUN_FACTOR = 4
KILLS = ("killed", "killed-by-time")
CAPS_HEAD = "id\tsuite\tphase\tcap_run\toriginal_seconds\tcap_run_given"


def run_cap(original_seconds, given, floor=RUN_CAP_FLOOR):
    """the run cap of a suite whose original's longest program ran original_seconds: RUN_CAP_FACTOR times it, at least
    `floor` (--cap-floor, RUN_CAP_FLOOR), at most `given` (--cap-run)"""
    return int(min(given, max(floor, RUN_CAP_FACTOR * original_seconds + 0.999)))


# ----------------------------------------------------------------------------- make
def rng(n):
    return proof_ast.node_range(n)


def stmt_end(src, n):
    r = rng(n)
    if r is None:
        return None
    e = r[1]
    if n.get("kind") in ("IfStmt", "ForStmt", "WhileStmt", "CXXTryStmt"):
        return e
    j = e
    while j < len(src) and src[j] in " \t\n":
        j += 1
    return j + 1 if j < len(src) and src[j] == ";" else e


class Sites:
    def __init__(self, src):
        self.src = src
        self.list = []   # (begin, end, replacement, operator, change, function)
        self.fn = "?"

    def add(self, b, e, rep, op, what):
        if b is not None and e is not None and b < e:
            self.list.append((b, e, rep, op, what, self.fn))

    def operator_at(self, lhs, rhs, opstr):
        a, b = rng(lhs), rng(rhs)
        if a is None or b is None:
            return None
        piece = self.src[a[1]:b[0]]
        k = piece.find(opstr)
        while k >= 0:
            after = piece[k + len(opstr):k + len(opstr) + 1]
            before = piece[k - 1:k] if k else ""
            if after not in "=<>&|+-" and before not in "=<>!&|+-":
                return a[1] + k
            k = piece.find(opstr, k + 1)
        return None

    def expr(self, n, parent=None):
        """the operator, literal, call and condition sites of an expression"""
        k = n.get("kind")
        inner = [x for x in n.get("inner", []) if isinstance(x, dict)]
        if k in ("BinaryOperator", "CXXOperatorCallExpr"):
            op = n.get("opcode")
            if k == "CXXOperatorCallExpr" and inner:
                callee = json.dumps(inner[0])
                op = next((o for o in sorted(set(REL) | set(AOR), key=len, reverse=True) if '"operator' + o + '"' in callee), None)
            pair = (inner[0], inner[1]) if k == "BinaryOperator" and len(inner) >= 2 else (inner[1], inner[2]) if len(inner) >= 3 else None
            if op and pair:
                pos = self.operator_at(pair[0], pair[1], op)
                if pos is not None:
                    for rep in REL.get(op, []):
                        self.add(pos, pos + len(op), rep, "REL", "%s -> %s" % (op, rep))
                    for rep in AOR.get(op, []):
                        self.add(pos, pos + len(op), rep, "AOR", "%s -> %s" % (op, rep))
        if k == "UnaryOperator":
            op = n.get("opcode")
            r = rng(n)
            if r is not None:
                text = self.src[r[0]:r[1]]
                if op == "!" and text.startswith("!"):
                    self.add(r[0], r[0] + 1, "", "NEG", "!x -> x")
                elif op in ("++", "--"):
                    other = "--" if op == "++" else "++"
                    pos = text.find(op)
                    if pos >= 0:
                        self.add(r[0] + pos, r[0] + pos + 2, other, "AOR", "%s -> %s" % (op, other))
        if k == "IntegerLiteral":
            r = rng(n)
            if r is not None:
                text = self.src[r[0]:r[1]]
                try:
                    v = int(text.rstrip("uUlL"), 0)
                except ValueError:
                    v = None
                if v is not None:
                    self.add(r[0], r[1], str(v + 1), "OBO", "%s -> %d" % (text, v + 1))
                    if v > 0:
                        self.add(r[0], r[1], str(v - 1), "OBO", "%s -> %d" % (text, v - 1))
        if k in ("CallExpr", "CXXMemberCallExpr", "CXXDependentScopeMemberExpr", "UnresolvedMemberExpr"):
            r = rng(n)
            if r is not None:
                text = self.src[r[0]:r[1]]
                if re.fullmatch(r"((this->|other\.|small\.|large\.|c\.)?size\(\))", text):
                    self.add(r[0], r[1], "(%s + 1)" % text, "OBO", "%s -> %s + 1" % (text, text))
                    self.add(r[0], r[1], "(%s - 1)" % text, "OBO", "%s -> %s - 1" % (text, text))
        if k == "ArraySubscriptExpr" and len(inner) == 2:
            r = rng(inner[1])
            if r is not None:
                text = self.src[r[0]:r[1]]
                self.add(r[0], r[1], "(%s) + 1" % text, "OBO", "[%s] -> [%s + 1]" % (text, text))
        if k in ("IfStmt", "WhileStmt", "ForStmt", "ConditionalOperator"):
            cond = None
            if k == "ForStmt":
                # inner: the init, the condition's variable, the condition, the step, the body; an absent one is {}
                raw = n.get("inner", [])
                cond = raw[2] if len(raw) >= 3 and isinstance(raw[2], dict) and raw[2] else None
            elif inner:
                cond = inner[0]
            if cond:
                r = rng(cond)
                if r is not None:
                    self.add(r[0], r[1], "!(%s)" % self.src[r[0]:r[1]], "NEG",
                             "the condition negated" + (" (if constexpr)" if n.get("isConstexpr") else ""))
        if k == "CompoundStmt":
            for s in inner:
                if s.get("kind") in STMT_KINDS:
                    r = rng(s)
                    e = stmt_end(self.src, s)
                    if r is not None and e is not None:
                        text = " ".join(self.src[r[0]:e].split())
                        self.add(r[0], e, ";", "SDL", "removed: " + (text if len(text) < 60 else text[:57] + "..."))
        if k == "CXXTryStmt" and inner and inner[0].get("kind") == "CompoundStmt":
            r, t = rng(n), rng(inner[0])
            if r is not None and t is not None:
                self.add(r[0], r[1], self.src[t[0]:t[1]], "EXC", "try and its handlers replaced by the try body")
        for x in n.get("inner", []):
            if isinstance(x, dict):
                self.expr(x, k)

    def function(self, fn, name):
        """a function's body, and its requires-clause (the expression child that is no parameter and no body)"""
        self.fn = name
        for x in fn.get("inner", []):
            k = x.get("kind")
            if k == "CompoundStmt":
                self.expr(x)
            elif k not in ("ParmVarDecl", "TemplateTypeParmDecl", "NonTypeTemplateParmDecl", "CXXCtorInitializer") and k and k.endswith("Expr"):
                r = rng(x)
                if r is not None:
                    self.add(r[0], r[1], "(!%s)" % self.src[r[0]:r[1]], "NEG", "the requires-clause negated")
                self.expr(x)
            elif k == "CXXCtorInitializer":
                for y in x.get("inner", []):
                    self.expr(y)


def collect(node, sites, src, seen, name=None):
    k = node.get("kind") or ""
    if k.endswith("SpecializationDecl"):
        return   # an instantiation: the template's own text is read once
    if k in proof_ast.FUNCS:
        nm = node.get("name", name or "?")
        key = proof_ast.node_range(node, expand=True)
        if key is not None and key not in seen and any(x.get("kind") == "CompoundStmt" or (x.get("kind") or "").endswith("Expr") for x in node.get("inner", [])):
            seen.add(key)
            sites.function(node, nm + " " + node.get("type", {}).get("qualType", ""))
        return
    if k == "VarDecl" and node.get("inner"):
        key = proof_ast.node_range(node, expand=True)
        if key is not None and key not in seen:
            seen.add(key)
            sites.fn = node.get("name", "?")
            for x in node.get("inner", []):
                sites.expr(x)
        return
    for x in node.get("inner", []):
        if isinstance(x, dict):
            collect(x, sites, src, seen, name)


def is_source(path):
    return path.endswith((".cpp", ".cc", ".cxx", ".mm"))


def make(header, out, root, filters, cmd):
    src = proof_ast.read_source(os.path.join(root, header))
    tu = "#include <%s>\n" % header
    tops = []
    real = os.path.realpath(os.path.join(root, header))
    for flt in filters:
        # a declaration of another file (std::erase) has offsets of that file: only the mutated file's are read
        tops += [o for o in proof_ast.dump(cmd, [root], tu, flt)
                 if (o.get("loc", {}).get("file", "").endswith(header) if not is_source(header)
                     else proof_ast.file_of(o, root) == real)]
    sites, seen = Sites(src), set()
    for t in tops:
        collect(t, sites, src, seen)
    if os.path.exists(out):
        raise proof_ast.Refused("%s exists: give a new directory" % out)
    os.makedirs(out)
    rows, texts, k = [], set(), 0
    for b, e, rep, op, what, fn in sorted(set(sites.list)):
        text = src[:b] + rep + src[e:]
        if text == src or text in texts:
            continue
        texts.add(text)
        d = os.path.join(out, str(k), os.path.dirname(header))
        os.makedirs(d, exist_ok=True)
        proof_ast.write_source(os.path.join(out, str(k), header), text)
        rows.append("%d\t%d\t%s\t%s\t%s" % (k, src.count("\n", 0, b) + 1, op, fn.replace("\t", " "), what.replace("\t", " ")))
        k += 1
    with open(os.path.join(out, "table.tsv"), "w") as f:
        f.write("id\tline\top\tfunction\tchange\n" + "\n".join(rows) + "\n")
    with open(os.path.join(out, "header.txt"), "w") as f:
        f.write(header + "\n")
    print("proof_mutants: %s: %d mutants" % (header, k))
    return 0


# ----------------------------------------------------------------------------- run
def run_cmd(cmd, cap, cwd=None):
    t = time.time()
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=cap, cwd=cwd)
        return p.returncode, p.stdout + p.stderr, time.time() - t
    except subprocess.TimeoutExpired as e:
        out = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        return "timeout", out, time.time() - t


class Build:
    """the build directory's commands for a program: each source's compile command and the link command"""

    def __init__(self, build):
        self.build = os.path.abspath(build)
        self.cache = {}

    def commands(self, target):
        if target not in self.cache:
            exe = os.path.join("tests", target) if not os.path.isabs(target) else target
            r = subprocess.run(["ninja", "-C", self.build, "-t", "commands", exe], capture_output=True, text=True)
            if r.returncode != 0:
                raise proof_ast.Refused("ninja -t commands %s: %s" % (exe, r.stderr.strip()[-500:]))
            self.cache[target] = r.stdout.splitlines()
        return self.cache[target]

    def compile_of(self, target, source):
        for line in self.commands(target):
            if re.search(r"\s-c\s+%s(\s|$)" % re.escape(source), line):
                return line
        raise proof_ast.Refused("the build has no compile command of %s in %s" % (source, target))

    def link_of(self, target):
        for line in self.commands(target):
            if re.search(r"\s-o\s+\S*%s(\s|$)" % re.escape(target), line) and not re.search(r"\s-c\s", line):
                return line
        raise proof_ast.Refused("the build has no link command of %s" % target)


def compile_line(line, front, obj, syntax_only=False, source=None):
    """the build's compile command with the front directory first (its path written as `front` in the object, so
    that two fronts holding the same header give the same bytes), no PCH, no plugin, no dependency file; with
    `source`, that file compiled in place of the command's (a mutant of a library's source in the front)"""
    line = re.sub(r"^:\s*&&\s*", "", line).strip()
    line = re.sub(r"\s*&&\s*:\s*$", "", line)
    toks = shlex.split(line)
    out, i = [toks[0], "-I" + front, "-ffile-prefix-map=%s=front" % os.path.abspath(front)], 1
    while i < len(toks):
        t = toks[i]
        if t == "-Xclang" and i + 1 < len(toks) and toks[i + 1] in ("-include-pch", "-include"):
            i += 4
            continue
        if t.startswith("-fplugin") or t in ("-Winvalid-pch", "-fpch-instantiate-templates", "-MD"):
            i += 1
            continue
        if t in ("-MT", "-MF", "-o"):
            i += 2
            continue
        if t == "-c":
            out += (["-fsyntax-only"] if syntax_only else ["-c", "-o", obj]) + [source or toks[i + 1]]
            i += 2
            continue
        out.append(t)
        i += 1
    return out


def object_of(line):
    """the object a compile command writes (its -o), from the build directory"""
    toks = shlex.split(re.sub(r"\s*&&\s*:\s*$", "", re.sub(r"^:\s*&&\s*", "", line).strip()))
    return toks[toks.index("-o") + 1] if "-o" in toks else None


def link_line(line, target, objs, exe):
    """the build's link command with the program's own objects replaced by main.cpp's and the ones given"""
    line = re.sub(r"^:\s*&&\s*", "", line).strip()
    line = re.sub(r"\s*&&\s*:\s*$", "", line)
    toks = shlex.split(line)
    out, i, placed = [], 0, False
    while i < len(toks):
        t = toks[i]
        if t == "-o":
            out += ["-o", exe]
            i += 2
            continue
        if t.endswith(".o") and ("/%s.dir/" % target) in t:
            if t.endswith("/main.cpp.o"):
                out.append(t)
            if not placed:
                out += objs
                placed = True
            i += 1
            continue
        out.append(t)
        i += 1
    return out


def parse_suite(spec):
    m = re.match(r"^(?P<all>-)?(?P<name>[\w.-]+)=(?P<target>[\w.-]+):(?P<srcs>[^:]+)(:(?P<filter>.+))?$", spec)
    if not m:
        raise proof_ast.Refused("a suite is NAME=TARGET:SOURCE[,SOURCE...][:FILTER], not `%s`" % spec)
    return {"name": m.group("name"), "every": bool(m.group("all")), "target": m.group("target"),
            "sources": m.group("srcs").split(","), "filter": m.group("filter") or "*"}


def compile_kind(log):
    errs = [l for l in log.splitlines() if " error: " in l or l.startswith("error:")]
    if not errs:
        return "nocompile", "link or tool error: " + " ".join(log.split())[-160:]
    # a static_assert or a constant expression that fails (a contract checked at compile time) ends the mutant,
    # also beside other errors the change brings (a member a requires-clause took away)
    hit = next((l for l in errs if STATIC.search(l)), None)
    if hit is not None:
        return "killed", "compile: " + hit.split(" error: ", 1)[-1][:150]
    return "nocompile", errs[0].split(" error: ", 1)[-1][:160]


def gtest_failures(log):
    failed = sorted(set(re.findall(r"\[  FAILED  \] (\S+)", log)))
    clause = re.search(r"^\s+\d+\s+(\S.*)$", log, re.M)
    first = (": " + clause.group(1)[:140]) if clause and "clauses reported" in log else ""
    return ",".join(failed[:3]) + first


def library_objects(suite, build, root, front, work, caps, opt, lib, original=None):
    """the class's source files (`lib`, from the root) compiled with the front directory in front, each the file in
    the front where it holds one (a source mutant) else the tree's: (objects, a failure (kind, detail) or None, how
    many are byte for byte the original's)"""
    objs, same = [], 0
    for rel in lib:
        mine = os.path.join(front, rel)
        line = build.compile_of(suite["target"], os.path.join(root, rel))
        obj = os.path.join(work, "lib_" + os.path.basename(rel) + ".o")
        rc, log, _ = run_cmd(compile_line(line, front, obj, source=mine if os.path.exists(mine) else None)
                             + ([opt] if opt else []), caps["build"], cwd=build.build)
        if rc == "timeout":
            return objs, ("killed", "%s: no compile within %d s" % (rel, caps["build"])), same
        if rc != 0:
            return objs, compile_kind(log), same
        if original is not None and original.get("lib:" + rel) is not None and read_bytes(obj) == original["lib:" + rel]:
            same += 1
        objs.append(obj)
    return objs, None, same


def run_suite(suite, build, root, front, work, caps, opt=None, logdir=None, original=None, lib=(), source_mutant=False,
              times=None):
    """killed / survived / nocompile / cut (every reason a run the cap cut), the detail, the seconds; with logdir, each
    source's compile or run output kept
    there as <suite>_<source>.log; with original ({source: the original's object}), a source whose object is the
    original's is not linked or run. `lib`: the class's source files, compiled with the front and linked in front of
    the library, whose objects for them the linker then leaves out (DESIGN 1337). A source mutant
    (`source_mutant`) changes none of the suite's sources: their objects are the build's own, and a constant suite
    (an `@` source) has nothing to see. `times` ({}), when given, gets each program's run time in seconds by source"""
    t0 = time.time()
    os.makedirs(work, exist_ok=True)
    reasons, nocompile, unchanged, ran, cut = [], None, 0, 0, 0
    lib_objs, failed, same = library_objects(suite, build, root, front, work, caps, opt, lib, original) if lib else ([], None, 0)
    if failed is not None:
        kind, why = failed
        return ("killed" if kind == "killed" else "nocompile"), "library: " + why, time.time() - t0
    lib_same = bool(lib) and same == len(lib)
    for src in suite["sources"]:
        syntax = src.startswith("@")
        rel = src.lstrip("@")
        path = os.path.join(root, rel)
        line = build.compile_of(suite["target"], path)
        if source_mutant:
            if syntax or lib_same:
                unchanged += 1
                continue
            obj = os.path.join(build.build, object_of(line))
            rc, log = 0, ""
        else:
            obj = os.path.join(work, os.path.basename(rel) + ".o")
            rc, log, _ = run_cmd(compile_line(line, front, obj, syntax) + ([opt] if opt and not syntax else []), caps["build"], cwd=build.build)
        if logdir and (rc != 0 or syntax):
            keep_log(logdir, suite, rel, log)
        if rc == "timeout":
            reasons.append("%s: no compile within %d s" % (rel, caps["build"]))
        elif rc != 0:
            kind, why = compile_kind(log)
            if kind == "nocompile":
                nocompile = nocompile or "%s: %s" % (os.path.basename(rel), why)
            else:
                reasons.append("%s: %s" % (os.path.basename(rel), why))
        elif not syntax and not source_mutant and original is not None and original.get(rel) is not None \
                and read_bytes(obj) == original[rel] and (not lib or lib_same):
            unchanged += 1
            os.remove(obj)
        elif not syntax:
            ran += 1
            exe = os.path.join(work, "prog")
            rc, log, _ = run_cmd(link_line(build.link_of(suite["target"]), suite["target"], [obj] + lib_objs, exe), caps["build"], cwd=build.build)
            if rc != 0:
                nocompile = nocompile or "link: " + " ".join(log.split())[-160:]
            else:
                rc, log, secs = run_cmd([exe, "--gtest_brief=1", "--gtest_filter=" + suite["filter"]], caps["run"], cwd=work)
                if times is not None:
                    times[rel] = secs
                if logdir:
                    keep_log(logdir, suite, rel, log)
                if rc == "timeout":
                    reasons.append("%s: no end within %d s" % (os.path.basename(rel), caps["run"]))
                    cut += 1
                elif rc != 0:
                    reasons.append("%s: %s" % (os.path.basename(rel), gtest_failures(log) or "exit %s" % rc))
            for f in ([obj] if not source_mutant else []) + [exe]:
                if os.path.exists(f):
                    os.remove(f)
        if reasons and not suite["every"]:
            break
        if nocompile:
            break
    for f in lib_objs:
        if os.path.exists(f):
            os.remove(f)
    if nocompile and not reasons:
        return "nocompile", nocompile, time.time() - t0
    if reasons:
        # a run the cap cut is no kill by itself: classed after a run alone under a longer cap (DESIGN 1337, fix
        # round 2)
        return ("cut" if cut == len(reasons) else "killed"), " | ".join(reasons), time.time() - t0
    return "survived", ("unchanged objects: %d of %d run-time sources not run" % (unchanged, unchanged + ran)
                        if unchanged else ""), time.time() - t0


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def keep_log(logdir, suite, rel, log):
    os.makedirs(logdir, exist_ok=True)
    with open(os.path.join(logdir, "%s_%s.log" % (suite["name"], os.path.basename(rel))), "w") as f:
        f.write(log if isinstance(log, str) else str(log))


def original_objects(build, root, front, work, suite, caps, opt, lib=()):
    """{source: the object of each run-time source of the suite compiled against the header in front}, and of each
    of the class's source files as `lib:<source>`"""
    out = {}
    os.makedirs(work, exist_ok=True)
    objs, failed, _ = library_objects(suite, build, root, front, work, caps, opt, lib)
    if failed is not None:
        raise proof_ast.Refused("the original source does not compile in suite %s: %s" % (suite["name"], failed[1]))
    for rel, obj in zip(lib, objs):
        out["lib:" + rel] = read_bytes(obj)
        os.remove(obj)
    for src in suite["sources"]:
        if src.startswith("@"):
            continue
        path = os.path.join(root, src)
        obj = os.path.join(work, os.path.basename(src) + ".o")
        rc, log, _ = run_cmd(compile_line(build.compile_of(suite["target"], path), front, obj) + ([opt] if opt else []),
                             caps["build"], cwd=build.build)
        if rc != 0:
            raise proof_ast.Refused("the original does not compile in suite %s: %s" % (suite["name"], " ".join(str(log).split())[-300:]))
        out[src] = read_bytes(obj)
        os.remove(obj)
    return out


def run(mdir, build_dir, suites, jobs, ids, root, same, caps, opt, sources=()):
    build = Build(build_dir)
    table = [l.split("\t") for l in proof_ast.read(os.path.join(mdir, "table.tsv")).splitlines()[1:] if l.strip()]
    header = proof_ast.read(os.path.join(mdir, "header.txt")).strip()
    # the class's source files: a header mutant compiles each with the front, a source mutant its own file
    source_mutant = is_source(header)
    lib = [header] if source_mutant else list(sources)
    want = [int(r[0]) for r in table] if not ids else ids
    # a mutant without its header would compile the tree's own: the original's result taken for the mutant's
    missing = [k for k in want if not os.path.exists(os.path.join(mdir, str(k), header))]
    if missing:
        raise proof_ast.Refused("%d mutants of the run have no header in %s (the first: %s): name the ones there with "
                                "--ids" % (len(missing), mdir, ", ".join(str(k) for k in missing[:5])))
    res_path = os.path.join(mdir, "results.tsv")
    done = set()
    if os.path.exists(res_path):
        for l in proof_ast.read(res_path).splitlines()[1:]:
            if l.strip():
                done.add(int(l.split("\t")[0]))
    else:
        with open(res_path, "w") as f:
            f.write("id\tunchanged\t" + "\t".join("%s\t%s_detail\t%s_seconds" % (s["name"], s["name"], s["name"]) for s in suites) + "\n")
    lock = threading.Lock()
    originals = {}
    todo = [k for k in want if k not in done]
    # each suite's run cap: --cap-run, or with --unchanged a multiple of the original's run with a floor (run_cap)
    suite_caps = {s["name"]: dict(caps) for s in suites}
    caps_path = os.path.join(mdir, "caps.tsv")
    if os.path.exists(caps_path) and proof_ast.read(caps_path).splitlines()[:1] != [CAPS_HEAD]:
        raise proof_ast.Refused("%s is of another form than `%s`: a run of an older tool" % (caps_path, CAPS_HEAD.replace("\t", " ")))
    pending = cut_rows(res_path, suites, set(want))
    if same and (todo or pending):
        # the original passes every suite, and its objects: a mutant's object equal to one runs the same program
        orig = os.path.join(mdir, "_original")
        os.makedirs(os.path.join(orig, os.path.dirname(header)), exist_ok=True)
        shutil.copyfile(os.path.join(root, header), os.path.join(orig, header))
        lines = []
        for s in suites:
            work = os.path.join(mdir, "run", "_original", s["name"])
            times = {}
            state, detail, _ = run_suite(dict(s, every=True), build, root, orig, work, caps, opt, lib=lib, times=times)
            if state != "survived":
                raise proof_ast.Refused("the original does not pass suite %s (%s): %s" % (s["name"], state, detail))
            originals[s["name"]] = original_objects(build, root, orig, work, s, caps, opt, lib)
            longest = max(times.values()) if times else 0.0
            suite_caps[s["name"]]["run"] = run_cap(longest, caps["run"], caps["floor"])
            lines.append("%s\t%d\t%.1f\t%d" % (s["name"], suite_caps[s["name"]]["run"], longest, caps["run"]))
        shutil.rmtree(os.path.join(mdir, "run", "_original"), ignore_errors=True)
    else:
        lines = ["%s\t%d\t-\t%d" % (s["name"], caps["run"], caps["run"]) for s in suites]
    original_secs = {l.split("\t")[0]: l.split("\t")[2] for l in lines}
    if not os.path.exists(caps_path):
        with open(caps_path, "w") as f:
            f.write(CAPS_HEAD + "\n")

    def cap_row(k, name, phase, cap):
        # appended, never rewritten: each row keeps the cap it ran under (DESIGN 1337, fix round 2)
        with lock:
            with open(caps_path, "a") as f:
                f.write("%d\t%s\t%s\t%d\t%s\t%d\n" % (k, name, phase, cap, original_secs[name], caps["run"]))

    if todo:
        for l in lines:
            n, c, o, g = l.split("\t")
            print("proof_mutants: suite %s runs under a cap of %s s (%s)" % (
                n, c, "--cap-run, no --unchanged" if o == "-" else "%d x the original's %s s, at least %d s, at most --cap-run %s s"
                % (RUN_CAP_FACTOR, o, caps["floor"], g)))

    def one(k):
        front = os.path.join(mdir, str(k))
        work = os.path.join(mdir, "run", str(k))
        os.makedirs(work, exist_ok=True)
        cols = []
        for s in suites:
            cols.append(run_suite(s, build, root, front, os.path.join(work, s["name"]), suite_caps[s["name"]], opt,
                                  original=originals.get(s["name"]), lib=lib, source_mutant=source_mutant))
        shutil.rmtree(work, ignore_errors=True)
        for s in suites:
            cap_row(k, s["name"], "first", suite_caps[s["name"]]["run"])
        seen = ",".join(s["name"] for s, c in zip(suites, cols) if c[1].startswith("unchanged objects")) or "-"
        line = "%d\t%s\t" % (k, seen) + "\t".join("%s\t%s\t%.1f" % (a, clean(b), c) for a, b, c in cols)
        with lock:
            with open(res_path, "a") as f:
                f.write(line + "\n")
        return k

    t0 = time.time()
    with concurrent.futures.ThreadPoolExecutor(max(1, jobs)) as ex:
        for _ in ex.map(one, todo):
            pass
    print("proof_mutants: %d mutants run in %.0f s with %d jobs (%d done before)" % (len(todo), time.time() - t0, jobs, len(done)))
    # every mutant with a cut run, run again alone in each suite that cut it, under RERUN_FACTOR times the cap that
    # cut it, at most --cap-run: cut again is killed-by-time, else the run's own result (DESIGN 1337, fix round 2)
    pending = cut_rows(res_path, suites, set(want))
    t1 = time.time()
    first_caps = row_caps(caps_path, "first")
    for k in sorted(pending):
        row = pending[k]
        for i, s in enumerate(suites):
            if row[2 + 3 * i] != "cut":
                continue
            first = first_caps.get((k, s["name"]), suite_caps[s["name"]]["run"])
            again = min(RERUN_FACTOR * first, caps["run"])
            if again <= first:
                row[2 + 3 * i] = "killed-by-time"
                row[3 + 3 * i] = clean("cut at %d s, no longer cap to run it under (--cap-run %d s): %s"
                                       % (first, caps["run"], row[3 + 3 * i]))
                continue
            work = os.path.join(mdir, "run", str(k))
            st, det, secs = run_suite(s, build, root, os.path.join(mdir, str(k)), os.path.join(work, s["name"]),
                                      dict(suite_caps[s["name"]], run=again), opt, original=originals.get(s["name"]),
                                      lib=lib, source_mutant=source_mutant)
            shutil.rmtree(work, ignore_errors=True)
            cap_row(k, s["name"], "again", again)
            if st == "cut":
                row[2 + 3 * i] = "killed-by-time"
                row[3 + 3 * i] = clean("cut at %d s and again, alone, at %d s: %s" % (first, again, det))
            else:
                row[2 + 3 * i] = st
                row[3 + 3 * i] = clean("cut at %d s, ended alone under %d s: %s" % (first, again, det or st))
            row[4 + 3 * i] = "%.1f" % (float(row[4 + 3 * i]) + secs)
        rewrite_row(res_path, row)
    if pending:
        print("proof_mutants: %d mutants with a cut run run again alone in %.0f s" % (len(pending), time.time() - t1))
    return 0


def clean(text):
    return text.replace("\t", " ").replace("\n", " ")


def cut_rows(res_path, suites, ids):
    """{id: its results.tsv row} of the mutants of the run with a suite's state `cut`"""
    out = {}
    if os.path.exists(res_path):
        for l in proof_ast.read(res_path).splitlines()[1:]:
            c = l.split("\t")
            if l.strip() and int(c[0]) in ids and "cut" in c[2::3][:len(suites)]:
                out[int(c[0])] = c
    return out


def row_caps(caps_path, phase):
    """{(id, suite): the cap} of caps.tsv's rows of a phase, the last row of each"""
    out = {}
    if os.path.exists(caps_path):
        for l in proof_ast.read(caps_path).splitlines()[1:]:
            c = l.split("\t")
            if len(c) == 6 and c[2] == phase:
                out[(int(c[0]), c[1])] = int(c[3])
    return out


def rewrite_row(res_path, row):
    """results.tsv with the row of row[0]'s mutant replaced, through a file put in its place whole"""
    lines = proof_ast.read(res_path).splitlines()
    lines = [("\t".join(row) if l.split("\t")[0] == row[0] else l) for l in lines if l.strip()]
    tmp = res_path + ".new"
    with open(tmp, "w") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(tmp, res_path)


def one_front(front, build_dir, suites, root, caps, opt, sources=()):
    build = Build(build_dir)
    failed = 0
    for s in suites:
        s = dict(s, every=True)
        work = os.path.join(os.path.abspath(front), "_run", s["name"])
        state, detail, secs = run_suite(s, build, root, os.path.abspath(front), work, caps, opt,
                                        os.path.join(os.path.abspath(front), "_logs"), lib=list(sources))
        print("%-10s %-10s %.0f s  %s" % (s["name"], state, secs, detail))
        failed += state != "survived"
        shutil.rmtree(os.path.join(os.path.abspath(front), "_run"), ignore_errors=True)
    return 1 if failed else 0


# ----------------------------------------------------------------------------- summary
def summary(mdir):
    table = {}
    for l in proof_ast.read(os.path.join(mdir, "table.tsv")).splitlines()[1:]:
        if l.strip():
            k, ln, op, fn, what = l.split("\t")
            table[k] = (int(ln), op, fn.split(" ")[0], what)
    lines = proof_ast.read(os.path.join(mdir, "results.tsv")).splitlines()
    head = lines[0].split("\t")
    names = [head[i] for i in range(2, len(head), 3)]
    res = {l.split("\t")[0]: l.split("\t") for l in lines[1:] if l.strip()}
    from collections import Counter, OrderedDict
    tot, rows = Counter(), OrderedDict()
    for k in sorted(table, key=lambda x: (table[x][0], int(x))):
        fn = table[k][2]
        r = rows.setdefault(fn, Counter())
        r["made"] += 1
        tot["made"] += 1
        if k not in res:
            r["not run"] += 1
            tot["not run"] += 1
            continue
        states = [res[k][2 + 3 * i] for i in range(len(names))]
        if "nocompile" in states:
            key = "nocompile"
        elif "cut" in states:
            key = "cut"  # not yet run again: neither a kill nor a survivor
        else:
            # a suite that ended the mutant by time alone is named apart: X(t) (DESIGN 1337, fix round 2)
            killed = [n + ("(t)" if st == "killed-by-time" else "") for n, st in zip(names, states) if st in KILLS]
            key = "+".join(killed) if killed else "survived"
        r[key] += 1
        tot[key] += 1
    keys = ["made", "nocompile"] + sorted(k for k in tot if k not in ("made", "nocompile", "survived", "not run", "cut")) \
        + ["cut", "survived", "not run"]
    print("%-26s" % "function" + "".join("%12s" % k[:12] for k in keys))
    for fn, r in rows.items():
        print("%-26s" % fn[:26] + "".join("%12d" % r[k] for k in keys))
    print("%-26s" % "total" + "".join("%12d" % tot[k] for k in keys))
    comp = tot["made"] - tot["nocompile"] - tot["not run"]
    if comp:
        for i, n in enumerate(names):
            run = [res[k] for k in res if k in table and "nocompile" not in res[k][2::3][:len(names)]]
            kn = sum(1 for c in run if c[2 + 3 * i] in KILLS)
            kt = sum(1 for c in run if c[2 + 3 * i] == "killed-by-time")
            pend = sum(1 for c in run if c[2 + 3 * i] == "cut")
            print("killed by %s: %d of %d compiling mutants (%.1f %%), %d of them by time (cut at the cap and again, "
                  "alone, at %d times it); cut and not yet run again: %d" % (n, kn, comp, 100.0 * kn / comp, kt,
                                                                            RERUN_FACTOR, pend))
    caps_path = os.path.join(mdir, "caps.tsv")
    first, again, orig = {}, {}, {}
    if os.path.exists(caps_path) and proof_ast.read(caps_path).splitlines()[:1] == [CAPS_HEAD]:
        for l in proof_ast.read(caps_path).splitlines()[1:]:
            c = l.split("\t")
            if len(c) == 6:
                (first if c[2] == "first" else again)[(c[0], c[1])] = int(c[3])
                orig.setdefault(c[1], Counter())[(c[3], c[4], c[5])] += c[2] == "first"
    for i, n in enumerate(names):
        if n not in orig:
            continue
        used = ", ".join("%s s on %d rows (the original's longest run %s, --cap-run %s s)"
                         % (cap, cnt, "-" if o == "-" else o + " s", g) for (cap, o, g), cnt in sorted(orig[n].items()) if cnt)
        cut = [k for k in res if res[k][2 + 3 * i] in ("cut", "killed-by-time") or (k, n) in again]
        by_time = sum(1 for k in cut if res[k][2 + 3 * i] == "killed-by-time")
        print("suite %s: run cap %s; runs cut: %d, of them killed by time %d, ended alone %d, not yet run again %d" % (
            n, used, len(cut), by_time, sum(1 for k in cut if res[k][2 + 3 * i] not in ("cut", "killed-by-time")),
            sum(1 for k in cut if res[k][2 + 3 * i] == "cut")))
    print("\nruns cut at the cap (DESIGN 1337, fix round 2):")
    for k in sorted(res, key=int):
        for i, n in enumerate(names):
            st = res[k][2 + 3 * i]
            if st in ("cut", "killed-by-time") or (k, n) in again:
                ln, op, fn, what = table[k]
                f, a = first.get((k, n)), again.get((k, n))
                how = ("cut at %s s, not yet run again" % f if st == "cut" else
                       "cut at %s s and again at %s s: killed by time" % (f, a) if st == "killed-by-time" and a else
                       "cut at %s s, no longer cap: killed by time" % f if st == "killed-by-time" else
                       "cut at %s s, ended alone under %s s: %s" % (f, a, st))
                print("  %4s line %4d %s %s: %s  -- %s: %s" % (k, ln, op, fn, what, n, how))
    print("\nsurvivors of every suite:")
    for k in sorted(res, key=int):
        states = [res[k][2 + 3 * i] for i in range(len(names))]
        if all(s == "survived" for s in states):
            ln, op, fn, what = table[k]
            print("  %4s line %4d %s %s: %s" % (k, ln, op, fn, what))
    print("\nended by one suite alone:")
    for k in sorted(res, key=int):
        states = [res[k][2 + 3 * i] for i in range(len(names))]
        ended = [i for i, st in enumerate(states) if st in KILLS]
        if len(ended) == 1 and "nocompile" not in states and "cut" not in states:
            i = ended[0]
            ln, op, fn, what = table[k]
            print("  %4s line %4d %s %s: %s  -- by %s: %s" % (k, ln, op, fn, what, names[i], res[k][3 + 3 * i][:150]))
    return 0


# ----------------------------------------------------------------------------- main
def main(argv):
    if not argv or argv[0] not in ("make", "run", "one", "summary"):
        print(__doc__, file=sys.stderr)
        return 2
    mode = argv[0]
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in argv[1:]), [])
    opts = {"--root": None, "--cxx": None, "--cxx-flags": None, "--jobs": "4", "--cap-build": "900",
            "--cap-run": "600", "--cap-floor": str(RUN_CAP_FLOOR), "--opt": None}
    same = "--unchanged" in args
    args = [a for a in args if a != "--unchanged"]
    lists = {"--suite": [], "--filter": [], "--ids": [], "--source": []}
    pos = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in opts and i + 1 < len(args):
            opts[a] = args[i + 1]
            i += 2
        elif a in lists:
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                lists[a].append(args[i])
                i += 1
        else:
            pos.append(a)
            i += 1
    root = os.path.abspath(opts["--root"] or os.path.dirname(HERE))
    caps = {"build": int(opts["--cap-build"]), "run": int(opts["--cap-run"]), "floor": int(opts["--cap-floor"])}
    try:
        if mode == "make" and len(pos) == 2:
            cls = os.path.splitext(os.path.basename(pos[0]))[0]
            return make(pos[0], os.path.abspath(pos[1]), root, lists["--filter"] or [cls], proof_ast.compiler(opts["--cxx"], opts["--cxx-flags"]))
        suites = [parse_suite(s) for s in lists["--suite"]]
        if mode == "run" and len(pos) == 2 and suites:
            return run(os.path.abspath(pos[0]), pos[1], suites, int(opts["--jobs"]), [int(x) for x in lists["--ids"]], root, same, caps,
                       opts["--opt"], lists["--source"])
        if mode == "one" and len(pos) == 2 and suites:
            return one_front(pos[0], pos[1], suites, root, caps, opts["--opt"], lists["--source"])
        if mode == "summary" and len(pos) == 1:
            return summary(os.path.abspath(pos[0]))
    except proof_ast.Refused as e:
        print("proof_mutants: %s" % e, file=sys.stderr)
        return 2
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
