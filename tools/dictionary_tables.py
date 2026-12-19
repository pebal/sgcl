#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The dictionaries of the word segmentation, sgcl/txt/dictionaries/ (DESIGN 538, [27]).

UAX #14 (LB1) and UAX #29 leave the scripts written without spaces between
their words — Thai, Lao, Khmer, Burmese — and the words of Chinese and
Japanese to a dictionary. These are ICU's, taken out of the ICU on disk by
tools/dictionary_extract.cpp into .ucd/icu-dictionaries/ (gitignored; this
script downloads nothing and stops with a message when they are missing):

    python3 tools/dictionary_tables.py

Each list becomes a minimal acyclic automaton (a DAFSA: the words share their
beginnings as a trie does and their endings too), written as a header that
registers itself when it is included (sgcl/txt/detail/dictionary.h has the
format and the reader). The licences of the lists are ICU's LICENSE file's,
copied into NOTICE; each header names the list, the ICU version and the date
of the extraction.
"""
import os
import sys
import textwrap

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import table_split   # the arrays into the library, src/txt/dictionaries/ (DESIGN 570)

SOURCE = os.path.join(".ucd", "icu-dictionaries")
HEADER = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once
#include <sgcl/txt/segment.h>
"""

# (header, list, slot, block base or None for the wide form, what)
DICTIONARIES = [
    ("thai", "thaidict", "DictThai", 0x0E00, "Thai"),
    ("lao", "laodict", "DictLao", 0x0E80, "Lao"),
    ("khmer", "khmerdict", "DictKhmer", 0x1780, "Khmer"),
    ("burmese", "burmesedict", "DictBurmese", 0x1000, "Burmese (Myanmar)"),
    ("chinese_japanese", "cjdict", "DictCjk", None, "Chinese and Japanese words"),
]

# the licence lines of each list, as ICU's LICENSE names them (NOTICE has the texts)
LICENCES = {
    "thaidict": "Unicode License v3 (ICU's own data; Copyright Unicode, Inc. and others, IBM)",
    "laodict": "BSD-style, Copyright (C) 2013 Brian Eugene Wilson, Robert Martin Campbell (lao-dictionary)",
    "khmerdict": "Unicode License v3 (ICU's own data; Copyright Unicode, Inc. and others, IBM)",
    "burmesedict": "BSD 3-Clause style, Copyright (c) 2013 LeRoy Benjamin Sharon (Myanmar Karen Word Lists)",
    "cjdict": "BSD, Copyright (C) 2006-2008 Google Inc.; from libtabe (Copyright (c) 1999 TaBE Project) and "
              "IPADIC (Copyright 2000-2003 Nara Institute of Science and Technology; ICOT Free Software)",
}

# the line naming the list, its holders and its licence in the header of each
# dictionary (and of its source in src/, tools/table_split.py)
DATA = {
    "thaidict": "Copyright Unicode, Inc. and others; Unicode-3.0",
    "laodict": "Copyright Brian Eugene Wilson, Robert Martin Campbell; BSD-style",
    "khmerdict": "Copyright Unicode, Inc. and others; Unicode-3.0",
    "burmesedict": "Copyright LeRoy Benjamin Sharon; BSD-3-Clause style",
    "cjdict": "Copyright Google Inc., the TaBE Project, NAIST; BSD-style and IPADIC terms",
}

def head(listname, origin):
    # HEADER with the line naming the list a dictionary is made of: "thaidict
    # from ICU 78.3", its holders and its licence, whose text NOTICE has
    rule = HEADER.split("\n")[0] + "\n#pragma once"
    return HEADER.replace(rule, f"// Data: {origin.split(',')[0]}, {DATA[listname]}, see NOTICE\n{rule}", 1)

def read_list(name):
    path = os.path.join(SOURCE, name + ".txt")
    if not os.path.exists(path):
        sys.exit(f"{path} is missing: run tools/dictionary_extract.cpp first (this script downloads nothing)")
    words, origin = [], ""
    for line in open(path, encoding="utf-8"):
        if line.startswith("#"):
            if not origin:
                origin = line[1:].strip()
            continue
        line = line.rstrip("\n")
        if not line:
            continue
        word, value = line.split("\t")
        words.append((word, int(value)))
    return words, origin

def dafsa(words):
    # words: [(tuple of labels, value)], sorted. A trie, then the states
    # that have the same future made one (bottom up): a state is its edges,
    # an edge its label, whether a word ends with it, the word's value and
    # the state it leads to.
    root = {}
    for labels, value in words:
        node = root
        for k, label in enumerate(labels):
            edge = node.get(label)
            if edge is None:
                edge = [None, False, 0]
                node[label] = edge
            if k == len(labels) - 1:
                edge[1] = True
                edge[2] = value
            else:
                if edge[0] is None:
                    edge[0] = {}
                node = edge[0]
    register = {}
    states = []          # canonical states: a tuple of edges (label, accept, value, state id or -1)

    def canon(node):
        # iterative post order
        stack = [(node, False)]
        ids = {}
        while stack:
            n, done = stack.pop()
            if done:
                sig = tuple(sorted((label, e[1], e[2], ids[id(e[0])] if e[0] is not None else -1)
                                   for label, e in n.items()))
                if sig not in register:
                    register[sig] = len(states)
                    states.append(sig)
                ids[id(n)] = register[sig]
                continue
            stack.append((n, True))
            for e in n.values():
                if e[0] is not None and id(e[0]) not in ids:
                    stack.append((e[0], False))
        return ids[id(node)]

    root_id = canon(root)
    return states, root_id

