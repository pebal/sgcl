//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/object_allocator.h>   // IWYU pragma: keep (the definitions that maker.h's instantiations of TypeInfo<T>::Allocator need, which the tool cannot see in a dependent name)
#include <sgcl/core/detail/object_allocator_base.h>
#include <sgcl/core/detail/object_pool_allocator.h>   // IWYU pragma: keep (the definitions that maker.h's instantiations of TypeInfo<T>::Allocator need, which the tool cannot see in a dependent name)
#include <sgcl/core/detail/object_pool_allocator_base.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/page_allocator.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/detail/types.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>

namespace sgcl::inline v1::detail {
    class Thread;
    // This thread's Thread, set by its constructor, null before: the one
    // thread-local of the hot paths (current_thread, the registration test
    // of every tracked_ptr constructor). A pointer with a constant
    // initializer and no destructor is read without the guard a
    // thread_local with a constructor carries; the Thread itself is a
    // function-local thread_local (current_thread), destroyed at thread
    // exit like before. Stays set after that: no re-registration from
    // thread_local destructors.
    SGCL_INLINE_HOT bool thread_registered() noexcept {
        return current_thread_ptr != nullptr;
    }
    // The stack of the thread, [begin, begin + size), set at registration
    // and zero before it: one thread-local for an address test without the
    // guard of current_thread() (ptr.h).
    struct ThreadStack {
        uintptr_t begin = 0;
        uintptr_t size = 0;
        SGCL_INLINE_HOT bool holds(const void* p) const noexcept {
            return (uintptr_t)p - begin < size;
        }
    };
    SGCL_API extern thread_local constinit ThreadStack thread_stack SGCL_VISIBLE;   // os.h: SGCL_VISIBLE
    // True on a thread while it sweeps garbage: the destructors it runs are
    // those of objects that die together with everything reachable only
    // from them, in no order (the containers: a container inside such an
    // object leaves its nodes to the sweep).
    SGCL_API extern thread_local constinit bool sweeping;
    // True on a thread while it holds a pause_guard (collector.h:
    // get_live_objects): no cycle runs until it lets go, so an allocation
    // of it at the memory ceiling does not ask for one (collect_for_allocation)
    SGCL_API extern thread_local constinit bool holding_pause;
    // Raised by the collector's thread and the helpers of its pool before
    // any work: a Thread made on them is collector_owned (Thread::Data)
    SGCL_API extern thread_local constinit bool collector_owned_thread;
    // Debug: called by the hazard protocol (atomic_word.h: _load, exchange;
    // weak_ptr::lock) on the thread doing it, with the address it holds
    // under the hazard, after the hazard is confirmed and before the
    // tracked_ptr is built (tests/core/hazard_window.cpp: the window held
    // open while the collector runs). The hook may null the address: the
    // operation then returns null (a test that found the object swept ends
    // without building a pointer to a free slot).
    using DebugHazardWindowHook = void (*)(void*& p) noexcept;
    // Declared and defined in every build (DESIGN 571 point 4: a Debug
    // program links against a Release library); only the call is Debug-only
    SGCL_API extern constinit std::atomic<DebugHazardWindowHook> debug_hazard_window_hook;
#if !defined(NDEBUG)

    template<class P>
    SGCL_INLINE_HOT void debug_hazard_window(P*& p) noexcept {
        if (auto hook = debug_hazard_window_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            void* q = const_cast<void*>(static_cast<const void*>(p));
            hook(q);
            p = static_cast<P*>(q);
        }
    }
#endif

    // Debug: called by weak_ptr::lock on the locking thread, with the
    // object's address, after the barrier of the pointer it built and
    // before its last read of the cell (DESIGN 1277; tests/core/
    // weak_lock.cpp: a lock that has raised its object's state, held
    // while the collector marks, tests or clears the cell)
    using DebugLockWindowHook = void (*)(const void* p) noexcept;
    // Declared and defined in every build, as the hooks above; only the
    // call is Debug-only
    SGCL_API extern constinit std::atomic<DebugLockWindowHook> debug_lock_window_hook;
#if !defined(NDEBUG)

    SGCL_INLINE_HOT void debug_lock_window(const void* p) noexcept {
        if (auto hook = debug_lock_window_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook(p);
        }
    }
#endif

