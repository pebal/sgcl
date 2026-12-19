#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The arithmetic of sizes of a class's header as obligations z3 decides for
every capacity N and every size (DESIGN 1297 point 3, 1298 part 4): made from
the compiler's syntax tree of the header, never from its text by a pattern,
over 64-bit words (size_t), for every value at once, not to a bound.

    python3 -I tools/proof_sizes.py <facts> [--root DIR] [--front DIR] [--z3 PATH|none] [--smt FILE]
                                    [--cxx CXX] [--cxx-flags FLAGS] [--mem-mb M] [--cap S]

Sites, in every function body of the header the facts' `filter` names (an ast-dump-filter each), and of each
source file a `source` line names (the definitions apart from the class, its unnamed namespace's functions by
their names; DESIGN 1337):
  - every + and - of sizes: the sum does not wrap, the difference does not wrap;
  - a count times sizeof(T): the count lies within the slots (lemma M: x <= N and an object of N Ts exists, so
    x * sizeof(T) does not wrap; the product itself is never given to z3, which keeps every query linear);
  - a pointer step from the slots (data() + k, begin() + k, p + k, p of a pointer type): k within the region and one
    past; pos + k, pos a pointer the facts index: pos at most the size and k at most what is left past it;
  - a built-in index (data()[i], p[i], a[i]): i within the region; a signed index of at most 32 bits (trs) into an
    array a variable's declaration gives its extent: from 0 to below it, the path's signed comparisons its facts
    (DESIGN 1574); a member of this read in it only in a const member function whose body writes nothing but its
    own locals held by value (body_writes), what a function the body calls does inside its own body being the one
    write the tool does not see;
  - a call the facts name as a region (fill_bytes(data() + k, 0, m * sizeof(T)), fill_n(p, m, v)): [k, k + m)
    within the region;
    the region (region_of): the slots, N, for data() and begin() of this object or of another of the class at the
    same N; an array's first declared extent (`T m[2][3]`: 2), an array's of a reference by what its initializer
    addresses; a `bound` line's count for a pointer nothing writes or a member of a dependent base; a local
    pointer's, read where its initialiser ran; anything else untranslated, a pointer to an array (`T (*q)[3]`)
    among them (DESIGN 1337, fix round 7: every index and region was checked against N; fix round 8: the last
    extent was read);
  - the size stored (this->_size = x): x <= N, which its type holds (InplaceSize);
  - a call through this object of a function whose precondition the facts state, or whose body begins with
    asserts: the precondition of that call, its arguments read before the call; the same call through another
    object is left untranslated, an `argued` line's to carry (DESIGN 1298, fix round 1);
  - a loop's counted variable: its step does not wrap; a loop with an `invariant` line: the invariant at the
    entry and again after each step;
  - the end of a function the facts describe (each return and the end of its body): the size effect, the
    postcondition and the result they state for it, so that what a call of it may assume is proved on its body;
  - an index into another object by its operator[] (o[i]: a string_view, a span, a vector named by a variable, a
    container of the standard's or the library's, or this class): i below o.size(), the size as o.size() reads it
    (a local vector made with a count, vector<X> v(n), starts at n); an index into an object of another form or
    another class (a map's, a program's) is left untranslated;
  - an explicit conversion (T(x), static_cast, a C cast) to an integer type of fewer than 64 bits, or to a signed
    one of 64 (int8_t to int64_t, int, unsigned, short, long long): the value fits; one from a type whose every value
    the target holds (int32_t(int), int64_t(unsigned), a bool) is none; a conversion of a value the
    tool does not translate (a signed one, a call's) is left untranslated; the target read as the compiler
    resolves it (an alias of a narrower type is a site), the sizes' own types (size_t, ptrdiff_t, the class's
    aliases of them) are no site.
