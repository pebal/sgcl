//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fuzzing's memory mode (DESIGN 556, 558): every input's PEAK and TOTAL
// bytes, and an input above its bound ends the run like a crash, so that
// libFuzzer saves it (build-fuzz/crash/<name>/).
//
// Linked into every harness by tests/fuzz/run.sh: the harness is compiled
// with -DLLVMFuzzerTestOneInput=sgcl_fuzz_harness_one_input, and this file's
// LLVMFuzzerTestOneInput measures the call of it. For the library's own
// driver (driver.cpp), compile the harness the same way and add this file.
//
// What is counted
//   unmanaged: every malloc, calloc, realloc and operator new of the whole
//     process while the input runs, through ASan's documented hooks
//     (__sanitizer_install_malloc_and_free_hooks, sanitizer/allocator_interface.h;
//     a byte being a byte asked for), on every thread: the harness's, the
//     async workers and the collector's threads, threads the input started.
//     Without ASan nothing (the mode says so once). The peak
//     is that of the blocks the input allocated and still holds: a free
//     is taken off only for a block allocated during the input, so that what
//     earlier inputs left (a cache, garbage the collector sweeps now) and
//     the input frees lowers nothing, and an input measures the same alone
//     and as the thousandth of a run (fix-fuzz-memory-meter; before, such
//     frees were taken off: 0.49 MB for an input of 9.09 MB alone). What
//     the library or the engine keeps between inputs and grows once (the
//     collector's mark stack, 256 KB) still falls on the input that grows
//     it: xml_stream's large-attributes held 1.59 MB unmanaged alone and
//     1.33 MB in a replay of its seeds.
//   managed: the slots the engine handed out while the input ran, on any
//     thread (the Debug counter debug_process_allocated_bytes of
//     sgcl/core/detail/memory_counters.h; fuzz builds leave NDEBUG
//     undefined): the harness's thread, the async workers the library's
//     work runs on, threads the input started. Before fix-fuzz-memory-meter
//     F2 only the harness's thread was counted, and a managed object made
//     on a std::thread counted nothing. The collector frees only when it
//     runs, so everything the input allocated counts towards its peak: an
//     upper bound, as in the tests' memory meter (tests/common/memory_meter.h).
//   peak = unmanaged peak + managed total; total = unmanaged total + managed total.
//   Not counted: what is allocated while the harness holds a
//     sgcl_fuzz::unmetered (tests/fuzz/memory.h: a reference library's call,
//     a buffer of the harness's own), then or when it is freed later. The
//     meter pauses itself around them: the blocks allocated meanwhile are
//     not the input's, so their frees are skipped as any earlier block's.
//   A thread's one-time work falls on the run open when it happens, since
//   every thread is counted: a worker the scheduler started in an earlier
//   run that gets its first slice late (its thread-local variables, 41 696 B
//   in the fuzz build, its record of the engine, 32 792 B, and 200 B more:
//   74.7 KB), and a worker making a type for the first time (its allocator,
//   184 B, and a share of a 64 KB block of page headers). Probe 1374 saw one
//   204-byte input hold 696 B on threads that knew its types and 133 608 B on
//   a fresh worker, and an empty input's run after the first 1 B to 647 KB
//   with 24 workers, up to 1.99 MB with 64, at most 9.6 KB with one. So an
//   input over its bound is run again, while it stays over, up to Runs runs
//   in all (below), and refused only when every run was over, judged by the
//   run with the smallest peak: a cost of the input itself is in every run,
//   a thread's one-time work in one (package 1376).
//
// The bound: `ratio × unit + slack` for the peak, and `total_ratio × unit +
// slack` for the total when total_ratio is set; the unit is the input's size
// (parsers), or for a decoder the input and the bytes it produced
// (sgcl_fuzz::output, memory.h). Per harness in tests/fuzz/memory_bounds.txt,
// which run.sh reads into the environment below; a harness not listed has
// unit input, ratio 64, slack 1 MB and no bound on the total.
//
// The environment (what is set wins over the table)
//   SGCL_FUZZ_MEMORY              unset or 1: the check (the default); 0: off
//                                 (for diagnosis only); report: no check, a
//                                 line per input on stderr (memory_replay.sh)
//                                 with the check's verdict (over=) and the
//                                 amounts of the run with the smallest peak
//                                 of at least two (the first holds what the
//                                 process makes once), more while over, as
//                                 the check runs them (runs=, and every
//                                 run's peak in peaks=)
//   SGCL_FUZZ_MEMORY_RUNS         report only, for diagnosis: every input
//                                 runs that many times (2 at least, 64 at
//                                 most), and more while the check would
//                                 run it again, so that over= is the
//                                 check's verdict; each run's amounts on a
//                                 line of its own
//                                 (sgcl_fuzz_memory_run), then the report's
//                                 line, judged over the first runs as above
//   SGCL_FUZZ_MEMORY_UNIT         input or output
//   SGCL_FUZZ_MEMORY_RATIO        the peak's bytes per unit byte (64)
//   SGCL_FUZZ_MEMORY_TOTAL_RATIO  the total's (0: not checked)
//   SGCL_FUZZ_MEMORY_SLACK        the bytes allowed on top (1 MB; K, M or G)
//   SGCL_FUZZ_MEMORY_TRACE        a size (K, M, G): every counted unmanaged
//                                 allocation of at least that many bytes is
//                                 recorded with its stack (up to 48 frames),
//                                 its address, its size and its thread, and
//                                 every free of such a block with its
//                                 address, on whatever thread, and printed
//                                 after the run, the stacks symbolized, to
//                                 find who holds a peak. Lossless up to
//                                 SGCL_FUZZ_MEMORY_TRACE_RECORDS records a
//                                 run (65 536: 28 MB of address space from
//                                 mmap, the pages touched only as records are
//                                 written); past it, or for a record a thread
//                                 had not finished when the run ended, the
//                                 run's line says how many were lost
//   SGCL_FUZZ_MEMORY_TRACE_PEAK   with the trace, a number n: instead of
//                                 every record, the blocks live at the
//                                 trace's own peak (its records summed in
//                                 their order), grouped by stack, the n
//                                 groups holding the most printed with their
//                                 bytes, blocks and a stack; with a trace of
//                                 every size (SGCL_FUZZ_MEMORY_TRACE=1) the
//                                 run's unmanaged peak, millions of records
//                                 summed in a few lines (two tables from
//                                 mmap, 112 B a record at most, given
//                                 back)
#include <sgcl/core/detail/memory_counters.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <execinfo.h>
#include <pthread.h>
#include <sys/mman.h>

