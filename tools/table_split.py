#!/usr/bin/env python3
"""The data tables of a generated header split between the header and the
library (DESIGN 570/571), as the generators write them.

A namespace-scope `inline constexpr` array of at least MIN_BYTES of source
becomes `SGCL_API extern const T name[N];` in its header and
`constexpr T name[] = ...;` in src/<path>.cpp (constant-initialised, the
declaration's external linkage). Structs of pointers to them stay constexpr
in the header: an extern array's address is a constant expression. The
tables constant evaluation reads (constexpr and consteval code, static_asserts)
stay whole in the header: TABLE_KEEP of the module's tools/move_bodies.d file.

The headers split and the names kept come from the modules' files,
tools/move_bodies.d/<module>.py:
    TABLE_HEADERS   the generated headers whose tables split
    TABLE_KEEP      {header: names that stay in it}
    TABLE_FORM      {header: "data"}: the time module's form (its package's):
                    arrays of 2 KB of source or more, `SGCL_API extern T const
                    name[N];   // src/<path>.cpp` in the header, `constinit T
                    const name[N] = ...;` in the source; otherwise "tables"
                    (txt's: 512 B, constexpr definitions)

The generators call write(path, text) with the whole header (or open
output(path) and write into it); the header and its source are written when
they changed. Run as a program it splits headers on disk:

    python3 tools/table_split.py header...      (from the root of the tree)
"""
import bisect, io, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import move_bodies as mb

MIN_BYTES = 512
DATA_MIN_BYTES = 2048
TABLE_HEADERS, TABLE_KEEP, TABLE_FORM = set(), {}, {}

def _load_tables(here=os.path.join(os.path.dirname(os.path.abspath(__file__)), "move_bodies.d")):
    for f in sorted(os.listdir(here)) if os.path.isdir(here) else ():
        if not f.endswith(".py"):
            continue
        tables = {}
        exec(compile(open(os.path.join(here, f)).read(), os.path.join(here, f), "exec"), tables)
        TABLE_HEADERS.update(tables.get("TABLE_HEADERS", ()))
        TABLE_FORM.update(tables.get("TABLE_FORM", {}))
        for header, names in tables.get("TABLE_KEEP", {}).items():
            if header in TABLE_KEEP:
                sys.exit(f"{f}: TABLE_KEEP[{header}] given twice")
            TABLE_KEEP[header] = set(names)

_load_tables()

#------------------------------------------------------------------------------
# The namespace-scope constexpr variables of a header
#------------------------------------------------------------------------------
def scan(t):
    """(start, end, namespaces, head) of every namespace-scope
    `[inline] [static] constexpr` variable of the text t"""
    m, _ = mb.mask(t)
    m = m.replace("﻿", " ")
    out = []
    n = len(m)
    def scope(i, ns):
        decl = i
        while i < n:
            ch = m[i]
            if ch in " \t\n":
                i += 1; continue
            if ch == "(":
                i = mb.match_close(m, i, "(", ")") + 1; continue
            if ch == "[":
                i = mb.match_close(m, i, "[", "]") + 1; continue
            if ch == "}":
                return i + 1
            if ch == ";":
                hs = " ".join(m[decl:i].split())
                if re.match(r"^(alignas\s*\([^)]*\)\s*)?(inline\s+)?(static\s+)?constexpr\b", hs) and "(" not in hs.split("=")[0].split("{")[0]:
                    out.append((decl + len(m[decl:i]) - len(m[decl:i].lstrip()), i + 1, ns, hs))
                i += 1; decl = i; continue
            if ch == "<":
                if m[decl:i].strip().endswith("template"):
                    i = mb.skip_angles(m, i); continue
            if ch == "{":
                head = " ".join(m[decl:i].split())
                if re.match(r"^(inline\s+)?namespace\b", head) and "=" not in head:
                    i = scope(i + 1, ns + [head]); decl = i; continue
                if head.endswith("=") or (head and "(" not in head and re.search(r"[\w\]>]$", head)
                        and not re.match(r"^(\[\[.*?\]\]\s*)*(template|class|struct|union|enum|namespace|inline namespace|extern)\b", head)):
                    i = mb.match_close(m, i, "{", "}") + 1; continue
                i = mb.match_close(m, i, "{", "}") + 1
                # a class body ends with ';'
                if re.match(r"^(template\s*<.*>\s*)?(class|struct|union|enum)\b", head):
                    while i < n and m[i] != ";":
                        i += 1
                    i += 1
                decl = i; continue
            i += 1
        return i
    scope(0, [])
    return m, out

