//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/operation.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/park_lock.h>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A semaphore of permits, taken one at a time or in amounts (Go's
    // x/sync/semaphore.Weighted): acquire(n) waits until n are free and takes
    // them together, release(n) gives n back.
    //
    // How it is made: a count of the free permits, one atomic word, and a
    // list of the waiters in the order they came, under a small lock held
    // for a few instructions (Go's: a mutex around a list). An acquire that
    // finds nobody waiting and enough free takes them with a compare-
    // exchange and never sees the lock. One that cannot goes on the list
    // and waits; a release adds to the count and, when somebody waits, takes
    // the lock and grants the permits from the head of the list while the
    // head's request fits: a large request at the head is not overtaken by
    // small ones behind it, so none starves. A waiter is a managed object
    // of six words: a task's frame, handed to the scheduler by the release
    // that grants it, or a signal the grant closes, which a thread parks on
    // and a select case waits on (the receive case of a channel of one
    // waiter: SemaphoreSignal). A select case granted at once, or one past
    // the max, has no waiter: its signal lies in the case. A case dropped
    // while it waits is cancelled under the lock; the list is compacted
    // when its cancelled waiters are sixteen or more and outnumber the live
    // ones, so it never holds more than twice the live ones and fifteen.
    //
    // The count of the waiters on the list is the fast path's look: an
    // acquirer counts itself in under the lock before it looks at the free
    // permits, a release adds its permits before it looks at the count
    // (both sequentially consistent): one of the two sees the other, and a
    // release is never missed.
    namespace detail {
        // The signal of a waiter, closed once, by the grant; for a select
        // case, what select.h asks of a receive case's channel
        // (_is_closed, _receivers, _try_receive, _receive_closed,
        // _something_to_receive). Its list of receivers is one slot: the
        // waiter of the one select its case belongs to, the latest of the
        // select's registrations (one cancelled to look again is dead, and
        // the next replaces it). The
        // select pushes, fences and looks at _closed; the close stores
        // _closed and then looks at the slot (both sequentially
        // consistent): one of the two sees the other. A thread waiting for
        // its permits parks on _closed itself
        struct SemaphoreSignal {
            using value_type = ChannelState<void>::Signal;
            using Waiter = ChannelState<value_type>::Waiter;
            using WaiterPtr = ChannelState<value_type>::WaiterPtr;

            struct Receivers {
                SGCL_INLINE_HOT void push(const WaiterPtr& w) noexcept {
                    waiter.store(w, std::memory_order_seq_cst);
                }

                SGCL_INLINE_HOT void died(uint32_t = 1) noexcept {   // one slot: replaced, never swept
                }

                atomic<WaiterPtr> waiter;
            };

            static constexpr bool closed_is_grant = true;   // a select never serves a dying one as closed (select.h: _try)

            SGCL_INLINE_HOT explicit SemaphoreSignal(bool closed = false) noexcept
            : _closed(closed) {
            }

            SemaphoreSignal(const SemaphoreSignal&) = delete;
            SemaphoreSignal& operator=(const SemaphoreSignal&) = delete;

            // Closed, a parked thread woken, and the select's waiter, when
            // there is one, claimed and woken as a channel's close does
            // (ChannelState::_close_claimed_case); once, by the grant
            SGCL_API void close();

            // No element ever comes: the close alone serves the case
            SGCL_INLINE_HOT optional<value_type> _try_receive() noexcept {
                return nullopt;
            }

            SGCL_INLINE_HOT bool _something_to_receive() const noexcept {
                return _closed.load(std::memory_order_acquire);
            }

            SGCL_INLINE_HOT bool _is_closed() const noexcept {
                return _closed.load(std::memory_order_acquire);
            }

            SGCL_INLINE_HOT optional<value_type> _receive_closed() noexcept {   // a channel's drain after its close: nothing here
                return nullopt;
            }

            Receivers _receivers;
            atomic<bool> _closed;
        };

        // A receive case of a signal (select.h): f once the signal is
        // closed. The signal is the caller's, inside a waiter it keeps
        // while the select runs (a pool's timed get)
        template<class F>
        class SignalCase {
        public:
            using channel_type = SemaphoreSignal;
            static constexpr bool is_send = false;

            SGCL_INLINE_HOT SignalCase(SemaphoreSignal& signal, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
            : _signal(&signal)
            , _f(std::move(f)) {
            }

            SGCL_INLINE_HOT SemaphoreSignal& ch() const noexcept {
                return *_signal;
            }

            SGCL_INLINE_HOT void run(optional<SemaphoreSignal::value_type>&&) {
                _f();
            }

            SemaphoreSignal::WaiterPtr waiter;   // the select's, while it waits (select.h)

        private:
            SemaphoreSignal* _signal;
            F _f;
        };

        struct SemaphoreWaiter {
            enum State : int { Waiting, Granted, Cancelled };

            SGCL_INLINE_HOT explicit SemaphoreWaiter(size_t n) noexcept
            : n(n) {
            }

            // The wake of a waiter granted: its task handed to the
            // scheduler, or its signal closed (a thread's, a select case's)
            SGCL_API void wake(WakeBatch& batch);

            const size_t n;
            atomic<int> state = {Waiting};
            tracked_ptr<FrameWord> frame;          // a task's, set before the waiter is on the list
            tracked_ptr<SemaphoreWaiter> next;     // on the list (under the lock), then on a grant's list of wakes
            SemaphoreSignal signal;                // a thread's or a select case's, closed by the grant
        };
    }

    class semaphore {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(semaphore) == 48);
            static_assert(alignof(semaphore) == 8);
            static_assert(offsetof(semaphore, _max) == 0);
            static_assert(offsetof(semaphore, _free) == 8);
            static_assert(offsetof(semaphore, _waiting) == 16);
            static_assert(offsetof(semaphore, _lock) == 24);
            static_assert(offsetof(semaphore, _cancelled) == 28);
            static_assert(offsetof(semaphore, _head) == 32);
            static_assert(offsetof(semaphore, _tail) == 40);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        using Waiter = detail::SemaphoreWaiter;

    public:
        // A max of zero is the permits, or one when they are zero too: a
        // semaphore made closed (semaphore(0)) is opened by a release
        SGCL_INLINE_HOT explicit semaphore(size_t permits, size_t max = 0) noexcept
        : _max(max ? max : permits ? permits : 1)
        , _free(permits < _max ? permits : _max) {
        }

        semaphore(const semaphore&) = delete;
        semaphore& operator=(const semaphore&) = delete;

        class acquire_op;

        // Takes n permits together, waiting until they are free, after the
        // waiters that came before: true; false at once when n is more than
        // the semaphore ever holds (max())
        SGCL_INLINE_HOT auto acquire(size_t n) noexcept {
            return detail::make_operation([this, n](auto how) {
                if constexpr (detail::is_awaited<decltype(how)>) {
                    return acquire_op(*this, n);
                } else {
                    return _block(n);
                }
            });
        }

        // Takes a permit, waiting for one: `co_await s.acquire()` in a task,
        // `s.acquire().wait()` on a thread; gives true
        SGCL_INLINE_HOT auto acquire() noexcept {
            return acquire(1);
        }

        // A permit, or n together, when they are free and nobody waits
        // before: true; false and nothing taken otherwise
        SGCL_INLINE_HOT bool try_acquire() noexcept {
            return try_acquire(1);
        }

        SGCL_INLINE_HOT bool try_acquire(size_t n) noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: nothing acquired, nothing read (README of core, rule 5)
                return false;
            }
            return _waiting.load(std::memory_order_relaxed) == 0 && _take(n, std::memory_order_acquire);   // the look at the waiters only keeps the order: a waiter counted a moment late is passed once
        }

        // Gives a permit back, or n: what would pass max() is dropped. The
        // waiters at the head of the list whose requests fit are served
        SGCL_INLINE_HOT void release() {
            release(1);
        }

        SGCL_INLINE_HOT void release(size_t n) {
            if (n == 0 || detail::dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            _add(n);   // sequentially consistent, as the look after it: the permits before the look at the waiters (the acquirer: itself counted before the look at the permits)
            if (_waiting.load(std::memory_order_seq_cst) != 0) {
                _grant();
            }
        }

        // A case of a select (select.h): f() with a permit taken, or n
        template<class F>
        SGCL_INLINE_HOT auto on_acquire(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return on_acquire(1, std::move(f));
        }

        template<class F>
        class acquire_case;

        template<class F>
        auto on_acquire(size_t n, F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            if (detail::dies_in_sweep(this) || n > _max) {   // a destructor the sweep runs, on a semaphore that dies with it: never served, as past the max, nothing read (README of core, rule 5)
                return acquire_case<F>(*this, n, nullptr, false, std::move(f));   // a case never served
            }
            if (try_acquire(n)) {
                return acquire_case<F>(*this, n, nullptr, true, std::move(f));    // granted at once: no waiter
            }
            tracked_ptr<Waiter> w = make_tracked<Waiter>(n);
            if (!_enqueue(w)) {
                return acquire_case<F>(*this, n, nullptr, true, std::move(f));    // taken by the enqueue itself
            }
            return acquire_case<F>(*this, n, std::move(w), false, std::move(f));
        }

        // The permits free now
        SGCL_INLINE_HOT size_t available() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return _free.load(std::memory_order_acquire);
        }

        // The most permits the semaphore holds
        SGCL_INLINE_HOT size_t max() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return _max;
        }

        // The awaiter of `co_await s.acquire(n)`
        class acquire_op {
        public:
            SGCL_INLINE_HOT bool await_ready() {
                if (_n > _s->_max) {
                    _ok = false;
                    return true;
                }
                return _s->try_acquire(_n);
            }

            // The waiter put on the list with the task's frame in it; nothing
            // of the awaiter is touched past that, a release may resume the
            // task at once. False when the enqueue took the permits itself
            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                tracked_ptr<Waiter> w = make_tracked<Waiter>(_n);
                w->frame = detail::frame_of(h);
                if (_s->_enqueue(w)) {
                    return true;
                }
                w->frame = nullptr;
                return false;
            }

            SGCL_INLINE_HOT bool await_resume() noexcept {
                return _ok;
            }

        private:
            friend class semaphore;

            SGCL_INLINE_HOT acquire_op(semaphore& s, size_t n) noexcept
            : _s(&s)
            , _n(n) {
            }

            semaphore* _s;
            size_t _n;
            bool _ok = true;
        };

        // The case of on_acquire: a receive case of a signal (select.h),
        // its waiter's or, granted at once or past the max, its own.
        // Served, the permits are the body's; not served (another case won,
        // or the select was never carried out), its waiter is cancelled,
        // or, granted meanwhile or at once, its permits are given back
        template<class F>
        class acquire_case {
        public:
            using channel_type = detail::SemaphoreSignal;
            static constexpr bool is_send = false;

            acquire_case(acquire_case&& o) noexcept(std::is_nothrow_move_constructible_v<F>)
            : waiter(std::move(o.waiter))
            , _s(o._s)
            , _w(std::move(o._w))
            , _n(o._n)
            , _signal(o._signal._closed.load(std::memory_order_relaxed))
            , _held(o._held)
            , _taken(o._taken)
            , _f(std::move(o._f)) {
                o._w = nullptr;
                o._held = false;
            }

            acquire_case& operator=(acquire_case&&) = delete;

            // Run by the sweep (the case in an abandoned frame): nothing for a
            // semaphore that dies with it; a waiter that dies with it is off
            // the list (one on it is the live semaphore's), so granted
            // (README, rule 5)
            ~acquire_case() {
                if (_taken || detail::dies_in_sweep(_s)) {
                    return;
                }
                if (_w) {
                    detail::QuietWakes quiet;
                    if (detail::dies_in_sweep(_w.get()) || ::sgcl::detail::nonnull(_w)->state.load(std::memory_order_acquire) == Waiter::Granted) {   // final: no lock needed
                        _s->release(_n);
                    } else {
                        _s->_cancel(_w);   // cancelled under the lock, reclaimed, the waiters behind it served
                    }
                } else if (_held) {
                    detail::QuietWakes quiet;
                    _s->release(_n);
                }
            }

            // What a select waits on (select.h's SelectCase: public, read by
            // the select's concept), spelled by the class's public name for it
            SGCL_INLINE_HOT channel_type& ch() const noexcept {
                return _w ? ::sgcl::detail::nonnull(_w)->signal : _signal;
            }

            // The case served, by its signal's close: the permits the body's, then f
            SGCL_INLINE_HOT void run(optional<typename channel_type::value_type>&&) {
                _taken = true;
                _f();
            }

            detail::SemaphoreSignal::WaiterPtr waiter;   // the select's, while it waits (select.h)

        private:
            friend class semaphore;

            acquire_case(semaphore& s, size_t n, tracked_ptr<Waiter> w, bool held, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
            : _s(&s)
            , _w(std::move(w))
            , _n(n)
            , _signal(held)
            , _held(held)
            , _f(std::move(f)) {
            }

            semaphore* _s;
            tracked_ptr<Waiter> _w;                     // on the list: the waiter lives while the case does
            size_t _n;
            mutable detail::SemaphoreSignal _signal;    // without a waiter: closed when granted at once, open for good past the max
            bool _held;                                 // granted at once: the permits the case's until it is served or dropped
            bool _taken = false;                        // served: the permits the body's
            F _f;
        };

    private:
        // A compare-exchange off the free permits, when n are there
        // seq_cst on the slow path, its look after its count (release: its
        // add before its look); the fast path's look orders nothing
        SGCL_INLINE_HOT bool _take(size_t n, std::memory_order look = std::memory_order_seq_cst) noexcept {
            size_t f = _free.load(look);
            while (f >= n) {
                if (_free.compare_exchange_weak(f, f - n, std::memory_order_acquire, std::memory_order_relaxed)) {
                    return true;
                }
            }
            return false;
        }

        // n added to the free permits, up to the max
        SGCL_INLINE_HOT void _add(size_t n) noexcept {
            size_t f = _free.load(std::memory_order_relaxed);
            for (;;) {
                size_t next = _max - f < n ? _max : f + n;
                if (next == f || _free.compare_exchange_weak(f, next, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                    return;
                }
            }
        }

        // The cancelled waiters at the head dropped (under the lock)
        SGCL_INLINE_HOT void _drop_cancelled() noexcept {
            while (_head && _head->state.load(std::memory_order_relaxed) == Waiter::Cancelled) {
                _pop();
                --_cancelled;
            }
        }

        SGCL_INLINE_HOT void _pop() noexcept {
            tracked_ptr<Waiter> next = _head->next;
            _head->next = nullptr;
            _head = std::move(next);
            if (!_head) {
                _tail = nullptr;
            }
            _waiting.fetch_sub(1, std::memory_order_seq_cst);
        }

        // The slow path: the waiter's n taken when nobody is on the list and
        // they are free (false: not queued), else the waiter put at the
        // list's end (true). Its frame or its channel is set before: once on
        // the list a release may grant and wake it
        SGCL_API bool _enqueue(const tracked_ptr<Waiter>& w);

        // The waiters at the head served while their requests fit, woken
        // after the lock is let go of (a wake may enqueue a task, or start
        // the workers)
        SGCL_API void _grant();

        // _grant's work with the lock held, which it lets go of; the list
        // compacted when its cancelled waiters outnumber the live ones
        SGCL_API void _serve_locked();

        // A dropped case's waiter, not granted when looked at: cancelled
        // under the lock (granted meanwhile: its permits given back), then
        // the waiters behind it served
        SGCL_API void _cancel(const tracked_ptr<Waiter>& w);

        // The cancelled waiters taken out of the whole list (under the
        // lock), the live ones kept in their order
        SGCL_API void _compact() noexcept;

        // The blocking form of acquire(n)
        SGCL_API bool _block(size_t n);

        const size_t _max;
        atomic<size_t> _free;
        atomic<size_t> _waiting = {0};   // the waiters on the list, the cancelled ones not dropped yet included
        sgcl::detail::ParkLock _lock;
        uint32_t _cancelled = 0;         // under the lock: the cancelled waiters on the list (in the lock's padding)
        tracked_ptr<Waiter> _head;       // the list, under the lock
        tracked_ptr<Waiter> _tail;
    };
}
