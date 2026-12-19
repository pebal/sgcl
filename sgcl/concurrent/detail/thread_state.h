//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_NOINLINE, SGCL_INLINE_HOT

#include <cstdint>

namespace sgcl::inline v1::concurrent::detail {
    // What the module's structures keep per thread, read on their hot
    // paths: constinit and trivially destructible, so that a read is a
    // plain thread-local load with no guard of a dynamic initializer, the
    // first use of a thread going out of line (RULES 5, Inline). One
    // definition each, in the library (src/concurrent/thread_state.cpp).

    // The thread's ordinal + 1, given out in turn at the first use, modulo
    // 1024; 0 before it. The striped counts (the split list's elements, the
    // cache's hits and cursors, counter's cells) take their stripe from it,
    // so that up to as many threads as stripes each have one alone.
    SGCL_API extern constinit thread_local unsigned thread_stripe;

    SGCL_API SGCL_NOINLINE unsigned thread_stripe_first() noexcept;

    // The thread's ordinal, in [0, 1024): 1024 is a multiple of every
    // count of stripes and cells taken from it (16; 2 to 64)
    SGCL_INLINE_HOT unsigned thread_stripe_index() noexcept {
        unsigned s = thread_stripe;
        if (s == 0) [[unlikely]] {
            s = thread_stripe_first();
        }
        return s - 1;
    }

    // The state of the skip lists' generator of heights (xorshift64); 0
    // before the thread's first insertion, which seeds it
    SGCL_API extern constinit thread_local uint64_t skip_list_rng;

    SGCL_API SGCL_NOINLINE uint64_t skip_list_rng_first() noexcept;
}
