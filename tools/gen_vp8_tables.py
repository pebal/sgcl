#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The constant tables of VP8 the decoder of sgcl::codec needs, read from the
text of RFC 6386 and nothing else (DESIGN 1181):

  section 11.5  kf_bmode_prob, the subblock mode probabilities of key frames
  section 13.4  coeff_update_probs, the probability that each token
                probability is updated in the frame header
  section 13.5  default_coeff_probs, the token probabilities a key frame
                starts from
  section 14.1  dc_qlookup and ac_qlookup, the dequantization factors

written to src/codec/detail/vp8_tables.h (the two dequantization tables
inline, the three probability tables declared SGCL_API extern) and
src/codec/detail/vp8_tables.cpp (their definitions).

  python3 -I tools/gen_vp8_tables.py <rfc6386.txt> <vp8_tables.h> <vp8_tables.cpp>

Each table is the block of numbers between the braces after its declaration
in the RFC's code block, the page breaks of the text (the form feed, the
page's footer and header) left out. What it checks: the count of numbers of
each table against the dimensions of its declaration (4 x 8 x 3 x 11, 10 x 10
x 9, 128), every probability in 1..255 and the dequantization factors rising
(the RFC prints them so), and the numbers written, read back from the written
text, against what was read from the RFC. It writes a file only when its text
changes.

The data: RFC 6386 section 20.26 puts its tables and its reference decoder
under Google's BSD 3-Clause License (licenses/VP8-LICENSE); NOTICE has the
entry and both outputs carry the `// Data:` line.
"""

import re
import sys

PAGE_BREAK = re.compile(r"^(Bankoski, et al\.\s.*\[Page \d+\]|RFC 6386\s.*November 2011)\s*$")


def rfc_lines(path):
    """The RFC's lines without the page breaks: the form feed, the footer and the header."""
    out = []
    for line in open(path, encoding="ascii").read().split("\n"):
        line = line.replace("\f", "")
        if PAGE_BREAK.match(line):
            continue
        out.append(line)
    return out


def table(lines, declaration):
    """The numbers of the table whose code declares `declaration`, in the order printed."""
    def defines(i):   # the declaration with an initializer, not one the prose repeats before its table
        text = " ".join(lines[i:i + 3])
        return "=" in text.split(";", 1)[0]

    starts = [i for i, l in enumerate(lines) if declaration in l and defines(i)]
    if len(starts) != 1:
        sys.exit("gen_vp8_tables: %d declarations %r in the RFC, one expected" % (len(starts), declaration))
    i = starts[0]
    while "=" not in lines[i]:   # the declaration may run over two lines
        i += 1
    depth = 0
    numbers = []
    opened = False
    text = lines[i].split("=", 1)[1]
    while True:
        for token in re.findall(r"[{}]|\d+", text):
            if token == "{":
                depth += 1
                opened = True
            elif token == "}":
                depth -= 1
            elif opened:
                numbers.append(int(token))
            if opened and depth == 0:
                return numbers
        i += 1
        if i >= len(lines):
            sys.exit("gen_vp8_tables: the table %r does not end" % declaration)
        text = lines[i]


def shape(flat, dims):
    """A flat list as nested lists of the dimensions `dims`."""
    if len(dims) == 1:
        return list(flat)
    step = len(flat) // dims[0]
    return [shape(flat[k * step:(k + 1) * step], dims[1:]) for k in range(dims[0])]


def nested(value, indent):
    """The C++ initializer lines of a nested table, the innermost rows on one line each."""
    if not isinstance(value[0], list):
        return [" " * indent + "{" + ", ".join("%3d" % v for v in value) + "},"]
    out = [" " * indent + "{"]
    for v in value:
        out += nested(v, indent + 4)
    out.append(" " * indent + "},")
    return out


def definition(name, dims, flat):
    body = ["namespace sgcl::inline v1::codec::detail::vp8 {",
            "    constinit const uint8_t %s%s = {" % (name, "".join("[%d]" % d for d in dims))]
    for v in shape(flat, dims):
        body += nested(v, 8)
    body += ["    };", "}"]
    return body


def quant(name, values):
    out = ["    inline constexpr int16_t %s[128] = {" % name]
    for k in range(0, 128, 16):
        out.append("        " + " ".join("%3d," % v for v in values[k:k + 16]))
    out.append("    };")
    return out


