//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/collector.h>
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>   // pause_guard's deleter
#include <iosfwd>       // explain's std::ostream
#include <memory>       // pause_guard
#include <mutex>        // pause_guard
#include <thread>       // referrer::thread
#include <tuple>
#include <typeinfo>
#include <vector>

namespace sgcl::inline v1 {
    namespace detail {
        // A test's call of collector::_statistics with a size of its own
        // (an older header's struct): the friend collector names, test-only
        // (tests/core/statistics.cpp; DESIGN 1161)
        struct StatisticsAccess;
    }

    class collector {
        friend struct detail::StatisticsAccess;

    public:
        // Holds the collector paused (detail::Collector::PauseGuard, the
        // same type: src/core/detail/collector.h)
        using pause_guard = std::unique_ptr<std::mutex, std::function<void(std::mutex*)>>;

        // The stack is scanned conservatively, so these three run their work
        // through a trampoline that hides the caller's registers and zeroes
        // the stack below: pointers that the caller's earlier callees left in
        // dead frames, or that its optimized code keeps in a register, would
        // otherwise count as roots. They are inlined into the caller so that
        // no frame of their own lies between the caller and the zeroed area.
        // What stays visible is the caller's own frame: a raw pointer or an
        // iterator kept there does retain its target (README, "Stack roots").
        SGCL_ALWAYS_INLINE static size_t get_live_object_count() noexcept {
            size_t count = 0;
            detail::os::hidden_call(&_count_live_objects, &count, detail::stack_clear_limit(config::stack_clear_size));
            return count;
        }

        SGCL_ALWAYS_INLINE static std::tuple<pause_guard, std::vector<void*>> get_live_objects() noexcept {
            std::tuple<pause_guard, std::vector<void*>> result;
            detail::os::hidden_call(&_take_live_objects, &result, detail::stack_clear_limit(config::stack_clear_size));
            return result;
        }

        SGCL_ALWAYS_INLINE static bool force_collect(bool wait = false) noexcept {
            bool args[2] = {wait, false};
            detail::os::hidden_call(&_force_collect, args, detail::stack_clear_limit(config::stack_clear_size));
            return args[1];
        }

        // Zeroes `bytes` of stack below the caller's frame (the whole unused
        // stack for SIZE_MAX). Objects referenced only by words left behind
        // in dead frames become collectable.
        SGCL_ALWAYS_INLINE static void clear_stack(size_t bytes = config::stack_clear_size) noexcept {
            detail::os::hidden_call([](void*) {}, nullptr, detail::stack_clear_limit(bytes));
        }

        // Stops the collector: the current cycle finishes, then cycles run
        // until nothing dies any more (the objects still reachable are not
        // destroyed), 32 at most (threads still running may make garbage
        // for ever), the helper threads and the collector thread exit, and
        // the call returns. Optional: a program may simply end. After it no
        // cycle runs: objects are still allocated and destroyed through
        // unique_ptr, tracked garbage stays until the process exits.
        inline static void terminate() noexcept {
            detail::terminate_collector();
        }

