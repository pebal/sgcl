//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/weak_cell.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {
    struct ExpiryList;   // expiry_list.h

    // The node of an expiry queue (expiry_queue.h; DESIGN 1407, 1410): one
    // watched object of one queue, two words, a managed object of a type of
    // its own whose pages the collector walks once a cycle (collector.cpp:
    // _publish_expired), after the weak cells of the cycle are settled.
    // Watching: `link` names the queue's container, and the cell's word is
    // the watched object's address with bit 63 (WeakBlocked: what an
    // ordinary cell carries from the walk to the settling). Nothing holds a
    // watching node: its maker drops the pointer. The walk keeps it, by its
    // mark bit, while its container is not one the cycle sweeps; the link
    // does not keep the container (it is followed only where the node is
    // traced as any object is: reached from a stack word, or marked before
    // a young cycle on a dirty page, where the container is marked
    // already).
    // Published: when the walk finds the watched object registered and
    // unmarked, the settled verdict of the cycle that sweeps it, it writes
    // the address with the expiry bit (bit 62) into the word, which is
    // then, bit for bit, the word of an expired weak cell of the object,
    // and links the node into its container's list: `link` is the next
    // published node, or null. A weak_ptr made of a published node
    // addresses this cell (weak_ptr.h, the private constructor) and holds
    // the node; the queue's reader clears the link before it hands one out.
    // The word leaves the type's pointer map by itself: it never holds a
    // heap address (bit 63 or bit 62 from the constructor on, zero in a
    // slot never constructed in or destroyed), so the first trace of a node
    // removes its offset (collector.h: _mark_childs, the word outside the
    // heap's range), and no trace follows it before that either.
    // The link is a tracked word the map keeps: null, the container, a
    // node. It is written by the constructor (no barrier: watch() shades
    // the container after the node is released, below), by the
    // collector's walk on a node no thread reaches (plainly: the walk
    // marks what it links), and by the queue's reader on a node it took
    // (through the barrier, as any tracked word).
    // A node never outlives its container (DESIGN 1381, round 2). Take a
    // cycle K that sweeps the container. The release of the node read the
    // epoch e_r, the shade of the container in watch(), after it on the
    // same thread, the epoch e_s >= e_r (both read current_reachable,
    // page.h). If e_r is older than K, the node was made before K's flip
    // and K registered it: K sweeps it unless it is marked, and a node is
    // marked by a trace, which follows the link and marks the container,
    // or by the walk, which keeps it only beside a container that is not
    // unmarked. If e_r is K, a node made at K is Fresh at K and K neither
    // walks nor sweeps it, and one made before K's flip and released after
    // it is registered late and traced (collector.h: _register_late); the
    // shade then stands at K (the barrier: the states pass marks the
    // container, or the queue still held it when the marking settled) or
    // later (K ended inside the watch(), the queue holding the container
    // all through K). A page of nodes the registration did not take holds
    // nodes made after the flip alone, the same as a node made at K. A
    // young cycle registers, marks and shades the same way; it never
    // sweeps an old container. So the walk never reads a link to a freed
    // slot. What this rests on: the engine's premise that a read of the
    // epoch after the registration sees it (page.h: reachable_state). A
    // build with assertions checks it in every cycle before the sweep
    // (collector.cpp: _check_expiry_links, which says what it misses).
    // The destructor, which the sweep runs, leaves both words null: the
    // pointer words of a slot are null when its next object is constructed
    // (maker.h), and no slot ever shows a watching word beside a link that
    // is not its own. So the walk reads a slot whose constructor has not
    // finished, or has not begun, as not watching (the word zero) or
    // without a link, whatever the order its two stores arrive in, and
    // leaves it: its maker holds the object.
    struct ExpiryNode {
        SGCL_INLINE_HOT ExpiryNode(const ExpiryList* list, void* target) noexcept
        : cell(weak_blocked_word(target)) {
            link.store_no_update(list);
        }

        SGCL_INLINE_HOT ~ExpiryNode() noexcept {
            link.store_no_update(nullptr, std::memory_order_relaxed);
            cell.target.store(nullptr, std::memory_order_relaxed);
        }

        ExpiryNode(const ExpiryNode&) = delete;
        ExpiryNode& operator=(const ExpiryNode&) = delete;

        Pointer link;
        WeakCell cell;
    };

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
    static_assert(sizeof(ExpiryNode) == 2 * sizeof(void*), "an expiry node is its link and its cell");
    static_assert(offsetof(ExpiryNode, link) == 0 && offsetof(ExpiryNode, cell) == sizeof(void*));
#pragma GCC diagnostic pop
}
