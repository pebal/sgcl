//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the collector, its thread and
// its helpers, whose state (mutexes, condition variables, the lists of a
// cycle, the statistics) no program's code reads. What the headers' inline
// code needs of it, sgcl/core/detail/collector.h declares: the instance,
// delete_unique, the wake and the allocation's collection (DESIGN 571
// addendum: the heavy standard headers stay in the library's sources).
#include <sgcl/core/detail/collector.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <src/core/detail/library_settings.h>   // the settings of the library's build (DESIGN 573)
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/cell_block.h>
#include <sgcl/core/detail/child_pointers.h>
#include <sgcl/core/detail/states.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/detail/weak_cell.h>
#include <src/core/detail/thread_id.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <ratio>
#include <string>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <thread>
#include <tuple>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__x86_64__) && defined(__SSE4_2__)
#include <nmmintrin.h>
#endif

#if SGCL_LOG_PRINT_LEVEL > 0
#include <sgcl/core/detail/diagnostics.h>
#include <iomanip>
#include <iostream>
#include <sstream>
#endif

namespace sgcl::inline v1::detail {
    // The collector's reads of a weak cell (weak_cell.h)
    // The word as it is: the address, the address with the block
    // (WeakBlocked: this cycle's walk found the target unreachable and the
    // cycle has not settled), or the address with the expiry bit
    // (WeakExpired), which the walk tests before it looks at anything the
    // address names
    SGCL_NO_SANITIZE inline void* WeakCell::collector_word() const noexcept {
        auto p = (void*)os::load_word(&target);
        std::atomic_thread_fence(std::memory_order_acquire);
        return p;
    }

    // The word, the block taken off
    SGCL_NO_SANITIZE inline void* WeakCell::collector_target() const noexcept {
        return weak_address(collector_word());
    }
}

namespace sgcl::inline v1::detail::os {
    // The words of [begin, end) that lie in [base, base + size), each
    // handed to f: the stack scan. Eight words a step with the range test
    // on vectors (NEON on arm64, SSE4.2 on x86-64), the words read one by
    // one only in a step that holds a hit; a stack is mostly data and
    // pointers elsewhere. Hidden from the sanitizers like load_word: the
    // words are another thread's stack, read while it runs.
    template<class F>
    SGCL_NO_SANITIZE inline void scan_heap_words(uintptr_t begin, uintptr_t end, uintptr_t base, size_t size, F&& f) noexcept {
#if defined(__aarch64__) && defined(__ARM_NEON)
        const uint64x2_t vbase = vdupq_n_u64(base);
        const uint64x2_t vsize = vdupq_n_u64(size);
        for (; begin + 8 * sizeof(uintptr_t) <= end; begin += 8 * sizeof(uintptr_t)) {
            auto p = (const uint64_t*)begin;
            auto m0 = vcltq_u64(vsubq_u64(vld1q_u64(p), vbase), vsize);
            auto m1 = vcltq_u64(vsubq_u64(vld1q_u64(p + 2), vbase), vsize);
            auto m2 = vcltq_u64(vsubq_u64(vld1q_u64(p + 4), vbase), vsize);
            auto m3 = vcltq_u64(vsubq_u64(vld1q_u64(p + 6), vbase), vsize);
            auto any = vorrq_u64(vorrq_u64(m0, m1), vorrq_u64(m2, m3));
            if (vmaxvq_u32(vreinterpretq_u32_u64(any))) [[unlikely]] {
                for (int i = 0; i < 8; ++i) {
                    auto w = (uintptr_t)p[i];
                    if (w - base < size) {
                        f(w);
                    }
                }
            }
        }
#elif defined(__x86_64__) && defined(__SSE4_2__)
        // unsigned (w - base) < size as a signed compare of the values with the sign bit flipped
        const __m128i vbase = _mm_set1_epi64x((long long)base);
        const __m128i flip = _mm_set1_epi64x((long long)0x8000000000000000ull);
        const __m128i vsize = _mm_xor_si128(_mm_set1_epi64x((long long)size), flip);
        for (; begin + 8 * sizeof(uintptr_t) <= end; begin += 8 * sizeof(uintptr_t)) {
            auto p = (const __m128i*)begin;
            __m128i any = _mm_setzero_si128();
            for (int i = 0; i < 4; ++i) {
                auto d = _mm_xor_si128(_mm_sub_epi64(_mm_loadu_si128(p + i), vbase), flip);
                any = _mm_or_si128(any, _mm_cmpgt_epi64(vsize, d));
            }
            if (!_mm_testz_si128(any, any)) [[unlikely]] {
                auto q = (const uintptr_t*)begin;
                for (int i = 0; i < 8; ++i) {
                    auto w = q[i];
                    if (w - base < size) {
                        f(w);
                    }
                }
            }
        }
#endif
        for (; begin < end; begin += sizeof(uintptr_t)) {
            auto w = load_word((const void*)begin);
            if (w - base < size) {
                f(w);
            }
        }
    }
}

namespace sgcl::inline v1::detail {
    // The policy of the collector's helpers (Collector::WorkerPool), apart
    // from the threads so that the tests read its arithmetic: whether they
    // are on, and how many a pass takes. Once per cycle decide() sees the
    // live memory and whether the cycle before ended behind (with the wake
    // rule met already, so that this one starts without a sleep). Off, the
    // helpers switch on with growth (config::helpers_growth_threshold over
    // the lowest live memory seen since they were last switched off) or
    // with a cycle behind. On, the budget of helpers per pass stands on a
    // ladder, rung k = min(ceiling, config::helpers_budget_start << k):
    // switched on at rung 0, one rung up for a cycle behind in which the
    // collector lost ground (below), one rung down for every two cycles in
    // a row not behind and a full cycle not behind since the last step
    // down (below), off from rung 0; the way down is the way up in
    // reverse (24 hardware threads: 2, 4, 8, 16, 23 and 23, 16, 8, 4, 2,
    // off). A collector left alone behind a fast allocator fell further
    // behind from cycle to cycle, and all the helpers at once for a short
    // burst cost CPU the burst did not need: the budget grows with the
    // cycles the collector loses ground and shrinks as it keeps up.
    //
    // A step down waits for a full cycle that ended calm (DESIGN 1642,
    // 1645): every step down by one rung, and off from rung 0, needs a
    // full cycle that ended with the wake rule not met since the previous
    // step down, and none while the last full cycle ended behind. The
    // young cycles of a large live set that stays flat are cheap and calm;
    // counted alone, they stepped the rung down to 2 helpers or none, the
    // full cycle then marked tens of millions of objects almost alone, the
    // mutators' garbage piled up through it, and the rung never climbed
    // back, since a flat heap never doubles from its level (large_tree, a
    // tree of 2^24 nodes and 4 mutators: a peak of 3.5 to 4.0 GB in three
    // runs of four, 1.9 GB in the fourth; with the condition 1.2 to 1.3 GB,
    // the wall time 2.2 s against 2.3 to 2.8 s, the collector's CPU 8 s
    // against 5 s).
    // At most one rung a full cycle, so a rung held by a full cycle that
    // ended behind stays through the young cycles that follow it; a rung is
    // a ceiling (a pass takes the fewer of the budget and its work), so a
    // held rung costs CPU only where a pass has the work. The growth rule
    // (a rung up) is unchanged.
    //
    // Behind alone is no reason to climb: a tight allocation loop ends
    // nearly every cycle with the wake rule just met while the collector
    // keeps up and the heap stays flat (4 threads of 256-byte objects: the
    // budget ran to the ceiling and the collector's CPU doubled for
    // nothing). Lost ground is the live memory at a cycle's start, the
    // pages in use by the allocators (MemoryCounters::live_bytes: what
    // the previous cycle's sweep left, and what was allocated since; with
    // the collector behind there is no sleep between the two) past twice
    // the level the current rung was taken at, and 4 MB (GrowthSlack):
    // the helpers double with the heap the collector leaves behind. The
    // level is the live memory when the helpers switched on or the budget
    // last moved: a collector that keeps up at the rung leaves the heap
    // where it was, one that does not leaves it higher at every cycle.
    // Against the previous cycle instead, every spike of the noise (a
    // cycle that started late: twice the pages, then back) was a rung, and
    // a collector behind at every cycle, never calm, kept each one;
    // against the level, only a spike past every earlier one is. Doubling,
    // not a small margin: a program's first cycles grow the heap by a
    // third at every cycle as its cycles lengthen (4 threads of 256-byte
    // objects: 10 MB to 76 MB in five cycles), which an eighth took for
    // lost ground at each one, to the ceiling, where base, at most 8
    // helpers, was faster and took half the CPU; doubling gives 4 and 8
    // there and climbs the 24-thread heap of gigabytes to the ceiling. The
    // level is never taken below config::helpers_growth_threshold, the
    // growth that switches the helpers on: the first cycles of a program
    // start from a heap of a megabyte or two, and doublings from there
    // (2, 4, 8 MB...) were rungs a heap of tens of megabytes passed in its
    // warm-up alone (4 threads of 256-byte objects: the budget at 16
    // within the first cycles, 16 helper threads made and woken at every
    // pass, the collector's CPU +28% over base in a run of 40 ms; with the
    // floor 4 helpers, CPU 0.21 s against base's 0.30). A cycle behind
    // without lost ground holds the rung: it neither climbs nor counts as
    // calm.
    class HelperBudget {
    public:
        // The marking numbers its threads in a byte, the helpers and the
        // collector's own from 1, 0 and Page::Listed taken (collector.h:
        // _mark_reachable): 253 helpers at most
        static constexpr unsigned MaxCeiling = Page::Listed - 2;

        // The live memory past twice the rung's level that counts as lost
        // ground: 64 pages, so that a small heap's noise (a few pages
        // either way at every cycle) is not taken for it
        static constexpr int64_t GrowthSlack = int64_t(64) * (int64_t)config::page_size;

        SGCL_INLINE_HOT explicit HelperBudget(unsigned ceiling) noexcept
        : _ceiling(std::clamp(ceiling, 1u, MaxCeiling))
        , _start(std::clamp(settings::helpers_budget_start, 1u, _ceiling)) {
        }

        // The most helpers: config::sweep_threads_max, or one less than the
        // hardware threads (the collector's own thread is the one), at least 1
        SGCL_API static unsigned default_ceiling() noexcept;

        // Once per cycle, at its start: `live` the live memory now
        // (MemoryCounters::live_bytes), `behind` the cycle before ended
        // with the wake rule met, `full` the cycle before was a full one.
        // `full` true for every cycle is the rule without the full cycle's
        // condition (every calm cycle counts as a calm full one), which the
        // tests of the rest of the rule call by leaving it out
        void decide(int64_t live, bool behind, bool full = true) noexcept {
            if constexpr(settings::helpers_growth_threshold == 0) {   // always on, at the ceiling (measurements, tests)
                _on = true;
                while (_rung_value(_rung) < _ceiling) {
                    ++_rung;
                }
                return;
            }
            if (!_on) {
                _live_floor = std::min(_live_floor, live);
                if (behind || live - _live_floor >= (int64_t)settings::helpers_growth_threshold) {
                    _on = true;
                    _rung = 0;
                    _rested = 0;
                    _rung_live = _level_of(live);
                }
                return;
            }
            if (behind) {
                _rested = 0;
                if (full) {
                    _full_calm = false;   // the last full cycle ended behind: no step down until one ends calm
                }
                if (_rung_value(_rung) < _ceiling && live - _rung_live > _rung_live + GrowthSlack) {
                    ++_rung;
                    _rung_live = _level_of(live);
                }
                return;
            }
            if (full) {
                _full_calm = true;
            }
            _rested = std::min(_rested + 1, 2u);   // two calm cycles counted before the calm full one wait for it
            if (_rested < 2 || !_full_calm) {
                return;
            }
            _rested = 0;   // every rung down takes two calm cycles of its own
            _full_calm = false;   // and a calm full cycle of its own
            if (_rung) {
                --_rung;
                _rung_live = _level_of(live);
            } else {
                _on = false;
                _live_floor = live;   // the growth measured from here on
            }
        }

        // The helpers a pass takes for `units` of work: 0 below `threshold`,
        // otherwise one per quarter of the threshold, up to the ceiling and
        // the budget. `regardless`: the work does not come from allocation
        // (stack scanning), so the policy does not apply to it: the work
        // alone, up to the ceiling. `forced` (the stepper): that many, up to
        // the ceiling, whatever the work. `releasing`: the releaser's thread
        // gives a batch back meanwhile (Collector::PageReleaser) and counts
        // against the ceiling, so that the collector, its helpers and the
        // releaser are never more runnable threads than the hardware has:
        // one fewer, but for the forced count.
        SGCL_INLINE_HOT unsigned workers(size_t units, size_t threshold, bool regardless, unsigned forced, bool releasing = false) const noexcept {
            if (forced) {
                return std::min(forced, _ceiling);
            }
            if (units < threshold || (!_on && !regardless)) {
                return 0;
            }
            auto ceiling = releasing ? _ceiling - 1 : _ceiling;
            auto work = (unsigned)std::min<size_t>(ceiling, units / (threshold / 4));
            return regardless ? work : std::min(work, budget());
        }

        SGCL_INLINE_HOT bool enabled() const noexcept {
            return _on;
        }

        // The helpers a pass of the policy may take now; 0 while off
        SGCL_INLINE_HOT unsigned budget() const noexcept {
            return _on ? _rung_value(_rung) : 0;
        }

        SGCL_INLINE_HOT unsigned ceiling() const noexcept {
            return _ceiling;
        }

    private:
        // The level a rung is taken at: the live memory, at least the
        // growth that switches the helpers on
        SGCL_INLINE_HOT static int64_t _level_of(int64_t live) noexcept {
            return std::max(live, (int64_t)settings::helpers_growth_threshold);
        }

        // _start << k stays under twice the ceiling: k grows only while
        // the rung is below it
        SGCL_INLINE_HOT unsigned _rung_value(unsigned k) const noexcept {
            return std::min(_ceiling, _start << k);
        }

        unsigned _ceiling;
        unsigned _start;         // rung 0: config::helpers_budget_start within [1, ceiling]
        bool _on = false;
        unsigned _rung = 0;
        unsigned _rested = 0;    // cycles in a row ended with the wake rule not met, since the last rung down (held at 2)
        bool _full_calm = false; // a full cycle ended calm since the last step down, and none ended behind after it
        int64_t _live_floor = 0;
        int64_t _rung_live = 0;  // the live memory when the rung was taken (switched on, a rung up or down), at least helpers_growth_threshold
    };

    class Collector {
    public:
        using PauseGuard = std::unique_ptr<std::mutex, std::function<void(std::mutex*)>>;

        SGCL_API Collector();

        // Out of the sleep between cycles. Under _sleep_mutex: the collector
        // reads the predicate of its wait under it and then blocks, and a
        // wake between the two, without the lock, was lost until the
        // sleep's timeout (measured: a stepper made right after another
        // waited for a collector asleep for the long sleep time). A mutex
        // of its own, not _mutex: a pause_guard holds _mutex for as long
        // as its holder keeps it (get_live_objects), and every allocation
        // that took a page past the wake rule waited for it, the holder's
        // own one for ever (tests/core/engine_exit.cpp).
        SGCL_NOINLINE void _wake() noexcept {
            std::lock_guard<std::mutex> lock(_sleep_mutex);
            sleep_flag.store(false, std::memory_order_relaxed);
            sleep_cv.notify_one();
        }

        // The wake of an allocation that took a page past the wake rule
        // (page_allocator.h, object_allocator.h): the mutex only when the
        // collector sleeps. Every page of every thread came here once the
        // rule held, until the next cycle began, and took the mutex and a
        // notify each time (8 threads of 32-byte objects: 4.8 ns per
        // allocation, 3.8 without). Dekker with the collector's sleep
        // (_main_loop): it stores sleep_flag, then reads the pages counted
        // (_wake_rule) in the predicate of its wait, behind a seq_cst
        // fence; this side counted its page (MemoryCounters::add_alloc),
        // then reads sleep_flag behind one: either the collector sees the
        // page and does not sleep, or this sees it going to and wakes it.
        SGCL_INLINE_HOT void waking_up() noexcept {
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (sleep_flag.load(std::memory_order_relaxed)) {
                _wake();
            }
        }

