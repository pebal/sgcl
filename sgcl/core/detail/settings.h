//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's settings (sgcl::config, config.h) but the collector's sleep
// times, which are std::chrono durations: what the library's headers
// include, so that none of them pulls <chrono> (in C++20 the standard
// library's <chrono> brings its formatters, streams and time zones: some
// 40 thousand lines). config.h adds the sleep times.

// logging level [0-3], a plain number: it names the link-time tag below
// (SGCL_ABI_SYMBOL)
#ifndef SGCL_LOG_PRINT_LEVEL
#define SGCL_LOG_PRINT_LEVEL 0
#endif
#if SGCL_LOG_PRINT_LEVEL < 0 || SGCL_LOG_PRINT_LEVEL > 3
#error "SGCL_LOG_PRINT_LEVEL is 0, 1, 2 or 3"
#endif

#include <sgcl/core/detail/api.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::config {
                     static constexpr size_t page_size = 0x10000;
    // Structures written by different threads are kept on lines of this
    // size: 128 bytes covers Apple silicon; x86 uses 64.
                     static constexpr size_t cache_line_size = 128;
    // The line of the platform's L1 cache: a block of cells
    // (detail/cell_block.h) is one line, so that the pointers it holds
    // share one line and no more.
#if defined(__APPLE__) && defined(__aarch64__)
                     static constexpr size_t l1_line_size = 128;
#else
                     static constexpr size_t l1_line_size = 64;
