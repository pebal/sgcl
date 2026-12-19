//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/async/barrier.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/barrier.h>
#include <sgcl/async/watch.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        struct BarrierState {
            static constexpr unsigned Bits = 21;
            static constexpr uint64_t Mask = (uint64_t(1) << Bits) - 1;

            SGCL_INLINE_HOT static uint64_t pack(uint64_t arrived, uint64_t expected, uint64_t next) noexcept {
                return arrived | expected << Bits | next << (2 * Bits);
            }

            SGCL_INLINE_HOT static uint64_t arrived(uint64_t w) noexcept {
                return w & Mask;
            }

            SGCL_INLINE_HOT static uint64_t expected(uint64_t w) noexcept {
                return w >> Bits & Mask;
            }

            SGCL_INLINE_HOT static uint64_t next(uint64_t w) noexcept {
                return w >> (2 * Bits) & Mask;
            }

            BarrierState(size_t n, function<void()> f)
            : word(pack(0, n, n))
            , round(make_watch_round(0))
            , completion(std::move(f)) {
            }

            atomic<uint64_t> word;
            atomic<tracked_ptr<WatchRound>> round;   // the waits of the current phase, closed by its last arrival
            atomic<uint64_t> phase = {0};
            function<void()> completion;

            // The phase ended by this arrival or drop: the completion run,
            // the next phase's round put in, this one's closed. What the
            // completion throws comes out of the call that ran it, after the
            // others are let go
            void complete(const tracked_ptr<WatchRound>& r) {
                std::exception_ptr error;
                if (completion) {
                    try {
                        completion();
                    } catch (...) {
                        error = std::current_exception();
                    }
                }
                uint64_t p = phase.fetch_add(1, std::memory_order_release) + 1;
                round.store(make_watch_round(p), std::memory_order_seq_cst);
                r->close();
                if (error) {
                    std::rethrow_exception(error);
                }
            }

            // An arrival: true for the last of the phase (the phase ended here)
            bool arrive() {
                uint64_t w = word.load(std::memory_order_acquire);
                for (;;) {
                    uint64_t a = arrived(w) + 1, e = expected(w), n = next(w);
                    uint64_t to = a >= e ? pack(0, n, n) : pack(a, e, n);
                    if (word.compare_exchange_weak(w, to, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        return a >= e;
                    }
                }
            }

            // A drop: one fewer in this phase and the next ones; true when it
            // ended the phase
            bool drop() {
                uint64_t w = word.load(std::memory_order_acquire);
                for (;;) {
                    uint64_t a = arrived(w), e = expected(w), n = next(w);
                    assert(e > 0 && n > 0 && "arrive_and_drop with nobody left to drop");
                    --e;
                    --n;
                    bool last = a >= e;
                    uint64_t to = last ? pack(0, n, n) : pack(a, e, n);
                    if (word.compare_exchange_weak(w, to, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        return last;
                    }
                }
            }
        };
    }
}
