//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail {
    // The cell behind a weak_ptr: a managed object of its own type holding
    // the target as a word the collector does not trace (type_info.h:
    // MayContainTracked<WeakCell> is false, so the type's pointer map is
    // empty). The cells of a program lie on the pages of this one type,
    // which is how the collector finds them (collector.h:
    // _block_weak_cells). A weak_ptr is a tracked_ptr to a cell; copies
    // share it, and the cell is collected with the last of them.
    // Constructed inside the allocator's init, before its slot is
    // published (maker.h: make_tracked_before_publish), so the collector
    // never sees a cell half-written or the word of the slot's last
    // occupant.
    // The word holds one of three values (DESIGN 1380, 1382): the address,
    // written by the constructor; the address with the block (WeakBlocked),
    // from the moment the collector's walk found the target unreachable
    // after the marking had converged until that cycle's marking has
    // settled; the address with the expiry bit (WeakExpired), for good
    // once written. The address bits of a word never change, and a cell
    // is never null (a null weak_ptr has no cell). After the constructor
    // the collector is the word's one writer, in two steps of a cycle
    // (collector.h: _block_weak_cells, _settle_weak_cells):
    //   the walk, every time the marking has converged: the word of a
    //     cell whose target is registered and unmarked gets the block;
    //   the settling, once, when the loop of the marking has ended: a
    //     blocked cell whose target is still unmarked gets the expiry
    //     bit, every other blocked cell its plain address back.
    // lock() never writes a cell: at a blocked word it returns null (the
    // object is unreachable at that moment, and not yet settled: it may
    // still be taken back, by a lock() that confirmed its hazard before
    // the block, through this cell, another cell of the object, or a cell
    // of an object that holds it). A lock() that read the plain address
    // under its hazard has the object: the walk's fence and the hazards
    // and states read after it find that lock, the object is marked with
    // all it holds, and the marking runs again (weak_ptr.h: lock;
    // collector.cpp, the loop of the marking). So a word with the expiry
    // bit names an object that no thread holds or can obtain: every cell
    // of it that a thread can reach was blocked before the last pass for
    // the hazards and the states, which found nothing. An expired word is
    // never written again, nor decided again: the walk leaves a word with
    // the bit before it reads anything its address names. No word is
    // blocked outside a cycle's marking: the settling follows the loop
    // with nothing between that waits or leaves.
    // Who takes the block off what it reads (weak_address, which keeps the
    // expiry bit): the collector's walk (collector_target) and the readers
    // of a key without a lock: the weak containers and weak_ptr's
    // equality, hash and order (WeakIdentity), for which a blocked word is
    // its address, as before the block and after it is taken off. A reader
    // that tests the expiry bit alone needs no mask: weak_ptr::expired,
    // which is false at a blocked word. lock() tests both bits.
    // What the word says: without the expiry bit it names an object the
    // sweep has not freed and nothing else: the settling precedes the
    // sweep that frees the object's slot, and the slot cannot be handed
    // out again before that; a cell on a page published after a cycle's
    // registration, which that cycle does not visit, has a target that
    // cycle does not sweep, since the making of the cell shades it
    // (weak_ptr.h: _make_cell). With the bit it names nothing: its
    // address bits are where an object once lay, kept only to be
    // compared, hashed and ordered, and whatever lies there now is never
    // read through them.
    // The cell is the word alone: the node of an expiry queue
    // (expiry_node.h) is such a cell beside a link, which the collector
    // publishes after the settling, and nothing is kept alive for the queue
    // (DESIGN 1410).
    //
    // The block is bit 63, the expiry bit bit 62. A weak pointer may
    // address a member or a base at any address, an odd one included, so
    // no low bit is free; the word's address lies in the managed heap, one
    // range of user addresses the library reserves itself and never tags,
    // whose bits 62 and 63 are clear on every platform the library builds
    // for (asserted where the range is reserved, heap.cpp), so a word with
    // either bit is never taken for a heap address by the conservative
    // scan or a walk of the heap. The library is 64-bit only.
    static_assert(sizeof(void*) == 8, "the block and the expiry bit of a weak cell's word are bits 63 and 62 of a 64-bit address");
    inline constexpr uintptr_t WeakBlocked = uintptr_t(1) << 63;
    inline constexpr uintptr_t WeakExpired = uintptr_t(1) << 62;

    // A word of a cell, the collector's block taken off: the address, or
    // the address with the expiry bit
    SGCL_INLINE_HOT void* weak_address(void* word) noexcept {
        return (void*)((uintptr_t)word & ~WeakBlocked);
    }

    // The word of a cell holding `address` from the walk that found its
    // target unreachable to the settling of that cycle
    SGCL_INLINE_HOT void* weak_blocked_word(void* address) noexcept {
        return (void*)((uintptr_t)address | WeakBlocked);
    }

    SGCL_INLINE_HOT bool weak_blocked(const void* word) noexcept {
        return ((uintptr_t)word & WeakBlocked) != 0;
    }

    // The word of a cell whose object, once at `address`, is gone
    SGCL_INLINE_HOT void* weak_expired_word(void* address) noexcept {
        return (void*)((uintptr_t)address | WeakExpired);
    }

    SGCL_INLINE_HOT bool weak_expired(const void* word) noexcept {
        return ((uintptr_t)word & WeakExpired) != 0;
    }

    // The hash of a word (the block off or not) or of an object's address:
    // of the address bits alone, the same before and after the expiry and
    // equal to the hash of a strong pointer to the object. Bits 62 and 63
    // are shifted out, so the bare address of an expired word is never
    // formed (spilled on a stack, it would be a root for whatever lies
    // there now). The top bit of the result is set so that the hash,
    // cached in a node or spilled on a stack, is never taken for a heap
    // address by a conservative scan
    SGCL_INLINE_HOT size_t weak_hash(const void* word) noexcept {
        auto x = ((uint64_t)(uintptr_t)word << 2) >> 6;
        x *= 0x9E3779B97F4A7C15ull;
        x ^= x >> 29;
        return (size_t)(x | (uint64_t(1) << 63));
    }

    struct WeakCell {
        SGCL_INLINE_HOT explicit WeakCell(void* p) noexcept
        : target(p) {
            // For the thread sanitizer alone: it stands for the maker's
            // release store of the page's object_created, which the
            // registration read before the collector came to this cell
            // (below), an edge the hidden reads do not show it; the
            // collector's stores take it (collector.h: _block_weak_cell,
            // _settle_weak_cell). Its cost: the sanitizer can no longer
            // report a constructor's store that is unordered with the
            // collector's, and the slot registered from an earlier
            // allocation's true, which has no such edge and is excluded by
            // time alone (below), is told to it as ordered too. Nor is it
            // this store alone: a release publishes all the making thread
            // did before it, so its earlier plain writes, to the object the
            // cell names and to any other since the thread's last release,
            // are told as ordered before what the collector does after its
            // acquire, the sweep's destructors included
            SGCL_TSAN_RELEASE(&target);
        }

        // The word as the collector's weak phase reads it
        // (collector.h: _for_each_weak_cell), on registered slots alone.
        // A cell is written by its constructor before its slot's state,
        // published by the release store of the page's object_created that
        // the registration read before it registered the slot. A slot the
        // registration took after its exchange read an earlier allocation's
        // true, before this maker's release reached it, has no such edge:
        // its cell's word is no pointer word, and a stale one is excluded
        // by time alone, the walks reading the cell a whole marking after
        // the state it was registered by, as a barrier's store still in a
        // store buffer is (how-it-works.md; DESIGN 345, 1377). The reads
        // are hidden from the sanitizers (os.h: load_word).
        // collector_target is the word, the block taken off: the address,
        // or the address with the expiry bit, which the walk tests first;
        // collector_word the word as it is.
        // (defined in src/core/detail/collector.h: the collector's own)
        SGCL_NO_SANITIZE inline void* collector_target() const noexcept;
        SGCL_NO_SANITIZE inline void* collector_word() const noexcept;

        std::atomic<void*> target;
    };
    static_assert(sizeof(WeakCell) == sizeof(void*), "the cell is its word");
}
