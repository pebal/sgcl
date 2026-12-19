//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/cell_allocator.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/placement.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cassert>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>       // std::hash (declared by <memory>: <functional> is ~48k lines in C++20)
#include <iosfwd>       // operator<< (std::ostream)
#include <type_traits>
#include <typeinfo>
#include <utility>
// IWYU pragma: no_include <functional> (std::hash comes with <memory>: <functional> is 4000 lines more)

namespace sgcl::inline v1 {
    // A shared pointer to a managed object that may live anywhere: a
    // tracked_ptr where the collector reads it, a root_ptr everywhere else,
    // decided by its own address (DESIGN 600). Inside a managed object (a
    // coroutine's frame among them) or on the stack of a registered thread
    // it is a traced word, which the collector follows like any tracked_ptr:
    // a cycle through it is collected once nothing else reaches it. In
    // unmanaged memory (a std container, new or malloc, a global, an
    // exception object) it holds its object through a cell, as a root_ptr
    // does, the word the cell's address with the highest bit set. One word
    // either way. The tag is the highest bit, never the lowest: a traced
    // word holds the target's address, and a tracked_ptr may address a
    // part of an object (a char member at an odd offset), so the low bit
    // is the address's own (DESIGN 600, the defect of the first version).
    // No user-space address has bit 63 set: on x86-64 user space is the
    // canonical lower half (bit 47, or 56 with LA57, and every bit above
    // it clear; Linux, macOS and Windows x64 alike), on arm64 user space
    // is TTBR0's lower half (bit 55 clear; memory tagging uses bits 56-59,
    // and pointer authentication is not applied to data pointers in user
    // processes). Every address stored is the managed heap's besides,
    // which the library maps itself and never tags (top-byte-ignore leaves
    // the top byte to the program's own pointers). The form is decided by every
    // constructor, the move constructor included, and kept for the
    // pointer's life: an assignment stores into the word of the form.
    // Copies share the object, a move leaves the source null. Every read
    // and store is a tracked_ptr's, through ptr(), with its barrier, and
    // with its Debug checks against the word of the form (DESIGN 636,
    // tracked_ptr.h: a barrier on garbage of the sweep, a dangling copy);
    // the barrier::off forms and the dereferences check here, get() is
    // left unchecked as tracked_ptr's is.
    // What it costs: the placement test in each constructor (a heap range
    // and a stack range, inline); in unmanaged memory a cell taken by the
    // constructor and given back by the destructor, null included, and one
    // indirection per access; the form's test (the highest bit) per access.
    template<class T>
    class box_ptr {
    public:
        using element_type = typename tracked_ptr<T>::element_type;

        SGCL_INLINE_HOT box_ptr() noexcept {
            _place();
        }