#if defined(SGCL_ASAN)
#include <sanitizer/allocator_interface.h>
#include <sanitizer/common_interface_defs.h>
#endif

extern "C" int sgcl_fuzz_harness_one_input(const uint8_t* data, size_t size);

namespace {
    enum class Mode {
        check,
        report,
        off,
    };

    struct Settings {
        Mode mode = Mode::check;
        bool per_output = false;
        double ratio = 64;
        double total_ratio = 0;
        size_t slack = size_t(1) << 20;
        unsigned report_runs = 0;   // SGCL_FUZZ_MEMORY_RUNS: every input that many runs (report)
    };

    // The runs of an input over its bound, the first included: it is run
    // again while it stays over, and refused only when all of them were
    // (memory.cpp's head says why). Three, measured: eight harnesses that
    // start the library's threads (middleware_hardening, bind, dns_update,
    // dnssec_validate, cbor 20 times each, jades, idempotency, mdns_message
    // 10, the last three red in whole replays on the meter before), each
    // alone over its seeds at 24 and at 64 workers, every input run 8 times
    // (SGCL_FUZZ_MEMORY_RUNS), loads 56 to 120: of 5 160 inputs, 358 were
    // over in their first run (the process's start), 10 in their first two
    // (the refusals of the meter before), none in three; no input had more
    // than two over runs in a row anywhere among its 8, and the third run of
    // those 10 held 17 to 219 KB. A cost of the input itself is in every
    // run, so a third run does not hide it; a fourth would only cost time
    // on inputs that are over three times in a row, and none was
    constexpr unsigned Runs = 3;
    constexpr unsigned MostReportRuns = 64;

    // a size with an optional K, M or G
    size_t parse_size(const char* s, size_t fallback) {
        char* end = nullptr;
        double v = std::strtod(s, &end);
        if (end == s || v < 0) {
            return fallback;
        }
        switch (*end) {
            case 'k': case 'K': v *= 1024; break;
            case 'm': case 'M': v *= 1024 * 1024; break;
            case 'g': case 'G': v *= 1024.0 * 1024 * 1024; break;
            default: break;
        }
        return size_t(v);
    }

    Settings read_settings() {
        Settings s;
        if (const char* m = std::getenv("SGCL_FUZZ_MEMORY")) {
            if (m[0] == '0' && m[1] == 0) {
                s.mode = Mode::off;
            } else if (m[0] == 'r') {
                s.mode = Mode::report;
            }
        }
        if (const char* u = std::getenv("SGCL_FUZZ_MEMORY_UNIT")) {
            s.per_output = std::strcmp(u, "output") == 0;
        }
        if (const char* r = std::getenv("SGCL_FUZZ_MEMORY_RATIO")) {
            double v = std::strtod(r, nullptr);
            if (v > 0) {
                s.ratio = v;
            }
        }
        if (const char* r = std::getenv("SGCL_FUZZ_MEMORY_TOTAL_RATIO")) {
            double v = std::strtod(r, nullptr);
            if (v >= 0) {
                s.total_ratio = v;
            }
        }
        if (const char* k = std::getenv("SGCL_FUZZ_MEMORY_SLACK")) {
            s.slack = parse_size(k, s.slack);
        }
        if (const char* n = std::getenv("SGCL_FUZZ_MEMORY_RUNS")) {
            s.report_runs = unsigned(std::min<unsigned long>(std::strtoul(n, nullptr, 10), MostReportRuns));
        }
        return s;
    }

