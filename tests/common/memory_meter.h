//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory a call uses (DESIGN 556): its PEAK, the most bytes it held at
// once (the cost in memory), and its TOTAL, every byte it allocated (the
// cost in time: the allocator's work, the writes, the collector's work),
// each for unmanaged memory (operator new, malloc) and managed memory (the
// collector's heap), apart and summed.
//
//     memory_meter m;
//     auto r = parse(text);
//     m.stop();                                  // or let it go out of scope
//     m.peak_bytes(); m.allocated_bytes(); m.allocations();   // summed
//     m.unmanaged().peak_bytes; m.managed().allocated_bytes;  // apart
//
//     EXPECT_MEMORY_LINEAR([](size_t n) { return deep_json(n); },             // the input of n units, not measured
//                          [](const std::string& s) { return json::parse(s); },  // the call, measured
//                          memory_linearity::Options{.peak_per_unit = 200, .allocated_per_unit = 400});
//
// What is counted, and on which thread
//   The calling thread's allocations only: a meter measures the thread it was
//   made on, and two threads' meters never see each other's work (a call that
//   hands work to other threads is measured only for its own part). Memory
//   one thread allocates and another frees lowers the second one's count.
//   The one exception, managed bytes over every thread: a meter made as
//   memory_meter(memory_meter::process_wide), and Options::process_wide of
//   EXPECT_MEMORY_LINEAR, for a call that runs its work on async workers
//   or threads of its own (a parse waited for on this thread): see Managed
//   below.
//
//   Unmanaged, in an ordinary build (Debug, Release, TSan, UBSan): the
//   program's operator new and delete, every form, replaced by
//   tests/common/memory_meter_new.cpp (linked into every test program by
//   tests/CMakeLists.txt), a byte being a byte of the allocator's block
//   (malloc_size on macOS, malloc_usable_size on Linux: the request rounded
//   up to its size class; 1024 and 4096 come out exact on macOS, glibc adds a
//   word). On macOS a block above its size class (malloc_good_size), which
//   malloc gives a request above 1 MiB from a larger free region by the
//   heap's history, is cut down to it first (memory_meter_new.cpp,
//   to_size_class), so that a count never depends on what the tests before
//   freed; an aligned new keeps its block as malloc gave it. Not counted
//   there: malloc, calloc, realloc and posix_memalign called directly (no
//   documented hook for them outside a sanitizer; the
//   library calls them in a handful of places: slog's buffers, txt's lent
//   buffers, the heap's own tables), memory taken by mmap, and the blocks
//   of 64 KiB the engine takes for its page headers through the aligned
//   operator new, known by their size and alignment (memory_meter_internal.h,
//   EngineHeaderBlock): managed memory's bookkeeping, never given back,
//   growing with the managed pages held at once, which came into a count at
//   moments the tests before chose. A program
//   with an operator new of its own (tests_core: string_alloc.cpp,
//   tests_codec: alloc_probe.cpp, tests_crypto: secret_bytes.cpp) keeps it:
//   the replacement's definitions are weak, and unmanaged_counted() (a probe
//   allocation, the first time a meter is made) says false there.
//
//   Unmanaged, under ASan: the sanitizer's own malloc hooks
//   (__sanitizer_install_malloc_and_free_hooks, sanitizer/allocator_interface.h),
//   so every malloc, calloc, realloc and operator new, a byte being a byte
//   asked for; operator new keeps ASan's own checks.
//
//   memory_meter::process_heap_in_use(): the whole process's malloc heap now
//   (malloc_zone_statistics on macOS, mallinfo2 on Linux; under ASan and
//   TSan the sanitizer's bytes allocated and not freed,
//   __sanitizer_get_current_allocated_bytes, the zone's figure being no
//   heap in use there), every thread and every malloc, for a coarse look
//   only; never per thread, never a peak.
//
//   Managed, in Debug builds (and fuzz builds, which leave NDEBUG undefined):
//   the slots the engine handed this thread (an object's slot, a buffer's
//   size class, the redzone included under ASan; a large object's pages),
//   from a Debug-only counter in the engine
//   (sgcl/core/detail/memory_counters.h). The collector frees managed memory
//   only when it runs, so a call's managed footprint before a collection is
//   everything it allocated: the managed peak is reported as the managed
//   total, an upper bound of what it held reachable at once. In Release
//   there is no counter: managed_counted is false and the managed amounts are
//   zero. A process-wide meter reads the managed bytes from the engine's
//   sum over every thread instead (debug_process_allocated_bytes, the
//   fuzzing's memory mode's counter, tests/fuzz/memory.cpp): what the
//   call's workers allocated is counted, and so is whatever another thread
//   of the process allocates meanwhile (the least of the repeats keeps that
//   out; a test that runs threads of its own beside the call is not
//   measured so). The process counts bytes only: the managed allocation
//   count stays the calling thread's. Unmanaged memory stays the calling
//   thread's.
//
// EXPECT_MEMORY_LINEAR(gen, f, options): f on gen(n) and on gen(factor·n),
// its peak and its total (summed by default, Options::which), checked for
//   - growth: B(factor·n) / B(n) <= max_ratio (6 for the factor 4: linear is
//     4, n log n a little more, quadratic 16), amounts below `resolution`
//     counted as that much so that a call of a few bytes decides nothing;
//   - bytes per unit: (B(factor·n) - B(n)) / ((factor - 1)·n), what one more
//     unit of input costs, <= peak_per_unit and <= allocated_per_unit (the
//     managed bytes of every thread with Options::process_wide). Both
//     bounds are required (DESIGN 554: every byte per unit must pay for
//     itself, so a test states how many it allows); a test that leaves one
//     at 0 fails and says so.
// An allocation whose memory nothing reads (a std::vector made and dropped
// in a test's lambda) may be removed by the optimizer in Release (new and
// delete are allowed to be elided): memory_linearity::keep(v.data()) keeps it.
// Deterministic, no clock: every size is measured `repeats` times and the
// least amount kept (a lazily made table, a page header the allocator
// happened to need, only add). The first call, at n, is not measured
// (what a process makes once). The failure message carries all the numbers.
// A test whose amounts are not counted in this build (managed in Release,
// unmanaged where the program has its own operator new) is skipped with
// the reason (GTEST_SKIP: the rest of the test is skipped too, so a memory
// test is a test of its own). Under ASan the slots carry redzones and
// unmanaged bytes are exact requests, so bounds are set from a Debug run
// and checked in Debug; under a sanitizer only the growth is checked
// (memory_meter::bounds_checked, which a test's own bound asks too).
#pragma once