def layout(states, root_id):
    # the edges of every state together, the root's first (so that 0 is no
    # target: nothing leads back to the root)
    order = [root_id] + [i for i in range(len(states)) if i != root_id]
    first = {}
    at = 0
    for s in order:
        first[s] = at
        at += len(states[s])
    edges = []
    for s in order:
        sig = states[s]
        for k, (label, accept, value, child) in enumerate(sig):
            target = first[child] if child >= 0 and states[child] else 0
            edges.append((label, accept, k == len(sig) - 1, value, target, len(sig) if k == 0 else 0))
    return edges

def emit_array(f, kind, name, values, per_line, fmt):
    f.write(f"    inline constexpr {kind} {name}[] = {{\n")
    for i in range(0, len(values), per_line):
        f.write("        " + " ".join(fmt(v) for v in values[i:i + per_line]) + "\n")
    f.write("    };\n")

def write(header, listname, slot, base, what):
    words, origin = read_list(listname)
    if base is not None:
        def label(c):
            if c == 0x200D:
                return 0xFF
            if c == 0x200C:
                return 0xFE
            d = c - base
            return d if 0 <= d <= 0xFD else None
        encoded, dropped = [], 0
        for word, value in words:
            labels = [label(ord(c)) for c in word]
            if None in labels:
                dropped += 1
                continue
            encoded.append((tuple(labels), 0))
    else:
        encoded = [(tuple(ord(c) for c in word), min(value, 255)) for word, value in words]
        dropped = 0
        assert all(v >= 0 for _, v in encoded)
    encoded.sort()
    longest = max(len(w) for w, _ in encoded)
    assert longest < 256
    states, root_id = dafsa(encoded)
    edges = layout(states, root_id)
    root_edges = len(states[root_id])
    path = f"sgcl/txt/dictionaries/{header}.h"
    with table_split.output(path) as f:
        f.write(head(listname, origin))
        f.write(f"""
// The dictionary of {what} (sgcl/txt/detail/dictionary.h): {len(encoded)} words,
// {origin}.
// Generated by tools/dictionary_tables.py: do not edit. The list's licence:
{textwrap.fill(LICENCES[listname], 76, initial_indent="// ", subsequent_indent="// ")}
// (the texts are in NOTICE). Including this header is all a program does:
// word_breaks, words, line_breaks and wrap then cut a run of the script by
// its words. {len(edges)} edges in {len(states)} states, the longest word {longest} code points{f', {dropped} words of letters outside the block left out' if dropped else ''};
// the arrays are an object of their own in the library, which a static link
// takes only into a program that includes this header.
namespace sgcl::inline v1::txt::detail::dictionaries {{
""")
        name = "".join(p.capitalize() for p in header.split("_"))
        if base is not None:
            packed = []
            for label, accept, last, value, target, count in edges:
                assert target < (1 << 22)
                packed.append((label << 24) | (int(accept) << 23) | (int(last) << 22) | target)
            emit_array(f, "uint32_t", name + "Edges", packed, 8, lambda v: f"0x{v:08X},")
            root = [0] * 256
            for k in range(root_edges):
                root[edges[k][0]] = k + 1
            emit_array(f, "uint32_t", name + "Root", root, 16, lambda v: f"{v},")
            size = len(packed) * 4 + 1024
            f.write(f"""    inline constexpr Dictionary {name}{{
        {slot}, 0x{base:04X}, {name}Edges, nullptr, {name}Root, nullptr, 0, {longest}, 0,
    }};
""")
        else:
            packed = []
            for label, accept, last, value, target, count in edges:
                assert label < (1 << 21) and target < (1 << 24) and value < 256
                packed.append(label | (int(accept) << 21) | (int(last) << 22) | (value << 23)
                              | (min(count, 0x1FF) << 31) | (target << 40))
            emit_array(f, "uint64_t", name + "Edges", packed, 4, lambda v: f"0x{v:016X}ull,")
            # the root's edges by code point, two stages of 64
            first = {edges[k][0]: k + 1 for k in range(root_edges)}
            limit = (max(first) | 63) + 1
            seen, blocks, index = {}, [], []
            for b in range(0, limit, 64):
                row = tuple(first.get(c, 0) for c in range(b, b + 64))
                if row not in seen:
                    seen[row] = len(seen)
                    blocks.append(row)
                index.append(seen[row])
            assert len(blocks) < 0x10000
            emit_array(f, "uint16_t", name + "RootIndex", index, 16, lambda v: f"{v},")
            emit_array(f, "uint32_t", name + "Root", [v for r in blocks for v in r], 16, lambda v: f"{v},")
            values = sorted(v for _, v in encoded)
            unknown = 255
            size = len(packed) * 8 + len(index) * 2 + len(blocks) * 256
            f.write(f"""    // the cost of a character no word holds: above every word's
    // (the costs run from {values[0]} to {values[-1]}, the median {values[len(values) // 2]})
    inline constexpr Dictionary {name}{{
        {slot}, 0, nullptr, {name}Edges, {name}Root, {name}RootIndex, 0x{limit:X}, {longest}, {unknown},
    }};
""")
        f.write(f"    inline const bool {name}Registered = register_dictionary(&{name});\n}}\n")
    print(f"  {header:<18} {len(encoded):7} słów, {len(states):7} stanów, {len(edges):8} krawędzi, "
          f"{size / 1024:8.1f} KB, źródło {os.path.getsize(table_split.src_path(path)) / 1024 / 1024:5.2f} MB")

