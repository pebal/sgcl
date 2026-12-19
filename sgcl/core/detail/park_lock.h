//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's lock of a short hold, outside the engine: the concurrent
// priority queue's heap and a weighted cache's entry (concurrent), the
// semaphore's list, the resource pool's, the blocking pool's queue, the
// circuit breaker's state, singleflight's shards and the reactor's slots
// (async), a connection's and the simulated network's state (net). In core, the lowest module that
// needs it (DESIGN 1120, 1123)
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT, SGCL_NOINLINE

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::detail {
    // 0 free, 1 taken, 2 taken with a thread parked on the word (Drepper's
    // second mutex). Held for a short stretch of its user's own work, never
    // across a wait: nothing under it parks or blocks (a step of the heap runs
    // the program's comparison and moves its elements), and the wakes a hold
    // decides are made after its release. The exception is the reactor's
    // slot on a system with kqueue: a plain thread's join and leave make
    // the kevent call that registers or takes out a descriptor under it,
    // and an interrupt triggers each listed thread's queue, one call a
    // thread (src/async/thread_wait.cpp); none of those calls waits. A
    // taker that finds it taken spins with the backoff while the
    // word reads taken, up to SpinRounds attempts (about 2 ms of a core at
    // config::backoff_max's default), then parks: it stores 2 and waits for
    // the word to change (detail::parked, RULES 3.15a), and an unlock that
    // finds 2 wakes one parked thread. With more takers than cores, a holder
    // taken off its processor costs each taker its spin and no more: an
    // exchange loop that only paused burned whole quanta there, and starved
    // the holder's release under the thread sanitizer (DESIGN 1120, 1123).
    // Not recursive
    struct ParkLock {
        std::atomic<uint32_t> word = {0};

        // A free lock: one compare-exchange in the caller (one per
        // operation of its holder, RULES 5 Inline); the spin and the park
        // out of line
        SGCL_INLINE_HOT void lock() noexcept {
            uint32_t expected = 0;
            if (!word.compare_exchange_strong(expected, 1, std::memory_order_acquire, std::memory_order_relaxed)) [[unlikely]] {
                _lock_contended();
            }
        }

        SGCL_INLINE_HOT void unlock() noexcept {
            if (word.exchange(0, std::memory_order_release) == 2) [[unlikely]] {
                word.notify_one();
            }
        }

        // The lock found taken: SpinRounds rounds of Backoff<>, then the
        // park on the word
        SGCL_API SGCL_NOINLINE void _lock_contended() noexcept;

        static constexpr unsigned SpinRounds = 64;
    };
}
