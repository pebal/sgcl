//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail {
    using RawPointer = std::atomic<void*>;

    template<size_t>
    struct Array;
    struct ArrayBase;
    struct ArrayMetadata;
    struct ChildPointers;
    class  Collector;
    struct Counter;
    class  Heap;
    template<class>
    struct Conservative;
    struct FrameWord;
    template<class>
    struct MayContainTracked;
    template<class>
    class  Maker;
    class  MemoryCounters;
    struct Metadata;
    template<class>
    class  ObjectAllocator;
    class  ObjectAllocatorBase;
    template<class>
    class  ObjectPoolAllocator;
    class  ObjectPoolAllocatorBase;
    struct Page;
    class  PageAllocator;
    template<class>
    struct PageInfo;
    class  Pointer;
    template <class>
    class  RootContainerAllocator;
    class  Thread;
    class  Tracked;
    template<class>
    struct TypeInfo;
    struct UniqueDeleter;
    struct WeakCell;
    struct CellBlock;

    // The state of a slot. Reachable carries the parity of the epoch the
    // barrier read when it set it (Page::reachable_state): the state of the
    // current parity says "reachable in this cycle", the other parity says
    // nothing, as Used does. Nothing demotes a state: a cycle begins with a
    // flip of the epoch, one atomic store, and every state set before it is
    // out of date at once. Fresh marks an object handed to its first
    // tracked_ptr and not registered yet; with the current parity it says
    // "created after the flip", and the cycle leaves such an object alone
    // (page.h: set_state, collector.h: _register_page). UniqueReleased is
    // the state of a block of cells (cell_block.h) its allocator has let
    // go of: a root still, freed by the collector once every word of the
    // block is free (collector.h: _release_cell_blocks), the way Destroyed
    // is freed without a condition.
    enum State : uint8_t {
        Used = 0,
        Reachable = 1,
        UniqueLock = 2,
        Destroyed = 4,
        UniqueReleased = UniqueLock | Destroyed,
        Releasing = UniqueLock | Reachable,   // with Parity, the allocation's: leaving its unique_ptr, the word and the card not stored yet; a root in either parity, like UniqueLock (page.h: set_state_releasing)
        BadAlloc = 8,
        Reserved = 16,
        Unused = 32,
        Parity = 64,        // with Reachable: the epoch's parity; with UniqueLock: the parity read at the allocation (page.h: unique_state)
        Fresh = 128,        // with Reachable: made tracked in the epoch of its parity, not registered yet
        Unreachable = Used,
        CreatedMask = 15,
        FreeMask = Reserved | Unused
    };

    // The tag of a Pointer built as a word alone, without the barrier
    // (tracked_ptr's store with barrier::off): the copy of an immutable
    // node, its source shaded once afterwards
    struct unshaded_t {};
    inline constexpr unshaded_t unshaded;

    // The tag of a null tracked_ptr made without the thread's
    // registration (slice without an owner): a null roots nothing, so
    // the stack it lies on need not be known to the collector yet
    struct unregistered_t {};
    inline constexpr unregistered_t unregistered;

    void collector_init() noexcept;
    SGCL_API Collector& collector_instance() noexcept;
    SGCL_API void terminate_collector() noexcept;
    Thread& current_thread() noexcept;
    void ensure_thread_registered() noexcept;

    // The head of a registered thread's Thread (thread.h), what the
    // barriers need of it: the word of its Data (in_barrier) that their
    // slow paths raise while they store what they derived from the epoch;
    // a dead word once the thread has exited (~Thread). One thread_local
    // for the pointer, the same one the pointers' paths read to see the
    // thread registered: a thread_local of its own for the word cost the
    // released path a second lookup, two nanoseconds on macOS.
    struct ThreadHead {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(ThreadHead) == 8);
            static_assert(alignof(ThreadHead) == 8);
            static_assert(offsetof(ThreadHead, barrier_word) == 0);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        std::atomic<uint32_t>* barrier_word = nullptr;
    };
    SGCL_API extern thread_local constinit ThreadHead* current_thread_ptr;

    // A tracked word overwritten or destroyed may drop the last pointer to
    // an object, which the collector may then find unreferenced and destroy
    // on its own thread. The engine orders the drop before the destructor
    // only by the stack scan or the marking that reads the word after the
    // store and by the fences of the cycle, which the thread sanitizer does
    // not see (the reads are hidden: os.h, load_word). In a TSan build this
    // thread's history is released here on the dropped OBJECT (its key,
    // tsan::key: an address of the reserved range beyond the heap's end
    // guard at the object's offset, outside every object, so no atomic or
    // mutex of the object shares its sync object), the old value read only
    // in that build
    // (src/core/detail/page.cpp: tsan::drop), and the collector acquires, before it sweeps, the
    // keys of the garbage the sweep runs code on: the objects of types with
    // a destructor and the buffers whose elements hold tracked words
    // (collector.h: _tsan_acquire_dropped).
    // Asserted, in the sanitizer's eyes: a destructor the collector runs
    // comes after every drop of a word that pointed to such an object of
    // its cycle's garbage (all of them, not only its own object's: an object
    // reachable only through other garbage was never dropped by a word
    // store). Not asserted: the drop of an object of plain data (an int, a
    // string's characters) or of one that is not garbage orders nothing, for
    // the collector or anyone after it; a thread's write before such a drop
    // and another thread's read after a collection still race unless they
    // synchronized otherwise (tests/core/engine_exit.cpp: the drop_mask case).
    // What the collector acquires for a destructor it carries on, as any
    // thread does: a force_collect that waits for the cycle and the threads
    // that take pages from it are after those drops too (a sanitizer fiber
    // per destructor kept them out, but the fiber shares the thread's stack,
    // its thread_locals and the engine's state with it, and a destructor's
    // effects would be ordered for nobody after the cycle: tried 2026-10-12,
    // 35 false reports in tests_core). The sync objects of the swept slots
    // are dropped in the sweep's fold (collector.h: _tsan_forget). Without
    // the annotation a thread that wrote an object, dropped it and allocated
    // nothing after raced in the sanitizer's eyes with the object's
    // destructor (codec's ImageState, compress's 7z WriterState,
    // 2026-10-12); a first form, which released the thread's history on its
    // own word at every drop and acquired every thread's word, ordered
    // everything any thread did before any drop for the collector and all
    // after it. Nothing outside a TSan build (os.h): the macro drops its
    // argument unevaluated.