    // the whole process's unmanaged bytes, from the hooks
    std::atomic<int64_t> live{0};
    std::atomic<int64_t> peak{0};
    std::atomic<uint64_t> allocated{0};
    std::atomic<bool> measuring{false};
    std::atomic<bool> paused{false};

    // The trace (SGCL_FUZZ_MEMORY_TRACE): a record per traced allocation or
    // free, written by the thread whose hook it is, printed after the run.
    // Before package 1376 a hook printed its stack at once, and only when no
    // other thread was printing (the printing allocates, and a lock in a hook
    // would wait on a printing that allocates): under load whole windows went
    // unprinted, 1 096 057 of 1 137 753 B in one of probe 1374's runs. A
    // record is claimed by a fetch_add on its index and published by its
    // `ready` word; the table comes from mmap at the first use (no malloc in
    // a hook), its pages touched only as records are written. The stack is
    // backtrace()'s (execinfo.h), which on macOS reads the chain of frames
    // in place and allocates nothing (checked: a traced run records as many
    // allocations as it counts, and no record is one of the trace's own);
    // under ASan on glibc its interceptor's buffer comes from the
    // sanitizer's own allocator, which the hooks never see (not run there)
    constexpr size_t TraceFrames = 48;

    struct TraceRecord {
        uint32_t ready;   // 1 once the record is written (__atomic: a word of mmap's zeros)
        uint32_t frames;
        uint64_t thread;
        const volatile void* block;
        size_t size;      // the block's size
        bool free;        // a free, not an allocation
        void* pcs[TraceFrames];
    };

    size_t trace_from = 0;          // SGCL_FUZZ_MEMORY_TRACE
    size_t trace_capacity = 65536;  // SGCL_FUZZ_MEMORY_TRACE_RECORDS: records a run
    size_t trace_peak_stacks = 0;   // SGCL_FUZZ_MEMORY_TRACE_PEAK: 0 prints every record
    TraceRecord* trace_records = nullptr;
    std::atomic<size_t> trace_next{0};   // this run's records claimed, those past the capacity included

    [[maybe_unused]] void trace(const volatile void* p, size_t size, bool free) {
        const size_t i = trace_next.fetch_add(1, std::memory_order_relaxed);
        if (trace_records == nullptr || i >= trace_capacity) {
            return;   // counted as lost by the run's line
        }
        TraceRecord& r = trace_records[i];
        r.thread = uint64_t(uintptr_t(pthread_self()));
        r.block = p;
        r.size = size;
        r.free = free;
        r.frames = free ? 0 : uint32_t(backtrace(r.pcs, int(TraceFrames)));
        __atomic_store_n(&r.ready, 1u, __ATOMIC_RELEASE);
    }
    // what the harness says the library produced, this input
    std::atomic<uint64_t> output_bytes{0};
    // managed bytes allocated while paused, this input
    size_t managed_excluded = 0;
    size_t managed_at_pause = 0;
    // the pauses: they nest (an exact of tests/fuzz/input.h made inside a
    // harness's own unmetered block), and only the outermost one starts and
    // ends the pause. A pause is the whole process's, not its thread's: what
    // any thread allocates while one is open is left out, unmanaged blocks
    // (the hooks see one flag) and managed bytes alike (managed_bytes() is
    // the engine's count for every thread, no thread's own). So a harness
    // opens one only where no library work of the input runs on another
    // thread meanwhile: on its own thread, or on a worker while its thread
    // waits for that worker's task (sigv4_fuzz's SourceReader::async_read).
    // The depth is atomic, so that two threads' pauses (none today) would
    // still make one window, their union
    std::atomic<unsigned> pause_depth{0};

    // The blocks the input allocated and still holds: only their frees are
    // taken off the live bytes. A block allocated before the input (by an
    // earlier input, between inputs, by a cache or a collection's garbage)
    // and freed during it is not the input's: before fix-fuzz-memory-meter
    // its free was taken off too, so that an input freeing what earlier ones
    // left could hold as much again unseen (a json_path seed measured 9.09 MB
    // alone and 0.49 MB as the 24th input of a replay). A block allocated
    // while paused (sgcl_fuzz::unmetered) is not put in, so its free is
    // skipped the same way.
    //
    // A hash set of addresses under a spin lock (the hooks run on any
    // thread), open addressing with linear probing; a slot belongs to the
    // set only when its stamp is the current input's, so that a new input
    // empties it by a new stamp, whatever it holds. Its slots come from mmap
    // (no malloc inside a hook), 64 K at first, doubled at three quarters
    // full: as many blocks as an input holds at once; given back at the next
    // input when the last one held under a sixteenth of them, so that one
    // large input does not keep its table for the rest of the run. A block the set
    // cannot take (its lock held by this thread: a signal handler inside a
    // hook; or mmap refused) is counted all the same and its free not taken
    // off: the figure errs upward only (the add says whether it took it).
    struct HeldSlot {
        const volatile void* block;
        uint64_t stamp;
    };
    HeldSlot* held = nullptr;
    size_t held_slots = 0;
    size_t held_count = 0;
    size_t held_most = 0;   // the most held at once, this input
    uint64_t held_stamp = 1;   // slots start at 0: never the current input's

