#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The reports of a run of the integer-overflow build read against the known inline wraps.

    python3 -I tools/overflow_reports.py LOG... [--ubsan-dir DIR]... [--known FILE] [--tree DIR]

LOG is the output of one program of the run: a gtest program or a libFuzzer harness. Each one must hold that
program's end line (gtest's `[==========] N tests from M test suites ran.`, libFuzzer's `Done N runs in`): a log
without it is a program that never ran, crashed, was cut short or failed to build, and is refused. --ubsan-dir names
a directory of the sanitizer's own logs, the files UBSAN_OPTIONS=log_path=DIR/ovf writes, one a process, the
children and the death tests' processes included; they hold reports alone and need no end line, and are read only
beside at least one program's log.

A report is a `<file>:<line>:<col>: runtime error: <what>` anywhere on a line (another process's output may stand
before it); a place is its file, line and column, counted once however often it was reported. The column is the
operator's.

The known list (tools/overflow_known.txt) has five fields a line separated by tabs (file, function, expression, kind,
reason) and an optional sixth, `k/n`: the expression stands on n lines of its file and the entry is the k-th of them;
without it, on exactly one. A place is known when an entry names its file, the entry's line is the place's line and
the place's column falls inside the expression's text on that line. The list is checked against the tree first:
an entry whose expression stands on another number of lines than it says is refused, so a moved or doubled
expression is seen. The kinds: `deliberate` (a wrap that is the code's meaning), `guarded` (a size or position
arithmetic that wraps, caught by a compare named in the reason), `finding` (a defect not yet fixed).

The source is read from the report's path, or, where that path does not exist, from the path's part in the
repository under --tree (by default the repository this tool lies in).

