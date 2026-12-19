#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Hash tables of the library keyed without the per-process key, found in the source without compiling it.

The audit's group (g) (DESIGN 540): a table whose keys come from outside (the
names of a TOML table, a nonce, the subjects of a peer's certificates, the
values handed to mode()) hashes them with sgcl::detail::KeyedHash
(sgcl/core/detail/keyed_hash.h), never with std::hash, whose collisions are
the same in every process and can be made in advance. One line per finding,
`path:line: error: what`:

  table   a std::unordered_map, unordered_set, unordered_multimap or
          unordered_multiset whose hasher is not KeyedHash (left out, so
          std::hash, or another of the file's own); its key not a pointer
  call    a std::hash<T> used to hash (std::hash<T>()(x), std::hash<T>{}(x), a
          std::hash<T> object), T neither a pointer nor sgcl's string (whose
          std::hash is keyed)

and, as information (`path:line: info: what`, no failure: the scan cannot
tell whether the integers come from the input):

  integer a library map, set, multimap or multiset (sgcl's hash containers)
          keyed by an integer type with its hasher left out, so std::hash, the
          identity for an integer: in src/ of the modules that read outside
          data (INPUT_MODULES: net, encoding, codec, compress, office, txt,
          crypto, whose parsers read DER, PEM and the formats of keys).
          Integers read from the input (ids, offsets, lengths) chosen so they
          share a bucket make every lookup walk the bucket (RULES 5, Keys from
          input); a table whose integers the library numbers itself (indices
          0..n, counters) is right as it is and carries the mark with the
          reason

Not findings: a key or a T that is a pointer (an address is not chosen by the
input); a specialization (`struct std::hash<X>`, `friend struct std::hash<X>`,
a member of one defined out of it, `std::hash<X>::operator()`); a member type
of a table (`std::unordered_map<K, V>::iterator`: the table is reported where
it is declared);
a template parameter's default (`class Hash = std::hash<Key>`: the hasher of a
public container is the user's, as std's); comments and literals.

