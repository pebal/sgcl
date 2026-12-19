//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/expiry_node.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/detail/weak_cell.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cassert>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>       // IWYU pragma: keep (std::hash: <memory> declares it)
#include <type_traits>
// IWYU pragma: no_include <functional> (std::hash comes with <memory>: <functional> is 4000 lines more)

namespace sgcl::inline v1::detail {
    // What a weak pointer names, read without locking it: the cell's word
    // with the collector's block taken off (weak_cell.h: WeakBlocked),
    // null for a weak pointer without a cell. The plain address while the
    // object has not been found dead, equal to a strong pointer's, also
    // through the window in which the word is blocked (the collector's
    // walk to the settling of that cycle's marking): the settling precedes
    // the sweep that frees the object's slot, and the slot cannot be
    // handed out again before that (collector.cpp: the settling follows
    // the loop of the marking, the free bitmaps are rebuilt after the
    // sweep; a cell the walk does not visit yet, on a page of cells
    // published after the cycle's registration, has a target the cycle
    // keeps, shaded when the cell was made: _make_cell). The address with
    // the expiry bit (weak_cell.h: WeakExpired) for good once a cycle's
    // settled marking left the object unreachable, which equals no strong
    // pointer and no heap address. A word reads its address until its
    // cell expires and the expired word after, never the expired word and
    // then the address again (DESIGN 1380, 1382). What weak_ptr's
    // equality, hash and order and the weak containers' keys read.
    struct WeakIdentity {
        template<class T>
        SGCL_INLINE_HOT static const void* of(const weak_ptr<T>& w) noexcept;

        template<class T, class U>
        SGCL_INLINE_HOT static bool same_cell(const weak_ptr<T>& l, const weak_ptr<U>& r) noexcept;
    };

    // The place of a word (the block off) in the order of weak pointers: by
    // the address, then the expiry bit, so that an expiry moves a key only
    // past the keys of its own address; a weak pointer without a cell (0)
    // first
    SGCL_INLINE_HOT uintptr_t weak_order_key(const void* word) noexcept {
        auto w = (uintptr_t)word;
        return (w << 2) | ((w >> 62) & 1);
    }
}

namespace sgcl::inline v1 {
    // A pointer that does not keep its object alive: lock() is the object as
    // a strong pointer while it is reachable through strong pointers, and
    // null from the moment a cycle's marking has left it unreachable: a
    // fact about the object at the call, not yet about the weak pointer.
    // An object found unreachable may still be taken back in that cycle,
    // by a lock() that was under way when the collector came to the cell,
    // through any cell of the object or of an object that holds it; then
    // every weak pointer of it locks again once the cycle's marking has
    // settled. A weak pointer is expired, for good, only when the settled
    // marking left its object unreachable: an expired weak pointer's
    // object is dead (DESIGN 1382). One word, a strong
    // pointer to a cell on the managed heap (detail/weak_cell.h) that holds
    // the target as a word the collector blocks and expires instead of
    // tracing (the address kept, with the expiry bit); copies share
    // the cell, a weak_ptr made from a strong pointer gets a cell of its
    // own, and its making shades the target as a copy of the strong pointer
    // would, so that the object survives the cycle in progress (_make_cell).
    // That word is a tracked_ptr, so a weak_ptr lives where one may,
    // in a managed object or on a stack (a root_ptr holds one anywhere).
    // Not for an object a unique_ptr owns: a tracked_ptr cannot address
    // one either, and its owner's delete would leave the cell dangling.
    // Weak pointers compare, hash and order by what they name, also after
    // the object is gone (operator==, operator<=>, std::hash below), so a
    // weak pointer is a key of the library's containers, and an expired
    // one erases its entry (expiry_queue.h publishes them).
    template<class T>
    class weak_ptr {
    public:
        using element_type = typename tracked_ptr<T>::element_type;
        using pointer_type = tracked_ptr<T>;

        // The constructors and assignments of std::weak_ptr, from a strong
        // pointer and from a weak_ptr (a copy shares the cell; a weak_ptr
        // from a strong pointer gets one), except that a weak_ptr does not
        // convert to a base or to void (below)
        constexpr weak_ptr() noexcept = default;