#endif
    // The managed heap is one virtual range reserved at first use and backed
    // lazily; the reservation costs no physical memory. Pages come from 2 MB
    // chunks aligned to 2 MB (commit/decommit unit, huge-page friendly).
                     static constexpr size_t chunk_size = 0x200000;
    [[maybe_unused]] static constexpr size_t heap_reserve_factor = 4;                        // times physical memory
    [[maybe_unused]] static constexpr size_t heap_reserve_minimum = size_t(64) << 30;        // 64 GB
    [[maybe_unused]] static constexpr size_t heap_reserve_floor = size_t(1) << 30;           // give up below 1 GB
    // Entirely free chunks are returned to the system once they have been free
    // for heap_trim_idle_cycles whole GC cycles, except this many kept
    // committed for reuse (recommitting costs about 1 us a 16 KB page on
    // macOS, a page fault per 4 KB on Linux). 32 chunks = 64 MB.
    // A setting of the library's build, as every `extern` below (DESIGN
    // 573): the value is the library's, defined in it once
    // (src/core/config.cpp, its default in src/core/detail/library_settings.h),
    // and read from it by a program and by the inline code of the headers;
    // a -D of the program's own reaches nothing.
    extern SGCL_API const size_t heap_free_chunk_reserve;
    // The whole GC cycles a chunk stays entirely free before the trim
    // returns it (beyond the reserve; under memory pressure every free
    // chunk goes back at once): 2 on Apple, 1 elsewhere (DESIGN 1072).
    extern SGCL_API const unsigned heap_trim_idle_cycles;
    // Commit limit: by default this share of the effective memory limit (the
    // cgroup limit, else physical memory), leaving the rest to everything
    // outside the managed heap. Above heap_pressure_percent of it the collector
    // cycles every pressure_sleep_time (config.h) and returns every free chunk; at the
    // limit an allocation forces a collection and, failing that, ends the program (DESIGN 356).
    // SGCL_MEMORY_LIMIT in the environment (detail/env.h) and
    // collector::set_memory_limit() override the default.
    [[maybe_unused]] static constexpr size_t heap_limit_percent = 90;
    [[maybe_unused]] static constexpr size_t heap_pressure_percent = 75;
    // Stack roots are found by scanning the used part of every thread's
    // stack. Words left behind by dead frames can keep an object alive until
    // they are overwritten; collector::force_collect() and the counting
    // functions first zero this much stack below the caller's frame, never
    // closer than stack_guard_margin to the end of the thread's stack.
    [[maybe_unused]] static constexpr size_t stack_clear_size = 0x10000;
    [[maybe_unused]] static constexpr size_t stack_guard_margin = 0x8000;
    [[maybe_unused]] static constexpr size_t max_types_number = 4096;
    // The sweep (destructors, freeing of slots) runs on the collector thread
    // while it keeps up. Once a cycle has at least sweep_page_threshold pages
    // of garbage to sweep, helper threads share the work: up to
    // sweep_threads_max of them (0 = one less than the hardware threads, at
    // least 1, at most 253: the marking numbers its threads in a byte),
    // parked between cycles, so they cost nothing while idle. The
    // maximum is only a ceiling: a cycle takes as many as the budget of the
    // helpers gives (helpers_budget_start).
    [[maybe_unused]] static constexpr size_t sweep_page_threshold = 256;   // 16 MB of pages
    // The pages a cycle emptied go back to the allocators' buffers and to
    // the heap on a thread of their own (the releaser) while the next cycle
    // runs, from release_thread_pages pages on (a large object's range
    // counting as one); fewer the collector gives
    // back itself, at once: waking the releaser costs more than the work
    // (a cycle of 1 to 8 threads allocating releases a few hundred pages
    // in about 0.02 ms; 24 threads, 6500 pages in 0.75 ms; 1024 pages
    // are 0.04 to 0.12 ms where they are given back).
    extern SGCL_API const size_t release_thread_pages;
    extern SGCL_API const size_t sweep_threads_max;
    // Marking shares the helpers as well, once the previous cycle marked at
    // least mark_object_threshold objects (one helper per quarter of it, up to
    // sweep_threads_max): every thread traces from a stack of its own and
    // hands half of it to an idle one; the mark bit is set atomically.
    extern SGCL_API const size_t mark_object_threshold;
    // The parallel marking traces the objects it pops from its stack through
    // a window of this many, each prefetched as it enters and traced as it
    // leaves: the depth-first order over a graph laid out by allocation
    // misses the cache at every object, and the window lets the misses
    // overlap (a random graph of 65536 roots marks in 5.3 ns per object
    // instead of 9.5; a tree laid out in the order it is traced gains
    // nothing). A power of two; 0 traces straight from the stack.
    extern SGCL_API const unsigned mark_prefetch_window;
    // The longest wait of the exponential backoff of a failed
    // compare-exchange on a contended word (stack.h), in pause
    // instructions (detail/os.h: spin_pause): the wait doubles from one
    // pause per failure up to this. The cap is a time, some 40 µs, and the
    // count is that time over the cost of the platform's pause: isb on
    // arm64 takes 9 ns (Apple M2: 4096), pause on x86 40 ns on Skylake and
    // later (140 cycles; a few on older cores: 1024), and where there is no
    // pause instruction a turn of the loop takes a nanosecond or less
    // (65536). On 16 threads at one word the Treiber stack goes from 740
    // ns per operation to 23 with 4096 on arm64, to 40 with 1024; the tail
    // of one operation under that contention is the cap. 0 retries at once.
    extern SGCL_API const unsigned backoff_max;
    // The scheduler of the tasks (scheduler.h): the number of worker
    // threads, 0 for the hardware concurrency; and how long a worker
    // with nothing to run looks at the queue before it sleeps in the
    // kernel, in microseconds (a task made ready in that window costs
    // no wake).
    extern SGCL_API const unsigned workers;
    extern SGCL_API const unsigned worker_spin_microseconds;
    // The pool of threads for blocking calls (async/blocking.h:
    // spawn_blocking), apart from the workers: the most threads it grows
    // to, 0 for the larger of 64 and four times the hardware concurrency
    // (its threads sit in the kernel, so there are more of them than
    // cores); and how long an idle thread of it waits for a job before
    // it exits, in milliseconds.
    extern SGCL_API const unsigned blocking_threads;
    extern SGCL_API const unsigned blocking_idle_milliseconds;
    // The buffers of io: the block a buffered reader or writer holds in
    // front of its stream, and the block copy() moves data through. Each
    // is one managed array without a header, so a divisor of page_size
    // fills whole pages: 8 KB gives eight to a page, 32 KB two.
    static constexpr size_t io_buffer_size = 0x2000;
    static constexpr size_t io_copy_buffer_size = 0x8000;
    // Whether the helpers are used at all is decided by growth, not by
    // allocation: a collector that keeps up leaves the live memory flat
    // however much is allocated. When it grows by helpers_growth_threshold
    // bytes between two cycle starts the helpers switch on; they also
    // switch on whenever a cycle ends with the rule that starts the next
    // one met already (the collector runs cycle after cycle without a
    // sleep: it is behind the allocation). Switched on, they get a budget
    // of helpers_budget_start helpers per pass, the first rung of a ladder
    // that doubles it up to sweep_threads_max (2, 4, 8, 16, 23 on 24
    // hardware threads): a cycle that ends behind with the live memory
    // grown past twice the level of the rung (the live memory when it was
    // taken, at least helpers_growth_threshold) and 4 MB (the collector
    // loses ground) is a rung up, one behind without it holds the rung,
    // every two cycles in a row that end with the rule not met are a rung
    // down, the same rungs in reverse, and below the first the helpers
    // switch off and park; each step down also waits for a full cycle that
    // ended with the rule not met since the step before, and none comes
    // while the last full cycle ended behind (collector.h: HelperBudget). A pass takes the fewer of the budget and the helpers its
    // work is worth. 0: always on, the budget at the ceiling (measurements,
    // tests).
    extern SGCL_API const size_t helpers_growth_threshold;
    extern SGCL_API const unsigned helpers_budget_start;
    // The stacks are scanned by the collector thread while the pages they
    // have used add up to less than stack_scan_threshold bytes; above it the
    // helpers read the stacks too, in pieces of stack_scan_segment bytes,
    // each collecting the words that point into the heap for the collector
    // thread to mark (reading only, no shared state).
    [[maybe_unused]] static constexpr size_t stack_scan_threshold = size_t(4) << 20;
    [[maybe_unused]] static constexpr size_t stack_scan_segment = size_t(256) << 10;
    // Prototype (proto-stack-sp): a thread that allocates records its stack
    // pointer once per cycle, after it has read the cycle's epoch (heap.h:
    // record_stack); the collector scans such a thread's stack from that
    // pointer to the top, without asking the system
    // which pages are in use (collector.h: _mark_stack_roots). 0 off (the
    // full query for every thread), 1 recorded when an allocator takes a
    // new page, 2 checked at every allocation, 3 recorded when an
    // allocator loads the next word of 64 slots.
