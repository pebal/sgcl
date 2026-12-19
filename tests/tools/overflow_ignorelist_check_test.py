#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Tests of tools/overflow_ignorelist_check.py (package 1272a): the list's form (one section, the brace form, fun:
and src: lines), the reading of a name as the function it belongs to, a glob that takes two functions refused (the
unanchored `vector::_inside` glob that took `deque<vector<T>>::_inside`), and the tree's own list in form. The
effect check reads an overflow build's objects and is not run here (docs/tools/overflow_checks.md).

    python3 -I tests/tools/overflow_ignorelist_check_test.py
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import overflow_ignorelist_check as check  # noqa: E402

HAVE_CXXFILT = os.path.isfile(os.path.join(check.LLVM, 'llvm-cxxfilt'))

VECTOR_INSIDE = '_ZNK4sgcl2v16vectorIiE7_insideEPKv'
DEQUE_INSIDE = '_ZNK4sgcl2v15dequeINS0_6vectorIiEEE7_insideEPKv'
VECTOR_STRING_INSIDE = '_ZNK4sgcl2v16vectorINS0_6stringEE7_insideEPKv'


class OverflowIgnorelistCheckTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.list = os.path.join(self.dir.name, 'list.txt')

    def tearDown(self):
        self.dir.cleanup()

    def write(self, text):
        with open(self.list, 'w') as f:
            f.write(text)

    def run_tool(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            rc = check.main(list(args))
        return rc, out.getvalue()

    def test_a_list_in_form_passes(self):
        self.write('# c\n[{unsigned-integer-overflow,implicit-*}]\nsrc:*/include/c++/v1/*\nfun:*9zero_longEPhm*\n')
        rc, out = self.run_tool('--ignorelist', self.list, '--list-only')
        self.assertEqual(rc, 0, out)
        self.assertIn('1 fun and 1 src entries, 0 failures', out)

    def test_a_section_with_a_bar_is_refused(self):
        self.write('[unsigned-integer-overflow|signed-integer-overflow]\nfun:*x*\n')
        rc, out = self.run_tool('--ignorelist', self.list, '--list-only')
        self.assertEqual(rc, 1)
        self.assertIn('matches nothing in clang 23', out)

    def test_two_sections_and_a_stray_line_are_refused(self):
        self.write('[{a}]\nfun:*x*\n[{b}]\nfunction:*y*\n')
        rc, out = self.run_tool('--ignorelist', self.list, '--list-only')
        self.assertEqual(rc, 1)
        self.assertIn('2 sections', out)
        self.assertIn('neither a section', out)

    def test_the_trees_list_is_in_form(self):
        rc, out = self.run_tool('--list-only')
        self.assertEqual(rc, 0, out)

    def test_a_name_is_read_as_its_function(self):
        self.assertEqual(check.function_key('sgcl::v1::vector<int>::_inside(void const*) const'),
                         'sgcl::v1::vector::_inside')
        self.assertEqual(check.function_key('sgcl::v1::deque<sgcl::v1::vector<int>>::_inside(void const*) const'),
                         'sgcl::v1::deque::_inside')
        # a lambda inside a function is that function
        self.assertEqual(check.function_key('sgcl::v1::detail::zero_long(unsigned char*, unsigned long)::$_0::'
                                            'operator()() const'), 'sgcl::v1::detail::zero_long')
        # a return type before a template's name
        self.assertEqual(check.function_key('unsigned char* sgcl::v1::Lz4Hc::_optimal<false>(int)'),
                         'sgcl::v1::Lz4Hc::_optimal')

    @unittest.skipUnless(HAVE_CXXFILT, 'llvm-cxxfilt of Homebrew llvm is not on this machine')
    def test_a_glob_that_takes_two_functions_is_refused(self):
        names = {VECTOR_INSIDE, DEQUE_INSIDE, VECTOR_STRING_INSIDE}
        more, _ = check.check_no_more([('*6vector*7_insideEPKv*', 55)], names)
        self.assertEqual(len(more), 1)
        self.assertIn('deque::_inside', more[0])
        more, unmatched = check.check_no_more([('_ZNK4sgcl2v16vectorI*E7_insideEPKv', 55)], names)
        self.assertEqual(more, [])
        self.assertEqual(unmatched, [])

    @unittest.skipUnless(HAVE_CXXFILT, 'llvm-cxxfilt of Homebrew llvm is not on this machine')
    def test_a_glob_that_takes_nothing_is_listed(self):
        more, unmatched = check.check_no_more([('*13no_such_thing*', 7)], {VECTOR_INSIDE})
        self.assertEqual(more, [])
        self.assertEqual(unmatched, [('*13no_such_thing*', 7)])

    def test_the_build_and_run_sh_name_only_the_unsigned_patterns(self):
        # add-signed-overflow-test would exempt a signed `a + b < a`, undefined behaviour the compare cannot catch
        # (review D4 of package 1272a): the preset's flags and both overflow sets of run.sh name the same two
        want = 'ignore-overflow-pattern=add-unsigned-overflow-test,negated-unsigned-const'
        for path, count in (('tools/overflow_checks.cmake', 1), ('tests/fuzz/run.sh', 2)):
            with open(os.path.join(ROOT, path), encoding='utf-8') as f:
                text = f.read()
            self.assertEqual(text.count(want), count, path)
            self.assertNotIn('add-signed-overflow-test,', text, path)

    def test_a_merged_call_at_line_0_is_not_judged(self):
        # the trapping build's folded handler calls: placed at line 0 of libc++'s sort, standing for the checks of the
        # library's comparator inlined into it (the fourth trial of package 1272a: 49 such calls); a check at a line
        # of a function the list names is still a failure
        frames = [('_ZNSt3__111__introsortIiEEvv', '/sdk/usr/include/c++/v1/__algorithm/sort.h', 0),
                  ('_ZNSt3__111__introsortIiEEvv', '/sdk/usr/include/c++/v1/__algorithm/sort.h', 312),
                  ('_ZN4sgcl2v16detail9zero_longEPhm', '/tree/src/core/detail/bytes.cpp', 98),
                  ('_ZN4sgcl2v13f', '/tree/src/a.cpp', 7)]
        saved = check.handler_frames
        check.handler_frames = lambda obj: frames
        try:
            failures, calls, merged = check.check_effect([('*9zero_longEPhm*', 52)], [('*/include/c++/v1/*', 40)],
                                                         ['x.o'])
        finally:
            check.handler_frames = saved
        self.assertEqual((calls, merged), (4, 1))
        self.assertEqual(len(failures), 2)
        self.assertIn('sort.h', failures[0])
        self.assertIn('zero_long', failures[1])

    def test_no_object_is_refused(self):
        rc, _ = self.run_tool(os.path.join(self.dir.name, 'none'))
        self.assertEqual(rc, 2)


if __name__ == '__main__':
    unittest.main()