        // Counters of the collector's work, read without stopping it: the
        // values are of the last cycle that completed, except committed_bytes,
        // live_bytes and plain_bytes, which are read now (live_bytes counts the
        // pages in use by the allocators, garbage not yet swept included), and the
        // sums since the start (cpu_seconds, returned_bytes, limit_waits,
        // limit_wait_ms, expiry_published). New fields go at the end only
        // (get_statistics).
        struct statistics {
            size_t cycles;              // completed since the start
            size_t full_cycles;         // of which full (all of them unless generational)
            size_t live_objects;        // objects marked by the last cycle
            size_t live_bytes;          // managed memory in use by the allocators now
            size_t committed_bytes;     // managed memory committed now
            double last_cycle_ms;       // wall time of the last cycle
            unsigned helper_threads;    // helper threads started so far
            unsigned last_helpers_used; // of which the last cycle used
            bool helpers_enabled;       // the helpers are on for the next cycle
            double phases_ms[8];        // the last cycle's phases: registration, states, roots, marking, updated states, sweep, page release, trim
            double cpu_seconds;         // CPU time of the collector's threads (its own, its helpers, the page releaser), the cycles since the start
            double last_cycle_cpu_ms;   // of the last cycle (and of the releaser's batches given back since the cycle before): over last_cycle_ms, the cores it used on average
            unsigned helpers_budget;    // the helpers a pass of the last cycle could take (the budget's rung); 0 while they are off
            unsigned helpers_max;       // the most helpers: config::sweep_threads_max, or the hardware threads less one; 1 to 253
            // the counts the model's costs grow with (DESIGN 1161)
            size_t root_cells;          // the cells of root_ptrs (and of box_ptrs outside managed memory) in use after the last cycle's sweep
            size_t weak_cells;          // the cells of weak_ptrs in use after the last cycle's sweep, on the pages of cells that cycle knew
            size_t registered_threads;  // the program's threads whose stacks the last cycle scanned
            size_t stack_bytes;         // the bytes of those stacks the scan read
            size_t kept_bytes;          // whole free chunks the heap keeps committed for reuse, after the last cycle's trim
            size_t returned_bytes;      // chunks the trim has given back to the system since the start
            size_t limit_waits;         // allocations refused by the heap that waited for a full collection, since the start
            double limit_wait_ms;       // the wall time of those waits, summed over the threads that waited, since the start
            size_t plain_bytes;         // unmanaged memory the library's counted allocator holds now, in the bytes asked for: what the wake rule counts beside the pages (DESIGN 1399)
            size_t expiry_watching;     // the nodes of expiry_queues still watching after the last cycle, each read by every cycle (DESIGN 1410)
            size_t expiry_published;    // the nodes the cycles have published to expiry_queues since the start (DESIGN 1410)
        };

        static constexpr const char* phase_names[8] = {"registration", "states", "roots", "marking", "updated", "sweep", "release", "trim"};

        // The collector's counters as they are: a few atomic reads, never a
        // wait (docs/sgcl/core/collector-statistics.md). Inline over
        // _statistics, which is given this header's size of the struct and
        // writes no more than that: a program built against this header or
        // a later one gets, from a later library whose struct has more
        // fields at its end, the fields its header knows and nothing
        // written past them (DESIGN 1161). A program built against a header
        // before this one calls an exported get_statistics the library no
        // longer has, and is rebuilt. Returned by value from the library
        // instead, the struct of a newer library would be written whole into
        // the caller's smaller buffer. Forced inline in every build, not for
        // speed: each caller must hold its own copy of the body with its own
        // sizeof, never one definition the linker shares between units
        // built against two versions of the header.
        SGCL_ALWAYS_INLINE static statistics get_statistics() noexcept {
            statistics s{};
            _statistics(&s, sizeof(s));
            return s;
        }

        // The live objects by type, after a full cycle: what a heap that
        // grows is made of. Objects by their type; the buffers of the
        // containers (vector, array, the maps of deque, the buckets of the
        // hash tables) by their array type (typeid(T[]) for elements T),
        // with the slot they occupy as their bytes and no pages (the pages
        // of buffers belong to size classes). Sorted by bytes. Like
        // get_live_objects(): a full cycle runs first, the caller's dead
        // frames are zeroed. unique_objects: of the live objects, the ones
        // a unique_ptr owns (roots by their state), counted on this request
        // only, by no cycle (DESIGN 1161).
        struct type_statistics {
            const std::type_info* type;
            bool buffers;
            size_t object_size;
            size_t live_objects;
            size_t live_bytes;
            size_t pages;
            size_t unique_objects;
        };

        SGCL_ALWAYS_INLINE static std::vector<type_statistics> get_type_statistics() noexcept {
            std::vector<type_statistics> result;
            detail::os::hidden_call(&_take_type_statistics, &result, detail::stack_clear_limit(config::stack_clear_size));
            return result;
        }

