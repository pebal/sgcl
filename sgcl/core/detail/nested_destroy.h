//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/tracked.h>

#include <new>
#include <type_traits>

namespace sgcl::inline v1::detail {
    // The destruction of nested containers without a recursion as deep as
    // the data (DESIGN 584, DESIGN 545/549). A container destroys its
    // elements at once (its destructor, clear, a move assignment), and an
    // element holding a container destroys that one's elements inside its
    // own destructor: a value nested 10 000 levels through sets is 10 000
    // levels of frames. Each such destruction counts itself on its thread;
    // below NestedDestroyDepth that is all it costs (one thread-local
    // increment and decrement). A destruction that finds the count at the
    // depth becomes the owner of a work list: it destroys its own elements
    // with the count started again from zero, and a nested destruction
    // that reaches the depth under it destroys nothing itself but hands
    // its storage (the nodes or the buffer, detached from its container,
    // which is left empty) to the list in a managed record; the owner runs
    // the records one by one, each again from zero, before it returns. The
    // stack holds at most twice the depth of container levels, everything
    // is destroyed on the same thread before the outermost destruction
    // returns, and only the elements nested past the depth die in another
    // order: after the destructor of the element that held them returns,
    // not inside it. Nothing is left to the collector.
    //
    // The list is rooted: its head is a tracked_ptr of the owner's frame,
    // each record a managed object linked from the one before, the storage
    // in it the container's own tracked words.
    //   On a sweeping thread (a vector, dynamic_array, deque or node
    // container dying with its managed object, its buffer, map, blocks or
    // nodes garbage of the same sweep) the same list:
    // a destructor the sweep runs may allocate (the thread registers,
    // collector-owned, its stack never scanned: DESIGN 563, 576), and the
    // list needs no root there, since a sweep never overlaps marking and
    // the list is drained before the outermost destruction returns. The
    // storage moves into the record without the barrier (SweepDetach): a
    // barrier would make the dying buffer Reachable in the middle of the
    // sweep, or after the sweep has set its slot Unused; the buffer's
    // memory stays until the sweep is over (its slot is reissued after
    // it), and the record's words are emptied once its elements are
    // destroyed, so that nothing outlives the sweep pointing at the slot
    // (DESIGN 584, point 4). The node containers (list, forward_list, the
    // hash and sorted maps and sets) and deque destroy their elements in a
    // sweep too: their nodes and blocks have no destroy function and stay
    // as they are until the sweep is over (core/detail/slot.h), and their
    // SweepDetach moves the sentinel, the head, the root or the map
    // without the barrier (DESIGN 668).
    inline constexpr unsigned NestedDestroyDepth = 16;

    // An element whose destructor may destroy a container: not trivially
    // destructible, not a tracked pointer (its destructor nulls a word).
    // The other element types skip the count.
    template<class T>
    inline constexpr bool DestroysNested = !std::is_trivially_destructible_v<T> && !IsTrackedPointer<std::remove_cv_t<T>>;

    // The container destructions in progress on this thread, from zero
    // again under an owner
    SGCL_API extern thread_local constinit unsigned nested_destroy_depth;

    // A record of the work list: the storage a container handed over and
    // how to destroy its elements
    struct DeferredDestroy {
        tracked_ptr<DeferredDestroy> next;
        void (*run)(DeferredDestroy*) noexcept = nullptr;
    };

    template<class S, void (*Destroy)(S&) noexcept>
    struct DeferredStorage : DeferredDestroy {
        S storage;

        static void run_storage(DeferredDestroy* d) noexcept {
            auto& storage = static_cast<DeferredStorage*>(d)->storage;
            Destroy(storage);
            if (sweeping) {   // the words of a buffer this sweep frees: null, no barrier
                storage.~S();
                ::new (static_cast<void*>(&storage)) S();
            }
        }
    };

    // The destruction that owns the work list of its thread, on its frame:
    // the count from zero while it lives, the records run in its
    // destructor (last handed over, first run; a record may hand over more)
    class DeferredDestroyOwner {
    public:
        SGCL_API DeferredDestroyOwner() noexcept;
        DeferredDestroyOwner(const DeferredDestroyOwner&) = delete;
        DeferredDestroyOwner& operator=(const DeferredDestroyOwner&) = delete;
        SGCL_API ~DeferredDestroyOwner();

        // The record linked in front of the list (d is left null)
        SGCL_API void push(tracked_ptr<DeferredDestroy>& d) noexcept;

    private:
        tracked_ptr<DeferredDestroy> _head;
        unsigned _depth;
    };

    // The owner of this thread's work list, or null
    SGCL_API extern thread_local constinit DeferredDestroyOwner* deferred_destroy_owner;

    // A container without a detach for a sweeping thread: past the depth
    // there it destroys in place
    struct NoSweepDetach {
        void operator()(auto&) const noexcept {}
    };

    // Past the depth: handed over to the owner, or the owner made here; on
    // a sweeping thread the storage moved by sweep_detach, without the
    // barrier, or for a container without one the elements now, as before
    template<class S, void (*Destroy)(S&) noexcept, class Now, class Detach, class SweepDetach>
    SGCL_NOINLINE void destroy_past_depth(Now& now, Detach& detach, SweepDetach& sweep_detach) noexcept {
        if constexpr(std::is_same_v<SweepDetach, NoSweepDetach>) {
            if (sweeping) {
                now();
                return;
            }
        }
        if (auto owner = deferred_destroy_owner) {
            auto record = make_tracked<DeferredStorage<S, Destroy>>();
            record->run = &DeferredStorage<S, Destroy>::run_storage;
            if (sweeping) {
                sweep_detach(record->storage);
            } else {
                detach(record->storage);
            }
            tracked_ptr<DeferredDestroy> d(std::move(record));
            owner->push(d);
        } else {
            DeferredDestroyOwner own;   // runs the records in its destructor
            now();
        }
    }

    // The elements of a container destroyed: now() destroys them in place;
    // past the depth detach(S&) moves the storage into S (the container
    // left as now() leaves it, empty) and Destroy(S&) destroys them later;
    // sweep_detach(S&) does what detach does on a sweeping thread, with
    // the words moved without the barrier.
    template<class S, void (*Destroy)(S&) noexcept, class Now, class Detach, class SweepDetach = NoSweepDetach>
    SGCL_INLINE_HOT void destroy_nested(Now&& now, Detach&& detach, SweepDetach&& sweep_detach = {}) noexcept {
        unsigned depth = nested_destroy_depth;
        if (depth < NestedDestroyDepth) [[likely]] {
            nested_destroy_depth = depth + 1;
            now();
            nested_destroy_depth = depth;
        } else {
            destroy_past_depth<S, Destroy>(now, detach, sweep_detach);
        }
    }
}
