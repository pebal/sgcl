// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: a view kept by a
// coroutine's frame (RULES 3.5, pitfall 22), code V3 — a parameter of a view of a public coroutine dangles once the
// caller's text dies; the async form takes its text through a plain entry that copies it. Which functions are
// coroutines src/awaits.cxx says, which defines them. Each line with an "expect:" comment says what the lint must find
// on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/async/coroutine.h>

namespace sgcl::fixture {
    class awaiting {
    public:
        async::task<size_t> async_count(string_view text);              // expect: V3: a view parameter of a public coroutine
        async::task<size_t> async_sum(span<const int> data);            // expect: V3
        async::task<size_t> async_owned(string text);                   // expect: none: the text owned, a coroutine's own
        async::task<size_t> async_entry(string_view text);              // expect: V7: a plain entry, which copies: kept text
    };
}
