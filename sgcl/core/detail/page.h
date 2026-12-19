//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/array_base.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>   // std::destroy
#include <type_traits>

namespace sgcl::inline v1::detail {
    struct alignas(config::cache_line_size) Page {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(Page) == 384);
            static_assert(alignof(Page) == 128);
            static_assert(offsetof(Page, metadata) == 0);
            static_assert(offsetof(Page, data) == 8);
            static_assert(offsetof(Page, multiplier) == 16);
            static_assert(offsetof(Page, object_size) == 24);
            static_assert(offsetof(Page, object_count) == 32);
            static_assert(offsetof(Page, is_array) == 36);
            static_assert(offsetof(Page, is_root_holder) == 37);
            static_assert(offsetof(Page, flags_ptr) == 40);
            static_assert(offsetof(Page, page_count) == 48);
            static_assert(offsetof(Page, state_updated) == 56);
            static_assert(offsetof(Page, on_empty_list) == 57);
            static_assert(offsetof(Page, owned) == 58);
            static_assert(offsetof(Page, unused_counter_gc) == 128);
            static_assert(offsetof(Page, reachable) == 132);
            static_assert(offsetof(Page, unreachable) == 133);
            static_assert(offsetof(Page, retire) == 134);
            static_assert(offsetof(Page, unmarked) == 135);
            static_assert(offsetof(Page, is_used) == 136);
            static_assert(offsetof(Page, all_free) == 137);
            static_assert(offsetof(Page, carried) == 138);
            static_assert(offsetof(Page, unused_occur) == 139);
            static_assert(offsetof(Page, unissued) == 140);
            static_assert(offsetof(Page, next_empty) == 144);
            static_assert(offsetof(Page, next) == 152);
            static_assert(offsetof(Page, object_created) == 256);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        template<class T>
        using Info = TypeInfo<T>;

        using Flag = uint64_t;
        static constexpr unsigned FlagBitCount = sizeof(Flag) * 8;

        // The collector's bits, one word of each per 64 slots. The free
        // bitmap of the allocator (free_bits) is an array of its own behind
        // them: the owning mutator writes it while it allocates, and on
        // these lines only the collector writes.
        struct Flags {
            Flag registered = {0};
            Flag reachable = {0};
            Flag marked = {0};
        };

        // The header lives outside its page: `data` is the first byte of the
        // page (or of the page range of a large object) in the heap. The
        // template only finds the type's metadata; the header is built out
        // of line from it, once for every type (a constructor per type was
        // ~850 bytes of code each, 99 KB in a program of 117 managed types;
        // it runs once per page, off the allocation's fast path).
        template<class T>
        SGCL_INLINE_HOT Page(T* data) noexcept
        : Page(&Info<T>::private_metadata(), (uintptr_t)data) {
        }

        SGCL_API SGCL_NOINLINE Page(Metadata* metadata, uintptr_t data) noexcept;

        // Every slot free: a fresh page, or the rebuild in the collector.
        SGCL_API void set_all_free() noexcept;

        // Slot allocation bitmap, a word per Flags word: bit set = slot free.
        // Written by the owning mutator only (owned == true); the collector
        // rebuilds it from the states before handing the page to the
        // per-type buffer.
        SGCL_INLINE_HOT Flag* free_bits() const noexcept {
            return (Flag*)(flags() + flags_count());
        }

        // One bit per Flags word: set when that word has a free slot.
        SGCL_INLINE_HOT uint64_t* summary() const noexcept {
            return (uint64_t*)(free_bits() + flags_count());
        }

        SGCL_INLINE_HOT unsigned summary_count() const noexcept {   // words of the summary
            return (flags_count() + 63) / 64;
        }

        SGCL_INLINE_HOT ~Page() noexcept {
            if constexpr(!std::is_trivially_destructible_v<std::atomic<State>>) {
                auto states = this->states();
                std::destroy(states, states + metadata->object_count);
            }
        }

        // What follows the header (page_info.h: HeaderSize): the states, one
        // byte per slot, then the Flags, the free bitmap and its summary
        SGCL_INLINE_HOT std::atomic<State>* states() const noexcept {
            return (std::atomic<State>*)(this + 1);
        }

        SGCL_INLINE_HOT Flags* flags() const noexcept {
            return flags_ptr;
        }

        SGCL_INLINE_HOT unsigned flags_count() const noexcept {
            return (object_count + FlagBitCount - 1) / FlagBitCount;
        }