BLOCK = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: RFC 6386, Copyright (c) 2010, 2011 Google Inc.; BSD-3-Clause, see NOTICE
//------------------------------------------------------------------------------
"""

TABLES = [   # (C++ name, the RFC's declaration, dimensions)
    ("KfBmodeProbs", "const Prob kf_bmode_prob [num_intra_bmodes] [num_intra_bmodes]", (10, 10, 9)),
    ("DefaultCoeffProbs", "const Prob default_coeff_probs [4] [8] [3] [num_dct_tokens - 1]", (4, 8, 3, 11)),
    ("CoeffUpdateProbs", "const Prob coeff_update_probs [4] [8] [3] [num_dct_tokens-1]", (4, 8, 3, 11)),
]
QUANT = [("DcQuant", "static const int dc_qlookup[QINDEX_RANGE]"), ("AcQuant", "static const int ac_qlookup[QINDEX_RANGE]")]


def header(quants):
    lines = [BLOCK.rstrip("\n"), "#pragma once", "", "#include <sgcl/core/detail/api.h>   // SGCL_API", "",
             "#include <cstdint>", "",
             "// The constant tables of VP8, RFC 6386, generated by tools/gen_vp8_tables.py from",
             "// the RFC's text (the numbers of each table as it prints them): do not edit.",
             "namespace sgcl::inline v1::codec::detail::vp8 {",
             "    // 13.4: the probability that each token probability is updated in the",
             "    // frame header, [plane][band][context][tree position]",
             "    // in the library (src/codec/detail/vp8_tables.cpp)",
             "    SGCL_API extern const uint8_t CoeffUpdateProbs[4][8][3][11];", "",
             "    // 13.5: the token probabilities a key frame starts from",
             "    // in the library (src/codec/detail/vp8_tables.cpp)",
             "    SGCL_API extern const uint8_t DefaultCoeffProbs[4][8][3][11];", "",
             "    // 11.5: the subblock mode probabilities of key frames, [above][left][tree position]",
             "    // in the library (src/codec/detail/vp8_tables.cpp)",
             "    SGCL_API extern const uint8_t KfBmodeProbs[10][10][9];", "",
             "    // 14.1: the dequantization factors of the DC and the AC coefficients, by index"]
    lines += quant("DcQuant", quants["DcQuant"])
    lines.append("")
    lines += quant("AcQuant", quants["AcQuant"])
    lines.append("}")
    return "\n".join(lines) + "\n"


def source(tables):
    lines = [BLOCK.rstrip("\n"),
             "// The tables of src/codec/detail/vp8_tables.h (DESIGN 570: constant data no program needs at compile time),",
             "// generated by tools/gen_vp8_tables.py from the text of RFC 6386: do not edit.",
             "#include <src/codec/detail/vp8_tables.h>", ""]
    for k, (name, _, dims) in enumerate(TABLES):
        if k:
            lines.append("")
        lines += definition(name, dims, tables[name])
    return "\n".join(lines) + "\n"


def numbers_after(text, name):
    """The numbers of the initializer of `name` in a written text: the read-back check."""
    start = text.index(name)
    start = text.index("{", start)
    depth = 0
    out = []
    for token in re.finditer(r"[{}]|\d+", text[start:]):
        t = token.group(0)
        if t == "{":
            depth += 1
        elif t == "}":
            depth -= 1
            if depth == 0:
                return out
        else:
            out.append(int(t))
    raise ValueError(name)


def write(path, text):
    try:
        if open(path, encoding="utf-8").read() == text:
            return
    except OSError:
        pass
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: gen_vp8_tables.py <rfc6386.txt> <vp8_tables.h> <vp8_tables.cpp>")
    lines = rfc_lines(sys.argv[1])
    tables = {}
    for name, declaration, dims in TABLES:
        t = table(lines, declaration)
        size = 1
        for d in dims:
            size *= d
        if len(t) != size:
            sys.exit("gen_vp8_tables: %s has %d numbers, %d expected" % (name, len(t), size))
        if not all(1 <= v <= 255 for v in t):
            sys.exit("gen_vp8_tables: %s holds a probability outside 1..255" % name)
        tables[name] = t
    quants = {}
    for name, declaration in QUANT:
        t = table(lines, declaration)
        if len(t) != 128 or any(b < a for a, b in zip(t, t[1:])):
            sys.exit("gen_vp8_tables: %s is not 128 rising factors" % name)
        quants[name] = t
    h = header(quants)
    cpp = source(tables)
    for name, _ in QUANT:
        if numbers_after(h, "%s[128] =" % name) != quants[name]:
            sys.exit("gen_vp8_tables: %s does not read back" % name)
    for name, _, dims in TABLES:
        decl = "%s%s =" % (name, "".join("[%d]" % d for d in dims))
        if numbers_after(cpp, decl) != tables[name]:
            sys.exit("gen_vp8_tables: %s does not read back" % name)
    write(sys.argv[2], h)
    write(sys.argv[3], cpp)


if __name__ == "__main__":
    main()
