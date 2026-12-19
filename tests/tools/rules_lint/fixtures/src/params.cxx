// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that defines sgcl/fixture/params.hxx's
// coroutines and entries, whose lines say what A2 finds there (RULES 4 "Parameters"). A line without an "expect:"
// comment must give nothing.
#include "../sgcl/fixture/params.hxx"

namespace sgcl::fixture {
    namespace {
        async::task<> co_add(tracked_ptr<item> one) {
            one->n++;
            co_return;
        }
    }

    async::task<> registry::async_add(tracked_ptr<item> one) {
        one->n++;
        co_return;
    }

    async::task<> registry::async_bad(const tracked_ptr<item>& one) {
        one->n++;
        co_return;
    }

    async::task<> registry::async_text(const string& text) {
        (void)text.size();
        co_return;
    }

    async::task<> registry::async_entry(const tracked_ptr<item>& one) {
        return co_add(one);
    }

    async::task<> registry::async_count(const int& n) {
        (void)n;
        co_return;
    }
}