        // Start of a cycle. A full cycle forgets every mark; a young cycle
        // keeps them (an object marked once stays marked until the next full
        // cycle).
        SGCL_API void clear_flags(bool full) noexcept;

        // Card marking for the young cycles. A pointer stored into an object
        // stamps the card of the object's page with the current epoch (a
        // cycle number the collector advances at the start of every cycle;
        // heap.h: stamp_card). A young cycle retraces the objects of every
        // page stamped with the previous epoch or the current one, so that a
        // pointer from an already marked object to a young one is followed
        // although the marked object is not traced again. The collector
        // never clears a stamp, it only advances the epoch: no store from a
        // mutator can be lost to a clear. Pointers held on the stacks need
        // no card: the stacks are scanned every cycle.
        SGCL_INLINE_HOT static void mark_card(const void* location) noexcept {
            if constexpr(!config::generational) {
                return;
            }
            // Fast path for the stack: a location within config::chunk_size of the
            // stack pointer is not an object, because the heap's range keeps a
            // guard chunk at both ends (heap.h). No memory is read; without
            // it a copy onto the stack pays the card's reads (1.34 to 1.69
            // ns measured). A location farther up a stack stamps a card
            // nothing reads (heap.h: card_of covers every address).
            if (_near_stack(location)) {
                return;
            }
            Heap::mark_card(location);
        }

        // Whether `location` is within config::chunk_size of the stack
        // pointer, read from the register (os.h: stack_pointer). The address
        // of a local stood for it before: inlined into a coroutine, the
        // local lay in the coroutine's frame, a managed object, whenever
        // clang kept it there; every slot within a chunk of that frame lost
        // its card, and a young object stored into an old one there was
        // swept by the next young cycle (study-g7-crash, 2026-10-18)
        SGCL_INLINE_HOT static bool _near_stack(const void* location) noexcept {
            auto distance = (intptr_t)((uintptr_t)location - os::stack_pointer());
            return (uintptr_t)(distance + (intptr_t)config::chunk_size) < 2 * config::chunk_size;
        }

        // The page (or its range) holds a pointer stored during the epoch
        // before `e` or later.
        SGCL_INLINE_HOT bool dirty_since(uint32_t e) const noexcept {
            return Heap::dirty_since_last((const void*)data, page_count, e);
        }

        // The Flags word of slot i, and its bit in the word
        SGCL_INLINE_HOT static constexpr unsigned flag_index_of(unsigned i) noexcept {
            return i / FlagBitCount;
        }

        SGCL_INLINE_HOT static constexpr Flag flag_mask_of(unsigned i) noexcept {
            return Flag(1) << (i % FlagBitCount);
        }

        // The slot of an address in the page (an interior one too): a
        // multiply by the reciprocal of the object size, no division
        SGCL_INLINE_HOT unsigned index_of(const void* p) noexcept {
            assert(p != nullptr);
            return ((uintptr_t)p - data) * multiplier >> 32;
        }

        SGCL_INLINE_HOT void* pointer_of(unsigned index) noexcept {
            return (void*)(data + index * object_size);
        }

        // The header of the page an address of the heap is in (heap.h)
        SGCL_INLINE_HOT static Page* page_of(const void* p) noexcept {
            assert(p != nullptr);
            return Heap::page_of(p);
        }

        // Headers live in a per-type slab; never `delete` one.
        SGCL_INLINE_HOT static void release(Page* page) noexcept {
            auto slab = page->metadata->header_slab;
            page->~Page();
            slab->free(page);
        }

        // The headers of `pages` back to their slabs, a lock per run of
        // headers of one slab instead of one per header: the collector
        // gives back the headers of every page a cycle emptied, while the
        // mutators take headers from the same slabs (measured: a lock per
        // header, contended, was 14% of the collector's time with eight
        // threads allocating garbage)
        SGCL_API static void release_all(Page* const* pages, size_t count) noexcept;

        SGCL_INLINE_HOT size_t data_size() const noexcept {   // the page, or the range of a large object
            return page_count * config::page_size;
        }

        // The type's metadata, and the object's first byte, of any address
        // into a managed object
        SGCL_INLINE_HOT static Metadata& metadata_of(const void* p) noexcept {
            assert(p != nullptr);
            auto page = Page::page_of(p);
            return *page->metadata;
        }

        SGCL_INLINE_HOT static void* base_address_of(const void* p) noexcept {
            assert(p != nullptr);
            auto page = page_of(p);
            auto index = page->index_of(p);
            return page->pointer_of(index);
        }