The facts a query may use, each from where it stands: the invariant s <= N; the conditions of the enclosing if
(its negation in the else, and after an if whose branch ends in a throw, a return or a call the facts name
noreturn), of for and while, of the left side of && and ?:; the conditions of the asserts above the site (the
member's precondition, as its page states it); const locals declared before (their initialiser); a counted loop
variable's bound from its start; the facts file's lines; at a join of two paths the size of the one or the other.
size() after a call that changes the vector is a new value, at most N, plus what the call's size effect states,
and so it is after any code that runs where *this was given away or a lambda that changes the size was made; a
handler of a try starts at any size and, unless it ends in a throw, joins the path after the try; where every
handler ends, what the try block learned holds after it, else none of it. Another object's size() (o.size()) is one
value from its read to the next place it may change (DESIGN 1337, fix round 6): every use of the object's name the
tool does not know to read it alone (an argument of a call, its own member calls other than the read-only ones, an
assignment to it, a reference or a pointer bound to it, its address, any use in a lambda's body), and any change of
this object's (it may be the same object, unless it is a local or a parameter by value); an object that is not the
function's own (a reference's, a pointer's, a member's, a global's) or that such a use let escape changes at any code
that runs (a call, an operator of a class, a constructor, new, delete, co_await, the end of braces holding an object
of a class). Uses read alone: a read-only member call (size, data, find...) of a container of the standard's or the
library's, an index into one, a copy into one, a range-for's range, a comparison, a lambda's capture (its body judged
on its own). In an expression that may change a size, each read there is a new value; in a loop's condition, body and
increment, which run again after a pass, what any part may change is read anew. At most N for an object of the class
at this N (the first filter name, N its second template argument), unbounded for any other; kept from read to read
only for such a container or the class, a program's class's size() read anew at each read (fix round 8). Each declaration of the function is its own variable: a shadowing
or a sibling scope's of the same name never shares a value. A variable the body writes after its declaration (++, --,
=, a compound assignment), or that an escaping use reaches (a reference bound to it, its address, an argument by
reference), is not translated, its facts being stale after the write, but one written only by the
increment of a for loop that does not declare it, which is a fresh value in that loop and after it, and but one
written only by plain `=` outside every loop, which takes each value it is given (its own variable from that
write on, the two paths' values joined after an if; DESIGN 1337). What a branch of an if learned (the conditions
of the checks it passed) stays after the join as an implication of the branch's condition, a fresh flag where the
condition does not translate, in the braces that hold the if and nowhere else (DESIGN 1337, fix round 3); so do
a call's size effect and what a loop with an invariant leaves at its exit (fix round 4), while what only defines a
fresh name (a new size's bound, a join) holds throughout. A check that throws or returns (`if (c) throw ...;`, a
source's way of stating a precondition) gives not-c after it in every build, as an assert gives c only where
assertions are on; it is no obligation at the member's callers (a broken one throws, it is not undefined). The
std's own: o.find(x) and o.rfind(x) of a text (std's or sgcl's string, string_view, string_slice) give npos or a
position below o.size() for a character, at most o.size() for a text (empty, it is found at the end); std::X::npos
of such a text type is the largest size_t, o.empty() is o.size() == 0; a constant of a source's unnamed namespace
of a size type, named bare, is its initialiser's value, unless another declaration of the unit has its name.
What the tool assumes of a type's text (fix round 8): it reads a type as the compiler resolves it (the dump's
desugared type, an alias seen through); a type of the standard or the library only with its namespace, `std::` or
`sgcl::` (`app::span` is the program's class, an unqualified name in a template's dependent type is none of the
library's); the class at this N by its name and arguments; the 64-bit words of LP64 (unsigned long is size_t). The
calls the facts name (noreturn, size-effect, pre, result, keeps, mutating) are matched by their names, which is
the facts' own premise: the dump names no declaration a call reaches. A `pre` line
of a public member is its caller's precondition, assumed at its entry; an assert's condition holds after it (an
assertion build stops there otherwise).

The facts file, one per line (# comments); every fact ends in `-> <label>`, the step of the proof file that
carries it (tools/proof_check.py checks the label stands there):
  header <path>                  the header, from the root
  filter <name>...               the declarations whose bodies are read
  noreturn <name>...             calls that never return
  mutating <regex>               calls that change the size, with no size effect stated
  size-effect <call> <smt>       the size a call leaves: {s} before, {s1} after, {0} {1}... its arguments
  post <call> <smt>              what a call checked, true after it returns ({s} the size before the call)
  result <call> <smt>            its result {r}: a line that defines {r} alone (for every size and arguments some
                                 result meets it), else S7 and the line is not used
  keeps <call>...                calls that change no object's size but through the arguments they are given
  invariant <function> <smt>     the invariant of its loop: {size} the size in the loop, {s0} at its entry
  pre <function>[#<arity>] <smt> a precondition over s, N and its parameters
  bound <[function.]name> <smt>  the count of elements a pointer or a member named so addresses (the slots: N),
                                 for a pointer while nothing writes it
  region <call> <ptr arg> <count arg> bytes|elements
  argued <function>: <text> -> <label>   a site the tool does not translate or decide, carried by the proof
                                 file's step <label>; <text> is matched with all its whitespace removed, so one
                                 line carries a site written over several (DESIGN 1574)
  source <path>...               a source file whose bodies are read too (DESIGN 1337)
  assume <function> <smt>        a fact assumed throughout the function, over its parameters and const locals by
                                 their names and another object's size as {size:<o>}, and of each value a variable
                                 it names is given; carried, as an argued line is, by a premise or an argued step
  assume <function> each <n> <smt>   the same over a local the function declares n times: one fact per
                                 declaration, refused where it declares another number of it (DESIGN 1574)
z3 runs once over all, under a cap of --mem-mb of resident memory (4096) and --cap seconds (600), each query
under 60 s; killed past a cap, which is a result: "does not fit". Each query is asked twice: first the facts alone,
which must have a model (else the obligation would hold of nothing), then the obligation's negation, which must
not. Findings: S1 a counterexample (or an undecided query); S2 a site neither translated nor argued; S3 an argued
line that names no site the tool leaves untranslated (an argued line never takes a site z3 decides); S4 a run that
did not fit; S5 facts with no model; S6 a call of a function of the
header that changes the size (it stores it or calls one that does), with no size effect and not in `mutating`; S7 a
result line that constrains more than its result; S8 an assume fact false of the value a declaration or an
assignment gives (the path's context with it has no model). Exit 0: all hold; 1: a finding; 2: a
facts file or a header it cannot read; 77: no z3 on the machine (said plainly, nothing decided).
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import proof_ast  # noqa: E402

CAST = ("ImplicitCastExpr", "ParenExpr", "CXXFunctionalCastExpr", "CXXStaticCastExpr", "ExprWithCleanups",
        "MaterializeTemporaryExpr", "CStyleCastExpr", "CXXUnresolvedConstructExpr")
BITS = 64
QUERY_CAP = 60  # seconds a single query may take before z3 answers unknown


def parse_facts(path):
    F = {"header": None, "sources": [], "filter": [], "assume": {}, "pre": {}, "post": {}, "size": {}, "result": {}, "mutating": None,
         "region": {}, "bound": {}, "argued": {}, "noreturn": set(), "labels": [], "invariant": {}, "keeps": set()}
    for no, raw in enumerate(proof_ast.read(path).splitlines(), 1):
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        w = s.split(None, 1)
        if w[0] in ("pre", "post", "size-effect", "result", "bound", "noreturn", "mutating", "invariant", "assume", "keeps"):
            m = re.match(r"^(.*?)\s+->\s+(\S+)$", s)
            if not m:
                raise proof_ast.Refused("%s:%d: a fact without the step that carries it (`... -> <label>`)" % (path, no))
            s = m.group(1)
            F["labels"].append((m.group(2), no))
            w = s.split(None, 1)
        rest = w[1] if len(w) > 1 else ""
        if w[0] == "header":
            F["header"] = rest
        elif w[0] == "source":
            F["sources"] += rest.split()
        elif w[0] == "filter":
            F["filter"] = rest.split()
        elif w[0] in ("pre", "post", "size-effect", "result", "bound"):
            name, _, smt = rest.partition(" ")
            key = {"size-effect": "size"}.get(w[0], w[0])
            if w[0] == "pre":
                F["pre"].setdefault(name, []).append(smt.strip())
            else:
                F[key][name] = smt.strip()
        elif w[0] == "noreturn":
            F["noreturn"] |= set(rest.split())
        elif w[0] == "keeps":
            F["keeps"] |= set(rest.split())
        elif w[0] == "assume":
            name, _, smt = rest.partition(" ")
            F["assume"].setdefault(name, []).append(smt.strip())
        elif w[0] == "mutating":
            F["mutating"] = re.compile(rest)
        elif w[0] == "region":
            p = rest.split()
            F["region"][p[0]] = (int(p[1]), int(p[2]), p[3] if len(p) > 3 else "bytes")
        elif w[0] == "invariant":
            name, _, smt = rest.partition(" ")
            F["invariant"][name] = smt.strip()
        elif w[0] == "argued":
            m = re.match(r"^(\S+):\s*(.*?)\s*->\s*(\S+)$", rest)
            if not m:
                raise proof_ast.Refused("%s:%d: an argued line is `argued <function>: <text> -> <label>`" % (path, no))
            F["argued"][(m.group(1), "".join(m.group(2).split()))] = [m.group(3), False, m.group(2)]
        else:
            raise proof_ast.Refused("%s:%d: a line it cannot read: `%s`" % (path, no, s))
    if not F["header"] or not F["filter"]:
        raise proof_ast.Refused("%s: no header or filter line" % path)
    return F


def text(src, n):
    r = proof_ast.node_range(n, args=True)
    return src[r[0]:r[1]] if r else None


class Untranslatable(Exception):
    pass


# a size: the type the compiler resolves (qual(), through every alias) is `unsigned long`, size_t on the 64-bit
# targets the tool reads (DESIGN 1337, fix round 8: the spelling `size_type`, `size_t` was read, so a local or a
# class's `using size_type = int` was a 64-bit unsigned word)
SIZE_TYPE = re.compile(r"^(const )?unsigned long( &)?$")
ZERO = "(_ bv0 %d)" % BITS
MAX = "(bvnot %s)" % ZERO


def args_of(n):
    """a call's arguments, past the callee"""
    inner = [x for x in n.get("inner", []) if isinstance(x, dict) and x]
    return [a for a in inner[1:] if a.get("kind") != "CXXDefaultArgExpr"]


def callee(src, n):
    """(owner, name) of a call: owner None for this or a free function"""
    t = (text(src, n) or "").replace(" ", "")
    m = re.match(r"^(?:this->)?(?:(\w+)\.)?(?:\w+::)*(\w+)(?:<[^()]*>)?\(", t)
    return (m.group(1), m.group(2)) if m else (None, None)


def object_type(n):
    """the type of an object as the compiler resolves it: a name's, or the object a member call is made on (`o` of
    `o.f()`; through `->` a pointer, which no class's type matches); "" for any other"""
    if isinstance(n, dict) and n.get("kind") == "DeclRefExpr":
        return qual(n)
    c = _callee_node(n) if isinstance(n, dict) and n.get("kind") in CALLS else None
    if c is not None and c.get("kind") in MEMBER:
        b = _member_base(c)
        if b is not None:
            return qual(b)
    return ""


def written_names(body):
    """(written, loop_vars): the names a body writes after their declaration (the operand of ++ and --, the left side
    of = and of a compound assignment) outside the increment of a for loop, and those written only in increments of
    for loops whose init does not declare them. A for loop's increment of a variable its own init declares is the
    loop's counted variable and counts in neither"""
    elsewhere, in_inc, stack = set(), set(), [(body, False)]
    while stack:
        x, inc_part = stack.pop()
        if not isinstance(x, dict):
            continue
        k = x.get("kind")
        inner = [y for y in x.get("inner", []) if isinstance(y, dict) and y]
        target = None
        if k == "UnaryOperator" and x.get("opcode") in ("++", "--") and inner:
            target = inner[0]
        elif (k == "CompoundAssignOperator" or (k == "BinaryOperator" and x.get("opcode") == "=")) and inner:
            target = inner[0]
        if target is not None:
            t = strip(target)
            if t.get("kind") == "DeclRefExpr" and t.get("referencedDecl", {}).get("name"):
                (in_inc if inc_part else elsewhere).add(t["referencedDecl"]["name"])
        if k == "ForStmt":
            for j, y in enumerate(x.get("inner", [])):
                if j == 3 and isinstance(y, dict) and y:
                    own = loop_declared(x)
                    w, lv = written_names(y)
                    in_inc.update((w | lv) - own)
                else:
                    stack.append((y, inc_part))
            continue
        stack.extend((y, inc_part) for y in inner)
    return elsewhere, in_inc - elsewhere


def loop_declared(n):
    """the names a for loop's init declares"""
    raw = n.get("inner", [])
    init = raw[0] if raw and isinstance(raw[0], dict) else None
    if init and init.get("kind") == "DeclStmt":
        return {d.get("name") for d in init.get("inner", []) if d.get("name")}
    return set()


def inc_written(n):
    """the names a for loop's increment writes"""
    raw = n.get("inner", [])
    inc = raw[3] if len(raw) > 3 and isinstance(raw[3], dict) and raw[3] else None
    if inc is None:
        return set()
    w, lv = written_names(inc)
    return w | lv


def strip(n):
    while n.get("kind") in CAST and len([x for x in n.get("inner", []) if isinstance(x, dict)]) == 1:
        n = [x for x in n["inner"] if isinstance(x, dict)][0]
    return n


# What a const member function's body can write, read from the dump (DESIGN 1574, fix round 3). The rounds before
# looked for the ways a body could write its own object and each list missed some (a write through another name, a
# `note* const`, a global of the class; a template's pattern, a class holding the class by value): the reading is now
# turned round, so that a member of this is one value only where the body is shown to write nothing but its own
# locals held by value, whatever the class of what it would write.

# what clang prints of an entity without a name: a lambda's closure, an unnamed namespace, class or union
TYPE_NOISE = re.compile(r"\((?:lambda|anonymous|unnamed)\b[^()]*\)")
TYPE_TOKEN = re.compile(r"::|&&|[A-Za-z_]\w*|\d+|\S")
# the builtin types' words, as the dump and the layouts print them
BUILTIN_WORDS = {"void", "bool", "_Bool", "char", "wchar_t", "char8_t", "char16_t", "char32_t", "short", "int", "long",
                 "signed", "unsigned", "float", "double", "__int128", "_Float16", "__fp16", "__bf16", "_Complex"}
# what may stand between a pointer's `*` and its own `const` without changing what it points to
DECL_QUALS = {"volatile", "restrict", "__restrict", "_Nonnull", "_Nullable", "_Null_unspecified", "__unaligned"}
TAG_WORDS = {"struct", "class", "union", "enum"}
# the nodes of a template's pattern, a generic lambda or an abbreviated template: what they write depends on the
# arguments of each instantiation, which the pattern does not show
DEPENDENT_KINDS = {"CXXDependentScopeMemberExpr", "DependentScopeDeclRefExpr", "UnresolvedLookupExpr",
                   "UnresolvedMemberExpr", "CXXUnresolvedConstructExpr", "CXXFoldExpr", "PackExpansionExpr",
                   "SizeOfPackExpr", "ParenListExpr", "DependentCoawaitExpr", "RecoveryExpr", "TemplateTypeParmDecl",
                   "NonTypeTemplateParmDecl", "TemplateTemplateParmDecl", "FunctionTemplateDecl", "ClassTemplateDecl",
                   "ClassTemplatePartialSpecializationDecl", "VarTemplateDecl", "VarTemplatePartialSpecializationDecl",
                   "TypeAliasTemplateDecl"}
# a suspension, after which other code runs before the body goes on; inline assembly, which may write any memory
SUSPENDS = {"CoawaitExpr", "CoyieldExpr", "CoroutineBodyStmt"}
ASM = {"GCCAsmStmt", "MSAsmStmt"}
FUNC_REFS = ("FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl", "CXXDestructorDecl", "CXXConversionDecl",
             "FunctionTemplateDecl", "CXXDeductionGuideDecl")


# a name's qualifier as clang prints it (`ns::`, `::ns::`, `a::b::`), and a template-id printed with none
QUALIFIER = re.compile(r"(?<![\w:?])(?:::)?(?:[A-Za-z_]\w*::)+")
UNQUALIFIED_ID = re.compile(r"(?<![\w:?])([A-Za-z_]\w*)(?=\s*<)")
# the names of the run's using-declarations (`using other::tiny;`, the UsingDecl's name), set by dumped(): such a
# declaration makes another namespace's class template the unqualified name, so same_class() takes no unqualified
# spelling of a class of that name for the class
USING_NAMES = set()


def resolved(t, depth=0):
    """a type's spelling as the compiler resolves it, its desugaredQualType where it has one, never a spelling that
    lost a namespace (package 1663). A desugared spelling may drop a namespace the name has: clang up to 21, Apple
    clang 21 among them, wraps a qualified name in an elaborated type whose desugared spelling drops the qualifier in
    a template's pattern (`const other::tiny<T, N>` desugars to `const tiny<T, N>`), and every clang prints a name
    seen through an alias as written where the alias was declared (an alias template `other::tiny_al<T, N>` desugars
    to `tiny<T, N>` under clang 23 too). Read so, another namespace's class of the name was taken for the class.
    Where the desugaring only removed qualifiers, the written spelling (qualType) is kept. Where the desugared
    spelling holds a template-id with no qualifier, under every compiler: a name seen through an alias whose
    declaration the same dump holds (dumped() attaches it to the type as `_alias`) is read from that declaration,
    printed as written, in place of its name (`const oth` reads `const other::tiny<T, N>`, `const self` of `using
    self = tiny;` reads `const tiny<T, N>`, the injected class name); otherwise (an alias template, an alias outside
    the dump) its namespace is not known and the template-id gets the qualifier `?::`, which neither the class nor a
    type of the standard's or the library's matches: weaker, never a wrong proof"""
    q = t.get("qualType", "")
    d = t.get("desugaredQualType")
    if not d or d == q:
        return q
    if QUALIFIER.sub("", q) == QUALIFIER.sub("", d) and len(q) > len(d):
        return q
    if not UNQUALIFIED_ID.search(d):
        return d
    a = t.get("_alias")
    if isinstance(a, dict) and depth < 8 and a.get("name"):
        # the alias's own declaration as written (`using oth = other::tiny<T, N>`), put in place of its name
        name = re.compile(r"(?<![\w:])%s(?!\w)" % re.escape(a["name"]))
        at = a.get("type", {}) if isinstance(a.get("type"), dict) else {}
        if len(name.findall(q)) == 1:
            w = resolved(at, depth + 1)
            if "?::" not in w:
                return name.sub(lambda _: w, q)
    return UNQUALIFIED_ID.sub(r"?::\1", d)


def type_of(n):
    t = n.get("type", {}) if isinstance(n.get("type"), dict) else {}
    return resolved(t)


def type_tokens(t):
    """the tokens of a type as clang prints it, an entity without a name one token"""
    t = re.sub(r"__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)", " ", t)
    return TYPE_TOKEN.findall(TYPE_NOISE.sub(" __unnamed__ ", t))


def _close(toks, i):
    """the index of the bracket that closes the one at toks[i] (`(` or `<`)"""
    a = toks[i]
    b = ")" if a == "(" else ">"
    depth = 0
    for j in range(i, len(toks)):
        if toks[j] == a:
            depth += 1
        elif toks[j] == b:
            depth -= 1
            if depth == 0:
                return j
    return len(toks) - 1


def _open(toks, j):
    """the index of the bracket that opens the one closing at toks[j] (`)` or `>`)"""
    b = toks[j]
    a = "(" if b == ")" else "<"
    depth = 0
    for i in range(j, -1, -1):
        if toks[i] == b:
            depth += 1
        elif toks[i] == a:
            depth -= 1
            if depth == 0:
                return i
    return 0


def _const_left(toks, i):
    """whether what the declarator operator at toks[i] (a `*`, a `&`, or the `(` of a group holding one) points to is
    printed const: `const` right before it (`T *const *`), or among the specifiers on its left (`const T *`); a
    template's arguments, `_Atomic(...)`'s and `decltype(...)`'s are one unit, whose own `const` is not this one"""
    j = i - 1
    while j >= 0 and toks[j] in DECL_QUALS:
        j -= 1
    while j >= 0:
        x = toks[j]
        if x in (">", ")"):
            j = _open(toks, j) - 1
            continue
        if x in ("*", "&", "&&", "(", ",", "<"):
            return False
        if x == "const":
            return True
        j -= 1
    return False


def _declarator_group(toks, i, j):
    """whether toks[i:j + 1], a parenthesised group, is a declarator (`(*)`, `(&)`, `(*const)`, `(C::*)`) rather than a
    parameter list"""
    inner = toks[i + 1:j]
    return bool(inner) and (inner[0] in ("*", "&", "&&")
                            or any(inner[k] == "*" and inner[k - 1] == "::" for k in range(1, len(inner))))


def _function_type(toks):
    """whether the type is a function, or a pointer or a reference to one, at its own level (outside a template's
    arguments): a parameter list after a type, or after a declarator group (`void (*)(int)`)"""
    depth, i = 0, 0
    while i < len(toks):
        x = toks[i]
        if x == "<":
            depth += 1
        elif x == ">":
            depth -= 1
        elif x == "(":
            j = _close(toks, i)
            prev = toks[i - 1] if i else ""
            if depth == 0 and prev not in ("_Atomic", "decltype", "__typeof__", "__typeof", "typeof"):
                if _declarator_group(toks, i, j):
                    if j + 1 < len(toks) and toks[j + 1] == "(":
                        return True
                elif prev in (")", ">", "*", "&", "&&") or re.match(r"\w", prev or " "):
                    return True
            i = j
        i += 1
    return False


def writable(t):
    """whether a type as clang prints it holds a pointer or a reference, at any level it prints, whose object is not
    printed const: `note *`, `const note *const *`'s none, `note *const *`'s inner one, `int (&)[4]`, `_Atomic(void *)`,
    a template's argument `std::pair<note *, int>`. A function, a pointer to one and a pointer to a member are none
    (they name no object); a level an alias hides behind a printed `const` (`const P *`, P a `note *`) is an object
    printed const"""
    toks = type_tokens(t)
    if not toks or toks[0].startswith("<") or _function_type(toks):
        return False
    i = 0
    while i < len(toks):
        x = toks[i]
        if x == "(":
            j = _close(toks, i)
            prev = toks[i - 1] if i else ""
            if prev == "_Atomic":
                i += 1
                continue
            if _declarator_group(toks, i, j):
                nxt = toks[j + 1] if j + 1 < len(toks) else ""
                if nxt == "(" or "::" in toks[i + 1:j]:
                    # a pointer or a reference to a function, a pointer to a member: no object
                    i = (_close(toks, j + 1) if nxt == "(" else j) + 1
                    continue
                # a pointer or a reference to an array: the object is the element, left of the group; a further
                # operator inside the group points to the one before it
                if not _const_left(toks, i):
                    return True
                for k in range(i + 2, j):
                    if toks[k] in ("*", "&", "&&") and not _const_left(toks, k):
                        return True
                i = j + 1
                continue
            # a parameter list inside a template's arguments (`std::function<void (int *)>`): no object of this type
            i = j + 1
            continue
        if x in ("*", "&", "&&"):
            if not (i > 0 and toks[i - 1] == "::") and not _const_left(toks, i):
                return True
        i += 1
    return False


def top_const(t):
    """whether the object a type as clang prints it names is const at its top: after the last pointer or reference of
    its own level (`note *const`), else among its specifiers outside a template's arguments (`const note`,
    `const long long[19]`; never `std::span<const note>`)"""
    toks = type_tokens(t)
    depth, last, consts = 0, -1, []
    i = 0
    while i < len(toks):
        x = toks[i]
        if x == "<":
            depth += 1
        elif x == ">":
            depth -= 1
        elif x == "(" and depth == 0:
            i = _close(toks, i)
        elif depth == 0 and x in ("*", "&", "&&"):
            last = i
        elif depth == 0 and x == "const":
            consts.append(i)
        i += 1
    return any(c > last for c in consts)


def reference_type(t):
    """whether a declaration's type as clang prints it is a reference (`const note &`, `int (&)[4]`, `auto &&`)"""
    return bool(re.search(r"&\s*$", t) or re.match(r"^[^<(]*\(\s*&", t))


def base_name(t):
    """the named type of a type held by value, without its qualifiers, its array extents and its tag word, for the
    layouts' lookup; None for a pointer or a reference (which holds nothing by value), "" for a builtin type"""
    toks = type_tokens(t)
    depth = 0
    for x in toks:
        if x == "<":
            depth += 1
        elif x == ">":
            depth -= 1
        elif depth == 0 and x in ("*", "&", "&&", "("):
            return None
    t = re.sub(r"(\s*\[\d*\])+\s*$", "", t)
    words = [w for w in re.split(r"\s+", t.strip()) if w not in ("const", "volatile")]
    if all(w in BUILTIN_WORDS for w in words) or " ".join(words) in ("std::nullptr_t", "nullptr_t"):
        return ""
    return layout_name(" ".join(words))


def layout_name(t):
    """a type's name as the layouts and the dump both print it: no tag word, `_Bool` as `bool`, single spaces"""
    t = re.sub(r"\b(?:struct|class|union|enum)\s+", "", t)
    t = re.sub(r"\b_Bool\b", "bool", t)
    return re.sub(r"\s+", " ", t).strip()


class Layouts:
    """the records of a unit and their fields at every depth, by clang's own layouts (-fdump-record-layouts-complete
    with canonical field types: every complete record of the unit, a record held by value expanded under its field,
    every type with its qualifiers, no alias); the enumerations the unit's records and their names name"""

    def __init__(self, text):
        self.records, self.enums = {}, set()
        for block in text.split("*** Dumping AST Record Layout")[1:]:
            lines = [l.split("|", 1)[1] for l in block.splitlines() if "|" in l]
            lines = [l.strip() for l in lines if l.strip() and not re.match(r"^\s*(\[|nvsize|dsize)", l.strip())]
            if not lines:
                continue
            name = layout_name(re.sub(r"\s*\(empty\)$", "", lines[0]))
            fields = []
            for s in lines[1:]:
                s = re.sub(r"\s*\((?:primary )?(?:virtual )?base\)", "", s)
                s = re.sub(r"\s*\(empty\)$", "", s).strip()
                if re.match(r"^\(.*vtable pointer\)$", s):
                    continue
                fields.append(s)
            variants = self.records.setdefault(name, [])
            if fields not in variants:
                variants.append(fields)
            for s in lines:
                for m in re.finditer(r"\benum\s+((?:\w|::|<[^<>]*>)+)", s):
                    self.enums.add(layout_name(m.group(1)))
        self.memo = {}

    def field_holds(self, s):
        """whether a field's line (its type and its name) holds a pointer or a reference to a non-const object, or
        a type the layouts do not show"""
        if writable(s):
            return True
        m = re.match(r"^(?:const\s+|volatile\s+)*(?:struct|class|union)\s+(.+?)\s*((?:\[\d+\])+)\s*\w*$", s)
        if m:
            # an array of records: its element's fields are not expanded under it
            return self.holds(layout_name(m.group(1))) is not False
        if re.match(r"^(?:const\s+|volatile\s+)*(?:struct|class|union|enum)\s", s):
            return False    # a record by value, expanded on the lines under it, or an enumeration
        if "(" in s:
            # a function pointer, a pointer to a member, _Atomic of a builtin type; of a record, not shown
            return bool(re.search(r"_Atomic\s*\(\s*(?:const\s+|volatile\s+)*(?:struct|class|union)\b", s))
        toks = type_tokens(s)
        for k, x in enumerate(toks):
            if re.match(r"[A-Za-z_]", x) and x not in BUILTIN_WORDS and x not in ("const", "volatile", "nullptr_t") \
                    and not (k + 1 < len(toks) and toks[k + 1] == "::") and k != len(toks) - 1:
                return True
        return False

    def holds(self, name):
        """True where a record of that name holds such a pointer or reference at any depth, None where the layouts
        do not show it, else False"""
        if name in self.memo:
            return self.memo[name]
        self.memo[name] = True  # a record cannot hold itself by value: a ring is only a read in progress
        variants = self.records.get(name)
        out = None if variants is None else any(self.field_holds(s) for fields in variants for s in fields)
        self.memo[name] = out
        return out

    def check(self, base):
        """why a type held by value (its base_name) may hold a way to write an object, or None: a record whose name
        the dump prints as written, short of its namespaces, may be every record of the unit whose name ends so"""
        recs = [k for k in self.records if k == base or k.endswith("::" + base)]
        enums = [k for k in self.enums if k == base or k.endswith("::" + base)]
        if not recs and not enums:
            return "%s, a type the layouts do not show" % base
        for k in recs:
            if self.holds(k) is not False:
                return "%s, which holds a pointer or a reference to an object that is not const" % k
        return None


def record_layouts(cmd, includes, tu_text):
    """the layouts of every complete record of a unit (Layouts), None where the compiler gives none"""
    args = list(cmd) + ["-std=gnu++20"] + ["-I" + i for i in includes] + [
        "-fsyntax-only", "-x", "c++", "-Xclang", "-fdump-record-layouts-complete", "-Xclang",
        "-fdump-record-layouts-canonical", "-"]
    r = subprocess.run(args, input=tu_text, capture_output=True, text=True)
    if r.returncode != 0:
        return None
    return Layouts(r.stdout)


def body_writes(decl, body, layouts):
    """why a const member function's body may write something other than its own locals held by value, or None where
    it writes nothing else (DESIGN 1574, fix round 3): only then is a member of this one value for the whole body.
    Read from the dump: every node's kind, every expression's type and value category, every declaration's type, as
    clang prints them; `layouts()` gives the unit's records (Layouts) where a type held by value names one. Refused
    where the body holds:
      - a template's pattern, an abbreviated template's or a generic lambda's: a function with no mangled name, a
        dependent node or type (each instantiation's body is not read apart);
      - a suspension (co_await, co_yield) or inline assembly;
      - a const_cast;
      - an lvalue not const that is no local or by-value parameter of the body, nor a part of one, nor a temporary: a
        global, a static, a member reached through anything but this, a pointer's or a reference's object, a call's
        result, a default argument; through this, a mutable member;
      - an expression or a declaration whose type holds a pointer or a reference, at any level printed, to an object
        not const (a parameter `note&`, `note* const`, `int&`, a local pointer or reference, a cast's or a call's
        result, a member `note* _next`, a range-for's hidden reference), but a pointer into the body's own locals (an
        array's decay, an address, a step from them);
      - a local, a by-value parameter or a temporary whose class holds such a pointer or reference by value at any
        depth (a span, a pair, a lambda's capture by reference, a class with such a field), or a type the layouts do
        not show.
    What a function the body calls does inside its own body is not read (the page's one limit)."""
    if "mangledName" not in decl:
        return "a template's pattern"
    params = [p for p in decl.get("inner", []) if isinstance(p, dict) and p.get("kind") == "ParmVarDecl"]
    nodes, stack = list(params), [body]
    while stack:
        x = stack.pop()
        if isinstance(x, dict) and x:
            nodes.append(x)
            stack.extend(y for y in x.get("inner", []) if isinstance(y, dict))

    def kids(n):
        return [y for y in n.get("inner", []) if isinstance(y, dict) and y]

    for x in nodes:
        k = x.get("kind")
        t = type_of(x)
        if k in DEPENDENT_KINDS or "<dependent type>" in t or "type-parameter-" in t:
            return "a dependent node or type (%s)" % (k if k in DEPENDENT_KINDS else t)
        if k in SUSPENDS:
            return "a suspension (%s)" % k
        if k in ASM:
            return "inline assembly"
        if k == "CXXConstCastExpr":
            return "a const_cast"
    # the body's own objects: its locals and parameters held by value, not static, and the bindings of such a
    # decomposition that name its parts
    own = set()
    for x in nodes:
        if x.get("kind") in ("ParmVarDecl", "VarDecl", "DecompositionDecl") \
                and x.get("storageClass") not in ("static", "extern") and not x.get("tls") \
                and not reference_type(type_of(x)):
            own.add(x.get("id"))

    def rooted(e):
        """"own" where a glvalue names an object of the body or a part of one, or a temporary; "this" where it names
        this object or a part of it; None otherwise"""
        while True:
            k, ks = e.get("kind"), kids(e)
            if k in ("ParenExpr", "ImplicitCastExpr", "CXXStaticCastExpr", "CStyleCastExpr", "CXXFunctionalCastExpr",
                     "CXXReinterpretCastExpr", "CXXDynamicCastExpr", "ExprWithCleanups", "CXXAddrspaceCastExpr") \
                    and len(ks) == 1 and e.get("valueCategory") in ("lvalue", "xvalue") \
                    and ks[0].get("valueCategory") in ("lvalue", "xvalue"):
                e = ks[0]   # a cast to a glvalue names its operand's object
            elif k == "MemberExpr" and ks:
                if not e.get("isArrow"):
                    e = ks[0]
                    continue
                b = ks[0]
                while b.get("kind") in ("ImplicitCastExpr", "ParenExpr") and kids(b):
                    b = kids(b)[0]
                return "this" if b.get("kind") == "CXXThisExpr" else (pointed(ks[0]) and "own")
            elif k == "ArraySubscriptExpr" and len(ks) == 2:
                return pointed(ks[0]) and "own"
            elif k == "UnaryOperator" and e.get("opcode") == "*" and ks:
                b = ks[0]
                while b.get("kind") in ("ImplicitCastExpr", "ParenExpr") and kids(b):
                    b = kids(b)[0]
                return "this" if b.get("kind") == "CXXThisExpr" else (pointed(ks[0]) and "own")
            elif k == "UnaryOperator" and e.get("opcode") in ("++", "--") and ks:
                e = ks[0]
            elif k == "BinaryOperator" and e.get("opcode") == "," and len(ks) == 2:
                e = ks[1]
            elif k == "BinaryOperator" and e.get("opcode") == "->*" and len(ks) == 2:
                return pointed(ks[0]) and "own"
            elif (k == "CompoundAssignOperator" or (k == "BinaryOperator" and e.get("opcode") in ("=", ".*"))) \
                    and len(ks) == 2:
                e = ks[0]   # an assignment names its left side, `o.*pm` a part of o
            elif k == "ConditionalOperator" and len(ks) == 3:
                a, b = rooted(ks[1]), rooted(ks[2])
                return a if a == b else None
            elif k == "DeclRefExpr":
                return "own" if (e.get("referencedDecl") or {}).get("id") in own else None
            elif k in ("MaterializeTemporaryExpr", "CXXBindTemporaryExpr", "CompoundLiteralExpr"):
                return "own"
            else:
                return None

    def pointed(e):
        """whether a pointer's value points into the body's own objects: an array of the body decayed, the address of
        one, a step from such a pointer"""
        k, ks = e.get("kind"), kids(e)
        if k in ("ParenExpr", "ExprWithCleanups") and len(ks) == 1:
            return pointed(ks[0])
        if k == "ImplicitCastExpr" and len(ks) == 1:
            if e.get("castKind") == "ArrayToPointerDecay":
                return rooted(ks[0]) == "own"
            return e.get("castKind") in ("NoOp", "BitCast") and pointed(ks[0])
        if k == "UnaryOperator" and e.get("opcode") == "&" and ks:
            return rooted(ks[0]) == "own"
        if k == "BinaryOperator" and e.get("opcode") in ("+", "-") and len(ks) == 2:
            return pointed(ks[0]) if "*" in type_of(ks[0]) else pointed(ks[1])
        if k == "ConditionalOperator" and len(ks) == 3:
            return pointed(ks[1]) and pointed(ks[2])
        return False

    # a binding of an own decomposition names the body's own object where its expression names a part of it (a
    # struct's or an array's); a tuple's binding is a reference to what get<> gives
    for x in nodes:
        if x.get("kind") == "DecompositionDecl" and x.get("id") in own:
            for b in kids(x):
                if b.get("kind") == "BindingDecl" and kids(b) and rooted(kids(b)[0]) == "own":
                    own.add(b.get("id"))
    held = []   # types held by value, for the layouts
    for x in nodes:
        k = x.get("kind")
        t = type_of(x)
        if k in ("ParmVarDecl", "VarDecl", "DecompositionDecl"):
            if (x.get("storageClass") in ("static", "extern") or x.get("tls")) and not top_const(t):
                return "a static %s" % (x.get("name") or "")
            if writable(t):
                return "%s, a %s" % (x.get("name") or "a binding", t)
            if base_name(t):
                held.append(t)
            continue
        vc = x.get("valueCategory")
        if vc is None or not t or t.startswith("<"):
            continue
        if k == "DeclRefExpr" and (x.get("referencedDecl") or {}).get("kind") in FUNC_REFS:
            continue
        if vc in ("lvalue", "xvalue"):
            if not top_const(t) and not _function_type(type_tokens(t)):
                r = rooted(x)
                if r == "this":
                    return "a member of this that is not const (a mutable one, or a reference) (%s)" % t
                if r != "own":
                    return "an lvalue not const the body does not own (%s)" % t
            if writable(t):
                return "an lvalue holding a pointer or a reference to an object not const (%s)" % t
        elif not pointed(x):
            if writable(t):
                return "a value holding a pointer or a reference to an object not const (%s)" % t
            if base_name(t):
                held.append(t)
    if held:
        lay = layouts()
        for t in dict.fromkeys(held):
            why = "%s: the unit's layouts are not given" % t if lay is None else lay.check(base_name(t))
            if why:
                return why
    return None


class Fn:
    def __init__(self, name, src, F, params):
        self.name, self.src, self.F, self.params = name, src, F, params
        _SRC[0] = src
        self.env = {}
        self.free = set()
        self.size = "s"
        self.fresh = 0
        self.facts = []
        self.pres = {}
        self.ended = False
        self.last_ctx = []
        self.owners = {}      # another object's size() read since its last change: its variable
        self.owner_gen = 0
        self.written = set()  # locals and parameters written after their declaration (not translated)
        self.loop_vars = set()  # written only by increments of for loops not declaring them: fresh per loop
        self.ssa = set()        # written only by plain = outside loops: each write a new value (DESIGN 1337)
        self.cond_of = {}       # an if's condition as the join reads it, a fresh flag where it does not translate
        self.assumes = []       # the facts file's assumed facts of this function
        self.entry_ctx = []     # the facts at the function's entry, which hold wherever its body runs
        self.switches = []      # the switches being walked, innermost last: their body and the state at their entry
        self.in_lambda = 0      # inside a lambda's body: its returns are no end of the function
        self.joined = []        # what the if just walked learned in an arm, for the braces that hold it
        self.changes = set()  # the header's functions that change the size of the object they are called on
        self.cls = F["filter"][0]
        self.path = F["header"]
        # the class's namespace, from its header's directory (RULES: a directory is a namespace, sgcl/core flat in sgcl)
        self.ns = header_namespace(F["header"])
        # the function's own declarations (its parameters, its locals, its lambdas' parameters and locals), each with a
        # name of its own in the queries: a parameter its own name, the facts' way to name it; a local its name and
        # `__<n>`, which no name of a program may hold (DESIGN 1337, fix round 6: by name alone, a fact or a value of
        # one declaration was read of another of the same name: a shadowing local, a sibling scope's, a source
        # constant's)
        self.keys = {}          # declaration id -> its name in the queries
        self.cname = {}         # that name -> the name the source gives it
        self.by_name = {}       # the source's name -> [its declarations' names in the queries]
        self.own = set()        # those of a local object of the function (not a reference, a pointer or static)
        self.const = set()      # those declared const (and no reference): no use of one changes it
        self.static = set()     # those of static or thread storage: another call of the function may write them
        self.uses = {}          # id() of a use of one -> how the use may change it (ro, plain, escape, write)
        self.this_uses = {}     # id() of a `this` -> ro or escape
        self.esc_any = set()    # those an escaping use reaches anywhere in the function
        self.esc_scalars = set()  # the source's names of the scalars an escaping use reaches (written, untranslated)
        self.lambda_mut = set()   # id() of the lambdas whose body may change this object's size
        self.this_unseen_any = False
        self.consts = {}        # a source's constants by name, read only where the name is no declaration of the function
        self.ambiguous = set()  # the names whose bodies state different leading asserts: no precondition is a call's
        self.ptypes = {}        # the functions of the header and the sources by name: [[parameter types]] per overload
        # the walk's state of other objects' sizes (DESIGN 1337, fix round 6)
        self.escaped = set()    # own objects an escaping use reached, so far in the order of the walk
        self.vol_keys = set()   # objects a use in the expression walked may change: read anew at each read there
        self.vol_all = False    # the expression walked runs code: every object not kept freely is read anew there
        self.this_unseen = False  # this object's size may change at any code that runs (a lambda, *this given away)
        self.decls = {}           # the function's declarations by id (prepare)
        self.regions = {}         # a local pointer's key -> the count of elements it addresses, or why none is known
        self.size_alias = False   # the size member aliased or written in place: size() is a new value at each read
        self.vol_this = False   # the expression walked may change this object's size: size() read anew at each read
        self.vol_pivot = None   # id() of the one call that changes it there: in that call the size is the one before
        self.if_neg = {}        # id() of an if -> what its condition gives where it fails, read where it was walked
        self.const_method = False  # a const member function: trs may read this object's members (DESIGN 1574)
        # why the body may write something other than its own locals held by value (body_writes), asked once, at the
        # first member of this trs reads: None where it writes nothing else, so that each member is one value
        self.writes = lambda: "not a const member function"
        self.frozen = None      # True where the members of this are one value for the whole body; None: not asked
        self.why_not_frozen = None

    def var(self, v):
        self.free.add(v)
        return v

    def at_label(self, sw):
        """the state at a case label of a switch, and after it: its entry's facts; its entry's size and the other
        objects' sizes nothing in it may change when nothing in it changes this object's size, else read anew"""
        if sw["mutates"]:
            self.new_size()
        else:
            self.size = sw["size"]
        self.owners = {o: v for o, v in sw["owners"].items()
                       if o not in sw["touched"] and not (sw["code"] and not self.kept_freely(o))
                       and not (sw["mutates"] and o not in self.own)}
        return list(sw["ctx"])

    def kept_freely(self, key):
        """whether another object's size stays from one read to the next whatever code runs between: an object of the
        function's own that no escaping use has reached (no reference, pointer or call may hold it); any other may
        change at any code that runs (DESIGN 1337, fix round 6)"""
        return key in self.own and key not in self.escaped

    def drop(self, keys, code):
        """the sizes of the objects `keys` and, where code ran, of every object not kept freely, read anew from here on"""
        for o in keys:
            self.owners.pop(o, None)
        if code:
            for o in [o for o in self.owners if not self.kept_freely(o)]:
                del self.owners[o]

    def key_of(self, d):
        """a declaration's name in the queries"""
        return self.keys.get(d.get("id")) or d.get("name")

    def object_key(self, call):
        """the object a member call is made on, as owners name it: a declaration of the function by its key, another
        variable `g__<name>`, a member of this `f__<name>`; None for any other object"""
        c = _callee_node(call)
        if c is None or c.get("kind") not in MEMBER:
            return None
        base = _member_base(c)
        if base is None:
            return None
        if base.get("kind") == "DeclRefExpr":
            return self.ref_key(base)
        if base.get("kind") == "MemberExpr" and _member_base(base) is not None \
                and _member_base(base).get("kind") == "CXXThisExpr" and base.get("name"):
            return "f__" + base["name"]
        return None

    def ref_key(self, d):
        """the key of the variable a name refers to: its declaration's, or `g__<name>_<its declaration's id>` for one
        outside the function"""
        rid = d.get("referencedDecl", {}).get("id")
        if rid in self.keys:
            return self.keys[rid]
        nm = d.get("referencedDecl", {}).get("name")
        # one variable per declaration (fix round 8: by the name alone, two globals of one name were one object)
        return "g__%s_%s" % (nm, rid) if nm and rid else None

    def new_size(self, why=None):
        """size() from here on is a new value, at most N"""
        self.fresh += 1
        self.size = self.var("s%d" % self.fresh)
        self.facts.append("(bvule %s N)" % self.size)
        # another object may be this one: its size is read anew; an object of the function's own (a local, a parameter
        # by value) is never this one, which stood before the call
        self.owners = {o: v for o, v in self.owners.items() if o in self.own}
        return self.size

    def this_size(self):
        """size() where it is read: the size the walk follows, or a new value where the expression walked may change it
        (DESIGN 1337, fix round 6: a read after the change inside one statement took the size before it)"""
        if not self.vol_this and not self.size_alias:
            return self.size
        self.fresh += 1
        v = self.var("s%d" % self.fresh)
        self.facts.append("(bvule %s N)" % v)
        return v

    def names(self, smt, where):
        """a fact of the facts file over the source's names, over the queries' names: a parameter its own name, a local
        its declaration's (one declaration of that name in the function, else refused); {size}, {s0} and the like
        stay"""
        vals = {}
        for v in set(re.findall(r"(?<![\w#{:])([A-Za-z_]\w*)", smt)):
            keys = self.by_name.get(v, [])
            if not keys:
                continue
            if len(keys) > 1:
                raise Untranslatable("%s names %s, of which the function declares %d (an assume line that holds of "
                                     "each declaration says so: `assume <function> each %d <smt>`)"
                                     % (where, v, len(keys), len(keys)))
            vals[v] = keys[0]
        return re.sub(r"(?<![\w#{:])([A-Za-z_]\w*)", lambda m: vals.get(m.group(1), m.group(1)), smt)

    def names_each(self, smt, where, each):
        """an assume line's `each <count>` form (DESIGN 1574): one fact per declaration of every local it names that
        the function declares more than once, each such local declared exactly `count` times (refused otherwise, so
        that a declaration added later makes the record fail until the fact is read against it); a local declared
        once and a parameter as in names()"""
        alts = {}
        for v in set(re.findall(r"(?<![\w#{:])([A-Za-z_]\w*)", smt)):
            keys = self.by_name.get(v, [])
            if not keys:
                continue
            if len(keys) > 1 and len(keys) != each:
                raise Untranslatable("%s says each %d and names %s, of which the function declares %d"
                                     % (where, each, v, len(keys)))
            alts[v] = keys
        if not any(len(k) > 1 for k in alts.values()):
            raise Untranslatable("%s says each %d and names no local the function declares %d times"
                                 % (where, each, each))
        facts = [{}]
        for v, keys in sorted(alts.items()):
            facts = [dict(f, **{v: k}) for f in facts for k in keys]
        return [re.sub(r"(?<![\w#{:])([A-Za-z_]\w*)", lambda m, f=f: f.get(m.group(1), m.group(1)), smt)
                for f in facts]

    def fill(self, smt, n, extra):
        """a fact's text with {s}, {s1}, {r}, {x} (the last argument) and {0}, {1}... (the arguments) filled"""
        args = args_of(n)
        need = {int(i) for i in re.findall(r"\{(\d+)\}", smt)}
        vals = {}
        for i in need:
            vals[str(i)] = self.tr(args[i])
        if "{x}" in smt:
            vals["x"] = self.tr(args[-1])
        vals.update(extra)
        return re.sub(r"\{(\w+)\}", lambda m: vals[m.group(1)], smt)

    def tr(self, n):
        k = n.get("kind")
        inner = [x for x in n.get("inner", []) if isinstance(x, dict) and x]
        if k in CAST and len(inner) == 1:
            return self.tr(inner[0])
        if k == "IntegerLiteral":
            return "(_ bv%d %d)" % (int(n["value"]), BITS)
        if k == "UnaryExprOrTypeTraitExpr" and n.get("name") == "sizeof":
            t = (text(self.src, n) or "").replace(" ", "")
            if t == "sizeof(T)":
                return self.var("sz")
            raise Untranslatable(t)
        if k == "DeclRefExpr":
            nm = n.get("referencedDecl", {}).get("name")
            rid = n.get("referencedDecl", {}).get("id")
            local = rid in self.keys
            qt = n.get("type", {}).get("qualType", "")
            if not SIZE_TYPE.match(qual(n)):
                raise Untranslatable("%s, a %s" % (nm, qt or "value of no size type"))
            if nm == "N" and not local and n.get("referencedDecl", {}).get("kind") == "NonTypeTemplateParmDecl":
                return "N"  # the capacity: the template's parameter, never a variable of that name (fix round 7)
            spelled = re.sub(r"^::", "", (text(self.src, n) or "").replace(" ", ""))
            if nm == "npos" and not local and spelled.endswith("::npos") \
                    and lib_type(spelled[:-len("::npos")])[1] in TEXT_NAMES:
                # the standard's npos, named with its text type and that type's namespace (fix round 7: any `npos`
                # was read so; fix round 8: any `X::npos`, a class of the program's included)
                return MAX
            if local and re.search(r"&\s*$", qual(n.get("referencedDecl", {}))):
                # a reference to a size: its object may be written under another name (DESIGN 1337, fix round 6)
                raise Untranslatable("%s, a reference (its object may change under another name)" % nm)
            if nm in self.written:
                raise Untranslatable("%s, written after its declaration (a fact about it may be stale)" % nm)
            ref = n.get("referencedDecl", {})
            # a constant of the source's unnamed namespace, by its value: only where it is named bare, and constants()
            # keeps only a name no other declaration of the unit holds (DESIGN 1337, fix round 8: `app::most` or a
            # class's static `most` was read as the unnamed namespace's `most`)
            source_const = not local and nm in self.consts and spelled == nm and ref.get("kind") == "VarDecl"
            if (local and self.keys[rid] in self.static and self.keys[rid] not in self.const) or (
                    not local and ref.get("kind") == "VarDecl" and not source_const
                    and not qual(ref).startswith("const ")):
                # a variable code elsewhere may write between two reads (DESIGN 1337, fix round 6: a global or a
                # static was one value throughout the function, calls between its reads included)
                raise Untranslatable("%s, a variable outside the function's frame, which other code may write" % nm)
            if local:
                key = self.keys[rid]
                return self.env[key] if key in self.env else self.var(key)
            if source_const:
                return self.consts[nm]
            if nm and rid:
                # another constant: an unknown value of its own declaration (fix round 8: by its name alone, two
                # constants of one name in two namespaces were one value, and one named `s` or `N` was this object's
                # size or the capacity)
                return self.var("g__%s_%s" % (nm, rid))
        if k in CALLS:
            # a call read from the syntax tree, never from its text (DESIGN 1337, fix round 8: the text `size()` was this
            # object's size, a block-scope declaration of a free `size` or a free function of that name included)
            name = call_name(n)
            c = _callee_node(n)
            member = c is not None and c.get("kind") in MEMBER
            base = _member_base(c) if member else None
            on_this = member and (base is None or base.get("kind") == "CXXThisExpr")
            on_name = member and base is not None and base.get("kind") == "DeclRefExpr"
            said = (base or {}).get("referencedDecl", {}).get("name") if on_name else None
            if not args_of(n) and on_this and name == "size":
                return self.this_size()
            if not args_of(n) and on_this and name == "empty":
                return "(= %s %s)" % (self.this_size(), ZERO)
            if not args_of(n) and on_this and name in ("capacity", "max_size"):
                return "N"
            if not args_of(n) and on_name and name == "size":
                return self.owner_size(self.object_key(n), n, said)
            if not args_of(n) and on_name and name == "empty":
                return "(= %s %s)" % (self.owner_size(self.object_key(n), n, said), ZERO)
            if on_name and name in ("find", "rfind") and said not in self.written \
                    and lib_type(object_type(n))[1] in TEXT_NAMES and args_of(n):
                # [string.view.find], [string.find]: npos, or a position xpos with xpos + the needle's length at most
                # the size: below it for one character, at most it for a text, which may be empty (`t.rfind("")` is
                # t.size()); of the standard's and the library's text types alone, by their names with their namespace
                # (DESIGN 1337, fix round 6: any object's `find` was read so; fix round 8: a type naming a text type
                # anywhere in its spelling, `app::string_view` or `std::map<std::string, int>`, and a needle of any
                # length gave a position below the size)
                r = self.var("r%d" % len(self.free))
                below = "bvult" if strip_cv(qual(args_of(n)[0])) in CHAR_TYPES else "bvule"
                self.facts.append("(or (= %s %s) (%s %s %s))" % (r, MAX, below, r, self.owner_size(self.object_key(n), n, said)))
                return r
            if name in self.F["result"] and through_this(n):
                r = self.var("r%d" % len(self.free))
                self.facts.append(self.fill(self.F["result"][name], n, {"r": r, "s": self.this_size()}))
                return r
        if k == "BinaryOperator" and len(inner) == 2:
            op = n["opcode"]
            a, b = self.tr(inner[0]), self.tr(inner[1])
            f = {"+": "bvadd", "-": "bvsub", "*": "bvmul", "<": "bvult", "<=": "bvule", ">": "bvugt", ">=": "bvuge",
                 "==": "=", "&&": "and", "||": "or", "<<": "bvshl"}.get(op)
            if op == "!=":
                return "(not (= %s %s))" % (a, b)
            if op in ("&&", "||"):
                return "(%s %s %s)" % ("and" if op == "&&" else "or", as_bool(a), as_bool(b))
            if f:
                return "(%s %s %s)" % (f, a, b)
        if k == "ConditionalOperator" and len(inner) == 3:
            c, a, b = as_bool(self.tr(inner[0])), self.tr(inner[1]), self.tr(inner[2])
            return "(ite %s %s %s)" % (c, a, b)
        if k == "UnaryOperator" and n.get("opcode") == "!" and inner:
            return "(not %s)" % as_bool(self.tr(inner[0]))
        raise Untranslatable(text(self.src, n) or k)

    def trs(self, n):
        """a signed integer of at most 32 bits, as a 64-bit two's-complement word (DESIGN 1574): a literal below 2^31,
        a local or a parameter of such a type that nothing writes after its declaration (the name tr would give it),
        a member of this read in a const member function whose body writes nothing but its own locals held by value
        (body_writes), a widening conversion between such types, unary minus and
        + and - of such values (no sum of them wraps 64 bits); a comparison of two as a condition (bvslt and the
        others). Only the index into a table of declared extent (sites) and the conditions (cond, negated) read it;
        anything else raises Untranslatable, as tr does"""
        k = n.get("kind")
        inner = [x for x in n.get("inner", []) if isinstance(x, dict) and x]
        if k in ("ParenExpr", "ExprWithCleanups") and len(inner) == 1:
            return self.trs(inner[0])
        if k == "ImplicitCastExpr" and len(inner) == 1:
            ck = n.get("castKind")
            if ck in ("LValueToRValue", "NoOp"):
                return self.trs(inner[0])
            if ck == "IntegralCast" and signed_width(qual(inner[0])) and signed_width(qual(n)) \
                    and signed_width(qual(n)) >= signed_width(qual(inner[0])):
                return self.trs(inner[0])
            raise Untranslatable(text(self.src, n) or k)
        if k == "IntegerLiteral" and signed_width(qual(n)) and int(n["value"]) < (1 << 31):
            return "(_ bv%d %d)" % (int(n["value"]), BITS)
        if k == "UnaryOperator" and n.get("opcode") == "-" and len(inner) == 1:
            return "(bvneg %s)" % self.trs(inner[0])
        if k == "BinaryOperator" and len(inner) == 2:
            op = n["opcode"]
            f = {"+": "bvadd", "-": "bvsub", "<": "bvslt", "<=": "bvsle", ">": "bvsgt", ">=": "bvsge", "==": "="}.get(op)
            if f or op == "!=":
                a, b = self.trs(inner[0]), self.trs(inner[1])
                return "(not (= %s %s))" % (a, b) if op == "!=" else "(%s %s %s)" % (f, a, b)
        if k == "DeclRefExpr" and signed_width(qual(n)):
            ref = n.get("referencedDecl", {})
            nm, rid = ref.get("name"), ref.get("id")
            # never a local the body writes after its declaration, an assigned one (fn.ssa) included: an arm of an
            # if may write it, and its value after the join is not the one the comparisons before bounded (DESIGN
            # 1574, fix round 1)
            if rid in self.keys and nm not in self.written and nm not in self.ssa \
                    and not re.search(r"&\s*$", qual(ref)) and self.keys[rid] not in self.static:
                key = self.keys[rid]
                return self.env[key] if key in self.env else self.var(key)
        if k == "MemberExpr" and signed_width(qual(n)) and self.const_method and len(inner) == 1 \
                and strip(inner[0]).get("kind") == "CXXThisExpr":
            # one value for the whole body only where the body writes nothing but its own locals (DESIGN 1574, fix
            # round 3), the dump read once per body
            if self.frozen is None:
                self.why_not_frozen = self.writes()
                self.frozen = self.why_not_frozen is None
            if self.frozen and top_const(qual(n)):
                return self.var("this__%s" % n["name"])
            raise Untranslatable("%s, a member of this the body may write: %s" % (
                text(self.src, n) or n.get("name"), self.why_not_frozen or "not const"))
        raise Untranslatable(text(self.src, n) or k)

    def owner_size(self, key, n=None, said=None):
        """another object's size: one variable from its read to the next place it may change (DESIGN 1337, fix round
        6): a use of its name that may change it, any change of this object's (which may be it), and, for an object
        not kept freely (a reference's, a pointer's, a member's, a global's, or an own one an escaping use reached),
        any code that runs; read anew at each read in an expression that may change it. At most N when the object is
        of the class at this N (same_class: the facts' first filter with N its second argument, DESIGN 1337, fix round
        8: any type naming the class anywhere, `tiny<T, M>`, `other::tiny<T, N>`, `std::vector<tiny<T, N>>`, was read
        so), else unbounded; a local container made with a count (vector<X> v(n)) starts at that count. Kept from one
        read to the next only for a container of the standard's or the library's or the class at this N, whose size()
        reads its state: a program's class's may answer another value at each call (fix round 8)"""
        said = said or self.cname.get(key, key)
        if key is None:
            raise Untranslatable("the size of %s, an object the tool does not name" % said)
        if said in self.written or self.cname.get(key) in self.written:
            raise Untranslatable("%s.size(), %s written after its declaration" % (said, said))
        known = n is None or lib_like(self, object_type(n))
        fresh = not known or key in self.vol_keys or (self.vol_all and not self.kept_freely(key))
        if fresh or key not in self.owners:
            self.owner_gen += 1
            v = self.var("%s_size%d" % (re.sub(r"\W", "_", key), self.owner_gen))
            if n is not None and same_class(self, object_type(n)):
                self.facts.append("(bvule %s N)" % v)
            if fresh:
                return v
            self.owners[key] = v
        return self.owners[key]

    def cond(self, n):
        """the facts a condition gives where it holds: each conjunct that translates (a conjunct that does not gives
        nothing), [] when none"""
        n = strip(n)
        if n.get("kind") == "BinaryOperator" and n.get("opcode") == "&&":
            parts = [x for x in n.get("inner", []) if isinstance(x, dict)]
            return self.cond(parts[0]) + self.cond(parts[1])
        if n.get("kind") == "UnaryOperator" and n.get("opcode") == "!":
            parts = [x for x in n.get("inner", []) if isinstance(x, dict)]
            return self.negated(parts[0]) if parts else []
        try:
            c = self.tr(n)
            return [c] if is_bool(c) else []
        except Untranslatable:
            pass
        try:
            # a comparison of signed integers of at most 32 bits (DESIGN 1574): a fact of the signed words alone
            c = self.trs(n)
            return [c] if is_bool(c) else []
        except Untranslatable:
            return []

    def whole(self, n):
        """a condition translated whole, or None"""
        try:
            c = self.tr(strip(n))
            return c if is_bool(c) else None
        except Untranslatable:
            return None

    def negated(self, n):
        """the facts a condition gives where it fails: a whole translated condition's negation; of `a || b`, each
        side's (both failed: DESIGN 1337); of `!a`, a's"""
        n = strip(n)
        if n.get("kind") == "BinaryOperator" and n.get("opcode") == "||":
            parts = [x for x in n.get("inner", []) if isinstance(x, dict)]
            return self.negated(parts[0]) + self.negated(parts[1])
        if n.get("kind") == "UnaryOperator" and n.get("opcode") == "!":
            parts = [x for x in n.get("inner", []) if isinstance(x, dict)]
            return self.cond(parts[0]) if parts else []
        try:
            c = self.tr(strip(n))
            return ["(not %s)" % c] if is_bool(c) else []
        except Untranslatable:
            pass
        try:
            c = self.trs(strip(n))
            return ["(not %s)" % c] if is_bool(c) else []
        except Untranslatable:
            return []


CONVERSIONS = ("CXXFunctionalCastExpr", "CXXStaticCastExpr", "CStyleCastExpr")
# the integer types whose conversion is a site: of fewer than 64 bits, or signed of 64, by the type the compiler
# resolves (int32_t is `int`, uint32_t `unsigned int`, int64_t `long long` here; DESIGN 1337, fix round 8: by the
# spelling, so a conversion to an alias, `using u32 = uint32_t; u32(x)`, was no site); the sizes' own types (size_t
# and the class's aliases `unsigned long`, ptrdiff_t `long`) are read as they are and are no site; (bits, signed)
NARROW = {"int": (32, True), "unsigned int": (32, False), "short": (16, True), "unsigned short": (16, False),
          "long long": (64, True), "signed char": (8, True), "unsigned char": (8, False)}
# int64_t written so is a site where the platform makes it `long` (LP64 Linux), which ptrdiff_t is too: a spelling
# that only adds a site
INT64 = {"int64_t", "std::int64_t"}


def narrow_target(n):
    """(bits, signed) of a conversion's target that is a site, or None"""
    t = strip_cv(qual(n))
    if t in NARROW:
        return NARROW[t]
    if strip_cv(n.get("type", {}).get("qualType", "")) in INT64:
        return (64, True)
    return None


def operand_type(n):
    """the type of a conversion's operand under its implicit conversions, as the compiler resolves it"""
    x = [y for y in n.get("inner", []) if isinstance(y, dict)]
    x = x[0] if x else {}
    while x.get("kind") in ("ImplicitCastExpr", "ParenExpr") and [y for y in x.get("inner", []) if isinstance(y, dict)]:
        x = [y for y in x["inner"] if isinstance(y, dict)][0]
    return strip_cv(qual(x))


def widens(source, target):
    """whether every value of the integer type `source` fits `target` (bool, the same sign no wider, or an unsigned
    type into a wider signed one): such a conversion is no site (int32_t(int) is int itself here)"""
    src = strip_cv(source)
    if src == "bool":
        return True
    if src not in NARROW or target not in NARROW:
        return False
    (sb, ss), (tb, ts) = NARROW[src], NARROW[target]
    return (ss == ts and sb <= tb) or (not ss and ts and sb < tb)


BOOL = re.compile(r"^\((bvu[lg][te]|bvs[lg][te]|=|not|and|or|=>|bvumul_noovfl)\s")


def is_bool(term):
    """whether a translated term is a condition, not a word"""
    return bool(BOOL.match(term))


def as_bool(term):
    """a word read as a condition, as C++ reads it: not zero"""
    return term if is_bool(term) else "(not (= %s %s))" % (term, ZERO)


def bound_line(F, fn_name, base):
    """the `bound` line of a pointer named `base` in this function, or None"""
    key = "%s.%s" % (fn_name, base)
    if key in F["bound"]:
        return F["bound"][key]
    return F["bound"].get(base)


# the casts that keep a pointer's address and its element type
KEEPS_ADDRESS = ("NoOp", "ArrayToPointerDecay", "LValueToRValue")


def extent_of(qt):
    """the count of a built-in array type's elements, its first dimension, as the queries write it: `T[2]` 2, `T[N]`
    N, `T[2][3]` 2 (two rows of three), `T *[3]` 3 (three pointers), `const T[5]` 5; None for a type that is no array
    and for one whose declarator the tool does not read: a pointer to an array (`T (*)[3]`, one array, or many where it
    was made from a two-dimensional one), an array of pointers to arrays (`T (*[3])[4]`), a type
    holding parentheses or brackets before its dimensions (DESIGN 1337, fix round 8: the last bracket was read, so
    `T[2][3]` held 3 and `T (*)[3]` 3); a reference to an array names that array (`T (&)[4]` 4)"""
    t = (qt or "").strip()
    dims = []
    while t.endswith("]"):
        depth, i = 0, len(t) - 1
        while i >= 0:
            depth += {"]": 1, "[": -1}.get(t[i], 0)
            if depth == 0:
                break
            i -= 1
        if i < 0:
            return None
        dims.insert(0, t[i + 1:-1])
        t = t[:i].rstrip()
    t = re.sub(r"\s*\(\s*&{1,2}\s*\)$", "", t)  # a reference to the array: the array itself
    if not dims or re.search(r"[()\[\]]", t):
        return None
    e = dims[0].replace(" ", "")
    if re.fullmatch(r"\d+", e):
        return "(_ bv%d %d)" % (int(e), BITS)
    if e == "N":
        return "N"
    raise Untranslatable("an array of %s elements" % (e or "unknown"))


def address_of(n, untyped=False):
    """a pointer expression under the casts that keep its address and element type, and its parentheses; under a
    cast to `void*` too where the region counts in T (`untyped`)"""
    x = n
    while True:
        k = x.get("kind")
        kids = _kids(x)
        if k == "ParenExpr" and kids:
            x = kids[0]
        elif k == "ImplicitCastExpr" and kids and x.get("castKind") in KEEPS_ADDRESS:
            x = kids[0]
        elif untyped and k in ("CXXStaticCastExpr", "CStyleCastExpr") and kids \
                and re.match(r"^(const )?void \*$", qual(x)):
            x = kids[0]
        else:
            return x


def region_of(fn, n, untyped=False, depth=0):
    """the count of elements from the start of what a pointer or an array expression addresses (DESIGN 1337, fix round
    7: every built-in index, pointer step and region was checked against N, the slots, whatever it addressed):
    - an array (a local's, a member's): its declared extent; the slots' bytes (`_raw`, N * sizeof(T) bytes) are N
      elements where a region counts in T (`untyped`);
    - `data()` and `begin()` of this object, or of another of the class at the same N: N, the slots;
    - a pointer a `bound` line names, while nothing writes the pointer: the line's count;
    - a local pointer made once from one of these and never written: its initialiser's;
    anything else is untranslated until a `bound` line names it. Implicit casts that keep the address and the element
    type are passed; an explicit cast only to `void*` where the region counts in T (`untyped`)."""
    x = address_of(n, untyped)
    k = x.get("kind")
    shown = (text(fn.src, x) or k).replace(" ", "")
    qt = qual(x)
    if k == "DeclRefExpr" and x.get("referencedDecl", {}).get("id") in fn.decls \
            and fn.decls[x["referencedDecl"]["id"]].get("kind") == "VarDecl" and is_reference(qual(fn.decls[x["referencedDecl"]["id"]])):
        # a local reference: what its initializer addresses, never its declared type, which a cast may give to less
        # (`T (&r)[8] = reinterpret_cast<T (&)[8]>(two)`; DESIGN 1337, fix round 8); a parameter's is the caller's
        # array of that type, the language's rule
        init = _kids(fn.decls[x["referencedDecl"]["id"]])
        if not init or depth > 8:
            raise Untranslatable("%s, a reference whose initializer the tool does not read" % shown)
        return region_of(fn, init[0], untyped, depth + 1)
    if k in ("DeclRefExpr", "MemberExpr"):
        if untyped and re.match(r"^(const )?unsigned char\s*\[N \* sizeof\(T\)\]$", qt):
            return "N"
        ext = extent_of(qt)
        if ext is not None:
            return ext
    if k == "BinaryOperator" and x.get("opcode") == "+" and len(_kids(x)) == 2:
        # a step from a region's start: what is left of it past the step (the step's own site checks it stays within)
        r, step = region_of(fn, _kids(x)[0], untyped, depth + 1), fn.tr(_kids(x)[1])
        return "(ite (bvule %s %s) (bvsub %s %s) %s)" % (step, r, r, step, ZERO)
    if k in MEMBER:
        # a member of this whose type the template leaves dependent (a member of a dependent base): a `bound` line
        # names its extent
        b = _member_base(x)
        if b is None or b.get("kind") == "CXXThisExpr":
            line = bound_line(fn.F, fn.name, member_name(x))
            if line is not None:
                return line
    if k in CALLS and not args_of(x) and call_name(x) in ("data", "begin"):
        if through_this(x):
            return "N"
        b = _member_base(_callee_node(x))
        if b is not None and same_class(fn, qual(b)):
            return "N"
    if k == "DeclRefExpr":
        rid = x.get("referencedDecl", {}).get("id")
        uses = [u for (key, u) in fn.uses.values() if key == fn.keys.get(rid)] if rid in fn.keys else []
        if any(u != "ro" for u in uses):
            raise Untranslatable("%s, a pointer written or given away after its declaration (its region may be another)"
                                 % shown)
        line = bound_line(fn.F, fn.name, x.get("referencedDecl", {}).get("name"))
        if line is not None:
            return line
        made = fn.regions.get(fn.keys.get(rid))
        if isinstance(made, str):
            return made  # a local pointer's region, read where its initialiser ran
        if made is not None:
            raise Untranslatable("%s, a pointer made from %s" % (shown, made))
    raise Untranslatable("an index or a step into %s, a region the facts do not bound (a `bound` line names one)"
                         % shown)


PTR = re.compile(r"^(this->)?(data|begin|end)\(\)$|^p$|^pos$|^(\w+)\.(data|begin)\(\)$")


def asserted(fn, s):
    """the condition of an assert(cond && "text") statement, translated, or None"""
    for x in _all(s, "BinaryOperator"):
        parts = [y for y in x.get("inner", []) if isinstance(y, dict)]
        if x.get("opcode") == "&&" and len(parts) == 2 and strip(parts[1]).get("kind") == "StringLiteral":
            # the assert macro's own call, by the reserved name of the C library's function it calls (DESIGN 1337, fix
            # round 8: any call whose dump held `__assert`, a string argument "__assert" of a function that returns
            # included)
            if not any(call_name(c) in ASSERT_CALLS for c in _all(s, "CallExpr")):
                return None
            return fn.cond(parts[0]) or None
    return None


def json_text(n):
    import json
    return json.dumps(n)


def changes_this(fn, n):
    """whether n calls a function the facts say changes the size (through this, or a function that changes a size
    through another object, which may be this one), or stores the size; the calls read from the syntax tree, so that a
    call through a pointer (`p->f()`, `(*p).f()`) counts as one through another object (DESIGN 1337, fix round 6: the
    text's pattern took none of them for a call)"""
    F = fn.F
    for c in [x for x in _walk_code(n, []) if x.get("kind") in CALLS]:
        name = call_name(c)
        if not name:
            continue
        named = name in F["size"] or bool(F["mutating"] and F["mutating"].match(name))
        if through_this(c) and named:
            return True
        # a call through another object that changes its size: that object may be this one
        if not through_this(c) and (named or name in fn.changes):
            return True
    return any(own_stored(fn, x) is not None for x in _walk_code(n, []) if x.get("kind") == "BinaryOperator")


def mutates(fn, n):
    """whether a statement or loop may change size(): a call that changes it, and any code that runs where this
    object's size may change unseen (a lambda whose body changes it was made, or *this was given away; DESIGN 1337,
    fix round 6)"""
    F = fn.F
    for c in [x for x in _walk_code(n, []) if x.get("kind") in CALLS]:
        name = call_name(c)
        if not name:
            continue
        named = name in F["size"] or bool(F["mutating"] and F["mutating"].match(name))
        if through_this(c) and named:
            return True
        # a call through another object that changes its size: that object may be this one
        if not through_this(c) and (named or name in fn.changes):
            return True
    return (fn.this_unseen or this_given(fn, n)) and runs_code(fn, n)


def ends(fn, s):
    """whether a statement never goes on past itself: a throw, a return, a call the facts name noreturn"""
    s = strip(s)
    if s.get("kind") == "CompoundStmt":
        items = [x for x in s.get("inner", []) if isinstance(x, dict)]
        return bool(items) and ends(fn, items[-1])
    if s.get("kind") in ("CXXThrowExpr", "ReturnStmt"):
        return True
    if s.get("kind") == "CXXCatchStmt":
        body = [x for x in s.get("inner", []) if isinstance(x, dict) and x.get("kind") == "CompoundStmt"]
        return bool(body) and ends(fn, body[0])
    if s.get("kind") in ("CallExpr", "CXXMemberCallExpr"):
        return callee(fn.src, s)[1] in fn.F["noreturn"]
    return False


def subst(smt, vals):
    """a fact's text with {name} placeholders and bare variable names replaced"""
    smt = re.sub(r"\{(\w+)\}", lambda m: vals["{%s}" % m.group(1)], smt)
    return re.sub(r"(?<![\w#{])([A-Za-z_]\w*)", lambda m: vals.get(m.group(1), m.group(1)), smt)


def given(fn, key, ctx, out, line, how):
    """an assume fact of the function about `key` holds of the value it was just given (DESIGN 1574): each fact naming
    it, with every name the fact holds read at its value here, joins this path's context (an if's arm carries it on
    past the join as what the arm learned), and the context with it must keep a model: a fact false of what the tool
    translated would make every later site of the path hold of nothing, so that is an S8 of its own, never a pass"""
    for a in fn.assumes:
        names = set(re.findall(r"(?<![\w#{])([A-Za-z_]\w*)", a))
        if key not in names:
            continue
        fact = subst(a, {x: fn.env[x] for x in names if x in fn.env})
        ctx.append(fact)
        out.append({"line": line, "fn": fn.name, "text": "assume %s at %s %s" % (fn.name, how, fn.cname.get(key, key)),
                    "what": "an assume fact applied to the value given there", "ctx": list(ctx) + list(fn.facts),
                    "ob": "(= (_ bv0 %d) (_ bv0 %d))" % (BITS, BITS), "free": sorted(fn.free), "given": True})


def top_call(s):
    """the call a statement makes at its top (a call statement, `return f(...)`, `x = f(...)`, a declaration's
    initialiser), or None"""
    s = strip(s)
    k = s.get("kind")
    items = [x for x in s.get("inner", []) if isinstance(x, dict)]
    if k in ("ReturnStmt", "ExprWithCleanups") and items:
        return top_call(items[0])
    if k == "DeclStmt" and items and items[0].get("kind") == "VarDecl":
        init = [x for x in items[0].get("inner", []) if isinstance(x, dict)]
        return top_call(init[0]) if init else None
    if k in ("CallExpr", "CXXMemberCallExpr"):
        return s
    return None


# the casts whose result, an lvalue or an xvalue, is the object itself
SAME_OBJECT = ("NoOp", "DerivedToBase", "UncheckedDerivedToBase", "BaseToDerived")
# the data member that holds the size (own_stored's store, this_use's alias)
SIZE_MEMBER = "_size"
# the calls through another object that leave its size as it was
READ_ONLY = {"size", "empty", "data", "begin", "end", "cbegin", "cend", "rbegin", "rend", "front", "back", "at", "find",
             "rfind", "substr", "starts_with", "ends_with", "compare", "first", "last", "subspan", "as_span",
             "as_string_view", "capacity"}


def made_with_count(fn, d):
    """the size of a local vector made with a count (`vector<X> v(n)`, std's or sgcl's, never braces): n translated,
    or None"""
    if d.get("kind") != "VarDecl" or lib_type(qual(d))[1] != "vector" or is_reference(qual(d)):
        return None
    init = [x for x in d.get("inner", []) if isinstance(x, dict)]
    init = strip(init[0]) if init else {}
    if init.get("kind") != "CXXConstructExpr" or init.get("list"):
        return None
    args = [x for x in init.get("inner", []) if isinstance(x, dict) and x.get("kind") != "CXXDefaultArgExpr"]
    if len(args) != 1:
        return None
    try:
        return fn.tr(args[0])
    except Untranslatable:
        return None


# ----------------------------------------------------------------------------- where an object may change unseen
# (DESIGN 1337, fix round 6): another object's size is kept from one read to the next only while nothing may have
# changed it. An object of the function's own (a local or a parameter by value) changes only through a use of its name:
# each use is read as one that changes nothing (ro), one whose change ends with its statement (plain: the object of a
# member call or of an assignment, or an argument of a member call of another container, the call a statement of its
# own), one that may leave a way to it behind (escape: a reference or a pointer bound to it, an argument of a call, its
# address, a use in a lambda's body, which runs at a later call), or a write of a scalar (write). From an escaping use
# on, the object is like one the function does not own (a reference's, a pointer's, a member's, a global's): it may
# change at any code that runs. Code runs at a call, an operator of a class, a constructor, new and delete, a co_await,
# and at the end of braces holding an object of a class (its destructor); a read-only member call, an index into a
# container, a call the facts name `keeps` and a few casts of the standard (std::move, std::forward, std::addressof) run
# none that changes a size.

MEMBER = ("MemberExpr", "CXXDependentScopeMemberExpr", "UnresolvedMemberExpr")
CALLS = ("CallExpr", "CXXMemberCallExpr")
CONSTRUCTS = ("CXXConstructExpr", "CXXTemporaryObjectExpr")
PASS_UP = ("ParenExpr", "MaterializeTemporaryExpr", "ExprWithCleanups", "CXXBindTemporaryExpr")
ASSIGN_OPS = {"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>="}
COMPARE_OPS = {"==", "!=", "<", "<=", ">", ">=", "<=>"}
# the standard's and the library's containers and views: their members do not keep `this` past a call, their operator[]
# reads an element (a map's would insert one: not among them), their copy leaves the source as it was
CONTAINERS = {"vector", "basic_string", "string", "string_view", "basic_string_view", "span", "array", "deque",
              "inplace_vector", "slice", "string_slice", "initializer_list", "list", "forward_list"}
INDEXABLE = {"vector", "basic_string", "string", "string_view", "basic_string_view", "span", "array", "deque",
             "inplace_vector", "slice", "string_slice"}
# views, whose constructors and copies run no code of the program
VIEWS = {"string_view", "basic_string_view", "span", "initializer_list", "slice", "string_slice"}
# the standard's text types (and the library's), whose find gives npos or a position within the size (lib_type's
# names; `slice` only of `const char`)
TEXT_NAMES = {"basic_string", "string", "basic_string_view", "string_view", "string_slice"}
# a needle of one character: find gives a position below the size
CHAR_TYPES = {"char", "signed char", "unsigned char", "wchar_t", "char8_t", "char16_t", "char32_t"}
# the C library's functions the assert macro calls, names reserved to the implementation
ASSERT_CALLS = {"__assert_rtn", "__assert_fail", "__assert", "__assert2", "__assert_func", "_assert", "_wassert"}
PURE_STD = {"move", "forward", "addressof", "is_constant_evaluated", "launder", "as_const", "to_underlying"}
# the built-in arithmetic types, as the compiler resolves a type (qual()): every alias (size_t, int32_t, size_type) is
# one of these there (DESIGN 1337, fix round 8: the names `size_type`, `difference_type`, `int32_t` were read as
# numbers whatever they named)
SCALAR = re.compile(r"^(bool|char|wchar_t|char8_t|char16_t|char32_t|float|double|long double|short|int|long|long long|"
                    r"unsigned char|signed char|unsigned short|unsigned int|unsigned long|unsigned long long)$")
# a type of the standard's or the library's namespace, its own name and its template arguments, nothing after them
# (no nested type): `std::vector<int>`, `sgcl::slice<const char>`; libc++'s and sgcl's inline namespaces are not
# printed, but are read if they are
LIB = re.compile(r"^(?:::)?(std|sgcl)::(?:(?:__\w+|v\d+)::)?(\w+)(<.*>)?$")
# names the queries give themselves: a parameter of the function may not take one
RESERVED = re.compile(r"^(s|N|sz|[src]\d+)$|_size\d+$|_\d+$|_exit$|__")


def qual(n, field="type"):
    """a node's type as the compiler resolves it: through an alias or a typedef (`using ref = std::vector<int>&`), so
    that a reference, a pointer or a const hidden by a name is seen (DESIGN 1337, fix round 7), never a spelling that
    lost a namespace (resolved(), package 1663)"""
    t = (n or {}).get(field, {})
    return resolved(t if isinstance(t, dict) else {})


# the signed integer types trs reads, by the type the compiler resolves, with their bits (DESIGN 1574): at most 32, so
# that no sum or difference of a few of them, nor a negation, wraps a 64-bit word
SIGNED_WIDTH = {"int": 32, "short": 16, "signed char": 8}


def signed_width(qt):
    """the bits of a signed integer type trs reads, or None"""
    return SIGNED_WIDTH.get(strip_cv(qt))


def strip_cv(qt):
    """a type without its outer const and volatile and a reference's `&` (a reference names its object)"""
    t = re.sub(r"\s*&{1,2}\s*$", "", (qt or "").strip())
    t = re.sub(r"^((const|volatile)\s+)+", "", t)
    return re.sub(r"(\s+(const|volatile))+$", "", t).strip()


def lib_type(qt):
    """(namespace, name) of a type of the standard's or the library's, read from its spelling with its namespace
    (`const std::vector<int> &` -> (std, vector)); ("", "") for any other: a class of the program named like one in its
    own namespace (`app::span<int>`), a name without its namespace, a nested type (`std::vector<int>::iterator`), a
    pointer (DESIGN 1337, fix round 8: every namespace was dropped, so `app::span` was a view and
    `std::vector<int>::iterator` a container). A type is read as the compiler resolves it (qual()): a name the code
    writes without its namespace is printed with it there, but for a template's dependent type, printed as written"""
    t = strip_cv(qt)
    m = LIB.match(t)
    if not m:
        return ("", "")
    args = m.group(3)
    if args:
        depth = 0
        for i, ch in enumerate(args):
            depth += {"<": 1, ">": -1}.get(ch, 0)
            if depth == 0 and i != len(args) - 1:
                return ("", "")
    if m.group(2) == "slice" and (args or "").replace(" ", "") != "<constchar>":
        return (m.group(1), "slice")
    return (m.group(1), "string_slice" if m.group(2) == "slice" else m.group(2))


def class_is_lib(fn):
    """whether the class of the facts is a container of the library's: its header in sgcl/, its name one of CONTAINERS
    (fix round 8: the filter's name alone was read)"""
    return fn.ns.startswith("sgcl") and fn.cls in CONTAINERS


def indexable(fn, qt):
    """whether an object of this type has an operator[] that reads an element and runs no code of the program: a
    container or view of the standard's or the library's (a map's inserts: not among them), or this object where its
    class is the library's"""
    return lib_type(qt)[1] in INDEXABLE or (class_is_lib(fn) and same_class(fn, qt))


def lib_like(fn, qt):
    """a container of the standard's or the library's by its type, or an object of this class where the class is one
    of the library's containers (class_is_lib, same_class)"""
    return lib_object(qt) or (class_is_lib(fn) and same_class(fn, qt))


def lib_object(qt):
    """whether a type is a container of the standard's or the library's (CONTAINERS), by its name and namespace"""
    return lib_type(qt)[1] in CONTAINERS


def is_scalar(qt):
    """whether a type, as the compiler resolves it (qual()), is a number or a pointer: no object of a class"""
    t = strip_cv(qt) if not re.search(r"&\s*$", qt or "") else ""
    return t.endswith("*") or bool(SCALAR.match(t))


def is_number(qt):
    """whether a type, as the compiler resolves it, is a built-in arithmetic type (no pointer, no class)"""
    return not re.search(r"&\s*$", qt or "") and bool(SCALAR.match(strip_cv(qt)))


def is_reference(qt):
    """whether a declaration's type is a reference: `T &`, `T &&`, or a reference to an array or a function written in
    parentheses (`T (&)[4]`)"""
    return bool(re.search(r"&\s*$", qt or "") or re.search(r"\(\s*&{1,2}\s*\)", qt or ""))


def header_namespace(path):
    """the namespace of a header of the tree by its directory (RULES: a directory is a namespace, sgcl/core flat in
    sgcl): `sgcl/math/money.h` -> sgcl::math; "" outside sgcl/"""
    parts = (path or "").split("/")[:-1]
    if not parts or parts[0] != "sgcl":
        return ""
    return "::".join(["sgcl"] + [p for p in parts[1:] if p != "core"])


def same_class(fn, qt):
    """whether a type is the class of the facts (their first filter) at this N, as the compiler resolves it: the class
    template's name, unqualified or with its header's namespace, with two arguments, the second `N` (the injected
    class name `tiny` is printed `tiny<T, N>`); a pointer, another N (`tiny<T, M>`), another namespace's class of that
    name (`other::tiny<T, N>`), a type holding it (`std::vector<tiny<T, N>>`), a first argument holding a comma or a
    bracket (`tiny<std::pair<A, B>, N>`, read as no such type: weaker) are not (DESIGN 1337, fix round 8: any type naming
    the class anywhere was)"""
    ns = r"(?:(?:::)?%s::)?" % re.escape(fn.ns) if fn.ns else ""
    if not re.fullmatch(r"%s%s<\s*[^<>,\[\]()]+\s*,\s*N\s*>" % (ns, re.escape(fn.cls)), strip_cv(qt)) \
            or re.search(r"&\s*$", strip_cv(qt)):
        return False
    # an unqualified spelling where a using-declaration names another namespace's class of the name (`using
    # other::tiny;` in a block makes `tiny<T, N>` that class): not the class, weaker (package 1663)
    unqualified = not strip_cv(qt).lstrip(":").startswith(fn.ns + "::") if fn.ns else True
    return not (unqualified and any(u.rsplit("::", 1)[-1] == fn.cls and u.lstrip(":").rsplit("::", 1)[0] != fn.ns
                                    for u in USING_NAMES if "::" in u))


def _stripped(n):
    """a node under its implicit casts and parentheses"""
    while isinstance(n, dict) and n.get("kind") in ("ImplicitCastExpr", "ParenExpr") and _kids(n):
        n = _kids(n)[0]
    return n


def _callee_node(call):
    kids = _kids(call)
    return _stripped(kids[0]) if kids else None


def _member_base(m):
    """the object of a member expression, under its implicit casts, its parentheses and a `*`; None where it is
    implicit (this)"""
    kids = _kids(m)
    if not kids:
        return None
    b = _stripped(kids[0])
    while b.get("kind") == "UnaryOperator" and b.get("opcode") == "*" and _kids(b):
        b = _stripped(_kids(b)[0])
    return b


# the source text of the body being read: the compiler writes no name into an UnresolvedMemberExpr (a call of a
# member template of this class with dependent arguments), so its name is read from its text
_SRC = [""]


def member_name(m):
    nm = m.get("name") if m.get("kind") in ("MemberExpr", "UnresolvedMemberExpr") else m.get("member")
    if not nm and m.get("kind") == "UnresolvedMemberExpr":
        t = re.sub(r"<[^<>]*>$", "", (text(_SRC[0], m) or "").replace(" ", ""))
        hit = re.search(r"(\w+)$", t)
        nm = hit.group(1) if hit else None
    return nm


def call_name(call):
    """the name of the function a call calls (a member's, a free function's), or None"""
    c = _callee_node(call)
    if c is None:
        return None
    k = c.get("kind")
    if k in MEMBER:
        return member_name(c)
    if k == "DeclRefExpr":
        return c.get("referencedDecl", {}).get("name")
    if k in ("UnresolvedLookupExpr",):
        return c.get("name")
    return None


def through_this(call):
    """whether a call is made on this object (a member called on `this`, implicitly or not) or is a free function's;
    False for a member call on another object (`o.f()`, `p->f()`, `(*p).f()`)"""
    c = _callee_node(call)
    if c is None or c.get("kind") not in MEMBER:
        return True
    b = _member_base(c)
    return b is None or b.get("kind") == "CXXThisExpr"


def operator_of(call):
    """the operator an operator call calls: `[]`, `=`, `==`, ..."""
    c = _callee_node(call)
    nm = (c or {}).get("referencedDecl", {}).get("name") or (c or {}).get("name") or ""
    return nm[len("operator"):] if nm.startswith("operator") else nm


def ctor_params(c):
    """the parameter types of the constructor a construction calls, from its type"""
    t = qual(c, "ctorType")
    i = t.find("(")
    if i < 0:
        return []
    depth, cur, out = 0, "", []
    for ch in t[i + 1:]:
        if ch in "(<[":
            depth += 1
        elif ch in ")>]":
            if depth == 0:
                break
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def by_value(pt):
    """whether a parameter of this type takes its argument as a copy"""
    return not re.search(r"&\s*$", pt or "") and bool(pt)


def _discarded(P, j):
    """whether the expression P[j] is a statement of its own: its value read by nothing"""
    i = j - 1
    child = P[j]
    while i >= 0 and P[i].get("kind") in ("ExprWithCleanups", "ParenExpr", "ImplicitCastExpr"):
        child, i = P[i], i - 1
    if i < 0:
        return False
    h = P[i]
    k = h.get("kind")
    if k == "CStyleCastExpr" and h.get("type", {}).get("qualType") == "void":
        return _discarded(P, i)
    if k in ("CompoundStmt", "CaseStmt", "DefaultStmt", "LabelStmt", "AttributedStmt"):
        return True
    kids = [x for x in h.get("inner", []) if isinstance(x, dict)]
    if k == "IfStmt":
        try:
            parts = if_parts(h)
        except proof_ast.Refused:
            return False
        return child is parts[3] or child is parts[4]
    if k == "ForStmt":
        return len(kids) > 4 and (child is kids[3] or child is kids[4])
    if k in ("WhileStmt", "CXXForRangeStmt"):
        return bool(kids) and child is kids[-1]
    if k == "DoStmt":
        return bool(kids) and child is kids[0]
    return False


def _in_lambda(P):
    """whether a node lies in a lambda's body (which runs when the lambda is called), not in its captures"""
    for j, x in enumerate(P):
        if x.get("kind") == "LambdaExpr" and j + 1 < len(P):
            kids = _kids(x)
            nxt = P[j + 1]
            if (kids and nxt is kids[-1]) or nxt.get("kind") == "CXXRecordDecl":
                return True
    return False


def name_use(fn, d, P, decl):
    """how one use of a declaration of the function may change what it names: ro (it does not), plain (the change
    ends with the use's statement), escape (a way to it may stay behind) or write (a scalar written)"""
    c = _name_use(fn, d, P, decl)
    if c != "ro" and decl.get("name") and fn.keys.get(decl.get("id")) in fn.const \
            and (is_scalar(qual(decl)) or lib_like(fn, qual(decl))):
        # a const object does not change (a change of one is undefined); a class of the program may hold a mutable
        # member its const members change (DESIGN 1337, fix round 7: every const object was read so)
        return "ro"
    return c


def _name_use(fn, d, P, decl):
    dt = qual(decl)
    lam = _in_lambda(P)
    child, i = d, len(P) - 1
    decayed = False
    while i >= 0:
        p = P[i]
        k = p.get("kind")
        if k == "ImplicitCastExpr":
            if p.get("castKind") == "LValueToRValue" and not decayed:
                return "ro"  # its value is read
            if p.get("castKind") in ("ArrayToPointerDecay", "FunctionToPointerDecay"):
                decayed = True  # a pointer to it from here on, never a copy of it
            child, i = p, i - 1
            continue
        if k in PASS_UP or (k == "ConditionalOperator" and _kids(p) and _kids(p)[0] is not child) \
                or (k == "BinaryOperator" and p.get("opcode") == "," and _kids(p) and _kids(p)[-1] is child) \
                or (k in ("CXXStaticCastExpr", "CXXFunctionalCastExpr", "CStyleCastExpr") and not decayed
                    and p.get("valueCategory") in ("lvalue", "xvalue") and p.get("castKind") in SAME_OBJECT):
            # the object itself goes on up: a branch of ?:, the right side of a comma, a cast to a reference of its
            # own class or a base (an lvalue or an xvalue: the compiler gives an expression no reference type), judged
            # by what is then done with it (DESIGN 1337, fix round 7: `(x, v).clear()` read as a use of the comma
            # alone, `static_cast<std::vector<int>&>(v).clear()` as a copy)
            child, i = p, i - 1
            continue
        break
    if i < 0:
        return "escape"
    p = P[i]
    k = p.get("kind")
    kids = _kids(p)
    pos = next((j for j, x in enumerate(kids) if x is child), -1)
    if decayed and not (k == "ArraySubscriptExpr" and pos == 0):
        return "escape"  # a pointer to an array kept, given or stepped: a way to it stays (DESIGN 1337, fix round 7)
    if k in MEMBER and pos == 0:
        j = i - 1
        while j >= 0 and P[j].get("kind") in ("ImplicitCastExpr", "ParenExpr"):
            j -= 1
        if j >= 0 and P[j].get("kind") in CALLS and _callee_node(P[j]) is p:
            if member_name(p) in READ_ONLY:
                return "ro"
            if (member_name(p) or "").startswith("operator ") and lib_type(qual(P[j]))[1] in VIEWS \
                    and lib_like(fn, dt):
                return "ro"  # a container's conversion to a view (the call's type, fix round 8): a view changes no size
            if not lam and _discarded(P, j) and lib_like(fn, dt):
                return "plain"
        return "escape"  # a member called whose result may hold it, a field of it
    if k == "ArraySubscriptExpr":
        return "ro"
    if k == "CXXOperatorCallExpr":
        op = operator_of(p)
        if op == "[]" and pos == 1:
            return "ro" if indexable(fn, dt) else "escape"
        if op in ASSIGN_OPS and pos == 1:
            return "plain" if not lam and _discarded(P, i) and lib_like(fn, dt) else "escape"
        if op == "=" and pos == 2 and lib_like(fn, dt):
            return "ro"  # the source of a copy
        if op in COMPARE_OPS and lib_like(fn, dt):
            return "ro"
        return "escape"
    if k in CONSTRUCTS:
        params = ctor_params(p)
        pt = params[pos] if 0 <= pos < len(params) else ""
        # a container of the standard's or the library's made from another one's const reference: the constructor, the
        # library's, reads the source. A parameter by value is not read from the constructor's type, which prints a
        # parameter as written, an alias hiding a reference (fix round 8); a number given by value is read above, at its
        # conversion to a value
        if len(kids) == 1 and re.match(r"^const ", pt) and re.search(r"[^&]&$", pt) and lib_like(fn, qual(p)) \
                and lib_like(fn, dt):
            return "ro"
        return "escape"
    if k in CALLS and pos >= 1:
        callee = _callee_node(p)
        if callee is not None and callee.get("kind") in MEMBER and not lam and _discarded(P, i):
            b = _member_base(callee)
            if b is not None and lib_like(fn, qual(b)) and lib_like(fn, dt):
                return "plain"  # w.swap(v): a member of another container, which keeps nothing of v
        if p.get("type", {}).get("qualType") == "<dependent type>" or (callee or {}).get("kind") in (
                "UnresolvedLookupExpr", "UnresolvedMemberExpr", "CXXDependentScopeMemberExpr"):
            # a template's call of a member of this class (through this, or a static one) whose every overload takes
            # there a number or a container by value: a copy. Not a free function's (argument-dependent lookup may find
            # one the dumps do not hold), not a parameter of a dependent type (`T`, `typename X::ref`: a reference once
            # instantiated) (fix round 8)
            over = fn.ptypes.get(call_name(p) or "", [])
            ck = (callee or {}).get("kind")
            mb = _member_base(callee) if ck in MEMBER else None
            mine = (ck in MEMBER and (mb is None or mb.get("kind") == "CXXThisExpr")) or (
                ck == "DeclRefExpr" and callee.get("referencedDecl", {}).get("kind") == "CXXMethodDecl")
            if mine and over and all(len(o) >= pos and by_value(o[pos - 1]) and (is_scalar(o[pos - 1])
                                                                                or lib_like(fn, o[pos - 1]))
                                     for o in over) and (is_scalar(dt) or lib_like(fn, dt)):
                return "ro"
        return "escape"
    if k == "VarDecl":
        if (p.get("name") or "").startswith("__range") and i >= 2 and P[i - 1].get("kind") == "DeclStmt" \
                and P[i - 2].get("kind") == "CXXForRangeStmt":
            return "ro"  # a range-for's range: the reference serves begin() and end() alone
        vt = qual(p)
        if re.search(r"[&*]\s*$", vt) or re.search(r"\(\s*[&*]", vt):
            return "escape"
        # a variable made from it: a copy, which reads it, where it is a number or a container of the standard's or the
        # library's; a template's copy of a class of the program may keep its source's address (fix round 7); the
        # variable's own type a number, such a container or `auto` (never a reference): a dependent one (`T`,
        # `decltype(auto)`, `typename X::ref`) may be a reference once instantiated (fix round 8)
        known = is_scalar(vt) or lib_like(fn, vt) or re.fullmatch(r"(const )?auto", vt.strip())
        return "ro" if known and (is_scalar(dt) or lib_like(fn, dt)) else "escape"
    if k == "UnaryOperator":
        op = p.get("opcode")
        if op in ("++", "--"):
            return "write"
        return "escape" if op == "&" else "ro"
    if k == "BinaryOperator":
        if p.get("opcode") in (".*", "->*"):
            return "escape"  # a member reached by a pointer to member: a member function called, a field written
        return "write" if p.get("opcode") == "=" and pos == 0 else "ro"
    if k == "CompoundAssignOperator":
        return "write" if pos == 0 else "ro"
    if k == "LambdaExpr":
        return "ro"  # a capture: what the body does with it is judged at each use there
    if k == "ReturnStmt":
        return "escape" if lam else "ro"
    if k in ("UnaryExprOrTypeTraitExpr", "CXXThrowExpr", "CXXNoexceptExpr", "IfStmt", "WhileStmt", "DoStmt", "ForStmt",
             "SwitchStmt"):
        return "ro"
    if k in ("CXXStaticCastExpr", "CXXFunctionalCastExpr", "CStyleCastExpr"):
        # the compiler gives an expression no reference type, it records the value category: an lvalue or an xvalue
        # is the object itself under another type (a change or a move through it), a prvalue a copy of its value
        # (DESIGN 1337, fix round 7: the type's `&` was read, which no expression's type has); one of another kind
        # (a template's dependent cast, a reinterpretation) may change it
        return "ro" if p.get("valueCategory") == "prvalue" and not decayed else "escape"
    if k in ("CXXUnresolvedConstructExpr", "ParenListExpr", "InitListExpr"):
        return "ro" if is_scalar(dt) and is_scalar(qual(p)) else "escape"
    return "escape"


def this_use(fn, t, P):
    """how one `this` may let this object change unseen: ro (a member reached through it, a comparison, a return, a
    capture whose body is judged on its own), escape (*this bound to a reference, given to a call, assigned) or alias
    (the size member written other than by a store of its own statement, its address taken, a reference bound to it:
    the size may change at any statement from here on)"""
    child, i = t, len(P) - 1
    while i >= 0:
        p = P[i]
        k = p.get("kind")
        if k in ("ImplicitCastExpr",) + PASS_UP or (k == "UnaryOperator" and p.get("opcode") == "*") \
                or (k == "ConditionalOperator" and _kids(p) and _kids(p)[0] is not child) \
                or (k == "BinaryOperator" and p.get("opcode") == "," and _kids(p) and _kids(p)[-1] is child):
            child, i = p, i - 1
            continue
        break
    if i < 0:
        return "escape"
    p = P[i]
    k = p.get("kind")
    kids = _kids(p)
    pos = next((j for j, x in enumerate(kids) if x is child), -1)
    if k in MEMBER and pos == 0:
        if member_name(p) != SIZE_MEMBER:
            return "ro"  # a member call is judged by its name (the facts' calls); another data member is no size
        # the size member is judged as a name is (DESIGN 1337, fix round 7: `size_type& n = _size; n = 0;` changed the
        # size unseen): read, or stored by a statement of its own (a stored size), or aliased
        use = _name_use(fn, p, P[:i], {"type": p.get("type", {})})
        if use == "ro":
            return "ro"
        for j in range(i - 1, -1, -1):
            q = P[j]
            if q.get("kind") in ("ImplicitCastExpr", "ParenExpr"):
                continue
            if q.get("kind") == "BinaryOperator" and q.get("opcode") == "=" and _kids(q) and _stripped(_kids(q)[0]) is p \
                    and own_stored(fn, q) is not None and _discarded(P[:j + 1], j):
                return "ro"
            break
        return "alias"
    if k == "BinaryOperator" and p.get("opcode") in COMPARE_OPS:
        return "ro"
    if k == "LambdaExpr" or (k == "ReturnStmt" and not _in_lambda(P)):
        return "ro"
    if k == "VarDecl" and (p.get("name") or "").startswith("__range") and i >= 2 \
            and P[i - 1].get("kind") == "DeclStmt" and P[i - 2].get("kind") == "CXXForRangeStmt":
        return "ro"  # a range-for over this object: begin() and end() alone
    if k in CONSTRUCTS:
        params = ctor_params(p)
        pt = params[pos] if 0 <= pos < len(params) else ""
        if len(kids) == 1 and re.match(r"^const ", pt) and re.search(r"[^&]&$", pt) and class_is_lib(fn) \
                and (lib_object(qual(p)) or same_class(fn, qual(p))):
            return "ro"  # a copy of this object, a container of the library's, into one: its constructor reads it (fix
            # round 7: a class of the program's copy may keep its source's address; fix round 8: the class known by its
            # header's namespace and the copy's type, not by the filter's name)
    if k == "CXXOperatorCallExpr" and operator_of(p) in ("[]",) + tuple(COMPARE_OPS) and pos >= 1:
        return "ro"
    return "escape"


def prepare(fn, decl, body):
    """the function's own declarations and every use of them (DESIGN 1337, fix round 6)"""
    params = [p for p in decl.get("inner", []) if isinstance(p, dict) and p.get("kind") == "ParmVarDecl"]
    decls = {}
    for p in params:
        if p.get("id") and p.get("name"):
            decls[p["id"]] = p
            if RESERVED.search(p["name"]):
                raise proof_ast.Refused("%s: a parameter named %s, a name the tool's queries give themselves"
                                        % (fn.name, p["name"]))
            fn.keys[p["id"]] = p["name"]
    stack, order = [body], []
    while stack:
        x = stack.pop()
        if not isinstance(x, dict):
            continue
        if x.get("kind") in ("VarDecl", "ParmVarDecl", "BindingDecl") and x.get("id") and x.get("name") \
                and x["id"] not in decls:
            decls[x["id"]] = x
            order.append(x)
        stack.extend(reversed([y for y in x.get("inner", []) if isinstance(y, dict)]))
    seq = {}
    for x in order:
        seq[x["name"]] = seq.get(x["name"], 0) + 1
        fn.keys[x["id"]] = "%s__%d" % (x["name"], seq[x["name"]])
    for i, x in decls.items():
        key = fn.keys[i]
        fn.cname[key] = x["name"]
        fn.by_name.setdefault(x["name"], []).append(key)
        qt = qual(x)
        # a reference or a pointer, to an array too (`T (&r)[4]`, `T (*q)[3]`): no object of the function's own (fix
        # round 8: the declarator's parentheses were not read)
        ref = bool(re.search(r"[&*]\s*$", qt) or re.search(r"\(\s*[&*]", qt))
        if x.get("kind") != "BindingDecl" and not ref and x.get("storageClass") != "static":
            fn.own.add(key)
        if not ref and qt.startswith("const "):
            fn.const.add(key)
        if x.get("storageClass") == "static" or x.get("tls"):
            fn.static.add(key)
    # every use, by the nodes above it
    stack = [(body, ())]
    while stack:
        x, P = stack.pop()
        k = x.get("kind")
        if k == "DeclRefExpr":
            rid = x.get("referencedDecl", {}).get("id")
            if rid in decls:
                use = name_use(fn, x, P, decls[rid])
                fn.uses[id(x)] = (fn.keys[rid], use)
                if use == "escape":
                    fn.esc_any.add(fn.keys[rid])
                    if is_scalar(qual(decls[rid])):
                        fn.esc_scalars.add(decls[rid]["name"])
        elif k == "CXXThisExpr":
            fn.this_uses[id(x)] = this_use(fn, x, P)
        for y in _kids(x):
            stack.append((y, P + (x,)))
    for lam in _all(body, "LambdaExpr"):
        kids = _kids(lam)
        if kids and kids[-1].get("kind") == "CompoundStmt" and changes_this(fn, kids[-1]):
            fn.lambda_mut.add(id(lam))
    fn.decls = decls
    fn.this_unseen_any = bool(fn.lambda_mut) or any(u == "escape" for u in fn.this_uses.values())
    # the size member's address taken, a reference bound to it, or a write of it other than a store of its own
    # statement: from anywhere in the function, every statement and every read may see another size (weaker before the
    # alias, never wrong) (DESIGN 1337, fix round 7)
    fn.size_alias = any(u == "alias" for u in fn.this_uses.values())


def _walk_code(n, out):
    """the nodes of n a run of n evaluates: a lambda's captures, not its body"""
    stack = [n]
    while stack:
        x = stack.pop()
        if not isinstance(x, dict):
            continue
        out.append(x)
        kids = _kids(x)
        if x.get("kind") == "LambdaExpr":
            kids = [y for y in kids[:-1] if y.get("kind") != "CXXRecordDecl"]
        stack.extend(kids)
    return out


def runs_code(fn, n):
    """whether running n may run code that changes an object it does not name: a call, an operator of a class, a
    constructor, new or delete, a co_await (DESIGN 1337, fix round 6); a read-only member call, an index into a
    container, a construction of a view, a call the facts name `keeps` and std::move and its kind run none"""
    for x in _walk_code(n, []):
        k = x.get("kind")
        if k in CALLS:
            name = call_name(x)
            c = _callee_node(x)
            member = c is not None and c.get("kind") in MEMBER
            if member and name in READ_ONLY and runs_none(fn, x, name):
                continue
            if name in fn.F["keeps"]:
                continue
            if name in fn.F["noreturn"] or name in ASSERT_CALLS:
                continue  # a call that never returns: no read follows it
            if not member and name in PURE_STD and (text(fn.src, c) or "").replace(" ", "").startswith("std::"):
                continue
            if member and (name or "").startswith("operator ") and lib_type(qual(x))[1] in VIEWS \
                    and runs_none(fn, x, None):
                continue  # a container's conversion to a view reads its data and size
            return True
        if k == "CXXOperatorCallExpr":
            kids = _kids(x)
            if operator_of(x) == "[]" and len(kids) > 1 and indexable(fn, qual(_stripped(kids[1]))):
                continue
            return True
        if k in CONSTRUCTS:
            if lib_type(qual(x))[1] in VIEWS:
                continue
            return True
        if k == "CXXUnresolvedConstructExpr" and is_scalar(qual(x)):
            continue
        if k in ("CXXUnresolvedConstructExpr", "CXXNewExpr", "CXXDeleteExpr", "CoawaitExpr", "CoyieldExpr",
                 "DependentCoawaitExpr", "CoreturnStmt"):
            return True
        # a temporary whose destructor runs at the end of the full expression, a member's default initialiser (its
        # expression stands in the class, not here), and an aggregate's or an array's initialisation of a type that
        # may be a class (its members' and elements' constructors, a temporary's destructor in a template, where the
        # compiler marks none) (DESIGN 1337, fix round 7: a temporary's destructor ran unseen)
        if k in ("CXXBindTemporaryExpr", "CXXDefaultInitExpr", "CXXInheritedCtorInitExpr"):
            return True
        if k in ("InitListExpr", "CXXParenListInitExpr") and not _plain_type(qual(x)):
            return True
    return False


def _plain_type(qt):
    """whether a type's objects are made and dropped without code: a number, a pointer, an enum's kind, a view, or an
    array of those"""
    t = qt or ""
    while True:
        u = re.sub(r"\s*\[[^\[\]]*\]\s*$", "", t)
        if u == t:
            break
        t = u
    return is_scalar(t) or lib_type(t)[1] in VIEWS


# the read-only members that compare elements: T's comparison, code of the program, unless the elements are characters
COMPARING = {"find", "rfind", "compare", "starts_with", "ends_with"}


def runs_none(fn, call, name):
    """whether a read-only member call runs no code of the program: a member of the standard's or the library's
    containers (this object's own where the class is one), one that compares elements only on text (DESIGN 1337, fix
    round 7: a read-only name of any class was taken to run no code)"""
    if through_this(call):
        return class_is_lib(fn) and name not in COMPARING
    qt = qual(_member_base(_callee_node(call)))
    if not lib_like(fn, qt):
        return False
    return name not in COMPARING or lib_type(qt)[1] in TEXT_NAMES


def touched(fn, n):
    """the keys of the declarations a use in n may change (plain or escaping), a lambda's body included"""
    return {fn.uses[id(x)][0] for x in _all(n, "DeclRefExpr") if fn.uses.get(id(x), ("", "ro"))[1] in ("plain", "escape")}


def escaping(fn, n):
    """the keys of the declarations an escaping use in n reaches"""
    return {fn.uses[id(x)][0] for x in _all(n, "DeclRefExpr") if fn.uses.get(id(x), ("", "ro"))[1] == "escape"}


def this_given(fn, n):
    """whether n lets this object change unseen: *this given away, or a lambda made whose body changes its size"""
    return any(fn.this_uses.get(id(x)) == "escape" for x in _all(n, "CXXThisExpr")) \
        or any(id(x) in fn.lambda_mut for x in _all(n, "LambdaExpr"))


def before_parts(fn, s):
    """the parts of a statement that run before the change it makes at its top: a stored size's value; a call's
    arguments (and an object it is called on that is no name), the call itself changing what it changes after them;
    the whole statement otherwise"""
    s0 = strip(s)
    stored = own_stored(fn, s0)
    if stored is not None:
        return [stored]
    if s0.get("kind") == "DeclStmt" and len(_kids(s0)) != 1:
        return [s]
    call = top_call(s0)
    if call is None:
        return [s]
    parts = list(args_of(call))
    c = _callee_node(call)
    if c is not None and c.get("kind") in MEMBER:
        b = _member_base(c)
        if b is not None and b.get("kind") not in ("DeclRefExpr", "CXXThisExpr"):
            parts.append(b)
    return parts


def enter(fn, parts):
    """the walk enters an expression made of parts (DESIGN 1337, fix round 6): an object a use there may change, every
    object not kept freely where it runs code, and this object where it may change its size, are read anew at each
    read in it (a read may come after the change: `v[2] = (v.clear(), 1)`); what its uses let escape is escaped from
    here on, and this object's size may change unseen from here on where it gives *this away or makes a lambda that
    changes it"""
    fn.vol_keys = set()
    for x in parts:
        fn.vol_keys |= touched(fn, x)
        fn.escaped |= escaping(fn, x)
        if this_given(fn, x):
            fn.this_unseen = True
    fn.vol_all = any(runs_code(fn, x) for x in parts)
    fn.vol_this = any(mutates(fn, x) for x in parts)
    fn.vol_pivot = None
    if fn.vol_this:
        # one call alone changes the size, its arguments do not: what its arguments and its precondition read comes
        # before the change, so there the size is the one before the expression
        named = [c for x in parts for c in _walk_code(x, []) if c.get("kind") in CALLS and _call_changes(fn, c)]
        if len(named) == 1 and not any(mutates(fn, a) for a in args_of(named[0])) \
                and not any(own_stored(fn, y) is not None for x in parts for y in _walk_code(x, [])
                            if y.get("kind") == "BinaryOperator") \
                and not ((fn.this_unseen or any(this_given(fn, x) for x in parts)) and any(runs_code(fn, x) for x in parts)):
            fn.vol_pivot = id(named[0])


def _call_changes(fn, c):
    """whether a call itself changes this object's size (a call the facts name through this, or one through another
    object that changes a size)"""
    name = call_name(c)
    if not name:
        return False
    named = name in fn.F["size"] or bool(fn.F["mutating"] and fn.F["mutating"].match(name))
    return named if through_this(c) else (named or name in fn.changes)


def leave(fn, parts):
    """the walk leaves an expression: what a use there may have changed is read anew from here on, and, where it ran
    code, every object not kept freely"""
    fn.vol_keys, fn.vol_all, fn.vol_this, fn.vol_pivot = set(), False, False, None
    keys = set()
    for x in parts:
        keys |= touched(fn, x)
        fn.escaped |= escaping(fn, x)
        if this_given(fn, x):
            fn.this_unseen = True
    fn.drop(keys, any(runs_code(fn, x) for x in parts))


def holds_object(s):
    """whether braces' statement declares an object whose destructor may run code at the braces' end"""
    s = labelled(s)
    if s.get("kind") != "DeclStmt":
        return False
    for d in _kids(s):
        qt = qual(d)
        if d.get("kind") != "VarDecl" or d.get("storageClass") == "static":
            continue
        if not re.search(r"[&*]\s*$", qt) and not _plain_type(qt):
            return True
        # a reference bound to a temporary keeps it to the braces' end, where its destructor runs (DESIGN 1337, fix
        # round 7)
        if is_reference(qt) and any(not _plain_type(qual(m))
                                           for m in _all(d, "MaterializeTemporaryExpr")):
            return True
    return False


def ssa_assigned(fn, s):
    """`x = e` of a variable defined by assignment (fn.ssa): (x's key, e's node), or None"""
    s = strip(s)
    if s.get("kind") == "BinaryOperator" and s.get("opcode") == "=":
        parts = [x for x in s.get("inner", []) if isinstance(x, dict)]
        lhs = strip(parts[0]) if parts else {}
        name = lhs.get("referencedDecl", {}).get("name") if lhs.get("kind") == "DeclRefExpr" else None
        if name in fn.ssa:
            return fn.ref_key(lhs), parts[1]
    return None


# Statements whose braces do not run whole, once, whenever the statement holding them runs: a loop's (none or many
# times), a lambda's, a block's or a local class's (when called), a switch's (a case label jumps past the statements
# before it, a break leaves before those after it), a try block's and its handlers' (a throw leaves the block at any
# call), a statement expression's (inside an expression, which && or ?: may skip). A write under one is never a
# single assignment (DESIGN 1337, fix round 2).
GUARDED = {"ForStmt", "WhileStmt", "DoStmt", "CXXForRangeStmt", "LambdaExpr", "BlockExpr", "CXXRecordDecl",
           "SwitchStmt", "CXXTryStmt", "CXXCatchStmt", "SEHTryStmt", "SEHExceptStmt", "SEHFinallyStmt",
           "ObjCAtTryStmt", "ObjCAtCatchStmt", "ObjCAtFinallyStmt", "StmtExpr"}
LABELS = ("CaseStmt", "DefaultStmt", "LabelStmt", "AttributedStmt")
LOOPS = ("ForStmt", "WhileStmt", "DoStmt", "CXXForRangeStmt")
# the statements holding statements: the walk enters and leaves each of their parts on its own
COMPOUND = ("IfStmt", "SwitchStmt", "CXXTryStmt", "CompoundStmt", "NullStmt") + LOOPS
SETJMP = {"setjmp", "_setjmp", "__setjmp", "sigsetjmp", "__sigsetjmp", "savectx", "vfork"}


def _kids(n):
    return [x for x in n.get("inner", []) if isinstance(x, dict) and x]


def labelled(s):
    """a statement under labels (case, default, a label, attributes): the statement itself"""
    while s.get("kind") in LABELS:
        kids = [x for x in _kids(s) if not x.get("kind", "").endswith("Attr")]
        if not kids:
            return {}
        s = kids[-1]
    return s


def block(s):
    """a statement that is an arm, a loop's body or a switch's body, as braces of one statement, so that the walk does
    a statement's work (a size effect, a return's end, an assignment) wherever it stands (DESIGN 1337, fix round 2)"""
    if s is None or s.get("kind") == "CompoundStmt":
        return s
    return {"kind": "CompoundStmt", "inner": [s], "range": s.get("range")}


def jump_in(body):
    """why control may reach a statement of the body other than in the order of its braces, its if-arms, loops and
    switches: a goto or a label (and a label's address), a setjmp (a second return), a case label inside a statement
    of its switch's braces; None when it cannot (DESIGN 1337, fix round 2)"""
    stack = [(body, False)]
    while stack:
        x, direct = stack.pop()
        k = x.get("kind")
        kids = _kids(x)
        if k in ("GotoStmt", "IndirectGotoStmt", "LabelStmt", "AddrLabelExpr"):
            return "a goto or a label"
        if k == "DeclRefExpr" and x.get("referencedDecl", {}).get("name") in SETJMP:
            return "a call of %s" % x["referencedDecl"]["name"]
        if k in ("CaseStmt", "DefaultStmt") and not direct:
            return "a case label inside a statement of its switch's braces"
        if k == "SwitchStmt" and kids:
            stack.extend((y, False) for y in kids[:-1])
            b = kids[-1]
            stack.extend((y, True) for y in _kids(b)) if b.get("kind") == "CompoundStmt" else stack.append((b, True))
            continue
        if k in ("CaseStmt", "DefaultStmt", "AttributedStmt") and direct and kids:
            stack.extend((y, False) for y in kids[:-1])
            stack.append((kids[-1], True))
            continue
        stack.extend((y, False) for y in kids)
    return None


def holds_label(n):
    """whether control may enter a statement other than at its start: a label in it, or a case label of a switch
    around it"""
    stack = [(n, False)]
    while stack:
        x, nested = stack.pop()
        k = x.get("kind")
        if k == "LabelStmt" or (k in ("CaseStmt", "DefaultStmt") and not nested):
            return True
        if k in ("LambdaExpr", "BlockExpr", "CXXRecordDecl"):
            continue
        stack.extend((y, nested or k == "SwitchStmt") for y in _kids(x))
    return False


def if_parts(n):
    """an if's init statement, condition variable, condition, then arm and else arm, None where absent: the compiler
    writes the first two before the condition, so the condition is not always the first child"""
    raw = [x for x in n.get("inner", []) if isinstance(x, dict)]
    i = 0
    init = var = None
    if n.get("hasInit"):
        init, i = raw[i], i + 1
    if n.get("hasVar"):
        var, i = raw[i], i + 1
    if len(raw) != i + 2 + (1 if n.get("hasElse") else 0):
        raise proof_ast.Refused("an if statement of %d children the tool does not know" % len(raw))
    return init, var, raw[i], raw[i + 1], raw[i + 2] if n.get("hasElse") else None


def defined_by_assignment(body):
    """the names a body writes only by plain `=` in statements outside every loop, never by ++, -- or a compound
    assignment: each such write gives the variable a new value, read until the next (DESIGN 1337). A write counts
    only as a statement of its own standing directly in braces that run whole once entered, where the walk over the
    braces gives the variable its value (ssa_assigned); one that is an arm's bare statement, a part of an expression,
    an initialiser or a condition makes the name written after its declaration, untranslated (DESIGN 1337, fix round
    1), and so does one under a loop, a lambda, a switch, a try block or its handlers, or a statement expression
    (GUARDED), and every one in a body that jumps (jump_in) (DESIGN 1337, fix round 2)"""
    if jump_in(body):
        return set()
    plain, other = set(), set()
    stack = [(body, False, False)]
    while stack:
        x, guarded, statement = stack.pop()
        if not isinstance(x, dict):
            continue
        k = x.get("kind")
        inner = [y for y in x.get("inner", []) if isinstance(y, dict) and y]
        target, ok = None, False
        if k == "UnaryOperator" and x.get("opcode") in ("++", "--") and inner:
            target = inner[0]
        elif k == "CompoundAssignOperator" and inner:
            target = inner[0]
        elif k == "BinaryOperator" and x.get("opcode") == "=" and inner:
            target, ok = inner[0], not guarded and statement
        if target is not None:
            t = strip(target)
            if t.get("kind") == "DeclRefExpr" and t.get("referencedDecl", {}).get("name"):
                (plain if ok else other).add(t["referencedDecl"]["name"])
        # a statement of the braces stays one through the wrappers ssa_assigned strips (ExprWithCleanups, a paren)
        passes = k == "CompoundStmt" or (statement and k in CAST)
        stack.extend((y, guarded or k in GUARDED, passes) for y in inner)
    return plain - other


def own_stored(fn, s):
    """`this->_size = X`, the size member of this object (implicit or not): X's node, or None. Read from the syntax
    tree (DESIGN 1337, fix round 8: the text `_size = X` was a store of the size, a local of that name included)"""
    s = strip(s)
    if s.get("kind") == "BinaryOperator" and s.get("opcode") == "=":
        lhs = _stripped(s["inner"][0])
        if lhs.get("kind") in MEMBER and member_name(lhs) == SIZE_MEMBER:
            b = _member_base(lhs)
            if b is None or b.get("kind") == "CXXThisExpr":
                return s["inner"][1]
    return None


def join(fn, c, sa, sb):
    """the size after two paths that met: sa where c holds, sb where it does not (c a translated condition or None)"""
    if sa == sb:
        return sa
    sj = fn.new_size()
    fn.facts.append("(ite %s (= %s %s) (= %s %s))" % (c, sj, sa, sj, sb) if c else "(or (= %s %s) (= %s %s))" % (sj, sa, sj, sb))
    return sj


def check_end(fn, ctx, out, line, ret=None):
    """at a return or the end of a body: the function's own size effect, post and result, as the facts state them"""
    F = fn.F
    name = fn.name
    ps = fn.params.get(name, [])
    vals = {"{s}": "s", "{s1}": fn.this_size()}
    for i, p in enumerate(ps):
        vals["{%d}" % i] = p or "_"
        fn.var(p or "_")
    if ps:
        vals["{x}"] = ps[-1] or "_"
    todo = []
    if name in F["size"]:
        todo.append(("its size effect", F["size"][name]))
    if name in F["post"]:
        todo.append(("its postcondition", F["post"][name]))
    if ret is not None and name in F["result"]:
        try:
            vals["{r}"] = fn.tr(ret)
            todo.append(("its result", F["result"][name]))
        except Untranslatable as e:
            out.append({"line": line, "fn": name, "text": "return", "what": "not translated: a result: " + str(e), "ob": None})
    for what, smt in todo:
        out.append({"line": line, "fn": name, "text": "the end of %s" % name, "what": "the function gives %s %s" % (what, smt),
                    "ctx": list(ctx) + list(fn.facts), "ob": subst(smt, vals), "free": sorted(fn.free)})


def sites(fn, n, ctx, out, seen):
    """walks a statement: the obligations of its sites into out; fn.size follows what the statement leaves"""
    k = n.get("kind")
    inner = [x for x in n.get("inner", []) if isinstance(x, dict)]
    src, F = fn.src, fn.F
    if k == "CompoundStmt":
        ctx = list(ctx)
        objects = False
        for j, s in enumerate(inner):
            # a case label of the switch these braces belong to: control comes here from the switch's entry, past the
            # statements before it, so the walk starts again from the state at the switch; the statement under the
            # labels is walked as one of the braces (DESIGN 1337, fix round 2)
            if s.get("kind") in LABELS:
                sw = fn.switches[-1] if fn.switches and fn.switches[-1]["body"] == id(n) else None
                x = s
                while sw and x.get("kind") in LABELS:
                    if x.get("kind") in ("CaseStmt", "DefaultStmt"):
                        ctx = fn.at_label(sw)
                        break
                    x = ([y for y in _kids(x) if not y.get("kind", "").endswith("Attr")] or [{}])[-1]
                s = labelled(s)
                if not s:
                    continue
            fn.joined = []
            sk = strip(s).get("kind")
            # a statement that is an expression (a declaration, a return, a call...) is walked as one: what it may
            # change is read anew at each read in it, and from its end on (DESIGN 1337, fix round 6); a statement
            # holding statements does so for each of its parts
            plain = sk not in COMPOUND
            if fn.size_alias:
                fn.new_size()  # the size member aliased: any statement may change it (DESIGN 1337, fix round 7)
            prev = fn.size
            if plain:
                enter(fn, before_parts(fn, s))
            sites(fn, s, ctx, out, seen)
            objects = objects or holds_object(s)
            # what an if's arm learned holds after the if in these braces only: not at a later case label, nor past a
            # lambda's or a try block's end, nor after an enclosing if, whose arm carries it on as its own implication
            # (DESIGN 1337, fix round 3: it was a fact of the whole function, read on paths that never ran the if); so
            # does what a loop with an invariant leaves at its exit (fix round 4: the same, in package 1298's walk)
            learned, fn.joined = fn.joined, []
            if sk in ("IfStmt", "CXXTryStmt") + LOOPS:
                ctx += learned
            if sk == "DeclStmt":
                for d in strip(s).get("inner", []):
                    qt = qual(d)  # resolved: a size type by what it is, not its name (fix round 8)
                    if d.get("kind") == "VarDecl" and qt.startswith("const ") and d.get("inner") and SIZE_TYPE.match(qt):
                        try:
                            fn.env[fn.key_of(d)] = fn.tr([x for x in d["inner"] if isinstance(x, dict)][0])
                            given(fn, fn.key_of(d), ctx, out, _line(src, s), "the declaration of")
                        except Untranslatable:
                            pass
                    if d.get("kind") == "VarDecl" and d.get("name") in fn.ssa and d.get("inner") and SIZE_TYPE.match(qt):
                        try:
                            fn.env[fn.key_of(d)] = fn.tr([x for x in d["inner"] if isinstance(x, dict)][0])
                        except Untranslatable:
                            fn.owner_gen += 1
                            fn.env[fn.key_of(d)] = fn.var("%s_%d" % (fn.key_of(d), fn.owner_gen))
                        given(fn, fn.key_of(d), ctx, out, _line(src, s), "the declaration of")
                    if d.get("kind") == "VarDecl" and d.get("inner") and re.search(r"\*\s*$", qt):
                        # a local pointer's region, read here, where its initialiser runs (DESIGN 1337, fix round 7)
                        try:
                            fn.regions[fn.key_of(d)] = region_of(fn, [x for x in d["inner"] if isinstance(x, dict)][0])
                        except Untranslatable as e:
                            fn.regions[fn.key_of(d)] = e
                    made = made_with_count(fn, d)
                    if made is not None and fn.key_of(d) in fn.own:
                        fn.owners[fn.key_of(d)] = made
            a = asserted(fn, s)
            if a:
                ctx += a
            if sk == "IfStmt":
                _, _, c_n, then_n, else_n = if_parts(strip(s))
                if else_n is None and ends(fn, then_n):
                    ctx += fn.if_neg.get(id(strip(s)), [])
            assigned = ssa_assigned(fn, s)
            if assigned is not None:
                v, rhs = assigned
                try:
                    fn.env[v] = fn.tr(rhs)
                except Untranslatable:
                    fn.owner_gen += 1
                    fn.env[v] = fn.var("%s_%d" % (v, fn.owner_gen))
                # an assumed fact about the variable holds of each value it is given, on this path (DESIGN 1574: it
                # was a fact of the whole function, over the other names' values at the function's entry)
                given(fn, v, ctx, out, _line(src, s), "the assignment of")
            stored = own_stored(fn, s) if plain else None
            call = top_call(s) if plain else None
            name = call_name(call) if call is not None and through_this(call) else None
            # a fact of the call's (its size effect, its post) reads the size before it: none where its arguments may
            # change the size (DESIGN 1337, fix round 6: a post read the size after the effect)
            early = fn.vol_this or fn.size_alias
            if stored is not None:
                try:
                    fn.size = fn.tr(stored)
                    fn.owners = {o: v for o, v in fn.owners.items() if o in fn.own}
                except Untranslatable:
                    fn.new_size()
            elif name in F["size"]:
                try:
                    fact = None if early else fn.fill(F["size"][name], call, {"s": prev, "s1": "{s1}"})
                except (Untranslatable, IndexError):
                    fact = None
                s1 = fn.new_size()
                # the effect holds where the call ran: in these braces from the call on, never on another path of the
                # function (DESIGN 1337, fix round 4: a fact of the whole function, so an effect's condition on the
                # size before the call, and the new size's bound with its definition, held where the call never ran)
                if fact:
                    ctx.append(fact.replace("{s1}", s1))
            elif plain and mutates(fn, s):
                fn.new_size()
            if name in F["post"] and not early:
                try:
                    ctx.append(fn.fill(F["post"][name], call, {"s": prev}))
                except (Untranslatable, IndexError):
                    pass
            if sk == "ReturnStmt" and not fn.in_lambda:
                rv = [x for x in strip(s).get("inner", []) if isinstance(x, dict)]
                check_end(fn, ctx, out, _line(src, s), rv[0] if rv else None)
            if plain:
                leave(fn, [s])
            if ends(fn, s):
                # a later statement control may still reach by a label (a switch's next case): the walk goes on, to
                # the label, where the state is set again (DESIGN 1337, fix round 2)
                if any(holds_label(x) for x in inner[j + 1:]):
                    continue
                fn.ended = True
                return
        # the end of braces holding an object of a class: its destructor runs code
        if objects:
            fn.drop(set(), True)
            if fn.this_unseen:
                fn.new_size()
        fn.ended = False
        fn.last_ctx = ctx
        return
    if k == "IfStmt" and inner:
        # the init statement and the condition variable run first, then the condition; each arm is walked as braces
        # (DESIGN 1337, fix round 2: the arms were taken by position, so an if with an init statement walked its
        # condition as an arm and never its else arm)
        init_n, var_n, cond_n, then_n, else_n = if_parts(n)
        for x in (init_n, var_n):
            if x:
                sites(fn, block(x), ctx, out, seen)
        # the condition, an expression of its own: translated where it is walked, what it may change read anew in it,
        # and from its end on (DESIGN 1337, fix round 6: a condition changing an object then reading it, and the
        # negation after the if read after the change)
        enter(fn, [cond_n])
        sites(fn, cond_n, ctx, out, seen)
        # the condition as it stands at the if, before either arm writes a variable it reads: the implications, the
        # joins of variables and of the size are written over this term (DESIGN 1337, fix round 1)
        whole = fn.whole(cond_n)
        neg = fn.negated(cond_n)
        held = fn.cond(cond_n)
        leave(fn, [cond_n])
        if mutates(fn, cond_n):
            fn.new_size()
        fn.if_neg[id(n)] = neg
        before, owners, env0 = fn.size, dict(fn.owners), dict(fn.env)
        ca, cb = ctx + held, ctx + neg
        fn.last_ctx = None
        sites(fn, block(then_n), ca, out, seen)
        sa, da = fn.size, ends(fn, then_n)
        oa, ea = fn.owners, fn.env
        # what the branch learned (the conditions of checks it passed), kept after the join as an implication of its
        # condition (DESIGN 1337)
        xa = [f for f in (fn.last_ctx or []) if f not in ca]
        fn.size, fn.owners, fn.env = before, dict(owners), dict(env0)
        fn.last_ctx = None
        if else_n is not None:
            sites(fn, block(else_n), cb, out, seen)
        sb, db = fn.size, else_n is not None and ends(fn, else_n)
        ob, eb = fn.owners, fn.env
        xb = [f for f in (fn.last_ctx or []) if f not in cb] if else_n is not None else []
        learned = []
        # the condition every join of this walk of the if reads, and what its arms learned: the if's own where it
        # translates, else one fresh flag made here for this walk alone, so that all the joins follow one path (DESIGN
        # 1574: each variable's join, and the size's, took its own `or` where the condition did not translate, and z3
        # took one variable from one arm and another from the other). Another walk of the same if (none today: a
        # loop's body is walked once, as one pass) takes a flag of its own, never this one
        cj = whole
        if cj is None and ((xa and not da) or (xb and not db) or (not da and not db)):
            fn.owner_gen += 1
            cj = "(= %s (_ bv1 %d))" % (fn.var("c%d" % fn.owner_gen), BITS)
        if (xa and not da) or (xb and not db):
            c = cj
            if xa and not da:
                learned.append("(=> %s (and %s))" % (c, " ".join(xa)))
            if xb and not db:
                learned.append("(=> (not %s) (and %s))" % (c, " ".join(xb)))
            fn.cond_of[id(n)] = c
        # a variable defined by assignment (fn.ssa): the value of the path that goes on, or a join of both
        fn.env = eb if da and not db else ea if db and not da else dict(env0)
        if not (da != db):
            c = cj
            for v in sorted(k2 for k2, cn in fn.cname.items() if cn in fn.ssa):
                a, b = ea.get(v), eb.get(v)
                if a == b:
                    if a is not None:
                        fn.env[v] = a
                    continue
                if a is None or b is None:
                    fn.env.pop(v, None)
                    continue
                fn.owner_gen += 1
                j = fn.var("%s_%d" % (v, fn.owner_gen))
                fn.facts.append("(ite %s (= %s %s) (= %s %s))" % (c, j, a, j, b) if c else "(or (= %s %s) (= %s %s))" % (j, a, j, b))
                fn.env[v] = j
        # another object's size read on both paths alike stands after them; any other is read anew
        fn.owners = ob if da and not db else oa if db and not da else {o: v for o, v in oa.items() if ob.get(o) == v}
        if da and not db:
            fn.size = sb
        elif db and not da:
            fn.size = sa
        else:
            fn.size = join(fn, cj, sa, sb)
        fn.joined = learned
        return
    if k == "SwitchStmt" and inner:
        # the init statement, the condition variable and the condition, then the body as braces whose case labels
        # each start from the state at the switch: what a case learned or wrote holds at no other case (a jump comes
        # past it) nor after the switch (a break leaves from anywhere) (DESIGN 1337, fix round 2)
        raw = _kids(n)
        for x in raw[:-1]:
            sites(fn, block(x), ctx, out, seen)
        body = block(raw[-1])
        # at a case label, what any statement of the body may change is read anew: a use of its name, any code it runs
        # for an object not kept freely (DESIGN 1337, fix round 6: a member call through the object's name alone)
        fn.escaped |= escaping(fn, body)
        if this_given(fn, body):
            fn.this_unseen = True
        sw = {"body": id(body), "ctx": list(ctx), "size": fn.size, "owners": dict(fn.owners), "touched": touched(fn, body),
              "code": runs_code(fn, body),
              "mutates": mutates(fn, body) or any(own_stored(fn, x) is not None for x in _all(body, "BinaryOperator"))}
        fn.switches.append(sw)
        sites(fn, body, ctx, out, seen)
        fn.switches.pop()
        fn.at_label(sw)
        fn.ended = False
        return
    if k == "LambdaExpr" and inner:
        # a lambda's captures are made here; its body runs when it is called, never, or many times: walked with the
        # function's entry facts alone, a size and other objects' sizes read anew, the variables defined by
        # assignment not known, and no end of the function at its returns; the state here is kept (DESIGN 1337, fix
        # round 2: the body was walked with the facts of the place it is written)
        for x in inner[:-1]:
            if x.get("kind") != "CXXRecordDecl":
                sites(fn, x, ctx, out, seen)
        saved = (fn.size, fn.owners, fn.env, fn.ended, fn.last_ctx, fn.written, fn.escaped, fn.this_unseen, fn.vol_keys,
                 fn.vol_all, fn.vol_this, fn.vol_pivot)
        # the body runs at a call, later: every escaping use of the function may have come before it, *this may have
        # been given away, and nothing of the other objects' sizes is known (DESIGN 1337, fix round 6)
        fn.escaped = fn.escaped | fn.esc_any
        fn.this_unseen = fn.this_unseen or fn.this_unseen_any
        fn.vol_keys, fn.vol_all, fn.vol_this, fn.vol_pivot = set(), False, False, None
        fn.new_size()
        fn.owners = {}
        fn.env = {v: e for v, e in fn.env.items() if fn.cname.get(v, v) not in fn.ssa}
        fn.written = fn.written | fn.ssa
        fn.in_lambda += 1
        sites(fn, block(inner[-1]), list(fn.entry_ctx), out, seen)
        fn.in_lambda -= 1
        (fn.size, fn.owners, fn.env, fn.ended, fn.last_ctx, fn.written, fn.escaped, fn.this_unseen, fn.vol_keys,
         fn.vol_all, fn.vol_this, fn.vol_pivot) = saved
        return
    if k == "CXXTryStmt" and inner:
        # a handler starts where the block threw, at any of its statements: other objects' sizes from the try's entry
        # that nothing of the block may change, as at a case label (DESIGN 1337, fix round 6: a handler started from the
        # block's end, and the path after the try took the last handler's)
        entry = {"size": fn.size, "owners": dict(fn.owners), "ctx": list(ctx), "touched": touched(fn, inner[0]),
                 "code": runs_code(fn, inner[0]), "mutates": True}
        fn.last_ctx = None
        sites(fn, inner[0], ctx, out, seen)
        # what the block's braces learned holds after the try where control leaves it only through the block's end:
        # every handler ends (DESIGN 1337, fix round 4: these were facts of the whole function before)
        learned = [f for f in fn.last_ctx if f not in ctx] if fn.last_ctx is not None and not fn.ended else []
        through = not fn.ended
        after = fn.size
        # the paths that go on past the try: the block's end, and each handler that does not end; other objects' sizes
        # stand after the try where every such path has the same
        goes_on = [dict(fn.owners)] if through else []
        for h in inner[1:]:
            fn.at_label(entry)
            sites(fn, h, ctx, out, seen)
            if not ends(fn, h):
                after = join(fn, None, after, fn.size) if (through or len(goes_on) > 0) else fn.size
                goes_on.append(dict(fn.owners))
                through = False
        fn.size = after
        fn.owners = {o: v for o, v in goes_on[0].items() if all(g.get(o) == v for g in goes_on[1:])} if goes_on else {}
        fn.ended = False
        fn.joined = learned if through else []
        return
    if k in LOOPS:
        raw = n.get("inner", [])
        kids = _kids(n)
        loop_ctx = list(ctx)
        # the parts: `pre` runs once before the loop (a for's init; a range-for's init, range, begin and end, whose
        # range expression was never walked before DESIGN 1337, fix round 6), `condvar` and `cond_n` before each pass,
        # the body (a range-for's loop variable first), `inc_n` after each pass (walked since fix round 6: its sites
        # were never read), a do loop's condition after its body
        pre, condvar, cond_n, inc_n, do_cond, body = [], None, None, None, None, None
        if k == "ForStmt":
            pre = [raw[0]] if raw and raw[0] else []
            condvar = raw[1] if len(raw) > 1 and raw[1] else None
            cond_n = raw[2] if len(raw) > 2 and raw[2] else None
            inc_n = raw[3] if len(raw) > 3 and raw[3] else None
            body = raw[-1]
        elif k == "CXXForRangeStmt":
            if len(raw) == 8:
                pre = [x for x in raw[:4] if x]
                cond_n, inc_n = raw[4] or None, raw[5] or None
                body = {"kind": "CompoundStmt", "inner": [x for x in (raw[6], raw[7]) if x], "range": raw[7].get("range")}
            else:
                body = kids[-1]
                out.append({"line": _line(src, n), "fn": fn.name, "text": "a range-for", "ob": None,
                            "what": "not translated: a range-for of %d children, its range never read" % len(raw)})
        elif k == "WhileStmt":
            condvar = kids[0] if len(kids) == 3 else None
            cond_n, body = kids[-2], kids[-1]
        else:
            # a do loop's children are its body, then its condition (DESIGN 1337, fix round 2: the condition was walked
            # as the body and the body never)
            body = raw[0]
            do_cond = raw[1] if len(raw) > 1 and raw[1] else None
        init = pre[0] if k == "ForStmt" and pre else None
        # a variable this loop's increment writes and nothing else does: one value per pass, unknown at the loop's
        # entry (a fact from before it may be stale) and after it
        renamed = {key for key, cn in fn.cname.items() if cn in inc_written(n) & fn.loop_vars} if k == "ForStmt" else set()
        for v in sorted(renamed):
            fn.owner_gen += 1
            fn.env[v] = fn.var("%s_%d" % (v, fn.owner_gen))
        for x in pre:
            sites(fn, block(x), ctx, out, seen)
        steps = {}
        if init and init.get("kind") == "DeclStmt" and inc_n:
            for d in init.get("inner", []):
                v = d.get("name")
                qt = qual(d)
                if not v or not d.get("inner") or not SIZE_TYPE.match(qt) or v in fn.esc_scalars:
                    continue
                # a counted variable: read alone in the condition and the body, written in the increment once, by ++ or
                # -- (DESIGN 1337, fix round 6: a text's pattern took `++j, j = 0` for a step of one)
                refs = lambda part: [x for x in _all(part, "DeclRefExpr") if x.get("referencedDecl", {}).get("id") == d.get("id")]
                if any(fn.uses.get(id(x), ("", "escape"))[1] != "ro" for part in (condvar, cond_n, body) if part
                       for x in refs(part)):
                    continue
                if [fn.uses.get(id(x), ("", "escape"))[1] for x in refs(inc_n) if fn.uses.get(id(x), ("", "escape"))[1] != "ro"] \
                        != ["write"]:
                    continue
                ops = [u.get("opcode") for u in _all(inc_n, "UnaryOperator") if u.get("opcode") in ("++", "--") and _kids(u)
                       and _stripped(_kids(u)[0]).get("referencedDecl", {}).get("id") == d.get("id")]
                if len(ops) != 1:
                    continue
                enter(fn, [init])
                try:
                    e0 = fn.tr([x for x in d["inner"] if isinstance(x, dict)][0])
                except Untranslatable:
                    continue
                finally:
                    fn.vol_keys, fn.vol_all, fn.vol_this, fn.vol_pivot = set(), False, False, None
                kv = fn.key_of(d)
                fn.var(kv)
                if ops[0] == "--":
                    loop_ctx.append("(bvule %s %s)" % (kv, e0))
                else:
                    loop_ctx.append("(bvuge %s %s)" % (kv, e0))
                steps[kv] = (ops[0], e0)
        entry = fn.size
        inv = inv_said = F["invariant"].get(fn.name)
        line = _line(src, n)
        jumps = _all(body, "ContinueStmt") + _all(body, "BreakStmt")
        if inv and (jumps or len(steps) > 1):
            out.append({"line": line, "fn": fn.name, "text": "a loop", "ob": None,
                        "what": "not translated: an invariant over a loop with a jump or more than one counted variable"})
            inv = None
        if inv:
            try:
                inv = fn.names(inv, "the invariant")
            except Untranslatable as e:
                out.append({"line": line, "fn": fn.name, "text": "a loop", "ob": None, "what": "not translated: %s" % e})
                inv = None
        # what runs again after a pass (the condition, the body, the increment): another object's size it may change
        # (a use of the object's name that is not known to read it alone, or any code it runs, for an object not kept
        # freely) is read anew in it, never the value read before the loop (DESIGN 1337, fix round 5: by a member call
        # through the object's own name alone; fix round 6: by every such use)
        again = [x for x in (condvar, cond_n, body, inc_n, do_cond) if x]
        for x in again:
            fn.escaped |= escaping(fn, x)
            if this_given(fn, x):
                fn.this_unseen = True
        if inv:
            v, (op, e0) = next(iter(steps.items())) if steps else ("{no variable}", ("", ""))
            out.append({"line": line, "fn": fn.name, "text": "the loop's entry", "what": "the invariant %s holds at entry" % inv_said,
                        "ctx": list(ctx) + list(fn.facts), "ob": subst(inv, {"{size}": entry, "{s0}": entry, v: e0}),
                        "free": sorted(fn.free)})
            cur = fn.new_size()
            loop_ctx.append(subst(inv, {"{size}": cur, "{s0}": entry}))
        elif any(mutates(fn, x) for x in again):
            fn.new_size()
        changed = set()
        for x in again:
            changed |= touched(fn, x)
        fn.drop(changed, any(runs_code(fn, x) for x in again))
        stable = dict(fn.owners)
        held, neg_cond = [], []
        if cond_n:
            cparts = [x for x in (condvar, cond_n) if x]
            enter(fn, cparts)
            if condvar:
                sites(fn, condvar, loop_ctx, out, seen)
            sites(fn, cond_n, loop_ctx, out, seen)
            held = fn.cond(cond_n)
            leave(fn, cparts)
            if any(mutates(fn, x) for x in cparts):
                fn.new_size()
        fn.last_ctx = None
        sites(fn, block(body), loop_ctx + held, out, seen)
        # the step runs after the whole body where no `continue` reaches it from the middle of the body: what the
        # body's braces learned holds there, a size effect of a call in it among them (DESIGN 1337, fix round 4:
        # these were facts of the whole function before, read at the step through them); with a `continue` (any in
        # the body, an inner loop's too) the step has only what held at the body's start (fix round 5: the body's
        # facts were read at a step a `continue` reached past them)
        to_step = fn.last_ctx is not None and not fn.ended and not _all(body, "ContinueStmt")
        step_ctx = list(fn.last_ctx) if to_step else loop_ctx + held
        if do_cond:
            enter(fn, [do_cond])
            sites(fn, do_cond, loop_ctx, out, seen)
            leave(fn, [do_cond])
            if mutates(fn, do_cond):
                fn.new_size()
        rg = proof_ast.node_range(inc_n) if inc_n else None
        inc_line = src.count("\n", 0, rg[0]) + 1 if rg else line
        for v2, (op2, _) in steps.items():
            out.append({"line": inc_line, "fn": fn.name, "text": op2 + fn.cname.get(v2, v2), "what": "the loop's step does not wrap",
                        "ctx": step_ctx + list(fn.facts), "free": sorted(fn.free),
                        "ob": "(not (= %s %s))" % (v2, ZERO if op2 == "--" else MAX)})
        if inc_n:
            sites(fn, block(inc_n), step_ctx, out, seen)
        if inv:
            nxt = "(bvsub %s (_ bv1 %d))" % (v, BITS) if op == "--" else "(bvadd %s (_ bv1 %d))" % (v, BITS) if op else v
            out.append({"line": inc_line, "fn": fn.name, "text": "the loop's step", "what": "the invariant %s holds again" % inv_said,
                        "ctx": step_ctx + list(fn.facts), "ob": subst(inv, {"{size}": fn.size, "{s0}": entry, v: nxt}),
                        "free": sorted(fn.free)})
        # after the loop, another object's size stands as the loop's pre-scan left it: what a pass read of an object
        # the loop changes is no size at its exit (a break leaves before the change)
        fn.owners = stable
        # what the loop leaves at its exit, for the braces that hold the loop: it holds where the loop ran, never on
        # another path of the function (DESIGN 1337, fix round 4: a fact of the whole function, so the invariant's
        # fact of a variable that is not fresh, and the negated condition of an ||, held where the loop never ran)
        exits = []
        if inv:
            ex = fn.new_size()
            if steps:
                vx = fn.var(v + "_exit")
                exits.append(subst(inv, {"{size}": ex, "{s0}": entry, v: vx}))
                if cond_n:
                    # the condition failed at the exit: read with what the loop may change read anew (fix round 6)
                    enter(fn, again)
                    neg_cond = fn.negated(cond_n)
                    fn.vol_keys, fn.vol_all, fn.vol_this, fn.vol_pivot = set(), False, False, None
                exits += [subst(c, {v: vx}) for c in neg_cond]
            else:
                exits.append(subst(inv, {"{size}": ex, "{s0}": entry}))
        elif fn.size != entry or mutates(fn, n):
            fn.new_size()
        for v in sorted(renamed):
            fn.owner_gen += 1
            fn.env[v] = fn.var("%s_%d" % (v, fn.owner_gen))
        fn.joined = exits
        return
    if k == "BinaryOperator" and n.get("opcode") == "&&" and len(inner) == 2:
        sites(fn, inner[0], ctx, out, seen)
        sites(fn, inner[1], ctx + fn.cond(inner[0]), out, seen)
        return
    if k == "BinaryOperator" and n.get("opcode") == "||" and len(inner) == 2:
        sites(fn, inner[0], ctx, out, seen)
        sites(fn, inner[1], ctx + fn.negated(inner[0]), out, seen)
        return
    if k == "ConditionalOperator" and len(inner) == 3:
        sites(fn, inner[0], ctx, out, seen)
        sites(fn, inner[1], ctx + fn.cond(inner[0]), out, seen)
        sites(fn, inner[2], ctx + fn.negated(inner[0]), out, seen)
        return
    if fn.vol_pivot is not None and id(n) == fn.vol_pivot:
        fn.vol_pivot, fn.vol_this = None, False
        try:
            sites(fn, n, ctx, out, seen)
        finally:
            fn.vol_pivot, fn.vol_this = id(n), True
        return
    rg = proof_ast.node_range(n)
    line = src.count("\n", 0, rg[0]) + 1 if rg else 0
    key = (fn.path, rg, k)

    def emit(what, ob, t):
        out.append({"line": line, "fn": fn.name, "text": t, "what": what, "ctx": list(ctx) + list(fn.facts), "ob": ob,
                    "free": sorted(fn.free)})

    def untranslated(t, why):
        out.append({"line": line, "fn": fn.name, "text": t, "what": "not translated: " + why, "ob": None})

    if rg and key not in seen:
        stored = own_stored(fn, n)
        if stored is not None:
            seen.add(key)
            try:
                emit("the size stored fits its type (InplaceSize holds N)", "(bvule %s N)" % fn.tr(stored), text(src, n))
            except Untranslatable as e:
                untranslated(text(src, n), "a size stored: " + str(e))
        elif k == "BinaryOperator" and n.get("opcode") in ("+", "-", "*") and len(inner) == 2:
            seen.add(key)
            t = text(src, n)
            lt = (text(src, inner[0]) or "").replace(" ", "")
            try:
                # a pointer step: a pointer spelled so, its type no number (a pointer, or a template's dependent
                # iterator, `pos` of a const_iterator), DESIGN 1337, fix round 8: a `p` or a `pos` of an integer type,
                # a size among them, was one, its sum never checked for a wrap)
                if PTR.match(lt) and n["opcode"] == "+" and not is_number(qual(inner[0])):
                    b = fn.tr(inner[1])
                    if lt == "pos":
                        # pos at most the size and the step at most what is left past it: the step's own wrap included
                        # (fix round 8: `pos + k <= size` over words held for a k that wraps the sum)
                        sz = fn.this_size()
                        emit("the step stays within the elements and one past (pos as its index)",
                             "(and (bvule pos %s) (bvule %s (bvsub %s pos)))" % (sz, b, sz), t)
                    else:
                        r = region_of(fn, inner[0])
                        emit("the pointer step stays within the slots and one past" if r == "N" else
                             "the pointer step stays within its region (%s) and one past" % r, "(bvule %s %s)" % (b, r), t)
                else:
                    a, b = fn.tr(inner[0]), fn.tr(inner[1])
                    if n["opcode"] == "-":
                        emit("the difference does not wrap", "(bvule %s %s)" % (b, a), t)
                    elif n["opcode"] == "+":
                        emit("the sum does not wrap", "(bvuge (bvadd %s %s) %s)" % (a, b, a), t)
                    elif "sz" in (a, b):
                        x = b if a == "sz" else a
                        emit("the count lies within the slots, so its product with sizeof(T) does not wrap (M)",
                             "(bvule %s N)" % x, t)
                    else:
                        emit("the product does not wrap", "(bvumul_noovfl %s %s)" % (a, b), t)
            except Untranslatable as e:
                untranslated(t, str(e))
        elif k == "ArraySubscriptExpr" and len(inner) == 2:
            seen.add(key)
            t = text(src, n)
            base = (text(src, inner[0]) or "").replace(" ", "")
            table = address_of(inner[0])
            ext = extent_of(qual(table)) if table.get("kind") == "DeclRefExpr" else None
            try:
                try:
                    i = fn.tr(inner[1])
                except Untranslatable:
                    if ext is None or not signed_width(qual(inner[1])):
                        raise
                    # a signed index of at most 32 bits into an array a variable's declaration gives its extent (a
                    # table): from 0 to below the extent, the signed facts of the path deciding it (DESIGN 1574)
                    i = fn.trs(inner[1])
                    emit("the index lies within its table (%s)" % ext,
                         "(and (bvsge %s %s) (bvslt %s %s))" % (i, ZERO, i, ext), t)
                    i = None
                if i is not None:
                    r = region_of(fn, inner[0])
                    emit("the index lies within the slots" if r == "N" else "the index lies within its region (%s)" % r,
                         "(bvult %s %s)" % (i, r), t)
            except Untranslatable as e:
                untranslated(t, str(e))
        elif k == "CXXOperatorCallExpr" and len(inner) == 3 and '"operator[]"' in json_text(inner[0]):
            # an index into another object by its operator[] (a string_view, a span, a vector): within its size, the
            # size as `o.size()` reads it (DESIGN 1337)
            seen.add(key)
            t = text(src, n)
            base = strip(inner[1])
            bt = (text(src, base) or "").replace(" ", "")
            try:
                if base.get("kind") != "DeclRefExpr" or not re.match(r"^\w+$", bt):
                    raise Untranslatable("an index into %s, an object the tool does not name" % bt)
                if not indexable(fn, qual(base)):
                    # an operator[] of a class the tool does not know reads no size it can name (a map's inserts, a
                    # program's class may index anything) (DESIGN 1337, fix round 8: every operator[] was checked
                    # against the object's size(), a program's class's included)
                    raise Untranslatable("an index into %s, an object of %s, whose operator[] the tool does not know"
                                         % (bt, qual(base) or "a type it does not know"))
                i = fn.tr(inner[2])
                emit("the index lies within %s" % bt, "(bvult %s %s)" % (i, fn.owner_size(fn.ref_key(base), base, bt)), t)
            except Untranslatable as e:
                untranslated(t, str(e))
        elif k in CONVERSIONS and inner and narrow_target(n) is not None \
                and operand_type(n) != strip_cv(qual(n)) and not widens(operand_type(n), strip_cv(qual(n))):
            # an explicit conversion to an integer of fewer bits, or to a signed one: the value fits (DESIGN 1337)
            seen.add(key)
            t = text(src, n)
            target = n["type"]["qualType"]
            bits, signed = narrow_target(n)
            top = (1 << (bits - 1)) - 1 if signed else (1 << bits) - 1
            try:
                emit("the value fits %s" % target, "(bvule %s (_ bv%d %d))" % (fn.tr(inner[0]), top, BITS), t)
            except Untranslatable as e:
                untranslated(t, "a conversion to %s of %s" % (target, e))
        elif k in ("CallExpr", "CXXMemberCallExpr"):
            t = text(src, n) or ""
            # the call's name and object from the syntax tree: a call through a pointer (`p->f()`, `(*p).f()`) is one
            # through another object (DESIGN 1337, fix round 6: the text's pattern read it as no call)
            name = call_name(n)
            other = not through_this(n)
            owner = (text(src, _member_base(_callee_node(n))) or "another object") if other else None
            args = args_of(n)
            if owner is None and name in F["region"]:
                seen.add(key)
                pi, ci, unit = F["region"][name]
                try:
                    pn = address_of(args[pi], True)
                    if pn.get("kind") == "BinaryOperator" and pn.get("opcode") == "+":
                        parts = [x for x in pn["inner"] if isinstance(x, dict)]
                        base_n, off = parts[0], fn.tr(parts[1])
                    else:
                        base_n, off = pn, ZERO
                    cn = strip(args[ci])
                    c = (text(src, cn) or "").replace(" ", "")
                    if unit == "elements":
                        cnt = fn.tr(cn)
                    elif c == "sizeof(T)":
                        cnt = "(_ bv1 %d)" % BITS
                    elif c in ("sizeofthis->_raw", "sizeof(this->_raw)"):
                        cnt = "N"
                    elif c.endswith("*sizeof(T)"):
                        cnt = fn.tr([x for x in cn["inner"] if isinstance(x, dict)][0])
                    else:
                        raise Untranslatable("a count of bytes not in elements: " + c)
                    r = region_of(fn, base_n, True)
                    emit("the range written lies within the slots" if r == "N" else
                         "the range written lies within its region (%s)" % r,
                         "(and (bvuge (bvadd %s %s) %s) (bvule (bvadd %s %s) %s))" % (off, cnt, off, off, cnt, r), t)
                except (Untranslatable, IndexError) as e:
                    untranslated(t, "a region: " + str(e))
            elif name in fn.ambiguous and (owner is not None or through_this(n)):
                seen.add(key)
                untranslated(t, "a call of %s, whose bodies of that name state different preconditions (the dump "
                                "names no declaration a call reaches)" % name)
            elif owner is not None and name and (fn.pres.get(name) or F["pre"].get("%s#%d" % (name, len(args)))):
                seen.add(key)
                untranslated(t, "a call of %s, which has a precondition, through another object (%s): the size it "
                                "would be checked against is that object's" % (name, owner))
            elif owner is None and name and (fn.pres.get(name) or F["pre"].get("%s#%d" % (name, len(args)))):
                seen.add(key)
                pres = fn.pres.get(name, []) + F["pre"].get("%s#%d" % (name, len(args)), [])
                try:
                    vals = {"s": fn.this_size()}
                    for i, p in enumerate(fn.params.get(name, [])[:len(args)]):
                        if p and any(re.search(r"(?<![\w#])%s(?!\w)" % re.escape(p), x) for x in pres):
                            vals[p] = fn.tr(args[i])
                    for pre in pres:
                        emit("the call meets %s's precondition %s" % (name, pre), subst(pre, vals), t)
                except Untranslatable as e:
                    untranslated(t, "an argument of a call with a precondition: " + str(e))
            elif k == "CXXMemberCallExpr" and owner is not None and name == "substr" and args \
                    and lib_type(object_type(n))[0] == "std" and lib_type(object_type(n))[1] in TEXT_NAMES:
                # [string.view.ops], [string.ops]: substr(pos, n) throws out_of_range where pos > size(): the position
                # lies within the text and one past, the size as o.size() reads it (DESIGN 1337, fix round 1)
                seen.add(key)
                try:
                    emit("the position lies within %s and one past" % owner,
                         "(bvule %s %s)" % (fn.tr(args[0]), fn.owner_size(fn.object_key(n), n, owner)), t)
                except Untranslatable as e:
                    untranslated(t, "a substr's position: " + str(e))
    for x in inner:
        sites(fn, x, ctx, out, seen)


def _line(src, n):
    rg = proof_ast.node_range(n)
    return src.count("\n", 0, rg[0]) + 1 if rg else 0


def _all(n, kind):
    """every node of a kind under n, n included"""
    out = []
    stack = [n]
    while stack:
        x = stack.pop()
        if not isinstance(x, dict):
            continue
        if x.get("kind") == kind:
            out.append(x)
        stack.extend(x.get("inner", []))
    return out


def bodies(node, out, src=None, path=None):
    k = node.get("kind") or ""
    if k.endswith("SpecializationDecl"):
        return
    if k in proof_ast.FUNCS:
        for x in node.get("inner", []):
            if x.get("kind") == "CompoundStmt":
                out.append((node.get("name"), node, x, src, path))
            elif x.get("kind") == "CoroutineBodyStmt":
                # a coroutine's body: the braces the author wrote, its first child; the rest is the compiler's (the
                # promise, the suspensions at the start and the end) (DESIGN 1337, fix round 2: a coroutine was never
                # read)
                body = next((y for y in x.get("inner", []) if isinstance(y, dict) and y.get("kind") == "CompoundStmt"), None)
                if body is not None:
                    out.append((node.get("name"), node, body, src, path))
        return
    for x in node.get("inner", []):
        if isinstance(x, dict):
            bodies(x, out, src, path)


def constants(F, root, cmd, front, path, src):
    """({name: smt}, {name: [(file, offset)]}) of the constants a source file keeps in its unnamed namespace (a const
    of a size type whose initialiser translates; a site reads one by its value), and the declarations of the unit that
    hold each one's name (file and offset None: inside another declaration)"""
    out = {}
    inc = ([front] if front else []) + [root]
    tu = "#include <%s>\n" % path
    for o in dumped(cmd + ["-UNDEBUG"], inc, tu, "(anonymous namespace)"):
        qt = qual(o)
        if o.get("kind") != "VarDecl" or not qt.startswith("const ") or not SIZE_TYPE.match(qt) or not o.get("inner"):
            continue
        try:
            out[o["name"]] = Fn(o["name"], src, F, {}).tr([x for x in o["inner"] if isinstance(x, dict)][0])
        except (Untranslatable, KeyError, IndexError):
            pass
    # a constant is read by its name where a body names it bare: only a name no other variable, member or enumerator
    # of the unit holds outside a function (a class's static member, a base's, another namespace's variable), which a
    # body's lookup might find first (DESIGN 1337, fix round 8). The compiler names no declaration a reference reaches,
    # so the unit's declarations of that name are listed here and counted by obligations(), which knows the bodies: the
    # dump's filter matches a part of a qualified name and prints each match whole; a declaration printed alone is
    # placed by its file and offset (a local of a body the facts read hides nothing from another body), one inside
    # another match (a class's member) hides; a parameter, a template's parameter and a function hide nothing (a
    # reference to a function is no VarDecl)
    places = {}
    for nm in out:
        places[nm] = []
        for o in dumped(cmd + ["-UNDEBUG"], inc, tu, nm):
            if o.get("name") == nm and o.get("kind") in HIDES:
                places[nm].append((proof_ast.file_of(o, root), (o.get("loc") or {}).get("offset")))
            elif o.get("name") != nm:
                places[nm] += [(None, None) for x in _outside_functions(o)
                               if x.get("name") == nm and x.get("kind") in HIDES]
    return out, places


# the declarations that may hide a constant of a source's unnamed namespace from a body's lookup
HIDES = ("VarDecl", "FieldDecl", "EnumConstantDecl", "BindingDecl", "VarTemplateDecl", "IndirectFieldDecl")


def _outside_functions(n):
    """every node under n, n included, but a function's or a lambda's insides"""
    out, stack = [], [n]
    while stack:
        x = stack.pop()
        if isinstance(x, dict):
            out.append(x)
            if x.get("kind") not in proof_ast.FUNCS + ("LambdaExpr", "FunctionTemplateDecl"):
                stack.extend(x.get("inner", []))
    return out


def dumped(cmd, includes, tu, flt):
    """proof_ast.dump, each type naming an alias declaration of the same dump (typeAliasDeclId) given that
    declaration as `_alias`, so that resolved() reads a name seen through an alias from it; ids are addresses of
    one compiler process, so a declaration is matched within its own dump alone. The names of its
    using-declarations go to USING_NAMES"""
    out = proof_ast.dump(cmd, includes, tu, flt)
    nodes, stack = [], list(out)
    while stack:
        x = stack.pop()
        if isinstance(x, dict):
            nodes.append(x)
            stack.extend(y for y in x.get("inner", []) if isinstance(y, dict))
    decls = {x["id"]: x for x in nodes if x.get("kind") in ("TypeAliasDecl", "TypedefDecl") and x.get("id")}
    for x in nodes:
        t = x.get("type")
        if isinstance(t, dict) and t.get("typeAliasDeclId") in decls:
            t["_alias"] = decls[t["typeAliasDeclId"]]
        if x.get("kind") == "UsingDecl" and x.get("name"):
            USING_NAMES.add(x["name"])
    return out


def obligations(F, root, cmd, front=None):
    USING_NAMES.clear()
    header = F["header"]
    tops, fns, seen_bodies = [], [], set()
    consts, places, reals = {}, {}, {}
    # the header's bodies, then each source file's (DESIGN 1337): a body is read from the file it stands in
    for path in [header] + F["sources"]:
        hdir = front if front and os.path.exists(os.path.join(front, path)) else root
        fsrc = proof_ast.read_source(os.path.join(hdir, path))
        real = os.path.realpath(os.path.join(hdir, path))
        tu = "#include <%s>\n" % path
        for flt in F["filter"]:
            for o in dumped(cmd + ["-UNDEBUG"], ([front] if front else []) + [root], tu, flt):
                if path == header and o.get("loc", {}).get("file", "").endswith(header):
                    tops.append((o, fsrc, path))
                elif path != header and proof_ast.file_of(o, hdir) == real:
                    tops.append((o, fsrc, path))
        reals[path] = real
        if path != header:
            c, pl = constants(F, root, cmd, front, path, fsrc)
            consts.update(c)
            places.update(pl)
    for t, fsrc, path in tops:
        bodies(t, fns, fsrc, path)
    # a constant's name held by one declaration of the unit alone, outside the bodies read (constants())
    inside = [(reals[path], proof_ast.node_range(decl)) for name, decl, body, src, path in fns]
    for nm in list(consts):
        held = [f for f, off in places.get(nm, [])
                if f is None or off is None or not any(f == rf and rg and rg[0] <= off < rg[1] for rf, rg in inside)]
        if len(held) != 1:
            del consts[nm]
    params, pres, ptypes = {}, {}, {}
    for name, decl, body, src, path in fns:
        params.setdefault(name, [p.get("name") for p in decl.get("inner", []) if p.get("kind") == "ParmVarDecl"])
        ptypes.setdefault(name, []).append([qual(p) for p in decl.get("inner", [])
                                            if p.get("kind") == "ParmVarDecl"])
    leads = {}
    for name, decl, body, src, path in fns:
        # a member's leading asserts are its precondition, checked at every call of it in the header
        probe = Fn(name, src, F, params)
        lead = []
        for st in [x for x in body.get("inner", []) if isinstance(x, dict)]:
            a = asserted(probe, st)
            if not a:
                break
            lead += a
        names = [p.get("name") for p in decl.get("inner", []) if p.get("kind") == "ParmVarDecl"]
        leads.setdefault(name, set()).add((tuple(lead) if not probe.facts else ("<untranslated>",), tuple(names)))
    # a call finds its function by name alone (the dump names no declaration a call reaches): where the bodies of one
    # name (overloads, a class of that name in another namespace the filter's text matched) state different leading
    # asserts, or one over other parameter names, no precondition is the call's; such a call is left untranslated
    # (DESIGN 1337, fix round 8: the first body of a name gave every call of the name its precondition)
    ambiguous = set()
    for name, forms in leads.items():
        if len({f[0] for f in forms}) > 1 or (any(f[0] for f in forms) and len({f[1] for f in forms}) > 1):
            ambiguous.add(name)
            continue
        lead = list(next(iter(forms))[0])
        if lead and lead != ["<untranslated>"]:
            pres[name] = lead
    for name, pl in F["pre"].items():
        if "#" not in name:
            pres.setdefault(name, [])
            pres[name] = pres[name] + [x for x in pl if x not in pres[name]]
    # every function of the header that changes the size: it stores it, or calls one that does (to a fixpoint);
    # each call of one must be described by a size effect or the `mutating` line, else S6 (the facts would miss a
    # change of the size)
    changes = set()
    grew = True
    while grew:
        grew = False
        for name, decl, body, src, path in fns:
            if name in changes:
                continue
            stores = any(own_stored(Fn(name, src, F, params), x) is not None for x in _all(body, "BinaryOperator"))
            calls = any(through_this(c) and call_name(c) in changes
                        for c in _all(body, "CallExpr") + _all(body, "CXXMemberCallExpr"))
            if stores or calls:
                changes.add(name)
                grew = True
    out, seen = [], set()
    missed = set()
    for name, decl, body, src, path in fns:
        _SRC[0] = src
        for c in _all(body, "CallExpr") + _all(body, "CXXMemberCallExpr"):
            cn = call_name(c)
            if through_this(c) and cn in changes and cn not in F["size"] and not (F["mutating"] and F["mutating"].match(cn)) \
                    and cn != name and (name, cn) not in missed:
                missed.add((name, cn))
                out.append({"line": _line(src, c), "file": path, "fn": name, "text": cn, "ob": None, "missed": True,
                            "what": "a call that changes the size, with no size effect and not in the mutating line"})
    # the layouts of the records of the unit a body stands in, made once and only where a const member function's
    # body holds a value of a class and the rest of its reading has not refused it (DESIGN 1574, fix round 3)
    layouts = {}

    def layouts_of(path):
        if path not in layouts:
            layouts[path] = record_layouts(cmd + ["-UNDEBUG"], ([front] if front else []) + [root],
                                           "#include <%s>\n" % path)
        return layouts[path]
    for name, decl, body, src, path in fns:
        r = (path, proof_ast.node_range(body))
        if r in seen_bodies:
            continue
        seen_bodies.add(r)
        fn = Fn(name, src, F, params)
        fn.path = path
        fn.const_method = bool(re.search(r"\)\s*const\b", qual(decl)))
        if fn.const_method:
            fn.writes = (lambda decl=decl, body=body, path=path: body_writes(decl, body, lambda: layouts_of(path)))
        fn.consts = consts
        fn.pres = pres
        fn.ambiguous = ambiguous
        fn.changes = changes
        fn.ptypes = ptypes
        # the function's declarations, each with a name of its own, and how each use of one may change it (DESIGN
        # 1337, fix round 6)
        prepare(fn, decl, body)
        w, lv = written_names(body)
        # a scalar an escaping use reaches (a reference bound to it, its address, an argument by reference) is written
        # where the tool cannot see: it is never translated (DESIGN 1337, fix round 6)
        fn.ssa = (defined_by_assignment(body) & w) - fn.esc_scalars
        fn.written = (w - fn.ssa) | fn.esc_scalars
        fn.loop_vars = lv - fn.esc_scalars
        ps = [p.get("name") for p in decl.get("inner", []) if p.get("kind") == "ParmVarDecl"]
        key = (name or "").replace(" ", "")
        ctx = ["(bvule s N)"] + F["pre"].get(key, []) + F["pre"].get("%s#%d" % (key, len(ps)), [])
        # an assumed fact, carried by a premise or an argued step: over the function's parameters and const locals
        # by their names (a name the function declares twice is refused, but in the `each <count>` form, one fact per
        # declaration; DESIGN 1574), another object's size as {size:o}
        for a in F["assume"].get(key, []):
            def size_of(m):
                keys = fn.by_name.get(m.group(1), [])
                if len(keys) != 1:
                    raise proof_ast.Refused("the assume line of %s names {size:%s}, which the function declares %d "
                                            "times" % (name, m.group(1), len(keys)))
                return fn.owner_size(keys[0])
            each = re.match(r"^each\s+(\d+)\s+(.*)$", a, re.S)
            a = re.sub(r"\{size:(\w+)\}", size_of, each.group(2) if each else a)
            try:
                if each:
                    facts = fn.names_each(a, "the assume line of %s" % name, int(each.group(1)))
                else:
                    facts = [fn.names(a, "the assume line of %s" % name)]
            except Untranslatable as e:
                raise proof_ast.Refused(str(e))
            for a in facts:
                fn.assumes.append(a)
                ctx.append(a)
                for v in re.findall(r"(?<![\w#{:])([a-z_]\w*)", a):
                    if not re.match(r"^(bv\w*|not|and|or|ite|_)$", v):
                        fn.var(v)
        first = len(out)
        fn.entry_ctx = list(ctx)
        sites(fn, body, ctx, out, seen)
        if not fn.ended:
            check_end(fn, fn.last_ctx, out, _line(src, body) + src[proof_ast.node_range(body)[0]:proof_ast.node_range(body)[1]].count("\n"))
        # a body control may enter at a label (a goto, a setjmp, a case label inside a statement of its switch): the
        # walk in order of its statements decides nothing of it, every obligation stays untranslated (DESIGN 1337,
        # fix round 2)
        why = jump_in(body)
        for o in out[first:]:
            o.setdefault("file", path)
            if why and o.get("ob") is not None:
                o["ob"] = None
                o["what"] = "not translated: %s in the function (its statements are not run in their order)" % why
    return out


def where(o, header, wide=True):
    """a site's place: its line in the header, `<file>:<line>` in a source file"""
    if o.get("file", header) == header:
        return ("line %4d" if wide else "line %d") % o["line"]
    return "%s:%d" % (o["file"], o["line"])


def smt(out):
    lines = ["(set-option :produce-models true)", "(set-option :timeout %d)" % (QUERY_CAP * 1000)]
    for i, o in enumerate(out):
        if o["ob"] is None:
            continue
        lines.append('(push)\n(echo "site %d")' % i)
        words = set(re.findall(r"(?<![\w#])([A-Za-z_]\w*)", " ".join(o["ctx"]) + " " + o["ob"]))
        names = set(o["free"]) | {"s", "N", "sz"} | {w for w in words if not re.match(r"^(bv\w*|not|and|or|ite|_)$", w)}
        for v in sorted(names):
            lines.append("(declare-const %s (_ BitVec %d))" % (v, BITS))
        for c in o["ctx"]:
            lines.append("(assert %s)" % c)
        # first the facts alone: they must have a model, else the obligation would hold of nothing (vacuous)
        lines.append("(check-sat)\n(assert (not %s))\n(check-sat)\n(pop)" % o["ob"])
    return "\n".join(lines) + "\n"


def run_z3(z3, path, mem_mb, cap):
    """z3 over the file under the caps: (stdout, None) or (partial stdout, the reason it was stopped)"""
    p = subprocess.Popen([z3, "-smt2", "-memory:%d" % mem_mb, "-T:%d" % cap, path], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    stopped = []

    def watch():
        t0 = time.time()
        while p.poll() is None:
            r = subprocess.run(["ps", "-o", "rss=", "-p", str(p.pid)], capture_output=True, text=True)
            rss_kb = int(r.stdout.strip() or 0)
            if rss_kb > mem_mb * 1024:
                stopped.append("resident memory %d MB past the cap of %d MB" % (rss_kb // 1024, mem_mb))
                p.kill()
                return
            if time.time() - t0 > cap + 5:
                stopped.append("no end within %d s" % cap)
                p.kill()
                return
            time.sleep(0.25)

    w = threading.Thread(target=watch, daemon=True)
    w.start()
    so, _ = p.communicate()
    w.join()
    if not stopped and p.returncode != 0:
        tail = " ".join(so.strip().splitlines()[-2:])[:200]
        stopped.append("z3 ended with status %d (its own cap of %d MB or %d s, or an error): %s" % (p.returncode, mem_mb, cap, tail))
    return so, (stopped[0] if stopped else None)


def definitional(F, z3, mem_mb):
    """the `result` lines that only define their fresh name: for every size at most N and every argument, some result
    meets the line. A line that also constrains another value (`(bvult {r} {0})` says {0} is not zero) would be
    assumed of that value at every call, on every path after it: S7, and the line is not used (DESIGN 1337, fix round
    6: such a line made sites hold outside the call's path)"""
    findings = []
    for name, fact in sorted(F["result"].items()):
        body = re.sub(r"\{r\}", "result__r", fact)
        body = re.sub(r"\{s\}", "s", body)
        body = re.sub(r"\{x\}", "arg__x", body)
        body = re.sub(r"\{(\d+)\}", lambda m: "arg__%s" % m.group(1), body)
        words = set(re.findall(r"(?<![\w#])([A-Za-z_]\w*)", body)) - {"result__r"}
        words = {w for w in words if not re.match(r"^(bv\w*|not|and|or|ite|_|BitVec)$", w)} | {"s", "N"}
        q = ["(set-option :timeout %d)" % (QUERY_CAP * 1000)]
        q += ["(declare-const %s (_ BitVec %d))" % (w, BITS) for w in sorted(words)]
        q += ["(assert (bvule s N))", "(assert (not (exists ((result__r (_ BitVec %d))) %s)))" % (BITS, body), "(check-sat)"]
        with tempfile.NamedTemporaryFile("w", suffix=".smt2", delete=False) as f:
            f.write("\n".join(q) + "\n")
        try:
            so, stopped = run_z3(z3, f.name, mem_mb, QUERY_CAP + 5)
        finally:
            os.remove(f.name)
        answer = (so.strip().splitlines() or ["no answer"])[-1].strip()
        if stopped or answer != "unsat":
            findings.append("S7 the result line of %s, %s, does more than define its result (for some size and "
                            "arguments no result meets it: z3 answers %s): not used" % (name, fact, stopped or answer))
            del F["result"][name]
    return findings


def main(argv):
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in argv), [])
    opts = {"--root": None, "--front": None, "--z3": None, "--smt": None, "--cxx": None, "--cxx-flags": None, "--mem-mb": "4096", "--cap": "600"}
    pos = []
    while args:
        a = args.pop(0)
        if a in opts and args:
            opts[a] = args.pop(0)
        else:
            pos.append(a)
    if len(pos) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    root = os.path.abspath(opts["--root"] or os.path.dirname(HERE))
    if opts["--z3"]:
        z3 = opts["--z3"] if opts["--z3"] != "none" and os.access(opts["--z3"], os.X_OK) else None
    else:
        z3 = shutil.which("z3") or ("/opt/homebrew/bin/z3" if os.path.exists("/opt/homebrew/bin/z3") else None)
    findings = []
    try:
        F = parse_facts(os.path.abspath(pos[0]))
        if z3:
            findings += definitional(F, z3, int(opts["--mem-mb"]))
        out = obligations(F, root, proof_ast.compiler(opts["--cxx"], opts["--cxx-flags"]),
                          os.path.abspath(opts["--front"]) if opts["--front"] else None)
    except proof_ast.Refused as e:
        print("proof_sizes: %s" % e, file=sys.stderr)
        return 2
    # an argued line carries only a site the tool leaves untranslated: a site z3 decides stays with z3, so that no
    # line of prose hides an obligation it refutes (DESIGN 1298, fix round 1)
    decided = {(o["fn"], "".join((o["text"] or "").split())) for o in out if o["ob"] is not None}
    for o in out:
        if o.get("missed"):
            findings.append("S6 %s %s: %s: %s" % (where(o, F["header"], False), o["fn"], o["text"], o["what"]))
            continue
        if o["ob"] is None:
            key = (o["fn"], "".join((o["text"] or "").split()))
            if key in F["argued"]:
                F["argued"][key][1] = True
                o["what"] += " (argued: %s)" % F["argued"][key][0]
            else:
                findings.append("S2 %s %s: %s: %s, and no `argued` line carries it" % (where(o, F["header"], False), o["fn"], o["text"], o["what"]))
    for (fn, t), (label, used, said) in F["argued"].items():
        if not used:
            findings.append("S3 the argued line `%s: %s` names no site the tool leaves untranslated%s"
                            % (fn, said, " (z3 decides that site; an argued line cannot carry it)" if (fn, t) in decided else ""))
    translated = [o for o in out if o["ob"] is not None and not o.get("given")]
    path = opts["--smt"] or os.path.join(tempfile.mkdtemp(prefix="proof_sizes."), "sizes.smt2")
    with open(path, "w") as f:
        f.write(smt(out))
    if not z3:
        for f in findings:
            print(f)
        print("proof_sizes: no z3 on this machine: the %d obligations (written to %s) are NOT decided" % (len(translated), path))
        return 77
    t0 = time.time()
    so, stopped = run_z3(z3, path, int(opts["--mem-mb"]), int(opts["--cap"]))
    answers, facts_hold, undecided = {}, {}, 0
    cur, seen_first = None, False
    for l in so.splitlines():
        m = re.match(r"^site (\d+)$", l.strip())
        if m:
            cur, seen_first = int(m.group(1)), False
        elif cur is not None and l.strip() in ("sat", "unsat", "unknown"):
            if not seen_first:
                facts_hold[cur], seen_first = l.strip(), True
            else:
                answers[cur] = l.strip()
                cur = None
    for i, o in enumerate(out):
        if o["ob"] is None:
            print("     %s %s: %s: %s" % (where(o, F["header"]), o["fn"], o["text"], o["what"]))
            continue
        a = answers.get(i, "not decided")
        if facts_hold.get(i) is None or (a == "not decided" and stopped):
            a = "not decided"
            undecided += 1
            print("%-6s %s %s: %s: %s" % ("-", where(o, F["header"]), o["fn"], " ".join(o["text"].split()), o["what"]))
            continue
        if o.get("given"):
            # an assume fact applied to a value: its context must keep a model (DESIGN 1574)
            print("%-6s %s %s: %s: %s" % ("given" if facts_hold.get(i) == "sat" else "denied", where(o, F["header"]), o["fn"],
                                          o["text"], o["what"]))
            if facts_hold.get(i) != "sat":
                findings.append("S8 %s %s: %s: the path's context with the fact has no model (%s): an assume may add what "
                                "the tool cannot see, never deny what it can" % (where(o, F["header"], False), o["fn"],
                                                                                o["text"], facts_hold.get(i)))
            continue
        if facts_hold.get(i) != "sat":
            a = "vacuous"
        print("%-6s %s %s: %s: %s" % ("holds" if a == "unsat" else a, where(o, F["header"]), o["fn"], " ".join(o["text"].split()), o["what"]))
        if a == "vacuous":
            findings.append("S5 %s %s: %s: the facts there have no model (%s): the obligation would hold of nothing"
                            % (where(o, F["header"], False), o["fn"], " ".join(o["text"].split()), facts_hold.get(i, "not decided")))
        elif a != "unsat":
            findings.append("S1 %s %s: %s: %s: %s" % (where(o, F["header"], False), o["fn"], " ".join(o["text"].split()), o["what"],
                                                          "a counterexample exists" if a == "sat" else a))
    if stopped or undecided:
        findings.append("S4 z3 did not fit, %d obligations not decided: %s" % (undecided, stopped or "no answer"))
    for f in findings:
        print(f)
    print("proof_sizes: %s: %d sites, %d obligations decided by z3 in %.1f s (%d hold), %d argued; findings: %d"
          % (F["header"], sum(1 for o in out if not o.get("given")), len(translated), time.time() - t0, sum(1 for i, a in answers.items() if a == "unsat" and facts_hold.get(i) == "sat"
                                                                            and not out[i].get("given")),
             sum(1 for v in F["argued"].values() if v[1]), len(findings)))
    if not opts["--smt"]:
        os.remove(path)
        os.rmdir(os.path.dirname(path))
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