        // Bytes of committed managed memory right now.
        SGCL_INLINE_HOT static size_t get_committed_memory() noexcept {
            return detail::Heap::instance().committed_bytes();
        }

        // Ceiling on committed managed memory: by default 90% of the cgroup
        // limit (Linux) or of the physical memory, or what the environment
        // says, SGCL_MEMORY_LIMIT (bytes with K, M or G, or a percentage:
        // "512M", "50%"), read once when the heap is first used. Near it the
        // collector runs more often and returns free chunks at once; at it an
        // allocation forces a full collection and, if that is not enough,
        // ends the program: one line on stderr ("sgcl: out of managed
        // memory: N bytes committed, limit L"), then std::terminate. 0
        // disables the ceiling. A call here wins over the environment.
        SGCL_INLINE_HOT static size_t get_memory_limit() noexcept {
            return detail::Heap::instance().memory_limit();
        }

        SGCL_INLINE_HOT static void set_memory_limit(size_t bytes) noexcept {
            detail::Heap::instance().set_memory_limit(bytes);
        }

        // The ceiling as a share of the memory the process may use (the
        // cgroup limit, else the physical memory), 1..100; 0 when the system
        // does not say how much that is
        SGCL_INLINE_HOT static void set_memory_limit_percent(unsigned percent) noexcept {
            assert(percent >= 1 && percent <= 100);
            detail::Heap::instance().set_memory_limit(detail::os::memory_limit() / 100 * percent);
        }

        // What holds an object: the words that point at it, wherever they
        // are, and a chain from it up to a root. Both run a full cycle first
        // and keep the collector paused while the pause_guard lives (as
        // get_live_objects), so that the live objects are exactly the
        // marked ones and no page moves under the walk; the mutators run
        // on, so a word is read as the scan reads it. `p` may point into
        // the object. A chain is [0] what holds the object, [1] what holds
        // that holder, ..., the last a root: a word on a stack (`holder` is
        // the word's address, the thread unnamed), an object a unique_ptr
        // owns (`unique`: `holder` is the object itself), a released block
        // of cells of root_ptrs in unmanaged memory (`cell`: the block,
        // `offset` the cell; the root_ptr that owns the cell is not known
        // to the collector; the block itself follows as a
        // `unique` link, a root by its state). The calling thread's own
        // frames are searched last, and only when nothing else reaches the
        // object: the caller holds the pointer it asks about and asks what
        // else does, so a chain that ends on its own stack says that
        // nothing else does (a local, or a word a dead frame left: garbage
        // once the frame is gone). Empty: `p` is not into a live managed
        // object, or only the diagnostic's own frames hold it. get_referrers
        // lists every word, the calling thread's frames above the call
        // included, and the `weak` cells, which hold nothing and are never
        // in a chain.
        struct referrer {
            enum class kind : int { object, buffer, stack, cell, unique, weak };
            kind from;
            const void* holder;
            const std::type_info* type;   // the holder's type, a buffer's element type (typeid(T[])); null for a stack word and the library's own cells (weak, cell, the block of cells)
            size_t offset;                // the word's byte offset in the holder
            std::thread::id thread;       // a stack word: the thread whose stack it is on
        };

        SGCL_API SGCL_NOINLINE static std::tuple<pause_guard, std::vector<referrer>> get_referrers(const void* p) noexcept;

        SGCL_API SGCL_NOINLINE static std::tuple<pause_guard, std::vector<referrer>> get_path_to_root(const void* p) noexcept;

        // What dies with the object: the objects reachable from it and
        // from nowhere else, itself included, and their bytes (the slots
        // they occupy). A full cycle first, the collector paused for the
        // walk, as get_referrers; {0, 0} for a pointer that is not into a
        // live managed object.
        struct retained {
            size_t objects;
            size_t bytes;
        };

        SGCL_API SGCL_NOINLINE static retained get_retained(const void* p) noexcept;

        // The chain of get_path_to_root as text, a line per link, and what
        // the object retains; or why there is no chain
        SGCL_API SGCL_NOINLINE static void explain(const void* p, std::ostream& out);