        // The state of the object at p: UniqueLock or BadAlloc from the
        // makers (the page's object_created raised for the registration),
        // Reachable from the write barrier, Destroyed from a unique_ptr's
        // deleter and from a container's erase (slot.h). The write
        // barrier reads the state relaxed, weak_ptr::lock()'s too: lock()
        // takes the ordinary barrier since the weak phase blocks a cell
        // and no lock() writes one (weak_ptr.h: lock; DESIGN 1393)
        template<State S>
        static void set_state(const void* p) noexcept {
            assert(p != nullptr);
            auto page = Page::page_of(p);
            auto index = page->index_of(p);
            auto &state = page->states()[index];
            if constexpr(S == State::UniqueLock
                      || S == State::BadAlloc) {
                state.store(S, std::memory_order_relaxed);
                page->object_created.store(true, std::memory_order_release);
            } else if constexpr(S == State::Reachable) {
                // Write barrier: Reachable with the parity of the current
                // epoch. Both stores are conditional: the states line is
                // shared by 64 objects and the flag by a whole page, so an
                // unconditional store from every thread copying a pointer to
                // the same page keeps those lines bouncing between cores. A
                // skipped flag store only delays the collector's look at an
                // already reachable object by a cycle, never its safety:
                // a skip on a state already current is covered by the
                // barrier that stored it, and the barrier that stores a
                // state looks at the flag again in its slow path, ordered
                // after the store (_set_reachable_slow).
                // Two hot paths: a copy of a pointer to an object whose
                // state is current (the first test), and to one still
                // Fresh, made since the last cycle (the second test, taken
                // for every young object). The store is once per object
                // per cycle. Nothing else in here: an expression the
                // compiler hoists ahead of the tests costs every copy
                // (measured: a select with four operations, 1.4 -> 2.1 ns),
                // which is why the transition out of UniqueLock is not
                // here but in set_state_released, the barrier of the paths
                // that release an object from its unique_ptr; a unique
                // object never reaches this one.
                auto wanted = reachable_state();
                auto old = state.load(std::memory_order_relaxed);
                assert(!is_unique_state(old) && "an object leaves its unique_ptr through store_released, never through this barrier");
                assert(old != State::Destroyed && "sgcl: a pointer to a destroyed object (an erased container element, the object of a deleted unique_ptr) was stored: a use after destruction");
                if (old != wanted) [[unlikely]] {
                    if (old != State(wanted | State::Fresh)) {
                        _set_reachable_slow(page, state);
                    }
                }
                if (!page->state_updated.load(std::memory_order_relaxed)) {
                    page->state_updated.store(true, std::memory_order_release);
                }
            } else {
                state.store(S, std::memory_order_release);
            }
        }

        // The tests of the barrier above and of mark_card, without a call
        // and without a store but the flag's: true when the target's state
        // is current (or Fresh) and the card of `location` is stamped. For
        // the constructors of tracked_ptr (pointer.h: the Registering
        // constructor), which go out of line once for every slow case
        static bool barrier_current(const void* p, const void* location) noexcept {
            auto page = Page::page_of(p);
            auto& state = page->states()[page->index_of(p)];
            auto wanted = reachable_state();
            auto old = state.load(std::memory_order_relaxed);
            if (old != wanted && old != State(wanted | State::Fresh)) [[unlikely]] {
                return false;
            }
            if (!page->state_updated.load(std::memory_order_relaxed)) {
                page->state_updated.store(true, std::memory_order_release);
            }
            if constexpr(config::generational) {
                if (!_near_stack(location)) {
                    return Heap::card_current(location);
                }
            }
            return true;
        }

        // The slow path of the barrier above, out of line (inline, its
        // code cost the fast path half a nanosecond): the store in a
        // region, with the epoch read again behind its fence (types.h:
        // BarrierRegion), since a thread preempted here across the flip
        // stored the old parity after the cycle's passes.
        //   The store and the look at the page's flag are seq_cst, a
        // Dekker pair with the registration, which lowers the flag
        // (collector.h: _register_page) and then reads the states behind
        // a seq_cst fence (the pass over all of them at the start of the
        // marking): either that pass sees this state, or this load sees
        // the flag lowered and raises it, and the later passes look at
        // the page. With a relaxed store and load, a flag read up from
        // before the registration could skip the raise of a state the
        // pass did not see: the object then marked by nothing, swept
        // while held. Once per object per cycle (stlr and ldar on arm64,
        // an xchg on x86); the fast path above is unchanged.
        SGCL_API SGCL_NOINLINE static void _set_reachable_slow(Page* page, std::atomic<State>& state) noexcept;

