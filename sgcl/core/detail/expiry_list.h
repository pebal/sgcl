//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/expiry_node.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {
    // The container of an expiry queue (expiry_queue.h; DESIGN 1407, 1410):
    // what the watching nodes of one queue name, and where the collector
    // publishes them. `head` is the one word two sides write: the published
    // nodes, oldest first, linked through their `link` words, which are
    // plain. It is an atomic tracked word:
    //   A mutator (take(), the queue's reader) takes the whole list by the
    //     atomic's own exchange with null (atomic_word.h: _exchange): the
    //     first node under the thread's hazard pointer from before the
    //     compare-exchange that takes it out of the head until the barrier
    //     of the tracked_ptr returned holds it, at acq_rel at least. A
    //     relaxed read of an empty head returns at once (empty()): a list
    //     the collector stores a moment later is taken by the next call.
    //   The collector (collector.cpp: _publish_expired, one thread a head)
    //     operates the same word plainly, through the one accessor the
    //     atomic gives it (atomic.h: AtomicWordAccess): the whole list
    //     taken by a compare-exchange with null, the cycle's new nodes
    //     linked behind `tail` (the last node of the list it stored: a head
    //     that is not null is that list whole, since a mutator only takes
    //     everything and puts nothing back), the head stored, release. No
    //     barrier (the nodes it links are marked in this cycle, each by the
    //     walk or by the trace of this container), no hazard (it is the
    //     collector). To a mutator its compare-exchange is another thread's
    //     exchange: the mutator's own fails and reads the word again.
    // `tail` and the three gathering words are the collector's alone:
    // tracked words it writes plainly; the gathering words are null outside
    // the walk (the nodes of one cycle gathered per container with no
    // allocation: first, last, and the next container the cycle touched).
    // The destructor leaves the words null, as a tracked_ptr's does
    // (maker.h: the pointer words of a slot's next object).
    struct ExpiryList {
        ExpiryList() noexcept = default;

        SGCL_INLINE_HOT ~ExpiryList() noexcept {
            tail.store_no_update(nullptr, std::memory_order_relaxed);
        }

        ExpiryList(const ExpiryList&) = delete;
        ExpiryList& operator=(const ExpiryList&) = delete;

        // No published node waits in the head: a relaxed read of the word,
        // compared with null and never copied
        SGCL_INLINE_HOT bool empty() const noexcept {
            return AtomicWordAccess::word(head).load(std::memory_order_relaxed) == nullptr;
        }

        // The whole published list, oldest node first, or null
        SGCL_INLINE_HOT tracked_ptr<ExpiryNode> take() noexcept {
            if (empty()) {
                return {};
            }
            return head.exchange(nullptr, std::memory_order_acq_rel);
        }

        sgcl::atomic<tracked_ptr<ExpiryNode>> head;
        Pointer tail;
        Pointer gather_first;
        Pointer gather_last;
        Pointer gather_next;
    };

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
    static_assert(sizeof(ExpiryList) == 5 * sizeof(void*), "an expiry queue's container is five tracked words");
    static_assert(offsetof(ExpiryList, head) == 0 && offsetof(ExpiryList, tail) == sizeof(void*));
#pragma GCC diagnostic pop
}
