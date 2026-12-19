#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The tie of a class's proof (DESIGN 1297 point 2, 1298 part 3): every public
member of the class, and every free function of its header that takes it,
has its contract in the contract class, and the record of the proof holds
the stamp of each member's body, of its contract and of its page, so that a
member, a contract or a page changed without the proof being read again
fails here. The record also holds the stamps of what the proof rests on
beside them: every private and protected member's body, the class's text
outside its functions (its members' types, its bases, its constants) and
each declaration of a `detail` namespace the class and its free functions
name (DESIGN 1298, fix round 1). A class whose members are defined apart from
its text (inline after it in the header, or in source files of the library,
DESIGN 1337) is read the same: a member's stamped text is its declaration in
the class and each definition apart from it, and what the definitions use of
their source file (its unnamed namespace, its static functions and constants)
and of the library's private headers is stamped as a `detail` declaration is.

    python3 -I tools/proof_tie.py <record> [--root DIR] [--write] [--cxx CXX] [--cxx-flags FLAGS]

The record (tests/containers/proof/inplace_vector.tie) names, one per line:
  header <path>                 the class's header, from the root
  source <path>...              the source files that define its members (src/...), any number of lines
  class <name>                  the class (template)
  free <name>...                the free functions of the header that belong to it (a parameter of each names it)
  contracts <path> <ns> <class> the header of the contracts and the contract class (namespace, name)
  pages <dir>                   the class's pages
  page-of <name> <file>         the page of the members of that name ("friend swap", "SELF", "~SELF"), else <name>.md
  helper <name>...              public members of the contract class that are no contract (its observers)
  checks <token>...             a contract's body checks something when it holds one of these
  provider <key> | page <file> <stamp> | contract <stamp>
                                a member the class gets from a provider (mixin::comparable's operators): its
                                contract and page are tied, its body is the provider's, outside this proof
  shared <stamp>                the contract header's text outside the contracts (the invariant, the helpers)
  rest <stamp>                  the class's text with every function of it taken out, and each source file's text
                                with the definitions of the rows and the declarations of `uses` taken out (its other
                                functions, of any linkage, its includes and constants)
  <key> | body <stamp> | contract <stamp> | page <file> <stamp> [| page <file> <stamp>]...
  private <key> | body <stamp>  a private or protected member: its body (no contract, no page of its own)
  uses <name> | text <stamp>    a declaration of a `detail` namespace of the tree that the class, a free function or a
                                definition apart names as `detail::<name>` (`detail::a::B`: the first name of the path
                                that is a declaration), a declaration a source file keeps to itself that a definition
                                names (its unnamed namespace; a function or variable it declares `static`), and,
                                followed from those of the class's header, its source files and the library's private
                                headers (src/), every one they name in turn: the text of each declaration of that name
                                (a template with its specializations); one of another header is stamped and not
                                followed further
A key is the name (SELF for a constructor, ~SELF for the destructor, `friend ` before a free function), the
parameter types as the compiler spells them, `const` and ` = default`; a contract covers both a member and its
defaulted twin. A definition apart is matched to its member by the compiler's chain of redeclarations, so a
parameter spelled otherwise there is still that member's. Lines starting with # are comments.

Findings (exit 1), one line each:
  T1 a public member or free function of the header without a contract
  T2 a contract naming no member of the header and no provider row
  T3 a contract whose body checks nothing (none of the `checks` tokens); a deleted contract of a deleted member
     is its member's contract, the form compiling for neither
  T4 a member without a row in the record, or a row naming no member
  T5 a member's body changed since its row was written
  T6 a contract changed since its row was written, or the shared part of the contract header
  T7 a page changed since the row was written, or a page that is not there
  T8 a `detail` or source-internal declaration the class uses changed since its row was written, a used one without
     a row, or a row naming none the class uses
  T9 a member or free function declared without its body and defined in none of the record's files (the header, its
     `source` files): its definition would be outside the proof, never a row without a stamp
A private member without a row, or a row naming none, is T4; its body changed, or the class's text outside its
functions, or a source file's text outside what the rows and `uses` stamp, is T5.
--write renews every stamp (the author's act after reading each changed member against its contract and page
again), keeps each row's pages, gives a new member the page `page-of` or its name names, and then checks. Status 2:
a call the tool cannot answer (the compiler refused the header, a file missing, a new member without a page).
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import proof_ast  # noqa: E402


def parse(path):
    R = {"header": None, "class": None, "sources": [], "free": [], "contracts": None, "pages": None, "page_of": {}, "helper": [],
         "checks": [], "provider": {}, "shared": None, "rest": None, "rows": {}, "private": {}, "uses": {}, "order": []}
    for no, raw in enumerate(proof_ast.read(path).splitlines(), 1):
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        if "|" in s:
            parts = [p.strip() for p in s.split("|")]
            first = parts[0]
            row = {"body": None, "contract": None, "pages": [], "text": None, "line": no}
            kind = next((k for k in ("provider", "private", "uses") if first.startswith(k + " ")), None)
            key = first[len(kind) + 1:].strip() if kind else first
            for p in parts[1:]:
                w = p.split()
                if w and w[0] == "body" and len(w) == 2:
                    row["body"] = w[1]
                elif w and w[0] == "text" and len(w) == 2 and kind == "uses":
                    row["text"] = w[1]
                elif w and w[0] == "contract" and len(w) == 2:
                    row["contract"] = w[1]
                elif w and w[0] == "page" and len(w) in (2, 3):
                    row["pages"].append([w[1], w[2] if len(w) == 3 else None])
                else:
                    raise proof_ast.Refused("%s:%d: a part of a row it cannot read: `%s`" % (path, no, p))
            R[{"provider": "provider", "private": "private", "uses": "uses"}.get(kind, "rows")][key] = row
            R["order"].append(key)
            continue
        w = s.split()
        if w[0] in ("header", "class", "pages", "shared", "rest") and len(w) == 2:
            R[w[0]] = w[1]
        elif w[0] == "free":
            R["free"] = w[1:]
        elif w[0] == "source" and len(w) >= 2:
            R["sources"] += w[1:]
        elif w[0] == "contracts" and len(w) == 4:
            R["contracts"] = (w[1], w[2], w[3])
        elif w[0] == "page-of" and len(w) >= 3:
            R["page_of"][" ".join(w[1:-1])] = w[-1]
        elif w[0] in ("helper", "checks"):
            R[w[0]] = w[1:]
        else:
            raise proof_ast.Refused("%s:%d: a line it cannot read: `%s`" % (path, no, s))
    for k in ("header", "class", "contracts", "pages"):
        if not R[k]:
            raise proof_ast.Refused("%s: no `%s` line" % (path, k))
    return R


def gather(R, root, cmd):
    """the header's members and free functions, the contract class's members, the shared text's stamp; a member
    declared in the class and defined apart (inline after the class, or in one of the record's source files) carries
    the text of its declaration and of each definition, in the order of the files (DESIGN 1337)"""
    header, cls = R["header"], R["class"]
    cpath, cns, ccls = R["contracts"]
    hsrc = proof_ast.read_source(os.path.join(root, header))
    csrc = proof_ast.read_source(os.path.join(root, cpath))
    for s in R["sources"]:
        proof_ast.read(os.path.join(root, s))
    tu = "#include <%s>\n#include <%s>\n" % (header, cpath)
    objs = proof_ast.dump(cmd, [root], tu, cls)
    functions = proof_ast.class_functions(objs, cls, [cls], hsrc)
    members = [f for f in functions if f["access"] in ("public", "friend")]
    span = class_span(objs, cls)
    if span is None:
        raise proof_ast.Refused("%s: no definition of the class %s" % (header, cls))
    for name in R["free"]:
        members += proof_ast.free_functions(proof_ast.dump(cmd, [root], tu, name), [name], [cls], hsrc, cls)
    # a free function of the header is dumped once per filter that matches it: one entry per key
    seen, uniq = set(), []
    for m in members:
        if m["key"] not in seen:
            seen.add(m["key"])
            uniq.append(m)
    # the definitions apart from the class's text, in the header after it and in the source files
    frees = [m for m in uniq if m["access"] == "free"]
    every, missing = proof_ast.with_definitions(cmd, root, header, R["sources"], cls, functions, frees, span)
    privates = [f for f in functions if f["access"] not in ("public", "friend")]
    cobjs = proof_ast.dump(cmd, [root], tu, cns + "::" + ccls)
    contracts = [f for f in proof_ast.class_functions(cobjs, ccls, [ccls], csrc) if f["access"] in ("public", "friend")]
    # the shared part: the contract header with every contract's text taken out
    cut, last = [], 0
    for f in sorted(contracts, key=lambda f: f["begin"]):
        if f["begin"] >= last:
            cut.append(csrc[last:f["begin"]])
            last = f["end"]
    cut.append(csrc[last:])
    # the class's own text with its functions taken out
    rest, last = [], span[0]
    for f in sorted(functions, key=lambda f: f["begin"]):
        if f["begin"] >= last and f["end"] <= span[1]:
            rest.append(hsrc[last:f["begin"]])
            last = f["end"]
    rest.append(hsrc[last:span[1]])
    code = [hsrc[span[0]:span[1]]] + [m["text"] for m in uniq if m["access"] == "free"] + \
        [d["text"] for d in every]
    tus = [tu] + ["#include <%s>\n" % s for s in R["sources"]]
    internals = {}
    for s in R["sources"]:
        words = set(re.findall(r"\b[A-Za-z_]\w*", proof_ast.strip_comments("\n".join(code))))
        for n, places in proof_ast.internal_decls(cmd, root, s, words).items():
            internals.setdefault(n, []).extend(places)
    follow = [os.path.join(root, header)] + [os.path.join(root, s) for s in R["sources"]]
    uses = detail_uses(cmd, root, tus, follow, code, internals)
    # each source file's text outside the definitions stamped by the rows and the declarations stamped by `uses`
    # joins the class's rest: a function of the source the stamps do not reach (one of its named namespace, external
    # linkage), an include, a constant, changes the rest (DESIGN 1337, fix round 1)
    for s in R["sources"]:
        real = os.path.realpath(os.path.join(root, s))
        stext = proof_ast.read_source(real)
        spans = sorted({(d["begin"], d["end"]) for d in every if os.path.realpath(os.path.join(root, d["path"])) == real}
                       | {rg for n in uses for path, rg in internals.get(n, []) if path == real})
        last = 0
        rest.append("\n%s\n" % s)
        for b, e in spans:
            if b >= last:
                rest.append(stext[last:b])
                last = e
        rest.append(stext[last:])
    return uniq, contracts, proof_ast.stamp("".join(cut)), privates, proof_ast.stamp("".join(rest)), uses, missing


def class_span(objs, cls):
    return proof_ast.class_span(objs, cls)


DETAIL_KINDS = {"VarTemplateDecl", "VarDecl", "TypeAliasTemplateDecl", "TypeAliasDecl", "TypedefDecl", "ClassTemplateDecl",
                "ClassTemplatePartialSpecializationDecl", "ClassTemplateSpecializationDecl", "CXXRecordDecl",
                "FunctionTemplateDecl", "FunctionDecl", "ConceptDecl", "EnumDecl"}


def detail_uses(cmd, root, tus, follow, code, internals=None):
    """{name: stamp} of the `detail` declarations of the tree named as detail::<name> in `code` (the class, its free
    functions and the definitions apart from it) and of the declarations a source file keeps to itself (`internals`:
    its unnamed namespace, its static functions and constants) that the code names; and, from each found in a file of
    `follow` (the class's header and source files) or in a private header of the library (under src/), those it names
    in turn (inside its namespace without the qualifier); a declaration of another header is stamped by its own text and
    not followed. `tus` are the units the declarations are read from: the header's and each source file's"""
    root = os.path.realpath(root)
    follow = {os.path.realpath(f) for f in follow}
    private = os.path.join(root, "src") + os.sep
    decls, seen = {}, set()

    def last_file(x, cur):
        # the dumper writes a location's file only where it differs from the location written before it
        if isinstance(x, dict):
            if isinstance(x.get("file"), str):
                cur = x["file"]
            for k, v in x.items():
                if k != "includedFrom":
                    cur = last_file(v, cur)
        elif isinstance(x, list):
            for v in x:
                cur = last_file(v, cur)
        return cur

    def flat(objs, ns=()):
        # a namespace whose name holds the filter (detail::cldr) is dumped whole, its declarations inside it, their
        # locations' files written only where they change; each comes with the path of namespaces below `detail`
        # it lies in (DESIGN 1337: CurrencyAccess of txt::detail::cldr was missed so)
        for o in objs:
            if o.get("kind") != "NamespaceDecl":
                yield o, ns
                continue
            inner_ns = ns + (o.get("name", ""),)
            cur = last_file(o.get("loc", {}), None)
            cur = last_file(o.get("range", {}), cur)
            for c in o.get("inner", []):
                first = last_file(c.get("loc", {}), None) or last_file(c.get("range", {}).get("begin", {}), None)
                placed = dict(c, loc=dict(c.get("loc", {}), file=first or cur))
                if c.get("kind") == "NamespaceDecl":
                    yield from flat([placed], inner_ns)
                else:
                    yield placed, inner_ns
                cur = last_file(c, cur)

    # a declaration's key: its name, after the namespaces below `detail` it lies in (cldr::CurrencyAccess)
    for tu in tus:
        for o, ns in flat(proof_ast.dump(cmd, [root], tu, "detail::")):
            name, kind = o.get("name"), o.get("kind")
            if not name or kind not in DETAIL_KINDS or o.get("isImplicit"):
                continue
            loc = o.get("loc", {})
            f = loc.get("file") or loc.get("expansionLoc", {}).get("file") or o.get("range", {}).get("begin", {}).get("file")
            if not f:
                continue
            path = os.path.realpath(f if os.path.isabs(f) else os.path.join(root, f))
            if not path.startswith(root + os.sep):
                continue
            rg = proof_ast.node_range(o, expand=True)
            if rg is None or (path, rg) in seen:
                continue
            seen.add((path, rg))
            decls.setdefault("::".join(ns + (name,)), []).append((path, rg))
    own = set()
    for name, places in (internals or {}).items():
        for path, rg in places:
            if (path, rg) not in seen:
                seen.add((path, rg))
                decls.setdefault(name, []).append((path, rg))
                own.add(name)
    texts = {}

    def text_of(path, rg):
        if path not in texts:
            texts[path] = proof_ast.read_source(path)
        return texts[path][rg[0]:rg[1]]

    def resolve(parts, within):
        # the first leading part of a qualified name that names a declaration, seen from the namespaces `within`
        # (the innermost first): detail::a::b::c passes the namespaces on its way
        for j in range(len(within), -1, -1):
            for k in range(len(parts)):
                key = "::".join(tuple(within[:j]) + tuple(parts[:k + 1]))
                if key in decls:
                    return key
        return None

    want = []

    def add(key):
        if key is not None and key not in want:
            want.append(key)

    for c in code:
        t = proof_ast.strip_comments(c)
        for m in re.finditer(r"\bdetail::((?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)", t):
            add(resolve(m.group(1).split("::"), ()))
        for n in re.findall(r"\b[A-Za-z_]\w*", t):
            if n in own:
                add(n)
    i = 0
    while i < len(want):
        within = tuple(want[i].split("::")[:-1])
        for path, rg in decls[want[i]]:
            if path not in follow and not path.startswith(private):
                continue
            t = proof_ast.strip_comments(text_of(path, rg))
            for m in re.finditer(r"(?<![\w:])((?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)", t):
                parts = m.group(1).split("::")
                if "detail" in parts:
                    parts = parts[len(parts) - parts[::-1].index("detail"):]
                    add(resolve(parts, ()))
                else:
                    add(resolve(parts, within))
        i += 1
    out = {}
    for n in want:
        parts = ["%s\n%s" % (os.path.relpath(path, root), text_of(path, rg)) for path, rg in sorted(decls[n])]
        out[n] = proof_ast.stamp("\n".join(parts))
    return out


def contract_key(key):
    return key[:-len(" = default")] if key.endswith(" = default") else key


def page_for(R, key, root):
    name = key.split("(")[0]
    for k in (name, name.replace("friend ", "")):
        if k in R["page_of"]:
            return R["page_of"][k]
    guess = name.replace("friend ", "") + ".md"
    return guess if os.path.exists(os.path.join(root, R["pages"], guess)) else None


def check(R, root, members, contracts, shared, privates, rest, uses, missing=()):
    out = []
    for f in missing:
        out.append("T9 %s: `%s` is declared and defined in none of the record's files (the header%s)"
                   % (R["header"], f["key"], ", " + ", ".join(R["sources"]) if R["sources"] else ""))
    ckeys = {}
    for c in contracts:
        if c["name"] in R["helper"]:
            continue
        ckeys[c["key"]] = c
    mkeys = {m["key"]: m for m in members}
    covered = {contract_key(k) for k in mkeys}
    for m in members:
        if contract_key(m["key"]) not in ckeys:
            out.append("T1 %s: `%s` has no contract" % (R["header"], m["key"]))
    deleted = {contract_key(k) for k, m in mkeys.items() if m.get("node", {}).get("explicitlyDeleted")}
    for k, c in ckeys.items():
        if k not in covered and k not in R["provider"]:
            out.append("T2 %s: the contract `%s` names no member of the header" % (R["contracts"][0], k))
        # a deleted member's contract is its deletion: the form does not compile for either (DESIGN 1337)
        if c.get("node", {}).get("explicitlyDeleted") and k in deleted:
            continue
        if R["checks"] and not any(t in c["text"] for t in R["checks"]):
            out.append("T3 %s: the contract `%s` checks nothing" % (R["contracts"][0], k))
    for m in members:
        row = R["rows"].get(m["key"])
        if row is None:
            out.append("T4 %s: `%s` has no row in the record" % (R["header"], m["key"]))
            continue
        if row["body"] != proof_ast.stamp(m["text"]):
            out.append("T5 `%s`: its body changed since its row was written (%s today, %s in the record)"
                       % (m["key"], proof_ast.stamp(m["text"]), row["body"]))
        c = ckeys.get(contract_key(m["key"]))
        if c is not None and row["contract"] != proof_ast.stamp(c["text"]):
            out.append("T6 `%s`: its contract changed since its row was written" % m["key"])
    for k in R["rows"]:
        if k not in mkeys:
            out.append("T4 the record's row `%s` names no member of the header" % k)
    for k, row in R["provider"].items():
        c = ckeys.get(k)
        if c is None:
            out.append("T2 the provider row `%s` has no contract" % k)
        elif row["contract"] != proof_ast.stamp(c["text"]):
            out.append("T6 `%s`: its contract changed since its row was written" % k)
    pkeys = {p["key"]: p for p in privates}
    for p in privates:
        row = R["private"].get(p["key"])
        if row is None:
            out.append("T4 %s: the private member `%s` has no row in the record" % (R["header"], p["key"]))
        elif row["body"] != proof_ast.stamp(p["text"]):
            out.append("T5 `%s`: its body changed since its row was written (%s today, %s in the record)"
                       % (p["key"], proof_ast.stamp(p["text"]), row["body"]))
    for k in R["private"]:
        if k not in pkeys:
            out.append("T4 the record's row `private %s` names no private member of the header" % k)
    if R["rest"] != rest:
        out.append("T5 %s: the text of the class outside its functions (its members' types, bases, constants), or of "
                   "its source files outside the stamped definitions and declarations, changed since the record was "
                   "written" % R["header"])
    for n, st in uses.items():
        row = R["uses"].get(n)
        if row is None:
            out.append("T8 `%s`: a detail or source-internal declaration the class uses has no row in the record" % n)
        elif row["text"] != st:
            out.append("T8 `%s`: a detail or source-internal declaration the class uses changed since its row was written" % n)
    for n in R["uses"]:
        if n not in uses:
            out.append("T8 the record's row `uses %s` names no detail or source-internal declaration the class uses" % n)
    if R["shared"] != shared:
        out.append("T6 %s: the text outside the contracts (the invariant, the helpers) changed since the record was "
                   "written" % R["contracts"][0])
    for k, row in [(k, r) for k, r in R["rows"].items() if k in mkeys] + list(R["provider"].items()):
        if not row["pages"]:
            out.append("T7 `%s`: its row names no page" % k)
        for page, st in row["pages"]:
            full = os.path.join(root, R["pages"], page)
            if not os.path.exists(full):
                out.append("T7 `%s`: its page %s is not there" % (k, page))
            elif proof_ast.page_stamp(full) != st:
                out.append("T7 `%s`: its page %s changed since its row was written" % (k, page))
    return out


def write(path, R, root, members, contracts, shared, privates, rest, uses):
    ckeys = {c["key"]: c for c in contracts if c["name"] not in R["helper"]}
    lines, rows_started = [], False
    for raw in proof_ast.read(path).splitlines():
        s = raw.strip()
        if "|" in s or s.startswith("shared ") or s.startswith("rest "):
            rows_started = True
            continue
        if rows_started and s.startswith("#"):
            continue
        lines.append(raw)
    while lines and not lines[-1].strip():
        lines.pop()
    lines.append("shared %s" % shared)
    lines.append("rest %s" % rest)
    for k, row in R["provider"].items():
        c = ckeys.get(k)
        parts = ["provider " + k, "contract %s" % (proof_ast.stamp(c["text"]) if c else "-")]
        for page, _ in row["pages"]:
            full = os.path.join(root, R["pages"], page)
            parts.append("page %s %s" % (page, proof_ast.page_stamp(full) if os.path.exists(full) else "-"))
        lines.append(" | ".join(parts))
    for m in members:
        row = R["rows"].get(m["key"])
        pages = [p for p, _ in row["pages"]] if row and row["pages"] else []
        if not pages:
            p = page_for(R, m["key"], root)
            if p is None:
                raise proof_ast.Refused("`%s` is new and no page is found for it: add `page-of %s <file>` to the record"
                                        % (m["key"], m["key"].split("(")[0]))
            pages = [p]
        c = ckeys.get(contract_key(m["key"]))
        parts = [m["key"], "body %s" % proof_ast.stamp(m["text"]), "contract %s" % (proof_ast.stamp(c["text"]) if c else "-")]
        for p in pages:
            full = os.path.join(root, R["pages"], p)
            parts.append("page %s %s" % (p, proof_ast.page_stamp(full) if os.path.exists(full) else "-"))
        lines.append(" | ".join(parts))
    for p in privates:
        lines.append("private %s | body %s" % (p["key"], proof_ast.stamp(p["text"])))
    for n, st in uses.items():
        lines.append("uses %s | text %s" % (n, st))
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main(argv):
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in argv), [])
    opts = {"--root": None, "--cxx": None, "--cxx-flags": None}
    do_write = "--write" in args
    if do_write:
        args.remove("--write")
    for o in list(opts):
        while o in args:
            i = args.index(o)
            if i + 1 >= len(args):
                print("proof_tie: %s needs a value" % o, file=sys.stderr)
                return 2
            opts[o] = args[i + 1]
            del args[i:i + 2]
    if len(args) != 1 or args[0].startswith("-"):
        print(__doc__, file=sys.stderr)
        return 2
    record = os.path.abspath(args[0])
    root = os.path.abspath(opts["--root"] or os.path.dirname(HERE))
    try:
        R = parse(record)
        cmd = proof_ast.compiler(opts["--cxx"], opts["--cxx-flags"])
        members, contracts, shared, privates, rest, uses, missing = gather(R, root, cmd)
        if do_write:
            write(record, R, root, members, contracts, shared, privates, rest, uses)
            R = parse(record)
        findings = check(R, root, members, contracts, shared, privates, rest, uses, missing)
    except proof_ast.Refused as e:
        print("proof_tie: %s" % e, file=sys.stderr)
        return 2
    for f in findings:
        print(f)
    n = len([c for c in contracts if c["name"] not in R["helper"]])
    apart = sum(1 for m in members + privates if m.get("apart"))
    print("proof_tie: %s: %d public members and free functions, %d contracts (%d of providers), %d rows, %d private "
          "members, %d defined apart from the class, %d detail and source-internal declarations; findings: %d"
          % (R["class"], len(members), n, len(R["provider"]), len(R["rows"]), len(privates), apart, len(uses), len(findings)))
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