        // The write barrier of an object released from its unique_ptr
        // (detail/pointer.h: the Released constructor, store_released;
        // rb_tree.h: _insert_at), on a word no other thread reads meanwhile
        // (an atomic is given only an object released already: DESIGN
        // 1377), in two states around the word and the card. First
        // Releasing, with the parity the allocator read (unique_state): a
        // root in either
        // parity, as UniqueLock is, from the registration on (collector.h:
        // _register_page queues the roots by state it finds) and in every
        // states pass. Then, once the word and the card are stored, the
        // released state: Reachable with the current parity and Fresh, the
        // state of an object made after the flip that the cycle leaves
        // alone (collector.h: _register_page), unless the allocation's
        // parity is not the current one: the object was allocated before
        // the flip, or with an epoch the thread had not seen yet, and the
        // stores of its constructor may have read the old epoch, so it gets
        // the current state without Fresh: registered by the cycle like any
        // object made before the flip, reachable by state should the
        // thread's stack have been scanned already. A release store: the
        // collector that reads this state has the word and the card.
        //   Why two states: a thread preempted between its read of the
        // epoch and the store, across the flip, stored the old parity,
        // which no pass takes for a root, and with the word not stored
        // yet the object was reachable through nothing the cycle read
        // (measured on the stepper's gates). In Releasing until the word
        // is in, the object is a root of the registration or of the pass
        // whichever the stale store comes after, and marked objects are
        // not swept; a stale state that lands before the registration has
        // the word and the card in front of it. No fence and no word of
        // the thread: the byte the release stores anyway, stored twice.
        // The slot found once for the two states (page_of and index_of, a
        // table load and a multiply: found twice, the release cost the
        // allocation benchmark 7%)
        struct Release {
            Page* page;
            std::atomic<State>* state;
            State parity;   // the allocation's
        };

        static Release set_state_releasing(const void* p) noexcept {
            assert(p != nullptr);
            auto page = Page::page_of(p);
            auto& state = page->states()[page->index_of(p)];
            auto old = state.load(std::memory_order_relaxed);
            assert(is_unique_state(old));
            auto parity = State(old & State::Parity);
            state.store(State(State::Releasing | parity), std::memory_order_relaxed);
            return {page, &state, parity};
        }

        // The flag here is not the Dekker pair of the reachable barrier's
        // slow path (_set_reachable_slow): the release store and the
        // relaxed look are enough, since no pass needs the flag to find a
        // released object. A registration that reads UniqueLock or
        // Releasing queues the object as a root (collector.h:
        // _register_page); one that reads the released state registers it
        // and the pass over all the states reads that state again; an
        // object registered by an earlier cycle is a root or current in
        // whatever that pass reads, since nothing but an allocation makes
        // an object unique; an unregistered one is not swept, and
        // _register_late raises the flag itself for the ones it registers.
        // What the flag does here is the retire (Page::retire): a raise
        // skipped on a flag read up from before the registration leaves a
        // state of this parity unretired, and a dead object lives one
        // cycle longer, till the parity turns. A seq_cst pair would cost
        // every release from a unique_ptr (make_tracked): not worth it.
        SGCL_INLINE_HOT static void set_state_released(const Release& r) noexcept {
            auto wanted = reachable_state();
            r.state->store((r.parity ^ wanted) & State::Parity ? wanted : State(wanted | State::Fresh), std::memory_order_release);
            if (!r.page->state_updated.load(std::memory_order_relaxed)) {
                r.page->state_updated.store(true, std::memory_order_release);
            }
        }

        // The state of the object at p, as it is now
        SGCL_INLINE_HOT static State state_of(const void* p) noexcept {
            assert(p != nullptr);
            auto page = Page::page_of(p);
            return page->states()[page->index_of(p)].load(std::memory_order_acquire);
        }

        // The object dies in the sweep in progress: registered and not
        // marked by the cycle. Meaningful on a sweeping thread only
        // (thread.h: sweeping), where the flags are frozen until every run
        // of the sweep is done; during marking the bit is transient.
        SGCL_API static bool dying(const void* p) noexcept;

