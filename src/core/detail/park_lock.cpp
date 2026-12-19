//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The contended path of sgcl/core/detail/park_lock.h
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::detail {
    void ParkLock::_lock_contended() noexcept {
        // config::backoff_max: a cap of 32 (the channel ring's) was slower,
        // 16 tasks on a pool of 4 1450 -> 1780 ns, 8 tasks on weighted
        // permits 290 -> 460 (DESIGN 1120); fewer rounds or a lower cap made
        // the priority queue's pairs two to three times slower at 48 threads
        // and the weighted cache no faster (DESIGN 1123)
        Backoff<> backoff;
        for (unsigned round = 0; round < SpinRounds; ++round) {
            backoff();
            if (word.load(std::memory_order_relaxed) == 0) {
                uint32_t expected = 0;
                if (word.compare_exchange_strong(expected, 1, std::memory_order_acquire, std::memory_order_relaxed)) {
                    return;
                }
            }
        }
        while (word.exchange(2, std::memory_order_acquire) != 0) {
            parked([&] { word.wait(2, std::memory_order_relaxed); });
        }
    }
}