#include <tests/common/memory_meter_internal.h>
#include <sgcl/core/detail/memory_counters.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>

class memory_meter {
public:
    struct amounts {
        size_t peak_bytes = 0;        // the most held at once
        size_t allocated_bytes = 0;   // allocated in all
        size_t allocations = 0;
    };

#if !defined(NDEBUG)
    static constexpr bool managed_counted = true;
#else
    static constexpr bool managed_counted = false;
#endif

    // Whether the amounts are those a bound in bytes is written for (a
    // Debug or Release build): false under a sanitizer, whose amounts are
    // of the instrumentation, not of the library: under ASan every malloc
    // is counted, not only operator new, each a byte asked for, and the
    // managed slots carry redzones (TxtMemorySurvey's T7, a 2 MB string:
    // 2 405 216 managed bytes under ASan, 2 262 384 in Debug). A test's own
    // bound on an amount is checked only where this is true, as
    // EXPECT_MEMORY_LINEAR checks the growth alone under a sanitizer
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    static constexpr bool bounds_checked = false;
#else
    static constexpr bool bounds_checked = true;
#endif

    static bool unmanaged_counted() noexcept {
        return memory_meter_detail::unmanaged_counted();
    }

    static size_t process_heap_in_use() noexcept {
        return memory_meter_detail::process_heap_in_use();
    }

    // the tag of a meter whose managed bytes are those of every thread
    struct process_wide_t {
        explicit process_wide_t() = default;
    };
    static constexpr process_wide_t process_wide{};

    memory_meter()
    : memory_meter(false) {
    }

