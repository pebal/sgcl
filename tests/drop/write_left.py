#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Writes tests/drop/left.h, the counts of the drop harness's marked rows (DESIGN 1275), from recordings.

A recording is the output of the marked rows run with SGCL_DROP_RECORD_LEFT set in the environment:

    SGCL_DROP_RECORD_LEFT=1 ./build-rel/tests/tests_drop --gtest_filter='<the marked rows>' > record1.log

Each marked case fails there, printing `<type> <Case>: the mark gives no counts for this case (row.left); it
leaves: "<counts>"`. Given one recording or more, the script writes, per case, every name with the range the
recordings saw: `name +n` where they agree, `name +lo..hi` where they do not (a name a recording lacks counts 0 there).
A case passes when what it leaves lies within its ranges (tests/drop/harness.cpp, judge).

    python3 -I tests/drop/write_left.py record1.log record2.log [...]

The rows' constants keep the table's names (tests/drop/table.cpp: left::<type>_<case>); a type gains or loses a
constant only with its mark."""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LINE_RE = re.compile(r'^(?P<type>\S+) (?P<case>Dropped|Garbage|Cycle): the mark gives no counts for this case '
                     r'\(row\.left\); it leaves: "(?P<left>.*)"$')
CASES = ('Dropped', 'Garbage', 'Cycle')

HEAD = '''//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What each marked row of the drop harness's table leaves, per case (row.h,
// row.left; DESIGN 1275): the steady counts (harness.cpp, steady_counts) of
// %d recordings of the marked rows run with SGCL_DROP_RECORD_LEFT set, each
// name with the range the recordings saw ("+n", or "+lo..hi" where they
// differ), in the form the harness prints (the counts above their count
// before, then the grown types without sgcl::v1:: and libc++'s std::__1::).
// Written by tests/drop/write_left.py; a case passes only when it leaves
// counts within these, and the package whose change moves them records
// anew, or takes the mark off.
#pragma once

namespace drop::left {
'''


def counts(text):
    """A recorded line's counts by name; a string's block is one name whatever its size (StringSlot<>), as the
    harness spells it"""
    out = {}
    if text == 'nothing':
        return out
    for item in text.split('; '):
        name, n = item.rsplit(' +', 1)
        name = re.sub(r'StringSlot<[^>]*>', 'StringSlot<>', name)
        out[name] = out.get(name, 0) + int(n)
    return out


def ident(t):
    return re.sub(r'[^A-Za-z0-9]+', '_', t).strip('_')


def main(argv):
    if not argv:
        print(__doc__.split('\n')[0])
        return 2
    seen = {}   # (type, case) -> [counts per recording]
    order = []
    for path in argv:
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = LINE_RE.match(line.rstrip('\n'))
                if not m:
                    continue
                key = (m.group('type'), m.group('case'))
                if key not in seen:
                    seen[key] = []
                    order.append(key)
                seen[key].append(counts(m.group('left').replace('std::__1::', 'std::')))
    if not seen:
        print('write_left: no recorded case in %s' % ', '.join(argv), file=sys.stderr)
        return 1
    short = [k for k, v in seen.items() if len(v) != len(argv)]
    if short:
        print('write_left: cases not in every recording: %s' % ', '.join('%s %s' % k for k in short), file=sys.stderr)
        return 1
    types = []
    for t, _ in order:
        if t not in types:
            types.append(t)
    out = [HEAD % len(argv)]
    for i, t in enumerate(sorted(types)):
        if i:
            out.append('\n')
        out.append('    // %s\n' % t)
        for case in CASES:
            if (t, case) not in seen:
                continue
            recs = seen[(t, case)]
            names = sorted({n for r in recs for n in r},
                           key=lambda n: (['descriptors', 'threads', 'timers', n].index(n), n))
            items = []
            for n in names:
                lo, hi = min(r.get(n, 0) for r in recs), max(r.get(n, 0) for r in recs)
                items.append('%s +%d' % (n, lo) if lo == hi else '%s +%d..%d' % (n, lo, hi))
            if not items:
                items = ['nothing']
            lits = ['"%s%s"' % (it, '; ' if k + 1 < len(items) else '') for k, it in enumerate(items)]
            out.append('    inline constexpr const char* %s_%s =\n        %s;\n' % (ident(t), case.lower(),
                                                                                     '\n        '.join(lits)))
    out.append('}\n')
    with open(os.path.join(HERE, 'left.h'), 'w') as f:
        f.write(''.join(out))
    print('write_left: %d rows, %d cases, %d recordings' % (len(types), len(seen), len(argv)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
