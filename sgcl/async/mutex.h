//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/family.h>
#include <sgcl/async/operation.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>

#include <cassert>
#include <coroutine>
#include <cstddef>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // The synchronization of tasks, and of threads with them: this mutex,
    // a semaphore, an event, a wait group and a once (their own headers),
    // each with the three forms of a wait a channel has: blocking
    // (`lock()`, for a thread), awaitable (`co_await m.scoped_lock()`, for
    // a task, which holds no thread while it waits), and as a case of a
    // select (`m.on_lock(f)`), because each is a channel of signals under
    // the name of what it does: a mutex is a channel holding one signal
    // (Go's idiom), a semaphore one holding n, an event and a wait group
    // a channel closed when the moment comes. A std::mutex on a worker
    // would park the worker and every task on it; these park nothing.
    // After them a shared_mutex (readers and a writer over a word, the
    // channels for its waits) and a condition_variable over this mutex,
    // each blocking and awaitable.
    //
    class mutex;

    namespace detail {
        // The state of a mutex: a channel holding one signal. lock() is a
        // receive, unlock() a send
        struct MutexState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(MutexState) == 728);
                static_assert(alignof(MutexState) == 8);
                static_assert(offsetof(MutexState, ch) == 0);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            // noexcept: a channel just made has nobody to wake, and a ring
            // of one is never too large
            SGCL_INLINE_HOT MutexState() noexcept
            : ch(1) {
                // rules-lint: ok E7: a try_send on a channel just made, with nobody to wake: no start of the workers
                ch.try_send();
            }

            // made linked (ChannelState::link): mutex() links the channel
            // and puts the one permit in, before the state is given to
            // anyone (a MutexState that is a field of another object, a
            // shared_mutex's, is made as above)
            SGCL_INLINE_HOT explicit MutexState(ChannelLinked) noexcept
            : ch(ChannelLinked{}, 1) {
            }

            MutexState(const MutexState&) = delete;
            MutexState& operator=(const MutexState&) = delete;

            // noexcept: a receive of signals throws nothing (the senders
            // it releases are woken quietly: ChannelState::_release), and
            // this channel never has a waiting sender anyway: unlock is a
            // try_send, which never waits
            SGCL_INLINE_HOT void lock() noexcept {
                (void)ch.receive().wait();
            }

            SGCL_INLINE_HOT bool try_lock() noexcept {
                return ch.try_receive();
            }

            SGCL_INLINE_HOT void unlock() {
                ch.try_send();
            }

            // unlock() past the test of a sweep's destructor, which the
            // caller made (mutex::guard)
            SGCL_INLINE_HOT void unlock_tested() {
                ch.try_send_tested();
            }

            ChannelState<void> ch;
        };
    }

    // A mutex: one holder at a time; lock() is a receive, unlock() a send.
    // A handle: one word, a tracked_ptr to the state, which copies share —
    // passed by value into a task, a member of a managed object, a local;
    // in a global or a std container, a box<async::mutex>. Made unlocked
    // by its constructor; there is no empty mutex.
    class mutex {
    public:
        using families = sgcl::families<family::lockable>;

        SGCL_INLINE_HOT mutex() noexcept
        : _s(make_tracked<detail::MutexState>(detail::ChannelLinked{})) {
            ::sgcl::detail::nonnull(_s)->ch.link();   // before the state is given to anyone
            // rules-lint: ok E7: a try_send on a channel just made, with nobody to wake: no start of the workers
            ::sgcl::detail::nonnull(_s)->ch.try_send();   // unlocked
        }

        mutex(const mutex&) noexcept = default;
        mutex(mutex&&) noexcept = default;
        mutex& operator=(const mutex&) noexcept = default;
        mutex& operator=(mutex&&) noexcept = default;

        // The standard's Lockable, blocking (std::lock_guard, std::unique_lock);
        // a task takes the mutex with `co_await m.scoped_lock()`, and a build
        // with assertions says so at a lock() on a worker, free or not
        SGCL_INLINE_HOT void lock() const noexcept {
            assert(!detail::on_worker() && "lock() blocks the worker: co_await m.scoped_lock() from a task");
            ::sgcl::detail::nonnull(_s)->lock();
        }

        SGCL_INLINE_HOT bool try_lock() const noexcept {
            return ::sgcl::detail::nonnull(_s)->try_lock();
        }

        SGCL_INLINE_HOT void unlock() const {
            ::sgcl::detail::nonnull(_s)->unlock();
        }

        // A case of a select: f() with the mutex locked
        template<class F>
        SGCL_INLINE_HOT auto on_lock(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return ::sgcl::detail::nonnull(_s)->ch.on_receive(std::move(f));
        }

        // The same mutex: the same state
        SGCL_INLINE_HOT friend bool operator==(const mutex& a, const mutex& b) noexcept {
            return a._s == b._s;
        }

        // The lock held for a scope: `auto guard = co_await m.scoped_lock();`
        // (std::lock_guard<sgcl::async::mutex> does the same for a thread).
        // It holds the mutex's state by a tracked word, as a handle does, so
        // the state lives while the guard does whatever happens to the
        // handles: a raw word kept nothing, and a guard taken after a cycle's
        // stack scan, its mutex's last handle replaced before the marking
        // reached it, unlocked freed memory at its end (DESIGN 676). The word
        // costs its barrier and the thread's registration test, a
        // thread-local read: on a thread 0.3 ns a lock in a loop, which
        // takes the read's address out of it, about 1 ns in a function that
        // locks once (DESIGN 688). A tracked word lives where a tracked_ptr
        // may: a stack, a task's frame, a managed object; elsewhere in a box.
        // Empty once moved from or released
        class guard {
        public:
            using families = sgcl::families<family::lock_guard>;

            SGCL_INLINE_HOT explicit guard(const mutex& m) noexcept
            : _m(m._s) {
            }

            SGCL_INLINE_HOT guard(guard&& o) noexcept
            : _m(std::exchange(o._m, nullptr)) {   // a move of a tracked word is a copy: the source emptied
            }

            guard(const guard&) = delete;
            guard& operator=(const guard&) = delete;

            // noexcept, as a destructor is. The unlock's one throw is the
            // std::system_error of a start of the workers its wake of the
            // next holder needed and could not make (the workers stopped);
            // the woken task is queued before the start, and runs at the
            // next one, so the error is let go of here. Run by the sweep (a
            // guard in an abandoned frame or in garbage) it unlocks a mutex
            // others still hold, and leaves alone one that dies with it,
            // read through get() (README, rule 5)
            SGCL_INLINE_HOT ~guard() {
                detail::MutexState* m = _m.get();
                if (m && !detail::dies_in_sweep(m)) {
                    try {
                        m->unlock_tested();
                    } catch (const std::system_error&) {
                    }
                }
            }

            // The mutex held: what a condition_variable lets go of and
            // takes back around its wait; nothing for an empty guard (moved
            // from or released), since there is no mutex without a state
            SGCL_INLINE_HOT optional<mutex> owner() const noexcept {
                if (!_m) {
                    return nullopt;
                }
                return mutex(_m);
            }

            // The mutex let go of by the guard, still locked: the caller
            // unlocks it (std::unique_lock::release); nothing for an empty
            // guard
            [[nodiscard]] SGCL_INLINE_HOT optional<mutex> release() noexcept {
                if (!_m) {
                    return nullopt;
                }
                return mutex(std::exchange(_m, nullptr));
            }

        private:
            friend class mutex;

            // From the state an operation holds (the mutex's own word, alive
            // for the operation's expression: scoped_lock_op)
            SGCL_INLINE_HOT explicit guard(detail::MutexState* s) noexcept
            : _m(s) {
            }

            tracked_ptr<detail::MutexState> _m;
        };

        // The awaiter of scoped_lock(): the state by its address, as a
        // channel's awaiters hold theirs, in the awaiting frame. What keeps
        // the state for the raw word (RULES 3.5): the handle the operation
        // was made from, up to the wait; while the frame waits, the holder
        // of the lock, whose guard or handle is a tracked word until its
        // unlock has handed the lock to this frame; from await_resume on,
        // the guard it makes. The thread's form (scoped_lock) is the same
        // with the operation's closure on the thread's stack
        class scoped_lock_op {
        public:
            SGCL_INLINE_HOT bool await_ready() noexcept {   // a receive of a signal throws nothing (MutexState::lock)
                return _op.await_ready();
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) noexcept(noexcept(_op.await_suspend(h))) {
                return _op.await_suspend(h);
            }

            SGCL_INLINE_HOT guard await_resume() noexcept {
                _op.await_resume();
                return guard(_m);
            }

        private:
            friend class mutex;

            SGCL_INLINE_HOT explicit scoped_lock_op(detail::MutexState* m) noexcept
            : _m(m)
            , _op(m->ch.receive()) {
            }

            detail::MutexState* _m;
            decltype(std::declval<detail::ChannelState<void>&>().receive()) _op;
        };

    private:
        // What scoped_lock() carries out: a function object, not a lambda,
        // so that its calls are inlined (SGCL_INLINE_HOT) into a large
        // caller too. A lambda left out of line there made the guard's
        // tracked word in its body, and the registration test of that
        // construction (tracked_ptr.h: a thread-local, a call into the
        // dynamic loader on Darwin) ran on every lock; inlined, the test's
        // address is hoisted out of the caller's loop (DESIGN 688)
        struct ScopedLock {
            SGCL_INLINE_HOT scoped_lock_op operator()(detail::Awaited) const noexcept {
                return scoped_lock_op(s);
            }

            SGCL_INLINE_HOT guard operator()(detail::Blocking) const noexcept {
                s->lock();
                return guard(s);
            }

            // The state by its address (RULES 3.5): the handle the
            // operation is made from keeps it for the operation's
            // expression, then the guard's word (scoped_lock_op)
            detail::MutexState* s;
        };

    public:
        // The lock held for a scope: `auto g = co_await m.scoped_lock();` in
        // a task, `auto g = m.scoped_lock().wait();` on a thread
        SGCL_INLINE_HOT auto scoped_lock() const noexcept {
            return detail::make_operation(ScopedLock{_s.get()});
        }

    private:
        friend class condition_variable;
        friend class shared_mutex;

        SGCL_INLINE_HOT explicit mutex(const tracked_ptr<detail::MutexState>& s) noexcept
        : _s(s) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT mutex(sgcl::detail::FromWord, const tracked_ptr<detail::MutexState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MutexState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MutexState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::MutexState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::mutex) == 8);
    static_assert(alignof(sgcl::async::mutex) == 8);
}
#endif
// ABI layout end