        // The allocation part of the wake rule (MemoryCounters::wake_rule):
        // the pages taken from the heap since the cycle began, with the
        // counted plain bytes taken and not given back since, are more than
        // a quarter of what the last cycle left in use, its pages and its
        // counted plain bytes, plus 16 pages (1 MB); or the heap is near its
        // ceiling and a page was taken since. Not the pressure alone: a heap
        // held near its ceiling by live data, with nothing allocated, ran
        // cycles back to back for ever; it sleeps config::pressure_sleep_time
        // between them
        static bool _wake_rule() noexcept {
            auto since = MemoryCounters::alloc_since_cycle();
            return MemoryCounters::wake_due(since) || (since && Heap::instance().under_pressure());
        }

        bool force_collect(bool wait) noexcept {
#if defined(SGCL_TSAN)
            if (auto head = current_thread_ptr) {
                SGCL_TSAN_RELEASE(head->barrier_word);   // the caller's history before the cycle it asks for (_mark_stack_roots)
            }
#endif
#if SGCL_LOG_PRINT_LEVEL > 0
            diagnostic_line(1, std::string("[sgcl] force collect ") + (wait ? "and wait " : "") + "from id: " + diagnostic_thread_id());
#endif
            if (os::forked_child.load(std::memory_order_relaxed)) [[unlikely]] {
                os::fail_after_fork("a collection requested");
            }
            if (wait) {
                std::unique_lock<std::mutex> lock(_mutex);
                if (_terminating) {
                    return false;
                }
                auto generation = _report_generation;
                _force_collect();
                _wake();
                _cv_data_ready.wait(lock, [this, generation] {
                    return _report_generation != generation || _terminating;
                });
                return _report_generation != generation;
            }
            _force_collect();
            _wake();
            return true;
        }

        // A full collection waited for by an allocation the heap refused
        // (collect_for_allocation, sgcl/core/detail/collector.h): counted,
        // with its wall time, in the statistics (limit_waits,
        // limit_wait_ms) when a cycle served it (not after the collector's
        // end). A cold path: the allocation waits for a whole cycle anyway
        void wait_for_allocation() noexcept {
            auto start = std::chrono::steady_clock::now();
            if (!force_collect(true)) {
                return;
            }
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
            _limit_waits.count.fetch_add(1, std::memory_order_relaxed);
            _limit_waits.nanoseconds.fetch_add(uint64_t(ns), std::memory_order_relaxed);
        }

        // Two young cycles (the current one may be half done), for the
        // tests of the generational mode. Memory pressure still forces
        // full cycles.
        SGCL_API bool collect_young(bool wait) noexcept;

        std::tuple<PauseGuard, std::vector<void*>> get_live_objects() noexcept {
#if SGCL_LOG_PRINT_LEVEL > 0
            diagnostic_line(1, "[sgcl] get live objects from id: " + diagnostic_thread_id());
#endif
            if (os::forked_child.load(std::memory_order_relaxed)) [[unlikely]] {
                os::fail_after_fork("a query of the live objects");   // it waits for a cycle (os.h: forked_child)
            }
            // Served by a cycle after this call that shared its live
            // objects and now waits, paused, for this guard (_paused, set
            // by the collector under _mutex, cleared by this guard's
            // release, or by the collector when no request is left to take
            // the list), with the list not taken yet by another request
            // served by the same cycle; else asked again. Not served once
            // the collector is terminating: an empty list and a guard that
            // only holds the mutex (_unserved_hold), the collector running
            // on (woken by terminate(), a request moved the list the
            // collector was filling, and the diagnostics then walked the
            // pages it was changing: tests/core/engine_exit.cpp). Such a
            // guard walks nothing, whatever pause stands (DESIGN 606)
            std::unique_lock<std::mutex> lock(_mutex);
            auto start = _report_generation;
            ++_requesters;
            while (!(_paused && _report_generation != start && !_live_objects_taken) && !_terminating) {
                auto generation = _report_generation;
                _live_objects_request.store(true, std::memory_order_release);
                _force_collect();
                _wake();
                _cv_data_ready.wait(lock, [this, generation] {
                    return _report_generation != generation || _terminating;
                });
            }
            --_requesters;
            bool served = _paused && _report_generation != start && !_live_objects_taken;
            holding_pause = true;
            if (!served) {
                _cv_data_processed.notify_one();   // a cycle that shared its list waits for no one now
                _unserved_hold = true;
                lock.release();
                return {
                    PauseGuard(&_mutex, [this](std::mutex* mutex) {
                        holding_pause = false;
                        _unserved_hold = false;
                        mutex->unlock();
                    })
                  , std::vector<void*>()
                };
            }
            _live_objects_taken = true;
            lock.release();
            return {
                PauseGuard(&_mutex, [this](std::mutex* mutex) {
                    holding_pause = false;
                    _dataProcessed = true;
                    // the pause ends with its guard: an unserved query that
                    // takes the mutex before the collector walks nothing (DESIGN 606)
                    _paused = false;
                    _cv_data_processed.notify_one();
                    mutex->unlock();
                })
              , std::move(_live_objects)
            };
        }

        // Whether the collector stands paused for a guard: the diagnostics
        // walk its pages and the stacks only then (read under _mutex, which
        // the caller's guard holds)
        SGCL_INLINE_HOT bool paused() const noexcept {
            return _walkable();
        }

        // The collector stands paused and the mutex is held by a served
        // guard, not by an unserved one: a pause not taken yet, or one
        // whose guard is gone, may stand when a query made once
        // terminating takes the mutex (DESIGN 606). Under _mutex
        SGCL_INLINE_HOT bool _walkable() const noexcept {
            return _paused && !_unserved_hold;
        }

        SGCL_INLINE_HOT void force_short_sleep() noexcept {
            _short_sleep.store(true, std::memory_order_relaxed);
        }

        void static terminate() noexcept {
            if (created()) {
                collector_instance()._terminate();
            }
        }

        SGCL_INLINE_HOT static bool terminated() noexcept {
            return _terminating.load();
        }

        SGCL_INLINE_HOT static bool created() noexcept {
            return _created.load(std::memory_order_acquire);
        }

        // Stack scans that ran on the helpers so far (tests, diagnostics).
        SGCL_INLINE_HOT size_t parallel_stack_scans() const noexcept {
            return _parallel_stack_scans.load(std::memory_order_relaxed);
        }

