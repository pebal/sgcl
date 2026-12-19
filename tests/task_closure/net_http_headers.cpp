//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/http/headers.h alone, first in its unit and without the precompiled headers (tests/CMakeLists.txt): a program awaiting
// a task through it links with the library alone (DESIGN 1104; before it, an undefined enqueue)
#include <sgcl/net/http/headers.h>

#include <tests/task_closure/await.h>

int main() {
    return task_closure::run();
}