    // Debug: called by an atomic's store (atomic_word.h: _store) on the
    // storing thread, with the value stored, after the word is published
    // and before the operation returns (tests/core/boundaries_atomics.cpp:
    // the source written in that window, as a collection that freed the
    // object holding it would leave it, and operator= still returns what
    // it stored: the source read once, at the call; DESIGN 1137)
    using DebugStoreWindowHook = void (*)(const void* stored) noexcept;
    // Declared and defined in every build, as the hook above; only the
    // call is Debug-only
    SGCL_API extern constinit std::atomic<DebugStoreWindowHook> debug_store_window_hook;
#if !defined(NDEBUG)

    SGCL_INLINE_HOT void debug_store_window(const void* p) noexcept {
        if (auto hook = debug_store_window_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook(p);
        }
    }
#endif

    // A registered thread: its allocators, one per type it has allocated,
    // its page cache, and the Data the collector reads (the stack range,
    // the hazard pointer, the pages it published), which outlives the
    // thread until the collector has picked it up. Made on the thread's
    // first contact with the library (register_thread), destroyed when
    // the thread exits.
    class Thread
    : public ThreadHead {
    public:
        // A line of its own: the hazard pointer is written at every atomic
        // operation of the thread, and the Data of two threads would
        // otherwise share a line.
        struct alignas(config::cache_line_size) Data {
            SGCL_INLINE_HOT Data(PageAllocator* p) noexcept
            : page_allocator(p) {
            }
            std::unique_ptr<PageAllocator> page_allocator;
            // The whole stack of the thread, [stack_begin, stack_end); the
            // collector scans its used pages for roots.
            uintptr_t stack_begin = 0;
            uintptr_t stack_end = 0;
            // The thread, for the diagnostics that name a stack (collector.h:
            // referrers): its std::thread::id as a word, written at the
            // registration and made the std::thread::id again where a
            // diagnostic reports it (src/core/detail/thread_id.h), so that
            // this header needs no <thread> (libc++'s brings the streams
            // and its formatter)
            uint64_t thread = 0;
            // Handshake at thread exit: the collector raises stack_scan for
            // the time it reads the stack and skips a thread that is exiting;
            // the thread raises exiting and waits for stack_scan to drop
            // before its stack goes away. Both sides use seq_cst so that at
            // least one of them sees the other's flag.
            std::atomic<bool> exiting = {false};
            std::atomic<bool> stack_scan = {false};
            std::atomic<bool> is_deleted = {false};
            // A thread of the collector (its own, a helper of the pool),
            // registered by an allocation of a destructor the sweep ran:
            // never a source of roots, its stack is not scanned (DESIGN 563, 576:
            // the sweep never overlaps a cycle, and nothing else it runs
            // holds a managed pointer). In the padding after the flags.
            bool collector_owned = false;
            Data* next = {nullptr};
            Data* next_registered = {nullptr};
            std::atomic<Page*> pages = {nullptr};   // mutator pushes, collector exchanges
            RawPointer hazard_pointer = {nullptr};
            // Raised by this thread inside a barrier's slow path (types.h:
            // BarrierRegion); the collector waits for it to drop after the
            // flip (collector.h: _wait_barriers)
            std::atomic<uint32_t> in_barrier = {0};
            // The stack pointer the thread recorded in a cycle, written at
            // its allocations (heap.h: record_stack), read by the collector
            // before it scans the stack (collector.h: _mark_stack_roots)
            StackRecord stack_record;
        };

        SGCL_API Thread();

        SGCL_API ~Thread() noexcept;

        // The thread's allocator for T (the pool's or the large objects',
        // by the size of T), made on first use. The lookup is inline (the fast path of every make_tracked): the
        // type's number, read without a guard, indexes this thread's array;
        // a null there (the type not numbered yet, or no allocator for it
        // on this thread) takes the cold path. A pool type's allocator is
        // the one class for every pool (object_pool_allocator_base.h).
        template<class T>
        auto& alocator() noexcept {
            using Allocator = typename TypeInfo<T>::Allocator;
            using Type = typename Allocator::ValueType;
            auto& record = TypeInfo<Type>::record;
            auto a = _allocators[record.slot.load(std::memory_order_relaxed)].get();
            if (!a) [[unlikely]] {
                if constexpr(Allocator::IsPoolAllocator::value) {
                    a = _make_type_allocator(record);
                } else {
                    a = _make_allocator<Allocator>();
                }
            }
            if constexpr(Allocator::IsPoolAllocator::value) {
                return static_cast<ObjectPoolAllocatorBase&>(*a);
            } else {
                return static_cast<Allocator&>(*a);
            }
        }

        // The allocator of a pool described by data (a size class:
        // string_data.h), numbered by its `slot` as a type is by the slot
        // of its record (the same lookup and the same rules, below), its
        // Metadata from `metadata()` on the thread's first use
        template<class MakeMetadata>
        SGCL_ALWAYS_INLINE ObjectPoolAllocatorBase& pool_allocator(std::atomic<unsigned>& slot, MakeMetadata&& metadata) noexcept {
            auto a = _allocators[slot.load(std::memory_order_relaxed)].get();
            if (!a) [[unlikely]] {
                a = _make_pool_allocator(slot, metadata());
            }
            return static_cast<ObjectPoolAllocatorBase&>(*a);
        }

        // Whether p is on this thread's stack: the location check of the
        // debug assertions
        SGCL_INLINE_HOT bool on_stack(const void* p) const noexcept {
            return (uintptr_t)p - _data->stack_begin < _data->stack_end - _data->stack_begin;
        }

        SGCL_INLINE_HOT uintptr_t stack_begin() const noexcept {
            return _data->stack_begin;
        }

        // The thread's stack record (prototype proto-stack-sp: the tests)
        SGCL_INLINE_HOT const StackRecord& stack_record() const noexcept {
            return _data->stack_record;
        }

        // seq_cst on purpose: the hazard protocol publishes the pointer and
        // then reads the atomic again, and the read must not be performed
        // before the publication is visible, so both sides are seq_cst
        // (weak_ptr::lock, atomic_word.h: _load): on x86 a plain store may
        // be overtaken by the load, and seq_cst makes it an xchg; on arm64
        // the store is stlr either way, and the load must be ldar, since
        // an acquire load is ldapr since ARMv8.3, which may pass the stlr.
        SGCL_INLINE_HOT void set_hazard_pointer(void* p) noexcept {
            _data->hazard_pointer.store(p, std::memory_order_seq_cst);
        }

        // The object is held by its tracked_ptr now (or was not taken)
        SGCL_INLINE_HOT void clear_hazard_pointer() noexcept {
            _data->hazard_pointer.store(nullptr, std::memory_order_release);
        }

        SGCL_API static constinit std::atomic<Data*> threads_data;
        SGCL_API static constinit std::atomic<uint32_t> dead_barrier_word;

    private:
        PageAllocator* const _page_allocator;
        std::array<std::unique_ptr<ObjectAllocatorBase>, config::max_types_number> _allocators;
        Data* const _data;

        // The allocators are an array indexed by the type's number, one
        // number per type for the process, at most
        // config::max_types_number - 1 of them: slot 0 is never assigned and
        // stays null, so that the number 0 of a type not numbered yet leads
        // the inline lookup (alocator) to its cold path without a test of
        // its own.
        //
        // Why the lookup's relaxed load and the CAS numbering are enough
        // (the number of a type is the slot of its record, metadata.h:
        // TypeRecord):
        // - The slot goes from 0 to its number once, by the CAS below,
        //   and never changes again. Every load of it reads 0 or that
        //   number (one modification order), and once a thread has read
        //   the number its later loads cannot read 0 (read-read coherence).
        // - Nothing is published through the number: it only indexes the
        //   reading thread's own _allocators, which no other thread reads
        //   or writes (the collector never reads them: it finds the pages
        //   through Data::pages and the Metadata through each page, and
        //   ~Thread runs on the owning thread). The Metadata of a type is
        //   published in the record on its own (Metadata::of_type, an
        //   acquire on the cold path, before the thread's allocator is
        //   made), so no acquire is needed on the fast path; the CAS is
        //   acq_rel only because the path is cold.
        // - Threads racing to number the same type each take a number from
        //   the counter and try the CAS from 0; one wins, the others adopt
        //   the winner's number (the CAS returns it) and their own number
        //   is left unused (at most one per racing thread, at the type's
        //   first use only; the counter's check still bounds the array).
        // - A thread created later starts with a null array: it reads the
        //   number, finds no allocator, and makes its own in that slot.
        // - The record is constinit (the slot a constant 0, no guard, no
        //   dynamic initialization), so a use from a global's initializer
        //   in any translation unit is ordered with nothing.

        // Cold: the thread's first allocation of a pool type (and the
        // type's first on any thread: its number and its Metadata). One
        // function for every pool type, given the type's record.
        SGCL_NOINLINE ObjectAllocatorBase* _make_type_allocator(TypeRecord& r) {
            return _make_pool_allocator(r.slot, Metadata::of_type(r));
        }

        // Cold, likewise, for a type larger than a page: the allocator of
        // its page ranges, per type (object_allocator.h)
        template<class Allocator>
        SGCL_NOINLINE ObjectAllocatorBase* _make_allocator() {
            using Type = typename Allocator::ValueType;
            auto& a = _allocators[_slot_index(TypeInfo<Type>::record.slot)];
            if (!a) {
                a.reset(new Allocator(_data->pages, _data->stack_record));
            }
            return a.get();
        }

        // The allocator of the pool described by `m`, numbered by `slot`
        SGCL_API SGCL_NOINLINE ObjectAllocatorBase* _make_pool_allocator(std::atomic<unsigned>& slot, Metadata& m);

        // The number of a slot: its own, or one from the counter on the
        // first use of the type on any thread (see above)
        SGCL_API SGCL_NOINLINE static unsigned _slot_index(std::atomic<unsigned>& slot);

        SGCL_INLINE_HOT static unsigned _next_type_index() {
            auto index = _type_counter.fetch_add(1, std::memory_order_relaxed) + 1;   // from 1: slot 0 stays null
            if (index >= config::max_types_number) {
                // Was an assert: in release the next line would index past
                // _allocators. Not a recoverable condition for the caller.
                std::fprintf(stderr, "[sgcl] more than %zu managed types; raise config::max_types_number\n", config::max_types_number - 1);
                std::terminate();
            }
            return index;
        }
        SGCL_API static constinit std::atomic<unsigned> _type_counter;
    };

