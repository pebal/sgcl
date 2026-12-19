//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The engine's cases that end a process or hang it, each a child of
// tests_core (core/engine_exit.cpp), one case per argument. A case returns 0
// when the engine behaves; a hang is killed by the parent, a crash or
// std::terminate shows as a signal.
//   pause_then_allocate     a pause_guard held while its own thread takes pages
//   exit_while_allocating   terminate() while detached threads make garbage
//   pause_at_ceiling        a pause_guard held while its thread allocates past
//                           the memory ceiling
//   limit_waits             garbage made past a low memory ceiling: the
//                           allocations the heap refused waited for full
//                           collections, counted in the statistics
//   main_returns_while_allocating  main returns while detached threads make
//                           garbage
//   late_static_allocates   a global's destructor, run after the collector's
//                           static, makes objects and pages
//   queries_vs_terminate    get_live_objects/get_referrers racing terminate()
//   unserved_queries_after_a_pause  queries made once terminating, right
//                           after a served guard is let go
//   stack_walk_vs_exit      a diagnostic's stack walk while the walked thread
//                           exits (Debug: the walk's hook, collector.h)
//   first_use_race          the heap made on one thread while others, which
//                           never used the library, test addresses against
//                           its range
//   stepper_lost_wake       a stepper made between the collector's test for
//                           one and its sleep (Debug: the sleep's hook)
//   statistics_first        the statistics read at the library's first use,
//                           before any cycle
//   weak_page_after_registration  a thread's first weak_ptr, on a page of
//                           cells published after a cycle's registration,
//                           counted in weak_cells from the next cycle
//   fork_while_releasing    forks while the releaser gives pages back
//   terminate_while_releasing  terminate() while the releaser gives pages
//                           back (pages and ranges of large objects)
//   drop_mask               a thread writes a global and drops its pointer
//                           to an int, another waits for a collection and
//                           reads the global: the thread sanitizer must
//                           report the race
//   drop_buffer_mask        the same with a buffer of ints (vector<int>)
//   drop_key_collision      a drop of an object whose atomic<char> sits at
//                           offset 1, another thread loads that atomic with
//                           acquire: the drop's key must not be the atomic
//   cas_fail_drop           a failed compare-exchange expecting an object
//                           that later dies: the failure dropped nothing
//   large_array_mark_stack  the mark stacks a 2 M-element array of pointers
//                           grows: bounded by its chunks (collector.h:
//                           MarkChunk), measured in a process whose stacks
//                           no earlier cycle has grown
//   weak_late_cell          the process's first weak cell, on a page published
//                           after the cycle's registration, to an object
//                           made before the flip and dropped before the
//                           stack scan: the object survives that cycle,
//                           the next clears the cell (DESIGN 1163, 1174)
//   weak_late_watch         the same through expiry_queue::watch, its node on
//                           a page published after the registration: the
//                           object survives that cycle, the next publishes
//                           it, handed out once, expired (DESIGN 1410)
//   weak_marks_after_terminate  terminate() after a cycle that decided many
//                           weak cells: no cell's word is left marked, no
//                           cell of a live object cleared (DESIGN 1277)
//   fork_live_objects, fork_live_object_count, fork_collect_young,
//   fork_collect_young_nowait, fork_stepper
//                           the calls that wait for the collector, in the
//                           child of a fork
#include <sgcl/sgcl.h>
#include <tests/common/eventually.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
#include <sanitizer/allocator_interface.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__)
#include <malloc.h>
#endif

using namespace sgcl;

namespace {
    struct Page4K {
        char bytes[4096 - 64];
    };

    // Allocates `mb` megabytes of 4 KB objects, keeping only the last one:
    // past a quarter of the live heap the allocators wake the collector
    // (page_allocator.h)
    template<class T>
    SGCL_NOINLINE void allocate_mb(size_t mb) {
        tracked_ptr<T> keep;
        for (size_t i = 0; i < mb * 256; ++i) {
            keep = make_tracked<T>();
        }
    }

    // A held pause and pages taken on the same thread: the waking of the
    // collector locked the mutex the guard holds (self-deadlock)
    int pause_then_allocate() {
        tracked_ptr<int> kept = make_tracked<int>(1);
        auto [guard, objects] = collector::get_live_objects();
        std::fprintf(stderr, "paused, %zu objects; allocating 64 MB\n", objects.size());
        allocate_mb<Page4K>(64);
        std::fprintf(stderr, "allocated under the pause\n");
        return *kept == 1 ? 0 : 1;
    }

