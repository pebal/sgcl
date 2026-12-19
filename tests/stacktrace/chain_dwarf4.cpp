//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The chain of DWARF 4 (chain.h); every function noinline and doing work
// after its call, so that no call becomes a jump and no frame is lost. Its
// lines and arithmetic differ from chain_dwarf5.cpp's, so that the linker
// does not fold the two chains' identical code into one
#include <tests/stacktrace/chain.h>

namespace stacktrace_test {
    namespace {
        SGCL_NOINLINE int leaf4(Captured& out) {
            out.trace = sgcl::stacktrace::current(); out.lines[0] = __LINE__;
            asm volatile("" ::: "memory");
            return out.lines[0];
        }

        SGCL_NOINLINE int middle4(Captured& out) {
            const int r = leaf4(out); out.lines[1] = __LINE__;
            asm volatile("" ::: "memory");
            return r + 4;
        }
    }

    SGCL_NOINLINE void chain4(Captured& out) {
        const int r = middle4(out); out.lines[2] = __LINE__;
        asm volatile("" : : "r"(r) : "memory");
    }
}
