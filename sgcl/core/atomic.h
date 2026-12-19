//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/atomic_word.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {
    struct AtomicWordAccess;   // below
}

namespace sgcl::inline v1 {
    // sgcl::atomic<T> is std::atomic<T> for every T but the ones below: the
    // tracked pointers and the handles (a string, an io::file, a channel:
    // req::handle), whose atomics are the library's own, over the word
    // each of them is. So a program names one atomic for its flags, its
    // counters and its pointers alike.
    template<class T>
    class atomic
    : public std::atomic<T> {
    public:
        using std::atomic<T>::atomic;
        using std::atomic<T>::operator=;
    };

    // The atomic of a tracked_ptr: the operations of detail::AtomicWord on
    // the word it holds, one word, as a tracked_ptr is. It lives where a
    // tracked_ptr may: on a stack or inside a managed object; a global
    // holding an object that other threads share and that is replaced at
    // run time is a root_ptr with an atomic_ref over it (atomic_ref.h).
    template<class T>
    class atomic<tracked_ptr<T>>
    : public detail::AtomicWord<atomic<tracked_ptr<T>>, T> {
    public:
        using value_type = tracked_ptr<T>;

        atomic(const atomic&) = delete;
        atomic& operator=(const atomic&) = delete;

        // The constructors and assignments of std::atomic: from a value, a
        // null, or a unique_ptr, whose object leaves the unique state on a
        // word no other thread reaches: the atomic's own in the constructor,
        // the tracked_ptr the assignment's store converts it to (a store
        // into the shared word takes only an object already released;
        // detail/atomic_word.h, DESIGN 1377)
        SGCL_INLINE_HOT atomic() noexcept {}

        SGCL_INLINE_HOT atomic(std::nullptr_t) noexcept
        : _val(nullptr) {
        }

        SGCL_INLINE_HOT atomic(unique_ptr<T>&& p) noexcept
        : _val(std::move(p)) {
        }

        SGCL_INLINE_HOT atomic(const value_type& p) noexcept
        : _val(p) {
        }

        SGCL_INLINE_HOT std::nullptr_t operator=(std::nullptr_t) noexcept {
            this->store(nullptr);
            return nullptr;
        }

        SGCL_INLINE_HOT void operator=(unique_ptr<T>&& p) noexcept {
            this->store(std::move(p));
        }

        // The value read once: the copy made first holds the target as the
        // result, then the copy is stored (the source may lie in the object
        // the store itself unlinks; DESIGN 1137)
        SGCL_INLINE_HOT value_type operator=(const value_type& p) noexcept {
            value_type r(p);
            this->store(r);
            return r;
        }

    private:
        friend detail::AtomicWord<atomic, T>;
        friend struct detail::AtomicWordAccess;

        SGCL_INLINE_HOT detail::Pointer& _ptr() noexcept {
            return *_val._ptr();
        }

        SGCL_INLINE_HOT const detail::Pointer& _ptr() const noexcept {
            return *_val._ptr();
        }

        value_type _val;
    };

