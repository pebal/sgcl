//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/thread.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {
    // The operations of an atomic tracked word, for the atomics (atomic.h,
    // atomic_ref.h): Derived supplies the word (_ptr(), a detail::Pointer&),
    // and the operations take and return a tracked_ptr<T>. A value stored
    // (store, exchange, the desired value of a compare-exchange) is taken
    // by reference and read once, at the call: its source holds the target
    // until the word does, and the store's own barrier is the only one; a
    // source another thread may write meanwhile (a shared word read
    // plainly) is loaded through an atomic first, as the copy a by-value
    // parameter made was read plainly too (DESIGN 1137). The handle forms
    // pass their handle's own word read the same way (_store, _exchange,
    // the _compare_exchange_*, _wait: the value as a pointer, read once).
    // A build with assertions checks the target stored as the copy did
    // (SGCL_DEBUG_CHECK_SHADE: dying in this sweep, dangling; DESIGN 636).
    // An expected value binds as the word the caller's pointer holds its
    // object by (a root_ptr converts to it, root_ptr.h); _load builds the
    // value on the stack under the hazard pointer, as a tracked_ptr without
    // a check. No ABA: a node is never reused while a thread holds it.
    // No operation takes a unique_ptr: one converts to the tracked_ptr
    // these take, whose constructor releases its object on the caller's
    // own word (pointer.h: the Released constructor), so the word here
    // never holds an object in Releasing, which another thread's load or
    // exchange would copy through the ordinary barrier (DESIGN 1377).
    template<class Derived, class T>
    class AtomicWord {
        using Value = tracked_ptr<T>;

    public:
        static constexpr bool is_always_lock_free = RawPointer::is_always_lock_free;

        // The interface of std::atomic<T*> on the word, the stores and the
        // successful exchanges through the barrier (pointer.h)
        SGCL_INLINE_HOT bool is_lock_free() const noexcept {
            return _ptr().is_lock_free();
        }

        SGCL_INLINE_HOT Value load(const std::memory_order m = std::memory_order_seq_cst) const noexcept {
            return _load(m);
        }

        SGCL_INLINE_HOT operator Value() const noexcept {
            return load();
        }

        SGCL_INLINE_HOT void store(std::nullptr_t, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            _ptr().store(nullptr, m);
        }

        SGCL_INLINE_HOT void store(const tracked_ptr<T>& p, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            _store(p.get(), m);
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(tracked_ptr<T>& e, std::nullptr_t, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            void* l = e.get();
            if (!_ptr().compare_exchange_strong(l, nullptr, m)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(tracked_ptr<T>& e, const tracked_ptr<T>& n, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            return _compare_exchange_strong(e, n.get(), m);
        }

        SGCL_INLINE_HOT Value exchange(const tracked_ptr<T>& n, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            return _exchange(n.get(), m);
        }

        SGCL_INLINE_HOT Value exchange(std::nullptr_t, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            return _exchange(nullptr, m);
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(tracked_ptr<T>& e, std::nullptr_t, const std::memory_order s, const std::memory_order f) noexcept {
            void* l = e.get();
            if (!_ptr().compare_exchange_strong(l, nullptr, s, f)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(tracked_ptr<T>& e, const tracked_ptr<T>& n, const std::memory_order s, const std::memory_order f) noexcept {
            return _compare_exchange_strong(e, n.get(), s, f);
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(tracked_ptr<T>& e, std::nullptr_t, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            void* l = e.get();
            if (!_ptr().compare_exchange_weak(l, nullptr, m)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(tracked_ptr<T>& e, const tracked_ptr<T>& n, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            return _compare_exchange_weak(e, n.get(), m);
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(tracked_ptr<T>& e, std::nullptr_t, const std::memory_order s, const std::memory_order f) noexcept {
            void* l = e.get();
            if (!_ptr().compare_exchange_weak(l, nullptr, s, f)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(tracked_ptr<T>& e, const tracked_ptr<T>& n, const std::memory_order s, const std::memory_order f) noexcept {
            return _compare_exchange_weak(e, n.get(), s, f);
        }

        SGCL_INLINE_HOT void notify_one() noexcept {
            _ptr().notify_one();
        }

        SGCL_INLINE_HOT void notify_all() noexcept {
            _ptr().notify_all();
        }

        SGCL_INLINE_HOT void wait(std::nullptr_t, std::memory_order m = std::memory_order_seq_cst) const noexcept {
            _ptr().wait(nullptr, m);
        }

        SGCL_INLINE_HOT void wait(const tracked_ptr<T>& p, std::memory_order m = std::memory_order_seq_cst) const noexcept {
            _wait(p.get(), m);
        }

    protected:
        // The operations on the value stored as a pointer, read once by
        // the caller: from its tracked_ptr (above), or from a handle's own
        // word (atomic.h, atomic_ref.h), nothing constructed for the call.
        // `p` is held by its source until the word holds it.
        SGCL_INLINE_HOT void _store(const void* p, const std::memory_order m) noexcept {
            SGCL_DEBUG_CHECK_SHADE(p);
            _ptr().store(p, m);
#if !defined(NDEBUG)
            debug_store_window(p);
#endif
        }

        // The word replaced, the old value held: the old object is under
        // the hazard pointer from before the exchange (the word read
        // twice around the hazard's store, as in _load) until the value
        // returned holds it. The value stored is the one read at the call,
        // whatever its source holds meanwhile (the word itself included)
        Value _exchange(const void* n, const std::memory_order m) noexcept {
            SGCL_DEBUG_CHECK_SHADE(n);
            auto& thread = current_thread();
            std::memory_order order = m < std::memory_order::acq_rel ? std::memory_order::acq_rel : m;   // the exchange after the hazard's store must not pass it (_load): acquire and release both, RCsc on arm64 (casal)
            auto l = (T*)_ptr().load(std::memory_order_relaxed);
            for (;;) {
                thread.set_hazard_pointer(l);
                void* o = l;
                if (_ptr().compare_exchange_strong(o, n, order)) {
                    break;
                }
                l = (T*)o;
            }
#if !defined(NDEBUG)
            debug_hazard_window(l);
#endif
            Value p(l, OnRegisteredThread{});
            thread.clear_hazard_pointer();
            return p;
        }

        // The desired value read before the exchange: on a failure `e` is
        // replaced by a load and `n` never read again (`e` and the desired
        // value may be one object)
        SGCL_INLINE_HOT bool _compare_exchange_strong(tracked_ptr<T>& e, const void* n, const std::memory_order m) noexcept {
            SGCL_DEBUG_CHECK_SHADE(n);
            void* l = e.get();
            if (!_ptr().compare_exchange_strong(l, n, m)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool _compare_exchange_strong(tracked_ptr<T>& e, const void* n, const std::memory_order s, const std::memory_order f) noexcept {
            SGCL_DEBUG_CHECK_SHADE(n);
            void* l = e.get();
            if (!_ptr().compare_exchange_strong(l, n, s, f)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool _compare_exchange_weak(tracked_ptr<T>& e, const void* n, const std::memory_order m) noexcept {
            SGCL_DEBUG_CHECK_SHADE(n);
            void* l = e.get();
            if (!_ptr().compare_exchange_weak(l, n, m)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT bool _compare_exchange_weak(tracked_ptr<T>& e, const void* n, const std::memory_order s, const std::memory_order f) noexcept {
            SGCL_DEBUG_CHECK_SHADE(n);
            void* l = e.get();
            if (!_ptr().compare_exchange_weak(l, n, s, f)) {
                e = _load(std::memory_order_acquire);
                return false;
            }
            return true;
        }

        // Compared only, nothing stored: as the copy a by-value parameter
        // made, checked in a build with assertions
        SGCL_INLINE_HOT void _wait(const void* p, const std::memory_order m) const noexcept {
            SGCL_DEBUG_CHECK_SHADE(p);
            _ptr().wait(p, m);
        }

        // The word read twice around the store of the hazard pointer, so
        // that the collector, which reads the hazards after a pass over
        // the states, either sees the hazard or sees the value in the
        // word: the object is held from the moment the load agrees, and
        // the value is built while it is. The load after the hazard's
        // store is seq_cst whatever the caller asked, as in weak_ptr::lock:
        // the store must be visible before the load is performed, which
        // acquire does not promise (on arm64 an acquire load is ldapr
        // since ARMv8.3, which the architecture lets pass an earlier
        // stlr; a seq_cst load is ldar, which it does not); the first
        // load is only the guess the loop starts from, so relaxed.
        Value _load(const std::memory_order) const noexcept {
            auto& thread = current_thread();
            auto l = (T*)_ptr().load(std::memory_order_relaxed);
            T* t;
            do {
                t = l;
                thread.set_hazard_pointer(l);
                l = (T*)_ptr().load(std::memory_order_seq_cst);
            } while(l != t);
#if !defined(NDEBUG)
            debug_hazard_window(l);
#endif
            Value p(l, OnRegisteredThread{});
            thread.clear_hazard_pointer();
            return p;
        }

    private:
        SGCL_INLINE_HOT Pointer& _ptr() noexcept {
            return static_cast<Derived*>(this)->_ptr();
        }

        SGCL_INLINE_HOT const Pointer& _ptr() const noexcept {
            return static_cast<const Derived*>(this)->_ptr();
        }
    };
}
