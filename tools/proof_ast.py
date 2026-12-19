#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""What the tools of a class's proof share (DESIGN 1297, 1298): the compiler's
syntax tree of a header (clang -fsyntax-only -Xclang -ast-dump=json, filtered
by a name), never its text read by a pattern; the functions a class declares,
by access, with their source ranges; and the stamp of a piece of source: the
first 12 hex digits of the SHA-256 of its text with the comments taken out
and the white space collapsed, so that a change of a comment or of the layout
is no change. A module of tools/proof_tie.py, proof_check.py, proof_sizes.py
and proof_mutants.py, not a tool of its own.

The compiler is the one given (--cxx; the ctests pass the build's), else
$CXX, else Homebrew's clang; --cxx-flags are the flags it is called with, one
string as CMAKE_CXX_FLAGS is (the ctests pass the build's SGCL_TOOL_CXX_FLAGS:
under tools/brew_clang.cmake the system's libc++ and its SDK).
"""
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess

DEFAULT_CXX = "/opt/homebrew/opt/llvm/bin/clang++"


class Refused(Exception):
    """a call the tools cannot answer (the compiler refused the header, a file is missing): status 2"""


class Stalled(Exception):
    """a probe of the machine that did not end within its cap: no answer, and no refusal either (a test fails on it,
    never skips)"""


# the cap of the SDK probe (xcrun answers in well under a second; a cold cache under load takes a few)
PROBE_CAP = 60


def compiler(cxx, cxx_flags):
    """the compiler's command as a list: the one given, else $CXX, else Homebrew's clang, else clang++ on the PATH,
    with the flags given; without flags on macOS the SDK's libc++ and sysroot, as tools/brew_clang.cmake gives them"""
    exe = cxx or os.environ.get("CXX") or (DEFAULT_CXX if os.path.exists(DEFAULT_CXX) else shutil.which("clang++"))
    if not exe:
        raise Refused("no clang++ (give --cxx)")
    flags = shlex.split(cxx_flags) if cxx_flags is not None else []
    if cxx_flags is None and shutil.which("xcrun"):
        try:
            r = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True, timeout=PROBE_CAP)
        except subprocess.TimeoutExpired:
            raise Stalled("xcrun --show-sdk-path did not end within %d s" % PROBE_CAP)
        sdk = r.stdout.strip()
        if r.returncode == 0 and os.path.exists(os.path.join(sdk, "usr/include/c++/v1")):
            flags = ["-nostdinc++", "-isystem", sdk + "/usr/include/c++/v1", "-isysroot", sdk]
    return [exe] + flags


def dump(cmd, includes, tu_text, flt):
    """the declarations whose qualified name holds `flt`, from a unit of `tu_text` compiled with -I `includes` (in
    order: a directory put in front of the tree comes first); [json objects]"""
    args = list(cmd) + ["-std=gnu++20"] + ["-I" + i for i in includes] + [
        "-fsyntax-only", "-x", "c++", "-Xclang", "-ast-dump=json", "-Xclang", "-ast-dump-filter=" + flt, "-"]
    r = subprocess.run(args, input=tu_text, capture_output=True, text=True)
    if r.returncode != 0:
        raise Refused("the compiler refused the unit (%s):\n%s" % (flt, r.stderr[-3000:]))
    dec = json.JSONDecoder()
    s, i, out = r.stdout, 0, []
    while True:
        i = s.find("{", i)
        if i < 0:
            return out
        o, i = dec.raw_decode(s, i)
        out.append(o)


def strip_comments(text):
    """the text with its comments taken out and its white space collapsed (string literals kept)"""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return re.sub(r"\s+", " ", "".join(out)).strip()


def stamp(text):
    return hashlib.sha256(strip_comments(text).encode()).hexdigest()[:12]


def page_stamp(path):
    """a page's stamp: its whole text, white space collapsed (a page has no comments to leave out)"""
    with open(path, encoding="utf-8") as f:
        return hashlib.sha256(re.sub(r"\s+", " ", f.read()).strip().encode()).hexdigest()[:12]


def loc_offset(loc, expand=False, args=False):
    """the file offset of a location of the header itself; inside a macro's expansion None, or with `expand` the
    place of the macro's name (a declaration that begins with SGCL_INLINE_HOT begins there), or with `args` inside a
    macro's argument the argument's own text (an assert's condition)"""
    if "spellingLoc" in loc or "expansionLoc" in loc:
        if args and loc.get("expansionLoc", {}).get("isMacroArgExpansion") and "offset" in loc.get("spellingLoc", {}):
            return loc["spellingLoc"]["offset"], loc["spellingLoc"].get("tokLen", 0)
        if expand and "expansionLoc" in loc:
            return loc["expansionLoc"].get("offset"), loc["expansionLoc"].get("tokLen", 0)
        return None
    return loc.get("offset"), loc.get("tokLen", 0)


def node_range(node, expand=False, args=False):
    """(begin, end) offsets of a node's text, end past its last token; None inside a macro, unless `expand` (a
    declaration's range: a macro at its ends stands for its name) or `args` (a macro's argument: its text)"""
    r = node.get("range", {})
    b, e = loc_offset(r.get("begin", {}), expand, args), loc_offset(r.get("end", {}), expand, args)
    if b is None or e is None or b[0] is None or e[0] is None:
        return None
    return b[0], e[0] + e[1]


FUNCS = ("CXXMethodDecl", "CXXConstructorDecl", "CXXDestructorDecl", "CXXConversionDecl", "FunctionDecl")


def normalize(t, self_names):
    """a type as a signature spells it: the library's namespaces and libc++'s left out, the class's own name SELF"""
    t = t.replace("sgcl::inline v1::", "").replace("sgcl::v1::", "").replace("sgcl::", "").replace("std::__1::", "std::")
    t = re.sub(r"\btypename\s+V::", "", t)
    t = re.sub(r"\bV::", "", t)
    for n in self_names:
        t = re.sub(r"\b" + re.escape(n) + r"<T, N>", "SELF", t)
        t = re.sub(r"\b" + re.escape(n) + r"<[^<>]*>", "SELF", t)
        t = re.sub(r"\b" + re.escape(n) + r"\b(?!<)", "SELF", t)
    return re.sub(r"\s+", " ", t).strip()


def signature(fn, self_names, friend=False):
    """a function's key: its name (SELF for a constructor, ~SELF for the destructor), its parameter types as
    spelled, `const` for a const member; ` = default` for an explicitly defaulted one"""
    kind = fn.get("kind")
    name = fn.get("name", "")
    if kind == "CXXConstructorDecl":
        name = "SELF"
    elif kind == "CXXDestructorDecl":
        name = "~SELF"
    params = [normalize(p.get("type", {}).get("qualType", "?"), self_names) for p in fn.get("inner", []) if p.get("kind") == "ParmVarDecl"]
    q = fn.get("type", {}).get("qualType", "")
    depth, close = 0, -1
    for j, c in enumerate(q):
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                close = j
    tail = q[close + 1:] if close >= 0 else ""
    key = ("friend " if friend else "") + "%s(%s)" % (name, ", ".join(params))
    if re.search(r"\bconst\b", tail):
        key += " const"
    if fn.get("explicitlyDefaulted") == "default":
        key += " = default"
    return key


def class_functions(objs, cls, self_names, src):
    """the functions a class template (or class) named `cls` declares in the header: [{key, access, text, begin,
    end, name, node}], access public, protected, private or friend; implicit members left out"""
    out = []

    def add(fn, outer, access, friend=False):
        if fn.get("isImplicit"):
            return
        rg = node_range(outer, expand=True)
        if rg is None:
            return
        out.append({"key": signature(fn, self_names, friend), "access": access, "text": src[rg[0]:rg[1]],
                    "begin": rg[0], "end": rg[1], "name": fn.get("name", ""), "node": fn})

    def walk(rec):
        access = "private" if rec.get("tagUsed") == "class" else "public"
        for m in rec.get("inner", []):
            k = m.get("kind")
            if k == "AccessSpecDecl":
                access = m.get("access", access)
            elif k in FUNCS:
                add(m, m, access)
            elif k == "FunctionTemplateDecl":
                fn = next((x for x in m.get("inner", []) if x.get("kind") in FUNCS), None)
                if fn is not None:
                    add(fn, m, access)
            elif k == "FriendDecl":
                for f in m.get("inner", []):
                    fn = f
                    if f.get("kind") == "FunctionTemplateDecl":
                        fn = next((x for x in f.get("inner", []) if x.get("kind") in FUNCS), None)
                    if fn is not None and fn.get("kind") in FUNCS:
                        add(fn, f if f.get("kind") == "FunctionTemplateDecl" else fn, "friend", True)

    for o in objs:
        if o.get("name") != cls:
            continue
        if o.get("kind") == "ClassTemplateDecl":
            for r in o.get("inner", []):
                if r.get("kind") == "CXXRecordDecl" and r.get("completeDefinition"):
                    walk(r)
        elif o.get("kind") == "CXXRecordDecl" and o.get("completeDefinition"):
            walk(o)
    # a key that appears twice (none in a class without overloads of one signature) gets #2, #3
    seen = {}
    for f in out:
        k = f["key"]
        if k in seen:
            seen[k] += 1
            f["key"] = "%s #%d" % (k, seen[k])
        else:
            seen[k] = 1
    return out


def free_functions(objs, names, self_names, src, takes):
    """the free function templates (or functions) of the header named in `names` of which a parameter names `takes`
    (the first, as `drop(tiny<T>&)`, or a later one, as `format_value(txt::format_sink&, const decimal&, …)` and
    `operator<<(std::ostream&, const decimal&)`: DESIGN 1574)"""
    out = []
    for o in objs:
        if o.get("name") not in names:
            continue
        fn = o
        if o.get("kind") == "FunctionTemplateDecl":
            fn = next((x for x in o.get("inner", []) if x.get("kind") in FUNCS), None)
        if fn is None or fn.get("kind") != "FunctionDecl":
            continue
        params = [p for p in fn.get("inner", []) if p.get("kind") == "ParmVarDecl"]
        if not any(takes in p.get("type", {}).get("qualType", "") for p in params):
            continue
        rg = node_range(o, expand=True)
        if rg is None:
            continue
        out.append({"key": signature(fn, self_names, True), "access": "free", "text": src[rg[0]:rg[1]],
                    "begin": rg[0], "end": rg[1], "name": fn.get("name", ""), "node": fn})
    return out


def read(path):
    if not os.path.exists(path):
        raise Refused("no file %s" % path)
    with open(path, encoding="utf-8") as f:
        return f.read()


def read_source(path):
    """a C++ file whose text the compiler's offsets cut: one character per byte (Latin-1), so that an offset of the
    syntax tree, which counts bytes, is an index of the text also past a character outside ASCII (a `…` of a comment);
    write such a text back with write_source (DESIGN 1337)"""
    if not os.path.exists(path):
        raise Refused("no file %s" % path)
    with open(path, encoding="latin-1", newline="") as f:
        return f.read()


def write_source(path, text):
    with open(path, "w", encoding="latin-1", newline="") as f:
        f.write(text)


# ----------------------------------------------------------------------------- a class whose members are defined apart
# (DESIGN 1337): the definitions of a class's members and of its friends and free functions wherever they stand (inline
# after the class in its header, or in a source file of the library), and what a source file keeps to itself (its
# unnamed namespace, its static functions and constants)

def file_of(node, root):
    """the real path of the file a top-level node of a dump lies in (a top-level node of -ast-dump-filter names its file:
    the dumper starts each matched declaration afresh), or None"""
    loc = node.get("loc", {})
    f = loc.get("file") or loc.get("expansionLoc", {}).get("file") or loc.get("spellingLoc", {}).get("file") \
        or node.get("range", {}).get("begin", {}).get("file") \
        or node.get("range", {}).get("begin", {}).get("expansionLoc", {}).get("file")
    if not f or f.startswith("<"):
        return None
    return os.path.realpath(f if os.path.isabs(f) else os.path.join(root, f))


def has_body(fn):
    """whether a function declaration carries its definition: a body, `= default` or `= delete`, or is pure"""
    if fn.get("explicitlyDefaulted") or fn.get("explicitlyDeleted") or fn.get("pure"):
        return True
    return any(isinstance(x, dict) and x.get("kind") == "CompoundStmt" for x in fn.get("inner", []))


def inner_function(node):
    """a function template's function, or the function itself"""
    if node.get("kind") == "FunctionTemplateDecl":
        return next((x for x in node.get("inner", []) if x.get("kind") in FUNCS), None)
    return node if node.get("kind") in FUNCS else None


def _member_keys(rec, self_names, out):
    """{id: key} of the functions a class record declares (members by their key, friends by theirs)"""
    for m in rec.get("inner", []):
        k = m.get("kind")
        if k in FUNCS or k == "FunctionTemplateDecl":
            fn = inner_function(m)
            if fn is not None and not fn.get("isImplicit"):
                key = signature(fn, self_names)
                for n in (m, fn):
                    out[n.get("id")] = key
        elif k == "FriendDecl":
            for f in m.get("inner", []):
                fn = inner_function(f)
                if fn is not None:
                    key = signature(fn, self_names, True)
                    for n in (f, fn):
                        out[n.get("id")] = key


def out_of_class(cmd, root, path, header, cls, names, span):
    """the definitions in the file `path` (the class's header or one of its source files, from the root) of the class's
    members and of the friends and free functions named `names`, outside the class's own text (`span`, its offsets in
    the header): [{key, text, begin, end, path}]. A definition is matched to its declaration by the compiler's chain of
    redeclarations (previousDecl), within one dump; its key is the declaration's, so that a parameter spelled otherwise
    in the definition is still that member's"""
    real = os.path.realpath(os.path.join(root, path))
    hreal = os.path.realpath(os.path.join(root, header))
    src = read_source(real)
    tu = "#include <%s>\n" % path
    out, seen = [], set()
    for flt in [cls] + [n for n in names if n != cls]:
        objs = dump(cmd, [root], tu, flt)
        keys = {}
        for o in objs:
            fo = file_of(o, root)
            if o.get("name") == cls and o.get("kind") in ("ClassTemplateDecl", "CXXRecordDecl"):
                recs = [o] if o.get("kind") == "CXXRecordDecl" else [r for r in o.get("inner", []) if r.get("kind") == "CXXRecordDecl"]
                for r in recs:
                    if r.get("completeDefinition"):
                        _member_keys(r, [cls], keys)
                continue
            fn = inner_function(o)
            if fn is None or fo != hreal:
                continue
            rg = node_range(o, expand=True)
            inside = rg is not None and span is not None and span[0] <= rg[0] and rg[1] <= span[1]
            if inside or not has_body(fn):
                # a friend declared in the class (its own top-level node when a filter names it) or a free function's
                # declaration in the header: the declarations the definitions point back to
                key = signature(fn, [cls], fn.get("kind") == "FunctionDecl")
                for n in (o, fn):
                    keys[n.get("id")] = key
        for o in objs:
            fn = inner_function(o)
            if fn is None or file_of(o, root) != real or not has_body(fn) or fn.get("isImplicit"):
                continue
            rg = node_range(o, expand=True)
            if rg is None or (real == hreal and span is not None and span[0] <= rg[0] and rg[1] <= span[1]):
                continue
            if rg in seen:
                continue
            key = keys.get(fn.get("previousDecl")) or keys.get(o.get("previousDecl"))
            if key is None:
                # no declaration of the class or of a named function before it: not one of the class's
                continue
            seen.add(rg)
            out.append({"key": key, "text": src[rg[0]:rg[1]], "begin": rg[0], "end": rg[1], "path": path})
    return sorted(out, key=lambda d: d["begin"])


def with_definitions(cmd, root, header, sources, cls, functions, frees, span):
    """each function of the class (and free function of the header) declared there and defined apart gets the text of
    its declaration and of each definition, in the order of the files (the header, then `sources`), and `apart`, the
    files of those definitions; ([definitions], [the functions declared without a body and defined nowhere])"""
    names = sorted({f["name"] for f in functions if f["access"] == "friend"} | {f["name"] for f in frees})
    defs, every = {}, []
    for path in [header] + list(sources):
        for d in out_of_class(cmd, root, path, header, cls, names, span):
            defs.setdefault(d["key"], []).append(d)
            every.append(d)
    missing = []
    for f in list(functions) + list(frees):
        apart = defs.get(f["key"].split(" #")[0], [])
        if apart:
            f["text"] = "\n".join([f["text"]] + [d["text"] for d in apart])
            f["apart"] = [d["path"] for d in apart]
        elif not has_body(f["node"]):
            missing.append(f)
    return every, missing


def class_span(objs, cls):
    """(begin, end) of the class's definition in its header: the template's text, or the class's"""
    for o in objs:
        if o.get("name") != cls:
            continue
        if o.get("kind") == "ClassTemplateDecl" and any(r.get("kind") == "CXXRecordDecl" and r.get("completeDefinition")
                                                        for r in o.get("inner", [])):
            return node_range(o, expand=True)
        if o.get("kind") == "CXXRecordDecl" and o.get("completeDefinition"):
            return node_range(o, expand=True)
    return None


INTERNAL_KINDS = {"VarDecl", "FunctionDecl", "FunctionTemplateDecl", "CXXRecordDecl", "ClassTemplateDecl", "EnumDecl",
                  "TypeAliasDecl", "TypedefDecl", "VarTemplateDecl", "TypeAliasTemplateDecl"}


def internal_decls(cmd, root, path, wanted):
    """{name: [(real path, (begin, end))]} of what the source file `path` keeps to itself: every declaration of its
    unnamed namespaces, and each function or variable of `wanted` it declares `static` at namespace scope (looked up by
    name, one dump each: a name the file's text declares so)"""
    real = os.path.realpath(os.path.join(root, path))
    src = read_source(real)
    tu = "#include <%s>\n" % path
    out, seen = {}, set()

    def add(o):
        if o.get("kind") not in INTERNAL_KINDS or not o.get("name") or o.get("isImplicit"):
            return
        if file_of(o, root) != real:
            return
        rg = node_range(o, expand=True)
        if rg is None or rg in seen:
            return
        seen.add(rg)
        out.setdefault(o["name"], []).append((real, rg))

    for o in dump(cmd, [root], tu, "(anonymous namespace)"):
        add(o)
    code = strip_comments(src)
    for name in sorted(wanted):
        if name in out or not re.search(r"\bstatic\b[^;{}()]*\b%s\s*(\(|=|\{|;)" % re.escape(name), code):
            continue
        for o in dump(cmd, [root], tu, name):
            if o.get("name") == name and (o.get("storageClass") == "static"):
                add(o)
    return out