    // terminate() (and the main thread's exit, the same _terminate) runs
    // the collector's last cycles until five of them remove nothing; a
    // thread still making garbage kept every cycle removing something, and
    // the call never returned. The process then ends at once: the detached
    // thread keeps allocating, and the static destructors of an ordinary
    // exit would destroy the library's mutexes under it.
    int exit_while_allocating() {
        tracked_ptr<int> first = make_tracked<int>(0);   // the library set up on this thread first (the heap's first use from several threads at once races: a report of its own)
        for (int t = 0; t < 4; ++t) {
            std::thread([] {
                tracked_ptr<int> keep;
                for (;;) {
                    keep = make_tracked<int>(1);
                }
            }).detach();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        collector::terminate();
        std::fprintf(stderr, "terminated\n");
        std::fflush(stderr);
        std::_Exit(0);
    }

    // A pause held while its own thread allocates past the memory ceiling:
    // the allocation's collection (collect_for_allocation) asked for a
    // cycle under the mutex the guard holds, and the thread waited for
    // itself. No cycle can run while the thread holds the pause, so the
    // program ends as at any refused allocation, with its line
    int pause_at_ceiling() {
        collector::force_collect(true);
        collector::set_memory_limit(collector::get_committed_memory() + (size_t(8) << 20));
        auto [guard, objects] = collector::get_live_objects();
        std::fprintf(stderr, "paused; allocating past the ceiling\n");
        allocate_mb<Page4K>(64);
        std::fprintf(stderr, "allocated past the ceiling\n");
        return 1;
    }

    // collector::statistics, limit_waits and limit_wait_ms (DESIGN 1161):
    // the ceiling 8 MB above what is committed, then 512 MB of 4 KB garbage
    // made faster than the collector's 100 ms cycles of pressure free it:
    // an allocation the heap refuses forces a full collection and waits
    // for it (collect_for_allocation), and each such wait is counted with
    // its time. In a process of its own: the low ceiling would reach every
    // other test of the program. A pause_guard holder's refusal waits for
    // nothing and counts nothing (pause_at_ceiling ends the program there)
    int limit_waits() {
        collector::force_collect(true);
        auto before = collector::get_statistics();
        collector::set_memory_limit(collector::get_committed_memory() + (size_t(8) << 20));
        allocate_mb<Page4K>(512);
        collector::set_memory_limit(0);
        auto after = collector::get_statistics();
        std::fprintf(stderr, "limit waits: %zu before, %zu after, %.3f ms\n", before.limit_waits, after.limit_waits, after.limit_wait_ms);
        if (before.limit_waits != 0 || before.limit_wait_ms != 0 || after.limit_waits == 0 || !(after.limit_wait_ms > 0)) {
            return 1;
        }
        std::fprintf(stderr, "allocations waited at the ceiling, counted\n");
        return 0;
    }

    // main returns while detached threads make garbage: the main thread's
    // exit stops the collector (32 cycles at most), then the static
    // destructors run with the threads still allocating
    int main_returns_while_allocating() {
        tracked_ptr<int> first = make_tracked<int>(0);   // the library set up on this thread first (the heap's first use from several threads at once races: a report of its own)
        for (int t = 0; t < 4; ++t) {
            std::thread([] {
                tracked_ptr<int> keep;
                for (;;) {
                    keep = make_tracked<int>(1);
                }
            }).detach();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::fprintf(stderr, "main returns\n");
        return 0;
    }

    struct LateFirst {
        int value = 0;
    };

    struct LateNode {
        int id = 0;
        ~LateNode() {
            // a type this thread has not allocated yet: its allocator and
            // metadata are made now, after the collector's static
            tracked_ptr<LateFirst> first = make_tracked<LateFirst>();
            first->value = id;
            allocate_mb<Page4K>(32);
            std::fprintf(stderr, "~LateNode %d: allocated\n", first->value);
        }
    };

    // Constant-initialized: its destructor is registered before the
    // collector's static exists, so it runs after the collector's
    // destructor ([basic.start.term])
    unique_ptr<LateNode> late_registry;

    int late_static_allocates() {
        if (detail::Collector::created()) {
            std::fprintf(stderr, "the collector was made before main: the case does not reach its order\n");
            return 3;
        }
        late_registry = make_tracked<LateNode>();
        late_registry->id = 7;
        std::fprintf(stderr, "main returns\n");
        return 0;
    }

    // A query waiting for its cycle when terminate() wakes it moved the
    // list of live objects the collector was filling, and the walks of the
    // diagnostics read the collector's pages while it ran on. A query that
    // no cycle served (the collector terminating) has nothing to report:
    // a walk then read what the collector was changing, and it found the
    // stack word of `target` (the thread sanitizer reports the race).
    int queries_vs_terminate() {
        static std::atomic<bool> stop = false;
        static std::atomic<int> queries = 0;
        static std::atomic<int> after = 0;   // queries made once terminating
        static std::atomic<int> walked_after = 0;   // of them, the ones that walked and found the word
        tracked_ptr<int> first = make_tracked<int>(0);   // the library set up on this thread first, as above
        std::thread asking([] {
            tracked_ptr<int> target = make_tracked<int>(5);
            while (!stop.load()) {
                {
                    auto [guard, objects] = collector::get_live_objects();
                    (void)objects.size();
                }
                const bool terminating = detail::Collector::terminated();
                {
                    auto [guard, found] = collector::get_referrers(target.get());
                    if (terminating) {
                        after.fetch_add(1);
                        if (!found.empty()) {
                            walked_after.fetch_add(1);
                        }
                    }
                }
                queries.fetch_add(1);
            }
        });
        std::thread garbage([] {
            tracked_ptr<int> keep;
            while (!stop.load(std::memory_order_relaxed)) {
                keep = make_tracked<int>(2);
            }
        });
        while (queries.load() < 2) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        // on a thread of its own: terminate() returns once the cycles end,
        // and they end only after the garbage stops (exit_while_allocating)
        std::thread terminating([] { collector::terminate(); });
        auto end = std::chrono::steady_clock::now() + test_wait::hang_net() / 3;   // a net (5 s before; a third of the parent's limit for the run): the queries once terminating, waited for
        while (after.load() < 3 && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop = true;
        asking.join();
        garbage.join();
        terminating.join();
        std::fprintf(stderr, "%d queries, %d once terminating, %d of them walked the heap\n", queries.load(), after.load(), walked_after.load());
        return after.load() > 0 && walked_after.load() == 0 ? 0 : 1;
    }

    // A query made once terminating, which no cycle serves, that took the
    // mutex while a pause stood ran the walks of the diagnostics, and they
    // reported (DESIGN 606): the pause of a served guard already let go
    // (only the collector, once back on the mutex, cleared _paused), or a
    // pause not taken yet by the request that waited for it. Here
    // a served guard is held while terminate() and eight query threads wait
    // for the mutex it holds; let go, the query threads, woken with the
    // collector by terminate(), take the mutex in turn. None of their
    // queries made once terminating may report: an unserved query walks
    // nothing.
    int unserved_queries_after_a_pause() {
        static std::atomic<bool> go = false;
        static std::atomic<bool> stop = false;
        static std::atomic<int> unserved = 0;   // queries made once terminating
        static std::atomic<int> walked = 0;     // of them, the ones that walked and found the word
        static const int enough = 400;
        tracked_ptr<int> target = make_tracked<int>(5);   // its word on this thread's stack, found by the walks
        static const void* target_address = nullptr;
        target_address = target.get();
        std::vector<std::thread> asking;
        std::thread terminating;
        {
            auto [guard, objects] = collector::get_live_objects();
            if (objects.empty()) {
                std::fprintf(stderr, "the first query was not served\n");
                return 1;
            }
            for (int i = 0; i < 8; ++i) {
                asking.emplace_back([] {
                    while (!go.load()) {
                    }
                    while (!stop.load()) {
                        const bool once_terminating = detail::Collector::terminated();
                        auto [guard, found] = collector::get_referrers(target_address);
                        if (once_terminating) {
                            walked.fetch_add(!found.empty());
                            if (unserved.fetch_add(1) + 1 >= enough) {
                                stop = true;
                            }
                        }
                    }
                });
            }
            terminating = std::thread([] { collector::terminate(); });
            go = true;
            // the threads to the mutex this guard holds: no measure, a
            // query that comes later walks nothing either
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        auto end = std::chrono::steady_clock::now() + test_wait::hang_net() / 3;   // a net, never a measure
        while (!stop.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop = true;
        for (auto& t : asking) {
            t.join();
        }
        terminating.join();
        std::fprintf(stderr, "%d unserved queries, %d of them walked\n", unserved.load(), walked.load());
        return unserved.load() >= enough && walked.load() == 0 ? 0 : 1;
    }

#if !defined(NDEBUG)
    std::atomic<int> walk_phase = 0;          // 1: the thread waits to exit, 2: let it exit
    std::atomic<bool> walk_thread_gone = false;
    std::atomic<bool> gone_in_walk = false;   // the walked thread ended while its stack was being walked
    std::thread::id walk_target;

    struct WalkMarker {
        ~WalkMarker() {
            walk_thread_gone = true;   // constructed before the thread's Thread: destroyed after it
        }
    };

    // Called by the diagnostic's walk with the thread whose stack it is
    // about to read: the target thread is let go and given the time to end
    // (its stack is unmapped with it); a walk that kept the thread from
    // exiting (the handshake of _mark_stack_roots) waits out the timeout
    void walk_hook(const detail::Thread::Data* thread) noexcept {
        if (detail::thread_of_word(thread->thread) != walk_target) {
            return;
        }
        walk_phase = 2;
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        while (!walk_thread_gone.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        gone_in_walk = walk_thread_gone.load();
        std::fprintf(stderr, "hook: the walked thread %s\n", gone_in_walk.load() ? "has ended" : "waits");
    }
#endif

    int stack_walk_vs_exit() {
#if defined(NDEBUG)
        std::fprintf(stderr, "skipped: needs the Debug hook\n");
        return 0;
#else
        tracked_ptr<int> target = make_tracked<int>(3);
        std::thread t([] {
            thread_local WalkMarker marker;   // before the registration below
            (void)&marker;
            tracked_ptr<int> mine = make_tracked<int>(4);   // registers the thread
            walk_target = std::this_thread::get_id();
            walk_phase = 1;
            while (walk_phase.load() != 2) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        t.detach();
        while (walk_phase.load() != 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        collector::force_collect(true);   // the thread among the registered ones
        detail::Collector::debug_stack_walk_hook = walk_hook;
        auto [guard, found] = collector::get_referrers(target.get());
        detail::Collector::debug_stack_walk_hook = nullptr;
        std::fprintf(stderr, "walked, %zu referrers\n", found.size());
        // the stack of a thread that ended was read (or skipped as unmapped
        // by luck): the walk must keep the thread until it is done
        return gone_in_walk.load() ? 1 : 0;
#endif
    }

    // The library's first use on several threads at once, none of them
    // the main thread, which never used it: one allocates, and the heap is
    // made then, on its thread; the others never went through
    // Heap::instance() and test stack addresses against the heap's range
    // meanwhile, through managed_object_at (Release too) and the constructor of
    // a tracked_ptr (its Debug assert). The range must read as the whole
    // or as nothing (heap.h: HeapGlobals): as plain fields the thread
    // sanitizer reported Heap() against Heap::contains, and a thread could
    // read the size before the base (ARM). No synchronization between the
    // readers and the allocating thread: the flags they share are relaxed,
    // the start is the main thread's.
    // Whether p lies in a managed object: the heap's range tested first,
    // then the page (the probe slog::handler's lvalue binding made through
    // io's owner_of until DESIGN 783; the engine's own calls, Release too)
    bool managed_object_at(const void* p) noexcept {
        return detail::Heap::page_of_checked_acquire(p) && detail::Page::is_object(p) && !detail::Page::is_unique(p);
    }

    int first_use_race() {
        if (detail::Collector::created() || detail::Heap::size() != 0) {
            std::fprintf(stderr, "the library was used before main: the case does not reach its first use\n");
            return 3;
        }
        constexpr int Readers = 6;
        static std::atomic<int> ready = 0;
        static std::atomic<bool> go = false;
        static std::atomic<bool> made = false;
        static std::atomic<long> reads = 0;
        static std::atomic<long> wrong = 0;   // a stack address taken for a managed object
        std::vector<std::thread> threads;
        for (int t = 0; t < Readers; ++t) {
            threads.emplace_back([] {
                ready.fetch_add(1);
                while (!go.load()) {
                }
                long n = 0;
                long bad = 0;
                auto cap = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                auto until = cap;
                while (std::chrono::steady_clock::now() < until) {
                    int local = (int)n;
                    if (managed_object_at(&local)) {
                        ++bad;
                    }
                    tracked_ptr<int> p;   // the Debug assert: in the heap or on this stack
                    (void)p;
                    ++n;
                    if (until == cap && made.load(std::memory_order_relaxed)) {
                        until = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);   // a while past the heap's making
                    }
                }
                reads.fetch_add(n);
                wrong.fetch_add(bad);
            });
        }
        threads.emplace_back([] {
            while (!go.load()) {
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));   // the readers in their loops
            tracked_ptr<int> keep;
            for (int i = 0; i < 1000; ++i) {
                keep = make_tracked<int>(i);
            }
            made.store(true, std::memory_order_relaxed);
        });
        while (ready.load() < Readers) {
            std::this_thread::yield();
        }
        go = true;
        for (auto& t : threads) {
            t.join();
        }
        std::fprintf(stderr, "first use: %ld reads, %ld wrong\n", reads.load(), wrong.load());
        return made.load() && wrong.load() == 0 ? 0 : 1;
    }

#if !defined(NDEBUG)
    std::atomic<bool> sleep_armed = false;
    std::atomic<bool> in_sleep_window = false;
    std::atomic<bool> stepper_called = false;

    // Called by the collector between its test for a stepper and the
    // raise of sleep_flag (collector.h: debug_sleep_hook). Armed, once:
    // waits there until the test's thread makes its stepper, then gives
    // step_begin the time to raise _stepping and wake the collector, both
    // right after the call; the wake comes before the raise of the flag.
    void sleep_hook() noexcept {
        if (!sleep_armed.exchange(false)) {
            return;
        }
        in_sleep_window = true;
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!stepper_called.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
#endif

    // A stepper made in the window between the collector's test for one
    // and its sleep: the wait of the sleep did not test for a stepper, and
    // the collector slept the long sleep (30 s) while step_begin waited
    // for it at the Start gate. The hook is set before the collector
    // exists, so it opens the window at the sleep after the first cycle,
    // with no forced cycle pending (a pending one ends the wait anyway).
    // Then a second stepper, made while the collector sleeps: the plain
    // wake.
    int stepper_lost_wake() {
#if defined(NDEBUG)
        std::fprintf(stderr, "skipped: needs the Debug hook\n");
        return 0;
#else
        if (detail::Collector::created()) {
            std::fprintf(stderr, "the collector was made before main: the case does not reach its first sleep\n");
            return 3;
        }
        detail::Collector::debug_sleep_hook = sleep_hook;
        sleep_armed = true;
        tracked_ptr<int> first = make_tracked<int>(0);   // the collector made: its first cycle, then the sleep
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!in_sleep_window.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!in_sleep_window.load()) {
            std::fprintf(stderr, "the collector never came to its sleep\n");
            return 4;
        }
        auto t0 = std::chrono::steady_clock::now();
        stepper_called = true;
        long long in_window_ms = 0;
        {
            collector::stepper s;   // step_begin: returns once the collector stands at the Start gate
            in_window_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        }
        // the hook stays: disarmed, it returns at once (a store of null
        // here raced with the collector's read of it at its next sleep)
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // the collector asleep again
        t0 = std::chrono::steady_clock::now();
        long long asleep_ms = 0;
        {
            collector::stepper s;
            asleep_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        }
        std::fprintf(stderr, "at the start gate after %lld ms (made in the window), %lld ms (made in the sleep)\n", in_window_ms, asleep_ms);
        // well under the short sleep (3 s) as well as the long one
        return *first == 0 && in_window_ms < 2000 && asleep_ms < 2000 ? 0 : 1;
#endif
    }

    // The statistics read first, the library not used before. The stepper
    // makes the collector and holds it at the Start gate, so that nothing
    // is stored while they are read: at the first cycle's start when the
    // stepper came before it (every counter 0, the budget 0, the ceiling
    // given from the start), else at the second's, the first cycle having
    // run to its end unstepped (the CPU and the budget as a cycle leaves
    // them)
    int statistics_first() {
        if (detail::Collector::created()) {
            std::fprintf(stderr, "the collector was made before main: the case does not reach its first use\n");
            return 3;
        }
        collector::stepper stepper;
        auto s = collector::get_statistics();
        bool sane = s.helpers_max == detail::HelperBudget::default_ceiling() && s.helpers_max >= 1
            && s.cpu_seconds >= 0 && s.last_cycle_cpu_ms >= 0 && s.helpers_budget <= s.helpers_max
            && s.last_cycle_cpu_ms <= s.cpu_seconds * 1000 + 1e-6;
        if (s.cycles == 0) {
            sane = sane && s.cpu_seconds == 0 && s.last_cycle_cpu_ms == 0 && s.last_cycle_ms == 0
                && (s.helpers_budget == 0 || config::helpers_growth_threshold == 0) && s.last_helpers_used == 0
                && s.root_cells == 0 && s.weak_cells == 0 && s.registered_threads == 0 && s.stack_bytes == 0
                && s.kept_bytes == 0 && s.returned_bytes == 0 && s.limit_waits == 0 && s.limit_wait_ms == 0;
        }
        std::fprintf(stderr, "statistics first: %zu cycles, cpu %.6f s, last %.6f ms, budget %u of %u: %s\n", s.cycles, s.cpu_seconds,
                     s.last_cycle_cpu_ms, s.helpers_budget, s.helpers_max, sane ? "sane" : "wrong");
        return sane ? 0 : 1;
    }

    struct WeakTarget {
        int value = 0;
    };

    // collector::statistics, weak_cells (DESIGN 1161, 1163): a page of cells
    // a thread publishes after a cycle's registration is not on the
    // collector's list of pages of cells until the next registration, so a
    // cell on it is counted from the next cycle. In a process of its own:
    // no weak_ptr was made before, so the type's buffer holds no page an
    // earlier thread left, and the new thread's first weak_ptr takes a page
    // fresh from the heap. On the stepper's gates: the thread makes it after
    // `registered`; the cycle that ends then does not count it, the next does
    int weak_page_after_registration() {
        tracked_ptr<WeakTarget> target = make_tracked<WeakTarget>();
        collector::stepper s;
        s.finish_cycle();
        size_t base = collector::get_statistics().weak_cells;
        bool at_gate = s.advance_to(collector::stepper::phase::registered) == collector::stepper::phase::registered;
        std::atomic<int> state = 0;
        std::thread holder([&] {
            weak_ptr<WeakTarget> w(target);
            state = 1;
            while (state.load() != 2) {
                std::this_thread::yield();
            }
        });
        while (state.load() != 1) {
            std::this_thread::yield();
        }
        s.finish_cycle();
        size_t first = collector::get_statistics().weak_cells;
        s.finish_cycle();
        size_t second = collector::get_statistics().weak_cells;
        state = 2;
        holder.join();
        bool ok = at_gate && first == base && second == base + 1;
        std::fprintf(stderr, "weak cells: %zu before, %zu by the cycle it was made in, %zu by the next: %s\n", base, first, second,
                     ok ? "counted from the next cycle" : "wrong");
        return ok ? 0 : 1;
    }

    struct ReleasedSmall {
        long a[100];
    };

    // Threads making garbage of pool pages and of large buffers, so that
    // every cycle hands the releaser a batch (collector.h: PageReleaser)
    void start_garbage_makers(std::atomic<bool>& stop) {
        for (int t = 0; t < 4; ++t) {
            std::thread([&stop, t] {
                tracked_ptr<ReleasedSmall> small;
                while (!stop.load(std::memory_order_relaxed)) {
                    for (int i = 0; i < 1000; ++i) {
                        small = make_tracked<ReleasedSmall>();
                    }
                    if (t % 2) {
                        vector<char> large(200000);   // a buffer of pages of its own: a range of the heap
                        large[0] = 1;
                    }
                }
            }).detach();
        }
    }

    // terminate() while every cycle hands the releaser a batch: the last
    // cycles wait for it, it is stopped and joined, terminate() returns
    int terminate_while_releasing() {
        tracked_ptr<int> first = make_tracked<int>(0);   // the library set up on this thread first
        static std::atomic<bool> stop = false;
        start_garbage_makers(stop);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        collector::terminate();
        std::fprintf(stderr, "terminated while releasing\n");
        std::fflush(stderr);
        std::_Exit(*first == 0 ? 0 : 1);
    }

    // The process's malloc heap in use now, every thread (as
    // tests/common/memory_meter.cpp: process_heap_in_use); 0 where there
    // is no such figure
    size_t heap_in_use() noexcept {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
        return __sanitizer_get_current_allocated_bytes();
#elif defined(__APPLE__)
        malloc_statistics_t st{};
        malloc_zone_statistics(nullptr, &st);
        return st.size_in_use;
#elif defined(__linux__) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
        struct mallinfo2 mi = mallinfo2();
        return mi.uordblks + mi.hblkhd;
#else
        return 0;
#endif
    }

    // An object with a pointer word of its own (null): not childless
    // (collector.h: _childless), so it goes on the mark stack when found
    struct Held {
        tracked_ptr<Held> next;
        long id = 0;
    };

    // The mark stacks a large array grows (collector.h: MarkChunk): a
    // 2 M-element array of pointers, 16 MB, 123 chunks, each element the
    // only path to an object that goes on the stack. Built under a stepper,
    // so that no cycle sees it before the heap is read; then three cycles.
    // The marking keeps its stacks' capacity (std::vector), so what the
    // malloc heap grew by is their peak plus the collector's tables for
    // the new pages. A marker holds at most one chunk's children (16 384
    // items of 16 bytes, its page and its pointer) and the chunks' items:
    // with the vector's doubling, at most twice that, 528 KB; the pile the
    // helpers share is a marker's stack again; the tables, a few vectors of
    // a word per page of the ~770 new pages, under 1 MB. The old marking
    // pushed every element's object at once: 2 M items, 32 MB on one stack.
    int large_array_mark_stack() {
        constexpr size_t N = 2'000'000;
        constexpr size_t Chunk = 128 * 1024;
        constexpr size_t Item = 16;
        constexpr size_t Chunks = (N * sizeof(void*) + Chunk - 1) / Chunk;
        constexpr size_t PerMarker = 2 * Item * (Chunk / sizeof(void*) + Chunks);
        constexpr size_t Tables = size_t(1) << 20;
        collector::stepper s;
        for (int c = 0; c < 2; ++c) {
            s.finish_cycle();   // the collector's own first-use allocations
        }
        dynamic_array<tracked_ptr<Held>> a(N);
        for (size_t i = 0; i < N; ++i) {
            a[i] = make_tracked<Held>();
            a[i]->id = long(i);
        }
        const size_t before = heap_in_use();
        unsigned helpers = 0;
        for (int c = 0; c < 3; ++c) {
            s.finish_cycle();
            helpers = std::max(helpers, collector::get_statistics().last_helpers_used);
        }
        const size_t after = heap_in_use();
        long lost = 0;
        for (size_t i = 0; i < N; ++i) {
            lost += a[i]->id != long(i);
        }
        if (!before) {
            std::fprintf(stderr, "mark stacks of a large array: not measured here (no figure of the malloc heap)\n");
            return lost ? 1 : 0;
        }
        const size_t grew = after > before ? after - before : 0;
        const size_t bound = (helpers + 2) * PerMarker + Tables;   // the markers, the pile, the tables
        std::fprintf(stderr, "mark stacks of a large array: the heap grew %zu bytes, bound %zu (%u helpers, %zu chunks)\n", grew, bound, helpers, Chunks);
        return grew <= bound && !lost ? 0 : 1;
    }

#if !defined(_WIN32)
    // Forks while the releaser gives pages back (it may hold the heap's
    // or the buffers' lock at the fork): the child reads the managed heap
    // and exits, which takes no lock; each child ends within 5 s
    int fork_while_releasing() {
        tracked_ptr<int> kept = make_tracked<int>(42);
        collector::force_collect(true);   // the atfork handler registered
        static std::atomic<bool> stop = false;
        start_garbage_makers(stop);
        int failed = 0;
        for (int i = 0; i < 30; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            std::fflush(stderr);
            const pid_t pid = ::fork();
            if (pid < 0) {
                return 5;
            }
            if (pid == 0) {
                ::_exit(*kept == 42 ? 0 : 1);
            }
            int status = 0;
            auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            pid_t done = 0;
            while (((done = ::waitpid(pid, &status, WNOHANG)) == 0 || (done < 0 && errno == EINTR)) && std::chrono::steady_clock::now() < end) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (done <= 0) {
                ::kill(pid, SIGKILL);
                ::waitpid(pid, &status, 0);
                ++failed;
            } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                ++failed;
            }
        }
        stop = true;
        std::fprintf(stderr, "forked 30 times while releasing, %d failed\n", failed);
        return failed ? 1 : 0;
    }

    // `call` in the child of a fork, where the collector does not run (no
    // thread but the one that forked, the mutexes copies): it must end the
    // child with the line of fail_after_fork and std::terminate (SIGABRT)
    // rather than wait for the collector; a child still there after 10 s
    // is killed and the case fails, as does one whose call returned. (The
    // system's crash reporter may hold an aborted child a while.)
    template<class F>
    int in_forked_child(const char* what, F call) {
        tracked_ptr<int> first = make_tracked<int>(0);
        collector::force_collect(true);   // the collector's thread exists: the atfork handler is registered
        std::fflush(stderr);
        const pid_t pid = ::fork();
        if (pid < 0) {
            std::fprintf(stderr, "fork failed\n");
            return 5;
        }
        if (pid == 0) {
            call();
            std::fprintf(stderr, "%s: returned in the child\n", what);
            std::fflush(stderr);
            ::_exit(0);
        }
        int status = 0;
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        pid_t done = 0;
        while (((done = ::waitpid(pid, &status, WNOHANG)) == 0 || (done < 0 && errno == EINTR)) && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (done < 0 && errno == EINTR) {
            done = 0;
        }
        if (done == 0) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
            std::fprintf(stderr, "%s: the child hung, killed after 10 s\n", what);
            return 1;
        }
        if (done == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) {
            std::fprintf(stderr, "%s: the child ended with SIGABRT\n", what);
            return *first == 0 ? 0 : 1;
        }
        std::fprintf(stderr, "%s: the child ended otherwise (status 0x%x)\n", what, status);
        return 1;
    }

    int fork_live_objects() {
        return in_forked_child("get_live_objects", [] {
            auto [guard, objects] = collector::get_live_objects();
            (void)objects;
        });
    }

    // the same entry through the count, which drops the guard at once
    int fork_live_object_count() {
        return in_forked_child("get_live_object_count", [] {
            (void)collector::get_live_object_count();
        });
    }

    int fork_collect_young() {
        return in_forked_child("collect_young", [] {
            detail::collector_instance().collect_young(true);
        });
    }

    // without the wait: the old engine returned, its request never served
    int fork_collect_young_nowait() {
        return in_forked_child("collect_young(false)", [] {
            detail::collector_instance().collect_young(false);
        });
    }

    int fork_stepper() {
        return in_forked_child("stepper", [] {
            collector::stepper s;
        });
    }
#endif
}

namespace {
    // detail/types.h, SGCL_TSAN_DROP: what the thread sanitizer is told of a
    // drop orders the destructors of the cycle that sweeps the object, and
    // a drop of plain data orders nothing. A writes the global and drops its
    // only pointer to an int, then tells B through a relaxed flag, which
    // orders nothing; B waits for a cycle and reads the global. No
    // happens-before joins A's write to B's read, a race the sanitizer must
    // report: a first form of the annotation (2026-10-12), which released
    // A's history on A's own word at every drop and acquired every thread's
    // word on the collector's thread, handed it to B through the wait of
    // force_collect, and the report went (the reviewer's probe, 3 of 3).
    int drop_mask_value = 0;

    int drop_mask() {
        std::atomic<int> flag = {0};
        std::atomic<int> done = {0};
        std::thread a([&] {
            tracked_ptr<int> p = make_tracked<int>(5);
            drop_mask_value = 1;
            p = nullptr;
            flag.store(1, std::memory_order_relaxed);
            while (!done.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
        });
        std::thread b([&] {
            while (!flag.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
            collector::force_collect(true);
            std::fprintf(stderr, "read %d\n", drop_mask_value);
            done.store(1, std::memory_order_relaxed);
        });
        a.join();
        b.join();
        return 0;
    }
}

namespace {
    // The same with a buffer of plain data (vector<int>): no destructor runs
    // on a buffer and an int leads to nothing, so its drop orders nothing
    // either (collector.h: _tsan_acquire_dropped reads the buffer's element
    // metadata; it acquired every buffer before 2026-10-14)
    int drop_buffer_mask_value = 0;

    SGCL_NOINLINE void drop_buffer_mask_writer() {
        vector<int> v(64, 7);
        drop_buffer_mask_value = 1;
        v = vector<int>();
    }

    int drop_buffer_mask() {
        std::atomic<int> flag = {0};
        std::atomic<int> done = {0};
        std::thread a([&] {
            drop_buffer_mask_writer();
            collector::clear_stack();
            flag.store(1, std::memory_order_relaxed);
            while (!done.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
        });
        std::thread b([&] {
            while (!flag.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
            collector::force_collect(true);
            collector::force_collect(true);
            std::fprintf(stderr, "read %d\n", drop_buffer_mask_value);
            done.store(1, std::memory_order_relaxed);
        });
        a.join();
        b.join();
        return 0;
    }

    // A drop releases on its object's key (detail/types.h: tsan::key). The
    // key was the object's byte 1, where an atomic<char> may live: B's
    // acquire load of that atomic then took A's drop, and the race on the
    // global went unreported. The key lies outside the object's memory.
    struct KeyCollision {
        char first = 0;
        std::atomic<char> flag = {0};   // offset 1
    };
    int drop_key_value = 0;

    int drop_key_collision() {
        tracked_ptr<KeyCollision> shared = make_tracked<KeyCollision>();
        static_assert(offsetof(KeyCollision, flag) == 1);
        std::atomic<int> flag = {0};
        std::atomic<int> done = {0};
        std::thread a([&] {
            tracked_ptr<KeyCollision> p = shared;
            drop_key_value = 1;
            p = nullptr;
            flag.store(1, std::memory_order_relaxed);
            while (!done.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
        });
        std::thread b([&] {
            while (!flag.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
            (void)shared->flag.load(std::memory_order_acquire);
            std::fprintf(stderr, "read %d\n", drop_key_value);
            done.store(1, std::memory_order_relaxed);
        });
        a.join();
        b.join();
        return 0;
    }

    // A compare-exchange drops its expected value only when it succeeds
    // (detail/pointer.h). A's exchange on the word fails (the word holds
    // another object; the expected value a raw pointer, as exchange's loop
    // in atomic_word.h keeps it), B drops the expected object's last
    // pointer and waits until a cycle destroys it: the failure released A's
    // history on the object's key, the collector acquired it before the
    // destructor and handed it to B through the wait, and the race on the
    // global went unreported. Released on success only.
    struct CasDropped {
        int field = 0;
        ~CasDropped() {
            destroyed.store(true, std::memory_order_release);
        }
        static inline std::atomic<bool> destroyed = false;
    };
    int cas_fail_value = 0;

    struct CasHolder {
        tracked_ptr<CasDropped> p;   // the expected object's only pointer, dropped by B
        tracked_ptr<CasDropped> q;   // the word A's exchange fails on
    };
    static_assert(sizeof(tracked_ptr<CasDropped>) == sizeof(detail::Pointer));

    SGCL_NOINLINE void cas_fail_writer(const tracked_ptr<CasHolder>& holder) {
        void* expected = holder->p.get();
        cas_fail_value = 1;
        auto& word = reinterpret_cast<detail::Pointer&>(holder->q);
        if (word.compare_exchange_strong(expected, nullptr, std::memory_order_seq_cst)) {
            std::fprintf(stderr, "the exchange succeeded\n");
        }
    }

    SGCL_NOINLINE void cas_fail_fill(const tracked_ptr<CasHolder>& holder) {
        holder->p = make_tracked<CasDropped>();
        holder->q = make_tracked<CasDropped>();
    }

    int cas_fail_drop() {
        tracked_ptr<CasHolder> holder = make_tracked<CasHolder>();
        cas_fail_fill(holder);
        collector::clear_stack();
        std::atomic<int> flag = {0};
        std::atomic<int> done = {0};
        std::thread a([&] {
            cas_fail_writer(holder);
            flag.store(1, std::memory_order_relaxed);
            while (!done.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
        });
        std::thread b([&] {
            while (!flag.load(std::memory_order_relaxed)) {
                std::this_thread::yield();
            }
            holder->p = nullptr;
            int cycles = 0;
            for (; cycles < 2000 && !CasDropped::destroyed.load(std::memory_order_acquire); ++cycles) {
                collector::force_collect(true);
            }
            std::fprintf(stderr, "destroyed %d after %d cycles, read %d\n", (int)CasDropped::destroyed.load(), cycles, cas_fail_value);
            done.store(1, std::memory_order_relaxed);
        });
        a.join();
        b.join();
        return 0;
    }

    // DESIGN 1163, 1174: the weak phase visits the pages of cells its cycle
    // registered; the process's first weak cell lies on a page published
    // after the registration, which that cycle does not visit. Its target,
    // made before the flip and dropped before the stacks are scanned, was
    // swept while the cell kept its address for good (expired() false,
    // lock() a freed slot, a watched object gone without its function).
    // The making of a cell shades its target (weak_ptr.h: _make_cell): it
    // survives that cycle, and the next one, which registers the page,
    // clears the cell (or keeps a watched target for the queue). Stepped
    // gate by gate (collector::stepper), so the order is the same in every
    // run; in a process of its own, whose first weak cell this is.
    std::atomic<int> late_live{0};

    struct LateTarget {
        LateTarget() noexcept {
            late_live.fetch_add(1, std::memory_order_relaxed);
        }
        ~LateTarget() {
            value = -1;
            late_live.fetch_sub(1, std::memory_order_relaxed);
        }
        int value = 7;
    };

    using step = collector::stepper::phase;

    // White box: whether the page of p is on this thread's list of the
    // pages it published since the collector last took the list (thread.h:
    // Data::pages, which the registration exchanges: collector.cpp,
    // _take_new_pages), that is, a page the cycle in progress has not
    // registered. The thread's Data is reached from the member a public
    // accessor hands out (stack_record).
    bool on_new_pages(const void* p) {
        auto& record = detail::current_thread().stack_record();
        auto data = reinterpret_cast<const detail::Thread::Data*>(reinterpret_cast<const char*>(&record) - offsetof(detail::Thread::Data, stack_record));
        auto page = detail::Page::page_of(p);
        for (auto q = data->pages.load(std::memory_order_acquire); q; q = q->next) {
            if (q == page) {
                return true;
            }
        }
        return false;
    }

    // The cell of a weak_ptr: its one word (weak_ptr.h, the layout asserted)
    template<class T>
    const void* cell_of(const weak_ptr<T>& w) {
        static_assert(sizeof(weak_ptr<T>) == sizeof(void*));
        return *reinterpret_cast<const void* const*>(&w);
    }

    // The object made before the flip, the cell after the registration, the
    // strong pointer gone with this frame
    SGCL_NOINLINE bool late_weak(collector::stepper& s, weak_ptr<LateTarget>& w) {
        tracked_ptr<LateTarget> t = make_tracked<LateTarget>();   // registered by the cycle below
        s.advance_to(step::registered);
        w = t;
        return on_new_pages(cell_of(w));
    }

    int weak_late_cell() {
        collector::stepper s;   // full cycles
        s.finish_cycle();
        weak_ptr<LateTarget> w;
        const bool fresh = late_weak(s, w);
        collector::clear_stack();
        if (!fresh) {
            std::fprintf(stderr, "weak_late_cell: the cell is on a page the cycle registered: the case tests nothing\n");
            return 1;
        }
        s.finish_cycle();   // the cycle the cell was made in: the target survives it
        const int live_in = late_live.load();
        const bool expired_in = w.expired();
        s.finish_cycle();   // the next: the page registered, the cell expired, the target swept
        const int live_after = late_live.load();
        const bool expired_after = w.expired();
        const bool locked = expired_after ? bool(w.lock()) : true;   // a lock of a cell kept by mistake hands out a freed slot: not taken
        std::fprintf(stderr, "weak_late_cell: in the cell's cycle live %d expired %d; after the next live %d expired %d locked %d\n",
                     live_in, int(expired_in), live_after, int(expired_after), int(locked));
        return live_in == 1 && !expired_in && live_after == 0 && expired_after && !locked ? 0 : 1;
    }

    // White box: whether a page of expiry nodes is on this thread's list of
    // the pages it published since the collector last took the list: the
    // process's first node, made after the registration
    bool expiry_node_on_new_pages() {
        auto& record = detail::current_thread().stack_record();
        auto data = reinterpret_cast<const detail::Thread::Data*>(reinterpret_cast<const char*>(&record) - offsetof(detail::Thread::Data, stack_record));
        for (auto q = data->pages.load(std::memory_order_acquire); q; q = q->next) {
            if (q->metadata->is_expiry_node) {
                return true;
            }
        }
        return false;
    }

    SGCL_NOINLINE bool late_watch(collector::stepper& s, expiry_queue<LateTarget>& q) {
        tracked_ptr<LateTarget> t = make_tracked<LateTarget>();
        s.advance_to(step::registered);
        q.watch(t);
        return expiry_node_on_new_pages();   // the node's own page
    }

    int weak_late_watch() {
        collector::stepper s;
        s.finish_cycle();
        expiry_queue<LateTarget> q;
        int called = 0;
        int alive_in_call = 0;
        auto f = [&called, &alive_in_call](const weak_ptr<LateTarget>& w) {
            ++called;
            alive_in_call += !w.expired() || bool(w.lock()) || late_live.load() != 0;   // the cycle has swept the object before this drain
        };
        const bool fresh = late_watch(s, q);
        collector::clear_stack();
        if (!fresh) {
            std::fprintf(stderr, "weak_late_watch: the node is on a page the cycle registered: the case tests nothing\n");
            return 1;
        }
        s.finish_cycle();   // the cycle the node was made in: the object survives it
        const auto drained_in = q.drain(f);
        const int live_in = late_live.load();
        s.finish_cycle();   // the next: the watched object found unreachable, the node published, the object swept
        const auto drained = q.drain(f);
        collector::clear_stack();
        s.finish_cycle();
        s.finish_cycle();
        const int live_after = late_live.load();
        std::fprintf(stderr, "weak_late_watch: in the node's cycle drained %zu live %d; then drained %zu, called %d, alive in the call %d; after live %d\n",
                     size_t(drained_in), live_in, size_t(drained), called, alive_in_call, live_after);
        return drained_in == 0 && live_in == 1 && drained == 1 && called == 1 && alive_in_call == 0 && live_after == 0 ? 0 : 1;
    }

    // The collector ended between cycles: the mark of a cell's
    // word (weak_cell.h: WeakMark) lives inside the collector's step on the
    // cell alone, so no word is left marked, no cell of a live object is
    // expired, and every cell of a dead one holds its address with the
    // expiry bit (WeakExpired, DESIGN 1380)
    struct MarkCells {
        vector<weak_ptr<int>> w;
        vector<tracked_ptr<int>> keep;
    };

    SGCL_NOINLINE void make_mark_cells(MarkCells& c, int n) {
        c.w.reserve(n);
        c.keep.reserve(n / 2);
        for (int i = 0; i < n; ++i) {
            tracked_ptr<int> p = make_tracked<int>(i);
            c.w.push_back(weak_ptr<int>(p));
            if (i % 2 == 0) {
                c.keep.push_back(p);
            }
        }
    }

    int weak_marks_after_terminate() {
        tracked_ptr<MarkCells> cells = make_tracked<MarkCells>();
        make_mark_cells(*cells, 200000);
        collector::clear_stack();
        collector::force_collect(true);   // the cells of the dead decided and cleared, then the collector ended between cycles
        collector::terminate();
        long marked = 0;
        long live_cleared = 0;
        long dead_not_expired = 0;
        for (size_t i = 0; i < cells->w.size(); ++i) {
            auto cell = static_cast<const detail::WeakCell*>(cell_of(cells->w[i]));
            auto word = cell ? (uintptr_t)cell->target.load(std::memory_order_seq_cst) : 0;
            marked += (word & detail::WeakBlocked) != 0;
            live_cleared += i % 2 == 0 && detail::weak_address((void*)word) != (void*)cells->keep[i / 2].get();
            dead_not_expired += i % 2 == 1 && (!(word & detail::WeakExpired) || !(word & ~(detail::WeakExpired | detail::WeakBlocked)));
        }
        std::fprintf(stderr, "weak_marks_after_terminate: marked %ld live cleared %ld dead not expired %ld\n", marked, live_cleared, dead_not_expired);
        return marked == 0 && live_cleared == 0 && dead_not_expired == 0 ? 0 : 1;
    }
}

int main(int argc, char** argv) {
    const char* which = argc > 1 ? argv[1] : "";
    if (!std::strcmp(which, "drop_mask")) return drop_mask();
    if (!std::strcmp(which, "drop_buffer_mask")) return drop_buffer_mask();
    if (!std::strcmp(which, "drop_key_collision")) return drop_key_collision();
    if (!std::strcmp(which, "cas_fail_drop")) return cas_fail_drop();
    if (!std::strcmp(which, "pause_then_allocate")) return pause_then_allocate();
    if (!std::strcmp(which, "exit_while_allocating")) return exit_while_allocating();
    if (!std::strcmp(which, "late_static_allocates")) return late_static_allocates();
    if (!std::strcmp(which, "pause_at_ceiling")) return pause_at_ceiling();
    if (!std::strcmp(which, "limit_waits")) return limit_waits();
    if (!std::strcmp(which, "main_returns_while_allocating")) return main_returns_while_allocating();
    if (!std::strcmp(which, "queries_vs_terminate")) return queries_vs_terminate();
    if (!std::strcmp(which, "unserved_queries_after_a_pause")) return unserved_queries_after_a_pause();
    if (!std::strcmp(which, "stack_walk_vs_exit")) return stack_walk_vs_exit();
    if (!std::strcmp(which, "first_use_race")) return first_use_race();
    if (!std::strcmp(which, "stepper_lost_wake")) return stepper_lost_wake();
    if (!std::strcmp(which, "statistics_first")) return statistics_first();
    if (!std::strcmp(which, "weak_page_after_registration")) return weak_page_after_registration();
    if (!std::strcmp(which, "terminate_while_releasing")) return terminate_while_releasing();
    if (!std::strcmp(which, "large_array_mark_stack")) return large_array_mark_stack();
    if (!std::strcmp(which, "weak_late_cell")) return weak_late_cell();
    if (!std::strcmp(which, "weak_late_watch")) return weak_late_watch();
    if (!std::strcmp(which, "weak_marks_after_terminate")) return weak_marks_after_terminate();
#if !defined(_WIN32)
    if (!std::strcmp(which, "fork_live_objects")) return fork_live_objects();
    if (!std::strcmp(which, "fork_live_object_count")) return fork_live_object_count();
    if (!std::strcmp(which, "fork_collect_young")) return fork_collect_young();
    if (!std::strcmp(which, "fork_collect_young_nowait")) return fork_collect_young_nowait();
    if (!std::strcmp(which, "fork_stepper")) return fork_stepper();
    if (!std::strcmp(which, "fork_while_releasing")) return fork_while_releasing();
#endif
    std::fprintf(stderr, "unknown case '%s'\n", which);
    return 2;
}
