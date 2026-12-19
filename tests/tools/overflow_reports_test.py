#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Tests of tools/overflow_reports.py (package 1272a).

A place is known by its line and its column inside the entry's expression text; an entry's text stands on exactly
the lines the list says; a program's log needs its end line; a report counts wherever it stands on its line; the
sanitizer's own log files are read beside the program logs. The exit statuses: 0 (every place known, none a finding),
1 (a new place), 3 (a known finding alone), 2 (a log or a list that does not read or does not fit the tree). The
tree's own tools/overflow_known.txt is checked against the tree.

    python3 -I tests/tools/overflow_reports_test.py
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import overflow_reports  # noqa: E402

GTEST_END = '[==========] 3 tests from 1 test suite ran. (4 ms total)'
FUZZER_END = 'Done 37434 runs in 61 second(s)'

# The source of the cases: line 2 a counted loop, line 3 a size sum, line 4 a hash, lines 5 and 6 the same text
# twice (the shape of lz4_block.h's two `ml - Lz4MinMatch`), line 7 a guarded window test
SOURCE = ('int f() {\n'
          '    for (size_t i = h.count - 1; i-- > 0;) {}\n'
          '    size_t s = a + b;\n'
          '    return h * K;\n'
          '    const size_t extra = ml - Lz4MinMatch;\n'
          '    const size_t extra = ml - Lz4MinMatch;\n'
          '    if (uint32_t(here - 1 - c) >= span) {}\n'
          '}\n')


def column(line_text, operator_text):
    """The 1-based column UBSan gives: the operator's"""
    return line_text.index(operator_text) + 1


class OverflowReportsTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        self.tree = os.path.join(self.root, 'tree')
        os.makedirs(os.path.join(self.tree, 'src', 'x'))
        self.source = os.path.join(self.tree, 'src', 'x', 'a.cpp')
        with open(self.source, 'w') as f:
            f.write(SOURCE)
        self.lines = SOURCE.split('\n')
        self.known = os.path.join(self.root, 'known.txt')
        self.write_known('# a comment\n\n'
                         'src/x/a.cpp\tf\ti-- > 0\tdeliberate\ta counter\n'
                         'src/x/a.cpp\tf\th * K\tfinding\ta defect not yet fixed\n'
                         'src/x/a.cpp\tf\tml - Lz4MinMatch\tfinding\tthe second of the two\t2/2\n'
                         'src/x/a.cpp\tf\tuint32_t(here - 1 - c) >= span\tguarded\tits compare `>= span`\n')

    def tearDown(self):
        self.dir.cleanup()

    def write_known(self, text):
        with open(self.known, 'w') as f:
            f.write(text)

    def log(self, name, lines, end=GTEST_END):
        path = os.path.join(self.root, name)
        with open(path, 'w') as f:
            f.write('\n'.join(lines + ([end] if end else [])) + '\n')
        return path

    def run_tool(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                rc = overflow_reports.main(list(args) + ['--tree', self.tree])
            except SystemExit as e:   # argparse
                rc = e.code
        return rc, out.getvalue(), err.getvalue()

    def report(self, line, operator, path=None, what='unsigned integer overflow: 0 - 1 cannot be represented'):
        return '%s:%d:%d: runtime error: %s' % (path or self.source, line, column(self.lines[line - 1], operator), what)

    # what is known

    def test_a_known_deliberate_place_passes(self):
        log = self.log('a.log', ['noise', self.report(2, 'i--'), self.report(2, 'i--')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 0, out)
        self.assertIn('1 places in 1 program logs and 0 sanitizer logs, 1 known deliberate, 0 guarded, 0 known '
                      'findings, 0 new; 3 of 4 entries', out)

    def test_another_operator_of_a_known_line_is_new(self):
        # the reviewer's xz_format.cpp:186:37 and tar.cpp:938:31: the `h.count - 1` beside the known `i-- > 0`
        log = self.log('a.log', [self.report(2, '- 1')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 1, out)
        self.assertIn('new: %s:2:' % self.source, out)

    def test_the_same_text_on_another_line_is_new(self):
        # the reviewer's lz4_block.h:275:37, the sequence writer's `ml - Lz4MinMatch`, read as the finding of 630
        log = self.log('a.log', [self.report(5, '- Lz4')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 1, out)
        self.assertIn('new: %s:5:' % self.source, out)
        log = self.log('b.log', [self.report(6, '- Lz4')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 3, out)

    def test_a_text_on_several_lines_without_its_place_is_refused(self):
        self.write_known('src/x/a.cpp\tf\tml - Lz4MinMatch\tfinding\tr\n')
        log = self.log('a.log', [self.report(6, '- Lz4')])
        rc, _, err = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 2)
        self.assertIn('stands on 2 lines', err)

    def test_a_changed_count_of_a_doubled_text_is_refused(self):
        # the list says 2/2: a third copy of the line (a doubled expression), then one copy gone (a moved one)
        log = self.log('a.log', [self.report(6, '- Lz4')])
        with open(self.source, 'w') as f:
            f.write(SOURCE[:-2] + '    const size_t extra = ml - Lz4MinMatch;\n}\n')
        rc, _, err = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 2)
        self.assertIn('stands on 3 lines', err)
        with open(self.source, 'w') as f:
            f.write(SOURCE.replace('    const size_t extra = ml - Lz4MinMatch;\n', '', 1))
        rc, _, err = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 2)
        self.assertIn('stands on 1 lines', err)

    def test_a_text_on_no_line_is_refused(self):
        self.write_known('src/x/a.cpp\tf\tx * 1103515245u\tdeliberate\tr\n')
        log = self.log('a.log', [self.report(2, 'i--')])
        rc, _, err = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 2)
        self.assertIn('stands on 0 lines', err)

    def test_a_known_finding_alone_is_status_3(self):
        log = self.log('a.log', [self.report(4, '* K')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 3, out)
        self.assertIn('finding: %s:4:' % self.source, out)

    def test_a_new_place_beside_a_known_finding_is_status_1(self):
        log = self.log('a.log', [self.report(4, '* K'), self.report(3, '+ b')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 1, out)
        self.assertIn('finding:', out)
        self.assertIn('new:', out)

    def test_guarded_places_are_printed_apart_and_pass(self):
        line = self.lines[6]
        first = column(line, '- 1')
        second = line.index('- c') + 1
        log = self.log('a.log', ['%s:7:%d: runtime error: x' % (self.source, first),
                                 '%s:7:%d: runtime error: y' % (self.source, second)])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.count('guarded: '), 2)
        self.assertIn('0 known deliberate, 2 guarded', out)

    # the logs

    def test_an_empty_log_is_refused(self):
        log = self.log('a.log', [], end=None)
        rc, _, err = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 2)
        self.assertIn('no end line', err)

    def test_a_log_without_its_end_line_is_refused(self):
        # a program that crashed, a harness whose build failed, a log cut short
        log = self.log('a.log', [self.report(2, 'i--'), '[ RUN      ] X.Y'], end=None)
        rc, _, err = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 2)
        self.assertIn('a.log', err)

    def test_a_libfuzzer_end_line_is_an_end(self):
        log = self.log('a.log', [self.report(2, 'i--')], end=FUZZER_END)
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 0, out)

    def test_a_report_after_other_text_on_its_line_counts(self):
        # the reviewer's edge-logs.log: another process's output before the report on the same line
        log = self.log('a.log', ['[ RUN      ] X.Y' + self.report(3, '+ b')])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 1, out)
        self.assertIn('1 places', out)

    def test_the_sanitizers_own_logs_are_read_beside_the_program_logs(self):
        # UBSAN_OPTIONS=log_path=DIR/ovf: one file a process, a death test's child's included, no end line
        d = os.path.join(self.root, 'ubsan')
        os.makedirs(d)
        with open(os.path.join(d, 'ovf.4242'), 'w') as f:
            f.write(self.report(3, '+ b') + '\n')
        log = self.log('a.log', [])
        rc, out, _ = self.run_tool(log, '--ubsan-dir', d, '--known', self.known)
        self.assertEqual(rc, 1, out)
        self.assertIn('1 program logs and 1 sanitizer logs', out)
        rc, _, _ = self.run_tool('--ubsan-dir', d, '--known', self.known)
        self.assertEqual(rc, 2)

    def test_several_logs_count_a_place_once(self):
        a = self.log('a.log', [self.report(2, 'i--')])
        b = self.log('b.log', [self.report(2, 'i--'), self.report(3, '+ b')])
        rc, out, _ = self.run_tool(a, b, '--known', self.known)
        self.assertEqual(rc, 1)
        self.assertIn('2 places in 2 program logs', out)
        self.assertIn('1 known deliberate, 0 guarded, 0 known findings, 1 new', out)

    def test_a_path_of_another_tree_is_read_under_tree(self):
        moved = '/nowhere/build/tree/src/x/a.cpp'
        log = self.log('a.log', [self.report(2, 'i--', path=moved)])
        rc, out, _ = self.run_tool(log, '--known', self.known)
        self.assertEqual(rc, 0, out)

    # the list

    def test_a_malformed_known_list_is_refused(self):
        log = self.log('a.log', [self.report(2, 'i--')])
        for bad in ('src/x/a.cpp\tf\ti-- > 0\n', 'src/x/a.cpp\tf\ti-- > 0\tmaybe\tr\n',
                    'src/x/a.cpp\t\ti-- > 0\tdeliberate\tr\n', 'src/x/a.cpp\tf\ti-- > 0\tdeliberate\tr\t3/2\n',
                    'src/x/a.cpp\tf\ti-- > 0\tdeliberate\tr\ttwo\n', 'src/y/none.cpp\tf\tx\tdeliberate\tr\n'):
            self.write_known(bad)
            rc, _, err = self.run_tool(log, '--known', self.known)
            self.assertEqual(rc, 2, bad)
            self.assertIn('overflow_reports:', err)

    def test_a_missing_log_is_refused(self):
        rc, _, _ = self.run_tool(os.path.join(self.root, 'none.log'), '--known', self.known)
        self.assertEqual(rc, 2)

    def test_the_trees_known_list_fits_the_tree(self):
        path = os.path.join(ROOT, 'tools', 'overflow_known.txt')
        entries = overflow_reports.read_known(path)
        self.assertGreater(len(entries), 0)
        overflow_reports.check_known(entries, ROOT, path)   # every text on exactly the lines it says
        kinds = {e['kind'] for e in entries}
        self.assertLessEqual(kinds, set(overflow_reports.KINDS))


if __name__ == '__main__':
    unittest.main()
