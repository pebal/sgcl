//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/debounce.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/debounce.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/async/debounce_state.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        task<bool> pace_sleep(const tracked_ptr<PaceState>& s, int64_t until) {
            time_point at{time_point::duration(until)};
            if (!s->stop.stop_possible()) {
                co_await sleep_until(at);
                co_return true;
            }
            size_t won = co_await select(timeout(at - clock::now(), [] {}), s->stop.on_stop([] {}));
            co_return won == 0 && !s->stop.stop_requested();
        }

        task<> debounce_timer(tracked_ptr<PaceState> s) {
            for (;;) {
                int64_t d = s->deadline.load(std::memory_order_acquire);
                bool slept;
                try {
                    slept = co_await pace_sleep(s, d);
                } catch (...) {
                    s->running.store(false, std::memory_order_seq_cst);
                    throw;
                }
                if (!slept) {
                    s->running.store(false, std::memory_order_release);
                    co_return;
                }
                if (s->deadline.load(std::memory_order_acquire) != d) {
                    continue;   // a call moved it
                }
                uint64_t seen = s->calls.load(std::memory_order_seq_cst);
                if (s->deadline.load(std::memory_order_seq_cst) != d) {
                    continue;   // a call counted in seen moved it first (its store before its count)
                }
                if (s->fired.load(std::memory_order_relaxed) != seen) {
                    s->fired.store(seen, std::memory_order_relaxed);
                    try {
                        co_await s->f();
                    } catch (...) {
                        pace_unhandled(std::current_exception());
                    }
                }
                s->running.store(false, std::memory_order_seq_cst);
                if (s->calls.load(std::memory_order_seq_cst) == seen || s->running.exchange(true, std::memory_order_seq_cst)) {
                    co_return;   // nothing since, or a call started a timer of its own
                }
            }
        }

        bool pace_pending(const PaceState& s) noexcept {
            return !s.stop.stop_requested() && s.fired.load(std::memory_order_acquire) != s.calls.load(std::memory_order_acquire);
        }

        void pace_cancel(PaceState& s) noexcept {
            s.fired.store(s.calls.load(std::memory_order_acquire), std::memory_order_release);
        }

        task<> pace_run(tracked_ptr<PaceState> s) {
            co_await s->f();
        }

        task<> throttle_timer(tracked_ptr<PaceState> s) {
            for (;;) {
                int64_t free_at = s->next_free.load(std::memory_order_acquire);
                bool slept;
                try {
                    slept = co_await pace_sleep(s, free_at);
                } catch (...) {
                    s->running.store(false, std::memory_order_seq_cst);
                    throw;
                }
                if (!slept) {
                    s->running.store(false, std::memory_order_release);
                    co_return;
                }
                uint64_t seen = s->calls.load(std::memory_order_seq_cst);
                if (s->fired.load(std::memory_order_seq_cst) != seen) {
                    int64_t e = free_at;
                    if (s->next_free.compare_exchange_strong(e, pace_now() + pace_ticks(s->period), std::memory_order_acq_rel)) {
                        s->fired.store(seen, std::memory_order_seq_cst);
                        try {
                            co_await s->f();
                        } catch (...) {
                            pace_unhandled(std::current_exception());
                        }
                    }
                    continue;   // the next period: a call may come in it
                }
                s->running.store(false, std::memory_order_seq_cst);
                if (s->fired.load(std::memory_order_seq_cst) == s->calls.load(std::memory_order_seq_cst) || s->running.exchange(true, std::memory_order_seq_cst)) {
                    co_return;
                }
            }
        }
    }

    void debounce::operator()() const {
        State& s = *_s;
        if (s.stop.stop_requested()) {
            return;
        }
        s.deadline.store(detail::pace_now() + detail::pace_ticks(s.period), std::memory_order_release);
        s.calls.fetch_add(1, std::memory_order_seq_cst);
        if (!s.running.load(std::memory_order_seq_cst) && !s.running.exchange(true, std::memory_order_seq_cst)) {
            go(detail::debounce_timer(_s));
        }
    }

    auto debounce::_make(duration wait, function<task<>()> f, const stop_token& stop) -> tracked_ptr<State> {
        return make_tracked<State>(wait, std::move(f), stop);
    }

    void throttle::operator()() const {
        State& s = *_s;
        if (s.stop.stop_requested()) {
            return;
        }
        uint64_t c = s.calls.fetch_add(1, std::memory_order_seq_cst) + 1;
        int64_t now = detail::pace_now();
        int64_t free_at = s.next_free.load(std::memory_order_acquire);
        if (now >= free_at && s.next_free.compare_exchange_strong(free_at, now + detail::pace_ticks(s.period), std::memory_order_acq_rel)) {
            uint64_t f = s.fired.load(std::memory_order_relaxed);
            while (f < c && !s.fired.compare_exchange_weak(f, c, std::memory_order_seq_cst)) {
            }
            go(detail::pace_run(_s));
            return;
        }
        if (!s.running.load(std::memory_order_seq_cst) && !s.running.exchange(true, std::memory_order_seq_cst)) {
            go(detail::throttle_timer(_s));
        }
    }

    auto throttle::_make(duration period, function<task<>()> f, const stop_token& stop) -> tracked_ptr<State> {
        return make_tracked<State>(period, std::move(f), stop);
    }
}