A place that is right as it is is listed in ALLOWED below with the reason,
by its file and a piece of its line, or carries `// lint-std-hash: ok
<reason>` on its line or on a comment line above it. An entry of ALLOWED
that matches nothing any more is reported as a warning.

  tools/lint_std_hash.py                 sgcl/ and src/ (the public headers and the library's own code)
  tools/lint_std_hash.py PATH ...        those files, or the headers under PATH
  tools/lint_std_hash.py --allowed       also print each allowed place and its reason
  tools/lint_std_hash.py --root TREE     another tree (PATHs relative to it; ALLOWED read against it)
  tools/lint_std_hash.py --no-info       without the information lines

Exit status: 1 when there is a finding (an error), else 0; information lines
do not change it. Its test: tests/tools/lint_std_hash_test.py (the ctest
lint_std_hash_test). Not wired into the build.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (file, a piece of the finding's first line, the reason)
ALLOWED = [
    # keys that are not the input's
    ("sgcl/net/http/serve.h", "std::unordered_map<FileStamp",
     "fstat's stamps of the files the program serves (device, inode, size, time): no peer chooses them; at most StrongDigestsMax"),
    ("sgcl/async/reactor.h", "std::unordered_map<Key, IoNode, KeyHash>",
     "a descriptor and a filter, given by the kernel"),
    ("sgcl/async/reactor.h", "std::hash<long>()",
     "the reactor's KeyHash: a descriptor and a filter, given by the kernel"),
    ("src/async/coroutine.cpp", "std::hash<std::thread::id>()",
     "a thread's id, not the input's"),
    ("src/core/detail/heap_snapshot.h", "std::unordered_map<std::thread::id, uint32_t>",
     "a thread's id, not the input's"),
    ("src/core/detail/heap_snapshot.h", "std::unordered_set<uint64_t> _stack_seen",
     "a thread's name index and a node index, both the snapshot's own counters"),
    ("src/txt/diff.cpp", "std::unordered_map<int, std::array<long, 4>> seen",
     "the units' interned numbers 0..m, given in order by intern() (its own table hashes the texts with hash_bytes)"),
    ("sgcl/encoding/json_schema.h", "std::unique_ptr<std::unordered_set<size_t>> item_set",
     "the positions 0..n of an array's items"),
    ("src/encoding/json_schema.cpp", "std::make_unique<std::unordered_set<size_t>>()",
     "item_set: the positions 0..n of an array's items"),
    ("sgcl/encoding/json_schema.h", "std::unordered_map<pair<const void*, const json*>, size_t, OpenRefHash> _refs_long",
     "pairs of addresses: a schema node and an instance node"),
    # keys that are keyed hashes already
    ("src/net/detail/mdns_engine.h", "std::unordered_map<uint64_t, std::vector<uint32_t>> cache_index",
     "mdns_key's values: hash_bytes (the per-process keyed hash) of the folded name and type"),
    # not a table
    ("sgcl/core/detail/nothrow_function.h", "is_std_function_object<std::hash<T>>",
     "a trait naming std::hash, no hashing"),
    # the public hashes of value types (std::hash<ip_address>, <big_integer>...): composed
    # inside their own specializations; whether they take the key is the owner's question
    ("sgcl/net/ip.h", "std::hash<sgcl::net::ip_address>()",
     "the public hash of ip_network and endpoint built on ip_address's: unkeyed, an open question for the owner"),
    ("src/math/big_float.cpp", "std::hash<sgcl::math::big_integer>()",
     "the public hash of big_float built on big_integer's: unkeyed, an open question for the owner"),
    ("sgcl/math/rational.h", "std::hash<big_integer> h;",
     "the public hash of rational built on big_integer's: unkeyed, an open question for the owner"),
]

MARK = "lint-std-hash: ok"
CONTAINER = re.compile(r"\bstd::unordered_(map|set|multimap|multiset)\s*<")
# sgcl's hash containers spelled as the library's code spells them (map<...>, sgcl::map<...>); std::map, a member
# (x.map<...>) and another qualifier's map are not them
LIBRARY_CONTAINER = re.compile(r"(?:multi)?(?:map|set)\b\s*<")
INTEGER = re.compile(r"^(?:const\s+)?(?:std::)?(?:(?:unsigned|signed)\s+)?(?:(?:long\s+long|long|short|int|char|unsigned|signed)(?:\s+int)?|"
                     r"size_t|ssize_t|ptrdiff_t|u?int(?:8|16|32|64)_t|u?int_(?:fast|least)(?:8|16|32|64)_t|u?intptr_t|uintmax_t|intmax_t|"
                     r"char8_t|char16_t|char32_t|wchar_t|byte|uint)$")
# The modules of src/ that read outside data (RULES 5, Keys from input; the item of DESIGN 1043)
INPUT_MODULES = ("net", "encoding", "codec", "compress", "office", "txt", "crypto")
STD_HASH = re.compile(r"\bstd::hash\s*<")
SGCL_STRINGS = {"string", "sgcl::string", "::sgcl::string", "const string", "const sgcl::string"}


def blank_comments_and_literals(text, keep_line_comments=False):
    """The text with comments, string and character literals as spaces (newlines kept); with keep_line_comments,
    a `//` comment stays as written (tools/lint_shared_ptr.py reads its marks there)."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(text[i:j] if keep_line_comments else " " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c == "R" and text.startswith('R"', i) and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            m = re.match(r'R"([^(\s]*)\(', text[i:])
            if not m:
                out.append(c)
                i += 1
                continue
            end = ")" + m.group(1) + '"'
            j = text.find(end, i + m.end())
            j = n if j < 0 else j + len(end)
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c == '"' or (c == "'" and not (i > 0 and text[i - 1].isalnum())):   # 1'000: a digit separator
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def template_args(code, at):
    """The top-level arguments of the template list whose '<' is at `at`, and the index past its '>'."""
    depth = 1
    parens = 0
    args = []
    start = at + 1
    i = at + 1
    while i < len(code) and depth:
        c = code[i]
        if c in "([{":
            parens += 1
        elif c in ")]}":
            parens -= 1
        elif parens == 0 and c == "<":
            depth += 1
        elif parens == 0 and c == ">" and code[i - 1] != "-":
            depth -= 1
            if depth == 0:
                args.append(code[start:i])
        elif parens == 0 and depth == 1 and c == ",":
            args.append(code[start:i])
            start = i + 1
        i += 1
    return [" ".join(a.split()) for a in args], i


def is_pointer(t):
    return t.rstrip().endswith("*")


def line_of(code, pos):
    return code.count("\n", 0, pos) + 1


def marked(lines, line):
    """`// lint-std-hash: ok` on the line or on the comment lines just above it."""
    if MARK in lines[line - 1]:
        return True
    k = line - 2
    while k >= 0 and lines[k].lstrip().startswith("//"):
        if MARK in lines[k]:
            return True
        k -= 1
    return False


def scan(path, rel, used):
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    lines = text.split("\n")
    code = blank_comments_and_literals(text)
    findings = []
    covered = set()   # the std::hash inside a table's arguments: the table's finding

    def report(pos, what):
        line = line_of(code, pos)
        if marked(lines, line):
            return
        source = lines[line - 1]
        for k, (file, piece, reason) in enumerate(ALLOWED):
            if file == rel and piece in source:
                used.add(k)
                findings.append((line, None, reason, source.strip(), None))
                return
        findings.append((line, what, None, source.strip(), None))

    for m in CONTAINER.finditer(code):
        kind = m.group(1)
        lt = m.end() - 1
        args, end = template_args(code, lt)
        for h in STD_HASH.finditer(code, lt, end):
            covered.add(h.start())
        if not args or code[end:].lstrip().startswith("::"):
            continue   # no arguments, or a member of the type (an iterator), not a table
        hasher_at = 2 if kind in ("map", "multimap") else 1
        key = args[0]
        hasher = args[hasher_at] if len(args) > hasher_at else ""
        if "KeyedHash" in hasher or is_pointer(key):
            continue
        what = "std::unordered_%s keyed by %s with %s, not KeyedHash" % (kind, key, hasher or "std::hash (the default)")
        report(m.start(), what)

    if any(rel.startswith("src/%s/" % m) for m in INPUT_MODULES) and any(s in code for s in ("map<", "set<", "map <", "set <")):
        for m in LIBRARY_CONTAINER.finditer(code):
            before = code[max(0, m.start() - 48):m.start()]
            q = re.search(r"((?:[\w.>]|::\s*)*)$", before).group(1)
            if q and not re.fullmatch(r"(?:::\s*)?sgcl\s*::\s*", q):
                continue   # another word (bitset), a member (x.map<...>), another qualifier's (std::map)
            if re.search(r"\b(?:class|struct|using|typename|template)\s*$", before):
                continue   # a declaration of the template or an alias's name, not a table
            kind = re.match(r"\w+", m.group(0)).group(0)
            args, end = template_args(code, m.end() - 1)
            hasher_at = 2 if kind in ("map", "multimap") else 1
            if not args or len(args) > hasher_at or not INTEGER.match(args[0]):
                continue
            line = line_of(code, m.start())
            if not marked(lines, line):
                findings.append((line, None, None, lines[line - 1].strip(),
                                 "sgcl::%s keyed by %s with std::hash (the identity for an integer): if the integers come "
                                 "from the input, a sorted vector or KeyedHash (RULES 5, Keys from input); else the mark "
                                 "with the reason" % (kind, args[0])))

    for m in STD_HASH.finditer(code):
        if m.start() in covered:
            continue
        before = code[max(0, m.start() - 200):m.start()]
        if re.search(r"\bstruct\s*$", before):
            continue   # a specialization, or a friend declaration of one
        if re.search(r"\b(class|typename)\s+\w+\s*=\s*$", before):
            continue   # a template parameter's default
        args, end = template_args(code, m.end() - 1)
        if code[end:].lstrip().startswith("::"):
            continue   # a specialization's member defined out of its class (std::hash<X>::operator())
        t = args[0] if args else ""
        if is_pointer(t) or t in SGCL_STRINGS:
            continue
        report(m.start(), "std::hash<%s> used to hash: KeyedHash for a key of the input" % t)
    return sorted(findings, key=lambda f: f[0])


def files_under(root, paths):
    for p in paths:
        p = os.path.join(root, p) if not os.path.isabs(p) else p
        if os.path.isfile(p):
            yield p
            continue
        for d, _, names in os.walk(p):
            for name in sorted(names):
                if name.endswith((".h", ".hpp", ".cpp")):
                    yield os.path.join(d, name)


def main(argv):
    show_allowed = "--allowed" in argv
    show_info = "--no-info" not in argv
    root = ROOT
    paths = []
    i = 0
    while i < len(argv):
        if argv[i] == "--root" and i + 1 < len(argv):
            root = os.path.abspath(argv[i + 1])
            i += 2
            continue
        if not argv[i].startswith("--"):
            paths.append(argv[i])
        i += 1
    paths = paths or ["sgcl", "src"]
    used = set()
    errors = 0
    infos = 0
    scanned = set()
    for path in sorted(files_under(root, paths)):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        scanned.add(rel)
        for line, what, reason, source, info in scan(path, rel, used):
            if what:
                errors += 1
                print("%s:%d: error: %s" % (rel, line, what))
            elif info:
                infos += 1
                if show_info:
                    print("%s:%d: info: %s" % (rel, line, info))
            elif show_allowed:
                print("%s:%d: allowed: %s\n    %s" % (rel, line, reason, source))
    for k, (file, piece, _) in enumerate(ALLOWED):
        if k not in used and file in scanned:
            print("%s: warning: the allowed place '%s' matches nothing any more" % (file, piece))
    if errors:
        print("%d place(s) hash keys of the input without the key: KeyedHash (sgcl/core/detail/keyed_hash.h), "
              "or an entry of ALLOWED / a '// %s <reason>' comment" % (errors, MARK))
    if infos and show_info:
        print("%d library table(s) keyed by integers with std::hash in the modules that read input (information)" % infos)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
