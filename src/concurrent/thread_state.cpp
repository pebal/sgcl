//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The per-thread state of sgcl/concurrent/detail/thread_state.h
#include <sgcl/concurrent/detail/thread_state.h>
#include <sgcl/core/detail/settings.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::concurrent::detail {
    constinit thread_local unsigned thread_stripe = 0;
    constinit thread_local uint64_t skip_list_rng = 0;

    namespace {
        // The next ordinal: written once by each thread's first use, by
        // any thread, so the word has a cache line to itself whatever the
        // linker lays out beside it (a line of padding before and after)
        struct NextStripe {
            unsigned char before[config::cache_line_size - sizeof(std::atomic<unsigned>)] = {};
            std::atomic<unsigned> next{0};
            unsigned char after[config::cache_line_size - sizeof(std::atomic<unsigned>)] = {};
        };

        constinit NextStripe next_stripe;
    }

    unsigned thread_stripe_first() noexcept {
        const unsigned s = next_stripe.next.fetch_add(1, std::memory_order_relaxed) % 1024 + 1;
        thread_stripe = s;
        return s;
    }

    uint64_t skip_list_rng_first() noexcept {
        // seeded by the address of the thread's own word, as before: no
        // two threads alive at once start from one state
        uint64_t s = 0x9E3779B97F4A7C15ull ^ reinterpret_cast<uintptr_t>(&skip_list_rng);
        if (s == 0) {
            s = 0x9E3779B97F4A7C15ull;
        }
        skip_list_rng = s;
        return s;
    }
}
