//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The settings of the library's build (DESIGN 573 point 2): the tunables
// that change no layout and no protocol between the library and a program.
// The macro sets the value when the library is built (SGCL_DEFINITIONS in
// CMake); the value lives once, in the library: sgcl::config declares them
// (sgcl/core/detail/settings.h), src/core/config.cpp defines them from
// these, and the library's own code reads the constants below where it
// needs a constant expression. No header under sgcl/ names these macros
// (tests/core/abi_tag.cpp), so a program built with another value of one
// still runs with the library's: its own -D reaches nothing.

#include <cstddef>
#include <cstdint>

// Entirely free chunks kept committed for reuse (32 chunks = 64 MB)
#ifndef SGCL_HEAP_FREE_CHUNK_RESERVE
#define SGCL_HEAP_FREE_CHUNK_RESERVE 32
#endif
// The whole idle cycles a free chunk waits before the trim gives it back
// (DESIGN 1072): 2 on Apple, where three rooms of a program dropping a
// large buffer each round rotate (live, dropped and not yet swept, free) and
// a chunk given back after one cycle is taken again by the next round,
// which pays about 1 us a 16 KB page to touch it; 1 elsewhere until the
// Linux machine measures it (DESIGN 1071)
#ifndef SGCL_HEAP_TRIM_IDLE_CYCLES
#if defined(__APPLE__)
#define SGCL_HEAP_TRIM_IDLE_CYCLES 2
#else
#define SGCL_HEAP_TRIM_IDLE_CYCLES 1
#endif
#endif
// The pages a cycle emptied go back on the releaser's thread from this many on
#ifndef SGCL_RELEASE_THREAD_PAGES
#define SGCL_RELEASE_THREAD_PAGES 1024
#endif
// The most helper threads (0: one less than the hardware threads)
#ifndef SGCL_SWEEP_THREADS_MAX
#define SGCL_SWEEP_THREADS_MAX 0
#endif
// Marking shares the helpers from this many objects marked by the previous
// cycle, while the helpers are on (the collector behind: HelperBudget);
// off, it marks alone whatever the count (DESIGN 595: 1 M kept the marking
// of a few hundred thousand objects on one core with a budget of 8)
#ifndef SGCL_MARK_OBJECT_THRESHOLD
#define SGCL_MARK_OBJECT_THRESHOLD (64 * 1024)
#endif
// The prefetch window of the parallel marking (a power of two; 0 off)
#ifndef SGCL_MARK_PREFETCH_WINDOW
#define SGCL_MARK_PREFETCH_WINDOW 8
#endif
// The longest wait of the backoff of a failed compare-exchange, in pause
// instructions: some 40 µs over the cost of the platform's pause (isb on
// arm64 9 ns, pause on x86 40 ns, a turn of the loop elsewhere)
#ifndef SGCL_BACKOFF_MAX
#if defined(__aarch64__) || defined(_M_ARM64)
#define SGCL_BACKOFF_MAX 4096
#elif defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#define SGCL_BACKOFF_MAX 1024
#else
#define SGCL_BACKOFF_MAX 65536
#endif
#endif
// The scheduler's workers (0: the hardware concurrency) and their spin
// before a sleep in the kernel, in microseconds
#ifndef SGCL_WORKERS
#define SGCL_WORKERS 0
#endif
#ifndef SGCL_WORKER_SPIN_US
#define SGCL_WORKER_SPIN_US 20
#endif
// The blocking pool's cap (0: the larger of 64 and four times the hardware
// concurrency) and the idle time of its threads, in milliseconds
#ifndef SGCL_BLOCKING_THREADS
#define SGCL_BLOCKING_THREADS 0
#endif
#ifndef SGCL_BLOCKING_IDLE_MS
#define SGCL_BLOCKING_IDLE_MS 10000
#endif
// The growth of the live memory that switches the helpers on (0: always
// on), and the first rung of their budget
#ifndef SGCL_HELPERS_GROWTH_THRESHOLD
#define SGCL_HELPERS_GROWTH_THRESHOLD (size_t(16) << 20)
#endif
#ifndef SGCL_HELPERS_BUDGET_START
#define SGCL_HELPERS_BUDGET_START 2
#endif
// The bits of a recorded stack pointer's epoch the collector compares
// (fewer only to show the failure of a short tag: tests/core/stack.cpp)
#ifndef SGCL_STACK_SP_TAG_MASK
#define SGCL_STACK_SP_TAG_MASK (~uint64_t(0))
#endif
// The dead stack a worker of the scheduler (and a thread of the blocking
// pool, the timers' thread) zeroes before it looks for work and before it
// sleeps: 4 KB in an optimized build, which measurement showed enough (note
// 254); 64 KB at -O0, since the frames of -O0 are several times larger and
// the words they leave lie deeper (src/async/scheduler.cpp). The
// optimization decides, not NDEBUG (DESIGN 1292: an optimized build with
// assertions has the frames of the one without; MSVC, which names no
// optimization level to the preprocessor, follows NDEBUG). The library's
// build decides: a Release program may link a Debug library.
#ifndef SGCL_WORKER_STACK_CLEAR
#if defined(__OPTIMIZE__) || (defined(_MSC_VER) && !defined(__clang__) && defined(NDEBUG))
#define SGCL_WORKER_STACK_CLEAR 4096
#else
#define SGCL_WORKER_STACK_CLEAR 65536
#endif
#endif
// The diagnostic build of the engine (DESIGN 670): 1 compiles the
// collector's check of the offsets a type's pointer map dropped as data
// (collector.cpp: _check_removed_offsets, rule 2 of core's README) and the
// record of those offsets it reads (child_pointers_debug.h), with or
// without NDEBUG; 0, the default, compiles neither, in a build with
// assertions as in an optimized one. Its report ("classified as data but
// holds a pointer") is a lead, not a verdict: a word that is data in one
// object and reads as a managed address in another (padding after a bool,
// a word of flags) is no mistake of the program, and the map drops it by
// itself (DESIGN 669)
#ifndef SGCL_DIAGNOSTICS
#define SGCL_DIAGNOSTICS 0
#endif