#ifndef SGCL_STACK_SP
#define SGCL_STACK_SP 1
#endif
    [[maybe_unused]] static constexpr int stack_sp = SGCL_STACK_SP;
    // The bits of the record's epoch the collector compares: all of them.
    // Fewer only to show the failure of a short tag (tests/core/stack.cpp:
    // IdleThreadDeepInItsStackKeepsItsRoots fails with 0xF).
    extern SGCL_API const uint64_t stack_sp_tag_mask;
    // generational collection with sticky mark bits: a young cycle keeps the
    // marks of the previous cycles, traces only the objects marked for the
    // first time (the young ones) and the marked objects on pages a pointer
    // was stored into since the previous cycle (page.h: mark_card), and
    // sweeps only the unmarked. Garbage among the marked objects waits for a
    // full cycle: after young_cycles_max young cycles, when the live memory
    // grew by full_cycle_growth_percent since the last full cycle, under memory
    // pressure, and for every forced collection.
    // On by default: the young cycles cut the collector's CPU by a quarter
    // to two thirds and the memory by a third on a large live heap, at
    // 0.3 ns per store of a pointer into a heap object (the card: a shift
    // and a byte read; README, "Generations"). -DSGCL_GENERATIONAL=0
    // switches them off: every cycle is full and the barrier does no
    // carding, for a program that links more than it allocates and holds
    // little.
