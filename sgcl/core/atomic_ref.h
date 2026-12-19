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
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1 {
    // sgcl::atomic_ref<T> is std::atomic_ref<T> for every T but a
    // tracked_ptr and a handle (req::handle), as sgcl::atomic<T> is
    // std::atomic<T> (atomic.h)
    template<class T>
    class atomic_ref
    : public std::atomic_ref<T> {
    public:
        using std::atomic_ref<T>::atomic_ref;
        using std::atomic_ref<T>::operator=;
    };

    template<class T>
    atomic_ref(T&) -> atomic_ref<T>;

    // The atomic view of a tracked_ptr: the operations of detail::AtomicWord
    // on a plain tracked_ptr that lives elsewhere, a member of a managed
    // object as a rule, or the one a root_ptr holds its object by
    // (root_ptr.h: ptr(), the cell's word; a root_ptr converts to it, so
    // `atomic_ref a(root)` is the atomic of a root that lives anywhere).
    // The tracked_ptr must not be moved or destroyed while a view of it
    // exists.
    template<class T>
    class atomic_ref<tracked_ptr<T>>
    : public detail::AtomicWord<atomic_ref<tracked_ptr<T>>, T> {
    public:
        using value_type = tracked_ptr<T>;

        atomic_ref& operator=(const atomic_ref&) = delete;

        SGCL_INLINE_HOT explicit atomic_ref(value_type& p) noexcept
        : ref(p) {
        }

        SGCL_INLINE_HOT atomic_ref(const atomic_ref& a) noexcept
        : ref(a.ref) {
        }

        SGCL_INLINE_HOT std::nullptr_t operator=(std::nullptr_t) noexcept {
            this->store(nullptr);
            return nullptr;
        }

        // The store of the tracked_ptr p converts to: its object released
        // on that word, which no other thread reaches (DESIGN 1377)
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

        value_type& ref;

    private:
        friend detail::AtomicWord<atomic_ref, T>;

        SGCL_INLINE_HOT detail::Pointer& _ptr() noexcept {
            return *ref._ptr();
        }

        SGCL_INLINE_HOT const detail::Pointer& _ptr() const noexcept {
            return *ref._ptr();
        }
    };

    // The atomic view of a handle (req::handle, detail/handle_word.h): the
    // operations of detail::AtomicWord on the word of a handle that lives
    // elsewhere — a member of a managed object, or the one a box<H>
    // holds (`atomic_ref a(*b)`). The handle must not be moved or
    // destroyed while a view of it exists. Identity, as atomic<H>: the
    // compare-exchanges compare the object, not its contents.
    // The word's operations are a private base, as atomic<H>'s.
    template<req::handle H>
    class atomic_ref<H>
    : private detail::AtomicWord<atomic_ref<H>, detail::HandleStateOf<H>> {
        using State = detail::HandleStateOf<H>;
        using Base = detail::AtomicWord<atomic_ref, State>;
        using Word = tracked_ptr<State>;

    public:
        using value_type = H;
        using Base::is_always_lock_free;
        using Base::is_lock_free;
        using Base::notify_one;
        using Base::notify_all;

        atomic_ref& operator=(const atomic_ref&) = delete;

        SGCL_INLINE_HOT explicit atomic_ref(H& h) noexcept
        : ref(h) {
        }

        SGCL_INLINE_HOT atomic_ref(const atomic_ref& a) noexcept
        : ref(a.ref) {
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

        H& ref;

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
            return *detail::HandleWord::word(ref)._ptr();
        }

        SGCL_INLINE_HOT const detail::Pointer& _ptr() const noexcept {
            return *detail::HandleWord::word(ref)._ptr();
        }
    };

    template <class T>
    atomic_ref(tracked_ptr<T>) -> atomic_ref<tracked_ptr<T>>;

    // The atomic of a root_ptr: the view of the word it holds its object by
    template <class T>
    atomic_ref(root_ptr<T>) -> atomic_ref<tracked_ptr<T>>;
}