namespace sgcl::inline v1::detail::settings {
    [[maybe_unused]] static constexpr size_t heap_free_chunk_reserve = SGCL_HEAP_FREE_CHUNK_RESERVE;
    [[maybe_unused]] static constexpr unsigned heap_trim_idle_cycles = SGCL_HEAP_TRIM_IDLE_CYCLES;
    [[maybe_unused]] static constexpr size_t release_thread_pages = SGCL_RELEASE_THREAD_PAGES;
    [[maybe_unused]] static constexpr size_t sweep_threads_max = SGCL_SWEEP_THREADS_MAX;
    [[maybe_unused]] static constexpr size_t mark_object_threshold = SGCL_MARK_OBJECT_THRESHOLD;
    [[maybe_unused]] static constexpr unsigned mark_prefetch_window = SGCL_MARK_PREFETCH_WINDOW;
    [[maybe_unused]] static constexpr unsigned backoff_max = SGCL_BACKOFF_MAX;
    [[maybe_unused]] static constexpr unsigned workers = SGCL_WORKERS;
    [[maybe_unused]] static constexpr unsigned worker_spin_microseconds = SGCL_WORKER_SPIN_US;
    [[maybe_unused]] static constexpr unsigned blocking_threads = SGCL_BLOCKING_THREADS;
    [[maybe_unused]] static constexpr unsigned blocking_idle_milliseconds = SGCL_BLOCKING_IDLE_MS;
    [[maybe_unused]] static constexpr size_t helpers_growth_threshold = SGCL_HELPERS_GROWTH_THRESHOLD;
    [[maybe_unused]] static constexpr unsigned helpers_budget_start = SGCL_HELPERS_BUDGET_START;
    [[maybe_unused]] static constexpr uint64_t stack_sp_tag_mask = SGCL_STACK_SP_TAG_MASK;
    [[maybe_unused]] static constexpr size_t worker_stack_clear = SGCL_WORKER_STACK_CLEAR;
}
