//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A task a coroutine returns, let go of in the statement that made it: never
// started, it is destroyed and its body never runs (DESIGN 302), so the
// compiler names the statement (DESIGN 1457). The other way:
// tests/async/compile_pass/task_kept.cpp.
// expect: ignoring return value of type '[A-Za-z0-9_:]*task<int>' declared with 'nodiscard' attribute
#include <sgcl/async.h>

using namespace sgcl;

async::task<int> seven() {
    co_return 7;
}

int main() {
    seven();
}