Exit status: 0 when every place is known and none is a finding; 1 when a place is new (whatever else was
reported); 3 when no place is new but a known finding was reported again (it stays open until its fix lands); 2 for
a log without its program's end line, a log or a list that does not read, or a list that does not fit the tree
(package 1272a; docs/tools/overflow_checks.md).
"""
import argparse
import os
import re
import sys

REPORT = re.compile(r'(?P<path>[^\s:]+):(?P<line>\d+):(?P<col>\d+): runtime error: (?P<what>.*)$')
GTEST_END = re.compile(r'\[==========\] \d+ tests? from \d+ test suites? ran\.')
FUZZER_END = re.compile(r'\bDone \d+ runs in \d+ second')
KINDS = ('deliberate', 'guarded', 'finding')
OCCURRENCE = re.compile(r'^(?P<k>[1-9]\d*)/(?P<n>[1-9]\d*)$')


class ListError(ValueError):
    pass


def read_known(path):
    entries = []
    with open(path, encoding='utf-8') as f:
        for number, raw in enumerate(f, 1):
            line = raw.rstrip('\n')
            if not line.strip() or line.startswith('#'):
                continue
            fields = line.split('\t')
            if len(fields) not in (5, 6) or not all(x.strip() for x in fields):
                raise ListError('%s:%d: five or six fields separated by tabs, each non-empty' % (path, number))
            if fields[3] not in KINDS:
                raise ListError('%s:%d: the kind is %s, not %r' % (path, number, ', '.join(KINDS), fields[3]))
            k, n = 1, 1
            if len(fields) == 6:
                m = OCCURRENCE.match(fields[5])
                if not m or int(m.group('k')) > int(m.group('n')):
                    raise ListError('%s:%d: the sixth field is k/n with 1 <= k <= n, not %r' % (path, number, fields[5]))
                k, n = int(m.group('k')), int(m.group('n'))
            entries.append({'file': fields[0], 'function': fields[1], 'expression': fields[2], 'kind': fields[3],
                            'reason': fields[4], 'k': k, 'n': n, 'line': number, 'met': 0})
    return entries


def expression_lines(text_lines, expression):
    return [i for i, t in enumerate(text_lines, 1) if expression in t]


def entry_line(entry, text_lines, where):
    """The line of the file the entry names, or ListError when the expression stands on another number of lines"""
    found = expression_lines(text_lines, entry['expression'])
    if len(found) != entry['n']:
        raise ListError('%s: the entry of line %d (%r) stands on %d lines of %s, the list says %d%s' % (
            where, entry['line'], entry['expression'], len(found), entry['file'], entry['n'],
            (' (%s)' % ', '.join(str(x) for x in found)) if found else ''))
    return found[entry['k'] - 1]


def check_known(entries, tree, known_path):
    """Every entry against the files of the tree: the expression on exactly the lines it says"""
    cache = {}
    for e in entries:
        p = os.path.join(tree, e['file'])
        if p not in cache:
            if not os.path.isfile(p):
                raise ListError('%s:%d: %s is no file of %s' % (known_path, e['line'], e['file'], tree))
            cache[p] = read_lines(p)
        entry_line(e, cache[p], known_path)


def read_lines(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read().split('\n')


def read_reports(paths, need_end, places):
    for path in paths:
        ended = False
        with open(path, encoding='utf-8', errors='replace') as f:
            for raw in f:
                if GTEST_END.search(raw) or FUZZER_END.search(raw):
                    ended = True
                m = REPORT.search(raw.rstrip('\n'))
                if not m:
                    continue
                key = (m.group('path'), int(m.group('line')), int(m.group('col')))
                if key not in places:
                    places[key] = {'what': m.group('what'), 'count': 0}
                places[key]['count'] += 1
        if need_end and not ended:
            raise ListError('%s: no end line of a gtest program or a libFuzzer run (a program that did not run to its '
                            'end, or a log cut short)' % path)


def names_file(report_path, entry_file):
    p = report_path.replace('\\', '/')
    return p == entry_file or p.endswith('/' + entry_file)


def source_of(report_path, tree, entries):
    candidates = [report_path]
    for e in entries:
        if names_file(report_path, e['file']):
            candidates.append(os.path.join(tree, e['file']))
    candidates.append(os.path.join(tree, report_path.lstrip('/')))
    for c in candidates:
        if os.path.isfile(c):
            return c
    return None


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('logs', nargs='+', help='the logs of the run\'s programs (gtest programs, libFuzzer harnesses)')
    ap.add_argument('--ubsan-dir', action='append', default=[], help='a directory of the sanitizer\'s log_path files')
    ap.add_argument('--known', default=os.path.join(here, 'overflow_known.txt'), help='the known inline wraps')
    ap.add_argument('--tree', default=os.path.dirname(here), help='the tree the run was built from')
    a = ap.parse_args(argv)
    places = {}
    sanitizer_logs = []
    try:
        entries = read_known(a.known)
        check_known(entries, a.tree, a.known)
        read_reports(a.logs, True, places)
        for d in a.ubsan_dir:
            if not os.path.isdir(d):
                raise ListError('%s: no directory' % d)
            sanitizer_logs += sorted(os.path.join(d, x) for x in os.listdir(d) if os.path.isfile(os.path.join(d, x)))
        read_reports(sanitizer_logs, False, places)
        lines_of = {}
        new, findings, guarded, deliberate = [], [], [], 0
        for (path, line, col), p in sorted(places.items()):
            where = '%s:%d:%d: %s' % (path, line, col, p['what'])
            src = source_of(path, a.tree, entries)
            if src is None:
                new.append(where + ' (source not found)')
                continue
            if src not in lines_of:
                lines_of[src] = read_lines(src)
            text = lines_of[src]
            hit = None
            for e in entries:
                if not names_file(path, e['file']) or entry_line(e, text, src) != line:
                    continue
                t, x = text[line - 1], e['expression']
                i = t.find(x)
                while i >= 0 and hit is None:
                    if i < col <= i + len(x):
                        hit = e
                    i = t.find(x, i + 1)
                if hit:
                    break
            if hit is None:
                new.append(where)
                continue
            hit['met'] += 1
            tag = '%s line %d' % (os.path.basename(a.known), hit['line'])
            if hit['kind'] == 'finding':
                findings.append('%s [known finding, %s]' % (where, tag))
            elif hit['kind'] == 'guarded':
                guarded.append('%s [guarded, %s]' % (where, tag))
            else:
                deliberate += 1
    except (OSError, ListError) as e:
        print('overflow_reports: %s' % e, file=sys.stderr)
        return 2
    for w in new:
        print('new: ' + w)
    for w in findings:
        print('finding: ' + w)
    for w in guarded:
        print('guarded: ' + w)
    for e in entries:
        if not e['met']:
            print('unmet: %s line %d: %s %r (%s)' % (os.path.basename(a.known), e['line'], e['file'], e['expression'],
                                                    e['kind']))
    unmet = sum(1 for e in entries if not e['met'])
    print('overflow_reports: %d places in %d program logs and %d sanitizer logs, %d known deliberate, %d guarded, '
          '%d known findings, %d new; %d of %d entries met no report' % (
              len(places), len(a.logs), len(sanitizer_logs), deliberate, len(guarded), len(findings), len(new),
              unmet, len(entries)))
    return 1 if new else 3 if findings else 0


if __name__ == '__main__':
    sys.exit(main())