    // The atomic of a handle (req::handle, detail/handle_word.h): a
    // string, an io::file, a net::connection, an async::channel — every
    // public type that is one tracked word to the object inside, whose
    // copies share that object. The atomic is the atomic of that word,
    // the operations of detail::AtomicWord with the handle on the
    // outside. A load is one atomic load with the hazard pointer of every
    // atomic load, and the handle it returns is the object as it was,
    // whatever is stored meanwhile; a store is the store of the object the
    // caller's handle holds; nothing is copied and nothing allocated
    // beyond the objects themselves. The compare-exchanges compare
    // identity, the object, as a compare-exchange on a word does: two
    // strings of the same characters made apart are two objects, and the
    // expected one must be the one loaded (or stored) from here, not one
    // equal to it; an exchange for a change of contents loads, decides,
    // and exchanges against what it loaded. Lives where the handle does:
    // on a stack or inside a managed object.
    // The word's operations are a private base: what the atomic shows
    // takes and gives the handle, never the word (no conversion to it).
    template<req::handle H>
    class atomic<H>
    : private detail::AtomicWord<atomic<H>, detail::HandleStateOf<H>> {
        using State = detail::HandleStateOf<H>;   // the word without its const: the object is never written through the atomic
        using Base = detail::AtomicWord<atomic, State>;
        using Word = tracked_ptr<State>;

    public:
        using value_type = H;
        using Base::is_always_lock_free;
        using Base::is_lock_free;
        using Base::notify_one;
        using Base::notify_all;

        atomic(const atomic&) = delete;
        atomic& operator=(const atomic&) = delete;

        // The handle's own default: what the handle is when made with
        // nothing (an empty string, a file that is none, a channel)
        atomic() noexcept(std::is_nothrow_default_constructible_v<H>) = default;

        SGCL_INLINE_HOT atomic(const H& h) noexcept
        : _val(h) {
        }

        SGCL_INLINE_HOT H load(const std::memory_order m = std::memory_order_seq_cst) const noexcept {
            return _handle(Base::load(m));
        }

        SGCL_INLINE_HOT operator H() const noexcept {
            return load();
        }

        SGCL_INLINE_HOT void store(const H& h, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            Base::_store(_word(h), m);
        }

        // The handle read once, as the tracked_ptr form (DESIGN 1137)
        SGCL_INLINE_HOT H operator=(const H& h) noexcept {
            H r(h);
            store(r);
            return r;
        }

        // The handle exchanged in, and the one that was there
        SGCL_INLINE_HOT H exchange(const H& h, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            return _handle(Base::_exchange(_word(h), m));
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(H& expected, const H& desired, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            Word e = _expected(expected);
            bool done = Base::_compare_exchange_strong(e, _word(desired), m);
            if (!done) {
                expected = _handle(e);
            }
            return done;
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(H& expected, const H& desired, const std::memory_order s, const std::memory_order f) noexcept {
            Word e = _expected(expected);
            bool done = Base::_compare_exchange_strong(e, _word(desired), s, f);
            if (!done) {
                expected = _handle(e);
            }
            return done;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(H& expected, const H& desired, const std::memory_order m = std::memory_order_seq_cst) noexcept {
            Word e = _expected(expected);
            bool done = Base::_compare_exchange_weak(e, _word(desired), m);
            if (!done) {
                expected = _handle(e);
            }
            return done;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(H& expected, const H& desired, const std::memory_order s, const std::memory_order f) noexcept {
            Word e = _expected(expected);
            bool done = Base::_compare_exchange_weak(e, _word(desired), s, f);
            if (!done) {
                expected = _handle(e);
            }
            return done;
        }

        SGCL_INLINE_HOT void wait(const H& h, std::memory_order m = std::memory_order_seq_cst) const noexcept {
            Base::_wait(_word(h), m);
        }

    private:
        friend Base;

        // The handle's own word as the value an operation stores or
        // compares, read once, nothing constructed (AtomicWord: _store);
        // the expected value of a compare-exchange is a word the exchange
        // writes, made from the handle's own word with its const dropped,
        // never through the raw constructor (const_pointer_cast), which
        // refuses the start of a buffer, the object of a string past the
        // size classes (DESIGN 673)
        SGCL_INLINE_HOT static const void* _word(const H& h) noexcept {
            return detail::HandleWord::word(h).get();
        }

        SGCL_INLINE_HOT static Word _expected(const H& h) noexcept {
            detail::ensure_thread_registered();
            return Word(const_cast<State*>(detail::HandleWord::word(h).get()), detail::OnRegisteredThread{});
        }

        SGCL_INLINE_HOT static H _handle(const Word& w) noexcept {
            return detail::HandleWord::make<H>(detail::HandleWordOf<H>(w));
        }

        SGCL_INLINE_HOT detail::Pointer& _ptr() noexcept {
            return *detail::HandleWord::word(_val)._ptr();
        }

        SGCL_INLINE_HOT const detail::Pointer& _ptr() const noexcept {
            return *detail::HandleWord::word(_val)._ptr();
        }

        H _val;
    };

    // Deduction: the atomic of what the initializer holds
    template<class T>
    atomic(unique_ptr<T>&&) -> atomic<tracked_ptr<T>>;
    template<class T>
    atomic(tracked_ptr<T>) -> atomic<tracked_ptr<T>>;
    template<class T>
    atomic(T) -> atomic<T>;
}

namespace sgcl::inline v1::detail {
    // The one access to the word of an atomic tracked pointer outside its
    // protocol (DESIGN 1410): the collector's walk for the expiry queues
    // (collector.cpp: _publish_expired) operates the head of a queue's
    // container plainly, a compare-exchange with null and a store, on the
    // collector's own thread, where no hazard and no barrier is needed
    // (detail/expiry_list.h says why), and the queue's reader tests the
    // word against null with a relaxed read before it takes the list by
    // the atomic's own exchange (ExpiryList::empty). Nothing else uses it:
    // a mutator that copies, stores or exchanges the word goes through the
    // atomic's operations.
    struct AtomicWordAccess {
        template<class T>
        SGCL_INLINE_HOT static Pointer& word(sgcl::atomic<tracked_ptr<T>>& a) noexcept {
            return a._ptr();
        }

        template<class T>
        SGCL_INLINE_HOT static const Pointer& word(const sgcl::atomic<tracked_ptr<T>>& a) noexcept {
            return a._ptr();
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::atomic<tracked_ptr<int>>) == 8);
    static_assert(alignof(sgcl::atomic<tracked_ptr<int>>) == 8);
}
#endif
// ABI layout end
