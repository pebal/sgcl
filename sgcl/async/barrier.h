//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/operation.h>
#include <sgcl/async/watch.h>

#include <cassert>
#include <coroutine>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A barrier of tasks and threads, std::barrier and tokio's Barrier: n
    // participants arrive and wait for each other, the last to arrive runs
    // the completion (if any) and lets them all go, and the barrier is ready
    // for the next phase at once. A handle: one word, a tracked_ptr to the
    // state, which copies share, so a task takes it by value.
    //
    // How it is made: one word holds the arrivals of the phase, the
    // participants expected in it and those expected in the next (a drop
    // lowers both), so that an arrival, the last one's reset and a drop are
    // each one compare-exchange; and a round of waits per phase (watch's: a
    // stack of 32-byte waits, closed by the last arrival in one WakeBatch;
    // a channel of signals per phase was 2.7 us a phase of 4 tasks against
    // Go's 1.0). A participant takes the phase's round before it arrives:
    // the round is replaced only by the last arrival of the phase, after
    // every participant of the phase has arrived, so no arrival takes the
    // next phase's round too early, and none of the next phase comes before
    // the close (every participant waits for it).
    namespace detail {
        struct BarrierState;   // src/async/barrier_state.h (the library's alone)
    }

    class barrier {
        using State = detail::BarrierState;

    public:
        // n participants, a phase ending when all n arrived; the completion,
        // if given, run by the last to arrive before any is let go
        SGCL_API explicit barrier(size_t n, function<void()> completion = {});

        barrier(const barrier&) noexcept = default;
        barrier(barrier&&) noexcept = default;
        barrier& operator=(const barrier&) noexcept = default;
        barrier& operator=(barrier&&) noexcept = default;

        // The same barrier: the same state
        SGCL_INLINE_HOT friend bool operator==(const barrier& a, const barrier& b) noexcept {
            return a._s == b._s;
        }

        class wait_op;

        // Arrives and waits for the phase to end: `co_await b.arrive_and_wait()`
        // in a task, `b.arrive_and_wait().wait()` on a thread; true for the
        // last to arrive, which ran the completion
        SGCL_INLINE_HOT auto arrive_and_wait() noexcept {
            return detail::make_operation([this](auto how) {
                if constexpr (detail::is_awaited<decltype(how)>) {
                    return wait_op(_s);
                } else {
                    return _block();
                }
            });
        }

        // Leaves the barrier: this phase and the later ones expect one fewer,
        // and the phase ends when the others have arrived. Never waits
        SGCL_API void arrive_and_drop();

        // The phases ended so far
        SGCL_API uint64_t phase() const noexcept;

        // The participants the current phase expects
        SGCL_API size_t expected() const noexcept;

        // The awaiter of `co_await b.arrive_and_wait()`
        class wait_op {
        public:
            SGCL_API bool await_ready();

            // The wait put on the phase's round with the task's frame in it;
            // nothing of the awaiter is touched past the push, the last
            // arrival may resume the task at once
            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                tracked_ptr<detail::WatchWaiter> me = make_tracked<detail::WatchWaiter>();
                me->frame = detail::frame_of(h);
                if (_round->push(me)) {
                    return true;
                }
                me->frame = nullptr;
                return false;   // the phase ended meanwhile
            }

            SGCL_INLINE_HOT bool await_resume() noexcept {
                return _leader;
            }

        private:
            friend class barrier;

            SGCL_INLINE_HOT explicit wait_op(const tracked_ptr<State>& s) noexcept
            : _s(s) {
            }

            tracked_ptr<State> _s;   // the state lives while the wait does
            bool _leader = false;
            tracked_ptr<detail::WatchRound> _round;   // the phase's round lives while the wait does
        };

    private:
        SGCL_API static size_t _checked(size_t n);

        SGCL_API bool _block();

        tracked_ptr<State> _s;
    };
}
