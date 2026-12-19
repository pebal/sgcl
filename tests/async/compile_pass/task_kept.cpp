//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The other way of tests/async/compile_fail/task_*dropped.cpp (DESIGN 1457):
// every form that uses the task it is given compiles with the compiler's word
// on a dropped result made an error (ctest tests_async_compile_pass_task_kept,
// -Werror=unused-result -Werror=unused-value): a task co_awaited, waited for,
// spawned with its handle kept, started and let go of by go() or detach(),
// held in a container, and a drop marked as such.
#include <sgcl/async.h>
#include <sgcl/core.h>

using namespace sgcl;

async::task<int> seven() {
    co_return 7;
}

async::task<> nothing() {
    co_return;
}

async::task<int> awaited() {
    int v = co_await seven();
    co_await nothing();
    auto t = seven();
    co_return v + co_await t;
}

int main() {
    int a = seven().wait();
    nothing().wait();
    auto b = async::spawn(seven());
    async::go(nothing());
    auto c = nothing();
    c.spawn().detach();
    vector<async::task<int>> held;
    held.push_back(seven());
    (void)seven();  // nodiscard: the drop this check shows is marked, and runs nothing
    return a + b.wait() + held.back().wait() + awaited().wait() == 35 ? 0 : 1;
}
