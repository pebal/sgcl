#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The link between rules_lint G6 and the tables of peer stores (package 1270, DESIGN 1270).

rules_lint G6 lists every store of a state that a peer's requests or input may fill
(tools/rules_lint/rules_lint.cpp, peerStores); a module's table,
tests/<module>/peer_stores.cpp (tests/common/peer_stores.h), holds a row for each, with its
bound, its share and its check at n and at 4n. This test fails when:

  - a G6 row of a module that has a table has no row in it (a new store nobody checks);
  - a row of a table names no G6 row (a store renamed or gone: the table is stale);
  - a G6 row lies in a module that has no table and is not named in OWED below.

OWED names the modules whose tables are not written yet, each with the count of their rows on
the day the list came: their rows are listed and counted, never failing, until the module's
table exists, from which day every row of it is held.

It runs the lint over the library's units (python3 tools/rules_lint.py --units lib --info
--json; G6 is decided by what every unit says of the states, so a part of the tree would drop
rows) or reads the JSON of such a run given as --json. Without LLVM the lint cannot run and
the test exits 77 (skipped). A self-test of the matching on rows of its own runs first.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
DRIVER = os.path.join(TREE, 'tools', 'rules_lint.py')
LLVM = os.environ.get('LLVM', '/opt/homebrew/opt/llvm')

# The modules whose tables are owed (package 1270's report names them), with their G6 rows on
# the tree of 2026-11-12 (3b02d0a31, and the same rows once merged with 94f142152): 584 rows in
# all, codec 1, compress 20, io 23, office 30 and txt 37 held by their tables
OWED = {'net': 353, 'encoding': 120}

ROW = re.compile(r'\{\s*"((?:sgcl|\(anonymous namespace\))::[^"]+)"\s*,\s*source::(\w+)')


def module_of(path):
    """The module of a file of sgcl/ or src/: its second part (sgcl/net/x.h -> net)."""
    parts = path.split('/')
    return parts[1] if len(parts) > 2 and parts[0] in ('sgcl', 'src') else ''


def read_tables(root):
    """{module: {store: source}} of every tests/<module>/peer_stores.cpp."""
    tables = {}
    tests = os.path.join(root, 'tests')
    for m in sorted(os.listdir(tests)):
        p = os.path.join(tests, m, 'peer_stores.cpp')
        if os.path.isfile(p):
            with open(p, encoding='utf-8') as f:
                text = f.read()
            tables[m] = {}
            for store, source in ROW.findall(text):
                if store in tables[m]:
                    tables[m]['\0duplicate ' + store] = source
                tables[m][store] = source
    return tables


def check(rows, tables, owed):
    """The failures and the owed rows of G6's rows ([{name, file}]) against the tables."""
    failures, owed_rows = [], {}
    listed = {}
    for r in rows:
        listed.setdefault(module_of(r['file']), {})[r['name']] = r['file'] + ':' + str(r['line'])
    for m, stores in sorted(listed.items()):
        if m in tables:
            for name, where in sorted(stores.items()):
                if name not in tables[m]:
                    failures.append('%s: G6 lists %s, which tests/%s/peer_stores.cpp has no row of' % (where, name, m))
        elif m in owed:
            owed_rows[m] = len(stores)
        else:
            failures.append('%s: %d G6 rows, and the module has no table (tests/%s/peer_stores.cpp) and is not owed: %s'
                            % (m, len(stores), m, ', '.join(sorted(stores)[:5])))
    for m, table in sorted(tables.items()):
        for store in sorted(table):
            if store.startswith('\0duplicate '):
                failures.append('tests/%s/peer_stores.cpp: two rows of %s' % (m, store[len('\0duplicate '):]))
            elif store not in listed.get(m, {}):
                failures.append('tests/%s/peer_stores.cpp: a row of %s, which G6 does not list (renamed or gone)'
                                % (m, store))
    return failures, owed_rows


def self_test():
    rows = [{'name': 'sgcl::a::S::x', 'file': 'src/a/s.h', 'line': 1},
            {'name': 'sgcl::a::S::y', 'file': 'src/a/s.h', 'line': 2},
            {'name': 'sgcl::b::T::z', 'file': 'sgcl/b/t.h', 'line': 3},
            {'name': 'sgcl::c::U::w', 'file': 'src/c/u.h', 'line': 4}]
    tables = {'a': {'sgcl::a::S::x': 'input', 'sgcl::a::S::gone': 'peer'}}
    failures, owed = check(rows, tables, {'b': 1})
    want = ['src/a/s.h:2: G6 lists sgcl::a::S::y',
            'c: 1 G6 rows, and the module has no table',
            'tests/a/peer_stores.cpp: a row of sgcl::a::S::gone']
    ok = len(failures) == 3 and all(any(f.startswith(w) for f in failures) for w in want) and owed == {'b': 1}
    clean, _ = check(rows[:2], {'a': {'sgcl::a::S::x': 'input', 'sgcl::a::S::y': 'peer'}}, {})
    text = '{"sgcl::a::S::x", source::input,\n {"(anonymous namespace)::V::v",  source::peer'
    found = ROW.findall(text)
    return ok and not clean and found == [('sgcl::a::S::x', 'input'), ('(anonymous namespace)::V::v', 'peer')], failures


def run_lint(jobs):
    out = tempfile.NamedTemporaryFile(prefix='peer-stores-', suffix='.json', delete=False)
    out.close()
    try:
        p = subprocess.run([sys.executable, '-I', DRIVER, '--units', 'lib', '--info', '--json', out.name,
                            '-j', str(jobs)], cwd=TREE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if p.returncode not in (0, 1) or not os.path.getsize(out.name):
            print(p.stdout[-4000:])
            raise SystemExit('peer_stores_test: the lint did not run (exit %d)' % p.returncode)
        with open(out.name, encoding='utf-8') as f:
            return json.load(f)
    finally:
        os.unlink(out.name)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--json', help='the JSON of a run of tools/rules_lint.py --units lib --info --json')
    ap.add_argument('-j', '--jobs', type=int, default=4)
    a = ap.parse_args()
    ok, got = self_test()
    if not ok:
        print('FAIL: the self-test of the matching: %s' % got)
        return 1
    if a.json:
        with open(a.json, encoding='utf-8') as f:
            findings = json.load(f)
    else:
        if not os.path.isdir(LLVM):
            print('peer_stores_test: no LLVM at %s (LLVM=<prefix>): skipped' % LLVM)
            return 77
        findings = run_lint(a.jobs)
    rows = [r for r in findings if r.get('code') == 'G6']
    tables = read_tables(TREE)
    failures, owed = check(rows, tables, OWED)
    held = sum(len(t) for t in tables.values())
    print('peer_stores_test: %d G6 rows; tables %s (%d rows); owed %s'
          % (len(rows), ', '.join('%s %d' % (m, len(t)) for m, t in sorted(tables.items())), held,
             ', '.join('%s %d' % (m, n) for m, n in sorted(owed.items()))))
    for f in failures:
        print('FAIL: ' + f)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
