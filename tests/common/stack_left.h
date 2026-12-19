//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// at_left: runs a function where the thread's stack is nearly used up, for
// the tests of the net under a recursion (src/core/detail/stack_guard.h,
// DESIGN 546, 1622): the test's own frames of about 100 to 200 bytes a
// level are taken down to where the stack left, as the library counts it,
// is under `left`, and the function is called there. least_margin finds the
// smallest margin above the library's reserve at which a shallow call still
// passes, so that a test places a deep call where the net must stop it and
// a shallow one where it must not, in every build: a level's frame differs
// between builds, the margin is measured, never assumed.
//
//     small_stack::on_stack([&] {
//         const size_t m = stack_left_test::least_margin([&] { return shallow_passes(); });
//         stack_left_test::at_left(sgcl::detail::StackReserve + 2 * m, [&] { deep(); });
//     }, 128 * 1024);
//
// Avro's tests have their own form of the same (tests/encoding/avro.cpp).
#pragma once

#include <sgcl/core/detail/os.h>
#include <src/core/detail/stack_guard.h>   // the library's own header: the stack left

#include <cstddef>
#include <cstring>
#include <functional>

namespace stack_left_test {
    inline volatile const char* volatile escaped_frame = nullptr;

    // f, where the stack left is under `left` by at most one of these frames
    SGCL_NOINLINE inline void at_left(size_t left, const std::function<void()>& f) {
        if (sgcl::detail::stack_left() < left) {
            f();
            return;
        }
        char frame[100];
        std::memset(frame, 1, sizeof frame);
        escaped_frame = frame;   // the frame kept, its size counted
        at_left(left, f);
        escaped_frame = frame;
    }

    // The least margin above the library's reserve, in steps of 256 bytes,
    // at which `passes` answers true, up to a quarter of the reserve (8 KB
    // optimized, 16 KB with assertions, 64 KB under a sanitizer); 0 when it
    // never does
    inline size_t least_margin(const std::function<bool()>& passes) {
        size_t least = 0;
        for (size_t m = 256; m <= sgcl::detail::StackReserve / 4 && least == 0; m += 256) {
            at_left(sgcl::detail::StackReserve + m, [&] {
                if (passes()) {
                    least = m;
                }
            });
        }
        return least;
    }
}
