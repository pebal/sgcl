//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program built with other values of the library's tunables than the
// library (tests/CMakeLists.txt: tunable_program, compiled with
// -DSGCL_WORKERS=7 -DSGCL_BACKOFF_MAX=2 and five more; the other seven
// settings sgcl/core/config.h exports defined below, before the includes,
// as a -D would): the settings of the library's build are the library's
// (DESIGN 573), defined in it once, so the program reads the library's
// values, in its own code and in the inline code of the headers it
// compiles, and its own value of a macro reaches nothing. Before the change
// each was a constexpr of the headers taken from the macro, and this
// program read 7, 2, ... while the library ran with its own.
//
// Every one of the fourteen `extern` settings of sgcl::config
// (sgcl/core/detail/settings.h, which config.h includes) gets a value of the
// program's that differs from the library's default and is read back
// through the library (package 1084). The three sleep times of config.h
// are constants of the header, no setting of the build, and the library's
// other settings (SGCL_WORKER_STACK_CLEAR, SGCL_DIAGNOSTICS) are not
// exported: neither can be read back.
//
// TUNABLE_DEFAULTS=1: the library was built without settings of these
// fourteen (the defaults of docs/sgcl/core/config.md and
// src/core/detail/library_settings.h); 0: with some of them
// (tests/CMakeLists.txt reads SGCL_DEFINITIONS for all fourteen), and only
// the program's values are excluded. Exit 0 when every check holds.
#define SGCL_HEAP_TRIM_IDLE_CYCLES 9
#define SGCL_RELEASE_THREAD_PAGES 77
#define SGCL_MARK_OBJECT_THRESHOLD 1234
#define SGCL_MARK_PREFETCH_WINDOW 2
#define SGCL_HELPERS_GROWTH_THRESHOLD 4096
#define SGCL_HELPERS_BUDGET_START 5
#define SGCL_STACK_SP_TAG_MASK 0xF

#include <sgcl/async/blocking.h>
#include <sgcl/core/config.h>
#include <sgcl/core/detail/backoff.h>

#include <cstdint>
#include <cstdio>

namespace {
    int failures = 0;

    template<class T, class U>
    void expect_library(const char* name, T value, U program, U library) {
#if TUNABLE_DEFAULTS
        const bool ok = value == T(library);
#else
        (void)library;
        const bool ok = value != T(program);
#endif
        if (!ok) {
            std::fprintf(stderr, "tunable_program: FAILED %s is %llu (the program's -D: %llu, the library's default: %llu)\n", name,
                         (unsigned long long)value, (unsigned long long)program, (unsigned long long)library);
            ++failures;
        }
    }
}

#if !defined(SGCL_WORKERS) || SGCL_WORKERS != 7 || !defined(SGCL_BACKOFF_MAX) || SGCL_BACKOFF_MAX != 2
#error "built with the program's own values (tests/CMakeLists.txt: tunable_program)"
#endif

int main() {
    namespace config = sgcl::config;
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr unsigned backoff_default = 4096;
#elif defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
    constexpr unsigned backoff_default = 1024;
#else
    constexpr unsigned backoff_default = 65536;
#endif
    // the values the program reads: the library's
    expect_library("config::workers", config::workers, 7u, 0u);
    expect_library("config::worker_spin_microseconds", config::worker_spin_microseconds, 3u, 20u);
    expect_library("config::blocking_threads", config::blocking_threads, 5u, 0u);
    expect_library("config::blocking_idle_milliseconds", config::blocking_idle_milliseconds, 1u, 10000u);
    expect_library("config::backoff_max", config::backoff_max, 2u, backoff_default);
    expect_library("config::sweep_threads_max", config::sweep_threads_max, size_t(3), size_t(0));
    expect_library("config::heap_free_chunk_reserve", config::heap_free_chunk_reserve, size_t(1), size_t(32));
    // the seven the program defines above (their defaults: src/core/detail/library_settings.h)
#if defined(__APPLE__)
    constexpr unsigned trim_default = 2;
#else
    constexpr unsigned trim_default = 1;
#endif
    expect_library("config::heap_trim_idle_cycles", config::heap_trim_idle_cycles, 9u, trim_default);
    expect_library("config::release_thread_pages", config::release_thread_pages, size_t(77), size_t(1024));
    expect_library("config::mark_object_threshold", config::mark_object_threshold, size_t(1234), size_t(64 * 1024));
    expect_library("config::mark_prefetch_window", config::mark_prefetch_window, 2u, 8u);
    expect_library("config::helpers_growth_threshold", config::helpers_growth_threshold, size_t(4096), size_t(16) << 20);
    expect_library("config::helpers_budget_start", config::helpers_budget_start, 5u, 2u);
    expect_library("config::stack_sp_tag_mask", config::stack_sp_tag_mask, uint64_t(0xF), ~uint64_t(0));

    // the inline code of the headers, compiled into this program: the
    // backoff of a contended word stops doubling at the library's cap
    // (Backoff<>, core/detail/backoff.h), not at the program's 2
    sgcl::detail::Backoff<> backoff;
    while (backoff.pauses < config::backoff_max && backoff.pauses < (1u << 20)) {
        backoff();
    }
    backoff();
    expect_library("Backoff<>'s cap", backoff.pauses, 2u, backoff_default);

    // the blocking pool's idle time before a set_idle_time: the library's
    // (async/blocking.h, the pool's member initialized from config)
    const int64_t idle = sgcl::async::blocking_pool::idle_time().milliseconds();
    expect_library("blocking_pool::idle_time() in ms", (unsigned)idle, 1u, 10000u);

    if (failures == 0) {
        std::printf("tunable_program: the library's values (workers %u, spin %u us, backoff %u, idle %u ms)\n", config::workers,
                    config::worker_spin_microseconds, config::backoff_max, config::blocking_idle_milliseconds);
    }
    return failures == 0 ? 0 : 1;
}