# The texts the test asks ICU about: the strings of CLDR's own data in each
# language (names of languages, countries, units, the phrases of dates), the
# ones written wholly in the script joined into runs of up to sixty code
# points without spaces — real words, from a source on disk.
CORPUS = [("th", "Thai"), ("lo", "Lao"), ("km", "Khmer"), ("my", "Myanmar"), ("zh", "Han"), ("ja", "Han")]

def corpus():
    import re
    import zipfile
    import unicode_version   # the tree's Unicode version, one place (only its files are read here)
    z = zipfile.ZipFile(os.path.join(unicode_version.UCD, "cldr-common-46.0.zip"))
    ranges = {"th": (0x0E00, 0x0E7F), "lo": (0x0E80, 0x0EFF), "km": (0x1780, 0x17FF), "my": (0x1000, 0x109F)}
    out = []
    for loc, _ in CORPUS:
        xml = z.read(f"common/main/{loc}.xml").decode("utf-8")
        strings = re.findall(r">([^<>]+)<", xml)
        def ours(t):
            if loc in ranges:
                lo, hi = ranges[loc]
                return all(lo <= ord(c) <= hi for c in t)
            return all(0x3040 <= ord(c) <= 0x30FF or 0x4E00 <= ord(c) <= 0x9FFF for c in t)
        picked = []
        for t in strings:
            t = t.strip()
            if len(t) >= 2 and ours(t) and t not in picked:
                picked.append(t)
        run = ""
        for t in picked:
            if len(run) + len(t) > 60:
                out.append((loc, run))
                run = ""
            run += t
            if len([1 for l, _ in out if l == loc]) >= 120:
                break
        if run:
            out.append((loc, run))
    return out

def write_tests(oracle):
    import subprocess
    texts = corpus()
    result = subprocess.run([oracle], input="".join(f"{l}\t{t}\n" for l, t in texts),
                            capture_output=True, text=True, check=True).stdout.split("\n")
    icu = result[0].lstrip("#")
    rows = [r.split("\t") for r in result[1:] if r]
    os.makedirs("tests/txt_dictionaries", exist_ok=True)
    with open("tests/txt_dictionaries/segment_icu_tests.h", "w") as f:
        f.write(HEADER.replace('#include <sgcl/txt/segment.h>\n', "") + f"""
// Generated by tools/dictionary_tables.py --icu-oracle from {icu}
// (tools/segment_oracle.cpp): do not edit. {len(rows)} texts of CLDR 46's
// own strings in Thai, Lao, Khmer, Burmese, Chinese and Japanese, joined
// without spaces, and where ICU breaks their words and lines (byte offsets).

namespace ucd {{
    struct SegmentCase {{
        const char* locale;
        const char* text;
        const char* words;
        const char* lines;
    }};

    inline constexpr SegmentCase SegmentCases[] = {{
""")
        for loc, text, words, lines in rows:
            f.write(f'        {{"{loc}", "{text}", "{words}", "{lines}"}},\n')
        f.write("    };\n}\n")
    print(f"  wektory ICU: {len(rows)} tekstów")

if __name__ == "__main__":
    assert os.path.isdir("sgcl/txt"), "run from the root of the repository"
    os.makedirs("sgcl/txt/dictionaries", exist_ok=True)
    for args in DICTIONARIES:
        write(*args)
    with open("sgcl/txt/dictionaries/all.h", "w") as f:
        f.write(HEADER.replace('#include <sgcl/txt/segment.h>\n', "") + "\n// Every dictionary of the word segmentation.\n")
        for header, *_ in DICTIONARIES:
            f.write(f'#include <sgcl/txt/dictionaries/{header}.h>\n')
    for arg in sys.argv:
        if arg.startswith("--icu-oracle="):
            write_tests(arg.split("=", 1)[1])