def qualified(ns, name):
    parts = []
    for h in ns:
        h = re.sub(r"^(inline\s+)?namespace\s*", "", h)
        h = re.sub(r"\binline\s+\w+", "", h).replace(" ", "")
        parts += [p for p in h.split("::") if p]
    return "::".join(parts + [name])

def parse_decl(hs):
    """(alignas, type, name, extents) of `inline constexpr T name[..]... = `"""
    lhs = re.split(r"\s*(=|\{)", hs, maxsplit=1)[0]
    al = ""
    am = re.match(r"^(alignas\s*\([^)]*\))\s*", lhs)
    if am:
        al = am.group(1); lhs = lhs[am.end():]
    lhs = re.sub(r"^inline\s+", "", lhs)
    lhs = re.sub(r"^constexpr\s+", "", lhs)
    dm = re.match(r"^(.*?)\s*\b([A-Za-z_]\w*)\s*((?:\[[^\]]*\]\s*)+)$", lhs)
    if not dm:
        return None
    return al, dm.group(1).strip(), dm.group(2), re.findall(r"\[([^\]]*)\]", dm.group(3))

#------------------------------------------------------------------------------
# The first extent of an array declared with []
#------------------------------------------------------------------------------
SIMPLE_ESCAPES = set("ntrabfv\\'\"?")

def literal_units(prefix, body):
    """the code units of a string literal's body (without the terminator)"""
    width = {"": 1, "u8": 1, "u": 2, "U": 4, "L": 4}[prefix]
    units, i, n = 0, 0, len(body)
    def of(cp):
        if width == 1:
            return 1 if cp < 0x80 else 2 if cp < 0x800 else 3 if cp < 0x10000 else 4
        if width == 2:
            return 2 if cp >= 0x10000 else 1
        return 1
    while i < n:
        c = body[i]
        if c != "\\":
            units += of(ord(c)); i += 1; continue
        e = body[i + 1]
        if e in "01234567":
            j = i + 1
            while j < n and j < i + 4 and body[j] in "01234567":
                j += 1
            units += 1; i = j
        elif e == "x":
            j = i + 2
            while j < n and body[j] in "0123456789abcdefABCDEF":
                j += 1
            units += 1; i = j
        elif e in "uU":
            k = 4 if e == "u" else 8
            units += of(int(body[i + 2:i + 2 + k], 16)); i += 2 + k
        elif e in SIMPLE_ESCAPES:
            units += 1; i += 2
        else:
            raise ValueError("escape \\" + e)
    return units

def first_extent(t, m, a, b):
    """the elements of the initializer of the declaration t[a:b]"""
    j = a
    while m[j] not in "={":
        if m[j] == "[":
            j = mb.match_close(m, j, "[", "]")
        j += 1
    if m[j] == "=":
        j += 1
    while m[j] in " \t\n":
        j += 1
    if m[j] == "{":
        e = mb.match_close(m, j, "{", "}")
        items, d, cur = 0, 0, ""
        for ch in m[j + 1:e]:
            if ch in "({[":
                d += 1
            elif ch in ")}]":
                d -= 1
            if ch == "," and d == 0:
                items += 1 if cur.strip() else 0; cur = ""
            else:
                cur += ch
        return items + (1 if cur.strip() else 0)
    # a string literal, or adjacent ones
    units, prefix = 0, None
    for lm in re.finditer(r'(u8|u|U|L)?"((?:[^"\\\n]|\\.)*)"', t[j:b]):
        p = lm.group(1) or ""
        if prefix is not None and p != prefix:
            raise ValueError("mixed prefixes")
        prefix = p
        units += literal_units(p, lm.group(2))
    if prefix is None:
        raise ValueError("no initializer")
    return units + 1

#------------------------------------------------------------------------------
# The split
#------------------------------------------------------------------------------
def src_path(header):
    # a header of the library's own (src/, DESIGN 571): its source beside it
    if header.startswith("src/"):
        return header[:-2] + ".cpp"
    return mb.src_path(header)