    // This thread's Thread, made on the first call and destroyed when the
    // thread exits (the destructor unregisters it); its constructor sets
    // current_thread_ptr. The slow path of current_thread() and
    // ensure_thread_registered(): a function-local thread_local carries a
    // guard, read at every access, which the pointer spares the hot paths.
    // The main thread's exit is the process's: its thread_local destructors
    // run before the static ones, and a static destructor may use the
    // library (a global unique_ptr's object, whose destructor copies
    // pointers and makes objects: unique_ptr.md), so the main thread's
    // Thread is never destroyed. The collector is stopped here, its last
    // cycles scanning this stack as ever, and the Thread stays whole: its
    // allocators with their pages, its Data, which the collector would
    // delete once unregistered, and current_thread_ptr naming it; nothing
    // is reclaimed, the process ends. (Destroyed as any thread's, the
    // main thread's Thread left a pointer to a dead object with its Data
    // freed, and the static destructors ran on freed memory.)
    SGCL_API Thread& register_thread() noexcept;

    SGCL_INLINE_HOT Thread& current_thread() noexcept {
        auto thread = current_thread_ptr;
        if (thread) [[likely]] {
                return *static_cast<Thread*>(thread);
        }
        return register_thread();
    }

    // Lowest address to zero when clearing the stack below the caller:
    // `bytes` below here, never within config::stack_guard_margin of the end
    // of this thread's stack, and never below the pages the stack has
    // already touched (zeroing untouched pages would only add them to the
    // scan). Below the stack pointer, read from the register (os.h:
    // stack_pointer): the address of a local was, inlined into a coroutine,
    // the coroutine's frame on the heap whenever clang kept the local there,
    // and clear_stack()/force_collect() then cleared no stack (macOS: the
    // heap above the stack) or all of it down to the guard margin (a heap
    // below the stack)
    SGCL_ALWAYS_INLINE uintptr_t stack_clear_limit(size_t bytes) noexcept {
        uintptr_t here = os::stack_pointer();
        auto floor = current_thread().stack_begin() + config::stack_guard_margin;
        auto limit = bytes < here ? here - bytes : 0;
        limit = limit < floor ? floor : limit;
        auto touched = os::lowest_touched(limit, here);
        return touched > limit ? touched : limit;
    }

