//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/family.h>
#include <sgcl/async/mixin/pacer.h>
#include <sgcl/async/stop_token.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A call put off until the calls stop coming (debounce) and a call
    // thinned to one per period (throttle), lodash's and RxJS's, on the
    // module's clock: the search box that asks once the typing pauses, the
    // state saved after the last of a burst of changes, the reload after a
    // series of events from a source other than io::watch (whose coalesce
    // does it for files). f runs in a task on the scheduler (a function, or a
    // coroutine function whose task is awaited); what it throws goes to
    // on_unhandled, as a task nobody waits for. A stop of the token given
    // drops what is pending and ends the timer; calls after it do nothing.
    //
    // How it is made: the state, one managed object, holds the deadline of
    // the call pending and whether a timer task runs; a call moves the
    // deadline and starts the timer task only when none runs, so a burst of
    // a million calls is a million stores and one task. The timer task
    // sleeps until the deadline, sleeps again when a call moved it meanwhile,
    // and runs f when it did not; a call that comes while f runs is a call
    // of the next round.
    namespace detail {
        template<class F>
        task<> pace_call(F& f) {
            if constexpr (TaskFactory<F>) {
                co_await f();
            } else {
                f();
                co_return;
            }
        }

        SGCL_INLINE_HOT int64_t pace_now() noexcept {
            return clock::now().time_since_epoch().count();
        }

        SGCL_INLINE_HOT int64_t pace_ticks(duration d) noexcept {
            return std::chrono::duration_cast<time_point::duration>(std::chrono::nanoseconds(d)).count();
        }

        // Sleeps until the tick, or the stop: false when stopped
        SGCL_API task<bool> pace_sleep(const tracked_ptr<PaceState>& s, int64_t until);

        // What f throws in a timer task: to on_unhandled's handler, as a
        // task nobody waits for would send it, and the timer goes on, its
        // state as after a run that returned (a timer that ended on the
        // throw left `running` set, and no call started a timer again:
        // the debounce silent for good under a handler that only logs)
        inline void pace_unhandled(std::exception_ptr e) noexcept {
            unhandled_handler.load(std::memory_order_acquire)(std::move(e));
        }

        // The debounce's timer: f once the deadline holds still. A throw
        // of its sleep (a timer that could not be armed: the timers'
        // thread did not start) ends the task with the mark of running
        // taken back, so that the next call starts a timer again; the
        // throw goes to on_unhandled's handler, as a task's nobody waits
        // for (the throttle's timer the same)
        SGCL_API task<> debounce_timer(tracked_ptr<PaceState> s);

        // A run of f, for a throttle's leading call
        SGCL_API task<> pace_run(tracked_ptr<PaceState> s);

        // The throttle's timer: the trailing call at the end of the period,
        // unless a leading call took the period first
        SGCL_API task<> throttle_timer(tracked_ptr<PaceState> s);
    }

    namespace detail {
        template<class F>
        function<task<>()> pace_function(F f) {
            return function<task<>()>([f = std::move(f)]() mutable { return pace_call(f); });
        }
    }

    class debounce
    : public mixin::pacer<debounce> {
        using State = detail::PaceState;

    public:
        using families = sgcl::families<family::pacer>;

        // f, `wait` after the last of a series of calls; a stop of the token
        // drops a call pending and ends the debounce
        template<class F>
        debounce(duration wait, F f, const stop_token& stop = stop_token())
        : _s(_make(wait, detail::pace_function(std::move(f)), stop)) {
        }

        debounce(const debounce&) noexcept = default;
        debounce(debounce&&) noexcept = default;
        debounce& operator=(const debounce&) noexcept = default;
        debounce& operator=(debounce&&) noexcept = default;

        SGCL_INLINE_HOT friend bool operator==(const debounce& a, const debounce& b) noexcept {
            return a._s == b._s;
        }

        // A call: f runs `wait` from now, unless another call comes first
        SGCL_API void operator()() const;

        // pending() and cancel(): the provider's (mixin::pacer)

    private:
        friend class mixin::pacer<debounce>;

        // The state, for the provider's pending and cancel
        SGCL_INLINE_HOT const tracked_ptr<State>& _pace_state() const noexcept {
            return _s;
        }

        // The state, made by the library (DESIGN 571 point 2: hidden)
        SGCL_API static tracked_ptr<State> _make(duration wait, function<task<>()> f, const stop_token& stop);

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT debounce(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<State> _s;
    };

    // f at most once a period: a call when the period is free runs f at once
    // (leading, in a task) and starts a period; the calls inside it are
    // folded into one at its end (trailing), lodash's defaults. A run of f
    // may overlap the next one when f takes longer than the period
    class throttle
    : public mixin::pacer<throttle> {
        using State = detail::PaceState;

    public:
        using families = sgcl::families<family::pacer>;

        template<class F>
        throttle(duration period, F f, const stop_token& stop = stop_token())
        : _s(_make(period, detail::pace_function(std::move(f)), stop)) {
        }

        throttle(const throttle&) noexcept = default;
        throttle(throttle&&) noexcept = default;
        throttle& operator=(const throttle&) noexcept = default;
        throttle& operator=(throttle&&) noexcept = default;

        SGCL_INLINE_HOT friend bool operator==(const throttle& a, const throttle& b) noexcept {
            return a._s == b._s;
        }

        // A call: f now when the period is free, else once at its end
        SGCL_API void operator()() const;

        // pending() and cancel(): the provider's (mixin::pacer)

    private:
        friend class mixin::pacer<throttle>;

        // The state, for the provider's pending and cancel
        SGCL_INLINE_HOT const tracked_ptr<State>& _pace_state() const noexcept {
            return _s;
        }

        // The state, made by the library (DESIGN 571 point 2: hidden)
        SGCL_API static tracked_ptr<State> _make(duration period, function<task<>()> f, const stop_token& stop);

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT throttle(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<State> _s;
    };
}
