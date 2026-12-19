//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/async/rate_limiter.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/rate_limiter.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <thread>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        struct RateState {
            atomic<tracked_ptr<RateEpoch>> epoch;
            std::atomic<bool> changing{false};   // one change of epoch at a time

            SGCL_INLINE_HOT tracked_ptr<RateEpoch> current() const noexcept {
                return epoch.load(std::memory_order_acquire);
            }

            // The tokens of a reservation in epoch e: taken when they come
            // within max_wait ticks of now, else nothing changed
            static RateTry take(RateEpoch& e, size_t n, int64_t now_t, int64_t max_wait, int64_t& end, int64_t& need) noexcept {
                switch (e.mode) {
                    case RateMode::unlimited:
                        end = now_t;
                        need = 0;
                        return RateTry::taken;
                    case RateMode::zero: {
                        if (n > (size_t)std::numeric_limits<int64_t>::max()) {
                            return RateTry::refused;
                        }
                        int64_t w = e.word.load(std::memory_order_relaxed);
                        for (;;) {
                            if (w == RateFrozen) {
                                return RateTry::renew;
                            }
                            if (w < (int64_t)n) {
                                return RateTry::refused;
                            }
                            if (e.word.compare_exchange_weak(w, w - (int64_t)n, std::memory_order_relaxed)) {
                                end = now_t;
                                need = 0;
                                return RateTry::taken;
                            }
                        }
                    }
                    case RateMode::finite:
                        break;
                }
                int64_t k = e.need(n);
                if (k < 0) {
                    return RateTry::burst;
                }
                int64_t w = e.word.load(std::memory_order_relaxed);
                Backoff<> backoff;   // after a lost exchange, as at every contended word of the module: 8 threads on one bucket 405 ns a call without it, 25 with it
                for (;;) {
                    if (w == RateFrozen) {
                        return RateTry::renew;
                    }
                    int64_t nw = (w > now_t ? w : now_t) + k;
                    if (nw - now_t - e.capacity > max_wait || nw > RateFar) {
                        return RateTry::refused;
                    }
                    if (e.word.compare_exchange_weak(w, nw, std::memory_order_relaxed)) {
                        end = nw;
                        need = k;
                        return RateTry::taken;
                    }
                    backoff();
                }
            }

            // allow()'s first attempt in epoch e: take() with max_wait 0
            // and one compare-exchange, no backoff. RateTry::renew when the
            // caller has to go the long way (allow_slow in rate_limiter.cpp):
            // the epoch frozen or the exchange lost (`lost` set), so that
            // allow() itself keeps a small frame with nothing of the renew
            // or of the backoff in it (regress-modules 1)
            SGCL_INLINE_HOT static RateTry take_once(RateEpoch& e, size_t n, int64_t now_t, bool& lost) noexcept {
                if (e.mode != RateMode::finite) [[unlikely]] {
                    int64_t end, need;
                    return take(e, n, now_t, 0, end, need);
                }
                int64_t k = e.need(n);
                if (k < 0) {
                    return RateTry::burst;
                }
                int64_t w = e.word.load(std::memory_order_relaxed);
                if (w == RateFrozen) [[unlikely]] {
                    return RateTry::renew;
                }
                int64_t nw = (w > now_t ? w : now_t) + k;
                if (nw - now_t - e.capacity > 0 || nw > RateFar) {
                    return RateTry::refused;
                }
                if (e.word.compare_exchange_weak(w, nw, std::memory_order_relaxed)) [[likely]] {
                    return RateTry::taken;
                }
                lost = true;
                return RateTry::renew;
            }

            // A new epoch in place of e: the constants changed (the
            // limit, the burst) or the same ones from a new base. The word
            // of e frozen with a compare-exchange, the tokens it held at
            // now carried over, the new epoch published. One change at a
            // time; another caller's change of the same epoch done first
            // makes this one a change of the epoch it published
            template<class F>
            void change(F constants) {
                while (changing.exchange(true, std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                tracked_ptr<RateEpoch> e = current();
                time_point now = clock::now();
                int64_t w = e->word.load(std::memory_order_relaxed);
                while (!e->word.compare_exchange_weak(w, RateFrozen, std::memory_order_relaxed)) {
                }
                int64_t ns = RateEpoch::ns_of(now) - e->base;
                int64_t now_t = ns <= 0 ? 0 : ns > e->horizon ? RateNowMax : ns << e->up;
                double tokens = e->tokens(w, now_t);
                double limit = e->limit;
                size_t burst = e->burst;
                constants(limit, burst);
                if (tokens > (double)burst) {   // the new burst caps them, a count of zero mode's too
                    tokens = (double)burst;
                }
                epoch.store(RateEpoch::make(limit, burst, now, tokens), std::memory_order_release);
                changing.store(false, std::memory_order_release);
            }

            // An epoch met frozen or past its horizon: renewed by this
            // caller unless another one is at it, then the new one read
            void renew(const tracked_ptr<RateEpoch>& e) {
                if (e->word.load(std::memory_order_relaxed) == RateFrozen) {
                    while (current() == e) {   // its change is a few instructions from the publication
                        std::this_thread::yield();
                    }
                    return;
                }
                change([](double&, size_t&) {});
            }

            // The reservation of n at now, renewing the epoch as needed
            RateTry reserve(size_t n, time_point now, duration max_wait, RateTaken& r) {
                for (;;) {
                    tracked_ptr<RateEpoch> e = current();
                    int64_t now_t = e->ticks(now);
                    RateTry t = RateTry::renew;
                    if (now_t >= 0) {
                        int64_t wait_ns = max_wait.nanoseconds();
                        int64_t wait_t = wait_ns <= 0 ? 0 : wait_ns >= (RateFar >> e->up) ? RateFar : wait_ns << e->up;
                        t = take(*e, n, now_t, wait_t, r.end, r.need);
                    }
                    if (t == RateTry::renew) {
                        renew(e);
                        continue;
                    }
                    if (t == RateTry::taken) {
                        r.ok = true;
                        r.act = e->mode == RateMode::finite && r.end - e->capacity > now_t ? e->at(r.end - e->capacity) : now;
                        r.epoch = std::move(e);
                    }
                    return t;
                }
            }

            // The tokens of a reservation given back, by Go's rule: the
            // ones a later reservation has not counted on, and only before
            // the reservation's time; nothing once its epoch is replaced
            static void cancel(RateTaken& r) noexcept {
                if (!r.ok || r.need == 0 || !r.epoch || r.epoch->mode != RateMode::finite) {
                    r.ok = false;
                    return;
                }
                r.ok = false;
                if (clock::now() >= r.act) {
                    return;
                }
                RateEpoch& e = *r.epoch;
                int64_t w = e.word.load(std::memory_order_relaxed);
                for (;;) {
                    if (w == RateFrozen) {
                        return;
                    }
                    int64_t later = w - r.end;
                    int64_t restore = r.need - (later > 0 ? later : 0);
                    if (restore <= 0) {
                        return;
                    }
                    if (e.word.compare_exchange_weak(w, w - restore, std::memory_order_relaxed)) {
                        return;
                    }
                }
            }
        };
    }
}