#ifndef SGCL_GENERATIONAL
#define SGCL_GENERATIONAL 1
#endif
    [[maybe_unused]] static constexpr bool     generational = SGCL_GENERATIONAL;
    [[maybe_unused]] static constexpr unsigned young_cycles_max = 8;
    [[maybe_unused]] static constexpr size_t full_cycle_growth_percent = 100;

    static_assert(page_size <= 0x10000, "page_size is too large");
    static_assert((page_size & (page_size - 1)) == 0, "page_size is not a power of 2");
    static_assert(chunk_size == 32 * page_size, "a chunk is 32 pages (one 32-bit free mask)");
}

// The layouts the programs and the library share are frozen within an ABI
// version (DESIGN 571): static_asserts of their sizes and offsets in the
// headers (tools/layout_asserts.py, from the compiler's record layouts), for
// the 64-bit platforms with GCC or Clang, without a sanitizer (the address
// sanitizer's redzones change them: a sanitized build is an ABI of its own,
// told apart by the symbol below). SGCL_ABI_LINE(a, b): a where a
// cache line of the L1 is 128 bytes (Apple's arm64), b elsewhere.
#if defined(__APPLE__) && defined(__aarch64__)
#define SGCL_ABI_LINE(a, b) a
#else
#define SGCL_ABI_LINE(a, b) b
#endif

// The layout of async's scheduler, which a switch of the build changes (in
// the tag below): the workers reading the reactor's queue themselves
// (async/scheduler.h: SGCL_REACTOR_IN_WORKERS, the seat at the queue, by
// default where the reactor is a kqueue: macOS, FreeBSD; 0 leaves the
// queue to the reactor's thread). The timers' sleep (SGCL_TIMERS_CONDVAR)
// is the library's alone: their state is (src/async/timer_state.h)
#ifndef SGCL_REACTOR_IN_WORKERS
#if (defined(__APPLE__) || defined(__FreeBSD__)) && !defined(SGCL_REACTOR_FORCE_EPOLL)
#define SGCL_REACTOR_IN_WORKERS 1
#else
#define SGCL_REACTOR_IN_WORKERS 0
#endif
#endif
#if SGCL_REACTOR_IN_WORKERS != 0 && SGCL_REACTOR_IN_WORKERS != 1
#error "SGCL_REACTOR_IN_WORKERS is 0 or 1"
#endif

