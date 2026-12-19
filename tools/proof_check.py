#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The check of a class's proof file (DESIGN 1297, 1298 part 5): the part of
the proof that no machine decides, in a form a machine reads, tied to the
other four parts and to the code.

    python3 -I tools/proof_check.py <proof> [--root DIR] [--write] [--cxx CXX] [--cxx-flags FLAGS] [--lean-axioms LOG]

The proof file (# comments; a line that begins with white space continues the item above it):
  header <path>               the class's header
  source <path>...            the source files that define its members (any number of lines, DESIGN 1337)
  class <name>                the class (template)
  contracts <path>            part 1, the contracts (a C++ header of the tests)
  domain <dir>                part 2, the domain programs (TEST(<suite>, <name>) in its .cpp files)
  tie <path>                  part 3, the tie record
  sizes <path>                part 4, the facts of the size obligations
  lean <dir>                  the Lean project whose theorems carry the steps marked `checked lean` (DESIGN 1546)
  == premises                 P<label> [<whose>]: <text>, then `check: <kind> <what>`, kind one of
                                test <Suite.Name> (a TEST of the tree), file <path>, page <path>, spec <section>,
                                named (a premise nothing on this machine checks, named so), or
                                proof <proof file> <label>... (steps of another class's proof, DESIGN 1574), then one
                                `step: <label> <stamp>` line a label, the stamp of that step as its file states it (its
                                line and the lines continuing it, `body:` lines left out); --write fills the stamps
  == invariant                I<n>: <text>, then `check: contract `"<clause>"`` (a clause of the contracts)
  == steps                    <label> argued: <prose> [by <label>, ...]       a step no part checks, argued in prose
                              <label> checked part <1-4>: <where> [by ...]     a step another part checks
                              <label> checked lean <name>[, <name>...]: <statement> [by ...]
                                                     a step Lean's kernel checks: each name a public theorem or
                                                     definition of the `lean` project (a model that carries its
                                                     obligations is cited by its own name)
                              then optional `body: <function key> <stamp>`, the code the step reads (a member of
                              the class, a function of the header or of a source file); --write fills the stamps.
                              A member defined apart from the class is its declaration and each definition, as
                              tools/proof_tie.py stamps it
  == map                      <earlier label> | <part 1-5> | <reference>[; <reference>...]
                              reference: contract `"<clause>"` (part 1), domain <TestName> (part 2), tie <code>
                              (part 3), sizes <label> (part 4), step <label> (part 5)
  == open                     <defect>: <text>, a step the author could not prove (counted, listed, never refused)

A clause of the contracts is a string literal of their code (comments left out) that begins with `pre:`, `post:`,
`throw:` or `I<n>:`; a contract reference names one whole, in its quotes (DESIGN 1298, fix round 1).

Findings (exit 1), one line each:
  K1 a label the sizes file cites (`-> <label>`) that the proof does not define
  K2 a step neither `argued` nor `checked part <1-4>`
  K3 a [by ...] that cites a label the proof does not define
  K4 a premise without its check, or whose check names a test, file or page that is not there; of a `check: proof`:
     a file it cannot read as a proof, a label that is no step there (a premise or a clause of that file carries
     nothing), a cited step without its `step:` line or whose stamp is not the step's today (its statement or mark
     changed since this proof read it), a `step:` line its check does not cite, a file that reaches this one again
     through such premises (directly or through others: a ring); the other file is read as text, none of its checks
     run
  K5 an invariant clause without a contract check, or whose text is no clause of the contracts
  K6 a body stamp that is not the stamp of today's code, or a body key the header does not declare
  K7 a map row whose part is not 1 to 5, whose reference does not resolve, or a label mapped twice
  K8 a step or premise nothing cites (no other step, no map row, no sizes fact): dead text
  K9 an `argued` or `assume` line of the sizes file citing a step another part checks: an argued site or an assumed
     fact is carried by a premise, an `argued` step (prose the reviewer judges) or a `checked lean` step
  K10 a `checked lean` name the Lean project does not declare as a public theorem or definition, a proof with such
     a step and no `lean` line, or, with --lean-axioms, a name the build's axioms log does not hold, a log without
     the line that leanchecker replayed the build or without the line that tools/proof_lean.py built it with every
     step confined, that every file of the project was read by the toolchain's own parser before any compile and
     held to the closed form's list (so that the declarations are the ones Lean elaborates from the text), and that
     every fact of the log was read from the declarations the kernel accepted in its reader's own replay of the
     library's module files, never from a file's lookup table, the toolchain's digest taken before the build and
     after the reader (rounds 3 to 6), a name whose module that replay did not cover, or a name whose statement the
     log does not give
  K11 with --lean-axioms: a `checked lean` name whose axioms are not within propext, Classical.choice, Quot.sound
  K12 a `checked lean` step without a `body:` line; a model the step's names rest on (every definition of the
     library their declarations' texts reach, word by word, in any file) whose tie (`-- tie: <this proof> | <body
     key> | <stamp>`, directly above it) names a body the step does not read, or one of its bodies at another
     stamp than the step's (one stamp: this tool's, which K6 holds to today's code); a body of the step no such
     model ties; a tie line of this proof above no definition, or that no step's names reach; in a file of models
     (a file of a directory where a file holds a tie of this proof) a definition with neither a tie nor a
     `-- untied: <why>` mark (directly above it, or at the end of its first line), or with both; such a mark above
     no definition
  K13 the Lean project outside its closed form (tools/proof_lean.py form_findings): a word that takes something
     on trust, runs a program of the project or gives it a syntax of its own, outside comments and strings (each
     file read two ways that share every boundary: its strings plain, and every string's `{...}` as code; a place
     where Lean's lexing and this reading may disagree, a file that can be read two ways), a macro in any form among
     them (round 6); a `variable` other than implicit binders of types; a `#` command other than `#check` and
     `#print`; an attribute other than the few that steer rewriting, unfolding and inlining (`init` above all,
     which runs a program at every import); an import of a module outside the library; a key or value of
     lakefile.toml outside its form; a lakefile.lean; a package in lake-manifest.json. This reading needs no Lean
     and is a first pass; the build decides the closed form by the toolchain's own parser (tools/proof_lean.py
     parsed_form, round 6), whose word K10 requires in the log
  K14 with --lean-axioms: a `checked lean` name whose statement as the kernel holds it (the log's) has a binder
     its source statement does not show (an instance binder whose class the statement's text does not name, a
     named binder whose name it does not hold), or takes an instance of a class of the toolchain at types of the
     toolchain other than the one the toolchain itself gives (round 3: `n ≤ 64` under another `LE Nat`)
Without --lean-axioms the axioms of K10 and K11 are not read (the summary says so); the ctest money_proof_lean
builds the project and passes its log (tools/proof_lean.py check).
Exit 0: none; 1: findings; 2: a file it cannot read. The tool decides form and agreement with the code and the
other parts; whether a step follows is the reviewer's.
"""
import hashlib
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import proof_ast  # noqa: E402
import proof_lean  # noqa: E402

SECTIONS = ("premises", "invariant", "steps", "map", "open")


def parse(path):
    R = {"header": None, "class": None, "sources": [], "contracts": None, "domain": None, "tie": None, "sizes": None,
         "lean": None,
         "premises": {}, "invariant": {}, "steps": {}, "map": [], "open": [], "lines": proof_ast.read(path).splitlines()}
    section, cur = None, None
    for no, raw in enumerate(R["lines"], 1):
        if not raw.strip() or raw.lstrip().startswith("#"):
            continue
        if raw.startswith("== "):
            section = raw[3:].strip()
            if section not in SECTIONS:
                raise proof_ast.Refused("%s:%d: no section `%s`" % (path, no, section))
            cur = None
            continue
        if section is None:
            w = raw.split(None, 1)
            if w[0] == "source" and len(w) == 2:
                R["sources"] += w[1].split()
                continue
            if w[0] in ("header", "class", "contracts", "domain", "tie", "sizes", "lean") and len(w) == 2:
                R[w[0]] = w[1].strip()
                continue
            raise proof_ast.Refused("%s:%d: a line it cannot read: `%s`" % (path, no, raw.strip()))
        cont = raw[0].isspace()
        s = raw.strip()
        if cont:
            if cur is None:
                raise proof_ast.Refused("%s:%d: a continued line with no item above it" % (path, no))
            cur["more"].append((no, s))
            continue
        if section == "map":
            parts = [x.strip() for x in s.split("|")]
            R["map"].append({"no": no, "parts": parts})
            cur = None
            continue
        if section == "open":
            R["open"].append((no, s))
            cur = None
            continue
        m = re.match(r"^([A-Za-z][\w-]*)( \[[^\]]*\])?(?: (argued|checked part (\d)(?:: ([^\[]*))?|checked lean ([^:]+)))?:\s*(.*)$", s) \
            if section == "steps" else re.match(r"^([A-Za-z][\w-]*)( \[[^\]]*\])?:\s*(.*)$", s)
        if not m:
            raise proof_ast.Refused("%s:%d: an item is `<label>: <text>`: `%s`" % (path, no, s))
        cur = {"no": no, "label": m.group(1), "text": s, "more": []}
        if section == "steps":
            cur["mark"] = m.group(3)
            cur["part"] = m.group(4)
            cur["lean"] = [x.strip() for x in m.group(6).split(",") if x.strip()] if m.group(6) else []
        if m.group(1) in R["premises"] or m.group(1) in R["invariant"] or m.group(1) in R["steps"]:
            raise proof_ast.Refused("%s:%d: the label %s is defined twice" % (path, no, m.group(1)))
        R[section][m.group(1)] = cur
    for k in ("header", "class", "contracts", "sizes"):
        if not R[k]:
            raise proof_ast.Refused("%s: no `%s` line" % (path, k))
    return R


def cites(text):
    """the labels a text cites in [by ...]"""
    out = []
    for m in re.finditer(r"\[by ([^\]]*)\]", text):
        out += [x.strip() for x in m.group(1).split(",") if x.strip()]
    return out


def functions(R, root, cmd):
    """{key: text} of every function the class declares (any access), each defined apart from the class carrying its
    definitions as tools/proof_tie.py stamps them"""
    header, cls = R["header"], R["class"]
    src = proof_ast.read_source(os.path.join(root, header))
    tu = "#include <%s>\n" % header
    objs = proof_ast.dump(cmd, [root], tu, cls)
    fns = proof_ast.class_functions(objs, cls, [cls], src)
    span = proof_ast.class_span(objs, cls)
    if span is not None:
        proof_ast.with_definitions(cmd, root, header, R["sources"], cls, fns, [], span)
    out = {}
    for f in fns:
        out.setdefault(f["key"], f["text"])
    names = set()
    for m in re.finditer(r"^\s*(?:constexpr |inline |SGCL_\w+ )*[\w:<>,* ]+?\b(\w+)\s*\(", src, re.M):
        names.add(m.group(1))
    return out, src, names


def free_function(cmd, root, files, name, cls, header):
    """{key: text} of the functions named `name` of the header or of a source file (a free function, a function of a
    source file's unnamed namespace or a static one); a free function declared in the header and defined in a source
    file is its declaration and its definition"""
    out = {}
    for path in files:
        real = os.path.realpath(os.path.join(root, path))
        src = proof_ast.read_source(real)
        for o in proof_ast.dump(cmd, [root], "#include <%s>\n" % path, name):
            if proof_ast.file_of(o, root) != real:
                continue
            stack = [o]
            while stack:
                x = stack.pop()
                if not isinstance(x, dict):
                    continue
                if x.get("kind") in ("FunctionTemplateDecl", "FunctionDecl") and x.get("name") == name:
                    fn = proof_ast.inner_function(x)
                    rg = proof_ast.node_range(x, expand=True)
                    if fn is not None and rg:
                        key = proof_ast.signature(fn, [cls])
                        text = src[rg[0]:rg[1]]
                        if path != header and key in out and not out[key][1]:
                            # the header's declaration, then the source's definition
                            out[key] = (out[key][0] + "\n" + text, True)
                        elif key not in out:
                            out[key] = (text, proof_ast.has_body(fn))
                    continue
                stack.extend(x.get("inner", []))
    return {k: v[0] for k, v in out.items()}


def contract_clauses(csrc):
    """the clauses of the contracts, each in its quotes: the string literals of their code (comments left out) that
    begin with pre:, post:, throw: or I<n>:"""
    code = proof_ast.strip_comments(csrc)
    return {'"%s"' % lit for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', code)
            if re.match(r"^(pre|post|throw|I\d+):", lit)}


def step_stamp(st):
    """the stamp of a step as its file states it: its line (label, mark, statement, cites) and the lines that continue
    it, white space collapsed; its `body:` lines left out (a renewed body stamp is the other proof's own reading of its
    code, no change of what the step says)"""
    text = " ".join([st["text"]] + [t for _, t in st["more"] if not t.startswith("body:")])
    return hashlib.sha256(re.sub(r"\s+", " ", text).strip().encode()).hexdigest()[:12]


def proof_files(path):
    """the proof files the premises of the proof at `path` cite by `check: proof <file>`, read as text (parse alone,
    none of their checks run), each relative to the root that file's own check uses; a file it cannot read cites
    nothing here (its own check refuses it)"""
    try:
        O = parse(path)
    except (proof_ast.Refused, OSError):
        return []
    out = []
    for p in O["premises"].values():
        chk = [t for _, t in p["more"] if t.startswith("check:")]
        m = re.match(r"^check:\s*proof\s+(\S+)", chk[0]) if chk else None
        if m:
            out.append(m.group(1))
    return out


def proof_premise(R, p, root, path, what, labels, write):
    """K4 of a premise carried by steps of another proof file (`check: proof <file> <label>...`, DESIGN 1574): each
    label a step of that file (a premise or a clause there carries nothing here), each with its `step: <label>
    <stamp>` line holding the stamp of the step as that file states it today (--write renews it), no `step:` line for
    a label the check does not cite, and no ring: a file that reaches this one again through such premises"""
    F = []
    other = os.path.join(root, what)
    try:
        O = parse(other)
    except (proof_ast.Refused, OSError) as e:
        return ["K4 line %d: the premise %s names %s, which is no proof file it can read (%s)" % (p["no"], p["label"], what, e)]
    if not labels:
        F.append("K4 line %d: the premise %s names no step of %s" % (p["no"], p["label"], what))
    lines = {}
    for no, t in p["more"]:
        if t.startswith("step:"):
            m = re.match(r"^step:\s*(\S+)\s+([0-9a-f]{12}|-)$", t)
            if not m:
                F.append("K4 line %d: a step line is `step: <label> <stamp>`" % no)
                continue
            lines[m.group(1)] = (no, m.group(2))
    for label in labels:
        if label in O["premises"] or label in O["invariant"]:
            F.append("K4 line %d: the premise %s names %s, a %s of %s, which carries nothing here: only a step does"
                     % (p["no"], p["label"], label, "premise" if label in O["premises"] else "clause", what))
            continue
        if label not in O["steps"]:
            F.append("K4 line %d: the premise %s names %s, which is no step of %s" % (p["no"], p["label"], label, what))
            continue
        if label not in lines:
            F.append("K4 line %d: the premise %s cites %s of %s with no `step: %s <stamp>` line"
                     % (p["no"], p["label"], label, what, label))
            continue
        no, old = lines[label]
        now = step_stamp(O["steps"][label])
        if write:
            R["lines"][no - 1] = re.sub(r"\s(?:[0-9a-f]{12}|-)\s*$", " " + now, R["lines"][no - 1])
        elif now != old:
            F.append("K4 line %d: the step %s of %s, which the premise %s cites, changed since this proof read it "
                     "(its statement or mark; stamp %s, today %s)" % (no, label, what, p["label"], old, now))
    for label, (no, _) in lines.items():
        if label not in labels:
            F.append("K4 line %d: the premise %s has a `step: %s` line for a label its check does not cite"
                     % (no, p["label"], label))
    # a ring: this file reached again from the file it cites, directly or through others
    me = os.path.realpath(path)
    seen, stack = set(), [os.path.realpath(other)]
    while stack:
        f = stack.pop()
        if f == me:
            F.append("K4 line %d: the premise %s cites %s, which reaches this proof again through its own `check: "
                     "proof` premises: a ring proves nothing" % (p["no"], p["label"], what))
            break
        if f in seen:
            continue
        seen.add(f)
        stack += [os.path.realpath(os.path.join(root, x)) for x in proof_files(f)]
    return F


def check(R, root, cmd, write, path, lean_log=None):
    F = []
    labels = set(R["premises"]) | set(R["invariant"]) | set(R["steps"])
    used = {}

    def use(label, where):
        used.setdefault(label, []).append(where)

    # K1: the sizes file's labels
    sizes_path = os.path.join(root, R["sizes"])
    sizes_labels = []
    for no, l in enumerate(proof_ast.read(sizes_path).splitlines(), 1):
        m = re.search(r"\s->\s+(\S+)\s*$", l)
        if m and not l.lstrip().startswith("#"):
            sizes_labels.append(m.group(1))
            use(m.group(1), "sizes")
            if m.group(1) not in labels:
                F.append("K1 %s:%d: the label %s is not defined in the proof" % (R["sizes"], no, m.group(1)))
            elif l.split(None, 1)[0] in ("argued", "assume") and m.group(1) in R["steps"] \
                    and R["steps"][m.group(1)]["mark"] != "argued" and not R["steps"][m.group(1)]["lean"]:
                F.append("K9 %s:%d: the %s line cites %s, a step another part checks, not a premise or an argued step"
                         % (R["sizes"], no, l.split(None, 1)[0], m.group(1)))
    # K2, K3: steps
    for item in list(R["premises"].values()) + list(R["invariant"].values()) + list(R["steps"].values()):
        text = " ".join([item["text"]] + [t for _, t in item["more"]])
        for c in cites(text):
            use(c, item["label"])
            if c not in labels:
                F.append("K3 line %d: %s cites %s, which the proof does not define" % (item["no"], item["label"], c))
    for st in R["steps"].values():
        if st["mark"] not in ("argued",) and not (st["mark"] or "").startswith("checked part") and not st["lean"]:
            F.append("K2 line %d: the step %s is neither `argued`, `checked part <1-4>` nor `checked lean <name>`"
                     % (st["no"], st["label"]))
        elif st["part"] and st["part"] not in "1234":
            F.append("K2 line %d: the step %s is checked by part %s, which is not 1 to 4" % (st["no"], st["label"], st["part"]))
    # K4: premises' checks
    domain_tests = set()
    test_names = set()
    for d, _, files in os.walk(os.path.join(root, "tests")):
        for f in files:
            if f.endswith((".cpp", ".h")):
                t = proof_ast.read(os.path.join(d, f))
                for m in re.finditer(r"\bTEST(?:_F)?\(\s*(\w+)\s*,\s*(\w+)\s*\)", t):
                    test_names.add("%s.%s" % (m.group(1), m.group(2)))
                    if R["domain"] and os.path.abspath(d).startswith(os.path.abspath(os.path.join(root, R["domain"]))):
                        domain_tests.add(m.group(2))
    for p in R["premises"].values():
        chk = [t for _, t in p["more"] if t.startswith("check:")]
        if not chk:
            F.append("K4 line %d: the premise %s has no check" % (p["no"], p["label"]))
            continue
        m = re.match(r"^check:\s*(test|file|page|spec|named|proof)\b\s*(.*)$", chk[0])
        if not m:
            F.append("K4 line %d: the premise %s has a check of no known kind" % (p["no"], p["label"]))
            continue
        kind, what = m.group(1), m.group(2).split()[0] if m.group(2).split() else ""
        if kind == "test" and what not in test_names:
            F.append("K4 line %d: the premise %s names the test %s, which the tree does not hold" % (p["no"], p["label"], what))
        if kind in ("file", "page", "proof") and not os.path.exists(os.path.join(root, what)):
            F.append("K4 line %d: the premise %s names %s, which is not there" % (p["no"], p["label"], what))
        elif kind == "proof":
            F += proof_premise(R, p, root, path, what, m.group(2).split()[1:], write)
        if kind != "proof" and any(t.startswith("step:") for _, t in p["more"]):
            F.append("K4 line %d: the premise %s has a `step:` line and no `check: proof`" % (p["no"], p["label"]))
    # K5: invariant clauses
    clauses = contract_clauses(proof_ast.read(os.path.join(root, R["contracts"])))
    for i in R["invariant"].values():
        chk = [t for _, t in i["more"] if t.startswith("check:")]
        m = re.match(r"^check:\s*contract\s+`(.+)`\s*$", chk[0]) if chk else None
        if not m:
            F.append("K5 line %d: the clause %s has no `check: contract `\"<clause>\"``" % (i["no"], i["label"]))
        elif re.sub(r"\s+", " ", m.group(1)) not in clauses:
            F.append("K5 line %d: the clause %s names `%s`, which is no clause of the contracts" % (i["no"], i["label"], m.group(1)))
    # K6: body stamps
    bodies = [(st, n, t) for st in R["steps"].values() for n, t in st["more"] if t.startswith("body:")]
    if bodies:
        funcs, src, _ = functions(R, root, cmd)
        for st, no, t in bodies:
            m = re.match(r"^body:\s*(.+?)\s+([0-9a-f]{12}|-)$", t)
            if not m:
                F.append("K6 line %d: a body line is `body: <key> <stamp>`" % no)
                continue
            key = m.group(1)
            text = funcs.get(key)
            if text is None:
                name = re.match(r"^(?:friend )?([~\w]+)", key).group(1)
                text = free_function(cmd, root, [R["header"]] + R["sources"], name, R["class"], R["header"]).get(key)
            if text is None:
                F.append("K6 line %d: the body `%s` is not declared by the header" % (no, key))
                continue
            now = proof_ast.stamp(text)
            if write:
                R["lines"][no - 1] = re.sub(r"\s(?:[0-9a-f]{12}|-)\s*$", " " + now, R["lines"][no - 1])
            elif now != m.group(2):
                F.append("K6 line %d: the body of `%s` changed since %s read it (stamp %s, today %s)"
                         % (no, key, st["label"], m.group(2), now))
    # K10 to K13: the steps Lean checks
    F += check_lean(R, root, path, lean_log)
    # K7: the map
    seen = {}
    tie_ok = R["tie"] and os.path.exists(os.path.join(root, R["tie"]))
    for row in R["map"]:
        no, parts = row["no"], row["parts"]
        if len(parts) != 3:
            F.append("K7 line %d: a map row is `<label> | <part> | <reference>`" % no)
            continue
        label, part, refs = parts
        if label in seen:
            F.append("K7 line %d: %s is mapped twice (line %d)" % (no, label, seen[label]))
        seen[label] = no
        if part not in ("1", "2", "3", "4", "5") and not re.match(r"^[1-5](,[1-5])*$", part):
            F.append("K7 line %d: %s: the part %s is not 1 to 5" % (no, label, part))
        for ref in [x.strip() for x in refs.split(";") if x.strip()]:
            m = re.match(r"^(contract|domain|tie|sizes|step)\s+(.+)$", ref)
            if not m:
                F.append("K7 line %d: %s: a reference of no known kind: `%s`" % (no, label, ref))
                continue
            kind, what = m.group(1), m.group(2).strip()
            ok = True
            if kind == "contract":
                mm = re.match(r"^`(.+)`$", what)
                ok = bool(mm) and re.sub(r"\s+", " ", mm.group(1)) in clauses
            elif kind == "domain":
                ok = what in domain_tests
            elif kind == "tie":
                ok = tie_ok and re.match(r"^T[1-7]$", what) is not None
            elif kind == "sizes":
                ok = what in sizes_labels
            elif kind == "step":
                ok = what in labels
                use(what, "map")
            if not ok:
                F.append("K7 line %d: %s: the reference `%s` does not resolve" % (no, label, ref))
    # K8: dead text
    for item in list(R["premises"].values()) + list(R["steps"].values()):
        if item["label"] not in used:
            F.append("K8 line %d: %s is cited by no step, no map row and no fact of the sizes file" % (item["no"], item["label"]))
    if write:
        with open(path, "w") as f:
            f.write("\n".join(R["lines"]) + "\n")
    return F


def check_lean(R, root, path, lean_log):
    F = []
    leaned = [st for st in R["steps"].values() if st["lean"]]
    if not R["lean"]:
        for st in leaned:
            F.append("K10 line %d: the step %s is `checked lean` and the proof names no `lean` project" % (st["no"], st["label"]))
        return F
    project = os.path.join(root, R["lean"])
    try:
        P = proof_lean.read_project(project)
    except proof_lean.Refused as e:
        raise proof_ast.Refused(str(e))
    # K13: the project outside its closed form: a word no file holds, the lakefile's keys and values, a package, an
    # import of no module of the library (round 1, D1)
    for rel, no, text in proof_lean.form_findings(project, P):
        F.append("K13 %s:%d: %s" % (os.path.join(R["lean"], rel), no, text))
    log, replay, statements, instances = None, None, {}, {}
    if lean_log is not None:
        try:
            text = proof_ast.read(lean_log)
        except OSError as e:
            raise proof_ast.Refused("%s: cannot read the axioms log: %s" % (lean_log, e))
        log, replay = proof_lean.parse_axioms_log(text), proof_lean.replayed(text)
        statements, instances = proof_lean.parse_statements(text), proof_lean.parse_instances(text)
        if replay is None and leaned:
            F.append("K10 %s: the axioms log does not say that leanchecker replayed the build (tools/proof_lean.py "
                     "writes that line only after the replay passed)" % lean_log)
        if not proof_lean.read_by_reader(text) and leaned:
            F.append("K10 %s: the axioms log does not say that every step of tools/proof_lean.py ran confined, that "
                     "every file of the project was read by the toolchain's own parser and held to the closed form "
                     "before any compile, and that its reader wrote it from the declarations the kernel accepted in "
                     "its own replay of the library's module files, the toolchain's digest taken before the build and "
                     "after the reader (a compile in which code of the project ran may write its own module from "
                     "another text; a "
                     "log of `#print axioms` is elaborated with the project's own macros, which can rewrite it; a "
                     "module found by its name alone may be another file; a step not confined may change what a later "
                     "one loads; a module file's lookup table may give a declaration the kernel never checked)"
                     % lean_log)
    me = os.path.normpath(os.path.relpath(path, root))
    # every declaration of the library (private ones included), what its text refers to, and the tie lines naming
    # this proof with the definition each stands above (round 1, D2)
    every, refs, short, heads = {}, {}, {}, {}
    ties = []   # (file, line, key, stamp, the definition)
    library = {}
    for rel, L in P["files"].items():
        if not (rel == proof_lean.LIBRARY + ".lean" or rel.startswith(proof_lean.LIBRARY + os.sep)):
            continue
        library[rel] = L
        for full, kind, no, _ in L["decls"]:
            every.setdefault(full, (rel, no))
            refs.setdefault(full, L["refs"].get(full, set()))
            heads.setdefault(full, L["heads"].get(full, set()))
            short.setdefault(full.rsplit(".", 1)[-1], set()).add(full)
        for proof, key, stamp, no in L["ties"]:
            if os.path.normpath(proof) == me:
                ties.append((rel, no, key, stamp, L["tied"][no]))
    tied_at = {}
    for rel, no, key, stamp, d in ties:
        if d is None:
            F.append("K12 %s:%d: a tie line of this proof that stands above no definition (a tie stands directly above "
                     "the model it ties)" % (os.path.join(R["lean"], rel), no))
        else:
            tied_at.setdefault(d, []).append((rel, no, key, stamp))

    def resolve(w):
        if w in every:
            return {w}
        return {f for f in short.get(w.rsplit(".", 1)[-1], ()) if f == w or f.endswith("." + w)}

    def closure(names):
        seen, stack = set(), list(names)
        while stack:
            n = stack.pop()
            if n in seen or n not in every:
                continue
            seen.add(n)
            for w in refs[n]:
                stack.extend(resolve(w) - seen)
        return seen

    read = set()
    for st in leaned:
        bodies = []
        for _, t in st["more"]:
            m = re.match(r"^body:\s*(.+?)\s+([0-9a-f]{12}|-)$", t)
            if m:
                bodies.append((m.group(1), m.group(2)))
        if not bodies:
            F.append("K12 line %d: the step %s is `checked lean` and names no `body:` its model stands for" % (st["no"], st["label"]))
        cited = []
        for name in st["lean"]:
            decl = P["decls"].get(name)
            if decl is None:
                F.append("K10 line %d: %s: `%s` is no public theorem or definition of %s" % (st["no"], st["label"], name, R["lean"]))
                continue
            cited.append(name)
            if log is not None:
                if name not in log:
                    F.append("K10 line %d: %s: `%s` is not in the axioms log %s" % (st["no"], st["label"], name, lean_log))
                elif not log[name] <= proof_lean.STANDARD_AXIOMS:
                    F.append("K11 line %d: %s: `%s` depends on %s, beyond propext, Classical.choice, Quot.sound"
                             % (st["no"], st["label"], name, ", ".join(sorted(log[name] - proof_lean.STANDARD_AXIOMS))))
                if replay is not None and proof_lean.module_of(decl[0]) not in replay:
                    F.append("K10 line %d: %s: `%s` lies in %s, which leanchecker did not replay"
                             % (st["no"], st["label"], name, proof_lean.module_of(decl[0])))
                if name not in statements:
                    F.append("K10 line %d: %s: the axioms log gives no statement of `%s`" % (st["no"], st["label"], name))
                else:
                    # round 2 (R1-3): the statement the kernel holds against the one its line shows
                    F += ["K14 line %d: %s: %s" % (st["no"], st["label"], x)
                          for x in hidden_binders(name, statements[name][0], heads.get(name, set()))]
                    # round 3 (R2-2): an instance of a toolchain class at toolchain types other than the toolchain's
                    # own gives the statement's notation another meaning than its text says
                    F += ["K14 line %d: %s: `%s` takes `%s` for `%s`, not the instance the toolchain gives (its "
                          "notation means another thing than it reads)" % (st["no"], st["label"], name, x, t)
                          for t, x in instances.get(name, [])]
        if not cited:
            continue
        # the models the cited names rest on: every definition their text reaches that carries a tie of this proof
        want = dict(bodies)
        tied = set()
        for d in sorted(closure(cited)):
            for rel, no, key, stamp in tied_at.get(d, ()):
                read.add((rel, no))
                where = "%s:%d" % (os.path.join(R["lean"], rel), no)
                if key not in want:
                    F.append("K12 line %d: %s rests on `%s`, the model of `%s` (%s), and reads no such body"
                             % (st["no"], st["label"], d, key, where))
                    continue
                tied.add(key)
                if stamp != want[key]:
                    F.append("K12 line %d: %s: %s ties `%s` to %s, the step reads it at %s: read the model against the body again"
                             % (st["no"], st["label"], where, key, stamp, want[key]))
        for key, _ in bodies:
            if key not in tied:
                F.append("K12 line %d: %s: no model its names rest on is tied to the body `%s`" % (st["no"], st["label"], key))
    if leaned:
        for rel, no, key, stamp, d in ties:
            if d is not None and (rel, no) not in read:
                F.append("K12 %s:%d: the tie of `%s` above `%s` is read by no `checked lean` step: no cited name rests "
                         "on that model" % (os.path.join(R["lean"], rel), no, key, d))
        # round 2 (R1-4): in a file of models, every definition carries a tie or says why it has none; a file of
        # models is one in a directory where a file holds a tie of this proof, so a model whose tie is removed is
        # seen even where another model ties the same body, and even where it was its file's last tie
        dirs = {os.path.dirname(rel) for rel, _, _, _, _ in ties}
        for rel, L in sorted(library.items()):
            if os.path.dirname(rel) not in dirs:
                continue
            tied = {d for d in L["tied"].values() if d}
            for full, kind, no, _ in L["decls"]:
                if kind not in ("def", "abbrev"):
                    continue
                where = "%s:%d" % (os.path.join(R["lean"], rel), no)
                if full in tied and full in L["untied"]:
                    F.append("K12 %s: `%s` carries a tie and an `-- untied:` mark" % (where, full))
                elif full not in tied and full not in L["untied"]:
                    F.append("K12 %s: `%s`, a definition in a file of models, carries no tie and no `-- untied: <why>` "
                             "mark" % (where, full))
            for no, d in sorted(L["marks"].items()):
                if d is None:
                    F.append("K12 %s:%d: an `-- untied:` mark that stands above no definition"
                             % (os.path.join(R["lean"], rel), no))
    return F


def hidden_binders(name, binders, head):
    """the binders of a name's statement as the kernel holds it (the reader's log) that its source statement does not
    show (round 2, R1-3): an instance binder whose class the statement's text does not name, a named binder whose
    name it does not hold; a binder with an inaccessible name (an arrow's, a pattern's) stands for nothing written"""
    out = []
    for kind, bname, cls in binders:
        if kind == "?":
            out.append("the reader's binders of `%s` cannot be read (`%s`)" % (name, bname))
        elif kind == "inst":
            if cls.rsplit(".", 1)[-1] not in head:
                out.append("`%s` takes the instance `[%s : %s]`, which its statement does not show (a `variable`)"
                           % (name, bname, cls))
        elif not bname.endswith("✝") and bname.rsplit(".", 1)[-1] not in head:
            out.append("`%s` takes the %s binder `%s`, which its statement does not show (a `variable`)"
                       % (name, kind, bname))
    return out


def main(argv):
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in argv), [])
    opts = {"--root": None, "--cxx": None, "--cxx-flags": None, "--lean-axioms": None}
    write, pos = False, []
    while args:
        a = args.pop(0)
        if a in opts and args:
            opts[a] = args.pop(0)
        elif a == "--write":
            write = True
        else:
            pos.append(a)
    if len(pos) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    root = os.path.abspath(opts["--root"] or os.path.dirname(HERE))
    path = os.path.abspath(pos[0])
    try:
        R = parse(path)
        F = check(R, root, proof_ast.compiler(opts["--cxx"], opts["--cxx-flags"]), write, path,
                  os.path.abspath(opts["--lean-axioms"]) if opts["--lean-axioms"] else None)
    except proof_ast.Refused as e:
        print("proof_check: %s" % e, file=sys.stderr)
        return 2
    if write:
        # --write renews the body stamps; a model's tie line then names the old one (K12) until its author has read
        # the model against the body and written the new stamp there: reported by the next run, not this one
        F = [f for f in F if not f.startswith("K6") and not (f.startswith("K12") and " ties `" in f)]
    for f in F:
        print(f)
    for no, t in R["open"]:
        print("OPEN line %d: %s" % (no, t))
    argued = sum(1 for s in R["steps"].values() if s["mark"] == "argued")
    leaned = sum(1 for s in R["steps"].values() if s["lean"])
    lean_note = ""
    if leaned:
        lean_note = " (axioms read from %s)" % opts["--lean-axioms"] if opts["--lean-axioms"] else \
            " (axioms not read: no --lean-axioms)"
    print("proof_check: %s: %d premises, %d invariant clauses, %d steps (%d argued, %d checked by another part, "
          "%d checked lean%s), %d map rows, %d open; findings: %d"
          % (R["class"], len(R["premises"]), len(R["invariant"]), len(R["steps"]), argued,
             len(R["steps"]) - argued - leaned, leaned, lean_note, len(R["map"]), len(R["open"]), len(F)))
    return 1 if F else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