    explicit memory_meter(process_wide_t)
    : memory_meter(true) {
    }

private:
    explicit memory_meter(bool every_thread)
    : _c(&memory_meter_detail::start_thread())
    , _every_thread(every_thread) {
        // the managed words first: a thread's first touch of a thread_local
        // allocates its block (macOS), which is the meter's, not the call's
        _managed_bytes0 = _managed_bytes();
        _managed_count0 = _managed_count();
        _live0 = _c->live.load(std::memory_order_relaxed);
        _saved_peak = _c->peak.load(std::memory_order_relaxed);
        _c->peak.store(_live0, std::memory_order_relaxed);
        _bytes0 = _c->bytes.load(std::memory_order_relaxed);
        _count0 = _c->count.load(std::memory_order_relaxed);
    }

public:
    memory_meter(const memory_meter&) = delete;
    memory_meter& operator=(const memory_meter&) = delete;

    ~memory_meter() {
        stop();
    }

    // The amounts frozen: what follows on the thread is not counted. The
    // destructor stops too; meters on one thread nest (stopped inner first),
    // each stopped on the thread it measures, where it gives the thread's
    // `peak` back to the meter around it (DESIGN 1126). A stop on another
    // thread (a meter left running in an object the collector's sweep
    // destroys, or in a task that resumed elsewhere) is a mistake of the
    // test: that thread may run a later meter meanwhile, whose peak the
    // store would change, or may have ended and freed its counters. Such a
    // stop touches no counter and freezes no figures (they read zero); in a
    // build with assertions it ends the program with that diagnostic. It
    // reads only the meter and this thread's key, allocates nothing and
    // throws nothing, so a sweep's destructor may run it (RULES 3.8).
    void stop() noexcept {
        if (_stopped) {
            return;
        }
        if (memory_meter_detail::thread_counters() != _c) {
            _stopped = true;
            _stopped_elsewhere();
            return;
        }
        _unmanaged = _unmanaged_now();
        _managed = _managed_now();
        _c->peak.store(std::max(_saved_peak, _c->peak.load(std::memory_order_relaxed)), std::memory_order_relaxed);
        _stopped = true;
    }

    // The meter ended without figures (they read zero) and without touching
    // any thread's counters, on any thread: for a meter whose work left its
    // thread (a survey's read loop that moved to another worker), which the
    // test then does not read. Its thread's `peak` is not given back: a meter
    // around it on that thread misses the high-water from before it began.
    // A stopped meter stays as it is.
    void abandon() noexcept {
        _stopped = true;
    }

    amounts unmanaged() const noexcept {
        return _stopped ? _unmanaged : _unmanaged_now();
    }

    amounts managed() const noexcept {
        return _stopped ? _managed : _managed_now();
    }

    amounts total() const noexcept {
        auto u = unmanaged();
        auto m = managed();
        return {u.peak_bytes + m.peak_bytes, u.allocated_bytes + m.allocated_bytes, u.allocations + m.allocations};
    }

    // the unmanaged bytes allocated since the meter started and not freed yet
    // (the meter running)
    int64_t live_bytes() const noexcept {
        return _c->live.load(std::memory_order_relaxed) - _live0;
    }

    size_t peak_bytes() const noexcept {
        return total().peak_bytes;
    }

    size_t allocated_bytes() const noexcept {
        return total().allocated_bytes;
    }

    size_t allocations() const noexcept {
        return total().allocations;
    }

    std::string describe() const {
        auto u = unmanaged();
        auto m = managed();
        char text[256];
        std::snprintf(text, sizeof text, "unmanaged: peak %zu B, %zu B in %zu allocations; managed: %zu B in %zu allocations%s",
                      u.peak_bytes, u.allocated_bytes, u.allocations, m.allocated_bytes, m.allocations,
                      !managed_counted ? " (not counted in Release)" : _every_thread ? " (managed bytes of every thread)" : "");
        return text;
    }

private:
    memory_meter_detail::Counters* _c;
    bool _every_thread = false;
    int64_t _live0 = 0;
    int64_t _saved_peak = 0;
    uint64_t _bytes0 = 0;
    uint64_t _count0 = 0;
    size_t _managed_bytes0 = 0;
    size_t _managed_count0 = 0;
    bool _stopped = false;
    amounts _unmanaged;
    amounts _managed;