        SGCL_INLINE_HOT constexpr weak_ptr(std::nullptr_t) noexcept {
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT weak_ptr(const tracked_ptr<U>& p) noexcept
        : _cell(_make_cell(static_cast<element_type*>(p.get()))) {
        }

        // From a root_ptr: the root's conversion to its tracked_ptr is one
        // the template above cannot deduce through
        template<class U, std::enable_if_t<std::is_convertible_v<U*, element_type*>, int> = 0>
        SGCL_INLINE_HOT weak_ptr(const root_ptr<U>& r) noexcept
        : weak_ptr(r.ptr()) {
        }

        weak_ptr(const weak_ptr&) noexcept = default;
        weak_ptr(weak_ptr&&) noexcept = default;

        // From a weak_ptr of the same type with const added: the cell
        // shared. Not to a base or to void: the cell holds the address
        // lock() returns, and a base's address may need an offset that only
        // the derived type or the live object gives (a virtual base), so the
        // conversion would be a hidden lock(). Convert the locked pointer,
        // weak_ptr<Base>(w.lock()), or make the weak_ptr from a tracked_ptr.
        template<class U, std::enable_if_t<std::is_same_v<std::remove_cv_t<U>, std::remove_cv_t<T>> && std::is_convertible_v<U*, T*>, int> = 0>
        SGCL_INLINE_HOT weak_ptr(const weak_ptr<U>& w) noexcept
        : _cell(w._cell) {
        }

        weak_ptr& operator=(const weak_ptr&) noexcept = default;
        weak_ptr& operator=(weak_ptr&&) noexcept = default;

        template<class U, std::enable_if_t<std::is_same_v<std::remove_cv_t<U>, std::remove_cv_t<T>> && std::is_convertible_v<U*, T*>, int> = 0>
        SGCL_INLINE_HOT weak_ptr& operator=(const weak_ptr<U>& w) noexcept {
            _cell = w._cell;
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT weak_ptr& operator=(const tracked_ptr<U>& p) noexcept {
            _cell = _make_cell(static_cast<element_type*>(p.get()));
            return *this;
        }

        SGCL_INLINE_HOT weak_ptr& operator=(std::nullptr_t) noexcept {
            _cell = nullptr;
            return *this;
        }

        // The object, held; or null: the weak pointer has no cell, its
        // cell is expired (for good), or its cell is blocked: the cycle in
        // progress found the object unreachable once its marking had
        // converged and has not settled yet (DESIGN 1382). lock() writes
        // nothing to the cell. A word read with either bit: null at once,
        // no hazard. Otherwise the word is the plain address (its address
        // bits never change): the address is published as the thread's
        // hazard with seq_cst and the cell read again with seq_cst, the
        // protocol of atomic<tracked_ptr>::load, which here needs no loop:
        // the second read finds the same word, or one with a bit, and then
        // the lock returns null. The same word: the lock has the object,
        // and builds its pointer (the word, then the ordinary barrier; a
        // tracked_ptr through the constructor that skips the registration
        // check: the thread has just been seen registered). The pair with
        // the collector: its walk stores the block, and after the walk a
        // seq_cst fence precedes its read of the hazards (collector.h:
        // _block_weak_cells; collector.cpp, the block after _weak_phase),
        // so either this lock's second read finds the block, or the
        // collector finds the hazard, or the hazard cleared after the
        // barrier, whose state its pass over the states then finds: the
        // object is marked with all it holds, the marking runs again, and
        // the settling gives every blocked cell of a marked object its
        // address back. Between the second read and the barrier only the
        // hazard keeps the object's slot.
        // Inline (SGCL_INLINE_HOT, RULES 5: a function called per
        // synchronization operation stays in its header): out of line,
        // each lock paid the call and looked the thread up again, where
        // inlined the caller's loop keeps the thread's record (DESIGN 1641).
        // The null exits before current_thread() build their null by the
        // default constructor, which leaves a sweeping thread unregistered
        // (thread.h: ensure_thread_registered); current_thread() would
        // register it
        SGCL_INLINE_HOT pointer_type lock() const noexcept {
            auto cell = _cell.get();
            if (!cell) {
                return {};
            }
            auto w0 = (uintptr_t)cell->target.load(std::memory_order_seq_cst);
            if (w0 & (detail::WeakBlocked | detail::WeakExpired)) {   // unreachable at this moment, or dead for good
                return {};
            }
            auto& thread = detail::current_thread();
            auto a = (void*)w0;
            thread.set_hazard_pointer(a);
            if ((uintptr_t)cell->target.load(std::memory_order_seq_cst) != w0) {   // blocked or expired meanwhile
                thread.clear_hazard_pointer();
                return {};   // the registered thread's constructor here measured no gain (a rare exit)
            }
#if !defined(NDEBUG)
            detail::debug_hazard_window(a);
#endif
            pointer_type p((element_type*)a, detail::OnRegisteredThread{});
#if !defined(NDEBUG)
            if (a) {   // null only where a test's hook took the address away (thread.h: debug_hazard_window)
                detail::debug_lock_window(a);
            }
#endif
            thread.clear_hazard_pointer();
            return p;
        }

        // The cell carries the expiry bit, or there is none: the object
        // is dead, lock() is null for good. The other way round is not
        // guaranteed: lock() is null at a blocked word, which is not
        // expired: the object was found unreachable and the cycle has not
        // settled; it then expires, or locks again (DESIGN 1382). The
        // block is never set on an expired word, so the test of the bit
        // needs no mask
        SGCL_INLINE_HOT bool expired() const noexcept {
            auto cell = _cell.get();
            return !cell || detail::weak_expired(cell->target.load(std::memory_order_acquire));
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _cell = nullptr;
        }

        SGCL_INLINE_HOT void swap(weak_ptr& w) noexcept {
            _cell.swap(w._cell);
        }

    private:
        // Every weak cell is made here (the constructor and the assignment
        // from a strong pointer). The cell is
        // constructed before its slot is published (maker.h), and then the
        // target is shaded: the barrier's state (page.h: set_state<Reachable>,
        // what a store of the pointer into a tracked word sets; the card is
        // left out, the cell's word being one the collector never traces),
        // so the target is reachable in the cycle in progress (DESIGN 1174).
        // That is what protects a cell the cycle cannot see: the weak phase
        // visits the pages of cells the cycle registered, and a page
        // published after the registration (this thread's first cell, or the
        // first after its page filled up) waits for the next cycle's; a
        // target made before the flip and dropped before the stack scan was
        // swept while such a cell kept its address (DESIGN 1163). After the
        // cell, not before: the shade reads the epoch after the publication
        // of the cell's page, a compare-exchange with acq_rel (DESIGN 1184,
        // object_pool_allocator_base.cpp: _next_page) that, made after a
        // cycle's take of the list, reads the take's exchange and so orders
        // that cycle's flip before the read: the shade reads the epoch of a
        // cycle that cannot see the page or a later one; a shade before the
        // allocation could read the epoch of the cycle before, whose state
        // the next flip retires. In between, the caller's strong pointer
        // holds the target. A copy or a move shares the cell and shades
        // nothing. The cost is a copy's: a target the shade alone kept is
        // marked by the cycle, and young cycles keep the marks, so it lives
        // until the end of the next full cycle (after at most the young
        // cycles between two full ones), as after a copy of the pointer then.
        SGCL_INLINE_HOT static tracked_ptr<detail::WeakCell> _make_cell(element_type* p) noexcept {
            if (!p) {
                return {};
            }
            assert(!detail::Page::is_unique(p) && "a weak_ptr cannot address an object a unique_ptr owns");
            tracked_ptr<detail::WeakCell> cell = unique_ptr<detail::WeakCell>(detail::Maker<detail::WeakCell>::make_tracked_before_publish((void*)p));
            SGCL_DEBUG_CHECK_SHADE(p);
            detail::Page::set_state<detail::State::Reachable>(p);
            return cell;
        }

        // From a published node of an expiry queue (detail/expiry_node.h;
        // DESIGN 1407, 1410): the weak pointer's cell is the node's own
        // cell, a member of the node, so nothing is allocated and the weak
        // pointer holds the node. The word there carries the expiry
        // bit from before the node could be reached: expired from its
        // first moment, equal to every other expired weak pointer of the
        // object. The node is not null
        struct FromNode {};
        SGCL_INLINE_HOT weak_ptr(const tracked_ptr<detail::ExpiryNode>& node, FromNode) noexcept
        : _cell(&node->cell) {
        }

        tracked_ptr<detail::WeakCell> _cell;

        template<class> friend class weak_ptr;
        template<detail::NotArray> friend class expiry_queue;
        friend struct detail::WeakIdentity;
    };

    // Equality of two weak pointers (DESIGN 1371, 1380): of what they name,
    // kept after the object is gone. Two that share a cell (copies) are
    // equal. Two with cells of their own are equal when their words are,
    // the expiry bit included: both name one live object, or both are
    // expired and their objects lay at one address, one after the other
    // maybe (so an expired weak pointer is a key to erase an entry by, not
    // the identity of the dead object). An expired one and a live one of
    // the same address differ: a new object at an address is never taken
    // for the one that lay there. Two null ones are equal; a null one
    // equals no other, an expired one included. The collector's block is
    // taken off what is read, and one cell is never read twice for one
    // comparison (the shared cell is asked first)
    template<class T, class U>
        requires std::is_same_v<std::remove_cv_t<T>, std::remove_cv_t<U>>
    SGCL_INLINE_HOT bool operator==(const weak_ptr<T>& l, const weak_ptr<U>& r) noexcept {
        return detail::WeakIdentity::same_cell(l, r) || detail::WeakIdentity::of(l) == detail::WeakIdentity::of(r);
    }

    // A weak pointer against a strong one: true while the weak pointer
    // names the object the strong one holds, never for an expired one; a
    // null one equals a null pointer
    template<class T, class U>
        requires std::is_same_v<std::remove_cv_t<T>, std::remove_cv_t<U>>
    SGCL_INLINE_HOT bool operator==(const weak_ptr<T>& l, const tracked_ptr<U>& r) noexcept {
        return detail::WeakIdentity::of(l) == static_cast<const void*>(r.get());
    }

    // Null: the weak pointer has no cell (default constructed, reset, made
    // of a null pointer). An expired one is not null: expired() and lock()
    // tell that
    template<class T>
    SGCL_INLINE_HOT bool operator==(const weak_ptr<T>& l, std::nullptr_t) noexcept {
        return detail::WeakIdentity::of(l) == nullptr;
    }

    // The order: by the address named, then the expiry bit, the live one
    // of an address before the expired ones of it; a null one first. A
    // strong order, consistent with ==; it changes only at an expiry, and
    // then only against the keys of the same address
    template<class T, class U>
        requires std::is_same_v<std::remove_cv_t<T>, std::remove_cv_t<U>>
    SGCL_INLINE_HOT std::strong_ordering operator<=>(const weak_ptr<T>& l, const weak_ptr<U>& r) noexcept {
        if (detail::WeakIdentity::same_cell(l, r)) {
            return std::strong_ordering::equal;
        }
        return detail::weak_order_key(detail::WeakIdentity::of(l)) <=> detail::weak_order_key(detail::WeakIdentity::of(r));
    }

    template<class T>
    SGCL_INLINE_HOT void swap(weak_ptr<T>& l, weak_ptr<T>& r) noexcept {
        l.swap(r);
    }

    template<class T>
    weak_ptr(const tracked_ptr<T>&) -> weak_ptr<T>;

    template<class T>
    weak_ptr(const root_ptr<T>&) -> weak_ptr<T>;
}

namespace sgcl::inline v1::detail {
    template<class T>
    SGCL_INLINE_HOT const void* WeakIdentity::of(const weak_ptr<T>& w) noexcept {
        auto cell = w._cell.get();
        return cell ? weak_address(cell->target.load(std::memory_order_acquire)) : nullptr;
    }

    template<class T, class U>
    SGCL_INLINE_HOT bool WeakIdentity::same_cell(const weak_ptr<T>& l, const weak_ptr<U>& r) noexcept {
        return l._cell.get() == r._cell.get();
    }
}

namespace std {
    // The hash of the address a weak pointer names or named, the same
    // before and after the expiry, for every weak pointer to one object
    // (weak_cell.h: weak_hash); a null one's is the hash of null. Not
    // std::hash<tracked_ptr<T>>'s: its top bit is set, so that a hash kept
    // in a node is never taken for a heap address
    template<class T>
    struct hash<sgcl::weak_ptr<T>> {
        SGCL_INLINE_HOT std::size_t operator()(const sgcl::weak_ptr<T>& w) const noexcept {
            return sgcl::detail::weak_hash(sgcl::detail::WeakIdentity::of(w));
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::weak_ptr<int>) == 8);
    static_assert(alignof(sgcl::weak_ptr<int>) == 8);
}
#endif
// ABI layout end
