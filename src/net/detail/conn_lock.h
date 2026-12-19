//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once
#include <sgcl/core/detail/os.h>

#include <sgcl/async/semaphore.h>
#include <sgcl/core/detail/thread.h>
#include <atomic>
#include <coroutine>
#include <cstdint>
#include <optional>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::detail {
    // The lock of a connection's direction (its reads, its writes; TLS's
    // records): one holder at a time, the others waiting in a task or
    // parked on a thread, as an async::mutex. A count of the holder and
    // its waiters, and a semaphore the waiters wait on, in the
    // connection's own object, 56 bytes: a mutex is a handle to a state
    // of its own, a channel of 720 bytes padded to cache lines for many
    // waiters at once, and an allocation, twice for every connection
    // (and TLS's records, a WebSocket's two directions) where a lock is
    // rarely waited for. The lock nobody waits for is one atomic add and
    // one atomic subtract on the count; a lock whose count was taken
    // waits for the semaphore's permit, which the unlock that finds a
    // waiter counted gives (the permits never pass one: the next unlock
    // comes from the one who took it). The forms of the mutex:
    // lock()/try_lock()/unlock() for std::lock_guard, `co_await
    // scoped_lock()` for a guard, guard(lock) adopting one try_lock took
    class ConnLock {
    public:
        // The lock held, let go of at the end; by a pointer to the lock
        // in the connection's object, which the holder keeps alive (a
        // frame's tracked_ptr to the connection, the connection's own
        // call): run by the sweep (a guard in an abandoned frame) on a
        // connection that dies with it, the release does nothing
        // (unlock's test)
        class guard {
        public:
            SGCL_INLINE_HOT explicit guard(ConnLock& lock) noexcept
            : _lock(&lock) {
            }

            SGCL_INLINE_HOT guard(guard&& other) noexcept
            : _lock(std::exchange(other._lock, nullptr)) {
            }

            guard(const guard&) = delete;
            guard& operator=(const guard&) = delete;
            guard& operator=(guard&&) = delete;

            SGCL_INLINE_HOT ~guard() {
                if (_lock) {
                    _lock->unlock();
                }
                *static_cast<ConnLock* volatile*>(&_lock) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
            }

        private:
            ConnLock* _lock;
        };

        // The awaiter of `co_await scoped_lock()`: the count taken, the
        // semaphore's acquire (its operation, awaited in place) when the
        // count says the lock is held, then a guard
        class scoped_lock_op {
        public:
            SGCL_INLINE_HOT bool await_ready() {
                if (_lock->_enter()) [[likely]] {
                    return true;
                }
                _op.emplace(_lock->_s.acquire());   // made only to be carried out (a debug build asserts on one dropped)
                return _op->await_ready();
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                return _op->await_suspend(h);
            }

            SGCL_INLINE_HOT guard await_resume() noexcept {
                if (_op) {
                    (void)_op->await_resume();
                }
                return guard(*_lock);
            }

        private:
            friend class ConnLock;

            using Acquire = decltype(std::declval<async::semaphore&>().acquire());

            SGCL_INLINE_HOT explicit scoped_lock_op(ConnLock& lock) noexcept
            : _lock(&lock) {
            }

            std::optional<Acquire> _op;   // the wait for the permit, when the count says the lock is held
            ConnLock* _lock;   // the connection's, which the awaiting frame keeps
        };

        ConnLock() noexcept = default;
        ConnLock(const ConnLock&) = delete;
        ConnLock& operator=(const ConnLock&) = delete;

        SGCL_INLINE_HOT void lock() noexcept {
            if (!_enter()) [[unlikely]] {
                _wait();
            }
        }

        SGCL_INLINE_HOT bool try_lock() noexcept {
            if (::sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a lock that dies with it: nothing taken (README of core, rule 5)
                return false;
            }
            uint32_t free = 0;
            return _count.compare_exchange_strong(free, 1, std::memory_order_acquire, std::memory_order_relaxed);
        }

        // noexcept, as a guard's destructor is (_hand_over)
        SGCL_INLINE_HOT void unlock() noexcept {
            if (::sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // run by the sweep (a guard in an abandoned frame) on a lock that dies with it: nothing (README of core, rule 5)
                return;
            }
            if (_count.fetch_sub(1, std::memory_order_release) != 1) [[unlikely]] {
                _hand_over();
            }
        }

        SGCL_INLINE_HOT scoped_lock_op scoped_lock() noexcept {
            return scoped_lock_op(*this);
        }

        // The holder and the waiters counted (a test's look: a waiter
        // counted before the next one comes)
        SGCL_INLINE_HOT uint32_t counted() const noexcept {
            return _count.load(std::memory_order_acquire);
        }

    private:
        // The count taken: true when nobody held the lock. A sweep's
        // destructor on a lock that dies with it takes nothing and goes
        // on to the semaphore, which answers as a closed one does
        SGCL_INLINE_HOT bool _enter() noexcept {
            if (::sgcl::detail::dies_in_sweep(this)) [[unlikely]] {
                return false;
            }
            return _count.fetch_add(1, std::memory_order_acquire) == 0;
        }

        SGCL_NOINLINE void _wait() noexcept {
            (void)_s.acquire().wait();
        }

        // The permit for the next waiter counted; its one throw is the
        // std::system_error of a start of the workers its wake of the
        // next holder needed and could not make (the workers stopped);
        // the woken task is queued before the start and runs at the next
        // one (as async::mutex's guard lets it go)
        SGCL_NOINLINE void _hand_over() noexcept {
            try {
                _s.release();
            } catch (const std::system_error&) {
            }
        }

        std::atomic<uint32_t> _count{0};   // the holder and the waiters counted
        async::semaphore _s{0, 1};         // the permit of the next holder
    };
}