        // `p` points into a created object of the managed heap (a base
        // subobject, a member, the object itself), not into a buffer: the
        // target a tracked_ptr may be made from a raw pointer (tracked_ptr.h).
        // A mutator's test, on a thread that may not have made the heap:
        // the range read with acquire (heap.h: HeapGlobals).
        SGCL_INLINE_HOT static bool is_object(const void* p) noexcept {
            auto page = Heap::page_of_checked_acquire(p);
            if (!page || page->is_array) {
                return false;
            }
            auto index = page->index_of(p);
            return index < page->object_count && !(page->states()[index].load(std::memory_order_acquire) & State::FreeMask);
        }

#if !defined(NDEBUG)
        // `p` is the start of a created array of the managed heap: the
        // address of its first element, the one word a container or a
        // string holds its buffer by (collector.h: _is_array_start): what
        // the assertion of the OnRegisteredThread constructor (tracked_ptr.h)
        // takes beside an object, for a word loaded under a hazard pointer
        // or a handle's own word. Debug only (DESIGN 673).
        SGCL_INLINE_HOT static bool is_array_start(const void* p) noexcept {
            auto page = Heap::page_of_checked_acquire(p);
            if (!page || !page->is_array) {
                return false;
            }
            auto index = page->index_of(p);
            return index < page->object_count && (uintptr_t)p == (uintptr_t)page->pointer_of(index) + sizeof(ArrayBase)
                && !(page->states()[index].load(std::memory_order_acquire) & State::FreeMask);
        }
#endif

        // Whether a unique_ptr owns the object at p (the debug assertions:
        // no tracked_ptr or weak_ptr may address it)
        SGCL_INLINE_HOT static bool is_unique(const void* p) noexcept {
            assert(p != nullptr);
            auto page = Page::page_of(p);
            auto index = page->index_of(p);
            auto &state = page->states()[index];
            return is_unique_state(state.load(std::memory_order_acquire));
        }

        // The header is three lines of config::cache_line_size, one per
        // writer. The first holds what every barrier reads, on any thread
        // (data, multiplier, state_updated, which it stores once per cycle at
        // most), and the flags written once per page (owned, on_empty_list);
        // the second what the collector writes while it works (its lists, the
        // page's marks); the third object_created, which the allocating thread
        // stores on every allocation. On the first line, that store and
        // another thread's barriers on objects of the page took the line from
        // each other per object (a producer allocating and a consumer
        // receiving through spsc_queue: 33 -> 57 ns per element, DESIGN 456).
        // The states follow at sizeof(Page), on lines of their own, so that a
        // collector's write to the header never invalidates the line a
        // barrier is storing a state into.
        Metadata* const metadata;
        const uintptr_t data;
        const uint64_t multiplier;
        // copies of the metadata's constants the passes read at every slot
        // (index_of, pointer_of, flags): on this line, one hop less
        const size_t object_size;
        const uint32_t object_count;
        const bool is_array;
        const bool is_root_holder;   // a page of SharedHolders or of blocks of cells: a word naming one is data (metadata.h)
        Flags* const flags_ptr;
        size_t page_count = 1;   // > 1 for objects larger than a page
        std::atomic_bool state_updated = {false};
        std::atomic_bool on_empty_list = {false};
        // true while a pool allocator hands out slots from the page: then only
        // it touches the free bitmap, and the collector leaves the page alone.
        // Pages of large objects are never owned.
        std::atomic_bool owned = {false};

        // The state the barrier sets in the current epoch, and the collector
        // takes for reachable in the current cycle. A read of it just
        // before the flip followed by a store after it leaves the old
        // parity: harmless for an object that existed before the flip,
        // which the cycle registers and traces, and harmless for one made
        // after it, whose registration the allocation's parity decides
        // (unique_state, set_state<Reachable>).
        // The fast path's premise (DESIGN 345, 1279): this read is relaxed
        // and no fence stands between it and the word the barrier's caller
        // has just stored. A word still in the thread's store buffer when
        // the collector scans is excluded by time, not by the memory model:
        // between its flip and its scan the collector waits for the
        // barriers and registers the cycle's threads, pages and objects,
        // far longer than a store buffer needs to drain. No checker of a
        // memory model proves it and no run hits it: a deliberate premise
        // of the engine, not an open question.
        SGCL_INLINE_HOT static State reachable_state() noexcept {
            return Heap::globals.current_reachable.load(std::memory_order_relaxed);
        }

        // The same inside a barrier's region (types.h: BarrierRegion):
        // seq_cst, the load of the Dekker pair with the region's raise
        SGCL_INLINE_HOT static State reachable_state_in_region() noexcept {
            return Heap::globals.current_reachable.load(std::memory_order_seq_cst);
        }

