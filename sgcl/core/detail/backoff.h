//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/os.h>

namespace sgcl::inline v1::detail {
    // The wait between two attempts at a contended word (the backoff of
    // Herlihy and Shavit): one pause after the first failed
    // compare-exchange, twice as many after each next, up to
    // config::backoff_max. Many threads at one word otherwise spend more
    // on their retries than on their operations; the backoff turns the
    // storm into near-serial exchanges. A local of the operation, so that
    // every operation starts at one pause. Max caps the pauses:
    // config::backoff_max for a word that is the whole structure (the
    // stack's head), less where a long pause leaves work undone that
    // others wait for (the channel's ring). config::backoff_max is a
    // setting of the library's build, read from the library (DESIGN 573):
    // Backoff<> reads it after its pauses, where a load costs nothing
    // beside them, and a fixed cap is a constant of its own.
    inline constexpr unsigned LibraryBackoffMax = ~0u;   // Max: config::backoff_max

    template<unsigned Max = LibraryBackoffMax>
    struct Backoff {
        unsigned pauses = 1;

        void operator()() noexcept {
            for (unsigned i = 0; i < pauses; ++i) {
                os::spin_pause();
            }
            unsigned max;
            if constexpr (Max == LibraryBackoffMax) {
                max = config::backoff_max;
            } else {
                max = Max;
            }
            if (pauses < max) {
                pauses *= 2;
            }
        }
    };
}