    // A thread's stack is scanned for roots only once the thread is
    // registered, and a thread can hold a root without ever allocating (a
    // copy of a pointer read from a shared object), so constructing a
    // tracked_ptr on the stack registers the thread. One thread-local flag:
    // the check is a load and a predictable branch.
    //   Not a thread that is sweeping (DESIGN 563): a destructor the sweep
    // runs (if_alive in a map's or sorted_map's node handle, any tracked_ptr
    // it makes) registered the collector's thread or a helper as a mutator
    // for good, and every later cycle scanned its stack, whose dead frames
    // kept garbage alive. The sweep never overlaps a cycle, so nothing on
    // a sweeping thread's stack has to be a root: _remove_garbage, the only
    // caller of _sweep, runs on the collector's thread in its main loop
    // (collector.h: _main_loop), and both of its passes (the sweep and the
    // fold) go through _parallel_array_with, which returns only once every
    // helper of the pass is done: _pool.close() waits for _running == 0
    // (a helper not yet inside is barred by _active = 0), and in the forced
    // mode _pool.wait() for _pending == 0; a helper lowers `sweeping` at the
    // end of _sweep, before it counts itself out. The next cycle's flip of
    // the epoch, registration and scan come only in the next iteration of
    // the main loop, after _remove_garbage has returned. A barrier on such
    // a thread raises a word no collector reads (types.h: BarrierRegion);
    // an allocation still registers (current_thread()).
    //   The rare branch lies in a function of its own, never inlined (DESIGN
    // 821, 822): inline, it grew its callers until clang stopped inlining
    // them in turn (concurrent::stack::push called the constructor of its
    // node's optional<tracked_ptr> out of line: 10-16 % at 1-64 threads,
    // DESIGN 810). The fast path is one load of current_thread_ptr and one
    // branch.
    SGCL_NOINLINE inline void ensure_thread_registered_slow() noexcept {
        if (!sweeping) register_thread();
    }
    SGCL_INLINE_HOT void ensure_thread_registered() noexcept {
        if (!current_thread_ptr) [[unlikely]] {
            ensure_thread_registered_slow();
        }
    }

