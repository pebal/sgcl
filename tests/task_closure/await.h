//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The body of the programs of tests/task_closure (DESIGN 1104): included after the one public header a program
// tests, which brings sgcl::async::task and nothing of sgcl/async/scheduler.h. A task awaits a task that ends at once
// and one that the awaiting task's own awaiter started (the start by a symmetric transfer, the end handing the
// awaiter back), and a thread waits for the outer one: the calls of the scheduler async/coroutine.h declares
// (enqueue, enqueue_quiet, transfer_from, transfer_to, go_on, on_worker), which the program links with the library
// alone. Each program returns 0 when the tasks gave what they should.
#pragma once

#include <cstdio>

namespace task_closure {
    inline sgcl::async::task<int> leaf(int v) {
        co_return v;
    }

    inline sgcl::async::task<int> chain(int n) {
        int sum = 0;
        for (int i = 1; i <= n; ++i) {
            sum += co_await leaf(i);
        }
        co_return sum;
    }

    inline sgcl::async::task<> nothing() {
        co_return;
    }

    inline sgcl::async::task<int> top() {
        co_await nothing();
        const int a = co_await chain(100);   // 5050: a chain of awaits, each start a transfer
        sgcl::async::task<int> t = leaf(7);
        const int b = co_await t;            // a task held by the awaiter, awaited by reference
        co_return a + b;
    }

    // The result of the tasks, checked: 0 when right
    inline int run() {
        const int got = top().wait();
        if (got != 5057) {
            std::fprintf(stderr, "task_closure: the tasks gave %d, not 5057\n", got);
            return 1;
        }
        return 0;
    }
}
