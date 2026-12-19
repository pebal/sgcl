//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The same for task<void>, a specialization of its own that carries the
// attribute itself (DESIGN 1457): a task<> let go of where it was made is named.
// expect: ignoring return value of type '[A-Za-z0-9_:]*task<(void)?>' declared with 'nodiscard' attribute
#include <sgcl/async.h>

using namespace sgcl;

async::task<> nothing() {
    co_return;
}

async::task<> caller() {
    nothing();
    co_return;
}

int main() {
    caller().wait();
}