def split(header, t):
    """(the header's text, its source's text or None) of the whole header t"""
    if header not in TABLE_HEADERS:
        return t, None
    keep = TABLE_KEEP.get(header, set())
    data = TABLE_FORM.get(header) == "data"
    sp = src_path(header)
    m, vs = scan(t)
    directives = mb.Src(t).directives
    dir_offs = [d[0] for d in directives]
    snaps = mb.condition_snapshots(directives)
    def cond_at(pos):
        k = bisect.bisect_right(dir_offs, pos) - 1
        return snaps[k][0] if k >= 0 else []
    edits, defs = [], []
    for a, b, ns, hs in vs:
        if b - a < (DATA_MIN_BYTES if data else MIN_BYTES):
            continue
        if "[" not in hs.split("=")[0].split("{")[0]:
            continue
        pd = parse_decl(hs)
        if not pd:
            continue
        al, typ, name, dims = pd
        q = qualified(ns, name)
        if q in keep or name in keep:
            continue
        d0 = dims[0].strip() or str(first_extent(t, m, a, b))
        dims_txt = "[" + d0 + "]" + "".join("[" + x + "]" for x in dims[1:])
        decl = (al + " " if al else "") + "SGCL_API extern " + typ + " const " + name + dims_txt + ";"
        if data:
            decl += "   // " + sp
            j = a
            while m[j] != "=":
                j += 1
            dtext = (al + " " if al else "") + "constinit " + typ + " const " + name + dims_txt + " = " + t[j + 1:b].lstrip()
        else:
            dtext = re.sub(r"^((?:alignas\s*\([^)]*\)\s*)?)inline\s+", r"\1", t[a:b], count=1)
        edits.append((a, b, decl))
        ind = "    " * len(ns)
        ls = t.rfind("\n", 0, a) + 1
        defs.append((ns, cond_at(a), mb.reindent(dtext, (a - ls) - len(ind), ind)))
    if not edits:
        return t, None
    out = t
    for a, b, r in sorted(edits, reverse=True):
        out = out[:a] + r + out[b:]
    out = out.replace("#pragma once\n", "#pragma once\n\n#include <sgcl/core/detail/api.h>   // SGCL_API\n"
                      + ("" if data else "// the arrays are declared here, defined in " + sp + " (DESIGN 570)\n"), 1)
    cpp = mb.LICENSE
    # the line naming the third-party data the header carries, its holder and
    # its licence (NOTICE), goes with the data into the source too
    head = t[:t.find("#pragma once")]
    named = re.search(r"^// Data: .*\n", head, re.M)
    if named:
        rule = cpp.rstrip("\n").rsplit("\n", 1)[1] + "\n"
        cpp = cpp[:-len(rule)] + named.group(0) + rule
    if data:
        cpp += "// The data of " + header + " (DESIGN 571: constant data compiled once, in the library)\n"
    else:
        cpp += "// The tables of " + header + " (DESIGN 570: the compiled library), constant-\n"
        cpp += "// initialised, declared extern const in the header\n"
    if header in mb.PARENT:
        cpp += '#include <' + mb.PARENT[header] + '>   // ' + os.path.basename(header) + " compiles after it\n"
    cpp += '#include <' + header + '>\n\n'
    cur, open_cond = [], None
    for ns, cond, d in defs:
        if ns != cur:
            if open_cond:
                cpp += "#endif\n"; open_cond = None
            for k in range(len(cur) - 1, -1, -1):
                cpp += "    " * k + "}\n"
            if cur:
                cpp += "\n"
            for k, o in enumerate(ns):
                cpp += "    " * k + o + " {\n"
            cur = ns
        c = " && ".join("(" + x + ")" for x in cond) if cond else None
        if c != open_cond:
            if open_cond:
                cpp += "#endif\n"
            if c:
                cpp += "#if " + c + "\n"
            open_cond = c
        cpp += d + "\n\n"
    if open_cond:
        cpp += "#endif\n"
    cpp = cpp.rstrip("\n") + "\n"
    for k in range(len(cur) - 1, -1, -1):
        cpp += "    " * k + "}\n"
    return out, cpp

def write_text(path, text):
    """path written with text, when it changed"""
    if os.path.exists(path) and open(path, encoding="utf-8", newline="").read() == text:
        return
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)

def write(path, text):
    """the header path (relative to the root of the tree) written from its
    whole text t: split, its source beside it in src/"""
    h, cpp = split(path, text)
    write_text(path, h)
    sp = src_path(path)
    if cpp is not None:
        write_text(sp, cpp)
    elif path in TABLE_HEADERS and os.path.exists(sp) and re.search(r"// The (tables|data) of " + re.escape(path) + " ", open(sp, encoding="utf-8").read()):
        os.remove(sp)       # every table of the header stays in it now

class output(io.StringIO):
    """with output(path) as f: f.write(...) -- write(path, text) on exit"""
    def __init__(self, path):
        super().__init__()
        self.path = path
    def __exit__(self, kind, value, tb):
        if kind is None:
            write(self.path, self.getvalue())
        return super().__exit__(kind, value, tb)

if __name__ == "__main__":
    for h in sys.argv[1:]:
        write(h, open(h, encoding="utf-8").read())
