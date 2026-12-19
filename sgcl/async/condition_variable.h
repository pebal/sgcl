//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/operation.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/concurrent/queue.h>

#include <atomic>
#include <cassert>
#include <cstdint>
#include <type_traits>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A condition variable: Go's sync.Cond, std::condition_variable_any,
    // over the module's mutex, for tasks and threads alike. A wait lets
    // go of the mutex, waits for a notify and takes the mutex back; a
    // task waiting holds no thread (the mutex is the module's, so the
    // taking back is a co_await too). Under it a queue of waiters, each
    // a word of state and a task's frame (detail::ConditionWaiter, two
    // words): notify_one takes the first and notifies it, notify_all every
    // one; a waiter is registered before the mutex is let go of, so that a
    // notify made under the mutex after the wait began reaches it, and a
    // notify that comes before the waiter waits is kept in its state: no
    // wakeup is lost between the unlock and the wait. The one that is
    // lost is the one a condition variable loses by contract: a notify
    // before the wait began finds no waiter, so the waiter must check the
    // condition under the mutex before it waits (`wait(guard, predicate)`
    // does), as Go's and the standard's must.
    namespace detail {
        // What a thread's wait asks of its lock: lock() and unlock(), the
        // two calls it makes (the standard's BasicLockable, as
        // std::condition_variable_any asks)
        template<class L>
        concept BasicLockable = requires(std::remove_reference_t<L>& l) {
            l.lock();
            l.unlock();
        };

        // A wait on a condition_variable (fix-async-m M5: it was a channel
        // of one signal, a channel's whole state, 720 bytes a wait). The
        // notify sets Notified with an exchange and wakes what it finds: a
        // task suspended (its frame set before its compare-exchange to
        // Suspended) handed to the scheduler, a thread parked on the word
        // woken; Waiting found, the waiter sees Notified itself and does
        // not wait
        struct ConditionWaiter {
            enum State : uint32_t { Waiting, Suspended, Parked, Notified };

            SGCL_INLINE_HOT void notify() {
                uint32_t was = state.exchange(Notified, std::memory_order_acq_rel);
                if (was == Suspended) {
                    _resume();
                } else if (was == Parked) {
                    state.notify_one();
                }
            }

            // notify_all's: the tasks gathered into one batch
            SGCL_API void notify(WakeBatch& batch);

            // A thread's wait: parked on the word until notified
            SGCL_API void wait();

            // The task's frame to the scheduler
            SGCL_API void _resume();

            std::atomic<uint32_t> state = {Waiting};
            tracked_ptr<FrameWord> frame;   // a task's, set before Suspended
        };
    }

    class condition_variable {
    public:
        condition_variable() = default;
        condition_variable(const condition_variable&) = delete;
        condition_variable& operator=(const condition_variable&) = delete;

        // Wakes the first waiter, if any
        SGCL_INLINE_HOT void notify_one() {
            if (detail::dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            if (auto w = _waiters.try_pop()) {
                (*w)->notify();
            }
        }

        // Wakes every waiter
        SGCL_API void notify_all();

        // A wait with the guard of an async::mutex, the guard's mutex let
        // go of, the wait, the mutex taken back: `co_await cv.wait(g)` in a
        // task, `cv.wait(g).wait()` on a thread
        SGCL_INLINE_HOT auto wait(mutex::guard& g) noexcept {
            return detail::either([this, &g] { return _co_wait(g); }, [this, &g] { _wait(g); });
        }

        template<class Pred>
        auto wait(mutex::guard& g, Pred pred) noexcept(std::is_nothrow_copy_constructible_v<Pred> && std::is_nothrow_move_constructible_v<Pred>) {
            return detail::either([this, &g, pred] { return _co_wait(g, pred); }, [this, &g, pred] {
                if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a condition variable that dies with it: at once, the predicate not looked at, nothing read (README of core, rule 5)
                    return;
                }
                while (!pred()) {
                    _wait(g);
                }
            });
        }

    private:
        SGCL_API void _wait(mutex::guard& g);

    public:
        // A thread's wait with a lock of its own over the mutex: the lock
        // let go of, the wait, the lock taken back; any lock with lock() and
        // unlock() (std::unique_lock<sgcl::async::mutex>, the mutex itself,
        // a lock of the program's), taken as it is given, since its unlock
        // and lock change it
        SGCL_INLINE_HOT void wait(detail::BasicLockable auto&& lock) {
            assert(!detail::on_worker() && "wait(lock) blocks the worker: co_await cv.wait(guard) from a task");
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: at once, the lock kept, as a spurious wake leaves it, nothing read (README of core, rule 5)
                return;
            }
            tracked_ptr<detail::ConditionWaiter> w = _register();
            lock.unlock();
            w->wait();
            lock.lock();
        }

        // The wait until the predicate holds, checked under the mutex
        // before every wait
        template<class Pred>
        void wait(detail::BasicLockable auto&& lock, Pred pred) {
            assert(!detail::on_worker() && "wait(lock, pred) blocks the worker: co_await cv.wait(guard, pred) from a task");
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: at once, the predicate not looked at, nothing read (README of core, rule 5)
                return;
            }
            while (!pred()) {
                wait(lock);
            }
        }

    private:
        SGCL_INLINE_HOT tracked_ptr<detail::ConditionWaiter> _register() noexcept {
            tracked_ptr<detail::ConditionWaiter> w = make_tracked<detail::ConditionWaiter>();
            _waiters.push(w);
            return w;
        }

        concurrent::queue<tracked_ptr<detail::ConditionWaiter>> _waiters;

        // the two halves of the operations above: a thread's and a task's
        SGCL_API task<> _co_wait(mutex::guard& g);

        template<class Pred>
        task<> _co_wait(mutex::guard& g, Pred pred) {
            while (!pred()) {
                co_await _co_wait(g);
            }
        }
    };
}