        // The live heap as a heap snapshot of Chrome DevTools (V8's
        // .heapsnapshot JSON, Memory -> Load): a node per live managed
        // object (its type's name, the bytes of its slot, an id from its
        // address), an edge per word of an object or a buffer that points
        // into a live object, the roots under the synthetic root's
        // "(GC roots)": the words of the stacks, the objects unique_ptrs
        // own, the blocks of root_ptr cells. A full cycle first, the
        // collector paused while the graph is read (as get_referrers), the
        // JSON written after the pause from plain memory. The edges come
        // from the pointer maps of the types, which the collector learns
        // while the program runs (docs: write_heap_snapshot, Notes). A
        // string is a `string` node named "(string)": no text of the
        // program's strings, which may be its secrets, unless the options
        // ask for it (the node then named by its first 1024 bytes, as V8
        // names its own; DESIGN 1650).
        struct heap_snapshot_options {
            bool strings = false;   // true: a string's node named by its text; false: "(string)", no content
        };

        // Two overloads, not a default argument: the options' member
        // initializer is not usable inside the class's own definition.
        SGCL_NOINLINE static expected<void, error_code> write_heap_snapshot(string_view path) noexcept {
            return _write_heap_snapshot((uintptr_t)__builtin_frame_address(0), path, heap_snapshot_options().strings);
        }

        SGCL_NOINLINE static expected<void, error_code> write_heap_snapshot(string_view path, const heap_snapshot_options& o) noexcept {
            return _write_heap_snapshot((uintptr_t)__builtin_frame_address(0), path, o.strings);
        }

        // The same JSON as a string
        SGCL_NOINLINE static string heap_snapshot() noexcept {
            return _heap_snapshot_text((uintptr_t)__builtin_frame_address(0), heap_snapshot_options().strings);
        }

        SGCL_NOINLINE static string heap_snapshot(const heap_snapshot_options& o) noexcept {
            return _heap_snapshot_text((uintptr_t)__builtin_frame_address(0), o.strings);
        }

    private:
        // The work of the trampolines above, run by hidden_call below the
        // zeroed stack (collector.cpp): `out` the caller's result
        SGCL_API static void _count_live_objects(void* out) noexcept;
        SGCL_API static void _take_live_objects(void* out) noexcept;
        SGCL_API static void _force_collect(void* args) noexcept;
        SGCL_API static void _take_type_statistics(void* out) noexcept;

        // get_statistics' work: the counters, at most `bytes` of them (the
        // caller's sizeof(statistics)) written to `out`
        SGCL_API static void _statistics(void* out, size_t bytes) noexcept;

        SGCL_API static expected<void, error_code> _write_heap_snapshot(uintptr_t boundary, string_view path, bool strings) noexcept;

        SGCL_API static string _heap_snapshot_text(uintptr_t boundary, bool strings) noexcept;

        // The graph read under the pause into plain memory (no managed
        // allocation while the collector stands), the JSON written to
        // `out` once the pause is over
        template<class Out>
        static void _heap_snapshot(uintptr_t boundary, bool strings, Out&& out) noexcept;   // collector.cpp

        // A word of the calling thread's stack above the boundary frame
        // (the diagnostic's own frames lie below it)
        SGCL_INLINE_HOT static bool _own_stack(const void* word, uintptr_t boundary) noexcept {
            return (uintptr_t)word >= boundary && detail::thread_stack.holds(word);
        }