        SGCL_INLINE_HOT box_ptr(std::nullptr_t) noexcept
        : box_ptr() {
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr(const tracked_ptr<U>& p) noexcept
        : box_ptr() {
            _check(p.get());
            ptr() = p;
        }

        // From a raw pointer, under the rules of tracked_ptr's raw
        // constructor: a managed object or a part of it, never an element
        // of a container's buffer, never an object a unique_ptr owns
        template<class U, std::enable_if_t<std::is_convertible_v<U*, element_type*>, int> = 0>
        SGCL_INLINE_HOT explicit box_ptr(U* p) noexcept
        : box_ptr() {
            _check(p);
            ptr().reset(static_cast<element_type*>(p));
        }

        // From a root_ptr of another type (a derived class, or const), as
        // tracked_ptr's constructor from one
        template<class U, std::enable_if_t<std::is_convertible_v<typename root_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr(const root_ptr<U>& r) noexcept
        : box_ptr() {
            _check(r.get());
            ptr() = r.ptr();
        }

        // The word of a copy stored without the barrier, for a node built in
        // place (tracked_ptr.h: store with barrier::off, and its rules)
        SGCL_INLINE_HOT box_ptr(const box_ptr& p, barrier::off_t) noexcept
        : box_ptr() {
            SGCL_DEBUG_CHECK_UNBARRIERED(p.get());
            _target()->store_no_update(p.get(), std::memory_order_relaxed);
        }

        // The object released from its owner: the barrier of the store
        // takes it out of the unique state, as in tracked_ptr
        template<class U, std::enable_if_t<std::is_convertible_v<typename unique_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr(unique_ptr<U>&& u) noexcept
        : box_ptr() {
            _check(u.get());
            ptr() = std::move(u);
        }

        SGCL_INLINE_HOT box_ptr(const box_ptr& o) noexcept
        : box_ptr() {
            ptr() = o.ptr();
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename box_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr(const box_ptr<U>& o) noexcept
        : box_ptr() {
            ptr() = o.ptr();
        }

        // The form decided anew where the pointer lands; the pointer
        // stored here first, then the source nulled: the object held by
        // one of the two at every moment
        SGCL_INLINE_HOT box_ptr(box_ptr&& o) noexcept
        : box_ptr() {
            ptr() = o.ptr();
            o.reset();
        }

        // Converting: the source of a derived type null after, as a
        // tracked_ptr's converting move leaves its own
        template<class U, std::enable_if_t<!std::is_same_v<U, T> && std::is_convertible_v<typename box_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr(box_ptr<U>&& o) noexcept
        : box_ptr() {
            ptr() = o.ptr();
            o.reset();
        }

        // The cell given back; the traced word nulled, as ~tracked_ptr
        // nulls its own: a dead word in memory the collector still reads
        // (a std::optional reset inside a managed object, a dead slot of a
        // live frame or stack) keeps no target alive. A plain volatile
        // store hidden from the thread sanitizer, as there (tracked_ptr.h)
        SGCL_NO_SANITIZE ~box_ptr() noexcept {
            if (auto cell = _cell()) {
                detail::CellAllocator::free(cell);
            } else {
                SGCL_TSAN_DROP(_word.load());   // detail/types.h: the word may have held the last pointer to an object
                detail::drop_fence();   // detail/types.h: the volatile null orders nothing before it (DESIGN 567)
                *(void* volatile*)&_word = nullptr;
            }
        }

        SGCL_INLINE_HOT box_ptr& operator=(const box_ptr& o) noexcept {
            ptr() = o.ptr();
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename box_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr& operator=(const box_ptr<U>& o) noexcept {
            ptr() = o.ptr();
            return *this;
        }

        SGCL_INLINE_HOT box_ptr& operator=(box_ptr&& o) noexcept {
            if (this != &o) {
                ptr() = o.ptr();
                o.reset();
            }
            return *this;
        }

        template<class U, std::enable_if_t<!std::is_same_v<U, T> && std::is_convertible_v<typename box_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr& operator=(box_ptr<U>&& o) noexcept {
            ptr() = o.ptr();
            o.reset();
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr& operator=(const tracked_ptr<U>& p) noexcept {
            _check(p.get());
            ptr() = p;
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename unique_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT box_ptr& operator=(unique_ptr<U>&& u) noexcept {
            _check(u.get());
            ptr() = std::move(u);
            return *this;
        }

        SGCL_INLINE_HOT box_ptr& operator=(std::nullptr_t) noexcept {
            reset();
            return *this;
        }

        SGCL_INLINE_HOT element_type* get() const noexcept {
            return ptr().get();
        }

        template<class U = element_type, std::enable_if_t<!std::is_void_v<U>, int> = 0>
        SGCL_INLINE_HOT U& operator*() const noexcept {
            assert(get() != nullptr);
            SGCL_DEBUG_CHECK_ACCESS(get());
            return *get();
        }

        SGCL_INLINE_HOT element_type* operator->() const noexcept {
            assert(get() != nullptr);
            SGCL_DEBUG_CHECK_ACCESS(get());
            return get();
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return get() != nullptr;
        }

        // The tracked_ptr the object is held by: the word itself, or the
        // cell's, inside a managed object, where a tracked_ptr lives. A
        // reference, not a copy: for the functions that take a
        // const tracked_ptr<T>&, and for an atomic_ref over the pointer
        SGCL_INLINE_HOT tracked_ptr<T>& ptr() noexcept {
            return *reinterpret_cast<tracked_ptr<T>*>(_target());
        }

        SGCL_INLINE_HOT const tracked_ptr<T>& ptr() const noexcept {
            return *reinterpret_cast<const tracked_ptr<T>*>(_target());
        }

        SGCL_INLINE_HOT operator tracked_ptr<T>&() noexcept {
            return ptr();
        }

        SGCL_INLINE_HOT operator const tracked_ptr<T>&() const noexcept {
            return ptr();
        }

        // Null, with no store when null already
        SGCL_INLINE_HOT void reset() noexcept {
            auto& word = *_target();
            if (word.load()) {
                word.store(nullptr);
            }
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT void reset(const tracked_ptr<U>& p) noexcept {
            _check(p.get());
            ptr() = p;
        }

        // The pointer replaced by a raw one, under the rules of the raw
        // constructor: one store with its barrier
        SGCL_INLINE_HOT void reset(element_type* p) noexcept {
            _check(p);
            ptr().reset(p);
        }

        // For an immutable structure copying a node: the word stored without
        // the barrier, then one shade() of the source (tracked_ptr.h: store
        // with barrier::off, and its rules), in either form
        SGCL_INLINE_HOT void store(const box_ptr& p, barrier::off_t) noexcept {
            SGCL_DEBUG_CHECK_UNBARRIERED(p.get());
            _target()->store_no_update(p.get(), std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT void store(const tracked_ptr<T>& p, barrier::off_t) noexcept {
            SGCL_DEBUG_CHECK_UNBARRIERED(p.get());
            _target()->store_no_update(p.get(), std::memory_order_relaxed);
        }

        // The write barrier for the target, on demand
        SGCL_INLINE_HOT void shade() const noexcept {
            ptr().shade();
        }

        // For destructors: a copy of the pointer, or null when its target
        // dies in the same sweep as the object being destroyed, as
        // tracked_ptr::if_alive. In the rooted form the target is a root's,
        // never dying: the copy
        SGCL_INLINE_HOT box_ptr if_alive() const noexcept {
            auto p = get();
            if (p && detail::sweeping && detail::Page::dying(p)) {
                return box_ptr();
            }
            return *this;
        }

        // The object held from unmanaged memory as a std::shared_ptr
        // (tracked_ptr::to_shared: a managed holder, a root, under the
        // control block)
        std::shared_ptr<element_type> to_shared() const noexcept {
            return ptr().to_shared();
        }

        // The same word as a box_ptr<void>: the form and the cell are the
        // word's, whatever the type
        SGCL_INLINE_HOT operator box_ptr<void>&() noexcept {
            return *reinterpret_cast<box_ptr<void>*>(this);
        }

        SGCL_INLINE_HOT operator const box_ptr<void>&() const noexcept {
            return *reinterpret_cast<const box_ptr<void>*>(this);
        }

        // The pointers exchanged; each keeps its form
        SGCL_INLINE_HOT void swap(box_ptr& o) noexcept {
            ptr().swap(o.ptr());
        }

        // The dynamic type of the object, as tracked_ptr has them
        SGCL_INLINE_HOT const std::type_info& type() const noexcept {
            return ptr().type();
        }

        template<class U>
        SGCL_INLINE_HOT bool is() const noexcept {
            return ptr().template is<U>();
        }

        template<class U>
        SGCL_INLINE_HOT tracked_ptr<U> as() const noexcept {
            return ptr().template as<U>();
        }

    private:
        // The form for this address (detail/placement.h): the word traced
        // where the collector reads it, a cell elsewhere. The address
        // escapes, as a tracked_ptr's does: a word whose address never
        // escapes may live in a register, where no stack scan sees it
        SGCL_INLINE_HOT void _place() noexcept {
            detail::os::escape(this);
            if (!detail::traced_place(this)) {
                _place_cell();
            }
        }

        // The tag of the rooted form: the highest bit of the word, which
        // no address of a user process has (the class's comment)
        static constexpr uintptr_t CellTag = uintptr_t(1) << (sizeof(uintptr_t) * 8 - 1);
        static_assert(sizeof(uintptr_t) == 8, "box_ptr tags its word with bit 63 of a 64-bit address");

        SGCL_NOINLINE void _place_cell() noexcept {
            auto cell = detail::cell_allocator.take();
            assert(!((uintptr_t)cell & CellTag) && "an address with bit 63 set");
            _word.store_no_update((void*)((uintptr_t)cell | CellTag));
        }

        // The cell of the rooted form, or null for the traced one
        SGCL_INLINE_HOT detail::Pointer* _cell() const noexcept {
            auto w = (uintptr_t)_word.load();
            return (w & CellTag) ? (detail::Pointer*)(w & ~CellTag) : nullptr;
        }

        // Every address stored: never one with the tag's bit (Debug)
        SGCL_INLINE_HOT static void _check(const void* p) noexcept {
            assert(!((uintptr_t)p & CellTag) && "an address with bit 63 set: box_ptr would read it as a cell");
            (void)p;
        }

        // The word the object is held by: the cell, or this one
        SGCL_INLINE_HOT detail::Pointer* _target() const noexcept {
            auto cell = _cell();
            return cell ? cell : const_cast<detail::Pointer*>(&_word);
        }

        detail::Pointer _word;   // the object, or the cell's address | CellTag (bit 63)

        template<class> friend class box_ptr;
    };

    template<class T>
    box_ptr(tracked_ptr<T>) -> box_ptr<T>;

    template<class T>
    box_ptr(unique_ptr<T>&&) -> box_ptr<T>;

    template<class T>
    SGCL_INLINE_HOT void swap(box_ptr<T>& l, box_ptr<T>& r) noexcept {
        l.swap(r);
    }

    // The casts of tracked_ptr (and std::shared_ptr): a box_ptr<T> to the
    // result of the cast of the pointer, an alias of the same object; the
    // result decides its form where it is constructed, as every box_ptr
    template<class T, class U>
    SGCL_INLINE_HOT box_ptr<T> static_pointer_cast(const box_ptr<U>& p) noexcept {
        return box_ptr<T>(static_pointer_cast<T>(p.ptr()));
    }

    template<class T, class U>
    SGCL_INLINE_HOT box_ptr<T> const_pointer_cast(const box_ptr<U>& p) noexcept {
        return box_ptr<T>(const_pointer_cast<T>(p.ptr()));
    }

    // Null when the object is no T
    template<class T, class U>
    SGCL_INLINE_HOT box_ptr<T> dynamic_pointer_cast(const box_ptr<U>& p) noexcept {
        return box_ptr<T>(dynamic_pointer_cast<T>(p.ptr()));
    }

    // The comparisons: by the object pointed at, with a box_ptr, a
    // tracked_ptr, or null
    template<class T, class U>
    SGCL_INLINE_HOT bool operator==(const box_ptr<T>& l, const box_ptr<U>& r) noexcept {
        return l.get() == r.get();
    }

    template<class T, class U>
    SGCL_INLINE_HOT bool operator==(const box_ptr<T>& l, const tracked_ptr<U>& r) noexcept {
        return l.get() == r.get();
    }

    template<class T, class U>
    SGCL_INLINE_HOT bool operator==(const tracked_ptr<T>& l, const box_ptr<U>& r) noexcept {
        return l.get() == r.get();
    }

    template<class T>
    SGCL_INLINE_HOT bool operator==(const box_ptr<T>& l, std::nullptr_t) noexcept {
        return !l;
    }

    // In the common type of the two pointers, as == compares them; two
    // types without one as const void*
    template<class T, class U>
    SGCL_INLINE_HOT std::strong_ordering operator<=>(const box_ptr<T>& l, const box_ptr<U>& r) noexcept {
        if constexpr (requires { std::compare_three_way()(l.get(), r.get()); }) {
            return std::compare_three_way()(l.get(), r.get());
        } else {
            return std::compare_three_way()(static_cast<const void*>(l.get()), static_cast<const void*>(r.get()));
        }
    }

    template<class T>
    SGCL_INLINE_HOT std::ostream& operator<<(std::ostream& s, const box_ptr<T>& p) {
        s << p.get();
        return s;
    }
}

namespace std {
    template<class T>
    struct hash<sgcl::box_ptr<T>> {
        SGCL_INLINE_HOT size_t operator()(const sgcl::box_ptr<T>& p) const noexcept {
            return hash<const void*>()(p.get());
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::box_ptr<int>) == 8);
    static_assert(alignof(sgcl::box_ptr<int>) == 8);
}
#endif
// ABI layout end
