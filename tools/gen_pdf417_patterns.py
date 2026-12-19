#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""src/codec/detail/pdf417_patterns.h: PDF417's symbol characters.

ISO/IEC 15438 draws each codeword (0..928) as 17 modules of four bars and four
spaces, from one of three clusters (0, 3, 6) by its row. The three tables of
929 patterns are the standard's data (each cluster holds 1002 to 1484
patterns that satisfy its rules; the standard chose 929 of them, in its own
order), and no copy of them is on this machine. They are read here off the
symbols macOS itself draws (tools/pdf417_coreimage.m, Core Image's
generator): symbols of random bytes in byte compaction whose every codeword
this script predicts from the standard's rules — the length descriptor, six
bytes in five codewords of base 900, the pads of 900, Reed-Solomon over
GF(929) with the generator's roots 3^1..3^k, the row indicators — so that
each pattern seen in a row of cluster k is the pattern of the value at its
place. The prediction and the patterns check each other: a wrong rule would
give one pattern two values; the script fails unless every pattern of a
cluster has one value and every value one pattern, and every pattern keeps
the rules (17 modules, eight elements of 1 to 6, the cluster's number).

    python3 tools/gen_pdf417_patterns.py [pdf417_coreimage]

writes src/codec/detail/pdf417_patterns.h, which declares the table (SGCL_API
extern), and src/codec/detail/pdf417_patterns.cpp, which holds it (the
compiled library, DESIGN 570/571), both under the tree the script lies in.

(macOS: builds tools/pdf417_coreimage.m with cc into a temporary directory,
unless given the program built.)
"""
import os
import random
import subprocess
import sys
import tempfile

P = 929
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def check_words(data, k):
    g = [1]
    for j in range(1, k + 1):
        r = pow(3, j, P)
        ng = [0] * (len(g) + 1)
        for i, c in enumerate(g):
            ng[i] = (ng[i] + c) % P
            ng[i + 1] = (ng[i + 1] - c * r) % P
        g = ng
    rem = list(data) + [0] * k
    for i in range(len(data)):
        f = rem[i]
        for j in range(1, k + 1):
            rem[i + j] = (rem[i + j] - f * g[j]) % P
    return [(-x) % P for x in rem[len(data):]]


def indicators(i, rows, cols, level):
    x = 30 * (i // 3)
    return [(x + (rows - 1) // 3, x + cols - 1),
            (x + level * 3 + (rows - 1) % 3, x + (rows - 1) // 3),
            (x + cols - 1, x + level * 3 + (rows - 1) % 3)][i % 3]


def byte_words(b):
    out = [924 if len(b) % 6 == 0 else 901]
    i = 0
    while len(b) - i >= 6:
        v = int.from_bytes(b[i:i + 6], 'big')
        g = []
        for _ in range(5):
            g.append(v % 900)
            v //= 900
        out += g[::-1]
        i += 6
    return out + list(b[i:])


def symbol_rows(exe, data, level, cols):
    text = subprocess.run([exe, data.hex(), str(level), str(cols)], capture_output=True, text=True, check=True).stdout
    lines = text.split('\n')
    w, h = map(int, lines[0].split())
    rows = []
    for line in lines[1:1 + h]:
        if '1' in line and (not rows or rows[-1] != line):
            rows.append(line)
    out = []
    for line in rows:
        body = line[line.index('1'):line.rindex('1') + 1]
        assert body.startswith('11111111010101000') and body.endswith('111111101000101001'), 'start or stop pattern'
        body = body[17:-18]
        assert len(body) % 17 == 0
        out.append([int(body[i:i + 17], 2) for i in range(0, len(body), 17)])
    return out


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else None   # a pdf417_coreimage built already
    if not exe:
        build = tempfile.TemporaryDirectory(prefix='pdf417-')   # removed with the object, at the latest at exit
        exe = os.path.join(build.name, 'pdf417_coreimage')
        subprocess.run(['cc', '-O1', '-fobjc-arc', '-o', exe, os.path.join(ROOT, 'tools', 'pdf417_coreimage.m'),
                        '-framework', 'Foundation', '-framework', 'CoreImage', '-framework', 'CoreGraphics'], check=True)
    value_of = [{}, {}, {}]
    pattern_of = [{}, {}, {}]
    rng = random.Random(1)
    symbols = 0
    while min(len(t) for t in pattern_of) < 929 or symbols < 300:
        level, cols = rng.randint(0, 8), rng.randint(1, 30)
        data = bytes(rng.randrange(256) for _ in range(6 * rng.randint(1, 40)))
        k = 2 << level
        n = 1 + len(byte_words(data))
        if n + k > 928 or not 3 <= (n + k + cols - 1) // cols <= 90:
            continue
        rows = symbol_rows(exe, data, level, cols)
        r, c = len(rows), len(rows[0]) - 2
        assert c == cols
        words = [r * c - k] + byte_words(data)
        words += [900] * (r * c - k - len(words))
        words += check_words(words, k)
        for i, pats in enumerate(rows):
            left, right = indicators(i, r, c, level)
            for p, v in zip(pats, [left] + words[i * c:(i + 1) * c] + [right]):
                cl = i % 3
                if value_of[cl].setdefault(p, v) != v or pattern_of[cl].setdefault(v, p) != p:
                    sys.exit('a pattern of two values, or a value of two patterns: the rules predicted wrong')
        symbols += 1
    for cl in range(3):
        for v, p in pattern_of[cl].items():
            s = format(p, '017b')
            runs = []
            i = 0
            while i < 17:
                j = i
                while j < 17 and s[j] == s[i]:
                    j += 1
                runs.append(j - i)
                i = j
            assert s[0] == '1' and len(runs) == 8 and max(runs) <= 6, (cl, v, s)
            assert (runs[0] - runs[2] + runs[4] - runs[6] + 9) % 9 == 3 * cl, (cl, v, s)
    block = '''//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: ISO/IEC 15438's symbol characters, read off the symbols Core Image (macOS) draws (an oracle run); see NOTICE
//------------------------------------------------------------------------------
'''
    header = block + '''// Generated by tools/gen_pdf417_patterns.py: do not edit.
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstdint>

// PDF417's symbol characters (ISO/IEC 15438): [cluster 0, 3, 6][codeword] the
// 17 modules of its four bars and four spaces, the first module (always a
// bar) the 17th bit, left out; read off %d symbols of known codewords.
namespace sgcl::inline v1::codec::detail {
    // the table itself in the library (src/codec/detail/pdf417_patterns.cpp)
    SGCL_API extern const uint16_t Pdf417Patterns[3][929];
}
''' % symbols
    lines = [block + '''// The tables of src/codec/detail/pdf417_patterns.h (DESIGN 570: constant data no program needs at compile time)
#include <src/codec/detail/pdf417_patterns.h>

namespace sgcl::inline v1::codec::detail {
    constinit const uint16_t Pdf417Patterns[3][929] = {''']
    for cl in range(3):
        vals = [pattern_of[cl][v] & 0xffff for v in range(929)]
        lines.append('        {')
        for i in range(0, 929, 12):
            lines.append('            ' + ', '.join('0x%04x' % x for x in vals[i:i + 12]) + ',')
        lines.append('        },')
    lines.append('''    };
}
''')
    with open(os.path.join(ROOT, 'src', 'codec', 'detail', 'pdf417_patterns.h'), 'w', encoding='ascii') as f:
        f.write(header)
    with open(os.path.join(ROOT, 'src', 'codec', 'detail', 'pdf417_patterns.cpp'), 'w', encoding='ascii') as f:
        f.write('\n'.join(lines))

main()
