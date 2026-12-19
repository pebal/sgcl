//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The call chains whose stacktraces the tests read: three functions, each
// calling the next on a line it records (__LINE__ on the line of the call),
// the last one taking the trace. chain_dwarf5.cpp is built with DWARF 5,
// chain_dwarf4.cpp with DWARF 4 (tests/CMakeLists.txt).
#pragma once

#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>

namespace stacktrace_test {
    struct Captured {
        sgcl::stacktrace trace;
        int lines[3] = {};   // the call's line in the leaf, the middle, the top
    };

    void chain5(Captured& out);
    void chain4(Captured& out);
}