    // Whether p is on this thread's stack, for the debug assertions: a
    // sweeping thread that is not registered (ensure_thread_registered)
    // asks the system for its range instead of registering
    SGCL_API bool on_this_stack(const void* p) noexcept;

    // The sweeping threads that are running destructors now (Collector::
    // _sweep: from its first destructor to its end, on the collector's
    // thread and on every helper; DESIGN 599): 0 at nearly every moment.
    // Raised and lowered by the sweeping thread itself, so on that thread
    // it is raised before any destructor the sweep runs (program order);
    // elsewhere a raised count only costs the full test, whose answer
    // there is false. A line of its own, written twice a sweep's run.
    alignas(config::cache_line_size) SGCL_API extern constinit std::atomic<unsigned> sweeps_destroying;

    // For destructors (README, rule 5): whether p, a raw address of any
    // memory, is into a managed object that dies in the sweep in progress
    // on this thread (Page::dying), which a destructor the sweep runs must
    // not touch: it may be destroyed already. False off a sweeping thread,
    // and for an address outside the heap (a stack, unmanaged memory).
    // tracked_ptr::if_alive() is the same test for a tracked word; this one
    // is for the raw words of the library's guards (an async::mutex's
    // guard), for a coroutine's frame (coroutine.h: frame_ptr) and for the
    // states of the library's handles at the entry of every operation a
    // destructor can call (a channel's send, close, select and queries).
    // The count above first, one relaxed load of a global while no sweep
    // runs destructors (the thread-local cost a rendezvous hop about 8 ns,
    // DESIGN 597); then, out of line, the thread-local and the page's flags.
    // While a sweep runs destructors every thread pays the call: inline,
    // the thread-local's access (a call of its own on Darwin) cost the
    // `sweeps` case of bench_async 9 %, out of line 5 % (DESIGN 599)
    SGCL_API SGCL_NOINLINE bool dies_in_sweep_slow(const void* p) noexcept;   // `sweeping`, then the page: no call in the caller's hot path

    SGCL_INLINE_HOT bool dies_in_sweep(const void* p) noexcept {
        if (sweeps_destroying.load(std::memory_order_relaxed)) [[unlikely]] {
            return dies_in_sweep_slow(p);
        }
        return false;
    }
}