    static void _stopped_elsewhere() noexcept {
#if !defined(NDEBUG)
        std::fputs("memory_meter: stopped on another thread than the one it measures (a meter left running in an object "
                   "the collector's sweep destroys, or in a task that resumed elsewhere): stop it on its own thread, or "
                   "abandon() it (tests/common/memory_meter.h, DESIGN 1126)\n",
                   stderr);
        std::abort();
#endif
    }

    size_t _managed_bytes() const noexcept {
#if !defined(NDEBUG)
        if (_every_thread) {
            return sgcl::detail::debug_process_allocated_bytes.load(std::memory_order_relaxed);
        }
        return sgcl::detail::debug_thread_allocations.bytes;
#else
        return 0;
#endif
    }

    static size_t _managed_count() noexcept {
#if !defined(NDEBUG)
        return sgcl::detail::debug_thread_allocations.count;
#else
        return 0;
#endif
    }

    amounts _unmanaged_now() const noexcept {
        constexpr auto relaxed = std::memory_order_relaxed;
        return {size_t(std::max<int64_t>(0, _c->peak.load(relaxed) - _live0)), size_t(_c->bytes.load(relaxed) - _bytes0),
                size_t(_c->count.load(relaxed) - _count0)};
    }

    // managed memory is freed only by the collector: what was allocated is the footprint
    amounts _managed_now() const noexcept {
        size_t bytes = _managed_bytes() - _managed_bytes0;
        return {bytes, bytes, _managed_count() - _managed_count0};
    }
};

namespace memory_linearity {
    enum class memory {
        total,       // unmanaged and managed summed
        unmanaged,
        managed,
    };

    struct Options {
        size_t n = 1000;                // the first size
        size_t factor = 4;              // the second: factor·n
        double max_ratio = 6;           // the most B(factor·n) / B(n) may be, for the peak and the total
        double peak_per_unit = 0;       // the most bytes of peak one more unit may add (required)
        double allocated_per_unit = 0;  // the most bytes allocated one more unit may add (required)
        memory which = memory::total;
        int repeats = 3;                // measurements of each size, the least kept
        size_t resolution = 1024;       // amounts below this are not told apart
        bool process_wide = false;      // managed bytes of every thread, not the caller's alone (memory_meter::process_wide)
    };

    struct Result {
        bool skipped = false;
        std::string reason;          // why skipped
        bool ok = false;
        bool bounds_checked = true;  // false under a sanitizer (the growth alone)
        Options o;
        size_t n = 0;
        memory_meter::amounts at_n;
        memory_meter::amounts at_kn;
        double peak_ratio = 0;
        double allocated_ratio = 0;
        double peak_per_unit = 0;
        double allocated_per_unit = 0;
        std::string failures;

        std::string describe() const {
            char text[768];
            std::snprintf(text, sizeof text,
                          "memory at n=%zu: peak %zu B, %zu B allocated in %zu allocations; at %zu*n: peak %zu B, %zu B in %zu allocations;\n"
                          "growth: peak x%.2f, allocated x%.2f (at most x%.2f); per unit: peak %.1f B (at most %.1f), allocated %.1f B (at most %.1f)%s\n",
                          n, at_n.peak_bytes, at_n.allocated_bytes, at_n.allocations, o.factor, at_kn.peak_bytes, at_kn.allocated_bytes,
                          at_kn.allocations, peak_ratio, allocated_ratio, o.max_ratio, peak_per_unit, o.peak_per_unit, allocated_per_unit,
                          o.allocated_per_unit, bounds_checked ? "" : " (per unit not checked under a sanitizer)");
            return text + failures;
        }
    };

    inline void keep(const void* p) {
        asm volatile("" : : "r"(p) : "memory");
    }

    inline memory_meter::amounts pick(const memory_meter& m, memory which) {
        switch (which) {
            case memory::unmanaged: return m.unmanaged();
            case memory::managed: return m.managed();
            default: return m.total();
        }
    }

    // f on a fresh gen(n), measured; the result is kept until the meter has stopped
    template<class Gen, class F>
    memory_meter::amounts measure_once(Gen& gen, F& f, size_t n, memory which, bool process_wide = false) {
        auto input = gen(n);
        memory_meter m = process_wide ? memory_meter(memory_meter::process_wide) : memory_meter();
        if constexpr (std::is_void_v<decltype(f(input))>) {
            f(input);
            m.stop();
        } else {
            auto r = f(input);
            keep(&r);
            m.stop();
        }
        keep(&input);
        return pick(m, which);
    }

