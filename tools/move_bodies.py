#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The compiled library's mover (DESIGN 570): the bodies of a header's
non-template functions that are neither hot nor short go to the library's
source of the same path, sgcl/a/b.h -> src/a/b.cpp; the header keeps their
declarations. Variables that need one definition (namespace-scope `inline`
variables, `inline static` members, `inline thread_local` of trivial types)
become declarations there and definitions in the source, `constinit` on both:
a variable whose initializer is not constant fails to compile and is kept.

    python3 -I tools/move_bodies.py <root> <header>... [--dry] [--list FILE] [--only-marked]

What stays in the header:
  - templates (a function template, a member of a class template, a member
    of a class nested in one, a specialization), constexpr and consteval
  - hot functions (SGCL_INLINE_HOT, SGCL_ALWAYS_INLINE, always_inline,
    __forceinline, the SGCL_INLINE_<target> macros), also when only the
    in-class declaration of an out-of-class definition says so
  - bodies of at most SMALL_BODY_LINES lines of code (DESIGN 452), unless
    FORCE_MOVE names them (the engine's singletons)
  - bodies that ask whether they are constant-evaluated or use
    __builtin_constant_p
  - a deduced return type (auto, decltype(auto)) without a trailing one
  - namespace-scope `static` functions and everything in an anonymous
    namespace (internal linkage)
  - friend functions with default arguments; members whose parameter types
    are spelled like a member of the class (out of the class they would
    name the member); bodies that read a namespace-scope `static` or
    anonymous-namespace variable of the header (the source would have a
    copy of its own)
  - function-try-blocks, user-defined literals, declarations a conditional
    directive runs through
  - variables with a dynamic initializer (initialization order), `const`
    and `constexpr` ones, thread_locals of a type not known to be trivially
    destructible (an extern thread_local with a destructor is read through
    the TLS wrapper call at every access)

--only-marked: only the functions whose declaration carries the comment
/*move*/ (written where SGCL_INLINE_HOT or inline was, or before the return
type) move, hot, short or called from what stays alike, and nothing else
in the header; the comment is taken out of every file. A later pass over
headers converted already, which must not move what the first pass's
rules would now move (DESIGN 574).

Hidden state (DESIGN 571 point 2; HIDDEN in tools/move_bodies.d/<module>.py:
the state struct and the handle's member): the struct's definition moves to
the library-private src/<path>_state.h (included by the header's source),
the header keeps `struct State;` and the handle (a tracked_ptr to an
incomplete type copies, moves and destroys); every function whose body
touches the state (member->, member.get(, *member, the state's type, e.g.
make_tracked<State> in a constructor) moves, hot or short, its hot macro
dropped (a call now). A template or constexpr function that touches the
state cannot move: reported as an EXCEPTION, to be resolved by hand.

The tables of each module (FORCE_MOVE, KEEP, EXTRA_INCLUDES, PARENT, HIDDEN)
are in tools/move_bodies.d/<module>.py.

A body inside #if/#ifdef/#elif/#else keeps its condition in the source.
Default arguments stay in the declaration; override/final and the
keywords static/virtual/explicit/inline/friend stay there alone. A member's
return type is written as a trailing one (looked up in the class's scope),
or qualified where a member's name shadows one of its words.
Pass 2: an earlier `inline` declaration of a moved free function loses
`inline` too (an inline declaration would make the definition inline).
"""
import bisect, os, re, sys

MARK = "/*move*/"   # --only-marked
HOT_WORDS = ("SGCL_INLINE_HOT", "SGCL_ALWAYS_INLINE", "always_inline", "__forceinline", "SGCL_INLINE_X86", "SGCL_INLINE_ARM64")
SKIP_WORDS = ("constexpr", "consteval", "template", "requires", "operator\"\"", "try")
SMALL_BODY_LINES = 3
# The tables of every module, one file each (tools/move_bodies.d/<module>.py,
# DESIGN 570/571), merged here: a module's package edits its own file only.
# Each file may set, keyed by header (sgcl/<module>/...):
#   FORCE_MOVE      names whose bodies move whatever their size or attributes
#                   (the engine's singletons, state the programs never see)
#   KEEP            names that never move (a reason each in a comment)
#   EXTRA_INCLUDES  the library's private headers (src/) a source includes
#                   after its header
#   PARENT          a header that compiles only after another: its source
#                   includes that one first
#   HIDDEN          the hidden state of a module's type (DESIGN 571 point 2):
#                   (the state struct's name, the handle's member), see below
FORCE_MOVE, KEEP, EXTRA_INCLUDES, PARENT, HIDDEN = {}, {}, {}, {}, {}

def load_tables(here=os.path.join(os.path.dirname(os.path.abspath(__file__)), "move_bodies.d")):
    for f in sorted(os.listdir(here)) if os.path.isdir(here) else ():
        if not f.endswith(".py"):
            continue
        tables = {}
        exec(compile(open(os.path.join(here, f)).read(), os.path.join(here, f), "exec"), tables)
        for name, into in (("FORCE_MOVE", FORCE_MOVE), ("KEEP", KEEP), ("EXTRA_INCLUDES", EXTRA_INCLUDES), ("PARENT", PARENT), ("HIDDEN", HIDDEN)):
            for header, value in tables.get(name, {}).items():
                if header in into:
                    sys.exit(f"{f}: {name}[{header}] given twice")
                into[header] = value

load_tables()
# thread_local types known to be trivially destructible with a constant
# initializer: their extern declarations read the variable directly
TRIVIAL_TLS = {"bool", "char", "int", "unsigned", "size_t", "uintptr_t", "intptr_t", "uint8_t", "uint16_t", "uint32_t",
               "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t", "double", "float", "ThreadStack", "DebugThreadAllocations"}
ATTR_ARG_WORDS = {"alignas", "decltype", "__attribute__", "noexcept", "sizeof", "alignof", "__declspec", "requires", "static_assert", "typeid"}
# words that are never a member's name (a misread declaration of a member
# function type, std::function<void(unsigned)>, names its keyword)
KEYWORDS = {"const", "volatile", "void", "unsigned", "signed", "int", "char", "bool", "long", "short", "float", "double", "auto",
            "struct", "class", "enum", "union", "typename", "std", "noexcept", "decltype", "sizeof", "operator", "static",
            "inline", "constexpr", "mutable", "explicit", "virtual", "friend", "this", "nullptr", "true", "false"}
LICENSE = ("//------------------------------------------------------------------------------\n"
           "// SGCL: a C++20 application platform\n"
           "// Copyright (c) 2022-2026 Sebastian Nibisz\n"
           "// SPDX-License-Identifier: Apache-2.0\n"
           "//------------------------------------------------------------------------------\n")

class Src:
    def __init__(self, text):
        self.t = text
        self.m, self.directives = mask(text)

def mask(t):
    """t with comments, string and char literals and preprocessor lines blanked
    (newlines kept); the directives as (offset, end, text)"""
    out = list(t)
    n = len(t)
    i = 0
    directives = []
    line_start = True
    def blank(a, b):
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "
    while i < n:
        c = t[i]
        if line_start and c in " \t":
            i += 1
            continue
        if line_start and c == "#":
            j = i
            while True:
                e = t.find("\n", j)
                if e == -1:
                    e = n
                if e > 0 and t[e - 1] == "\\":
                    j = e + 1
                    continue
                break
            # a block comment that starts on the directive's line and runs on
            k = t.find("/*", i, e)
            if k != -1 and t.find("//", i, k) == -1:
                ce = t.find("*/", k + 2)
                if ce != -1 and ce > e:
                    e = t.find("\n", ce)
                    e = n if e == -1 else e
            directives.append((i, e, t[i:e]))
            blank(i, e)
            i = e
            continue
        line_start = False
        if c == "\n":
            line_start = True
            i += 1
            continue
        if t.startswith("//", i):
            e = t.find("\n", i)
            e = n if e == -1 else e
            blank(i, e)
            i = e
            continue
        if t.startswith("/*", i):
            e = t.find("*/", i + 2)
            e = n if e == -1 else e + 2
            blank(i, e)
            i = e
            continue
        mm = re.match(r'(?:u8|u|U|L)?R"([^()\\ ]{0,16})\(', t[i:i + 24])
        if mm and (i == 0 or not (t[i - 1].isalnum() or t[i - 1] == "_")):
            delim = ")" + mm.group(1) + '"'
            e = t.find(delim, i + mm.end())
            e = n if e == -1 else e + len(delim)
            blank(i + 1, e - 1)
            i = e
            continue
        if c == '"':
            j = i + 1
            while j < n and t[j] != '"':
                j += 2 if t[j] == "\\" else 1
            blank(i + 1, j)
            i = j + 1
            continue
        if c == "'":
            # a digit separator: inside a number token
            k = i - 1
            while k >= 0 and (t[k].isalnum() or t[k] in "_."):
                k -= 1
            tok = t[k + 1:i]
            if tok and tok[0].isdigit() and i + 1 < n and t[i + 1].isalnum():
                i += 1
                continue
            j = i + 1
            while j < n and t[j] != "'":
                j += 2 if t[j] == "\\" else 1
            blank(i + 1, j)
            i = j + 1
            continue
        i += 1
    return "".join(out), directives

def match_close(m, i, o, c):
    """the index of the bracket closing m[i] == o"""
    d = 0
    n = len(m)
    while i < n:
        ch = m[i]
        if ch == o:
            d += 1
        elif ch == c:
            d -= 1
            if d == 0:
                return i
        i += 1
    raise ValueError("unbalanced " + o)

def skip_angles(m, i):
    """m[i] == '<': the index past the matching '>' (template headers)"""
    d = 0
    n = len(m)
    while i < n:
        ch = m[i]
        if ch == "(":
            i = match_close(m, i, "(", ")") + 1
            continue
        if ch == "<":
            d += 1
        elif ch == ">":
            d -= 1
            if d == 0:
                return i + 1
        i += 1
    return n

def top_split(s, sep=","):
    """s split at top-level separators (outside (), [], {}, <> of templates)"""
    parts = []
    d = 0
    a = 0
    angle = 0
    i = 0
    n = len(s)
    while i < n:
        ch = s[i]
        if ch in "([{":
            d += 1
        elif ch in ")]}":
            d -= 1
        elif ch == "<" and d == 0:
            prev = s[:i].rstrip()
            if prev and (prev[-1].isalnum() or prev[-1] in "_:") and not s.startswith("<<", i) and not s.startswith("<=", i):
                angle += 1
        elif ch == ">" and d == 0 and angle > 0 and not s.startswith(">=", i):
            angle -= 1
        elif ch == sep and d == 0 and angle == 0:
            parts.append(s[a:i])
            a = i + 1
        i += 1
    parts.append(s[a:])
    return parts

def default_cut(pm):
    """the offset of a parameter's top-level '=' (its default), or None"""
    d = 0
    for k, ch in enumerate(pm):
        if ch in "([{":
            d += 1
        elif ch in ")]}":
            d -= 1
        elif ch == "=" and d == 0:
            if (k + 1 < len(pm) and pm[k + 1] == "=") or (k > 0 and pm[k - 1] in "=<>!"):
                continue
            return k
    return None

def tidy(text, spans):
    """the blank lines an edit leaves (DESIGN 574): around each span of text
    an edit wrote, a line of spaces alone is empty, a run of empty lines is
    one, and none is left before a closing brace; the rest of the file as
    it was"""
    def blank(line):   # a moved function's mark is all a removed definition may leave
        return line.replace(MARK, "").strip() == ""
    lines = text.split("\n")
    starts, pos = [], 0
    for l in lines:
        starts.append(pos)
        pos += len(l) + 1
    dirty = set()
    for a, b in spans:
        i = bisect.bisect_right(starts, a) - 1
        j = bisect.bisect_right(starts, max(a, b - 1)) - 1
        dirty.update(range(max(0, i - 1), min(len(lines), j + 2)))
    # the runs of blank lines that touch a dirty line
    out, k = [], 0
    while k < len(lines):
        if blank(lines[k]):
            e = k
            while e < len(lines) and blank(lines[e]):
                e += 1
            if any(x in dirty for x in range(max(0, k - 1), min(len(lines), e + 1))):
                closing = e < len(lines) and lines[e].strip() in ("}", "};") and k > 0
                if not closing:
                    out.append("")   # one blank line; at the end, the file's last newline
            else:
                out.extend(lines[k:e])
            k = e
            continue
        out.append(lines[k])
        k += 1
    return "\n".join(out)

def param_key(params):
    """a parameter list as pass 3 compares them: no default arguments, no
    spaces (the overload a moved definition is of)"""
    out, depth, skip = [], 0, False
    for ch in params:
        if ch in "<([{":
            depth += 1
        elif ch in ">)]}":
            depth -= 1
        if depth == 0 and ch == "=":
            skip = True
            continue
        if depth == 0 and ch == ",":
            skip = False
        if not skip:
            out.append(ch)
    return "".join("".join(out).split())

def strip_defaults(params_text, params_mask):
    """the parameter list (without its parentheses) without default arguments"""
    out = []
    pos = 0
    for pm in top_split(params_mask):
        pt = params_text[pos:pos + len(pm)]
        pos += len(pm) + 1
        cut = default_cut(pm)
        out.append(pt[:cut].rstrip() if cut is not None else pt)
    return ",".join(out)

def has_defaults(params_mask):
    return any(default_cut(pm) is not None for pm in top_split(params_mask))

def directive_kw(text):
    mm = re.match(r"#\s*(\w+)\s*(.*)", text, re.S)
    if not mm:
        return "", ""
    expr = mm.group(2)
    expr = re.sub(r"/\*.*?\*/", " ", expr, flags=re.S)
    expr = re.sub(r"//.*", "", expr)
    expr = " ".join(expr.replace("\\\n", " ").split())
    return mm.group(1), expr

def condition_snapshots(directives):
    """for each directive, the condition (a list of #if expressions, all
    true) of the text after it, and the conditional depth there"""
    stack = []   # frames: [previous branch conditions (list), current condition or None]
    snaps = []
    for off, end, text in directives:
        kw, expr = directive_kw(text)
        if kw in ("if", "ifdef", "ifndef"):
            cond = expr if kw == "if" else (("defined(" if kw == "ifdef" else "!defined(") + expr + ")")
            stack.append([[], cond])
        elif kw in ("elif", "elifdef", "elifndef") and stack:
            fr = stack[-1]
            fr[0].append(fr[1])
            fr[1] = expr if kw == "elif" else (("defined(" if kw == "elifdef" else "!defined(") + expr + ")")
        elif kw == "else" and stack:
            fr = stack[-1]
            fr[0].append(fr[1])
            fr[1] = None
        elif kw == "endif" and stack:
            stack.pop()
        conds = []
        for prev, cur in stack:
            parts = ["!(" + p + ")" for p in prev]
            if cur is not None:
                parts.append("(" + cur + ")")
            conds.append(" && ".join(parts))
        snaps.append((list(conds), len(stack)))
    return snaps

MOVED_FREE = []
DECLS = []
# names called from the fast paths that stay in headers (the hot functions,
# and the functions that stay for being called there): a function of that
# name was inlinable into a fast path of the programs and stays too, unless
# it is out of line already (SGCL_NOINLINE, SGCL_COLD). Main: a fixpoint over
# every header of the library. By name: a name some hot function calls keeps
# every function of that name.
CALLS = set()
KEEP_CALLED = set()
CALL_KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "alignof", "decltype", "noexcept", "catch", "assert",
                 "static_cast", "reinterpret_cast", "const_cast", "dynamic_cast", "alignas", "requires", "typeid",
                 "static_assert", "defined", "__builtin_expect", "co_return", "co_await", "co_yield", "throw", "new", "delete"}
CALL_RE = re.compile(r"(\.|->|(?:[A-Za-z_]\w*)\s*::\s*)?(?<![\w])(~?[A-Za-z_]\w*)\s*(?:<[^;{}()]*?>)?\s*\(")
NOINLINE_WORDS = ("SGCL_NOINLINE", "SGCL_COLD", "noinline")
API = "SGCL_API"
REPORT = []   # (header, kind, name, reason)

class Func:
    pass

class Var:
    pass

def parse(src, rel, opts):
    t, m = src.t, src.m
    dir_offs = [d[0] for d in src.directives]
    snaps = condition_snapshots(src.directives)
    def cond_at(pos):
        k = bisect.bisect_right(dir_offs, pos) - 1
        return snaps[k] if k >= 0 else ([], 0)
    def directive_inside(a, b):
        k = bisect.bisect_left(dir_offs, a)
        return k < len(dir_offs) and dir_offs[k] < b
    funcs, vars_ = [], []
    members = {}   # class chain (tuple) -> (non-type member names, type member names)
    member_decls = {}   # class chain -> {name: [declaration heads]}
    statics = set()   # namespace-scope static / anonymous-namespace variable names
    def note(chain, name, is_type):
        if not chain or not name or name in KEYWORDS:
            return
        e = members.setdefault(tuple(chain), (set(), set()))
        e[1 if is_type else 0].add(name)
    n = len(m)

    def scope(i, chain, nschain, kind, movable, anon):
        """parses a namespace or class body from i to its '}' (or the end)"""
        decl = i
        while i < n:
            ch = m[i]
            if ch in " \t\n":
                i += 1
                continue
            if ch == "(":
                i = match_close(m, i, "(", ")") + 1
                continue
            if ch == "[":
                i = match_close(m, i, "[", "]") + 1
                continue
            if ch == "}":
                return i + 1
            if ch == ";":
                handle_decl_semicolon(decl, i, chain, nschain, kind, movable, anon)
                if kind == "class":
                    note_member(decl, i, chain)
                i += 1
                decl = i
                continue
            if ch == ":" and kind == "class":
                head = m[decl:i].strip()
                if head in ("public", "private", "protected") and not m.startswith("::", i) and m[i - 1] != ":":
                    i += 1
                    decl = i
                    continue
            if ch == "<":
                head = m[decl:i].strip()
                if re.fullmatch(r"(?:.*\s)?template\s*", head) or head.endswith("template"):
                    i = skip_angles(m, i)
                    continue
            if ch == "{":
                head = m[decl:i].strip()
                hs1 = " ".join(head.split())
                if head.endswith("=") or (head and "(" not in head and re.search(r"[\w\]>]$", head)
                        and not re.match(r"^(\[\[.*?\]\]\s*)*(template|class|struct|union|enum|namespace|inline namespace|extern)\b", hs1)):
                    # a brace initializer: part of the declaration
                    i = match_close(m, i, "{", "}") + 1
                    continue
                i = block(decl, i, chain, nschain, kind, movable, anon)
                decl = i
                continue
            i += 1
        return i

    def note_member(a, b, chain):
        hs = " ".join(m[a:b].split())
        if not hs:
            return
        um = re.match(r"^using\s+([A-Za-z_]\w*)\s*=", hs)
        if um:
            note(chain, um.group(1), True)
            return
        if hs.startswith("typedef"):
            tm2 = re.search(r"([A-Za-z_]\w*)\s*$", hs)
            if tm2:
                note(chain, tm2.group(1), True)
            return
        fm = re.match(r"^(?:template\s*<.*>\s*)?(?:class|struct|union|enum(?:\s+class)?)\s+([A-Za-z_]\w*)\s*;?$", hs)
        if fm:
            note(chain, fm.group(1), True)
            return
        pre = hs.split("=")[0]
        if "(" in pre:
            p0 = find_params(m[a:b])
            if p0 is not None:
                w = re.search(r"([A-Za-z_~]\w*)\s*$", m[a:a + p0])
                if w:
                    note(chain, w.group(1), False)
                    member_decls.setdefault(tuple(chain), {}).setdefault(w.group(1), []).append(hs)
                    MEMBER_POS.setdefault(tuple(chain), {}).setdefault(w.group(1), []).append(a)
            return
        w = re.search(r"([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*(:\s*\d+)?\s*(\{.*)?$", pre)
        if w:
            note(chain, w.group(1), False)

    def handle_decl_semicolon(a, b, chain, nschain, kind, movable, anon):
        text_m = m[a:b]
        hs0 = " ".join(text_m.split())
        if kind == "namespace":
            if "(" in hs0.split("=")[0] and not re.search(r"\b(constexpr|template|using|typedef|friend|static|extern)\b", hs0):
                p0 = find_params(text_m)
                if p0 is not None:
                    w = re.search(r"([A-Za-z_]\w*)\s*$", text_m[:p0])
                    if w:
                        DECLS.append((a, b, tuple(re.sub(r"^(inline\s+)?namespace\s*", "", o) for o in nschain), w.group(1)))
            # a namespace-scope static or anonymous-namespace variable: a
            # moved body that reads it would read the source's own copy
            if (re.match(r"^(inline\s+)?static\b", hs0) or anon) and not re.search(r"\b(constexpr|const|using|typedef)\b", hs0) \
                    and "(" not in hs0.split("=")[0]:
                w = re.search(r"([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*(=.*|\{.*)?$", hs0)
                if w:
                    statics.add(w.group(1))
        if not movable:
            return
        text_s = text_m.strip()
        if not re.search(r"\binline\b", text_s):
            return
        if re.search(r"\b(constexpr|template|using|typedef|extern|friend|operator)\b", text_s):
            return
        if "(" in text_s.split("=")[0] and "{" not in text_s and "=" not in text_s:
            return   # a function declaration
        if kind == "namespace" and re.search(r"\bstatic\b", text_s):
            return
        before_decl = re.split(r"\(\s*\*", text_s.split("=")[0].split("{")[0])[0]
        while re.search(r"<[^<>]*>", before_decl):
            before_decl = re.sub(r"<[^<>]*>", " ", before_decl)
        is_const = re.search(r"\bconst\b", before_decl) is not None
        v = Var()
        v.start, v.end = a + (len(text_m) - len(text_m.lstrip())), b + 1
        v.chain, v.nschain, v.kind = list(chain), list(nschain), kind
        v.cond, v.depth = cond_at(v.start)
        v.is_const = is_const
        vars_.append(v)

    def block(decl, i, chain, nschain, kind, movable, anon):
        """m[i] == '{' ending the declaration from decl; returns the index after it"""
        head_m = m[decl:i]
        hs = " ".join(head_m.split())
        if re.match(r"^(inline\s+)?namespace\b", hs):
            name_m = re.match(r"^(?:inline\s+)?namespace\s*([\w:]*)", hs)
            opener = hs
            if "=" in hs:
                return match_close(m, i, "{", "}") + 1
            is_anon = not name_m.group(1)
            return scope(i + 1, chain, nschain + [opener], "namespace", movable and not is_anon, anon or is_anon)
        if re.match(r"^extern\b", hs) or hs.startswith("enum") or re.search(r"\benum\b", hs.split("=")[0]):
            em = re.match(r"^enum(?:\s+class|\s+struct)?\s+([A-Za-z_]\w*)", hs)
            if em and kind == "class":
                note(chain, em.group(1), True)
            return match_close(m, i, "{", "}") + 1
        is_template = False
        body_hs = hs
        if re.match(r"^template\s*<", hs):
            is_template = True
            k = skip_angles(hs, hs.index("<"))
            body_hs = hs[k:].strip()
        body_hs2 = re.sub(r"\[\[.*?\]\]", " ", body_hs).strip()
        cm = re.match(r"^(class|struct|union)\b(.*)$", body_hs2)
        if cm and "(" not in re.sub(r"(alignas|SGCL_[A-Z0-9_]+)\s*\([^)]*\)", "", cm.group(2)):
            rest = re.sub(r"alignas\s*\([^)]*\)", " ", cm.group(2)).strip()
            rest = re.sub(r"^(SGCL_[A-Z0-9_]+\s*(\([^)]*\))?\s*)+", "", rest)
            nm = re.match(r"^([A-Za-z_]\w*)", rest)
            if not nm or nm.group(1) == "final":
                return match_close(m, i, "{", "}") + 1
            name = nm.group(1)
            after = rest[nm.end():]
            # a nested class defined outside its class (class json::reader):
            # its members are the outer class's chain's
            names = [name]
            while after.lstrip().startswith("::"):
                after = after.lstrip()[2:].lstrip()
                nm2 = re.match(r"^([A-Za-z_]\w*)", after)
                if not nm2:
                    break
                names.append(nm2.group(1))
                after = after[nm2.end():]
            if after.strip().startswith("<") or after.strip().startswith("::"):
                movable_c = False   # a specialization
            else:
                movable_c = movable and not is_template
            if kind == "class":
                note(chain, name, True)
            return scope(i + 1, chain + names, nschain, "class", movable_c, anon)
        if "(" in hs and is_function_head(head_m):
            return function(decl, i, chain, nschain, kind, movable and not is_template, is_template)
        return match_close(m, i, "{", "}") + 1

    def is_function_head(head_m):
        h = re.sub(r"operator\s*(\(\s*\)|\[\s*\]|[^\s(]+)", "operator@", head_m)
        for ch in h:
            if ch == "(":
                break
            if ch == "=":
                return False
        return True

    def function(decl, i, chain, nschain, kind, movable, is_template):
        head_m = m[decl:i]
        p_open = find_params(head_m)
        if p_open is None:
            return match_close(m, i, "{", "}") + 1
        p_close = match_close(head_m, p_open, "(", ")")
        after = head_m[p_close + 1:]
        init_colon = None
        dd = 0
        for k, ch in enumerate(after):
            if ch in "([":
                dd += 1
            elif ch in ")]":
                dd -= 1
            elif ch == ":" and dd == 0 and not (k + 1 < len(after) and after[k + 1] == ":") and not (k > 0 and after[k - 1] == ":"):
                init_colon = p_close + 1 + k
                break
        quals = after if init_colon is None else head_m[p_close + 1:init_colon]
        if not re.fullmatch(r"\s*((const|volatile|mutable|override|final|&&|&|noexcept\s*(\(.*\))?|SGCL_[A-Z0-9_]+|__attribute__\s*\(\(.*\)\))\s*)*(->.*)?", quals, re.S):
            return match_close(m, i, "{", "}") + 1
        body = i
        if init_colon is not None:
            while True:
                prev = m[decl:body].rstrip()
                if prev.endswith(")") or prev.endswith("}"):
                    break
                body = match_close(m, body, "{", "}") + 1
                while body < n and m[body] != "{":
                    if m[body] == "(":
                        body = match_close(m, body, "(", ")") + 1
                        continue
                    body += 1
                if body >= n:
                    return n
        end = match_close(m, body, "{", "}")
        f = Func()
        f.decl, f.body, f.end = decl, body, end + 1
        f.chain, f.nschain, f.kind = list(chain), list(nschain), kind
        f.p_open, f.p_close = decl + p_open, decl + p_close
        f.init_colon = decl + init_colon if init_colon is not None else None
        f.movable = movable and not is_template
        cs = len(head_m) - len(head_m.lstrip())
        f.cond, f.depth = cond_at(decl + cs)
        f.split_by_directive = directive_inside(decl + cs, body)
        if kind == "class":
            w = re.search(r"([A-Za-z_~]\w*)\s*$", head_m[:p_open])
            if w:
                note(chain, w.group(1), False)
        funcs.append(f)
        return end + 1

    def find_params(head_m):
        k = head_m.find("operator")
        while k != -1 and (k > 0 and (head_m[k - 1].isalnum() or head_m[k - 1] == "_")):
            k = head_m.find("operator", k + 1)
        if k != -1:
            j = k + len("operator")
            while j < len(head_m) and head_m[j] in " \t\n":
                j += 1
            if head_m.startswith("()", j) or re.match(r"\(\s*\)", head_m[j:]):
                j = head_m.index(")", j) + 1
            p = head_m.find("(", j)
            return p if p != -1 else None
        j = 0
        while True:
            p = head_m.find("(", j)
            if p == -1:
                return None
            before = head_m[:p].rstrip()
            w = re.search(r"([A-Za-z_~]\w*)$", before)
            if w and (w.group(1) in ATTR_ARG_WORDS or re.fullmatch(r"[A-Z][A-Z0-9_]+", w.group(1))):
                j = match_close(head_m, p, "(", ")") + 1
                continue
            if not w:
                return None
            return p

    MEMBER_POS.clear()
    scope(0, [], [], "namespace", True, False)
    return funcs, vars_, members, member_decls, statics

def split_prefix(prefix):
    """attributes (SGCL_* macros, [[...]], __attribute__((...))), the keywords
    static/virtual/explicit/inline/friend, the rest (the return type)"""
    attrs, kws = [], []
    i = 0
    s = prefix
    while i < len(s):
        if s[i].isspace():
            i += 1
            continue
        if s.startswith("[[", i):
            j = s.index("]]", i) + 2
            attrs.append(s[i:j])
            i = j
            continue
        mm = re.match(r"(SGCL_[A-Z0-9_]+|__attribute__)\s*", s[i:])
        if mm:
            j = i + mm.end()
            if j < len(s) and s[j] == "(":
                j = match_close(s, j, "(", ")") + 1
            attrs.append(s[i:j].strip())
            i = j
            continue
        mm = re.match(r"(static|virtual|explicit|inline|friend)\b", s[i:])
        if mm and (i == 0 or not (s[i - 1].isalnum() or s[i - 1] == "_")):
            kws.append(mm.group(1))
            i += mm.end()
            continue
        i += 1
    r = s
    for a in attrs:
        r = r.replace(a, " ", 1)
    for k in kws:
        r = re.sub(r"\b" + k + r"\b", " ", r, count=1)
    ret = re.sub(r"\s+", " ", r).strip()
    return attrs, kws, ret

def reindent(text, delta, target):
    """the lines after the first moved left by delta columns (never past
    their own text), the first prefixed by target; a body with a raw string
    keeps its lines as they are"""
    lines = text.split("\n")
    if delta > 0 and 'R"' not in text:
        out = [lines[0]]
        for l in lines[1:]:
            k = len(l) - len(l.lstrip(" "))
            out.append(l[min(k, delta):])
        lines = out
    return target + "\n".join(lines)

def is_called(name, chain):
    """a fast path calls the function: a member (chain: its class) through
    an object, its class or from a member of its class; a free function
    bare or through a namespace"""
    if chain:
        return ("member", name, None) in KEEP_CALLED or any(c[0] == "qual" and c[1] == name and c[2] == chain[-1] for c in KEEP_CALLED) \
            or any(c[0] == "bare" and c[1] == name and tuple(c[2][:len(chain)]) == tuple(chain) for c in KEEP_CALLED)
    return any(c[1] == name and c[0] in ("bare", "qual") for c in KEEP_CALLED)

def with_api(decl):
    """SGCL_API after the declaration's [[attributes]] (sgcl/core/detail/api.h)"""
    if re.search(r"\bSGCL_API\b", decl):
        return decl
    am = re.match(r"((?:\[\[.*?\]\]\s*)*)", decl, re.S)
    return decl[:am.end()] + API + " " + decl[am.end():]

def add_api_include(rel, t):
    """the include of core/detail/api.h after #pragma once, when the header uses SGCL_API and lacks it"""
    if not re.search(r"\bSGCL_API\b", t) or re.search(r'#include [<"][./]*(sgcl/)?(core/)?(detail/)?api\.h[>"]', t) or rel == "sgcl/core/detail/api.h":
        return t
    return t.replace("#pragma once\n", "#pragma once\n\n#include <sgcl/core/detail/api.h>   // SGCL_API\n", 1)

NAMESPACE_RE = re.compile(r"(?<![\w:])namespace\s+sgcl\b(?!\s*::\s*inline\b)(?=\s*(::|\{))")

def versioned_namespace(W, rel, opts):
    """every definition of namespace sgcl (or one nested in it) opened as
    sgcl::inline v1 (DESIGN 571: a later break of the ABI is a link error)"""
    path = os.path.join(W, rel)
    t = open(path).read()
    m, _ = mask(t)
    hits = [mm.start() for mm in NAMESPACE_RE.finditer(m) if not re.search(r"\busing\s*$", m[max(0, mm.start() - 16):mm.start()])]
    for k in reversed(hits):
        e = t.index("sgcl", k) + 4
        t = t[:e] + "::inline v1" + t[e:]
    if hits and not opts.get("dry"):
        open(path, "w").write(t)
    return len(hits)

def state_header(rel):
    """the library-private header of a header's hidden states"""
    return "src/" + rel[len("sgcl/"):-2] + "_state.h"

def touches_state(tname, member, text_m):
    """a body (masked) that reads the state: through the handle's member,
    or naming the state's type"""
    mem = re.escape(member)
    return re.search(r"(?<![\w.>])" + mem + r"\s*(->|\.get\s*\()|\*\s*" + mem + r"\b|\b" + re.escape(tname) + r"\b", text_m) is not None

def namespaces_at(m, pos):
    """the namespace definitions open at pos of a masked text, as written"""
    stack, i, decl = [], 0, 0
    while i < pos:
        ch = m[i]
        if ch in ";}":
            if ch == "}" and stack:
                stack.pop()
            decl = i + 1
        elif ch == "{":
            head = " ".join(m[decl:i].split())
            nm = re.search(r"((?:inline\s+)?namespace\s+[\w:\s]*(?:inline\s+\w+[\w:]*)?)$", head)
            stack.append(nm.group(1).strip() if nm and not re.search(r"=", head) else None)
            decl = i + 1
        i += 1
    return [s for s in stack if s]

def src_path(rel):
    return "src/" + rel[len("sgcl/"):-2] + ".cpp"

def process(W, rel, opts):
    path = os.path.join(W, rel)
    t = open(path).read()
    src = Src(t)
    funcs, vars_, members, member_decls, statics = parse(src, rel, opts)
    m = src.m
    edits = []      # (start, end, replacement) in the header
    hidden = HIDDEN.get(rel, ())
    # a state an earlier run hid (the header declares it, its state header
    # defines it): the header is converted like any other, the state left
    # where it is (a module's headers can be run again)
    hidden = tuple(h for h in hidden if not (
        not re.search(r"\b(struct|class)\s+" + re.escape(h[0]) + r"\b[^;{()]*\{", m)
        and re.search(r"\b(struct|class)\s+" + re.escape(h[0]) + r"\s*;", m)
        and os.path.exists(os.path.join(W, state_header(rel)))))
    hidden_ranges, state_defs = [], []
    for tname, _member in hidden:
        hm = re.search(r"\b(struct|class)\s+" + re.escape(tname) + r"\b[^;{()]*\{", m)
        if not hm:
            sys.exit(f"{rel}: no definition of the hidden {tname}")
        brace = m.index("{", hm.start())
        end = m.index(";", match_close(m, brace, "{", "}")) + 1
        hidden_ranges.append((hm.start(), end))
        edits.append((hm.start(), end, hm.group(1) + " " + tname + ";   // " + state_header(rel) + " (the library's alone)"))
        state_defs.append((namespaces_at(m, hm.start()), t[t.rfind("\n", 0, hm.start()) + 1:end]))
    defs = []       # (nschain, cond, text) for the source
    stats = {"members": 0, "free": 0, "friends": 0, "vars": 0, "kept_hot": 0, "kept_short": 0, "kept_template": 0, "kept_other": 0}
    def keep(f_name, reason, key="kept_other"):
        stats[key] += 1
        if key == "kept_other":
            REPORT.append((rel, "func", f_name, reason))
    moved_ids = set()
    called_ids = set()
    statics_re = re.compile(r"(?<![\w:.>])(" + "|".join(re.escape(s) for s in sorted(statics)) + r")\b") if statics else None
    for f in funcs:
        head = t[f.decl:f.body]
        head_m = m[f.decl:f.body]
        cs = len(head_m) - len(head_m.lstrip())
        hs = " ".join(head_m.split())
        rpo = f.p_open - f.decl
        rpc = f.p_close - f.decl
        nm_guess = re.search(r"((?:operator\s*\S+?)|~?[A-Za-z_]\w*)\s*$", head_m[cs:rpo])
        fname = "::".join(f.chain + [nm_guess.group(1) if nm_guess else "?"])
        if any(a <= f.decl < b for a, b in hidden_ranges):
            continue   # a member of a hidden state: moves with its struct
        marked = MARK in head
        if opts.get("only_marked") and not marked:
            stats["kept_other"] += 1
            continue
        # a body that touches a hidden state moves, hot or short (DESIGN 571
        # point 2: the state's layout is the library's alone)
        touches = any(touches_state(tn, mem, m[f.p_close:f.end]) for tn, mem in hidden)
        if touches and (not f.movable or re.search(r"\b(constexpr|consteval|template)\b", hs)):
            REPORT.append((rel, "func", fname, "EXCEPTION: a template or constexpr function touches the hidden state"))
            stats["kept_template"] += 1
            continue
        if any(w in hs for w in HOT_WORDS) and not touches and not marked:
            stats["kept_hot"] += 1
            continue
        if not f.movable:
            stats["kept_template"] += 1
            continue
        if KEEP.get(rel) and any(re.search(r"\b" + re.escape(w) + r"\s*\(", hs) for w in KEEP[rel]):
            keep(fname, "KEEP list")
            continue
        if f.split_by_directive:
            keep(fname, "a directive inside the declaration")
            continue
        if any((re.search(r"\b" + re.escape(w) + r"\b", hs) if w.isalpha() else (w in hs)) for w in SKIP_WORDS):
            stats["kept_template" if ("template" in hs or "constexpr" in hs or "consteval" in hs or "requires" in hs) else "kept_other"] += 1
            continue
        if "= default" in hs or "= delete" in hs:
            continue
        body_m = m[f.body + 1:f.end - 1]
        body_lines = [l for l in body_m.split("\n") if l.strip()]
        force = touches or marked or any(re.search(r"\b" + w + r"\s*\(", hs) for w in FORCE_MOVE.get(rel, ()))
        if not force and len(body_lines) <= SMALL_BODY_LINES:
            stats["kept_short"] += 1
            continue
        if "__builtin_constant_p" in body_m or "is_constant_evaluated" in body_m or "if consteval" in body_m:
            keep(fname, "constant-evaluation test")
            continue
        prefix_m = head_m[cs:rpo]
        k = prefix_m.find("operator")
        while k != -1 and k > 0 and (prefix_m[k - 1].isalnum() or prefix_m[k - 1] == "_"):
            k = prefix_m.find("operator", k + 1)
        if k != -1:
            name_at = k
        else:
            w = re.search(r"(~?\s*[A-Za-z_]\w*)\s*$", prefix_m)
            if not w:
                keep(fname, "no name found")
                continue
            name_at = w.start()
        name = " ".join(prefix_m[name_at:].split())
        spec_m = prefix_m[:name_at]
        qualified_outside = "::" in name or spec_m.rstrip().endswith("::")
        qual_chain = []
        if qualified_outside:
            qm = re.search(r"((?:[A-Za-z_]\w*\s*::\s*)+)$", spec_m)
            if qm:
                qual = " ".join(qm.group(1).split()).replace(" ", "")
                qual_chain = [q for q in qual.split("::") if q]
                name = qual + name
                spec_m = spec_m[:qm.start()]
            # the in-class declaration says hot: the body stays
            short = name.split("::")[-1]
            decls = member_decls.get(tuple(qual_chain), {}).get(short, [])
            if any(any(w in d for w in HOT_WORDS) for d in decls) and not marked:
                stats["kept_hot"] += 1
                continue
            if any(re.search(r"\bconstexpr\b", d) for d in decls):
                stats["kept_template"] += 1
                continue
        attrs, kws, ret = split_prefix(t[f.decl + cs:f.decl + cs + len(spec_m)])
        is_friend = "friend" in kws
        short = name.split("::")[-1]
        if not force and not any(w in hs for w in NOINLINE_WORDS) and not short.startswith("operator") \
                and is_called(short, (qual_chain if qualified_outside else f.chain) if (f.kind == "class" or qualified_outside) and not is_friend else None):
            stats["kept_called"] = stats.get("kept_called", 0) + 1
            called_ids.add(f.decl)
            REPORT.append((rel, "func", fname, "called from code that stays in a header"))
            continue
        if f.kind == "namespace" and not qualified_outside:
            if "inline" not in kws or "static" in kws:
                keep(fname, "namespace-scope static or not inline")
                continue
        if re.fullmatch(r"(const\s+)?(auto|decltype\s*\(\s*auto\s*\))\s*[&*]*", ret) and "->" not in head_m[rpc:]:
            keep(fname, "deduced return type")
            continue
        if re.search(r"\bexplicit\s*\(", spec_m):
            keep(fname, "explicit(bool)")
            continue
        params = head[rpo + 1:rpc]
        params_m = head_m[rpo + 1:rpc]
        if is_friend and has_defaults(params_m):
            keep(fname, "friend with default arguments")
            continue
        if f.kind == "class" and not is_friend:
            nontype, _ = members.get(tuple(f.chain), (set(), set()))
            clash = False
            for piece in top_split(params_m):
                piece = piece.split("=")[0]
                ids = [x for x in re.findall(r"(?<![\w:])([A-Za-z_]\w*)", piece) if x not in KEYWORDS]
                if len(ids) > 1 and set(ids[:-1]) & nontype:
                    clash = True
            if clash:
                keep(fname, "a parameter's type spelled like a member")
                continue
        if statics_re and statics_re.search(body_m):
            keep(fname, "reads a namespace-scope static of the header: " + statics_re.search(body_m).group(1))
            continue
        if f.init_colon is not None:
            ic = f.init_colon - f.decl
            trailing = head_m[rpc + 1:ic]
            init = head[ic:]
        else:
            ic = None
            trailing = head_m[rpc + 1:]
            init = ""
        trailing_def = " ".join(re.sub(r"\b(override|final)\b", " ", trailing).split())
        params_def = strip_defaults(params, params_m)
        ls0 = t.rfind("\n", 0, f.decl + cs) + 1
        ind_h = len(t[ls0:f.decl + cs]) - len(t[ls0:f.decl + cs].lstrip(" "))
        if init.strip():
            # the init list from its own text, the head's spacing kept
            body = t[f.decl + ic:f.end]
            init = ""
            if "\n" in t[f.decl + rpc:f.decl + ic]:
                body = "\n" + " " * ind_h + body
        else:
            body = t[f.body:f.end]
        sep = "" if body.startswith("\n") else " "
        def_attrs = [a for a in attrs if not a.startswith("[[nodiscard") and not a.startswith("[[deprecated") and not any(w in a for w in HOT_WORDS)]
        attr_txt = (" ".join(def_attrs) + " ") if def_attrs else ""
        init_txt = ((" " + init.strip()) + ("\n" if "\n" in init.strip() or "//" in init else "")) if init.strip() else ""
        tr = (" " + trailing_def) if trailing_def else ""
        if f.kind == "class" and not is_friend:
            q = "::".join(f.chain) + "::" + name
            if ret == "":
                d = f"{attr_txt}{q}({params_def}){tr}{init_txt}{sep}{body}"
            elif "->" in trailing_def:
                d = f"{attr_txt}{ret} {q}({params_def}){tr}{sep}{body}"
            else:
                nontype, types = members.get(tuple(f.chain), (set(), set()))
                ids = set(re.findall(r"(?<![\w:])([A-Za-z_]\w*)", ret))
                if ids & nontype:
                    def qual(mo):
                        w = mo.group(1)
                        if w in types:
                            return "::".join(f.chain) + "::" + w
                        if w in f.chain:
                            return "::".join(f.chain[:f.chain.index(w) + 1])
                        return w
                    lead = re.sub(r"(?<![\w:])([A-Za-z_]\w*)", qual, ret)
                    d = f"{attr_txt}{lead} {q}({params_def}){tr}{sep}{body}"
                elif re.fullmatch(r"(const\s+)?(void|bool|char|int|unsigned|unsigned int|long|short|double|float|size_t|u?int\d+_t|u?intptr_t)(\s*[*&]\s*(const)?)*", ret):
                    # a builtin type means the same outside the class
                    d = f"{attr_txt}{ret} {q}({params_def}){tr} {body}"
                else:
                    d = f"{attr_txt}auto {q}({params_def}){tr} -> {ret} {body}"
            stats["members"] += 1
        elif is_friend:
            d = f"{attr_txt}{ret}{' ' if ret else ''}{name}({params_def}){tr}{sep}{body}"
            stats["friends"] += 1
        elif qualified_outside:
            # an out-of-class member definition at namespace scope
            d = f"{attr_txt}{ret}{' ' if ret else ''}{name}({params_def}){tr}{init_txt}{sep}{body}"
            stats["members"] += 1
        else:
            MOVED_FREE.append((tuple(re.sub(r"^(inline\s+)?namespace\s*", "", o) for o in f.nschain), name))
            d = f"{attr_txt}{ret}{' ' if ret else ''}{name}({params_def}){tr}{init_txt}{sep}{body}"
            stats["free"] += 1
        if qualified_outside:
            # the definition goes; the in-class declaration stays (its
            # `inline`, if any, is dropped in pass 3)
            repl = head[:cs].rstrip(" \t")
            OUT_OF_CLASS.append((rel, tuple(qual_chain), name.split("::")[-1], param_key(params_def)))
        else:
            decl_txt = head[cs:rpo]
            decl_m = head_m[cs:rpo]
            im = re.search(r"\binline\b\s*", decl_m)
            if im:
                decl_txt = decl_txt[:im.start()] + decl_txt[im.end():]
            decl_txt = re.sub(r"\b(SGCL_INLINE_HOT|SGCL_ALWAYS_INLINE)\s*", "", decl_txt)   # a forced move of a hot one: a call now
            decl_txt = decl_txt + head[rpo:(ic if ic is not None else len(head))]
            repl = head[:cs] + with_api(decl_txt.rstrip()) + ";"
        edits.append((f.decl, f.end, repl))
        moved_ids.add(f.decl)
        target = "    " * len(f.nschain)
        defs.append((f.decl, f.nschain, f.cond, reindent(d, ind_h - len(target), target)))
    for f in funcs:
        # the fast paths: what is marked hot, and what stays for being called there
        head_hs = " ".join(m[f.decl:f.body].split())
        if f.decl not in moved_ids and (f.decl in called_ids or any(w in head_hs for w in HOT_WORDS)):
            for pre, c in CALL_RE.findall(m[f.body:f.end]):
                if c in CALL_KEYWORDS:
                    continue
                pre = pre.replace(" ", "")
                if pre in (".", "->"):
                    CALLS.add(("member", c.lstrip("~"), None))
                elif pre:
                    CALLS.add(("qual", c.lstrip("~"), pre[:-2]))
                else:
                    CALLS.add(("bare", c.lstrip("~"), tuple(f.chain)))
    for v in vars_:
        text = t[v.start:v.end]
        tm = m[v.start:v.end]
        eq = None
        dd = 0
        for k2, ch in enumerate(tm):
            if ch in "(<[":
                dd += 1
            elif ch in ")>]":
                dd -= 1
            elif dd == 0 and ch in "={":
                eq = k2
                break
        decl_part = (text[:eq] if eq is not None else text[:-1])
        init = (text[eq:-1].strip() if eq is not None else "")
        dp = re.sub(r"\binline\b", " ", decl_part, count=1)
        dp = re.sub(r"\bstatic\b", " ", dp, count=1)
        is_tls = re.search(r"\bthread_local\b", dp) is not None
        dp = re.sub(r"\bthread_local\b", " ", dp, count=1)
        dp = re.sub(r"\bconstinit\b", " ", dp, count=1)
        fp = re.match(r"^(.*?)\(\s*\*\s*([A-Za-z_]\w*)\s*\)(.*)$", dp, re.S)
        if fp:
            # a pointer to a function: the name inside the declarator
            pre_t, vname, post_t = " ".join(fp.group(1).split()), fp.group(2), " ".join(fp.group(3).split())
            tl = "thread_local " if is_tls else ""
            if v.kind == "class":
                q = "::".join(v.chain) + "::" + vname
                hdr_decl = f"{API} static {tl}constinit {pre_t} (*{vname}){post_t};"
            else:
                q = vname
                hdr_decl = f"{API} extern {tl}constinit {pre_t} (*{vname}){post_t};"
            ls = t.rfind("\n", 0, v.start) + 1
            ind = t[ls:v.start]
            if ind.strip():
                REPORT.append((rel, "var", vname, "not alone on its line"))
                continue
            init_d = (" " + init) if init.startswith("=") else init
            edits.append((ls, v.end, ind + hdr_decl))
            defs.append((v.start, v.nschain, v.cond, "    " * len(v.nschain) + f"constinit {tl}{pre_t} (*{q}){post_t}{init_d};"))
            stats["vars"] += 1
            continue
        lead = ""
        am = re.match(r"^\s*(alignas\s*\((?:[^()]|\([^()]*\))*\))", dp)
        if am:
            lead = am.group(1) + " "
            dp = dp[am.end():]
        dm = re.match(r"^(.*?)\b([A-Za-z_]\w*)((?:\s*\[[^\]]*\])*)((?:\s+SGCL_[A-Z_]+)?)\s*$", dp, re.S)
        if not dm or not dm.group(1).strip():
            REPORT.append((rel, "var", text.strip()[:60], "not parsed"))
            continue
        typ, vname, attr = " ".join(dm.group(1).split()), dm.group(2), (dm.group(4) or "")
        dims = "".join(dm.group(3).split())
        if v.is_const:
            REPORT.append((rel, "var", vname, "const: stays inline"))
            continue
        base_t = typ.replace("std::", "")
        am2 = re.fullmatch(r"atomic<\s*(.*?)\s*>", base_t)
        if am2:
            base_t = am2.group(1)
        if is_tls and base_t not in TRIVIAL_TLS and not re.fullmatch(r".*\*", base_t):
            REPORT.append((rel, "var", vname, "thread_local of a type not known to be trivially destructible: stays inline"))
            continue
        if KEEP.get(rel) and vname in KEEP[rel]:
            REPORT.append((rel, "var", vname, "KEEP list"))
            continue
        ls = t.rfind("\n", 0, v.start) + 1
        ind = t[ls:v.start]
        if ind.strip():
            REPORT.append((rel, "var", vname, "not alone on its line"))
            continue
        tl = "thread_local " if is_tls else ""
        if v.kind == "class":
            hdr = f"{ind}{lead}{API} static {tl}constinit {typ} {vname}{dims}{attr};"
            q = "::".join(v.chain) + "::" + vname
            # the type is read outside the class's scope: its member types qualified
            _, types = members.get(tuple(v.chain), (set(), set()))
            typ = re.sub(r"(?<![\w:])([A-Za-z_]\w*)", lambda mo: "::".join(v.chain) + "::" + mo.group(1) if mo.group(1) in types else mo.group(1), typ)
        else:
            hdr = f"{ind}{lead}{API} extern {tl}constinit {typ} {vname}{dims}{attr};"
            q = vname
        if init.startswith("="):
            init_d = " " + init
        elif init:
            init_d = init
        else:
            init_d = ""
        d = f"{lead}constinit {tl}{typ} {q}{dims}{attr}{init_d};"
        edits.append((ls, v.end, hdr))
        defs.append((v.start, v.nschain, v.cond, "    " * len(v.nschain) + d))
        stats["vars"] += 1
    if not defs and not hidden_ranges:
        return stats, None
    # the layout asserts of a hidden state go with its definition (its
    # layout is the library's alone)
    for tname, _member in hidden:
        for am in re.finditer(r"^[ \t]*static_assert\((?:sizeof|alignof|offsetof)\([^;\n]*?\b" + re.escape(tname) + r"\b[^;\n]*;[ \t]*\n", t, re.M):
            edits.append((am.start(), am.end(), ""))
    edits.sort()
    out = t
    for a, b, r in reversed(edits):
        out = out[:a] + r + out[b:]
    spans, delta = [], 0
    for a, b, r in edits:
        spans.append((a + delta, a + delta + len(r)))
        delta += len(r) - (b - a)
    out = tidy(out, spans)
    sp = src_path(rel)
    full = os.path.join(W, sp)
    if os.path.exists(full):
        cpp = open(full).read().rstrip("\n") + "\n\n"
        # an existing source includes the state header after its header
        if hidden:
            inc = '#include <' + state_header(rel) + '>\n'
            own = '#include <' + rel + '>\n'
            if inc not in cpp and own in cpp:
                cpp = cpp.replace(own, own + inc, 1)
    else:
        cpp = LICENSE
        cpp += "// The bodies of " + rel + " (DESIGN 570: the compiled library; tools/move_bodies.py)\n"
        if rel in PARENT:
            cpp += '#include <' + PARENT[rel] + '>   // ' + os.path.basename(rel) + " compiles after it\n"
        cpp += '#include <' + rel + '>\n'
        for e in tuple(EXTRA_INCLUDES.get(rel, ())) + ((state_header(rel),) if hidden else ()):
            cpp += '#include <' + e + '>\n'
        cpp += "\n"
    cur = []
    defs.sort(key=lambda x: x[0])
    open_cond = None
    def close_cond():
        nonlocal cpp, open_cond
        if open_cond:
            cpp = cpp.rstrip("\n") + "\n#endif\n\n"
        open_cond = None
    for _, ns, cond, d in defs:
        if ns != cur:
            close_cond()
            common = 0
            while common < len(cur) and common < len(ns) and cur[common] == ns[common]:
                common += 1
            for k in range(len(cur) - 1, common - 1, -1):
                cpp = cpp.rstrip("\n") + "\n" + "    " * k + "}\n"
            if len(cur) - common:
                cpp += "\n"
            for k, o in enumerate(ns[common:]):
                cpp += "    " * (common + k) + o + " {\n"
            cur = ns
        cond_txt = " && ".join("(" + c + ")" if len(cond) > 1 else c for c in cond) if cond else None
        if cond_txt != open_cond:
            close_cond()
            if cond_txt:
                cpp += "#if " + cond_txt + "\n"
            open_cond = cond_txt
        cpp += d + "\n\n"
    close_cond()
    cpp = cpp.rstrip("\n") + "\n"
    for k in range(len(cur) - 1, -1, -1):
        cpp += "    " * k + "}\n"
    out = add_api_include(rel, out)
    if state_defs and not opts.get("dry"):
        sh = os.path.join(W, state_header(rel))
        os.makedirs(os.path.dirname(sh), exist_ok=True)
        old = open(sh).read() if os.path.exists(sh) else None
        st = LICENSE + "#pragma once\n\n"
        st += "// The library's own (src/, never installed): the state of the types of\n// " + rel + ", which the programs see declared only (DESIGN 571\n// point 2; tools/move_bodies.py, HIDDEN)\n"
        st += '#include <' + rel + '>\n\n'
        for ns, text in state_defs:
            for k, o in enumerate(ns):
                st += "    " * k + o + " {\n"
            st += text.rstrip() + "\n"
            for k in range(len(ns) - 1, -1, -1):
                st += "    " * k + "}\n"
        if old is not None:
            # a state header written by hand already (an engine of the
            # library's): the definitions go after its last include
            own = '#include <' + rel + '>\n\n'
            body = st[st.index(own) + len(own):]
            last = max(old.rfind("\n#include ", 0, old.find("\nnamespace ")), 0)
            cut = old.index("\n", last + 1) + 1
            st = old[:cut] + "\n" + body + old[cut:]
        open(sh, "w").write(st)
    if not opts.get("dry"):
        open(path, "w").write(out)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        open(full, "w").write(cpp)
    return stats, sp

OUT_OF_CLASS = []
MEMBER_POS = {}   # class chain -> member name -> offsets of its declarations (the last parse)

if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    W = args[0]
    lst = args[1:]
    if "--list" in sys.argv:
        lst += [l.strip() for l in open(sys.argv[sys.argv.index("--list") + 1]) if l.strip()]
        lst = [x for x in lst if x != sys.argv[sys.argv.index("--list") + 1]]
    opts = {"dry": "--dry" in sys.argv, "only_marked": "--only-marked" in sys.argv}
    if "--namespace-only" in sys.argv:
        for rel in lst:
            versioned_namespace(W, rel, opts)
        sys.exit(0)
    # the names called from what stays in the headers, over every header of
    # the library, until no more stay
    # the headers of the modules converted (the fast paths of a module call
    # its own functions; a call from another module's fast path is found by
    # the A/B of that module)
    roots = sorted(set("/".join(r.split("/")[:2]) for r in lst))
    scan = sorted(os.path.relpath(os.path.join(d, f), W) for r in roots for d, _, fs in os.walk(os.path.join(W, r)) for f in fs if f.endswith(".h"))
    rounds = 0
    while True:
        CALLS.clear()
        for rel in scan:
            try:
                process(W, rel, {"dry": True})
            except Exception:
                pass
        rounds += 1
        if CALLS <= KEEP_CALLED:
            break
        KEEP_CALLED |= CALLS
    print("keep-called fixpoint:", rounds, "rounds,", len(KEEP_CALLED), "names")
    MOVED_FREE.clear(); DECLS.clear(); REPORT.clear(); OUT_OF_CLASS.clear()
    total = {}
    produced = []
    for rel in lst:
        try:
            st, sp = process(W, rel, opts)
        except Exception as e:
            print("FAIL", rel, repr(e))
            continue
        for k, v in st.items():
            total[k] = total.get(k, 0) + v
        if sp:
            produced.append(sp)
            print(f"{rel}: " + " ".join(f"{k} {v}" for k, v in st.items() if v))
    # pass 2: every other namespace-scope declaration of a moved free
    # function: without `inline` (an inline declaration would make the
    # definition inline), with SGCL_API (the first declaration sets the
    # visibility)
    moved = set("::".join(ns + (name,)).replace(" ", "") for ns, name in MOVED_FREE)
    redecl = 0
    for rel in lst:
        path = os.path.join(W, rel)
        t = open(path).read()
        DECLS.clear()
        src = Src(t)
        parse(src, rel, {})
        edits = []
        for a, b, ns, name in DECLS:
            if "::".join(ns + (name,)).replace(" ", "") in moved:
                a2 = a + (len(src.m[a:b]) - len(src.m[a:b].lstrip()))
                text = t[a2:b]
                im = re.search(r"\binline\b\s*", src.m[a2:b])
                if im:
                    text = text[:im.start()] + text[im.end():]
                edits.append((a2, b, with_api(text)))
        if edits and not opts.get("dry"):
            for a, b, r in sorted(edits, reverse=True):
                t = t[:a] + r + t[b:]
            open(path, "w").write(add_api_include(rel, t))
            redecl += len(edits)
            print("redeclarations", rel, len(edits))
    # pass 3: the in-class declaration of a moved out-of-class definition:
    # without `inline`, with SGCL_API; the overload of the definition alone
    # (its parameters), not another of the name whose body stays, nor a
    # member template; the class may be another header's of the module (an
    # out-of-class definition in download.h of a member of client.h's class)
    by_rel = {}
    for rel, chain, name, params in OUT_OF_CLASS:
        by_rel.setdefault(rel, set()).add((chain, name, params))
    for rel0, wanted0 in list(by_rel.items()):
        module = os.path.join(W, *rel0.split("/")[:2])
        others = sorted(os.path.relpath(os.path.join(d, f), W) for d, _, fs in os.walk(module) for f in fs if f.endswith(".h"))
        for chain, name, params in wanted0:
            for rel in [rel0] + [o for o in others if o != rel0]:
                t = open(os.path.join(W, rel)).read()
                if chain and not re.search(r"\b(class|struct)\s+(\[\[[^\]]*\]\]\s*)?" + re.escape(chain[-1]) + r"\b[^;]*\{", t):
                    continue
                if rel != rel0:   # every header of the module with a class of that name: the member and its parameters decide
                    by_rel.setdefault(rel, set()).add((chain, name, params))
    for rel, wanted in by_rel.items():
        path = os.path.join(W, rel)
        t = open(path).read()
        src = Src(t)
        parse(src, rel, {})
        edits = []
        for chain, name, params in wanted:
            for a in MEMBER_POS.get(chain, {}).get(name, []):
                a2 = a + (len(src.m[a:]) - len(src.m[a:].lstrip()))
                e = src.m.index(";", a2)
                text = t[a2:e]
                # a member template of the same name is another function:
                # it stays as it is (SGCL_API before template<> is no
                # declaration)
                if re.match(r"template\s*<", src.m[a2:e]):
                    continue
                po = src.m.find("(", a2, e)
                pc, depth = -1, 0
                for k in range(po, e if po != -1 else po):
                    depth += src.m[k] == "("
                    depth -= src.m[k] == ")"
                    if depth == 0:
                        pc = k
                        break
                if po == -1 or pc == -1 or param_key(t[po + 1:pc]) != params:
                    continue
                im = re.search(r"\binline\b\s*", src.m[a2:e])
                if im:
                    text = text[:im.start()] + text[im.end():]
                edits.append((a2, e, with_api(text)))
        if edits and not opts.get("dry"):
            for a, e, r in sorted(set(edits), reverse=True):
                t = t[:a] + r + t[e:]
            open(path, "w").write(add_api_include(rel, t))
        print("in-class declarations", rel, len(edits))
    for rel in lst:
        versioned_namespace(W, rel, opts)
    for sp in produced:
        versioned_namespace(W, sp, opts)
    if opts.get("only_marked") and not opts.get("dry"):
        # the marks out of the headers and of the sources the definitions went to
        for d, _, fs in [x for r in ("sgcl", "src") for x in os.walk(os.path.join(W, r))]:
            for f in fs:
                p = os.path.join(d, f)
                if f.endswith((".h", ".cpp")):
                    t = open(p).read()
                    if MARK in t:
                        open(p, "w").write(t.replace(MARK + " ", "").replace(MARK, ""))
    print("TOTAL", total, "sources:", len(produced), "redeclarations:", redecl)
    for r in REPORT:
        print("KEPT", *r, sep="\t")