    public:
        // The collector one gate at a time, for the tests of the engine.
        // While a stepper exists no cycle runs on its own: the collector
        // stands at a gate, a boundary between the phases of a cycle, until
        // step() lets it through to the next one, and the test does a
        // mutator's work in between, in the window a race would have to
        // land in. The gates: `start` (a cycle about to begin), `flipped`
        // (the epoch flipped, nothing registered yet), `registered` (the
        // pages, objects and threads of before the flip registered),
        // `roots` (the stacks scanned, the dirty pages traced), `marked`
        // (the marking converged, the weak cells settled), `swept` (the
        // garbage destroyed and freed), `released` (the empty pages back
        // in the heap and the cycle in get_statistics: the cycle is
        // over). The cycles are full unless the
        // stepper is made with `full = false`. The stepper's thread is the
        // mutator; between gates it must not wait for the collector
        // (force_collect, get_live_objects and the other queries that
        // wait for a cycle would deadlock). A cycle in flight when the
        // stepper is made runs to its end first; the destructor lets the
        // collector run on by itself.
        class stepper {
        public:
            enum class phase : int { start, flipped, registered, roots, marked, swept, released };

            SGCL_API explicit stepper(bool full = true) noexcept;

            SGCL_API ~stepper() noexcept;

            stepper(const stepper&) = delete;
            stepper& operator=(const stepper&) = delete;

            // One gate: the phase the collector stands at then
            SGCL_API phase step() noexcept;

            // Gates until the collector stands at `p`, the next one of that name
            SGCL_API phase advance_to(phase p) noexcept;

            // The rest of the current cycle, to `released`
            SGCL_INLINE_HOT void finish_cycle() noexcept {
                advance_to(phase::released);
            }

            // The kind of the cycles from the next one on
            SGCL_API void full(bool full) noexcept;

            // This many helper threads for every pass of the cycles from
            // here on, whatever the amount of work: the parallel marking,
            // sweep, stack scan and states pass on a heap of any size; 0
            // is the policy again. Set while the collector stands at a gate.
            SGCL_API void helpers(unsigned n) noexcept;

            SGCL_API phase current() const noexcept;
        };
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::collector::statistics) == 240);
    static_assert(alignof(sgcl::collector::statistics) == 8);
    static_assert(offsetof(sgcl::collector::statistics, cycles) == 0);
    static_assert(offsetof(sgcl::collector::statistics, full_cycles) == 8);
    static_assert(offsetof(sgcl::collector::statistics, live_objects) == 16);
    static_assert(offsetof(sgcl::collector::statistics, live_bytes) == 24);
    static_assert(offsetof(sgcl::collector::statistics, committed_bytes) == 32);
    static_assert(offsetof(sgcl::collector::statistics, last_cycle_ms) == 40);
    static_assert(offsetof(sgcl::collector::statistics, helper_threads) == 48);
    static_assert(offsetof(sgcl::collector::statistics, last_helpers_used) == 52);
    static_assert(offsetof(sgcl::collector::statistics, helpers_enabled) == 56);
    static_assert(offsetof(sgcl::collector::statistics, phases_ms) == 64);
    static_assert(offsetof(sgcl::collector::statistics, cpu_seconds) == 128);
    static_assert(offsetof(sgcl::collector::statistics, last_cycle_cpu_ms) == 136);
    static_assert(offsetof(sgcl::collector::statistics, helpers_budget) == 144);
    static_assert(offsetof(sgcl::collector::statistics, helpers_max) == 148);
    static_assert(offsetof(sgcl::collector::statistics, root_cells) == 152);
    static_assert(offsetof(sgcl::collector::statistics, weak_cells) == 160);
    static_assert(offsetof(sgcl::collector::statistics, registered_threads) == 168);
    static_assert(offsetof(sgcl::collector::statistics, stack_bytes) == 176);
    static_assert(offsetof(sgcl::collector::statistics, kept_bytes) == 184);
    static_assert(offsetof(sgcl::collector::statistics, returned_bytes) == 192);
    static_assert(offsetof(sgcl::collector::statistics, limit_waits) == 200);
    static_assert(offsetof(sgcl::collector::statistics, limit_wait_ms) == 208);
    static_assert(offsetof(sgcl::collector::statistics, plain_bytes) == 216);
    static_assert(offsetof(sgcl::collector::statistics, expiry_watching) == 224);
    static_assert(offsetof(sgcl::collector::statistics, expiry_published) == 232);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
