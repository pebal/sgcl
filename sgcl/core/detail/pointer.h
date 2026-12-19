//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/array_metadata.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cstddef>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    // The type of no object: what Pointer::type_info<NoObject> answers for
    // a null pointer, so that is<U>() of null is false for every U a
    // program names (DESIGN 418) at no cost to a pointer that is not null
    struct NoObject {};

    // The word behind every tracked_ptr, atomic and containers' pointers:
    // one atomic word holding the address of a managed object (or of an
    // element of a container's buffer: base_address_of, data_base_address_of
    // find the object or the buffer from it), stored through the write
    // barrier (_update: the state on the target, the card of this word's
    // page). The loads are relaxed: what a load reads is held by the
    // barrier of whoever stored it. The compare-exchanges are the atomic's
    // (atomic_word.h), with the barrier on success. A store or exchange that
    // may drop a target with an order weaker than release has the
    // compiler's fence before it (types.h: drop_fence). What is asked of a
    // pointer's target (its type, its size, whether it is a buffer) is
    // answered from the page.
    class Pointer {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(Pointer) == 8);
            static_assert(alignof(Pointer) == 8);
            static_assert(offsetof(Pointer, _ptr) == 0);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        SGCL_INLINE_HOT Pointer() noexcept
        : _ptr(nullptr) {
        }

        SGCL_INLINE_HOT Pointer(std::nullptr_t) noexcept
        : _ptr(nullptr) {
        }

        // One store, then the barrier: the word is never null first.
        SGCL_INLINE_HOT Pointer(const void* p) noexcept
        : _ptr(const_cast<void*>(p)) {
            _update(p);
        }

        SGCL_INLINE_HOT Pointer(const Pointer& p) noexcept
        : Pointer(p.load()) {
        }

        // tracked_ptr's constructors with a value: the thread registered
        // before the store (tracked_ptr.h: _registered), the store, the
        // barrier. The tests inline and one call out of line for every
        // slow case (_construct_slow), which keeps the constructor small
        // enough to be inlined: with a call for the registration and one
        // for each of the barrier's two slow paths it was not, and a
        // tracked_ptr made from a copy cost a call and a lookup of the
        // thread_local every time (2.4 ns against 1.2)
        struct Registering {};
        SGCL_INLINE_HOT Pointer(const void* p, Registering) noexcept
        : Pointer(p, thread_registered(), Registering{}) {
        }

        SGCL_INLINE_HOT Pointer(const void* p, bool registered, Registering) noexcept
        : _ptr(registered ? const_cast<void*>(p) : nullptr) {
            if (!registered || (p && !Page::barrier_current(p, this))) [[unlikely]] {
                _construct_slow(p);
            }
        }

        // The word alone, no barrier (tracked_ptr's unshaded copy)
        SGCL_INLINE_HOT Pointer(const void* p, unshaded_t) noexcept
        : _ptr(const_cast<void*>(p)) {
        }

        // The first store of an object released from its unique_ptr, into
        // the word of the tracked_ptr being constructed (an atomic's own
        // word in its constructor): the barrier that takes it out of the
        // unique state (page.h: set_state_releasing, set_state_released),
        // on this path only, in two states around the word and the card.
        // No other thread reaches the word before the constructor returns,
        // so none copies the object while it is Releasing: the ordinary
        // barrier of another thread's copy would store the reachable state
        // over Releasing without a test. So an atomic or an atomic_ref
        // takes a unique_ptr's object only as such a tracked_ptr, released
        // (atomic_word.h; DESIGN 1377).
        struct Released {};
        SGCL_INLINE_HOT Pointer(const void* p, Released) noexcept
        : _ptr(nullptr) {
            if (p) {
                auto release = Page::set_state_releasing(p);
                _ptr.store(const_cast<void*>(p), std::memory_order_relaxed);
                _card(p);
                Page::set_state_released(release);
            }
        }

        SGCL_INLINE_HOT Pointer& operator=(const Pointer& p) noexcept {
            store(p.load());
            return *this;
        }

        SGCL_INLINE_HOT void* load() const noexcept {   // relaxed: what it reads, its storer's barrier holds
            return _ptr.load(std::memory_order_relaxed);
        }

        // A plain load, for the thread that owns the word: a container
        // reading the pointer to its own buffer. Unlike the atomic load, the
        // compiler may keep the value in a register across a loop.
        SGCL_INLINE_HOT void* load_plain() const noexcept {
            static_assert(sizeof(_ptr) == sizeof(void*));
            return *reinterpret_cast<void* const*>(&_ptr);   // a typed load: no aliasing with the buffer's header
        }

        SGCL_INLINE_HOT void* load(const std::memory_order m) const noexcept {
            return _ptr.load(m);
        }

        SGCL_INLINE_HOT void store(std::nullptr_t) noexcept {
            SGCL_TSAN_DROP(_ptr.load(std::memory_order_relaxed));   // types.h: the word may have held the last pointer to an object
            drop_fence();   // types.h: relaxed, so the thread's accesses before it stay before it (DESIGN 567)
            _ptr.store(nullptr, std::memory_order_relaxed);   // a null publishes nothing
        }

        SGCL_INLINE_HOT void store(const void* p) noexcept {
            store_no_update(p);
            _update(p);
        }

        SGCL_INLINE_HOT void store(std::nullptr_t, const std::memory_order m) noexcept {
            SGCL_TSAN_DROP(_ptr.load(std::memory_order_relaxed));
            drop_fence();   // m may be weaker than release
            _ptr.store(nullptr, m);
        }

        SGCL_INLINE_HOT void store(const void* p, const std::memory_order m) noexcept {
            SGCL_TSAN_DROP(_ptr.load(std::memory_order_relaxed));
            drop_fence();   // m may be weaker than release, over a target
            _ptr.store(const_cast<void*>(p), m);
            _update(p);
        }

        // The same release into an existing word, a tracked_ptr's
        // assignment from a unique_ptr: a plain word, which no other
        // thread reads while it is written (a word written after its
        // publication is an atomic's, whose store takes a tracked_ptr)
        SGCL_INLINE_HOT void store_released(const void* p) noexcept {
            SGCL_TSAN_DROP(_ptr.load(std::memory_order_relaxed));
            if (p) {
                auto release = Page::set_state_releasing(p);
                store_no_update(p);
                _card(p);
                Page::set_state_released(release);
            } else {
                store_no_update(nullptr);
            }
        }

        // The word alone, no barrier: release by default (store_released
        // orders it after the Releasing state); relaxed for the copy of an
        // immutable node (im), whose source is shaded once for all its words
        SGCL_INLINE_HOT void store_no_update(const void* p, const std::memory_order m = std::memory_order_release) noexcept {
            SGCL_TSAN_DROP(_ptr.load(std::memory_order_relaxed));
            drop_fence();   // relaxed for barrier::off (tracked_ptr.h), over whatever the word held
            _ptr.store(const_cast<void*>(p), m);
        }

        // The barrier for the target, now: as a store of this pointer
        // would, the target reachable in the current cycle (and the card
        // of this word's page stamped)
        SGCL_INLINE_HOT void shade() noexcept {
            _update(load());
        }

        // A compare-exchange drops the expected value only when it succeeds
        // (types.h: SGCL_TSAN_DROP): released after the exchange, so a
        // failure releases nothing on an object this thread did not drop.
        // The value is still this thread's (the caller's expected, read by
        // the release) until then: a scan in between finds it, and no cycle
        // sweeps the object before the release.
        SGCL_INLINE_HOT bool compare_exchange_strong(void*& o, std::nullptr_t, const std::memory_order m) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_strong(o, nullptr, m);
            if (res) {
                SGCL_TSAN_DROP(o);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(void*& o, const void* n, const std::memory_order m) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_strong(o, const_cast<void*>(n), m);
            if (res) {
                SGCL_TSAN_DROP(o);
                _update(n);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(void*& o, std::nullptr_t, const std::memory_order s, const std::memory_order f) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_strong(o, nullptr, s, f);
            if (res) {
                SGCL_TSAN_DROP(o);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_strong(void*& o, const void* n, const std::memory_order s, const std::memory_order f) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_strong(o, const_cast<void*>(n), s, f);
            if (res) {
                SGCL_TSAN_DROP(o);
                _update(n);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(void*& o, std::nullptr_t, const std::memory_order m) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_weak(o, nullptr, m);
            if (res) {
                SGCL_TSAN_DROP(o);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(void*& o, const void* n, const std::memory_order m) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_weak(o, const_cast<void*>(n), m);
            if (res) {
                SGCL_TSAN_DROP(o);
                _update(n);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(void*& o, std::nullptr_t, const std::memory_order s, const std::memory_order f) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_weak(o, nullptr, s, f);
            if (res) {
                SGCL_TSAN_DROP(o);
            }
            return res;
        }

        SGCL_INLINE_HOT bool compare_exchange_weak(void*& o, const void* n, const std::memory_order s, const std::memory_order f) noexcept {
            drop_fence();   // the success order may be weaker than release
            auto res = _ptr.compare_exchange_weak(o, const_cast<void*>(n), s, f);
            if (res) {
                SGCL_TSAN_DROP(o);
                _update(n);
            }
            return res;
        }

        // The rest of std::atomic's interface on the word (atomic.h)
        SGCL_INLINE_HOT bool is_lock_free() const noexcept {
            return _ptr.is_lock_free();
        }

        SGCL_INLINE_HOT void notify_one() noexcept {
            _ptr.notify_one();
        }

        SGCL_INLINE_HOT void notify_all() noexcept {
            _ptr.notify_all();
        }

        SGCL_INLINE_HOT void wait(const void* p, std::memory_order m) const noexcept {
            _ptr.wait(const_cast<void*>(p), m);
        }

        // The managed object (its first byte) an address is into: a base
        // subobject or a member of it, or an element of a buffer
        SGCL_INLINE_HOT static void* base_address_of(const void* p) noexcept {
            return p ? Page::base_address_of(p) : nullptr;
        }

        SGCL_INLINE_HOT void* base_address() const noexcept {
            auto p = load();
            return p ? base_address_of(p) : nullptr;
        }

        // The same, past the header of a buffer: its first element
        SGCL_INLINE_HOT static void* data_base_address_of(const void* p) noexcept {
            auto page = Page::page_of(p);
            auto data = page->pointer_of(page->index_of(p));
            return page->is_array ? ((ArrayBase*)data) + 1 : data;
        }

        SGCL_INLINE_HOT void* data_base_address() const noexcept {
            auto p = load();
            return p ? data_base_address_of(p) : nullptr;
        }

        // The dynamic type of the object at p (a buffer's: its element
        // type's array), or T for a null pointer (NoObject for is<U>())
        template<class T>
        inline static const std::type_info& type_info(const void* p) noexcept {
            if (p) {
                auto& metadata = Page::metadata_of(p);
                if (metadata.is_array) {
                    auto array = (ArrayBase*)Page::base_address_of(p);
                    auto metadata = array->metadata;
                    return metadata->type_info;
                } else {
                    return metadata.type_info;
                }
            } else {
                return typeid(T);
            }
        }

        template<class T>
        SGCL_INLINE_HOT const std::type_info& type_info() const noexcept {
            auto p = load();
            return type_info<T>(p);
        }

        // Whether p is into a buffer (the storage of a container), and the
        // size of one object or element, the number of elements, and the
        // buffer's capacity word (null for an object): what a container
        // asks about the storage it holds
        SGCL_INLINE_HOT static bool is_array(const void* p) noexcept {
            return p ? Page::metadata_of(p).is_array : false;
        }

        SGCL_INLINE_HOT bool is_array() const noexcept {
            auto p = load();
            return is_array(p);
        }

        SGCL_API static size_t object_size(const void* p) noexcept;

        SGCL_INLINE_HOT size_t object_size() const noexcept {
            auto p = load();
            return object_size(p);
        }

        SGCL_INLINE_HOT static size_t size(const void* p) noexcept {
            if (p) {
                auto& metadata = detail::Page::metadata_of(p);
                if (metadata.is_array) {
                    auto array = (detail::ArrayBase*)Page::base_address_of(p);
                    return array->capacity;
                } else {
                    return 1;
                }
            }
            return 0;
        }

        SGCL_INLINE_HOT static size_t capacity(const void* p) noexcept {
            if (p) {
                auto& metadata = detail::Page::metadata_of(p);
                if (metadata.is_array) {
                    auto array = (detail::ArrayBase*)Page::base_address_of(p);
                    return array->capacity;
                } else {
                    return 1;
                }
            }
            return 0;
        }

        SGCL_INLINE_HOT static const size_t* capacity_ptr(const void* p) noexcept {
            if (p) {
                auto& metadata = detail::Page::metadata_of(p);
                if (metadata.is_array) {
                    auto array = (detail::ArrayBase*)Page::base_address_of(p);
                    return &array->capacity;
                } else {
                    return nullptr;
                }
            }
            return nullptr;
        }

    private:
        // Write barrier: the target becomes Reachable (the collector marks
        // it in this cycle), and the page holding this pointer is carded for
        // the young cycles (page.h: mark_card).
        SGCL_INLINE_HOT void _update(const void* p) noexcept {
            if (p) {
                Page::set_state<State::Reachable>(p);
                Page::mark_card(this);
            }
        }

        // Every slow case of the Registering constructor: the thread
        // registered, then the word (stored again when it was), then the
        // barrier as _update runs it
        SGCL_API SGCL_NOINLINE void _construct_slow(const void* p) noexcept;

        SGCL_INLINE_HOT void _card(const void* p) noexcept {
            if (p) {
                Page::mark_card(this);
            }
        }

        RawPointer _ptr;
    };
}
