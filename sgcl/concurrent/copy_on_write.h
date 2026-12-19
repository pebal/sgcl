//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/backoff.h>

#include <atomic>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A value read by many threads and replaced by few, whole: the
    // copy-on-write of Java's CopyOnWriteArrayList, for any copyable T. The
    // value lives in a managed object of its own and is never modified
    // there: a reader loads the pointer, one atomic load (the hazard
    // protocol's: the word read again for as long as a writer replaces
    // it between the two reads, so lock-free, not wait-free; it stores
    // the thread's hazard pointer and runs the barrier on the value
    // loaded, nothing of the container), and has an
    // immutable snapshot that stays what it is, and alive, for as long
    // as the reader holds it; a writer copies the value, changes the copy
    // and swings the pointer with a compare-exchange, and the value it
    // replaced is garbage once the last snapshot of it is dropped. No
    // lock on either side, no reference count on the snapshot, no reader
    // ever waits and no writer ever waits for a reader: what an RCU or a
    // shared_ptr swapped under a lock is built to approximate, in three
    // words of code, because the collector answers the one question those
    // exist for, when the old value may be freed. A writer that loses the
    // exchange to another writer copies again: writers are meant to be
    // rare next to readers (a configuration, a routing table, a list of
    // listeners), and with many of them a mutex serializes them cheaper.
    // The container holds one word, the atomic pointer; it lives where a
    // tracked_ptr may (on a stack or inside a managed object), and so do
    // its snapshots.
    template<class T>
    class copy_on_write {
        static_assert(std::is_copy_constructible_v<T>, "copy_on_write copies the value on every update");

    public:
        using value_type = T;
        // The current value, immutable, held alive: a pointer of the
        // container's kind to const T
        using snapshot = tracked_ptr<const T>;

        // The value T(): value-initialized, zero for a number (make_tracked
        // without arguments default-initializes, and the slot would give a
        // trivial T the bytes of its last user)
        SGCL_INLINE_HOT copy_on_write() noexcept(std::is_nothrow_default_constructible_v<T> && std::is_nothrow_move_constructible_v<T>)
        : _value(make_tracked<T>(T())) {
        }

        SGCL_INLINE_HOT explicit copy_on_write(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : _value(make_tracked<T>(value)) {
        }

        SGCL_INLINE_HOT explicit copy_on_write(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : _value(make_tracked<T>(std::move(value))) {
        }

        template<class... A>
        SGCL_INLINE_HOT explicit copy_on_write(std::in_place_t, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
        : _value(make_tracked<T>(std::forward<A>(a)...)) {
        }

        copy_on_write(const copy_on_write&) = delete;
        copy_on_write& operator=(const copy_on_write&) = delete;

        // The current value: one atomic load, lock-free (above)
        SGCL_INLINE_HOT snapshot load() const noexcept {
            return _value.load(std::memory_order_acquire);
        }

        SGCL_INLINE_HOT operator snapshot() const noexcept {
            return load();
        }

        // Replaces the value, whole: a store of a new managed object
        SGCL_INLINE_HOT void store(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            _value.store(make_tracked<T>(value), std::memory_order_release);
        }

        SGCL_INLINE_HOT void store(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            _value.store(make_tracked<T>(std::move(value)), std::memory_order_release);
        }

        SGCL_INLINE_HOT copy_on_write& operator=(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            store(value);
            return *this;
        }

        SGCL_INLINE_HOT copy_on_write& operator=(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            store(std::move(value));
            return *this;
        }

        // Changes the value: f(T&) on a copy of the current one, which
        // replaces it with a compare-exchange; copied and changed again
        // when another writer got in between, so f is called once or
        // more, on copies nobody else sees. Returns the value installed.
        template<class F>
        snapshot update(F&& f) {
            detail::Backoff<> backoff;   // after a lost exchange: writers at one word, each a copy the poorer
            tracked_ptr<T> old = _value.load(std::memory_order_acquire);
            for (;;) {
                tracked_ptr<T> next = make_tracked<T>(*old);
                f(*next);
                if (_value.compare_exchange_strong(old, next, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return next;
                }
                backoff();
            }
        }

        // Replaces the value if it is still the one `expected` is a
        // snapshot of; otherwise `expected` becomes the current snapshot
        SGCL_INLINE_HOT bool compare_exchange(snapshot& expected, const T& desired) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return _compare_exchange(expected, make_tracked<T>(desired));
        }

        SGCL_INLINE_HOT bool compare_exchange(snapshot& expected, T&& desired) noexcept(std::is_nothrow_move_constructible_v<T>) {
            return _compare_exchange(expected, make_tracked<T>(std::move(desired)));
        }

    private:
        SGCL_INLINE_HOT bool _compare_exchange(snapshot& expected, tracked_ptr<T> next) noexcept {
            tracked_ptr<T> e = const_pointer_cast<T>(tracked_ptr<const T>(expected));
            if (_value.compare_exchange_strong(e, next, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return true;
            }
            expected = e;
            return false;
        }

        atomic<tracked_ptr<T>> _value;
    };

    // Deduction: the copy_on_write of the value it starts with
    template<class T>
    copy_on_write(T) -> copy_on_write<T>;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::copy_on_write<int>) == 8);
    static_assert(alignof(sgcl::concurrent::copy_on_write<int>) == 8);
}
#endif
// ABI layout end