    inline memory_meter::amounts least(const memory_meter::amounts& a, const memory_meter::amounts& b) {
        return {std::min(a.peak_bytes, b.peak_bytes), std::min(a.allocated_bytes, b.allocated_bytes), std::min(a.allocations, b.allocations)};
    }

    template<class Gen, class F>
    Result measure(Gen gen, F f, Options o = {}) {
        Result r;
        r.o = o;
        const bool managed = o.which != memory::unmanaged;
        const bool unmanaged = o.which != memory::managed;
        if (managed && !memory_meter::managed_counted) {
            r.skipped = true;
            r.reason = "EXPECT_MEMORY_LINEAR: managed allocations are counted in Debug builds only "
                       "(sgcl/core/detail/memory_counters.h, !NDEBUG); this memory test runs in Debug";
            return r;
        }
        if (unmanaged && !memory_meter::unmanaged_counted()) {
            r.skipped = true;
            r.reason = "EXPECT_MEMORY_LINEAR: this program has an operator new of its own; "
                       "the meter's (tests/common/memory_meter_new.cpp) is not linked in";
            return r;
        }
        r.bounds_checked = memory_meter::bounds_checked;
        size_t n = o.n ? o.n : 1;
        size_t factor = o.factor > 1 ? o.factor : 2;
        r.o.factor = factor;
        r.n = n;
        measure_once(gen, f, n, o.which, o.process_wide);   // what a process makes once
        const memory_meter::amounts none{SIZE_MAX, SIZE_MAX, SIZE_MAX};
        r.at_n = none;
        r.at_kn = none;
        for (int i = 0; i < std::max(1, o.repeats); ++i) {
            r.at_n = least(r.at_n, measure_once(gen, f, n, o.which, o.process_wide));
            r.at_kn = least(r.at_kn, measure_once(gen, f, n * factor, o.which, o.process_wide));
        }
        auto ratio = [&](size_t a, size_t b) {
            return double(std::max(b, o.resolution)) / double(std::max(a, o.resolution));
        };
        auto per_unit = [&](size_t a, size_t b) {
            return b > a ? double(b - a) / double((factor - 1) * n) : 0.0;
        };
        r.peak_ratio = ratio(r.at_n.peak_bytes, r.at_kn.peak_bytes);
        r.allocated_ratio = ratio(r.at_n.allocated_bytes, r.at_kn.allocated_bytes);
        r.peak_per_unit = per_unit(r.at_n.peak_bytes, r.at_kn.peak_bytes);
        r.allocated_per_unit = per_unit(r.at_n.allocated_bytes, r.at_kn.allocated_bytes);
        if (r.peak_ratio > o.max_ratio) {
            r.failures += "the peak grows faster than linearly\n";
        }
        if (r.allocated_ratio > o.max_ratio) {
            r.failures += "the total allocated grows faster than linearly\n";
        }
        if (o.peak_per_unit <= 0 || o.allocated_per_unit <= 0) {
            r.failures += "Options::peak_per_unit and Options::allocated_per_unit are required (the bytes one unit may cost)\n";
        } else if (r.bounds_checked) {
            if (r.peak_per_unit > o.peak_per_unit) {
                r.failures += "the peak per unit is above its bound\n";
            }
            if (r.allocated_per_unit > o.allocated_per_unit) {
                r.failures += "the allocated bytes per unit are above their bound\n";
            }
        }
        r.ok = r.failures.empty();
        return r;
    }
}

#define EXPECT_MEMORY_LINEAR(...)                                                         \
    do {                                                                                  \
        const ::memory_linearity::Result sgcl_memory_linearity_ = ::memory_linearity::measure(__VA_ARGS__); \
        if (sgcl_memory_linearity_.skipped) {                                             \
            GTEST_SKIP() << sgcl_memory_linearity_.reason;                                \
        }                                                                                 \
        EXPECT_TRUE(sgcl_memory_linearity_.ok) << sgcl_memory_linearity_.describe();      \
    } while (0)