    size_t held_home(const volatile void* p, size_t mask) {
        const uint64_t k = uint64_t(uintptr_t(p)) * 0x9E3779B97F4A7C15ull;
        return size_t(k >> 32) & mask;
    }

    bool held_used(size_t i) {
        return held[i].stamp == held_stamp;
    }

    // a table of n slots (a power of two), zeroed by mmap; nullptr if refused
    HeldSlot* held_table(size_t n) {
        void* m = mmap(nullptr, n * sizeof(HeldSlot), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        return m == MAP_FAILED ? nullptr : static_cast<HeldSlot*>(m);
    }

    // twice the slots, the current input's blocks moved over; false if refused
    bool held_grow() {
        const size_t n = held_slots == 0 ? size_t(1) << 16 : held_slots * 2;
        HeldSlot* t = held_table(n);
        if (t == nullptr) {
            return false;
        }
        for (size_t i = 0; i < held_slots; ++i) {
            if (held_used(i)) {
                size_t j = held_home(held[i].block, n - 1);
                while (t[j].stamp == held_stamp) {
                    j = (j + 1) & (n - 1);
                }
                t[j] = held[i];
            }
        }
        if (held != nullptr) {
            munmap(held, held_slots * sizeof(HeldSlot));
        }
        held = t;
        held_slots = n;
        return true;
    }

    // The lock is the holding thread's id (0: free), taken and named in one
    // step. libFuzzer's timeout runs its report in a signal handler on the
    // thread it interrupts, and the handler allocates and frees (the unit it
    // saves): when that thread is inside a hook holding the lock, the
    // handler's hook sees its own id and goes on without the set (the block
    // is counted as any other; the process is about to end) instead of
    // spinning for good, which hung a slow input until -max_total_time
    // (close-txt2, tests/fuzz/timeout_check.sh). pthread_self allocates
    // nothing and may be called in a signal handler.
    std::atomic<uintptr_t> held_lock{0};

    class HeldGuard {
    public:
        HeldGuard() {
            const uintptr_t me = uintptr_t(pthread_self());
            uintptr_t expected = 0;
            while (!held_lock.compare_exchange_weak(expected, me, std::memory_order_acquire, std::memory_order_relaxed)) {
                if (expected == me) {
                    return;   // this thread holds it: a signal handler inside a hook
                }
                expected = 0;
            }
            _held = true;
        }

        HeldGuard(const HeldGuard&) = delete;
        HeldGuard& operator=(const HeldGuard&) = delete;

        ~HeldGuard() {
            if (_held) {
                held_lock.store(0, std::memory_order_release);
            }
        }

        explicit operator bool() const {
            return _held;
        }

    private:
        bool _held = false;
    };

    // puts the input's new block in (false when it could not)
    bool hold(const volatile void* p) {
        HeldGuard g;
        if (!g || ((held_count + 1) * 4 > held_slots * 3 && !held_grow())) {
            return false;
        }
        const size_t mask = held_slots - 1;
        size_t i = held_home(p, mask);
        while (held_used(i) && held[i].block != p) {
            i = (i + 1) & mask;
        }
        if (!held_used(i)) {
            held[i] = {p, held_stamp};
            ++held_count;
            held_most = std::max(held_most, held_count);
        }
        return true;
    }

    // true when p is a block of the input (and takes it out: the entries
    // after it in its run moved back, no tombstones)
    bool release(const volatile void* p) {
        HeldGuard g;
        if (!g || held_count == 0) {
            return false;
        }
        const size_t mask = held_slots - 1;
        size_t i = held_home(p, mask);
        while (!held_used(i) || held[i].block != p) {
            if (!held_used(i)) {
                return false;
            }
            i = (i + 1) & mask;
        }
        for (size_t j = (i + 1) & mask; held_used(j); j = (j + 1) & mask) {
            const size_t home = held_home(held[j].block, mask);
            // j's entry may fill the hole at i when its home is not in (i, j]
            if (((j - home) & mask) >= ((j - i) & mask)) {
                held[i] = held[j];
                i = j;
            }
        }
        held[i].stamp = 0;
        --held_count;
        return true;
    }

    // a new input: the set empty, whatever it held (O(1): a new stamp);
    // a table grown past 64 K slots for an earlier input is given back
    // when the last input held under a sixteenth of it (hold grows a new
    // one of 64 K when needed)
    void release_all() {
        HeldGuard g;   // never on a thread inside a hook: taken
        if (held_slots > (size_t(1) << 16) && held_most * 16 < held_slots) {
            munmap(held, held_slots * sizeof(HeldSlot));
            held = nullptr;
            held_slots = 0;
        }
        ++held_stamp;
        held_count = 0;
        held_most = 0;
    }

#if defined(SGCL_ASAN)
    void malloc_hook(const volatile void* p, size_t size) {
        if (!measuring.load(std::memory_order_relaxed)) {
            return;
        }
        // a block of a pause (not the input's) is neither counted nor held,
        // so its free is skipped too
        if (paused.load(std::memory_order_relaxed)) {
            return;
        }
        if (trace_from && size >= trace_from) {
            trace(p, size, false);
        }
        (void)hold(p);   // one the set cannot take is counted all the same, its free not taken off
        allocated.fetch_add(size, std::memory_order_relaxed);
        int64_t now = live.fetch_add(int64_t(size), std::memory_order_relaxed) + int64_t(size);
        int64_t seen = peak.load(std::memory_order_relaxed);
        while (now > seen && !peak.compare_exchange_weak(seen, now, std::memory_order_relaxed)) {
        }
    }

    void free_hook(const volatile void* p) {
        if (!measuring.load(std::memory_order_relaxed) || !release(p)) {
            return;   // not a block of the input's: not taken off
        }
        const size_t size = __sanitizer_get_allocated_size(const_cast<const void*>(p));
        if (trace_from && size >= trace_from) {
            trace(p, size, true);
        }
        live.fetch_sub(int64_t(size), std::memory_order_relaxed);
    }
#endif

    size_t managed_bytes() {
#if !defined(NDEBUG)
        return sgcl::detail::debug_process_allocated_bytes.load(std::memory_order_relaxed);
#else
        return 0;
#endif
    }

    const Settings& settings() {
        static const Settings s = [] {
            Settings s = read_settings();
            if (s.mode == Mode::off) {
                return s;
            }
            if (const char* t = std::getenv("SGCL_FUZZ_MEMORY_TRACE"); t != nullptr && parse_size(t, 0) > 0) {
                if (const char* n = std::getenv("SGCL_FUZZ_MEMORY_TRACE_RECORDS")) {
                    trace_capacity = std::max<size_t>(parse_size(n, trace_capacity), 1);
                }
                if (const char* n = std::getenv("SGCL_FUZZ_MEMORY_TRACE_PEAK")) {
                    trace_peak_stacks = parse_size(n, 0);
                }
                void* m = mmap(nullptr, trace_capacity * sizeof(TraceRecord), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
                if (m == MAP_FAILED) {
                    std::fprintf(stderr, "sgcl fuzz memory: no room for %zu trace records; no trace\n", trace_capacity);
                } else {
                    trace_records = static_cast<TraceRecord*>(m);
                    trace_from = parse_size(t, 0);
                    void* first[1];
                    (void)backtrace(first, 1);   // whatever its first call sets up, before any hook
                }
            }
#if defined(SGCL_ASAN)
            if (!__sanitizer_install_malloc_and_free_hooks(malloc_hook, free_hook)) {
                std::fprintf(stderr, "sgcl fuzz memory: ASan took no more hooks; unmanaged memory not counted\n");
            }
#else
            std::fprintf(stderr, "sgcl fuzz memory: built without ASan; unmanaged memory not counted\n");
#endif
#if defined(NDEBUG)
            std::fprintf(stderr, "sgcl fuzz memory: built with NDEBUG; managed memory not counted\n");
#endif
            return s;
        }();
        return s;
    }
}

// For tests/fuzz/timeout_check.cpp alone: n turns of a loop with the
// held set's lock held, as a long search of the old exclusion set once held it, so that
// libFuzzer's alarm lands inside the lock and its handler's hooks meet it
// (HeldGuard: the holding thread goes on without the set)
extern "C" void sgcl_fuzz_memory_hold_lock(unsigned n) {
    HeldGuard g;
    volatile unsigned sink = 0;
    for (unsigned i = 0; i < n; ++i) {
        sink = sink + i;
    }
}

extern "C" void sgcl_fuzz_memory_output(size_t bytes) {
    output_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

// Pauses nest: only the outermost guard's end ends the pause (a depth, reset per input);
// the managed memory left out is what any thread allocated meanwhile
extern "C" void sgcl_fuzz_memory_pause(bool on) {
    if (on) {
        if (pause_depth.fetch_add(1, std::memory_order_acq_rel) == 0) {
            managed_at_pause = managed_bytes();
            paused.store(true, std::memory_order_relaxed);
        }
    } else {
        unsigned d = pause_depth.load(std::memory_order_relaxed);
        while (d && !pause_depth.compare_exchange_weak(d, d - 1, std::memory_order_acq_rel)) {
        }
        if (d == 1) {
            paused.store(false, std::memory_order_relaxed);
            managed_excluded += managed_bytes() - managed_at_pause;
        }
    }
}

// What codec's decoders made on this thread for their results (an image,
// the rows or pixels gathered before it): src/codec/detail/input.h,
// declared here so that this file needs none of codec's headers. Every
// harness links the library, codec with it
namespace sgcl::inline v1::codec::detail {
    size_t& output_made() noexcept;
}

namespace {
    struct Amounts {
        int result;
        size_t unmanaged_peak;
        size_t unmanaged_total;
        size_t managed;
        size_t output;

        size_t peak() const {
            return unmanaged_peak + managed;
        }

        size_t total() const {
            return unmanaged_total + managed;
        }
    };

    void print_stack(const TraceRecord& r) {
        for (uint32_t f = 0; f < r.frames; ++f) {
            char where[512] = "";
#if defined(SGCL_ASAN)
            __sanitizer_symbolize_pc(r.pcs[f], "%p %F %L", where, sizeof where);
#endif
            if (where[0] == 0) {
                std::snprintf(where, sizeof where, "%p", r.pcs[f]);
            }
            std::fprintf(stderr, "    #%u %s\n", f, where);
        }
    }

    template<class T>
    T* trace_table(size_t n) {
        void* m = mmap(nullptr, n * sizeof(T), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        return m == MAP_FAILED ? nullptr : static_cast<T*>(m);
    }

    size_t trace_slots(size_t n) {
        size_t s = 16;
        while (s < 2 * n) {
            s *= 2;
        }
        return s;
    }

    // SGCL_FUZZ_MEMORY_TRACE_PEAK: the blocks live at the trace's peak, by
    // stack. The first pass sums the records in their order (a block's
    // allocation is recorded before the allocator returns it, its free
    // before the allocator takes it back, so a reused address comes after
    // its free) and finds the record of the peak; the second replays them
    // up to it into a table of live blocks (address -> record; a free leaves
    // its slot's address with no record, so that probing goes on past it);
    // the third groups what is left by its stack
    void print_trace_peak(size_t kept) {
        struct Live {
            const volatile void* block;   // nullptr: empty
            size_t record;                // SIZE_MAX: freed
        };
        struct Group {
            uint64_t hash;
            size_t record;   // SIZE_MAX: empty; else the group's first block
            size_t bytes;
            size_t blocks;
            bool threads;    // its blocks on more than one thread
        };
        int64_t sum = 0;
        int64_t top = 0;
        size_t at = 0;
        for (size_t i = 0; i < kept; ++i) {
            const TraceRecord& r = trace_records[i];
            if (__atomic_load_n(&r.ready, __ATOMIC_ACQUIRE) == 0) {
                continue;
            }
            sum += r.free ? -int64_t(r.size) : int64_t(r.size);
            if (sum > top) {
                top = sum;
                at = i + 1;
            }
        }
        const size_t live_slots = trace_slots(at);
        Live* live_blocks = trace_table<Live>(live_slots);
        if (live_blocks == nullptr) {
            std::fprintf(stderr, "sgcl fuzz memory: no room to sum the trace at its peak\n");
            return;
        }
        auto home = [](const volatile void* p, size_t mask) {
            return size_t((uint64_t(uintptr_t(p)) * 0x9E3779B97F4A7C15ull) >> 32) & mask;
        };
        for (size_t i = 0; i < at; ++i) {
            const TraceRecord& r = trace_records[i];
            if (__atomic_load_n(&r.ready, __ATOMIC_ACQUIRE) == 0) {
                continue;
            }
            size_t j = home(r.block, live_slots - 1);
            if (r.free) {
                while (live_blocks[j].block != nullptr && (live_blocks[j].block != r.block || live_blocks[j].record == SIZE_MAX)) {
                    j = (j + 1) & (live_slots - 1);
                }
                if (live_blocks[j].block != nullptr) {
                    live_blocks[j].record = SIZE_MAX;
                }
            } else {
                while (live_blocks[j].block != nullptr) {
                    j = (j + 1) & (live_slots - 1);
                }
                live_blocks[j] = {r.block, i};
            }
        }
        size_t count = 0;
        for (size_t j = 0; j < live_slots; ++j) {
            count += live_blocks[j].block != nullptr && live_blocks[j].record != SIZE_MAX;
        }
        const size_t group_slots = trace_slots(count);
        Group* groups = trace_table<Group>(group_slots);
        if (groups == nullptr) {
            munmap(live_blocks, live_slots * sizeof(Live));
            std::fprintf(stderr, "sgcl fuzz memory: no room to sum the trace at its peak\n");
            return;
        }
        for (size_t g = 0; g < group_slots; ++g) {
            groups[g].record = SIZE_MAX;
        }
        size_t stacks = 0;
        for (size_t j = 0; j < live_slots; ++j) {
            if (live_blocks[j].block == nullptr || live_blocks[j].record == SIZE_MAX) {
                continue;
            }
            const TraceRecord& r = trace_records[live_blocks[j].record];
            uint64_t h = 0xcbf29ce484222325ull ^ r.frames;
            for (uint32_t f = 0; f < r.frames; ++f) {
                h = (h ^ uint64_t(uintptr_t(r.pcs[f]))) * 0x100000001b3ull;
            }
            size_t g = size_t(h >> 20) & (group_slots - 1);
            for (;; g = (g + 1) & (group_slots - 1)) {
                if (groups[g].record == SIZE_MAX) {
                    groups[g] = {h, live_blocks[j].record, 0, 0, false};
                    ++stacks;
                    break;
                }
                const TraceRecord& q = trace_records[groups[g].record];
                if (groups[g].hash == h && q.frames == r.frames && std::memcmp(q.pcs, r.pcs, r.frames * sizeof(void*)) == 0) {
                    groups[g].threads |= q.thread != r.thread;
                    break;
                }
            }
            groups[g].bytes += r.size;
            ++groups[g].blocks;
        }
        std::fprintf(stderr, "sgcl fuzz memory: at the trace's peak, after %zu of its records: %lld bytes in %zu blocks, %zu stacks; the %zu holding the most:\n",
                     at, (long long)top, count, stacks, std::min(stacks, trace_peak_stacks));
        for (size_t n = 0; n < std::min(stacks, trace_peak_stacks); ++n) {
            size_t best = SIZE_MAX;
            for (size_t g = 0; g < group_slots; ++g) {
                if (groups[g].record != SIZE_MAX && groups[g].blocks != 0 && (best == SIZE_MAX || groups[g].bytes > groups[best].bytes)) {
                    best = g;
                }
            }
            const TraceRecord& r = trace_records[groups[best].record];
            std::fprintf(stderr, "sgcl fuzz memory: %zu bytes in %zu blocks from this stack, on thread %llx%s\n", groups[best].bytes, groups[best].blocks,
                         (unsigned long long)r.thread, groups[best].threads ? " and others" : "");
            print_stack(r);
            groups[best].blocks = 0;   // printed
        }
        munmap(groups, group_slots * sizeof(Group));
        munmap(live_blocks, live_slots * sizeof(Live));
    }

    // The run's trace, printed after the run (the stacks symbolized by
    // ASan's symbolizer, a frame it cannot name as its module and offset);
    // what the printing allocates is no run's, as measuring is off
    void print_trace(unsigned number) {
        const size_t claimed = trace_next.load(std::memory_order_acquire);
        const size_t kept = std::min(claimed, trace_capacity);
        size_t written = 0;
        for (size_t i = 0; i < kept; ++i) {
            written += __atomic_load_n(&trace_records[i].ready, __ATOMIC_ACQUIRE);
        }
        std::fprintf(stderr, "sgcl fuzz memory: the trace of run %u of the input: %zu records, %zu lost (%zu past the %zu a run, %zu not finished)\n",
                     number, written, claimed - written, claimed - kept, trace_capacity, kept - written);
        if (trace_peak_stacks != 0) {
            print_trace_peak(kept);
            return;
        }
        for (size_t i = 0; i < kept; ++i) {
            TraceRecord& r = trace_records[i];
            if (__atomic_load_n(&r.ready, __ATOMIC_ACQUIRE) == 0) {
                continue;
            }
            std::fprintf(stderr, "sgcl fuzz memory: %s of %zu bytes at %p on thread %llx\n", r.free ? "a free" : "an allocation", r.size,
                         const_cast<const void*>(r.block), (unsigned long long)r.thread);
            print_stack(r);
        }
    }

    // one call of the harness, measured
    Amounts run(const uint8_t* data, size_t size, unsigned number) {
        if (trace_records != nullptr) {
            const size_t used = std::min(trace_next.load(std::memory_order_relaxed), trace_capacity);
            for (size_t i = 0; i < used; ++i) {
                __atomic_store_n(&trace_records[i].ready, 0u, __ATOMIC_RELAXED);
            }
            trace_next.store(0, std::memory_order_relaxed);
        }
        release_all();
        output_bytes.store(0, std::memory_order_relaxed);
        sgcl::codec::detail::output_made() = 0;
        managed_excluded = 0;
        const int64_t live0 = live.load(std::memory_order_relaxed);
        peak.store(live0, std::memory_order_relaxed);
        const uint64_t allocated0 = allocated.load(std::memory_order_relaxed);
        const size_t managed0 = managed_bytes();
        measuring.store(true, std::memory_order_relaxed);
        const int result = sgcl_fuzz_harness_one_input(data, size);
        measuring.store(false, std::memory_order_relaxed);
        paused.store(false, std::memory_order_relaxed);
        pause_depth.store(0, std::memory_order_relaxed);
        const int64_t p = peak.load(std::memory_order_relaxed) - live0;
        // the output: what the harness reported, or what codec's decoders
        // made when that is more (quality-1 Q11: a decode that fails returns
        // no image whose size the harness could report, and its memory was
        // weighed against the input alone; a decoder makes its image only as
        // its data proves it, DESIGN 561 (3))
        const size_t reported = size_t(output_bytes.load(std::memory_order_relaxed));
        const size_t made = sgcl::codec::detail::output_made();
        const Amounts a{result, p > 0 ? size_t(p) : 0, size_t(allocated.load(std::memory_order_relaxed) - allocated0),
                        managed_bytes() - managed0 - managed_excluded, std::max(reported, made)};
        if (trace_records != nullptr) {
            print_trace(number);
        }
        return a;
    }

    // the unit the bound is per: the input, or the input and what the library produced
    double unit(const Settings& s, size_t size, const Amounts& a) {
        return double(size) + (s.per_output ? double(a.output) : 0.0);
    }

    bool over(const Settings& s, size_t size, const Amounts& a) {
        const double u = unit(s, size, a);
        return double(a.peak()) > s.ratio * u + double(s.slack) ||
               (s.total_ratio > 0 && double(a.total()) > s.total_ratio * u + double(s.slack));
    }

    // the run of the smallest peak among the first n
    const Amounts& least(const Amounts* runs, unsigned n) {
        unsigned best = 0;
        for (unsigned i = 1; i < n; ++i) {
            if (runs[i].peak() < runs[best].peak()) {
                best = i;
            }
        }
        return runs[best];
    }

    // how many of the runs the check makes: the first, then one more while
    // the last stays over, Runs in all at most
    unsigned check_runs(const Settings& s, size_t size, const Amounts* runs, unsigned made) {
        unsigned n = 1;
        while (n < made && n < Runs && over(s, size, runs[n - 1])) {
            ++n;
        }
        return n;
    }
}

// An input above the bound is run again while it stays over, Runs runs in
// all, and refused only when every one of them was over, judged by the run
// with the smallest peak; the message gives every run's amounts. A cost of
// the input itself is in every run; what the process or a thread makes once
// (the collector's heap and threads at the first managed allocation, a
// module's tables built on first use, a worker's start and its first
// objects of a type) falls on one run, whichever is open (the head of this
// file). The report runs every input twice at least, the first holding what
// the process makes once, and more as the check would.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const Settings& s = settings();
    if (s.mode == Mode::off) {
        return sgcl_fuzz_harness_one_input(data, size);
    }
    Amounts runs[MostReportRuns];
    unsigned made = 0;
    if (s.mode == Mode::report && s.report_runs > 0) {
        // two at least, as the report without the switch, and past k while
        // the check would still run the input again, so that over= is the
        // check's verdict whatever k is (fix round 1 of package 1376: with
        // k = 1 or 2 an input over in its first two runs and under in its
        // third was reported over=1, which the check passes)
        const unsigned at_least = std::max(s.report_runs, 2u);
        while (made < at_least || (made < Runs && check_runs(s, size, runs, made) == made && over(s, size, runs[made - 1]))) {
            runs[made] = run(data, size, made + 1);
            const Amounts& a = runs[made++];
            std::fprintf(stderr, "sgcl_fuzz_memory_run run=%u size=%zu peak=%zu total=%zu unmanaged_peak=%zu unmanaged_total=%zu managed=%zu output=%zu over=%d\n",
                         made, size, a.peak(), a.total(), a.unmanaged_peak, a.unmanaged_total, a.managed, a.output, int(over(s, size, a)));
        }
    } else {
        const unsigned at_least = s.mode == Mode::report ? 2 : 1;
        do {
            runs[made] = run(data, size, made + 1);
            ++made;
        } while (made < at_least || (made < Runs && over(s, size, runs[made - 1])));
    }
    // the check refuses the input when every run it made was over
    const unsigned judged = check_runs(s, size, runs, made);
    bool refused = true;
    for (unsigned i = 0; i < judged; ++i) {
        refused = refused && over(s, size, runs[i]);
    }
    if (s.mode == Mode::report) {
        const Amounts& a = least(runs, std::max(judged, std::min(made, 2u)));
        char peaks[MostReportRuns * 21] = "";
        for (unsigned i = 0, at = 0; i < made && at < sizeof peaks; ++i) {
            at += unsigned(std::snprintf(peaks + at, sizeof peaks - at, i ? ",%zu" : "%zu", runs[i].peak()));
        }
        std::fprintf(stderr, "sgcl_fuzz_memory size=%zu peak=%zu total=%zu unmanaged_peak=%zu unmanaged_total=%zu managed=%zu output=%zu over=%d runs=%u peaks=%s\n",
                     size, a.peak(), a.total(), a.unmanaged_peak, a.unmanaged_total, a.managed, a.output, int(refused), made, peaks);
        return a.result;
    }
    if (refused) {
        const Amounts& a = least(runs, made);
        const double u = unit(s, size, a);
        std::fprintf(stderr,
                     "sgcl fuzz memory: an input of %zu bytes (%zu produced) held a peak of %zu bytes (unmanaged %zu, managed %zu) "
                     "and allocated %zu (unmanaged %zu, managed %zu) in the least of its %u runs, every one over; bound: peak %.0f x %.0f + %zu = %.0f, total %s. "
                     "Per harness in tests/fuzz/memory_bounds.txt; SGCL_FUZZ_MEMORY=0 turns the check off (tests/fuzz/memory.cpp)\n",
                     size, a.output, a.peak(), a.unmanaged_peak, a.managed, a.total(), a.unmanaged_total, a.managed, made,
                     s.ratio, u, s.slack, s.ratio * u + double(s.slack), s.total_ratio > 0 ? "checked" : "not checked");
        for (unsigned i = 0; i < made; ++i) {
            std::fprintf(stderr, "sgcl fuzz memory: run %u: peak %zu (unmanaged %zu, managed %zu), total %zu (unmanaged %zu), produced %zu\n", i + 1,
                         runs[i].peak(), runs[i].unmanaged_peak, runs[i].managed, runs[i].total(), runs[i].unmanaged_total, runs[i].output);
        }
        std::abort();
    }
    return runs[made - 1].result;
}
