//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/async/operation.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/family.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // A wait group: add(n) counts the work, done() counts it off, wait()
        // waits for the count to reach zero; a group whose count came back
        // from zero (add after the work was done) is waited for again, as
        // Go's is. Under it a channel per round, closed when the count
        // reaches zero and replaced by the add that starts the next round;
        // the old ones are the collector's.
        class WaitGroupState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(WaitGroupState) == 16);
                static_assert(alignof(WaitGroupState) == 8);
                static_assert(offsetof(WaitGroupState, _count) == 0);
                static_assert(offsetof(WaitGroupState, _round) == 8);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
        public:
            // At zero the round is over: its channel closed from the start,
            // so that on_done serves a group that never counted up (the
            // first add opens a new round, as every later one does)
            SGCL_INLINE_HOT WaitGroupState() noexcept   // the close of a channel just made wakes nobody
            : _round(detail::make_linked_state<void>()) {
                _round.load(std::memory_order_relaxed)->close();   // rules-lint: ok a channel just made: its close wakes nobody, so nothing is rethrown
                (void)detail::closed_signal();   // made outside a sweep: on_done's answer on a dying group
            }

            WaitGroupState(const WaitGroupState&) = delete;
            WaitGroupState& operator=(const WaitGroupState&) = delete;

            void add(long n = 1) {
                if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a group that dies with it: nothing read
                    return;
                }
                if (n < 0) {   // taken off, as done() takes one off: the round closed when the count reaches zero (Go's Add(-1) releases the waiters)
                    tracked_ptr<detail::ChannelState<void>> round = _round.load(std::memory_order_acquire);
                    if (_count.fetch_add(n, std::memory_order_acq_rel) + n == 0) {
                        round->close();
                    }
                    return;
                }
                if (_count.fetch_add(n, std::memory_order_acq_rel) == 0 && n > 0) {
                    tracked_ptr<detail::ChannelState<void>> round = _round.load(std::memory_order_acquire);
                    if (round->closed()) {   // a new round: the channel of the last one stays closed for its waiters
                        _round.compare_exchange_strong(round, detail::make_linked_state<void>());
                    }
                }
            }

            // The round is read before the count is taken off: once the count
            // is zero wait() may have returned and the group may be gone, so
            // the last done() touches nothing of it after its decrement
            SGCL_INLINE_HOT void done() {
                if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a group that dies with it: nothing read
                    return;
                }
                tracked_ptr<detail::ChannelState<void>> round = _round.load(std::memory_order_acquire);
                if (_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    round->close();
                }
            }

            SGCL_INLINE_HOT long count() const noexcept {
                if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                    return 0;
                }
                return _count.load(std::memory_order_acquire);
            }

            // A case of a select: f() when the count is zero (the channel of
            // the current round, closed at zero). On a group that dies in the
            // sweep in progress (a destructor the sweep runs) the case is made
            // over the library's channel closed for good, the group's round
            // not read: served at once, the group done (README of core,
            // rule 5)
            template<class F>
            SGCL_INLINE_HOT auto on_done(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
                detail::ChannelState<void>* round = detail::dies_in_sweep(this) ? &detail::closed_signal() : _round.load(std::memory_order_acquire).get();
                return round->on_receive(std::move(f));
            }

            // Waits for zero: `g.wait()` on a thread, `co_await g` in a task,
            // as a task is waited for
            // noexcept: a receive of signals throws nothing, and nobody
            // sends on a round's channel, the count reaching zero closes it
            // (mutex.h: MutexState::lock)
            SGCL_INLINE_HOT void wait() noexcept {
                assert(!detail::on_worker() && "wait() blocks the worker: co_await the group from a task");
                _wait();
            }

            SGCL_INLINE_HOT auto operator co_await() noexcept {
                return detail::either([this] { return _co_wait(); }, [this] { _wait(); });
            }

        private:
            SGCL_API void _wait() noexcept;

            std::atomic<long> _count = {0};
            atomic<tracked_ptr<detail::ChannelState<void>>> _round;

            // the two halves of the operations above: a thread's and a task's
            SGCL_API task<> _co_wait();
        };
    }

    // A handle: one word, a tracked_ptr to the state (detail::WaitGroupState),
    // which copies share — passed by value into the tasks that count off,
    // a member of a managed object, a local; in a global or a std
    // container, a box<async::wait_group>. Made at zero by its
    // constructor; there is no empty group.
    class wait_group {
    public:
        using families = sgcl::families<family::completion>;

        SGCL_INLINE_HOT wait_group() noexcept
        : _s(make_tracked<detail::WaitGroupState>()) {
        }

        wait_group(const wait_group&) noexcept = default;
        wait_group(wait_group&&) noexcept = default;
        wait_group& operator=(const wait_group&) noexcept = default;
        wait_group& operator=(wait_group&&) noexcept = default;

        SGCL_INLINE_HOT void add(long n = 1) const {
            ::sgcl::detail::nonnull(_s)->add(n);
        }

        SGCL_INLINE_HOT void done() const {
            ::sgcl::detail::nonnull(_s)->done();
        }

        SGCL_INLINE_HOT long count() const noexcept {
            return ::sgcl::detail::nonnull(_s)->count();
        }

        // A case of a select: f() when the count is zero
        template<class F>
        SGCL_INLINE_HOT auto on_done(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return ::sgcl::detail::nonnull(_s)->on_done(std::move(f));
        }

        // Waits for zero: `g.wait()` on a thread, `co_await g` in a task,
        // as a task is waited for
        SGCL_INLINE_HOT void wait() const noexcept {
            ::sgcl::detail::nonnull(_s)->wait();
        }

        auto operator co_await() const noexcept {
            return ::sgcl::detail::nonnull(_s)->operator co_await();
        }

        // The same group: the same state
        SGCL_INLINE_HOT friend bool operator==(const wait_group& a, const wait_group& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT wait_group(sgcl::detail::FromWord, const tracked_ptr<detail::WaitGroupState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::WaitGroupState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::WaitGroupState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::WaitGroupState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::wait_group) == 8);
    static_assert(alignof(sgcl::async::wait_group) == 8);
}
#endif
// ABI layout end
