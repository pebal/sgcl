//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/async/circuit_breaker.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/circuit_breaker.h>
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/dynamic_array.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        struct BreakerState {
            // The word: the generation above, the state in two bits, the
            // trials let through in the half-open state below. A change of
            // state starts a generation with no trials; a trial is a
            // compare-exchange of the whole word, so that it lands only in
            // the generation and the state its caller read (a count of its
            // own, apart from the generation, could be taken by a caller of
            // an earlier half-open period after the reset of a later one,
            // which then refused every call: no trial in flight, the count
            // full, nothing to record)
            static constexpr unsigned StateShift = 24;
            static constexpr unsigned GenShift = 26;
            static constexpr uint64_t TrialMask = (uint64_t(1) << StateShift) - 1;
            static constexpr size_t MaxTrials = (size_t)TrialMask;

            SGCL_INLINE_HOT static circuit_state state_of(uint64_t w) noexcept {
                return (circuit_state)((w >> StateShift) & 3);
            }

            SGCL_INLINE_HOT static uint64_t gen_of(uint64_t w) noexcept {
                return w >> GenShift;
            }

            SGCL_INLINE_HOT static uint64_t trials_of(uint64_t w) noexcept {
                return w & TrialMask;
            }

            explicit BreakerState(circuit_options o)
            : options(std::move(o))
            , ring(options.window) {
            }

            circuit_options options;
            std::atomic<uint64_t> word = {(uint64_t)circuit_state::closed << StateShift};   // generation 0, closed, no trials
            std::atomic<int64_t> opened_at = {0};       // the clock's ticks
            sgcl::detail::ParkLock lock;
            dynamic_array<uint8_t> ring;                // bit 0 failed, bit 1 slow; under the lock
            size_t at = 0, count = 0, failures = 0, slow = 0, trial_successes = 0;

            SGCL_INLINE_HOT circuit_state state() const noexcept {
                return state_of(word.load(std::memory_order_acquire));
            }

            // A change of state to `to` from `from` in generation `gen`, under
            // the lock: the window cleared, a new generation; false when
            // another got there (the state or the generation moved on). The
            // time it opened is stored before the state is seen. A trial's
            // compare-exchange is the only change of the word outside the
            // lock: one that lands before the store counts in the generation
            // that ends, and its outcome is not counted
            bool change_to(uint64_t gen, circuit_state from, circuit_state to) noexcept {
                uint64_t w = word.load(std::memory_order_acquire);
                if (gen_of(w) != gen || state_of(w) != from) {
                    return false;
                }
                if (to == circuit_state::open) {
                    opened_at.store(clock::now().time_since_epoch().count(), std::memory_order_release);
                }
                at = count = failures = slow = trial_successes = 0;
                word.store(((gen + 1) << GenShift) | ((uint64_t)to << StateShift), std::memory_order_release);
                return true;
            }

            void told(circuit_state to) {
                if (options.on_change) {
                    options.on_change(to);
                }
            }

            // Whether a call may go now, and its generation
            bool allow(uint64_t& gen) {
                for (;;) {
                    uint64_t w = word.load(std::memory_order_acquire);
                    gen = gen_of(w);
                    switch (state_of(w)) {
                    case circuit_state::closed:
                        return true;
                    case circuit_state::open: {
                        int64_t since = clock::now().time_since_epoch().count() - opened_at.load(std::memory_order_acquire);
                        if (since < std::chrono::duration_cast<time_point::duration>(std::chrono::nanoseconds(options.open_for)).count()) {
                            return false;
                        }
                        lock.lock();
                        bool moved = change_to(gen, circuit_state::open, circuit_state::half_open);   // the generation it was read in: an open that came since stays
                        lock.unlock();
                        if (moved) {
                            told(circuit_state::half_open);
                        }
                        continue;
                    }
                    case circuit_state::half_open: {
                        if (auto hook = breaker_trial_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                            hook();
                        }
                        bool moved = false;
                        while (trials_of(w) < options.half_open_calls) {
                            if (word.compare_exchange_weak(w, w + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                                return true;   // a trial of generation gen
                            }
                            if (gen_of(w) != gen) {
                                moved = true;   // another state or generation: looked at again
                                break;
                            }
                        }
                        if (moved) {
                            continue;
                        }
                        return false;
                    }
                    default:
                        return false;   // no word holds 3
                    }
                }
            }

            // A call's end: counted in its generation's window
            void record(uint64_t gen, bool failed, bool was_slow) {
                optional<circuit_state> changed;
                lock.lock();
                uint64_t w = word.load(std::memory_order_acquire);
                if (gen_of(w) == gen) {
                    if (state_of(w) == circuit_state::half_open) {
                        if (failed || was_slow) {
                            if (change_to(gen, circuit_state::half_open, circuit_state::open)) {
                                changed = circuit_state::open;
                            }
                        } else if (++trial_successes >= options.half_open_calls) {
                            if (change_to(gen, circuit_state::half_open, circuit_state::closed)) {
                                changed = circuit_state::closed;
                            }
                        }
                    } else if (state_of(w) == circuit_state::closed) {
                        uint8_t outcome = (uint8_t)(failed ? 1 : 0) | (uint8_t)(was_slow ? 2 : 0);
                        if (count == ring.size()) {
                            uint8_t old = ring[at];
                            failures -= old & 1;
                            slow -= old >> 1 & 1;
                        } else {
                            ++count;
                        }
                        ring[at] = outcome;
                        at = at + 1 == ring.size() ? 0 : at + 1;
                        failures += outcome & 1;
                        slow += outcome >> 1 & 1;
                        if (count >= options.minimum_calls
                            && ((double)failures >= options.failure_rate * (double)count
                                || (options.slow_call > duration::zero() && (double)slow >= options.slow_rate * (double)count))) {
                            if (change_to(gen, circuit_state::closed, circuit_state::open)) {
                                changed = circuit_state::open;
                            }
                        }
                    }
                }
                lock.unlock();
                if (changed) {
                    told(*changed);
                }
            }
        };
    }
}
