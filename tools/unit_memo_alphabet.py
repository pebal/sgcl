#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The generator of unit_memo_test case 21's table (DESIGN 1379): which file a compiler reads from a one-line text
holding a character the standard does not decide, the part of the include walk's rule (tools/unit_memo.py) that
comes from the compilers and not from the standard.

The texts (`texts`, 1161): every byte 0 to 255 written raw, and the Unicode white spaces clang knows of with U+200B
and U+FEFF, each in four places of `#include "x.h"`: before the sign, between it and the name, inside the name,
after the name; the nine trigraphs and `??/` before a new line in the same places, and the nine inside the quoted
name (`#include "a??!b.h"`, beside the files of the literal name and of the name with the trigraph replaced). Each
text is preprocessed only (-E -P -x c++ -std=c++20, nothing compiled to an object) by the two compilers the memo's
checks run, without and with -trigraphs, and a row says which marker file came in: x (x.h), tri (the replaced
name), lit (the literal name), - none. The table is the rows where any column read a file.

The table case 21 holds was made by clang 23.1.2 (Homebrew) and g++ 16.2.0 (Homebrew GCC), 2026-11-13.

  python3 -I tools/unit_memo_alphabet.py --clang CLANG++ --gcc G++ --out DIR           the table, to stdout
  python3 -I tools/unit_memo_alphabet.py --clang CLANG++ --gcc G++ --out DIR --check   compared with case 21's

DIR: a directory of the run's own, which it fills with the texts and each call's stderr (nothing else is written);
each compiler call is capped at 30 s. Exit status: 0 (with --check: the same table), 1 a difference (each row
printed), 2 a bad call or a call that reached its cap.
"""

import argparse
import importlib.util
import os
import subprocess
import sys

TREE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UNICODE = [0x85, 0xA0, 0x1680, 0x180E] + list(range(0x2000, 0x200C)) + [0x2028, 0x2029, 0x202F, 0x205F, 0x3000,
                                                                       0xFEFF]
TRIGRAPHS = {'=': '#', '/': '\\', "'": '^', '(': '[', ')': ']', '!': '|', '<': '{', '>': '}', '-': '~'}
MODES = (['-std=c++20'], ['-std=c++20', '-trigraphs'])
MARKERS = ((b'from_x', 'x'), (b'from_tri', 'tri'), (b'from_lit', 'lit'))


def texts():
    """The texts, as (kind, code, place, bytes)."""
    def placed(x):
        return {'before': x + b'#include "x.h"\n', 'between': b'#' + x + b'include "x.h"\n',
                'inname': b'#inc' + x + b'lude "x.h"\n', 'after': b'#include' + x + b'"x.h"\n'}
    out = []
    for b in range(256):
        out += [('byte', '%02x' % b, p, t) for p, t in placed(bytes([b])).items()]
    for cp in UNICODE:
        out += [('unicode', '%04x' % cp, p, t) for p, t in placed(chr(cp).encode('utf-8')).items()]
    for c in list(TRIGRAPHS) + ['/\n']:
        seq = b'??' + c.encode()
        code = 'tri' + ('-nl' if c == '/\n' else '%02x' % ord(c))
        out += [('trigraph', code, p, t) for p, t in placed(seq).items()]
        if c != '/\n':
            out.append(('trigraph', code, 'header', b'#include "a' + seq + b'b.h"\n'))
    return out


def _write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def table(clang, gcc, out):
    """The rows where a compiler read a file, 'kind code place c1 c2 c3 c4' (clang, clang -trigraphs, g++,
    g++ -trigraphs), and whether a call reached its cap."""
    rows, capped = [], False
    for kind, code, place, data in texts():
        d = os.path.join(out, '%s-%s-%s' % (kind, code, place))
        _write(os.path.join(d, 'u.cpp'), data)
        _write(os.path.join(d, 'x.h'), b'int from_x;\n')
        if place == 'header':
            ch = chr(int(code[3:], 16))
            _write(os.path.join(d, 'a' + TRIGRAPHS[ch] + 'b.h'), b'int from_tri;\n')
            _write(os.path.join(d, 'a??' + ch + 'b.h'), b'int from_lit;\n')
        cells = []
        for name, cc in (('clang', clang), ('gcc', gcc)):
            for i, flags in enumerate(MODES):
                with open(os.path.join(d, '%s-%d.err' % (name, i)), 'wb') as err:
                    try:
                        r = subprocess.run([cc, '-E', '-P', '-x', 'c++'] + flags + ['-I.', 'u.cpp'], cwd=d,
                                           stdout=subprocess.PIPE, stderr=err, timeout=30)
                        seen = r.stdout
                    except subprocess.TimeoutExpired:
                        seen, capped = b'', True
                cells.append('+'.join(k for m, k in MARKERS if m in seen) or '-')
        if any(c != '-' for c in cells):
            rows.append(' '.join([kind, code, place] + cells))
    return rows, capped


def held():
    """The rows case 21 holds (tests/tools/unit_memo_test.py, ALPHABET_READ)."""
    spec = importlib.util.spec_from_file_location('unit_memo_test',
                                                  os.path.join(TREE, 'tests', 'tools', 'unit_memo_test.py'))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return [line.strip() for line in mod.ALPHABET_READ.split('\n') if line.strip()]


def version(cc):
    try:
        return subprocess.run([cc, '--version'], stdout=subprocess.PIPE, text=True, timeout=30).stdout.split('\n')[0]
    except (OSError, subprocess.TimeoutExpired):
        return None


def main():
    ap = argparse.ArgumentParser(description='the table of unit_memo_test case 21')
    ap.add_argument('--clang', required=True, help='the clang++ the checks run')
    ap.add_argument('--gcc', required=True, help="the g++ gcc_check runs")
    ap.add_argument('--out', required=True, help="a directory of the run's own for the texts")
    ap.add_argument('--check', action='store_true', help="compare with case 21's table")
    a = ap.parse_args()
    sys.dont_write_bytecode = True
    for cc in (a.clang, a.gcc):
        v = version(cc)
        if v is None:
            sys.stderr.write('unit_memo_alphabet: %s does not run\n' % cc)
            return 2
        sys.stderr.write('unit_memo_alphabet: %s: %s\n' % (cc, v))
    rows, capped = table(a.clang, a.gcc, os.path.abspath(a.out))
    if capped:
        sys.stderr.write('unit_memo_alphabet: a call reached its cap of 30 s\n')
        return 2
    if not a.check:
        print('\n'.join('    ' + r for r in rows))
        return 0
    want = held()
    lost, new = [r for r in want if r not in rows], [r for r in rows if r not in want]
    for r in lost:
        print('held, not made: ' + r)
    for r in new:
        print('made, not held: ' + r)
    print('unit_memo_alphabet: %d texts, %d rows made, %d held: %s' % (
        len(texts()), len(rows), len(want), 'the same table' if not lost and not new and rows == want
        else 'DIFFERENT'))
    return 0 if not lost and not new and rows == want else 1


if __name__ == '__main__':
    sys.exit(main())