        // Prototype (proto-stack-sp): stacks scanned from a recorded stack
        // pointer (hits) and through the full query (misses) so far, the
        // records found outside their thread's stack, and the threads whose
        // recorded pointer lay below every used page of the stack (the
        // check of _check_stack_sp)
        SGCL_INLINE_HOT size_t stack_sp_hits() const noexcept {
            return _stack_sp_hits.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT size_t stack_sp_misses() const noexcept {
            return _stack_sp_misses.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT size_t stack_sp_outside() const noexcept {
            return _stack_sp_outside.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT size_t stack_sp_below_used() const noexcept {
            return _stack_sp_below_used.load(std::memory_order_relaxed);
        }

        // Tests (stepping.cpp), read while the collector stands at a gate
        // after a cycle's scan and before the next registration: the threads
        // of the collector registered (thread.h: collector_owned), and those
        // among the stacks the last scan read (none: _mark_stack_roots)
        size_t collector_owned_registered() const noexcept {
            size_t count = 0;
            for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
                count += thread->collector_owned && !thread->is_deleted.load(std::memory_order_acquire);
            }
            return count;
        }

        size_t collector_owned_scanned() const noexcept {
            size_t count = 0;
            for (auto thread : _scanned_threads) {
                count += thread->collector_owned;
            }
            return count;
        }

        // Marking passes so far in which at least one helper marked an
        // object (tests, diagnostics); a pass on the collector's thread
        // alone, or one whose helpers found nothing left to mark, is not
        // counted.
        SGCL_INLINE_HOT size_t parallel_mark_runs() const noexcept {
            return _parallel_mark_runs.load(std::memory_order_relaxed);
        }

        // The live objects and bytes by type after the cycle that served a
        // get_live_objects() request: valid while that request's pause
        // guard is held (sgcl::collector::get_type_statistics).
        struct TypeStatistics {
            const std::type_info* type;
            bool buffers;
            size_t object_size;
            size_t live_objects;
            size_t live_bytes;
            size_t pages;
            size_t unique_objects;   // of the live ones, UniqueLock or Releasing: owned by a unique_ptr (DESIGN 1161)
        };

        SGCL_INLINE_HOT const std::vector<TypeStatistics>& type_statistics() const noexcept {
            return _type_statistics;
        }

        // After the marking, before the sweep: the marked registered slots
        // of every page, by the page's type; a buffer by the element type
        // in its header, with the page's slot size as its bytes (the pages
        // of buffers belong to size classes, so they are not attributed).
        SGCL_API void _collect_type_statistics();

        static constexpr int PhaseCount = 8;

        SGCL_INLINE_HOT double phase_ms(int i) const noexcept {
            return _stats_phase_ms[i].load(std::memory_order_relaxed);
        }

        // sgcl::collector::statistics; every field a relaxed load of a
        // counter the collector thread stores at the end of a cycle, but
        // limit_waits and limit_wait_ms, which the waiting allocations add
        // to (collect_for_allocation), and the counters read as they are now
        // (live_bytes, committed_bytes, plain_bytes: MemoryCounters).
        template<class Statistics>
        Statistics statistics() const noexcept {
            return Statistics {
                .cycles = _stats_cycles.load(std::memory_order_relaxed),
                .full_cycles = _stats_full_cycles.load(std::memory_order_relaxed),
                .live_objects = _last_live_object_count.load(std::memory_order_relaxed),
                .live_bytes = MemoryCounters::live_bytes(),
                .committed_bytes = Heap::instance().committed_bytes(),
                .last_cycle_ms = _stats_last_cycle_ms.load(std::memory_order_relaxed),
                .helper_threads = _stats_helper_threads.load(std::memory_order_relaxed),
                .last_helpers_used = _stats_last_helpers_used.load(std::memory_order_relaxed),
                .helpers_enabled = _stats_helpers_enabled.load(std::memory_order_relaxed),
                .cpu_seconds = _stats_cpu_nanoseconds.load(std::memory_order_relaxed) / 1e9,
                .last_cycle_cpu_ms = _stats_last_cycle_cpu_ms.load(std::memory_order_relaxed),
                .helpers_budget = _stats_helpers_budget.load(std::memory_order_relaxed),
                .helpers_max = _pool.ceiling(),
                .root_cells = _stats_root_cells.load(std::memory_order_relaxed),
                .weak_cells = _stats_weak_cells.load(std::memory_order_relaxed),
                .registered_threads = _stats_registered_threads.load(std::memory_order_relaxed),
                .stack_bytes = _stats_stack_bytes.load(std::memory_order_relaxed),
                .kept_bytes = _stats_kept_bytes.load(std::memory_order_relaxed),
                .returned_bytes = _stats_returned_bytes.load(std::memory_order_relaxed),
                .limit_waits = _limit_waits.count.load(std::memory_order_relaxed),
                .limit_wait_ms = _limit_waits.nanoseconds.load(std::memory_order_relaxed) / 1e6,
                .plain_bytes = MemoryCounters::plain_bytes(),
                .expiry_watching = _stats_expiry_watching.load(std::memory_order_relaxed),
                .expiry_published = _stats_expiry_published.load(std::memory_order_relaxed)
            };
        }

    private:
        // Registration protocol: mutators only push (a CAS loop on the head),
        // the collector takes the whole list with one exchange. Nothing is
        // ever compared against a remembered node, so a freed and reused
        // address cannot be mistaken for an old one (no ABA guard needed).
        SGCL_API void _register_threads();

        // The barriers that read the epoch before the flip finish their
        // stores before the cycle's passes: every registered thread's
        // in_barrier word (types.h: BarrierRegion) waited down to zero,
        // behind a fence that pairs with the region's (Dekker with the
        // flip: a thread whose raise this does not see reads the new
        // epoch). A thread registering from here on reads the new epoch
        // in its first region. The wait is the time a preempted thread
        // takes to run its few stores.
        SGCL_API void _wait_barriers() noexcept;

        // The pages the registered threads published since the last cycle,
        // one task per thread's list, on the pool when the last
        // registration took enough pages to share (15000 a cycle with 24
        // threads allocating: 2.2 ms of pointer chasing on the collector's
        // thread alone), appended to the arrays per helper and joined
        // here. Nothing reads _pages in an order: the passes split it by
        // arithmetic, the lists they make are theirs. The threads that have
        // ended leave the list after their pages are taken.
        SGCL_API void _register_pages();

        // The pages a registration takes before the pool shares it: a page
        // costs it a dependent load and an append (some 30 ns), a twentieth
        // of what a page costs the sweep, so the sweep's threshold (256)
        // woke the helpers for 15 microseconds of work at 8 threads
        // allocating (360 new pages a cycle); from 4096 on (24 threads:
        // 6500 to 15000 a cycle), one helper per 1024
        static constexpr size_t RegisterPagesThreshold = 4096;

        // The new pages of one thread's list, for the arrays
        struct NewPages {
            std::vector<Page*> pages;
            std::vector<Page*> weak;
            std::vector<Page*> cells;
            std::vector<Page*> expiry;
        };

        static void _merge(NewPages& into, NewPages&& from) {
            into.pages.insert(into.pages.end(), from.pages.begin(), from.pages.end());
            into.weak.insert(into.weak.end(), from.weak.begin(), from.weak.end());
            into.cells.insert(into.cells.end(), from.cells.begin(), from.cells.end());
            into.expiry.insert(into.expiry.end(), from.expiry.begin(), from.expiry.end());
        }

        // The registered pages are an array (_pages): the passes over them
        // index it, split it by arithmetic and read the headers in order,
        // where a list cost a dependent load per header and a walk to
        // count. Appended by _register_pages, compacted in _release_unused_pages.
        SGCL_API static void _take_new_pages(std::atomic<Page*>& pages, NewPages& found);

        // Registers the objects created on the page before the cycle began:
        // the unregistered slots whose state says created, except the ones
        // Fresh with the current parity, which were allocated and handed to
        // their first tracked_ptr after the flip of the epoch (page.h:
        // unique_state, set_state_released). Those stay
        // unregistered this cycle (not swept, not traced): their stores
        // read the new epoch, so what they point to is reachable by state; registering
        // them would make them roots for nothing, a million a cycle with
        // four threads allocating (DESIGN, young cycles). The page keeps
        // its object_created flag for them. The page's state_updated flag
        // is lowered here (the demotion pass used to): the pass over all
        // the states at the start of the marking sees every state set
        // before this point, the later ones raise the flag again. The
        // slots past the last object are masked out of the last word; the
        // states are read relaxed, the run this is part of fenced on entry.
        SGCL_API size_t _register_page(Page* page) noexcept;

        // Registration of the objects created before the cycle, and the
        // clearing of the flags of the previous one, in one pass over the
        // pages. No demotion of states: the flip of the epoch did that.
        SGCL_API size_t _register_objects() noexcept;

        // A snapshot of every registered thread's hazard pointer (thread.h:
        // Data::hazard_pointer, the object an atomic load or a weak lock is
        // holding between its two reads), taken before a pass over the
        // states and resolved by _mark_hazard_pointers after it.
        SGCL_API void _update_hazard_pointers();

        // The hazard pointers (a handful) as roots, after a pass over the
        // pages: resolved one by one instead of searched for on every page.
        SGCL_API void _mark_hazard_pointers() noexcept;

        // One pointer as a root: the registered, unmarked object it
        // addresses is made reachable, its page queued for the next pass
        // (same rule as _mark_slot(): unregistered slots are invisible).
        // Returns whether it was.
        bool _mark_pointer(const void* p) noexcept {
            auto page = Heap::page_of_checked(p);
            if (!page) {
                return false;
            }
            auto index = page->index_of(p);
            if (index >= page->object_count) {
                return false;
            }
            auto& flag = page->flags()[Page::flag_index_of(index)];
            auto mask = Page::flag_mask_of(index);
            if ((flag.registered & mask) && !(flag.marked & mask)) {
                flag.reachable |= mask;
                _list_reachable(page);
                return true;
            }
            return false;
        }

        // The object at `p` is registered and the cycle has not marked it:
        // garbage once the marking has converged (the rule of
        // _mark_hazard_pointers and Page::dying). False for anything else:
        // a word outside the heap, an array, a slot created during the
        // cycle (unregistered slots are never swept).
        static bool _unmarked_object(const void* p) noexcept {
            auto page = Heap::page_of_checked(p);
            if (!page) {
                return false;
            }
            auto index = page->index_of(p);
            if (index >= page->object_count) {
                return false;
            }
            auto& flag = page->flags()[Page::flag_index_of(index)];
            auto mask = Page::flag_mask_of(index);
            return (flag.registered & mask) && !(flag.marked & mask);
        }

        // The weak phase (weak_cell.h; weak_ptr.h, expiry_queue.h), in two
        // steps (DESIGN 1382): a walk that blocks, every time the marking
        // has converged, and one settling when the loop of the marking has
        // ended (collector.cpp).
        // The walk goes over the cells a registration up to this cycle's
        // took, on the pages of cells this cycle or an earlier one
        // registered (_weak_pages). A cell this cycle's registration did
        // not take (made after it) is left, as is every cell of a page of
        // cells a thread published after the registration took its list
        // (_take_new_pages), which this cycle does not visit, only the
        // next ones: what protects such a cell's target is the shade of
        // its making (weak_ptr.h: _make_cell): the cell was made after
        // the flip, so its target got the state of this cycle and
        // survives it, found by a pass over the states before the marking
        // converged, or marked already if the cell was made after (its
        // maker held a strong pointer to it then), and the next cycle
        // registers and decides the cell (DESIGN 1163, 1174, 1377).
        // The cells the cycle found unreachable are skipped: they are
        // garbage themselves, and no thread reaches one; a cell that an
        // object taken back makes reachable again is marked by the round
        // that marks that object and visited by the walk after it.
        // The walk writes the block into the word of every cell whose
        // target the converged marking left unmarked (_block_weak_cells):
        // from then on a lock() through the cell returns null. It expires
        // nothing: an object may still be taken back, by a lock() that
        // read the plain word under its hazard before the block. After a
        // walk that blocked anything a seq_cst fence, the hazards and the
        // states are read (collector.cpp, the block after _weak_phase):
        // such a lock published its hazard (a seq_cst store) before its
        // second read of the cell (a seq_cst load), so either that read
        // found the block and the lock returned null, or the hazard is
        // seen here, or it was cleared after the barrier whose state the
        // pass over the states then finds (the clear is a release store
        // the snapshot acquires; the barrier's state is on the target's
        // page, which is on the unreachable list, with the page's
        // state_updated raised by that barrier or before it in this
        // cycle). The object is then marked, the marking runs again from
        // it over all it holds, and the weak phase after it.
        // The loop ends after a round in which the marking added nothing
        // and the walk blocked nothing, or what it blocked was followed
        // by a pass that found nothing. Then every cell a thread can
        // reach whose target is unmarked is blocked, and was blocked
        // before the last pass for the hazards and the states: no lock is
        // under way that could still return an unmarked object, and none
        // can begin. The settling (_settle_weak_cells) decides each
        // blocked cell once: the target still unmarked, the expiry bit
        // (the address kept), for good; marked, the plain address back.
        // It reads of a target what the walk read, the flags of its slot,
        // which the collector alone writes, on a page the cycle cannot
        // have released (it held an unmarked registered object at the
        // walk, and nothing is swept before the settling). Only then the
        // sweep frees the unmarked objects' slots: no weak_ptr can hand
        // out an object the sweep destroys or the slot it will be reused
        // for, and an expired weak pointer's object is dead.
        // A cell whose word carries the expiry bit is decided for good: the
        // walk leaves it before it reads anything its address names.
        // A cell is written by its constructor before its slot's state
        // (make_tracked_before_publish), and published to the collector by
        // the release store of its page's object_created, which the
        // registration read before it registered the slot: the walk reads
        // only registered slots (_for_each_weak_cell). One slot is outside
        // that edge: one the registration took by its state after its
        // exchange read an earlier allocation's true of object_created,
        // before this maker's release reached it. A cell's word is no
        // pointer word, whose stale value would be a null, so this is not
        // the allocator's premise for an object: a stale word is excluded
        // by time alone, the walk reading the cell a whole marking after
        // the state it was registered by, as a barrier's store still in a
        // store buffer is (how-it-works.md; DESIGN 345). The reads stay
        // hidden from the sanitizers (weak_cell.h: collector_word), as in
        // _mark_array_childs.
        enum class WeakPhase { Nothing, Blocked };

        // The weak phase's walk, once the marking has converged: the cells
        // whose target is unmarked blocked; whether any was
        SGCL_INLINE_HOT WeakPhase _weak_phase() noexcept {
            return _block_weak_cells() ? WeakPhase::Blocked : WeakPhase::Nothing;
        }

        // The registered cells that are not garbage in this cycle
        template<class F>
        void _for_each_weak_cell(F&& f) noexcept {
            for (auto page : _weak_pages) {
                if (!page->is_used) {
                    continue;
                }
                auto states = page->states();
                auto flags = page->flags();
                auto count = page->object_count;
                for (unsigned i = 0; i < count; ++i) {
                    // A slot no registration up to this cycle's took is
                    // left before anything of it is read: it is free, or
                    // holds a cell made after this cycle's registration,
                    // whose target its making shaded for this cycle
                    // (weak_ptr.h: _make_cell), so no walk has anything to
                    // do for it, and the next cycle registers and decides
                    // it. Its word is published to the collector by the
                    // registration alone (object_pool_allocator_base.h:
                    // alloc): read before it, it may still be the slot's
                    // last occupant's beside the new state, and a walk would
                    // act on a word that is not the cell's (DESIGN 1377)
                    auto& flag = flags[Page::flag_index_of(i)];
                    auto mask = Page::flag_mask_of(i);
                    if (!(flag.registered & mask)) {   // not this cycle's
                        continue;
                    }
                    if (states[i].load(std::memory_order_relaxed) & State::FreeMask) {   // a free slot
                        continue;
                    }
                    if (!(flag.marked & mask)) {   // a dead cell
                        continue;
                    }
                    f((WeakCell*)page->pointer_of(i));
                }
            }
        }

        // The walk (DESIGN 1382): every weak cell whose target the
        // converged marking left unmarked gets the block in its word
        // (weak_cell.h: WeakBlocked), by a store: after the cell's
        // constructor the collector alone writes the word. A word blocked
        // by an earlier walk of this cycle, or expired, is left before
        // anything its address names is read. True when any cell was
        // blocked, after a seq_cst fence: the pair with lock(), whose
        // hazard is a seq_cst store followed by a seq_cst load of the
        // word. The hazards and the states are then read (collector.cpp,
        // the block after _weak_phase). Nothing is expired here: a target
        // may yet be marked by that pass, or by a later round.
        // Runs before the sweep frees the targets' slots, and the slots
        // are not handed out again before the sweep; a cell this cycle did
        // not register, on whatever page, is not visited, and its target
        // the cycle does not sweep (its making shaded it, above): a word
        // without the expiry bit never holds the address of a slot's
        // earlier occupant, and one with it is never equal to the word of
        // the slot's next occupant, which the weak containers
        // (detail/weak_table.h) and weak_ptr's equality rely on.
        bool _block_weak_cells() noexcept {
            auto before = _blocked_count;
            _for_each_weak_cell([&](WeakCell* cell) {
                auto word = cell->collector_word();
                if (!word || ((uintptr_t)word & (WeakBlocked | WeakExpired))) {   // no word yet; blocked by an earlier walk of this cycle; decided for good
                    return;
                }
                void* target = word;
                auto page = Heap::page_of_checked(target);
                if (!page) {
                    return;
                }
                auto index = page->index_of(target);
                if (index >= page->object_count) {
                    return;
                }
                auto& flag = page->flags()[Page::flag_index_of(index)];
                auto mask = Page::flag_mask_of(index);
                if (!(flag.registered & mask) || (flag.marked & mask)) {   // _unmarked_object's test
                    return;
                }
                _block_weak_cell(cell, target);
            });
            if (_blocked_count == before) {
                return false;
            }
            std::atomic_thread_fence(std::memory_order_seq_cst);
            return true;
        }

        // One cell blocked: the store, and the cell listed for the settling
        // while the list is under its cap (BlockedListCap); past it the
        // settling finds the blocked cells by a second walk
        SGCL_INLINE_HOT void _block_weak_cell(WeakCell* cell, void* target) noexcept {
#if !defined(NDEBUG)
            if (auto hook = debug_weak_cell_hook) {
                hook(target, 0);
            }
#endif
#if defined(SGCL_TSAN)
            // The cell was found by a hidden read (collector_word), and the
            // order of its constructor before this store (weak_cell.h) is
            // told by fences or by time, which the thread sanitizer does not
            // see: what a thread released on the word is taken here, so that
            // the store is after it in its eyes too (the form of the expiry
            // walk's acquire of a node's link, collector.cpp), the
            // constructor's release among it, which stands there for the
            // registration's edge and says what it hides (weak_cell.h).
            // Nothing outside a TSan build (os.h)
            SGCL_TSAN_ACQUIRE(&cell->target);
#endif
            cell->target.store(weak_blocked_word(target), std::memory_order_release);
            ++_blocked_count;
            if (_blocked_cells.size() < BlockedListCap) {
                _blocked_cells.push_back(cell);
            }
#if !defined(NDEBUG)
            if (auto hook = debug_weak_cell_hook) {
                hook(target, 1);
                hook(target, 2);
            }
#endif
        }

        // The settling (DESIGN 1382), once a cycle, when the loop of the
        // marking has ended and before anything is swept: every blocked
        // cell decided, the expiry bit where the target is still
        // unmarked, the plain address back where it is marked. The
        // blocked cells are the ones the walks listed (in the collector's
        // plain memory, a word a cell, up to BlockedListCap, its capacity
        // kept between cycles), or, past the cap, the blocked ones a
        // second walk over the pages of cells finds. After it no word is
        // blocked.
        SGCL_API void _settle_weak_cells() noexcept;

        // One blocked cell decided; true when it expired. The target's
        // page is there: it held an unmarked registered object when the
        // walk blocked the cell, and nothing was swept since
        SGCL_INLINE_HOT bool _settle_weak_cell(WeakCell* cell) noexcept {
            auto word = cell->collector_word();
            assert(weak_blocked(word) && !weak_expired(word) && "the settling decides a blocked cell, once");
            void* target = weak_address(word);
#if !defined(NDEBUG)
            if (auto hook = debug_weak_cell_hook) {
                hook(target, 3);
            }
#endif
            auto page = Heap::page_of_checked(target);
            assert(page && "a blocked cell's target lies on a page the cycle has not released");
            auto index = page->index_of(target);
            auto& flag = page->flags()[Page::flag_index_of(index)];
            auto mask = Page::flag_mask_of(index);
            assert((flag.registered & mask) && "a blocked cell's target is one this cycle registered");
            bool expired = !(flag.marked & mask);
#if defined(SGCL_TSAN)
            SGCL_TSAN_ACQUIRE(&cell->target);   // as in _block_weak_cell
#endif
            cell->target.store(expired ? weak_expired_word(target) : target, std::memory_order_release);
#if !defined(NDEBUG)
            if (auto hook = debug_weak_cell_hook) {
                hook(target, 4);
            }
#endif
            return expired;
        }

        // The walk for the expiry queues (expiry_node.h, expiry_list.h,
        // expiry_queue.h; DESIGN 1407, 1410), once a cycle, after the settling of
        // the weak cells and before anything is swept, on this thread
        // alone. It goes over the nodes a registration up to this cycle's
        // took, on the pages of nodes (_expiry_pages), and reads of each
        // slot its flags, then the cell's word, then the link:
        //   a slot not registered, or free: left (a node made after this
        //     cycle's registration has a target its making shaded,
        //     expiry_queue.h: watch, as a weak cell's is);
        //   a word without bit 63: left (published in an earlier cycle,
        //     or a slot whose constructor has not written it yet);
        //   a null link: left (the constructor has not finished);
        //   an unmarked node whose container is one this cycle sweeps
        //     (registered and unmarked): left, both go in this sweep;
        //   any other unmarked node: kept, by its mark bit alone. Its
        //     state byte is not written, and nothing is traced: the one
        //     object its link names is marked already, or not this
        //     cycle's to sweep;
        //   then, kept now or marked before: the target's flags, by the
        //     address in the word. Registered and unmarked: the settled
        //     verdict of this cycle, which sweeps it (no thread holds or
        //     can obtain an unmarked registered object once the loop of
        //     the marking has ended: collector.cpp), and every weak cell
        //     of it that a thread can reach carries the expiry bit
        //     already (_settle_weak_cells ran). The node is published:
        //     its word the address with the expiry bit, its link null, the
        //     node gathered behind the last node gathered for its
        //     container, the container listed on its first node.
        // Then, a container: the head exchanged with null; a list found
        // there gets the gathered nodes behind its last node (`tail`);
        // the head stored. Every node of a list found there is marked in
        // this cycle: the container is (a kept node's container is
        // marked or unregistered), so in a full cycle its trace read the
        // head, which between that trace and here only a mutator's take
        // changes, to null; in a young cycle the nodes carry the marks of
        // the cycles that published them.
        // The walk reads of a target what the weak phase reads, the flags
        // of its slot, never the object; a watching node's target is one
        // the sweep has not freed (the node was registered before any
        // cycle could sweep the target, and is published by the cycle
        // that does). It counts for collector::statistics the nodes still
        // watching after it (expiry_watching: kept or marked, the target
        // alive) and adds the nodes it published (expiry_published).
        SGCL_API void _publish_expired() noexcept;
#if !defined(NDEBUG)
        // Debug: after the walk, before the sweep, no node that survives
        // the cycle names by its link a container the cycle sweeps
        // (collector.cpp; DESIGN 1381). Nothing of it in an optimized build
        void _check_expiry_links() noexcept;
#endif

        // collector::statistics, weak_cells (DESIGN 1161). The pages of
        // weak cells the count reads: today the registered ones. The one
        // place a second source of such pages joins (the fix of DESIGN
        // 1163, not decided: pages of cells published after the
        // registration); the weak phase above takes its pages by its own
        // way and is not changed by this count
        SGCL_INLINE_HOT const std::vector<Page*>& _weak_count_pages() const noexcept {
            return _weak_pages;
        }

        // After the sweep, the weak cells in use on those pages: the slots
        // that are not free, by their states alone (eight a load), never a
        // cell's word. Work of its own each cycle, a byte read per
        // slot of the pages; the caller skips it when there is no page. A
        // cell on a page of cells first used during a cycle is counted from
        // the next one, when the registration has taken its page
        SGCL_API size_t _count_weak_cells() noexcept;

        // An array is referenced only through a pointer to its first element
        // (what a container holds): a word pointing elsewhere into it, at an
        // element or into the header, is not a root. Pointers into other
        // objects count wherever they point (base subobjects, members).
        SGCL_INLINE_HOT static bool _is_array_start(Page* page, unsigned index, const void* ptr) noexcept {
            return (uintptr_t)ptr == (uintptr_t)page->pointer_of(index) + sizeof(ArrayBase);
        }

        // The state of one marking thread: _markers[0] is this thread's,
        // the pass gives every helper one. `work` is the stack of the
        // objects found on other pages than the one being traced and not
        // traced yet, and of the chunks of large arrays still to trace
        // (MarkChunk); the children on the page being traced are its
        // reachable bits (_mark_page).
        // An item whose ptr has ChunkTag set is one chunk of a large array
        // (_mark_array_childs): ptr without the tag its first element (an
        // element with pointer words is word aligned, so the bit is free),
        // the chunk MarkChunk bytes of elements or the array's rest.
        struct MarkItem {
            Page* page;
            void* ptr;
        };

        // A large array is traced in chunks of this many bytes of elements
        // (16 K pointer words): every chunk after the first is an item of
        // its own, pushed when the array is first traced, so that a stack
        // holds one chunk's children at a time instead of all the array's
        // (a 16 MB array of pointers: 127 items, 2 KB, against up to 2 M
        // children, 32 MB), and the helpers take the chunks in parallel.
        static constexpr size_t MarkChunk = 128 * 1024;
        static constexpr uintptr_t ChunkTag = 1;
        static_assert(alignof(ArrayBase) % 2 == 0 && sizeof(ArrayBase) % 2 == 0, "an element's address keeps the tag bit free");

        SGCL_INLINE_HOT static bool _is_chunk(const MarkItem& item) noexcept {
            return (uintptr_t)item.ptr & ChunkTag;
        }

        // A cache line of its own: the workers push, pop and count on their
        // markers at every object.
        struct alignas(config::cache_line_size) Marker {
            std::vector<MarkItem> work;
            std::vector<void*> objects;   // the live objects, when requested
            size_t live = 0;              // objects marked for the first time
            bool unregistered_hit = false;
            // The page whose object is being traced, this thread's number
            // as the holder of a page (page.h: reachable), the pages this
            // thread listed and has to trace (_mark_page)
            Page* current = nullptr;
            uint8_t id = 0;
            std::vector<Page*> pages;
#ifdef SGCL_MARK_STATS
            size_t via_bits = 0, via_stack = 0, page_visits = 0, passes = 0, listed = 0;
#endif
        };

        // A page of objects with no pointer words left in their map
        // (child_pointers.h: the map only loses offsets, so a stale true
        // costs a trace that finds nothing); an array's element type is in
        // its own header, so a buffer is never taken for childless here
        SGCL_INLINE_HOT static bool _childless(const Page* page) noexcept {
            return !page->is_array && !page->metadata->child_pointers.any.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT void _found(Marker& m, void* ptr) noexcept {
            ++m.live;
            if (_share_live_objects) {
                m.objects.push_back(ptr);
            }
        }

        // -DSGCL_TRACE_STACK prints every marking decision to stderr: which
        // stack word retained what, which states were still Reachable.
        // From the roots (Parallel false: the stack scan, the states pass,
        // the hazards, on this thread before the pass): the slot gets its
        // reachable bit and the page goes on the list for the pass. In the
        // pass (Parallel): a child on the page being traced gets its
        // reachable bit too (below); otherwise the marked bit is the word
        // the threads share: a relaxed load first, so that an object marked
        // already costs no atomic operation, then fetch_or, whose old value
        // says which thread got the object and traces it.
        template<bool Parallel>
        SGCL_ALWAYS_INLINE void _mark_slot(Page* page, unsigned index, Marker& m) noexcept {
            auto flag_index = Page::flag_index_of(index);
            auto mask = Page::flag_mask_of(index);
            auto& flag = page->flags()[flag_index];
#ifdef SGCL_TRACE_STACK
            std::fprintf(stderr, "[mark] %p type %s registered %d marked %d reachable %d state %d\n", page->pointer_of(index), page->metadata->type_info.name(), !!(flag.registered & mask), !!(flag.marked & mask), !!(flag.reachable & mask), (int)page->states()[index].load());
#endif
            if (!(flag.registered & mask)) {
                m.unregistered_hit = true;
                return;
            }
            if constexpr(Parallel) {
                std::atomic_ref<Page::Flag> marked(flag.marked);
                if (marked.load(std::memory_order_relaxed) & mask) {
                    return;
                }
                // A child on the page being traced: a reachable bit, for the
                // page loop to take in slot order (_mark_page), when the page
                // is this thread's (page.h: reachable holds the thread that
                // listed it, and only that thread sets its bits, so the bit
                // is a plain store) or nobody's (claimed with a CAS, listed,
                // then the bit); a page another thread holds gets nothing:
                // the object goes on this thread's stack like a child on
                // any other page.
                if (page == m.current) {
                    std::atomic_ref<uint8_t> owner(page->reachable);
                    auto o = owner.load(std::memory_order_relaxed);
                    if (o == m.id || (o == 0 && owner.compare_exchange_strong(o, m.id, std::memory_order_acq_rel, std::memory_order_relaxed))) {
                        if (o == 0) {
                            m.pages.push_back(page);
#ifdef SGCL_MARK_STATS
                            ++m.listed;
#endif
                        }
                        flag.reachable |= mask;
#ifdef SGCL_MARK_STATS
                        ++m.via_bits;
#endif
                        return;
                    }
                }
                if (marked.fetch_or(mask, std::memory_order_relaxed) & mask) {
                    return;
                }
                auto ptr = page->pointer_of(index);
                _found(m, ptr);
                // an object of a type without children is marked and done:
                // not on the stack, not prefetched, not traced
                if (_childless(page)) {
                    return;
                }
                m.work.push_back({page, ptr});
#ifdef SGCL_MARK_STATS
                ++m.via_stack;
#endif
            } else {
                if ((~flag.marked & ~flag.reachable & mask)) {
                    flag.reachable |= mask;
                    _list_reachable(page);
                }
            }
        }

        // Conservative roots: every used page of every live thread's stack,
        // word by word. A word is a root when it points into a registered
        // slot of the managed heap; anything else is ignored. The thread
        // keeps running meanwhile: a pointer it copies during the scan is
        // covered by the write barrier (state Reachable on the target), the
        // same argument as for pointers stored into objects.
        struct StackSegment {
            uintptr_t begin;
            uintptr_t end;
        };

        // Conservative roots: every used page of every live thread's stack,
        // word by word. A word is a root when it points into a registered
        // slot of the managed heap; anything else is ignored. The thread
        // keeps running meanwhile: a pointer it copies during the scan is
        // covered by the write barrier (state Reachable on the target), the
        // same argument as for pointers stored into objects.
        //
        // First the used pages of every stack are found (one mincore or
        // pagemap query per thread) and cut into segments. Small total: this
        // thread scans and marks them as before. Large total: the helpers
        // read the segments and collect the words that point into the heap,
        // this thread marks the collected words afterwards. The helpers only
        // read (stacks, heap tables), so nothing is shared while they run.
        SGCL_API void _mark_stack_roots() noexcept;

        // Appends the used part of one stack to _stack_segments, in pieces
        // of at most config::stack_scan_segment bytes; returns the bytes added.
        SGCL_API size_t _stack_segments_of(uintptr_t begin, uintptr_t end) noexcept;

        // [begin, end) of a stack whole, in segments, with no query: the part
        // above a recorded stack pointer (_mark_stack_roots)
        SGCL_API size_t _stack_segments_from(uintptr_t begin, uintptr_t end) noexcept;

#if !defined(NDEBUG) || defined(SGCL_CHECK_STACK_SP)
        // The structural check of a recorded stack pointer (debug builds, or
        // -DSGCL_CHECK_STACK_SP): it lies within the stack, which the caller
        // tested, and at or above the lowest page of the stack the system
        // says was ever used. Not a proof that no live frame lies below it
        // (dead frames below it hold stale words legitimately, so the words
        // there tell nothing); a pointer below every used page is counted
        // and named once, since a frame whose low end was never written (a
        // big buffer used at its top) leaves the page of the pointer unused
        // as long as nothing deeper was ever called.
        SGCL_API void _check_stack_sp(Thread::Data* thread, uintptr_t sp) noexcept;
#endif

        // Helper side of the scan: the words of segments [first, last) that
        // point at a page of the heap, without marking anything.
        SGCL_API void _collect_words(size_t first, size_t last, std::vector<const void*>& found) noexcept;

        SGCL_INLINE_HOT void _scan_words(uintptr_t begin, uintptr_t end) noexcept {
            os::scan_heap_words(begin, end, Heap::base(), Heap::size(), [&](uintptr_t word) {
#ifdef SGCL_TRACE_STACK
                if (Heap::page_of_checked((const void*)word)) std::fprintf(stderr, "[stack] -> %p\n", (void*)word);
#endif
                _mark_conservative<false>((const void*)word, _markers[0]);
            });
        }

        // A word that may or may not point at an object: checks the page and
        // the slot before marking. Headers are deleted only by the collector
        // thread, outside marking, a release after the releaser gave their
        // pages back (PageReleaser), so a header found here stays valid;
        // the page of one the releaser is giving back holds nothing
        // registered (the fold after its sweep).
        template<bool Parallel>
        SGCL_INLINE_HOT void _mark_conservative(const void* ptr, Marker& m) noexcept {
            auto page = Heap::page_of_checked(ptr);
            if (!page) {
                return;
            }
            _mark_conservative<Parallel>(page, ptr, m);
        }

        template<bool Parallel>
        SGCL_ALWAYS_INLINE void _mark_conservative(Page* page, const void* ptr, Marker& m) noexcept {
            auto index = page->index_of(ptr);
            if (index >= page->object_count) {
                return;
            }
            if (page->is_array && !_is_array_start(page, index, ptr)) {
                return;
            }
            _mark_slot<Parallel>(page, index, m);
        }

        // Follows the candidate pointer words of one object (page_info.h:
        // ChildPointers). Zero: nothing. A managed address: marked with the
        // same checks as a stack word (page, slot, registration), with two
        // exceptions. A word naming a SharedHolder (the object under a
        // to_shared) or a block of cells (the cell of a root_ptr inside a
        // managed object) is data: both are roots by their state and
        // never the target of a tracked_ptr, so the offset leaves the map
        // for good, as any data offset does; except the word of a block
        // itself, which names its own block when the cell is free
        // (cell_block.h: a free cell holds its own address), and stays in
        // the block's map, full by design. A word naming an object a
        // unique_ptr owns (a unique_ptr member) is not followed: the object
        // is a root by its state, which the pass over the states marks and
        // traces; the offset stays, since a tracked_ptr may hold the same
        // address a moment later (a stale read of the state costs nothing,
        // an object just released from its unique_ptr being in the
        // reachable state, which the same pass finds as well). Anything
        // else: the offset is data, removed from the map for good, unless
        // the type is conservative (a coroutine frame: the same offset is
        // a pointer in another frame).
        template<bool Parallel>
        void _mark_childs(ChildPointers& childs, void* ptr, Marker& m) noexcept {
            for (size_t w = 0; w < childs.map.size(); ++w) {
                auto bits = childs.word(w);
                while (bits) {
                    auto offset = w * 64 + std::countr_zero(bits);
                    bits &= bits - 1;
                    auto word = os::load_word((RawPointer*)ptr + offset);
#if defined(SGCL_TSAN)
                    if (word == (uintptr_t)((RawPointer*)ptr + offset)) {
                        // A word that names its own place: a free cell (or the
                        // link of a forward_list's node the mutator erased,
                        // forward_list.h, for which the acquire takes what that
                        // release store gave, and which is followed to the node
                        // itself). Of a cell: the root_ptr dropped, by a release
                        // store (cell_allocator.h: free), after what its thread
                        // did with the object the
                        // root held. The read is hidden and ordered by the
                        // fences before the sweep, which the thread sanitizer
                        // does not see: without this, a thread that wrote an
                        // object and then dropped its last root, with no
                        // barrier or allocation after (the timer thread
                        // closing an after/at channel), raced in its eyes
                        // with the next object made in the slot (tests_sftp,
                        // 2026-10-11). Nothing outside a TSan build (os.h).
                        SGCL_TSAN_ACQUIRE((RawPointer*)ptr + offset);
                    }
#endif
                    if (!word) {
                        continue;
                    }
                    if (auto page = Heap::page_of_checked((const void*)word)) {
                        if (page->is_root_holder && word != (uintptr_t)((RawPointer*)ptr + offset)) {   // not a free cell of this block
                            if (!childs.conservative) {
                                childs.remove(offset);
                            }
                            continue;
                        }
                        auto index = page->index_of((const void*)word);
                        if (index < page->object_count && Page::is_unique_state(page->states()[index].load(std::memory_order_relaxed))) {
                            continue;
                        }
                        _mark_conservative<Parallel>(page, (const void*)word, m);
                    } else if (!childs.conservative && !Heap::contains((const void*)word)) {   // in the heap's range without a page: a pointer still (a freed page)
                        childs.remove(offset);
                    }
                }
            }
#if SGCL_DIAGNOSTICS
            _check_removed_offsets(childs, ptr);
#endif
        }

#if SGCL_DIAGNOSTICS
        // Rule 2 diagnostic, in the diagnostic build alone (SGCL_DIAGNOSTICS,
        // DESIGN 670; never in a build with assertions alone, whose program
        // it would tell what is not true of it: DESIGN 669): a word at an
        // offset already classified as data
        // holds a pointer to a live object. Either a tracked_ptr shares its
        // storage with data (a union, std::variant, an inline buffer), which
        // the collector cannot follow, or a raw pointer is kept as data with
        // nothing to keep its target. Reported once per type. Not reported:
        // a word pointing into the object itself (an empty std::map or
        // std::list points at its own end node: nothing to follow there); a
        // word naming a root holder (a root_ptr, a task, inside a managed
        // object); a word inside an array (a buffer) rather than at its
        // start, which a pointer to an array names by its start (an element
        // is reached through the array's pointer), while a word inside a
        // plain object is reported, a pointer to a member being a pointer
        // to the object; and a raw word whose target a tracked word of the
        // same object holds (an owner beside a raw pointer into what it
        // owns: slice, io::reader), or whose address is one past the end of
        // such a target (a slice's end: the start of the next slot, which
        // nothing reads through), or that lies in a buffer's element whose
        // tracked words are all null (destroyed in its slot: io::writer in
        // a vector being destroyed; _destroyed_element). Data that happens to read as an address
        // in the heap's range is reported too: nothing tells it from a
        // pointer (the heap at 1 TB: a word whose upper half is a small
        // integer, 256 to 319, or whose sixth byte is a true bool; bytes of
        // a body in an object with an inline buffer, as http's ByteChunk).
        SGCL_API void _check_removed_offsets(ChildPointers& childs, void* ptr) noexcept;

        // The rest of a rule 2 report: the word, the holder and its slot,
        // the target and where in it the word points, and the moment (the
        // cycle and its phase)
        SGCL_API void _describe_removed_word(void* ptr, const void* word, Page* page, const void* start) noexcept;

        // Whether word is one past the end of an object a word of the object
        // still taken for a pointer names (the object holding word - 1 may be
        // on the page before: a buffer ending at a page's end). The word of
        // the holder naming that object is the evidence, not its slot's
        // registration, which lags a cycle behind an object made after the
        // flip: a buffer just allocated and held would be taken for nothing
        // (the HTTP/2 owned slices, DESIGN 440)
        SGCL_API static bool _ends_held(ChildPointers& childs, void* ptr, const void* word) noexcept;

        // Whether a word of the object still taken for a pointer names the
        // object that starts at target
        SGCL_API static bool _destroyed_element(ChildPointers& childs, void* ptr) noexcept;
        SGCL_API static bool _held_by(ChildPointers& childs, void* ptr, const void* target) noexcept;
#endif

        // Slot state of the object a word points at.
        SGCL_INLINE_HOT static bool _is_registered(Page* page, const void* p) noexcept {
            auto index = page->index_of(p);
            if (index >= page->object_count) {
                return false;
            }
            return page->flags()[Page::flag_index_of(index)].registered & Page::flag_mask_of(index);
        }

        // The header of the buffer was written before its slot was published
        // and is ordered before the reads here by the release store of the
        // slot's state and the acquire fence this run started with
        // (object_pool_allocator_base.h, alloc). The thread sanitizer does
        // not follow that fence and would report the plain reads of the
        // header as a race: hidden from it, not synchronized for it.
        // An array of more than MarkChunk bytes of elements is traced in
        // chunks of whole elements: the first here, the others pushed as
        // items (ChunkTag), the last first so that they come up in address
        // order, before the first chunk's children, which are drained first
        // (depth first); an item of a chunk traces that chunk alone, and
        // _drain traces it as it comes off the stack, never PrefetchWindow
        // of them at once through its window. Returns the array's start:
        // the card a chunk's unregistered child stamps (_trace).
        template<bool Parallel>
        SGCL_NO_SANITIZE void* _mark_array_childs(Page* page, void* ptr, Marker& m) noexcept {
            auto from = (uintptr_t)ptr & ~ChunkTag;
            const bool chunk = from != (uintptr_t)ptr;
            // a chunk's element lies in the array's slot
            auto start = chunk ? (uintptr_t)page->pointer_of(page->index_of((const void*)from)) : from;
            auto array = (ArrayBase*)start;
            auto metadata = array->metadata;
            if (!metadata) {
                return (void*)start;
            }
            auto& pointers = metadata->child_pointers;
            if (!pointers.any.load(std::memory_order_relaxed)) {
                return (void*)start;
            }
            // every slot up to the capacity: the buffer was zeroed, so an
            // unconstructed element holds null pointers
            auto object_size = metadata->object_size;
            auto end = start + sizeof(ArrayBase) + array->capacity * object_size;
            if (!chunk) {
                from = start + sizeof(ArrayBase);
            }
            auto stop = end;
            if (end - from > MarkChunk) {
                auto step = std::max<size_t>(1, MarkChunk / object_size) * object_size;
                if (end - from > step) {
                    stop = from + step;
                    if (!chunk) {
                        for (auto c = (end - stop + step - 1) / step; c-- > 0;) {
                            m.work.push_back({page, (void*)((stop + c * step) | ChunkTag)});
                        }
                    }
                }
            }
            for (auto data = from; data < stop; data += object_size) {
                _mark_childs<Parallel>(pointers, (void*)data, m);
            }
            return (void*)start;
        }

        // The blocks of cells their allocators have let go of (types.h:
        // UniqueReleased): the ones with every slot free are Destroyed here,
        // their marks cleared, so that the sweep of this cycle, young or
        // full, frees them; the others stay roots by state. Once per cycle,
        // after the registration and before the marking, on this thread:
        // the pages are few and the states are read eight at a time.
        SGCL_API void _release_cell_blocks() noexcept;

        // collector::statistics, root_cells (DESIGN 1161): after the sweep,
        // the cells in use on _cell_block_pages, the blocks whose slot is
        // not free (UniqueLock, UniqueReleased), each of their words that
        // is not its own address (cell_block.h: a free cell holds it), read
        // as the marking reads them; a cell taken or given back meanwhile
        // is read either way. Work of its own each cycle, a word read per
        // cell of the blocks the marking traces anyway; the caller skips it
        // when no page of blocks was registered. Cells on a block whose
        // page the next registration takes are counted from that cycle
        SGCL_API size_t _count_root_cells() noexcept;

        // Follows the children of one object. A child that is not registered
        // yet (created during this cycle, or a store the registration has not
        // seen) will be registered and demoted in the next cycle with this
        // object possibly its only referrer: the page is carded so that the
        // next young cycle traces this object again.
        template<bool Parallel>
        SGCL_INLINE_HOT void _trace(Page* page, void* ptr, bool is_array, Marker& m) noexcept {
            m.unregistered_hit = false;
            if (is_array) {
                ptr = _mark_array_childs<Parallel>(page, ptr, m);   // the array's start, a chunk's item too: the card
            } else {
                _mark_childs<Parallel>(page->metadata->child_pointers, ptr, m);   // a block of cells too: its map is full and stays so, every word a heap address (a free cell its own)
            }
            if (m.unregistered_hit) {
                Heap::stamp_card(ptr, _epoch);
            }
        }

        // Young cycle: the marked objects are not traced from the roots, so
        // the pointers stored into them since the previous cycle are found
        // here, by tracing every marked object on a carded page (page.h:
        // mark_card). Their old children are marked already and cost one
        // flag test each; the young ones get queued like any root.
        // The dirty pages are collected here; traced on this thread when
        // the cycle marks alone, dealt out to the workers by _mark_parallel
        // otherwise (the parallel pass takes them before the reachable
        // pages, each object traced at once and its finds drained).
        // The objects to retrace are the ones marked before the pass, and
        // they are taken down here, before it starts: the marks of every
        // dirty page as words (_dirty_marks, the page's run at its
        // index). Read when the page's turn came, the marks included the
        // young objects marked meanwhile, by the drains of this thread
        // (a marked object on a page being filled leads to the young
        // subtree next to it) and of the others (the young objects of one
        // cycle are one connected structure over all the dirty pages),
        // and those were traced a second time: 7% of the CPU of the young
        // cycles on the pool of binary-trees at depth 21.
        // Returns the objects to trace, for the decision on the workers.
        SGCL_API size_t _collect_dirty_pages() noexcept;

        // A dirty page of the young cycle and where its marks were taken
        // down (_collect_dirty_pages)
        struct DirtyPage {
            Page* page;
            size_t first;   // its marks' first word in _dirty_marks
        };

        SGCL_API void _trace_dirty_page(const DirtyPage& dirty, Marker& m) noexcept;

        // The marking pass: the objects whose reachable bit is set, on the
        // pages listed in _reachable_pages, and everything they lead to,
        // on this thread alone or with _mark_workers helpers (the same code
        // either way; a marker in page order on one thread, without the
        // atomics, was slower on a tree and on a random graph both). The
        // listed pages are dealt out one at a time and traced in page order
        // (_mark_page): an object's children on the same page are bits the
        // page loop takes in slot order, the others go on the thread's own
        // stack of work, traced depth first once the page is done; a child
        // found on the traced object's page during that drain gets a bit
        // and lists its page for this thread. A thread whose pages, stack
        // and the shared pile are all empty parks; a thread that has two or
        // more items or pages and sees a parked one moves half of them, the
        // older half, to the pile. The pass ends when every thread is
        // parked.
        struct MarkQueue {
            std::mutex mutex;
            std::condition_variable cv;
            std::vector<MarkItem> shared;
            std::vector<Page*> shared_pages;   // listed pages given to the pile
            std::atomic<size_t> next_page = {0};
            std::atomic<size_t> next_dirty = {0};
            unsigned total = 0;
            bool done = false;
            // read by every worker at every object, away from the mutex
            alignas(config::cache_line_size) std::atomic<unsigned> idle = {0};
        };

        SGCL_API void _mark_reachable() noexcept;

        // One thread of the parallel pass: the dirty pages first, then the
        // listed pages, one at a time from the shared counters, then
        // whatever the pile holds, until every thread is parked.
        SGCL_API void _mark_work(Marker& m) noexcept;

        // What this thread has: its listed pages, each traced and its finds
        // drained, and the stack, until both are empty
        SGCL_API void _work_local(Marker& m) noexcept;

        // One of the listed pages, traced in page order. The page is this
        // thread's (page.h: reachable) while its loop runs, and only the
        // thread a page belongs to sets its reachable bits (_mark_slot), so
        // the words are plain: each taken and cleared, its objects marked
        // (the mark bit is shared with the other threads, which may reach
        // the object through their stacks) and traced in slot order, their
        // children on this page as bits the loop takes next, a word again
        // until it has none, the page again until a pass finds none; the
        // children on other pages go on the stack, drained once the page is
        // done. The objects of a word are prefetched a few slots ahead of
        // the trace. On a tree laid out by its allocation this reads the
        // pages in address order, which a stack of objects traced depth
        // first does not (the 8 M tree: 72 ms on one thread against 88,
        // 8.7 ms with eight helpers against 11.0; the sequential marker it
        // replaced, the same loop with the other pages' children as bits
        // of their pages, gathered in a later batch, did 66 on the tree and
        // 37 ns an object on a random graph against 20 here).
        SGCL_API void _mark_page(Marker& m, Page* page) noexcept;

        // The objects on the stack are traced through a window: an object
        // popped goes to the back of the window with a prefetch of its
        // first line, and is traced when it comes out at the front,
        // PrefetchWindow pops later, its line in the cache by then. The
        // stack's order is depth first over a graph in memory the
        // allocation laid out, so every trace is a miss without this, and
        // the loads of one object's words wait for the miss before the
        // next object's can start (Cher, Hosking, Vitek: software
        // prefetching for mark-sweep).
        static constexpr unsigned PrefetchWindow = settings::mark_prefetch_window;
        // The page loop prefetches the objects of a word this many slots
        // ahead of the trace
        static constexpr unsigned PrefetchAhead = 4;
        static_assert((PrefetchWindow & (PrefetchWindow - 1)) == 0, "a power of two, or 0");

        SGCL_API void _drain(Marker& m) noexcept;

        // The older half of this thread's stack to the pile, for the parked
        // threads (the older items are the roots of the larger subtrees).
        SGCL_API void _spill(Marker& m) noexcept;

        // Takes a share of the pile, or parks until there is one. False: the
        // pass is over (every thread parked with the pile empty).
        SGCL_API bool _take_shared(Marker& m) noexcept;

        // Pages found reachable / unreachable by one run of a pass;
        // appended to the collector's arrays after the run. A page is
        // listed once: its flag says it is.
        struct PageLists {
            std::vector<Page*> reachable;
            std::vector<Page*> unreachable;

            SGCL_INLINE_HOT void push_reachable(Page* page) noexcept {
                page->reachable = Page::Listed;
                reachable.push_back(page);
            }

            SGCL_INLINE_HOT void push_unreachable(Page* page) noexcept {
                page->unreachable = true;
                unreachable.push_back(page);
            }
        };

        // The listing out of line: a push_back inlined into _mark_slot (a
        // call per child pointer) cost the marking 10%.
        SGCL_INLINE_HOT void _list_reachable(Page* page) noexcept {
            if (!page->reachable) [[unlikely]] {
                _push_reachable(page);
            }
        }

        SGCL_NOINLINE void _push_reachable(Page* page) noexcept {
            page->reachable = Page::Listed;
            _reachable_pages.push_back(page);
        }

        // The states of the unmarked registered slots of a page, eight at
        // a time: the ones reachable in this cycle (states.h) get the
        // page's reachable bit and the page goes on the list to trace. The
        // states of the other parity are left as they are here: they say
        // nothing in this cycle, and _retire_states turns them to Used
        // after the sweep, on the survivors only.
        template<bool All>
        void _update_page_marks(Page* page, PageLists& lists) noexcept {
            bool reachable_page = false;
            [[maybe_unused]] bool unreachable_page = false;
            if (All || page->state_updated.load(std::memory_order_acquire)) {
                auto current = Page::reachable_state();
                auto states = page->states();
                auto flags = page->flags();
                auto count = page->flags_count();
                for (unsigned i = 0; i < count; ++i) {
                    auto& flag = flags[i];
                    auto unreachable = flag.registered & ~flag.marked;
                    auto offset = i * Page::FlagBitCount;
                    // eight states per step (states.h): the unmarked slots
                    // whose state the barrier set, as bits
                    for (unsigned g = 0; g < Page::FlagBitCount; g += 8) {
                        auto group = (unreachable >> g) & 0xFF;
                        if (!group) {
                            continue;
                        }
                        auto w = States8::load(states + offset + g);
                        auto found = States8::reachable(w, current) & group;
#ifdef SGCL_TRACE_STACK
                        for (auto f = found; f; f &= f - 1) {
                            std::fprintf(stderr, "[updated%s] %p type %s\n", All ? " all" : "", page->pointer_of(offset + g + std::countr_zero(f)), page->metadata->type_info.name());
                        }
#endif
                        flag.reachable |= Page::Flag(found) << g;
                        reachable_page |= found != 0;
                        if constexpr(All) {
                            unreachable_page |= (group & ~found) != 0;
                        }
                    }
                }
            }
            if (reachable_page && !page->reachable) {
                lists.push_reachable(page);
            }
            if constexpr(All) {
                if (unreachable_page && !page->unreachable) {
                    lists.push_unreachable(page);
                } else if (!unreachable_page) {
                    page->unmarked = false;   // the unmarked slots found, if any, are reachable: marked by this round
                }
            }
        }

        // Retires the states of the other parity to Used, after the sweep,
        // on the pages whose states the barrier set before this cycle
        // registered them (Page::retire): the parity has two values, so a
        // state set two cycles ago would read as current again. Only the
        // survivors are looked at (registered is folded to marked by the
        // sweep): the dead had their states set to Unused by the sweep, so
        // an allocation-heavy program pays no compare-exchange for them.
        // Safe to leave until here: a state of the other parity says
        // nothing in this cycle, and the next flip is after this pass. A
        // compare-exchange of the word of eight, since the barrier may set
        // any of the eight to the current parity meanwhile.
        SGCL_API void _retire_states() noexcept;

        // Objects created after this cycle registered their page (the page's
        // object_created flag is up again) and released from their
        // unique_ptr with an allocation parity that was not the current one
        // (page.h: set_state_released): their state is the current one
        // without Fresh, which nothing else leaves on an unregistered slot,
        // and their constructors may have read the old epoch, so what they
        // point to may have no state of its own. Registered here, before
        // every round of the marking, and put on the round's list: the
        // round takes the state for reachable and traces them. The pages
        // are visited by their flag, which costs the round a load per page:
        // on the pool when there are many (1.8 ms a cycle on the collector's
        // thread alone with 24 threads allocating), each run listing the
        // pages it registered on (LateLists), joined after the pass.
        // With All, the same pass picks out the pages that may hold
        // unmarked registered slots (page.h: unmarked) for the pass over
        // the states (_mark_updated<true>): a second walk over the headers
        // on the collector's thread alone, right after the helpers had read
        // them, cost again what the pool saved.
        //
        // The pool only for enough work: the pages the last pass found
        // something to look at on (object_created: their unregistered
        // slots read), from config::sweep_page_threshold on, as a sweep of
        // as many pages would; the flags of the others are a load each,
        // 16000 of them some 80 microseconds. A pass of every round of the
        // marking on the pool cost the mutators of a loaded machine (8
        // threads allocating, 24 busy) a tenth of their throughput.
        template<bool All>
        void _register_late() noexcept {
            auto current = Page::reachable_state();
            auto workers = _pool.workers(_late_pages_scanned, config::sweep_page_threshold);
            auto results = _parallel_array_with<LateLists>(workers, _pages.size(), [this, current](size_t begin, size_t end) {
                std::atomic_thread_fence(std::memory_order_acquire);
                LateLists lists;
                for (auto i = begin; i < end; ++i) {
                    auto page = _pages[i];
                    lists.scanned += _register_late_page(page, current, lists.unreachable);
                    if constexpr(All) {
                        if (page->unmarked) {
                            lists.unmarked.push_back(page);
                        }
                    }
                }
                return lists;
            });
            if constexpr(All) {
                _unmarked_pages.clear();
            }
            _late_pages_scanned = 0;
            for (auto& lists : results) {
                _late_pages_scanned += lists.scanned;
                _unreachable_pages.insert(_unreachable_pages.end(), lists.unreachable.begin(), lists.unreachable.end());
                if constexpr(All) {
                    _unmarked_pages.insert(_unmarked_pages.end(), lists.unmarked.begin(), lists.unmarked.end());
                }
            }
        }

        // One run's pages of the late registration: the ones it listed
        // unreachable (registered on), and with All the ones that may hold
        // unmarked registered slots
        struct LateLists {
            std::vector<Page*> unreachable;
            std::vector<Page*> unmarked;
            size_t scanned = 0;   // the pages with object_created raised, whose slots were read
        };

        static void _merge(LateLists& into, LateLists&& from) {
            into.scanned += from.scanned;
            _append(into.unreachable, std::move(from.unreachable));
            _append(into.unmarked, std::move(from.unmarked));
        }

        SGCL_API static size_t _register_late_page(Page* page, State current, std::vector<Page*>& unreachable) noexcept;

        // Objects whose state the barrier set since the demotion: over every
        // registered page (All) or over the pages that still hold unmarked
        // objects, when their flag says something was stored.
        template<bool All>
        void _mark_updated() noexcept {
            std::atomic_thread_fence(std::memory_order_acquire);
            _register_late<All>();
            std::vector<PageLists> results;
            if constexpr(All) {
                // over the pages that may hold unmarked registered slots,
                // picked out by their headers in the pass above, so that the
                // pool is asked for as many as there are: in a young cycle
                // most pages have none, and a pass over them all on the
                // pool cost more in its dispatch than in its work
                results = _parallel_array<PageLists>(_unmarked_pages.size(), [this](size_t begin, size_t end) {
                    std::atomic_thread_fence(std::memory_order_acquire);
                    PageLists lists;
                    for (auto i = begin; i < end; ++i) {
                        _update_page_marks<All>(_unmarked_pages[i], lists);
                    }
                    return lists;
                });
            } else {
                results = _parallel_array<PageLists>(_unreachable_pages.size(), [this](size_t begin, size_t end) {
                    std::atomic_thread_fence(std::memory_order_acquire);
                    PageLists lists;
                    for (auto i = begin; i < end; ++i) {
                        _update_page_marks<All>(_unreachable_pages[i], lists);
                    }
                    return lists;
                });
            }
            for (auto& lists : results) {
                _reachable_pages.insert(_reachable_pages.end(), lists.reachable.begin(), lists.reachable.end());
                _unreachable_pages.insert(_unreachable_pages.end(), lists.unreachable.begin(), lists.unreachable.end());
            }
            if constexpr(All) {
                _mark_hazard_pointers();
            }
        }

        // Runs the destructor of a dying object. Its tracked_ptr members are
        // left as they are: the objects they point to may be dying in the
        // same sweep, destroyed already or on another thread, so a
        // destructor must not read them (README, "Pointer maps"). Nothing
        // is nulled first: the map of pointer words is approximate (a word
        // is in it until seen holding a non-heap value), and a store through
        // it could hit data. An owning unique_ptr is different: the owned
        // object is never garbage while owned, its owner destroys it.
        // Buffers have no destroy function (array_base.h): a container
        // destroys its own elements, the collector only frees the pages.
        SGCL_INLINE_HOT static void _destroy(Page* page, void* ptr) noexcept {
            auto destroy = page->metadata->destroy;
            if (destroy) {
                destroy(ptr);
            }
        }

#if defined(SGCL_ASAN)
        // A swept slot poisoned whole (os.h: SGCL_ASAN): a read of the dead
        // object through a pointer kept aside is a use after free; the
        // allocator unpoisons the slot when it hands it out again
        // (object_pool_allocator_base.h, object_allocator.h). A range of
        // pages (a buffer past a page) has its shadow given back first
        // (os.h: asan::release) and its first megabyte poisoned: written
        // whole, the shadow of a gigabyte's buffer held 128 MB resident, at
        // every address a range ever had; a read of a dead buffer past its
        // first megabyte goes unreported. In the fold, once every run of
        // the sweep is done (_remove_garbage), not in the sweep: a
        // destructor the sweep runs may still read a buffer that dies in
        // the same sweep, whose slot is not reissued before the sweep's end
        // (a vector held by a dying object destroys the elements of its
        // dying buffer: vector.h, ~vector).
        static constexpr size_t AsanFreedRangeBytes = size_t(1) << 20;

        SGCL_INLINE_HOT static void _poison_slot(Page* page, unsigned index) noexcept {
            if (page->metadata->pool_allocated) {
                SGCL_ASAN_POISON_FREED(page->pointer_of(index), page->object_size);
            } else {
                SGCL_ASAN_RELEASE((const void*)page->data, page->data_size());
                SGCL_ASAN_POISON_FREED((const void*)page->data, std::min(page->data_size(), AsanFreedRangeBytes));
            }
        }
#endif

        // What one range of the sweep found: the objects it removed, and
        // the pages it emptied by more than half, which leave for the heap
        // or the allocators' buffers (_release_unused_pages)
        struct SweepResult {
            size_t removed = 0;
            std::vector<Page*> freed;     // every slot free: detached (is_used lowered), for the heap
            std::vector<Page*> partial;   // their bitmaps to rebuild, for the buffer
            std::vector<Page*> carried;   // owned or on an empty list: looked at again at the next release
        };

        SGCL_API static void _append(std::vector<Page*>& into, std::vector<Page*>&& from);

        SGCL_API static void _merge(SweepResult& into, SweepResult&& from);

        // A page the sweep emptied slots of, on the sweeping thread right
        // after its sweep: emptied by more than half since its bitmap was
        // last rebuilt, and loose (no allocator owns it, it is on no list
        // of empty pages), it leaves; owned or on a list, it is carried
        // to the next release, where it is looked at again (an allocator
        // lets its page go without a sweep, which would never look at it
        // again). The checks the scan of every page made after the sweep
        // (it cost 0.8 ms a cycle over 16000 pages, 24 threads allocating):
        // a page the sweep did not empty a slot of is as it was, apart
        // from those owned or on a list, which the carried ones are.
        SGCL_API static void _check_release(Page* page, SweepResult& result) noexcept;

        // A page that leaves: the pages of large objects and the pool
        // pages with every slot free (a page whose every slot the sweeps
        // freed since its bitmap was last rebuilt is entirely free without
        // a read of its states: a page nobody owns hands out nothing, and
        // its owner does not see the slots freed under it until the
        // rebuild) are detached, the others' bitmaps are rebuilt for the
        // buffer
        SGCL_API static void _take_released(Page* page, SweepResult& result) noexcept;

        // Destroys the garbage of one range of the unreachable pages and
        // frees the slots; the page's registered bits are folded by
        // _remove_garbage once every range is done.
        SGCL_API SweepResult _sweep(size_t begin, size_t end) noexcept;

#if defined(SGCL_TSAN)
        // The thread sanitizer's view of the cycle's verdict (types.h:
        // SGCL_TSAN_DROP: what is asserted and what is not). A mutator's drop
        // released its history on the dropped object's key; the engine
        // orders the drop before the sweep by the scan or the marking that
        // read the word after it and by the cycle's fences, which the
        // sanitizer does not see. Here, on the collector's thread after the
        // marking (the pool's sweepers start from it under its mutex), the
        // keys of the garbage the sweep runs code on are acquired: an object
        // whose type has a destructor, and a buffer whose elements hold
        // tracked words (the element metadata in its header), which may lead
        // to one (an object reachable only through other garbage was never
        // dropped by a word store: its last pointer died with its holder, so
        // all those keys, not each destructor its own). Not an object of
        // plain data (an int, a string's characters, a buffer of ints):
        // nothing runs on it, its drop orders nothing.
        SGCL_NO_SANITIZE SGCL_API void _tsan_acquire_dropped() noexcept;

        // The sync objects of a dead slot dropped, in the fold once every destructor of the sweep has run (as
        // _poison_slot): the drops' key, an atomic or a mutex of the dead object, as free() drops a block's (else
        // every address a drop ever named kept one, a clock of its own each); then its accesses reset, as malloc's
        // next block starts clean: a thread's reads of a dead plain object, whose drop orders nothing, are no race
        // with the slot's next constructor on another thread (DESIGN 950, 960). The runtime's interface for a
        // garbage-collected heap does both (the Java one: a range freed, a range allocated; the heap is mapped, it
        // holds no blocks of malloc's).
        SGCL_API static void _tsan_forget(Page* page, unsigned index) noexcept;
#endif

        // The sweep runs here while the garbage of a cycle is small, and on
        // the pool (config::sweep_page_threshold, config::sweep_threads_max) when it is
        // not: the threads claim pieces of the array of unreachable pages
        // (_parallel_array). The pages it empties are gathered in _swept.
        SGCL_API size_t _remove_garbage() noexcept;

        // Helper threads for the passes over pages. Created on first use,
        // parked on a condition variable between uses, told to leave when the
        // collector terminates. A worker that runs a destructor creating a
        // tracked_ptr registers itself like any thread; its parked stack is
        // harmless.
        class WorkerPool {
        public:
            // 0 while a pass has little to do; a pass over `pages` pages is
            // worth sharing from config::sweep_page_threshold on
            SGCL_INLINE_HOT unsigned workers_for(size_t pages) {
                return workers(pages, config::sweep_page_threshold);
            }

            // 0 below `threshold` units of work; otherwise one helper per
            // quarter of the threshold, up to the ceiling and the budget
            // (HelperBudget::workers). `regardless`: the work does not come
            // from allocation (stack scanning), so the policy does not
            // apply to it.
            unsigned workers(size_t units, size_t threshold, bool regardless = false) {
                bool releasing = _releasing && _releasing->load(std::memory_order_relaxed);
                auto wanted = _policy.workers(units, threshold, regardless, _forced.load(std::memory_order_relaxed), releasing);
                if (!wanted) {
                    return 0;
                }
                _last = std::max(_last, wanted);
                if (wanted > _threads.size()) {
                    while (_threads.size() < wanted) {
                        auto index = (unsigned)_threads.size();
                        _threads.emplace_back([this, index] { _run(index); });
                    }
                }
                return wanted;
            }

            SGCL_INLINE_HOT unsigned last_workers() const noexcept {
                return _last;
            }

            SGCL_INLINE_HOT unsigned size() const noexcept {
                return (unsigned)_threads.size();
            }

            // The policy, once per cycle (HelperBudget::decide): `live` is
            // the live memory now; `behind`: the cycle before ended with
            // the wake rule met already, so this one starts without a
            // sleep: the mutators allocate faster than the collector, as it
            // is, collects. The growth is measured from the lowest live
            // memory seen since the helpers were last switched off, so that
            // a steady growth of a few MB per cycle adds up to the
            // threshold like one spike would. `full`: the cycle before was
            // a full one (a step down waits for a calm one).
            SGCL_INLINE_HOT void decide(int64_t live, bool behind, bool full) noexcept {
                _policy.decide(live, behind, full);
            }

            SGCL_INLINE_HOT bool enabled() const noexcept {
                return _policy.enabled();
            }

            // The helpers a pass may take now (the statistics, the
            // diagnostics' line)
            SGCL_INLINE_HOT unsigned budget() const noexcept {
                return _policy.budget();
            }

            // The most helpers; fixed when the pool is made
            SGCL_INLINE_HOT unsigned ceiling() const noexcept {
                return _policy.ceiling();
            }

            // The releaser's flag of a batch in flight (PageReleaser::
            // in_flight): while it is up, a pass takes at most ceiling - 1
            // helpers (HelperBudget::workers)
            SGCL_INLINE_HOT void count_releaser(const std::atomic<bool>* releasing) noexcept {
                _releasing = releasing;
            }

            // The CPU time of the helpers' tasks so far: every helper adds
            // its own thread's time over each task it ran, before the pass
            // that waits for it learns it is done (cpu_seconds)
            SGCL_INLINE_HOT uint64_t cpu_nanoseconds() const noexcept {
                return _cpu_nanoseconds.load(std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT void reset_last() noexcept {
                _last = 0;
            }

            // Runs fn(0) .. fn(workers - 1) on the helpers; the caller runs
            // its own share meanwhile and then wait()s.
            SGCL_API void start(unsigned workers, std::function<void(unsigned)>* fn);

            SGCL_INLINE_HOT void wait() {
                std::unique_lock<std::mutex> lock(_mutex);
                _done.wait(lock, [this] { return _pending == 0; });
                _active = 0;
                _fn = nullptr;
            }

            // The end of a pass whose work the threads claim as they go
            // (_parallel_array): the caller has found nothing more to
            // claim, so the helpers that have not joined yet are told not
            // to, and only the ones inside the pass are waited for
            SGCL_INLINE_HOT void close() {
                std::unique_lock<std::mutex> lock(_mutex);
                _active = 0;
                _done.wait(lock, [this] { return _running == 0; });
                _fn = nullptr;
            }

            SGCL_API void stop();

        private:
            void _run(unsigned index) {
                collector_owned_thread = true;   // its stack is never scanned, should it register (thread.h: collector_owned)
                uint64_t seen = 0;
                for (;;) {
                    std::function<void(unsigned)>* fn;
                    {
                        std::unique_lock<std::mutex> lock(_mutex);
                        _wake.wait(lock, [&] { return _stopping || (_generation != seen && index < _active); });
                        if (_stopping) {
                            return;
                        }
                        seen = _generation;
                        fn = _fn;
                        ++_running;
                    }
                    auto cpu = os::thread_cpu_nanoseconds();
                    (*fn)(index);
                    _clear_own_stack();
                    auto spent = os::thread_cpu_nanoseconds();
                    _cpu_nanoseconds.fetch_add(spent > cpu ? spent - cpu : 0, std::memory_order_relaxed);   // before the lock below: the pass's wait reads it
                    std::lock_guard<std::mutex> lock(_mutex);
                    --_running;
                    if (--_pending == 0 || _running == 0) {
                        _done.notify_one();
                    }
                }
            }

            std::vector<std::thread> _threads;
            std::mutex _mutex;
            std::condition_variable _wake;
            std::condition_variable _done;
            std::function<void(unsigned)>* _fn = nullptr;
            uint64_t _generation = 0;
            unsigned _last = 0;
            HelperBudget _policy{HelperBudget::default_ceiling()};
            const std::atomic<bool>* _releasing = nullptr;
            std::atomic<uint64_t> _cpu_nanoseconds = {0};
            std::atomic<unsigned> _forced = {0};   // stepping: this many helpers for every pass, whatever the work (step_helpers); written by the test's thread, read by the collector's

        public:
            // The helpers for every pass regardless of the thresholds, or 0
            // for the policy; for the tests of the parallel paths on a
            // small heap (collector.h: stepper::helpers)
            SGCL_INLINE_HOT void force(unsigned n) noexcept {
                _forced.store(n, std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT bool forced() const noexcept {
                return _forced.load(std::memory_order_relaxed) != 0;
            }
            unsigned _active = 0;
            unsigned _pending = 0;
            unsigned _running = 0;   // helpers inside the pass's function (close)
            bool _stopping = false;
        };

        // Zeroes the dead frames below the caller's, on any thread (no
        // registration needed): config::stack_clear_size, within the stack.
        SGCL_API SGCL_NOINLINE static void _clear_frames_below() noexcept;

        // A collector thread that ran destructors creating tracked_ptrs is a
        // registered thread: its stack is scanned, and while it is parked the
        // dead frames of those destructors would keep whatever they pointed
        // to alive. Zeroed after every task and every cycle.
        SGCL_INLINE_HOT static void _clear_own_stack() noexcept {
            if (!thread_registered()) {
                return;
            }
            os::hidden_call([](void*) {}, nullptr, stack_clear_limit(config::stack_clear_size));
        }

        // A pass over an index range [0, count) shared with the pool;
        // per_range(begin, end) returns the result of a piece, merged into
        // its thread's. The pieces, a few per thread, are claimed from a shared counter,
        // and this thread claims too: a helper that starts late (woken
        // late, or not run by the system for a while) finds the work done
        // by the others, and the pass does not wait for it (WorkerPool::
        // close). Cut into one range per thread, a pass waited for its
        // slowest helper: with eight helpers on a loaded machine, passes
        // of a fraction of a millisecond took several.
        static void _merge(size_t& into, size_t from) noexcept {
            into += from;
        }

        static void _merge(int&, int) noexcept {
        }

        static void _merge(PageLists& into, PageLists&& from) {
            into.reachable.insert(into.reachable.end(), from.reachable.begin(), from.reachable.end());
            into.unreachable.insert(into.unreachable.end(), from.unreachable.begin(), from.unreachable.end());
        }

        template<class R, class F>
        std::vector<R> _parallel_array(size_t count, F per_range) {
            return _parallel_array_with<R>(_pool.workers_for(count), count, per_range);
        }

        // The same with the helpers given (_register_pages: by the pages
        // of the last registration, not by the count of threads)
        template<class R, class F>
        std::vector<R> _parallel_array_with(unsigned workers, size_t count, F per_range) {
            std::vector<R> results(workers + 1);
            if (!workers) {
                results[0] = per_range(size_t(0), count);
                return results;
            }
            if (_pool.forced()) {
                // the stepper's helpers (step_helpers): one range per thread,
                // each run on its own thread and waited for, so that the
                // tests of the parallel paths keep them on a small heap,
                // where this thread would claim every piece first
                auto edge = [&](size_t w) { return w * count / (workers + 1); };   // a range for a helper from two pages on
                std::function<void(unsigned)> fn = [&](unsigned w) {
                    results[w] = per_range(edge(w), edge(w + 1));
                };
                _pool.start(workers, &fn);
                results[workers] = per_range(edge(workers), count);
                _pool.wait();
                return results;
            }
            auto piece = std::max<size_t>(1, count / ((workers + 1) * 4));   // four per thread
            std::atomic<size_t> next = {0};
            auto claim = [&](unsigned w) {
                for (;;) {
                    auto begin = next.fetch_add(piece, std::memory_order_relaxed);
                    if (begin >= count) {
                        return;
                    }
                    _merge(results[w], per_range(begin, std::min(count, begin + piece)));
                }
            };
            std::function<void(unsigned)> fn = claim;
            _pool.start(workers, &fn);
            claim(workers);
            _pool.close();
            return results;
        }

        // The same over an index range [0, count), without results.
        template<class F>
        void _parallel_range(size_t count, F per_range) {
            _parallel_array<int>(count, [&](size_t begin, size_t end) {
                per_range(begin, end);
                return 0;
            });
        }

        // The thread that gives the pages a cycle released back, while the
        // next cycle runs: the pool pages into their buffers (the buffer's
        // waiting pages rebuilt under its lock, the free ones among them
        // out: ObjectPoolAllocatorBase::late_empty_pages), the detached
        // pages to the heap (the heap's lock and table, 15000 pages a
        // cycle with 24 threads allocating: 1.9 ms of a 18 ms cycle on the
        // collector's thread, where nothing else ran meanwhile). Made on
        // first use, parked between batches. The collector waits for it
        // before the sweep (the rebuild of a waiting page resets the count
        // of freed slots the sweep adds to, and a lost count would give
        // back a page with live objects), before it reports a cycle to a
        // caller waiting for one or to the stepper (the pages back in the
        // heap, as before), and at its end. It deletes no header: the next
        // cycle's scans may still read the header of a page it gave back,
        // until the collector deletes it at its next release.
        class PageReleaser {
        public:
            // The releaser idle (wait()): `batch` handed over, left empty
            SGCL_API void start(std::vector<Page*>& batch);

            // Until the batch handed over last is given back
            void wait() noexcept {
                std::unique_lock<std::mutex> lock(_mutex);
                ++_waits;
                if (_busy) {
                    // the diagnostics (SGCL_MARK_STATS): how often and how long the collector waited
                    ++_blocked;
                    auto t = std::chrono::steady_clock::now();
                    _done.wait(lock, [this] { return !_busy; });
                    _blocked_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
                }
            }

            SGCL_API void stop();

            SGCL_INLINE_HOT size_t waits() const noexcept {
                return _waits;
            }

            SGCL_INLINE_HOT size_t blocked() const noexcept {
                return _blocked;
            }

            SGCL_INLINE_HOT double blocked_ms() const noexcept {
                return _blocked_ms;
            }

        private:
            SGCL_API void _run();

        public:
            // The batch by type (Metadata::empty_page, its list; the
            // releaser's, or the collector's while the releaser is idle),
            // each type's pages to its free function
            // (ObjectPoolAllocatorBase::free_pool_pages, ObjectAllocator::free)
            static void release(const std::vector<Page*>& batch) noexcept {
                Metadata* metadata = nullptr;
                for (auto page : batch) {
                    auto m = page->metadata;
                    if (!m->used) {
                        m->used = true;
                        m->next = metadata;
                        metadata = m;
                    }
                    page->next_empty = m->empty_page;
                    m->empty_page = page;
                }
                while (metadata) {
                    auto next = metadata->next;
                    metadata->free(metadata->empty_page);
                    metadata->used = false;
                    metadata->empty_page = nullptr;
                    metadata->next = nullptr;
                    metadata = next;
                }
            }

            // A batch handed over and not given back yet: read relaxed by
            // the pool when it decides a pass's helpers (WorkerPool::
            // count_releaser), where a stale value costs a helper at most
            std::atomic<bool> in_flight = {false};

            // The CPU time of the batches given back on this thread so far
            // (collector::statistics: cpu_seconds)
            std::atomic<uint64_t> cpu_nanoseconds = {0};

        private:
            std::thread _thread;
            std::mutex _mutex;
            std::condition_variable _wake;
            std::condition_variable _done;
            std::vector<Page*> _batch;   // the releaser's while busy
            bool _busy = false;
            bool _stopping = false;
            size_t _waits = 0;
            size_t _blocked = 0;
            double _blocked_ms = 0;
        };

        // After the sweep, which took the pages it emptied by more than
        // half (_check_release: _swept): the carried pages looked at
        // again, the bitmaps of the partly free ones rebuilt (on the pool
        // when there are many), the detached ones (every slot free, the
        // pages of large objects, the buffers' free pages the releaser
        // took out last time) dropped from the arrays and counted free,
        // the batch handed to the releaser (PageReleaser), the headers of
        // the pages it gave back during this cycle deleted. The releaser is
        // idle here: the collector waited for it before the sweep.
        SGCL_API void _release_unused_pages();

        // The batch to the releaser from config::release_thread_pages pages
        // on; a smaller one given back here at once, the releaser not woken
        // (it is idle: the collector waited for it before the sweep), with
        // the buffers' free pages it finds detached and given back too
        SGCL_API void _hand_over();

        // The pages detached (is_used lowered) out of the arrays, their
        // headers kept for the next release, and counted free now, for the
        // wake rule (MemoryCounters::end_cycle) and the budget of the
        // helpers, though the releaser gives them back later
        SGCL_API void _detach(const std::vector<Page*>& freed);

        // A cycle reported to a caller waiting for one (or to the stepper,
        // or at the end): the batch given back, and the buffers' pages the
        // releaser found entirely free in it given back too, at once,
        // rather than at the next release (a caller at the memory ceiling
        // would otherwise retry without them)
        SGCL_API void _release_now();

        // Stepping (collector.h: stepper), for the tests of the engine: a
        // test takes the collector and lets it through one gate at a time,
        // doing a mutator's work in between, where a race would have to be
        // lucky to land. The gates sit at the phase boundaries of a cycle;
        // the collector, arriving at one, records it and waits until the
        // test has allowed that many gates; between cycles it parks at the
        // Start gate instead of sleeping. Outside stepping a gate is one
        // relaxed load. The test's own thread is the mutator, so nothing
        // the test does between two gates can wait for the collector
        // (force_collect and the live-object queries would).
        enum class Gate : int { Start, Flipped, Registered, Roots, Marked, Swept, Released, Count };

        SGCL_API void _gate(Gate g) noexcept;

    public:
        // What holds an object (collector.h: get_referrers, get_path_to_root),
        // under the pause of get_live_objects: the collector stands after a
        // full cycle, so the marked objects are the live ones and nothing
        // moves the pages; the mutators run on, so a word is read as the
        // scan reads it and may have changed by the time it is reported.
        struct Referrer {
            enum class Kind : int { Object, Buffer, Stack, Cell, Unique, Weak };
            Kind kind;
            const void* holder;           // the object, buffer or block that holds the word; the word itself on a stack
            const std::type_info* type;   // the holder's type; a buffer's element type; null for a stack
            size_t offset;                // the word's byte offset in the holder
            std::thread::id thread = {};  // a stack word: whose stack; no thread for the rest
        };

        // The object `p` points at or into: its first byte and the one past
        // it, or nothing for a pointer that is not into a live managed object
        SGCL_API pair<const char*, const char*> object_of(const void* p) noexcept;

        // `boundary`: the frame of the public function on the calling
        // thread; that thread's words below it (the diagnostic's own) are
        // left out of referrers(), its whole stack out of path_to_root()
        SGCL_API std::vector<Referrer> referrers(const void* p, uintptr_t boundary) noexcept;

        // A chain from `p` up to a root: [0] holds p, [1] holds [0]'s
        // holder, ..., the last is a root (an object a unique_ptr owns, a
        // released block of cells, a word on a stack). Empty for a pointer
        // that is not into a live object, or for an object nothing reaches
        // but the diagnostic's own frames. A search from the roots down,
        // breadth first, the roots by state first, then the other threads'
        // stacks, and the calling thread's frames above the call only when
        // nothing else reaches the object: the caller holds the pointer it
        // asks about and asks what else does, and a chain that ends on its
        // own stack says that nothing else does.
        SGCL_API std::vector<Referrer> path_to_root(const void* p, uintptr_t boundary) noexcept;

        // What dies with an object: the objects reachable from it and from
        // nowhere else (the roots, the other objects) and their bytes, the
        // object itself included. Two searches: everything reachable with
        // the object as a wall, then everything reachable from the object
        // that the first did not reach. A weak cell's word is not followed
        // by either (it holds nothing); a block of cells is followed.
        struct Retained {
            size_t objects;
            size_t bytes;
        };

        SGCL_API Retained retained(const void* p, uintptr_t boundary) noexcept;

        // The whole live heap at one moment, for a heap snapshot
        // (collector.h: write_heap_snapshot), under the pause of
        // get_live_objects and by the reads of referrers(): nothing of the
        // collector's is written. To `f`, in three runs:
        // f.object(HeapObject) for every live object, page by page; then,
        // the objects again in the same order, f.edge(object, offset,
        // target) for every word of each (by the type's map, a buffer by
        // its element type's map over its capacity, every used cell of a
        // block, a weak cell's target) that points into a live object,
        // `target` that object's first byte; then f.root(Referrer, target)
        // for every root: an object a unique_ptr owns and a block of cells
        // in use (Unique, the object itself its target), a word of a stack
        // that points into a live object (Stack; the calling thread's frames
        // from `boundary` up, the diagnostic's own below it left out).
        struct HeapObject {
            const void* address;
            const std::type_info* type;   // a buffer's element type, typeid(T[])
            size_t bytes;                 // the slot it occupies
            size_t element_size;          // a buffer's element; 0 for the rest
            Referrer::Kind kind;          // Object, Buffer, Cell (a block of cells) or Weak (a weak cell)
        };

        template<class Visitor>
        void visit_heap(uintptr_t boundary, Visitor& f) noexcept {
            if (!_walkable()) {
                return;   // the collector runs (referrers)
            }
            auto live = [this](const void* word) -> const void* {
                auto begin = object_of((const void*)os::load_word(word)).first;
                if (!begin) {
                    return nullptr;
                }
                auto page = Page::page_of(begin);
                auto index = page->index_of(begin);
                return (page->flags()[Page::flag_index_of(index)].marked & Page::flag_mask_of(index)) ? begin : nullptr;
            };
            for (auto page : _pages) {
                _for_each_live_object(page, [&](const void* object) {
                    auto metadata = page->metadata;
                    size_t element = 0;
                    if (metadata->is_array) {
                        auto m = ((const ArrayBase*)object)->metadata;
                        element = m ? m->object_size : 0;
                    }
                    f.object(HeapObject{object, &_type_of(page, object), metadata->pool_allocated ? metadata->object_size : page->data_size(), element, _kind_of(page)});
                });
            }
            for (auto page : _pages) {
                bool cells = page->is_used && page->metadata->is_cell_block;
                _for_each_live_object(page, [&](const void* object) {
                    _for_each_word(page, object, [&](const void* word) {
                        if (cells && CellBlock::is_free(word)) {   // a free cell holds its own address
                            return;
                        }
                        if (auto target = live(word)) {
                            f.edge(object, (size_t)((const char*)word - (const char*)object), target);
                        }
                    });
                });
            }
            for (auto page : _pages) {
                _for_each_live_object(page, [&](const void* object) {
                    auto s = Page::state_of(object);
                    if (Page::is_unique_state(s) || s == State::UniqueReleased) {
                        f.root(Referrer{Referrer::Kind::Unique, object, &_type_of(page, object), 0}, object);
                    }
                });
            }
            _for_each_stack_word(boundary, false, [&](const void* word, Thread::Data* thread) {
                if (auto target = live(word)) {
                    f.root(Referrer{Referrer::Kind::Stack, word, nullptr, 0, thread_of_word(thread->thread)}, target);
                }
            });
        }

    private:
        // A bit per slot of the pages walked, outside the collector's flags
        struct Visited {
            std::unordered_map<Page*, std::vector<Page::Flag>> bits;

            SGCL_API bool add(const void* object);
        };

        SGCL_INLINE_HOT static Referrer::Kind _kind_of(Page* page) noexcept {
            return page->metadata->is_cell_block ? Referrer::Kind::Cell
                 : page->metadata->is_weak_cell ? Referrer::Kind::Weak
                 : page->metadata->is_array ? Referrer::Kind::Buffer
                 : Referrer::Kind::Object;
        }

        SGCL_INLINE_HOT static const std::type_info& _type_of(Page* page, const void* object) noexcept {
            if (page->metadata->is_array) {
                auto metadata = ((const ArrayBase*)object)->metadata;
                return metadata ? metadata->type_info : page->metadata->type_info;
            }
            return page->metadata->type_info;
        }

        // The registered, marked objects of a page: after a full cycle, the live ones
        template<class F>
        void _for_each_live_object(Page* page, F&& f) noexcept {
            if (!page->is_used) {
                return;
            }
            auto flags = page->flags();
            auto count = page->flags_count();
            for (unsigned i = 0; i < count; ++i) {
                auto live = flags[i].registered & flags[i].marked;
                while (live) {
                    auto index = i * Page::FlagBitCount + std::countr_zero(live);
                    live &= live - 1;
                    if (index < page->metadata->object_count) {
                        f(page->pointer_of(index));
                    }
                }
            }
        }

        // The words of an object that may hold pointers, as the marking
        // reads them: by the type's map, by the element type's map over a
        // buffer's capacity, every word of a block of cells (the free ones
        // hold their own address, never an object), the target of a weak cell
        template<class F>
        void _for_each_word(Page* page, const void* object, F&& f) noexcept {
            auto metadata = page->metadata;
            if (metadata->is_cell_block) {
                for (auto& slot : ((const CellBlock*)object)->slots) {
                    f(&slot);
                }
            } else if (metadata->is_weak_cell) {
                f(&((const WeakCell*)object)->target);
            } else if (metadata->is_array) {
                auto array = (const ArrayBase*)object;
                if (!array->metadata) {
                    return;
                }
                auto& map = array->metadata->child_pointers;
                auto size = array->metadata->object_size;
                auto data = (const char*)object + sizeof(ArrayBase);
                for (size_t k = 0; k < array->capacity; ++k, data += size) {
                    _for_each_mapped_word(map, data, f);
                }
            } else {
                _for_each_mapped_word(metadata->child_pointers, object, f);
            }
        }

        template<class F>
        static void _for_each_mapped_word(ChildPointers& map, const void* object, F&& f) noexcept {
            for (size_t w = 0; w < map.map.size(); ++w) {
                auto bits = map.word(w);
                while (bits) {
                    auto offset = w * 64 + std::countr_zero(bits);
                    bits &= bits - 1;
                    f((const RawPointer*)object + offset);
                }
            }
        }

        // The words of the calling thread's stack from `boundary` up: the
        // caller's frames, not the diagnostic's below, which hold the
        // pointer asked about
        template<class F>
        void _for_each_own_stack_word(uintptr_t boundary, F&& f) noexcept {
            for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
                if (boundary >= thread->stack_begin && boundary < thread->stack_end) {
                    _for_each_word_of(boundary, thread->stack_end, thread, f);
                    return;
                }
            }
        }

        template<class F>
        void _for_each_word_of(uintptr_t begin, uintptr_t end, Thread::Data* thread, F&& f) noexcept {
            _stack_segments.clear();
            _stack_segments_of(begin, end);
            for (auto& segment : _stack_segments) {
                for (auto word = segment.begin; word < segment.end; word += sizeof(uintptr_t)) {
                    f((const void*)word, thread);
                }
            }
        }

        // The words of the used part of every registered thread's stack;
        // the calling thread's from `boundary` up (its frames below hold the
        // pointer asked about), or not at all. The exit handshake of the
        // collector's own scan (_mark_stack_roots, ~Thread): stack_scan
        // raised before exiting is read, both seq_cst, so either the
        // thread is skipped or it waits in ~Thread until the walk is over;
        // checked once without it, a thread ended under the walk and its
        // stack went away (tests/core/engine_exit.cpp). The collector is
        // paused meanwhile, so the flag is this walk's alone.
        template<class F>
        void _for_each_stack_word(uintptr_t boundary, bool skip_own, F&& f) noexcept {
            for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
                if (thread->is_deleted.load(std::memory_order_acquire)) {
                    continue;
                }
                auto begin = thread->stack_begin;
                auto end = thread->stack_end;
                if (boundary >= begin && boundary < end) {
                    if (skip_own) {
                        continue;
                    }
                    begin = boundary;
                }
                thread->stack_scan.store(true, std::memory_order_seq_cst);
                if (thread->exiting.load(std::memory_order_seq_cst)) {
                    thread->stack_scan.store(false, std::memory_order_release);
                    continue;
                }
#if !defined(NDEBUG)
                if (auto hook = debug_stack_walk_hook) {
                    hook(thread);
                }
#endif
                _for_each_word_of(begin, end, thread, f);
                thread->stack_scan.store(false, std::memory_order_release);
            }
        }

    public:
#if !defined(NDEBUG)
        // Debug: called by the diagnostics' stack walk with each thread
        // whose stack it is about to read (tests/core/engine: a thread
        // let go to exit inside the walk)
        SGCL_API static constinit void (*debug_stack_walk_hook)(const Thread::Data*) noexcept;
        // Debug: called by the collector between its test for a stepper
        // and the raise of sleep_flag, before it sleeps between cycles
        // (tests/core/engine: a stepper made in that window)
        SGCL_API static constinit void (*debug_sleep_hook)() noexcept;
        // Debug: called by the collector at the end of every round of the
        // marking (the trace, the pass over the states, the weak phase),
        // with the round's number in the cycle (1 the first) and whether
        // the round read the hazard pointers (tests/core/hazard_window.cpp:
        // a mutator's work placed between two rounds)
        SGCL_API static constinit void (*debug_mark_round_hook)(unsigned round, bool hazards) noexcept;
        // Debug: called by the weak phase for a cell whose target the
        // marking left unmarked: by the walk with step 0 before the block
        // and with 1 and then 2 after it (_block_weak_cell), by the
        // settling with 3 before the cell is decided and 4 after
        // (_settle_weak_cell) (DESIGN 1382; tests/core/weak_lock.cpp,
        // weak_two_phase.cpp: the collector held on a cell while a lock, a
        // raw read, a weak container or another lock meets the block)
        SGCL_API static constinit void (*debug_weak_cell_hook)(void* target, int step) noexcept;
        // Debug: called by the walk for the expiry queues (_publish_expired)
        // with a node's target and step 0 before the node is published (its
        // word still watching) and 1 after its word is the expired one, and
        // with a container and step 2 after the collector's exchange of its
        // head, 3 after the linking and 4 after the head is stored
        // (tests/containers/expiry_queue.cpp: a mutator's take, a lock or a
        // comparison placed between two steps)
        SGCL_API static constinit void (*debug_expiry_hook)(void* subject, int step) noexcept;
#endif
        // The test side (collector.h: stepper)
        void step_begin(bool full) noexcept {
            if (os::forked_child.load(std::memory_order_relaxed)) [[unlikely]] {
                os::fail_after_fork("a stepper made");   // it waits for the collector at the Start gate
            }
            {
                std::unique_lock<std::mutex> lock(_step_mutex);
                _step_full = full;
                _step_armed = false;
                _step_reached = -1;
                _step_allowed = 0;
                _stepping.store(true, std::memory_order_release);
            }
            _wake();   // out of the sleep between cycles, to the Start gate
            std::unique_lock<std::mutex> lock(_step_mutex);
            _step_cv.wait(lock, [this] { return _step_reached == 0; });
        }

        SGCL_INLINE_HOT void step_full(bool full) noexcept {
            std::unique_lock<std::mutex> lock(_step_mutex);
            _step_full = full;
        }

        // Read by the collector at the start of a pass: set it while it stands at a gate
        SGCL_INLINE_HOT void step_helpers(unsigned n) noexcept {
            _pool.force(n);
        }

        // Ends the stepping, once the collector has left the gate it stands
        // in: a stepper made right after this one would otherwise re-arm
        // the gates (step_begin: _step_allowed = 0) under a collector that
        // had not yet re-read the predicate of its wait, and both would
        // wait forever (measured: the second of two steppers in a row hung)
        void step_end() noexcept {
            {
                std::unique_lock<std::mutex> lock(_step_mutex);
                _stepping.store(false, std::memory_order_release);
                _step_cv.notify_all();
                _step_cv.wait(lock, [this] { return !_step_at_gate; });
            }
            _pool.force(0);
        }

        // One gate more: returns the gate the collector stands at then
        Gate step() noexcept {
            std::unique_lock<std::mutex> lock(_step_mutex);
            auto target = _step_allowed++;   // the gate the collector may now pass is `target`; it arrives at target + 1
            _step_cv.notify_all();
            _step_cv.wait(lock, [this, target] { return _step_reached == target + 1; });
            return Gate(_step_reached % int(Gate::Count));
        }

        SGCL_INLINE_HOT Gate step_gate() noexcept {
            std::unique_lock<std::mutex> lock(_step_mutex);
            return Gate(_step_reached % int(Gate::Count));
        }

    private:
        SGCL_API void _main_loop() noexcept;

        // config::young_cycles_max, full_cycle_growth_percent. A forced
        // collection is always full: the caller waits for a complete one.
        SGCL_API bool _choose_full_cycle(size_t live_size) const noexcept;

        void _force_collect() noexcept {
            // "At least one full cycle after this call": the current cycle may
            // be half done, so two must remain. Never lower the count, so a
            // request arriving during another request's sequence extends it
            // instead of restarting it.
            auto count = _forced_collect_count.load(std::memory_order_relaxed);
            while (count < 2 && !_forced_collect_count.compare_exchange_weak(count, 2, std::memory_order_release, std::memory_order_relaxed)) {
            }
        }

        SGCL_API void _terminate() noexcept;

        Thread::Data* _registered_threads = {nullptr};
        // The pages with reachable bits to trace (dealt by index to the
        // marking threads) and the pages left with
        // unmarked registered objects by the first pass (the later rounds,
        // the sweep, the fold): arrays, like _pages, split by arithmetic and
        // read in order. A page is on one at most once (its flag says).
        std::vector<Page*> _reachable_pages;
        std::vector<Page*> _unreachable_pages;
        std::vector<Page*> _unmarked_pages;   // the pass over all the pages: the ones that may hold unmarked registered slots
        std::vector<Page*> _mutated_pages;    // the registration of a young cycle: the pages with object_created or state_updated
        std::vector<Page*> _retire_pages;     // the retire after the sweep: the pages flagged retire
        std::vector<Page*> _pages;   // the registered pages
        std::vector<Thread::Data*> _thread_list;   // _register_pages: the registered threads, one task each
        std::vector<char> _thread_deleted;         // and which of them had ended
        size_t _last_new_pages = 0;                // the pages the last registration took: its helpers
        size_t _late_pages_scanned = 0;            // the pages the last late registration read the slots of: its helpers
        std::vector<Page*> _weak_pages;   // of them, the pages of weak cells (weak_cell.h)
        std::vector<Page*> _expiry_pages; // and of the nodes of the expiry queues (expiry_node.h)
        // The cells this cycle's walks blocked, for the settling (DESIGN
        // 1382, 1393): the collector's plain memory, used inside one cycle,
        // up to BlockedListCap cells; a cycle that blocks more settles by
        // a second walk over the pages of cells, and _blocked_count counts
        // every blocked cell, listed or not
        // 65 536 cells, 512 KB of the list, set by measurement (package
        // 1381's report): the probe's scenario, about 22 000 cells blocked
        // a cycle among a million live ones, settled in 0.11-0.17 ms a
        // cycle on the mean against 0.25-1.6 ms at 8192 cells and 0.7-1.5
        // ms by the walk alone, 2 to 5 of its 40-60 cycles past the cap;
        // no peak resident memory measurably above the smaller caps'. The
        // list is a word a blocked cell, no more than the cells' own 8 bytes
        static constexpr size_t BlockedListCap = 65536;
        std::vector<WeakCell*> _blocked_cells;
        size_t _blocked_count = 0;
        std::vector<Page*> _cell_block_pages;   // and of the blocks of cells (cell_block.h)
        std::atomic<int> _forced_collect_count = {0};
        std::atomic<int> _young_collect_count = {0};
        std::mutex _mutex;         // the reports and the pause of the diagnostics
        std::mutex _sleep_mutex;   // the sleep between cycles and its wake (waking_up)
        std::vector<void*> _live_objects;
        std::vector<TypeStatistics> _type_statistics;
        std::atomic<double> _stats_phase_ms[PhaseCount] = {};
        std::vector<Marker> _markers = std::vector<Marker>(1);
        std::vector<DirtyPage> _dirty_pages;   // the young cycle's, traced by the marking pass
        std::vector<Page::Flag> _dirty_marks;  // their marks before the pass, registered & marked per flag word
        MarkQueue _mark_queue;
        unsigned _mark_workers = 0;
#ifdef SGCL_MARK_STATS
#endif
        size_t _last_marked_full = 0;    // objects marked by the last full cycle
        size_t _last_marked_young = 0;   // by the last young one
        std::atomic<size_t> _parallel_mark_runs = {0};
        size_t _live_total = 0;
        std::atomic<size_t> _last_live_object_count = {0};
        std::atomic<size_t> _stats_cycles = {0};
        std::atomic<size_t> _stats_full_cycles = {0};
        std::atomic<double> _stats_last_cycle_ms = {0};
        std::atomic<unsigned> _stats_helper_threads = {0};
        std::atomic<unsigned> _stats_last_helpers_used = {0};
        std::atomic<bool> _stats_helpers_enabled = {false};
        std::atomic<unsigned> _stats_helpers_budget = {0};
        std::atomic<uint64_t> _stats_cpu_nanoseconds = {0};   // the collector's thread and its helpers, the cycles so far
        std::atomic<double> _stats_last_cycle_cpu_ms = {0};
        // the counts the model's costs grow with (DESIGN 1161), stored at
        // the end of a cycle with the counters above: the cells counted
        // after the sweep (_root_cells, _weak_cells), the threads and the
        // bytes the stack scan read (_scanned_stack_bytes), the chunks of
        // the trim
        std::atomic<size_t> _stats_root_cells = {0};
        std::atomic<size_t> _stats_weak_cells = {0};
        std::atomic<size_t> _stats_registered_threads = {0};
        std::atomic<size_t> _stats_stack_bytes = {0};
        std::atomic<size_t> _stats_kept_bytes = {0};
        std::atomic<size_t> _stats_returned_bytes = {0};
        std::atomic<size_t> _stats_expiry_watching = {0};
        std::atomic<size_t> _stats_expiry_published = {0};
        size_t _root_cells = 0;            // the last count of the cells in use (_count_root_cells)
        size_t _weak_cells = 0;            // (_count_weak_cells)
        size_t _expiry_watching = 0;       // the nodes of the expiry queues still watching after the last walk (_publish_expired)
        size_t _expiry_published = 0;      // the nodes the walks published since the start
        size_t _scanned_stack_bytes = 0;   // _mark_stack_roots: the bytes it read
        // the waits at the memory ceiling, added to by the allocations that
        // wait (collect_for_allocation), any thread: a line of their own,
        // apart from the counters one writer stores once a cycle
        struct alignas(config::cache_line_size) LimitWaits {
            std::atomic<size_t> count = {0};
            std::atomic<uint64_t> nanoseconds = {0};
        };
        LimitWaits _limit_waits;
        bool _full = true;
        uint32_t _epoch = 1;
        unsigned _young_cycles = 0;
        size_t _live_after_full = 0;
        std::atomic<bool> _live_objects_request = {false};
        std::atomic<bool> _terminated = {false};
        bool _share_live_objects = {false};
        SGCL_API static constinit std::atomic<bool> _created;
        SGCL_API static constinit std::atomic<bool> _terminating;
        std::condition_variable sleep_cv;
        std::atomic<bool> sleep_flag = {true};
        std::vector<uintptr_t> _hazard_pointers;
        std::vector<unsigned char> _touched_pages;
        std::vector<StackSegment> _stack_segments;
        std::vector<Thread::Data*> _scanned_threads;
        std::atomic<size_t> _parallel_stack_scans = {0};
        std::atomic<size_t> _stack_sp_hits = {0};
        std::atomic<size_t> _stack_sp_misses = {0};
        std::atomic<size_t> _stack_sp_outside = {0};
        std::atomic<size_t> _stack_sp_below_used = {0};
        WorkerPool _pool;
        SweepResult _swept;                   // the pages the last sweep emptied (_check_release)
        std::vector<Page*> _carried_pages;    // looked at again at every release (Page::carried)
        std::vector<Page*> _release_batch;    // the pages handed to the releaser
        std::vector<Page*> _retired_headers;  // the headers of the pages the releaser is giving back: deleted at the next release
        PageReleaser _releaser;
        uint64_t _releaser_cpu_counted = 0;   // the releaser's CPU counted in the statistics so far
        std::condition_variable _cv_data_ready;
        std::condition_variable _cv_data_processed;
        uint64_t _report_generation = 0;
        bool _dataProcessed = false;
        bool _paused = false;               // the collector waits for a guard (get_live_objects); under _mutex
        bool _live_objects_taken = false;   // the paused cycle's list was handed to a request; under _mutex
        bool _unserved_hold = false;        // the mutex is held by the guard of an unserved request: nothing is walked; under _mutex
        unsigned _requesters = 0;           // threads inside get_live_objects; under _mutex
        std::atomic<bool> _short_sleep = {false};
        static constexpr unsigned MaxQuiescenceRounds = 8;
        static constexpr unsigned MaxTerminationCycles = 32;
        unsigned _quiescence_rounds = 0;

        // Stepping (collector.h: stepper), cold: after everything the cycle touches
        std::atomic<bool> _stepping = {false};   // stepping (Gate): the test holds the cycle
        std::mutex _step_mutex;
        std::condition_variable _step_cv;
        bool _step_full = true;
        bool _step_armed = false;
        long _step_reached = -1;   // gates arrived at since the stepper began, Start of the first cycle being 0
        long _step_allowed = 0;    // gates the collector may pass
        bool _step_at_gate = false;   // the collector waits in a gate (step_end waits for it to leave)

    };
}