#if defined(SGCL_TSAN)
    namespace tsan {
        // The address an object's drops release on: the object's base
        // moved past the heap into the reserved range of the keys
        // (src/core/detail/heap.cpp: Heap::Heap), never committed nor
        // touched, an address no atomic of any object takes (the object's
        // byte 1 was until 2026-10-14: an atomic<char> or atomic<bool> there
        // shared the sync object, and its acquire loads took the drops)
        SGCL_NO_SANITIZE SGCL_API void* key(const void* base) noexcept;   // src/core/detail/heap.cpp
        SGCL_NO_SANITIZE SGCL_API void drop(const void* old) noexcept;   // src/core/detail/page.cpp
    }
#define SGCL_TSAN_DROP(old) ::sgcl::detail::tsan::drop(old)
#else
#define SGCL_TSAN_DROP(old) ((void)0)
#endif

    // Before a store that may drop the last reference to an object with an
    // order weaker than release (a relaxed or volatile null, a relaxed
    // store or a compare-exchange whose success is weaker than release over
    // a target): the thread's earlier reads and writes stay before it in the
    // compiled code, so none of them can reach an object the collector found
    // unreferenced through this very drop and reclaimed. A compiler barrier
    // only, no instruction (DESIGN 567): the hardware may still let the
    // collector see the null before those writes, which only makes it
    // reclaim earlier an object the thread has left; their visibility to the
    // destructor comes from the cycle (the whole marking) and the thread's
    // next release. One fence before a bulk drop, not one per word.
    SGCL_ALWAYS_INLINE void drop_fence() noexcept {
        std::atomic_signal_fence(std::memory_order_release);
    }

    // Prototype (proto-stack-sp): a thread's stack pointer and the 64-bit
    // epoch it read before sampling it (heap.h: record_stack), written by the
    // thread alone, the pointer first (relaxed) and the epoch after it
    // (release); the collector reads the epoch (acquire) and, when it is the
    // current cycle's, the pointer (collector.h: _mark_stack_roots). In the
    // thread's Data (thread.h), zero for a new thread: never current, since
    // the first flip makes the epoch 1.
    struct StackRecord {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(StackRecord) == 16);
            static_assert(alignof(StackRecord) == 8);
            static_assert(offsetof(StackRecord, sp) == 0);
            static_assert(offsetof(StackRecord, epoch) == 8);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        std::atomic<uintptr_t> sp = {0};
        std::atomic<uint64_t> epoch = {0};
    };

    // The epoch of a record published by a thread that blocks in the
    // library (park.h: park_call, DESIGN 598): read by the collector in any
    // cycle, the pointer beside it the bottom of the thread's live frames.
    // The 64-bit cycle number never reaches it.
    inline constexpr uint64_t StackParked = ~uint64_t(0);

    // A barrier's slow path, from the read of the epoch to the last store
    // derived from it (page.h: set_state<Reachable>, the released path of
    // pointer.h, heap.h: mark_card). While the word is raised the
    // collector, having flipped the epoch, waits before it registers,
    // scans and marks (collector.h: _wait_barriers): a thread preempted
    // between its read of the epoch and its store would otherwise land a
    // state of the old parity, which no pass takes for a root, or a card
    // the dirty pass has been through, after the cycle's passes, and an
    // object reachable only through that store was swept (measured on the
    // stepper's gates: an object released from its unique_ptr across the
    // flip, a pointer moved behind the marker, a card stamped late). The
    // raise and the read of the epoch are a Dekker pair with the flip:
    // either the collector sees the word raised and waits for the stores,
    // or the read of the epoch sees the new one. Both are seq_cst, the
    // raise a store and the read a load, and no fence: on arm64 that is
    // stlr and ldar, and a load-acquire is not reordered before an earlier
    // store-release (a fence between them, dmb ish, cost a quarter of the
    // allocation benchmark, since every object released from its
    // unique_ptr comes through here). The epoch is read inside the region
    // with a seq_cst load (page.h, heap.h). A count, not a flag, so that a
    // region opened inside another would keep the word raised until the
    // outer one ends; the released path has no region (it orders itself
    // with the Releasing state, page.h: Release).
    // A thread that is sweeping and not registered (thread.h:
    // ensure_thread_registered, which does not register it) raises a word
    // of its own that no collector reads: no flip comes while the sweep
    // runs, so there is no cycle for its region to hold off.
    SGCL_API extern thread_local constinit std::atomic<uint32_t> sweeping_barrier_word;
    struct BarrierRegion {
        std::atomic<uint32_t>* word;
        SGCL_INLINE_HOT BarrierRegion() noexcept {
            auto head = current_thread_ptr;
            if (!head) [[unlikely]] {
                ensure_thread_registered();
                head = current_thread_ptr;
                word = head ? head->barrier_word : &sweeping_barrier_word;
            } else {
                word = head->barrier_word;
            }
            word->store(word->load(std::memory_order_relaxed) + 1, std::memory_order_seq_cst);
        }
        SGCL_INLINE_HOT ~BarrierRegion() {
            word->store(word->load(std::memory_order_relaxed) - 1, std::memory_order_release);
            SGCL_TSAN_RELEASE(word);   // the thread's history, for the scan of its stack (collector.h: _mark_stack_roots)
        }
        BarrierRegion(const BarrierRegion&) = delete;
        BarrierRegion& operator=(const BarrierRegion&) = delete;
    };
    SGCL_API void waking_up_collector() noexcept;   // collector.h
    // full collection, waits for the cycle: the allocators' last resort
    // before out_of_managed_memory (heap.h)
    SGCL_API void collect_for_allocation() noexcept;
}
