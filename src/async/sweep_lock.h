//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The hold of a mutex that a destructor of the sweep takes (RULES 3.8, DESIGN
// 684, 1233). A thread that makes a managed object at the memory ceiling
// waits for a full collection; a destructor of that collection's sweep that
// takes a lock the thread holds waits for it, and both wait for good. So
// nothing under such a lock allocates managed memory: what a section needs is
// made before it and published under it, or gathered under it and acted on
// after it.
//
// SweepLock holds the mutex as std::unique_lock does. In a build with
// assertions it checks the rule: the count of the thread's managed
// allocations (memory_counters.h: debug_thread_allocations, which the pool
// and the large-object allocators keep, a block of root_ptr cells among the
// pool's objects) is read when the lock is taken and again when it is let
// go; a section that moved it is reported by sweep_lock_found (the program
// ends with a line naming the lock and where it was taken, or a test's hook
// is told). A wait on a condition variable through native() lets the lock go
// and allocates nothing meanwhile. The count is written only by a library
// built with assertions (memory_counters.h): a unit with assertions over a
// library without them reads a count that never moves, and checks nothing.
// Without assertions the hold is the unique_lock alone: the checked and the
// plain forms are two types (SweepLockOf<true>, SweepLockOf<false>), so that
// the guard's own body is never shared between the two modes; an inline
// function of another header that holds a SweepLock keeps one name for its
// two bodies, which is harmless while src/ headers are built only against a
// library of their own mode.
//
// What the check sees is this thread's managed allocations between the take
// and the release, and nothing else. It does not see a section that waits for
// a collection (force_collect(true) under the lock: the same deadlock, no
// allocation counted), a section that hands work to another thread and
// blocks under the lock until that thread has allocated, a root moved inside
// a block of cells (a root_ptr takes a cell, and only a cell past the full
// blocks allocates one: a section that moves roots shows only when its run
// starts a block), nor any take of the mutex made without SweepLock
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/memory_counters.h>

#include <atomic>
#include <cstddef>
#include <mutex>
#include <source_location>

namespace sgcl::inline v1::async::detail {
    // The lock's name and the place a section took it, with the managed
    // allocations the section made (one or more): the test's hook when one
    // is set, else a line on stderr and the end of the program
    SGCL_API void sweep_lock_found(const char* name, const char* file, unsigned line, size_t allocations) noexcept;

    // A test's hook: told of each section that allocated, in place of the
    // end of the program (tests/async/sweep_lock.cpp)
    SGCL_API extern constinit std::atomic<void (*)(const char* name, const char* file, unsigned line, size_t allocations)> sweep_lock_test_hook;

    template<bool Checked>
    class SweepLockOf;

    template<>
    class SweepLockOf<true> {
    public:
        SweepLockOf(std::mutex& m, const char* name, std::source_location where = std::source_location::current())
        : _lock(m)
        , _name(name)
        , _where(where)
        , _at(sgcl::detail::debug_thread_allocations.count) {
        }

        SweepLockOf(const SweepLockOf&) = delete;
        SweepLockOf& operator=(const SweepLockOf&) = delete;

        ~SweepLockOf() {
            if (_lock.owns_lock()) {
                _check();
            }
        }

        // The section ends here (the check made), the mutex let go
        void unlock() {
            _check();
            _lock.unlock();
        }

        // A new section: the mutex taken again
        void lock() {
            _lock.lock();
            _at = sgcl::detail::debug_thread_allocations.count;
        }

        // For a condition variable's wait, which lets the mutex go and takes
        // it again
        std::unique_lock<std::mutex>& native() noexcept {
            return _lock;
        }

    private:
        void _check() noexcept {
            if (const size_t n = sgcl::detail::debug_thread_allocations.count - _at) [[unlikely]] {
                sweep_lock_found(_name, _where.file_name(), unsigned(_where.line()), n);
            }
        }

        std::unique_lock<std::mutex> _lock;
        const char* _name;
        std::source_location _where;
        size_t _at;
    };

    template<>
    class SweepLockOf<false> {
    public:
        explicit SweepLockOf(std::mutex& m, const char* = nullptr) noexcept
        : _lock(m) {
        }

        SweepLockOf(const SweepLockOf&) = delete;
        SweepLockOf& operator=(const SweepLockOf&) = delete;

        void unlock() {
            _lock.unlock();
        }

        void lock() {
            _lock.lock();
        }

        std::unique_lock<std::mutex>& native() noexcept {
            return _lock;
        }

    private:
        std::unique_lock<std::mutex> _lock;
    };

#if defined(NDEBUG)
    using SweepLock = SweepLockOf<false>;
#else
    using SweepLock = SweepLockOf<true>;
#endif
}
