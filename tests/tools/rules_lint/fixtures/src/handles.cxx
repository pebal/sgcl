// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that reads sgcl/fixture/handles.hxx, whose
// lines say what H1 finds there (RULES 3.1, 3.9, DESIGN 866, 873). It instantiates the member function template
// templated_coroutine::async_read<int> (its other one stays a template, unread) and makes the detail class Relaxed
// managed, as the library makes such a class. A line without an "expect:" comment must give nothing.
#include "../sgcl/fixture/handles.hxx"

using namespace sgcl;
using namespace sgcl::fixture;

async::task<int> read_templated(templated_coroutine& t) {
    return t.async_read<int>();
}

tracked_ptr<fixture::detail::Relaxed> relaxed() {
    return make_tracked<fixture::detail::Relaxed>();
}