        // The state a slot is handed out in: UniqueLock with the parity of
        // the epoch as this thread sees it, read with acquire so that the
        // flip (a release) is ordered before everything the object's
        // creator publishes it with, and a thread that got the object from
        // there reads the new epoch in its stores (set_state<Reachable>).
        SGCL_INLINE_HOT static State unique_state() noexcept {
            return State(State::UniqueLock | (Heap::globals.current_reachable.load(std::memory_order_acquire) & State::Parity));
        }

        SGCL_INLINE_HOT static bool is_unique_state(State s) noexcept {   // UniqueLock of either parity
            return State(s & ~State::Parity) == State::UniqueLock;
        }

        SGCL_INLINE_HOT static void flip_epoch(uint32_t e) noexcept {
            Heap::globals.epoch.store(e, std::memory_order_relaxed);
            Heap::set_epoch(e);
            Heap::globals.current_reachable.store(State(State::Reachable | ((e & 1) << 6)), std::memory_order_release);
            if constexpr(config::stack_sp != 0) {
                // after current_reachable: a thread that reads this epoch reads the new state in its barriers (heap.h: record_stack)
                Heap::globals.stack_epoch.store(Heap::globals.stack_epoch.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            }
        }

        // slots freed by the collector since the page was last handed out
        alignas(config::cache_line_size) uint32_t unused_counter_gc = {0};   // at most the objects of one page: 65536 for one-byte objects, which a 16-bit counter wrapped to 0, and the page was never released
        // The marking's listing of the page: 0 not listed, Listed (for the
        // pass, by the roots), else the number of the marking thread that
        // holds it (collector.h: Marker::id, _mark_page)
        static constexpr uint8_t Listed = 255;
        uint8_t reachable = {0};
        bool unreachable = {false};
        uint8_t retire = {0};   // collector: the sweeps after which the states of the other parity are retired, 2 where state_updated is lowered (the registration) and counted down by each retire (_retire_states)
        // Collector: the page may hold registered slots that are not marked
        // (registered & ~marked somewhere in its flags): raised by the
        // registration (new objects, the marks cleared by a full cycle),
        // lowered by the states pass that finds none and by the fold after
        // the sweep. A young cycle's pass over all the pages reads only the
        // header of a page without (collector.h: _update_page_marks).
        bool unmarked = {true};
        bool is_used = {true};
        // result of the last rebuild of the free bitmap (object_pool_allocator_base.h)
        bool all_free = {false};
        // Collector: on its list of the pages to look at again at the next
        // release, found owned or on an empty list after a sweep emptied
        // slots of it (collector.h: _release_unused_pages)
        bool carried = {false};
        std::atomic_bool unused_occur = {true};
        // The free slots of its bitmap when its last owner let it go with
        // slots never handed out (a thread's exit: ~ObjectPoolAllocatorBase,
        // DESIGN 602); 0 for a page given up full (_refill), and set to 0
        // by every rebuild of the bitmap. Counted with unused_counter_gc
        // by the release (collector.cpp: unused_slots): the sweep counts
        // only the slots it freed, and a page let go with 818 of its 819
        // slots never issued never reached half and was lost. Its own
        // field, not unused_counter_gc: the sweep adds to that one without
        // an atomic. Stored by the owner before its release store of
        // `owned` = false, read by the collector after an acquire load of
        // `owned` that saw false (the padding before next_empty: the
        // header's size is the same)
        std::atomic<uint32_t> unissued = {0};
        Page* next_empty = {nullptr};   // the lists of empty pages: a type's, then its allocators' buffer
        Page* next = {nullptr};         // the list a thread publishes its new pages on (thread.h: Data::pages)

        // Raised by every allocation from the page (object_pool_allocator_base.h,
        // object_allocator.h), lowered by the registration (collector.h:
        // _register_page): a line of its own, away from the barriers' and
        // the collector's
        alignas(config::cache_line_size) std::atomic_bool object_created = {false};
    };
    static_assert(sizeof(Page) == 3 * config::cache_line_size, "the page header is three lines of config::cache_line_size; the states follow it");

#if defined(SGCL_TSAN)
    // types.h: SGCL_TSAN_DROP. The key of the object a dropped value points
    // into (an interior pointer too: a member, an element of a buffer, as
    // index_of and pointer_of find it); a value outside the heap keeps
    // nothing. The header's constants are read hidden, as the collector's
    // reads are: a word may have come by a relaxed load (an atomic's), and
    // nothing the sanitizer sees orders the header's construction in its
    // slab slot before this thread's read.

#endif
}
