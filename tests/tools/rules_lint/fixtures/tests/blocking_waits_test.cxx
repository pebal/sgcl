// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W6 (DESIGN 1234) is read in the tests too, a test's
// coroutine as the library's. Each line with an "expect:" comment says what the lint must find on it; a line
// without one must give nothing.
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>

namespace {
    sgcl::async::task<int> a_tests_task(sgcl::async::channel<int> ch) {
        co_return ch.receive().wait().value_or(0);  // expect: W6
    }

    int a_tests_thread(sgcl::async::channel<int> ch) {
        return ch.receive().wait().value_or(0);  // expect: none: no coroutine
    }
}

int blocking_waits_test_uses() {
    sgcl::async::channel<int> ch(1);
    (void)a_tests_task(ch);
    return a_tests_thread(ch);
}