// The library and the program that links it agree on what changes the
// layout of the types they share or the protocol of their inline code
// (DESIGN 571): the sanitizer (address or thread: the redzones of the
// slots, the annotations of the barrier), the generational barrier
// (SGCL_GENERATIONAL: the cards the young cycles read), the recorded stack
// pointers (SGCL_STACK_SP: what the collector scans) and the scheduler's
// seat at the reactor's queue (SGCL_REACTOR_IN_WORKERS); and the level of
// the collector's log (SGCL_LOG_PRINT_LEVEL), which changes no layout
// (DESIGN 571 point 4) but is the library's setting: a program built at
// another level would get the lines of its own inline code at its level
// and the library's at the library's, silently. Every translation unit
// refers to a symbol named after them; the library defines the one of its
// own build (src/core/config.cpp), so a program built otherwise fails to
// link (an undefined sgcl_abi_* symbol) rather than corrupting memory, or
// logging otherwise than asked, at run time. NDEBUG is not among them: no
// type the two share depends on it, and a Release program may link a Debug
// library. The tunables (the `extern` constants of sgcl::config above) are
// the library's alone (DESIGN 573): their values are defined in the
// library, and no header reads their macros (tests/core/abi_tag.cpp).
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SGCL_ABI_SANITIZER_ asan
#elif __has_feature(thread_sanitizer)
#define SGCL_ABI_SANITIZER_ tsan
#endif
#endif
#if !defined(SGCL_ABI_SANITIZER_) && defined(__SANITIZE_ADDRESS__)
#define SGCL_ABI_SANITIZER_ asan
#endif
#if !defined(SGCL_ABI_SANITIZER_) && defined(__SANITIZE_THREAD__)
#define SGCL_ABI_SANITIZER_ tsan
#endif
#if !defined(SGCL_ABI_SANITIZER_)
#define SGCL_ABI_SANITIZER_ plain
#if (defined(__clang__) || defined(__GNUC__)) && UINTPTR_MAX == UINT64_MAX && !defined(_WIN32)
#define SGCL_ABI_LAYOUT 1   // the layouts asserted (above)
#endif
#endif
// The deterministic simulation (DESIGN 531, 609): a variant of the library
// of its own (CMake's SGCL_BUILD_SIMULATION builds sgcl_sim with
// SGCL_SIMULATION=1 given to the library and to every program that links
// it), whose code paths route the scheduler, the timers, the blocking pool
// and the sources of chance to the world of sgcl::sim. It changes no
// layout (layout_asserts holds in both), but it changes code: a program
// built for one variant and linked with the other fails to link, by the
// sixth field of the tag below.
// The tag's version (v7) says what the inline code of the headers takes
// a shared word to mean, and the layout of what it makes for the library
// to read: v2 since a weak cell's word may carry the
// collector's bit 63 (DESIGN 1277), which the inline lock(), expired()
// and the weak containers' lookups of v1 would take for an address; v3
// since an expired cell's word is its address with the expiry bit, not
// null (DESIGN 1380; weak_cell.h: WeakExpired), which the inline lock()
// of v2 would take for an address and its expired() for a live word,
// and since bit 63 is the block (DESIGN 1382; WeakBlocked), at which
// lock() returns null, where the inline lock() of v2 took the bit off
// and returned the object; v4 since the table of a value's operations
// (value_ops.h: ValueOps) is 464 bytes, its members past the 408 of v3
// read by the compiled library from a table a program's unit makes
// (DESIGN 1511), which a unit of v3 would make 408 bytes long; v5 since
// it is 504 bytes, its members past the 464 of v4 (a walk's test, the
// checked byte entries, the checked for_each and take; DESIGN 1562, 1563)
// read the same way; v6 since two of those members' callbacks take the
// node of the element they hand out, read_elements takes a test, and the
// compiled library reads the bytes concurrent and read_calls_program from
// the padding at 261 and 262 of a table a program's unit makes, the table
// still 504 bytes (DESIGN 1568); v7 since it is 520 bytes, its
// members past the 504 of v6 (elements_by_value and copy_elements, for a
// range whose iterator gives its elements by value; DESIGN 1624) read the
// same way. A program built
// against older headers fails to link with a newer library.
#ifndef SGCL_SIMULATION
#define SGCL_SIMULATION 0
#endif
#if SGCL_SIMULATION != 0 && SGCL_SIMULATION != 1
#error "SGCL_SIMULATION is 0 or 1"
#endif
#define SGCL_ABI_SYMBOL_2_(s, g, p, l, r, m) sgcl_abi_v7_##s##_g##g##_sp##p##_l##l##_r##r##_sim##m
#define SGCL_ABI_SYMBOL_(s, g, p, l, r, m) SGCL_ABI_SYMBOL_2_(s, g, p, l, r, m)
#define SGCL_ABI_SYMBOL \
    SGCL_ABI_SYMBOL_(SGCL_ABI_SANITIZER_, SGCL_GENERATIONAL, SGCL_STACK_SP, SGCL_LOG_PRINT_LEVEL, SGCL_REACTOR_IN_WORKERS, SGCL_SIMULATION)
extern "C" SGCL_API const char SGCL_ABI_SYMBOL;
#if defined(__clang__) || defined(__GNUC__)
namespace sgcl::inline v1::detail {
    [[gnu::used]] inline const char* const abi_check = &SGCL_ABI_SYMBOL;
}
#endif
