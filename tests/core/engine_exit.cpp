//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The engine's cases that hang or end a process (core/engine/engine_cases.cpp),
// each run as a child with a deadline; and the pause of the diagnostics
// against the other threads' allocations, in this process.
#include <tests/types.h>
#include <tests/core/child_case.h>
#include <tests/helper_path.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <string>
#include <thread>

namespace {
    using child_case::CaseRun;

    // A case of the program of the engine's cases, or of another one
    // (tests/core/child_case.h)
    CaseRun run_case(const char* argument, int seconds, const char* program = helper_path(SGCL_CORE_ENGINE_CASES)) {
        return child_case::run_case(argument, seconds, program);
    }

    void expect_clean_runs(const char* which, const char* line, int runs, int seconds, const char* program = helper_path(SGCL_CORE_ENGINE_CASES)) {
        child_case::expect_clean_runs(which, line, runs, seconds, program);
    }
}

// atomic.h, atomic_ref.h (_word): the word of a handle built for the
// atomics asserted that the thread is registered, and a destructor the
// collector runs, on a sweeping thread that is left unregistered (DESIGN
// 563), may store a live peer's string into the peer's atomic<string>
// (core README rule 5): with assertions on that store ended the program
// (review of fix-intern D1, DESIGN 673). A child built with assertions on
TEST(AssertCases_Tests, ASweepDestructorStoresIntoALivePeersAtomicString) {
    expect_clean_runs("sweep_store", "sweep_store: destroyed 100, stored 100, the peer's long string", 1, 60, helper_path(SGCL_CORE_ASSERT_CASES));
}

namespace {
    // Each case a child of the assertion program that ends in the placement
    // assertion of tracked_ptr's constructors (RULES 3.18): SIGABRT and the
    // message of _init(). Before DESIGN 1156 the constructor of a node's
    // word built in place, the null of an empty slice and the constructor of
    // the atomics' and weak_ptr's loads asserted nothing of the place, and
    // each case ran to its end ("made, no report")
    void expect_placement_reports(std::initializer_list<const char*> cases) {
        for (const char* which : cases) {
            const CaseRun run = run_case(which, 60, helper_path(SGCL_CORE_ASSERT_CASES));
            EXPECT_EQ(run.how, "signal " + std::to_string(SIGABRT)) << which << ":\n" << run.err;
            EXPECT_NE(run.err.find("a tracked_ptr must live on the stack or inside a managed object"), std::string::npos) << which << ":\n" << run.err;
        }
    }
}

// tracked_ptr(const tracked_ptr&, barrier::off_t): the word of an immutable
// container's node built in place, made in new or malloc memory, a
// std::vector's buffer, static and thread_local storage
TEST(AssertCases_Tests, ACopyWithoutTheBarrierOutsideTheStackAndTheHeapIsReported) {
    expect_placement_reports({"place_off_malloc", "place_off_vector", "place_off_static", "place_off_thread_local"});
}

// tracked_ptr(nullptr, unregistered): an empty slice's owner, made without
// the thread's registration, in the same places, on a registered thread and
// on one that never touched the library (whose check registers nothing)
TEST(AssertCases_Tests, AnEmptySliceOutsideTheStackAndTheHeapIsReported) {
    expect_placement_reports({"place_null_malloc", "place_null_vector", "place_null_static", "place_null_thread_local",
                              "place_null_fresh_malloc", "place_null_fresh_vector", "place_null_fresh_static", "place_null_fresh_thread_local"});
}

// tracked_ptr(T*, OnRegisteredThread): the result of atomic<tracked_ptr>::
// load and of weak_ptr::lock, made in the holder's place
TEST(AssertCases_Tests, ALoadedWordOutsideTheStackAndTheHeapIsReported) {
    expect_placement_reports({"place_loaded_malloc", "place_loaded_vector", "place_loaded_static", "place_loaded_thread_local",
                              "place_locked_malloc", "place_locked_vector", "place_locked_static", "place_locked_thread_local"});
}

// The legal places of the same three constructors: no report. A stack, a
// managed object, a generator's frame, another registered thread's own
// stack; the empty slice on the stack of a thread that never touched the
// library leaves it unregistered
TEST(AssertCases_Tests, TheThreeConstructorsInLegalPlacesReportNothing) {
    expect_clean_runs("placed_legally", "placed_legally: stack, object, frame, another thread ok, a fresh thread unregistered", 1, 60, helper_path(SGCL_CORE_ASSERT_CASES));
}

// The constructor on a registered thread runs on a sweeping thread too,
// which stays unregistered (DESIGN 563): the expected word of a compare-
// exchange a destructor the collector runs makes on a live peer's
// atomic<string> lies on that thread's stack, found without registering
TEST(AssertCases_Tests, TheExpectedWordOfACompareExchangeInASweepIsNoReport) {
    expect_clean_runs("sweep_expected", "sweep_expected: swept 100, exchanged 100", 1, 60, helper_path(SGCL_CORE_ASSERT_CASES));
}

// The edge of the string size classes: 49 951 characters still lie in an
// object, 49 952 in a buffer, which a tracked_ptr made from a raw address
// refused with assertions on; intern, atomic<string> and atomic_ref<string>
// at both lengths (DESIGN 673)
TEST(AssertCases_Tests, StringsAtTheEdgeOfTheSizeClasses) {
    expect_clean_runs("size_class_edge", "size_class_edge: 49951 ok, 49952 ok", 1, 60, helper_path(SGCL_CORE_ASSERT_CASES));
}

// collector.h, Collector::waking_up: the wake of the collector took the
// mutex a pause_guard holds, so a thread that took pages while it held a
// guard locked it a second time (finding 1 of the engine audit)
TEST(EngineCases_Tests, PauseGuardHolderAllocatesPages) {
    expect_clean_runs("pause_then_allocate", "allocated under the pause", 1, 30);
}

// collector.h, _main_loop: the last cycles of terminate() and of the main
// thread's exit ran until five removed nothing, which a thread making
// garbage never lets happen (finding 2)
TEST(EngineCases_Tests, TerminateWhileADetachedThreadMakesGarbage) {
    expect_clean_runs("exit_while_allocating", "terminated", 3, 20);
}

// collector.h, collect_for_allocation: a thread holding a pause_guard that
// allocates past the memory ceiling asked for a cycle under the guard's
// own mutex and waited for itself; it ends as any refused allocation does,
// with its line and std::terminate (DESIGN 356), since no cycle can run
// while it holds the pause (finding 1, the ceiling's path)
TEST(EngineCases_Tests, PauseGuardHolderAtTheMemoryCeiling) {
    const CaseRun run = run_case("pause_at_ceiling", 30);
    EXPECT_EQ(run.how.rfind("hung", 0), std::string::npos) << run.how << "\n" << run.err;
    EXPECT_NE(run.err.find("sgcl: out of managed memory"), std::string::npos) << run.how << "\n" << run.err;
}

// collector::statistics, limit_waits and limit_wait_ms (DESIGN 1161): the
// allocations the heap refused at a low ceiling waited for full
// collections, each counted with its wall time; a child, so that the low
// ceiling reaches no other test
TEST(EngineCases_Tests, TheWaitsAtTheMemoryCeilingAreCounted) {
    expect_clean_runs("limit_waits", "allocations waited at the ceiling, counted", 1, 60);
}

// object_pool_allocator_base.h, _buffers_mutex: main returning while
// detached threads make garbage ends the process; the static destructors
// destroyed the mutex of the pages' buffers under the threads still
// refilling from it (mutex lock failed: Invalid argument, std::terminate)
TEST(EngineCases_Tests, MainReturnsWhileDetachedThreadsMakeGarbage) {
    expect_clean_runs("main_returns_while_allocating", "main returns", 10, 30);
}

// collector.h, collector_instance: the Collector, a function-local static,
// was destroyed before a global constructed earlier, whose destructor then
// woke it through its destroyed mutex (finding 4)
TEST(EngineCases_Tests, StaticDestructorAfterTheCollectorAllocates) {
    expect_clean_runs("late_static_allocates", "~LateNode 7: allocated", 3, 30);
}

// collector.h, get_live_objects and the diagnostics: woken by terminate(),
// a query moved the list the collector was filling, and the walks read the
// collector's pages while it ran its last cycles (finding 5; the thread
// sanitizer reports the race, a plain build may crash)
TEST(EngineCases_Tests, QueriesRacingTerminate) {
    expect_clean_runs("queries_vs_terminate", "once terminating", 3, 30);
}

// collector.h, get_live_objects: a query made once terminating, which no
// cycle serves, took the mutex while a pause stood and its walks reported
// (DESIGN 606): the pause of a guard already let go, which only the
// collector cleared once back on the mutex, or a pause not taken yet by the
// request waiting for it. Several children: each meets the window by
// chance. Beside 16 burners, before the fixes 57 of 300 children failed and
// the test in 20 of 20 runs; with the first fix alone in 296 of 300 runs
TEST(EngineCases_Tests, UnservedQueriesAfterAPauseWalkNothing) {
    expect_clean_runs("unserved_queries_after_a_pause", ", 0 of them walked", 30, 30);
}

// collector.h, _for_each_stack_word: the diagnostics read another thread's
// stack without the handshake of the collector's own scan, so the thread
// could end and its stack go away under the walk (finding 3; Debug only,
// where the walk has its hook)
TEST(EngineCases_Tests, StackWalkWhileTheThreadExits) {
#if defined(NDEBUG)
    GTEST_SKIP() << "needs the Debug hook of the stack walk";
#else
    expect_clean_runs("stack_walk_vs_exit", "walked", 3, 30);
#endif
}

// heap.h, HeapGlobals: the heap is made at the first allocation, on its
// thread, and threads that never went through Heap::instance() test
// addresses against its range (the case's probe of a managed object, a tracked_ptr's Debug
// assert). Its fields were plain: the thread sanitizer reported Heap()
// against Heap::contains, and on ARM a size read before the base took a
// stack address for one in the heap. A process of its own: the heap of
// this one exists already
TEST(EngineCases_Tests, FirstUseOfTheHeapOnSeveralThreads) {
    expect_clean_runs("first_use_race", "first use:", 3, 30);
}

// collector.h, _main_loop: the wait of the collector's sleep did not test
// for a stepper, so a stepper made between the test before the sleep and
// the raise of sleep_flag lost its wake: the collector slept the long
// sleep (30 s) while step_begin waited for the Start gate. Debug only,
// where the sleep has its hook to hold the window open
TEST(EngineCases_Tests, StepperMadeAsTheCollectorGoesToSleep) {
#if defined(NDEBUG)
    GTEST_SKIP() << "needs the Debug hook of the collector's sleep";
#else
    expect_clean_runs("stepper_lost_wake", "at the start gate after", 1, 15);
#endif
}

// collector.h, statistics: read at the library's first use, before any
// cycle, every counter is 0 and helpers_max the ceiling (a process of its
// own: this one has run its cycles)
TEST(EngineCases_Tests, StatisticsBeforeAnyCycle) {
    expect_clean_runs("statistics_first", "statistics first:", 3, 30);
}

// weak_ptr.h, _make_cell (DESIGN 1163, 1174): a process's first weak cell
// lies on a page of cells published after the cycle's registration, which
// that cycle's weak phase does not visit; its target, made before the flip
// and dropped before the stack scan, was swept while the cell kept the
// address for good. Stepped (collector::stepper), in a process of its own:
// the target survives the cycle the cell was made in, and the next one
// expires the cell and sweeps it; through expiry_queue::watch, its node on
// such a page, the next cycle publishes the object, handed out once,
// expired, the object gone (DESIGN 1410). On the code before the shade
// both cases failed in every run.
TEST(EngineCases_Tests, AWeakCellOnAPageTheCycleDidNotRegisterKeepsNoFreedSlot) {
    expect_clean_runs("weak_late_cell", "weak_late_cell: in the cell's cycle live 1 expired 0; after the next live 0 expired 1 locked 0", 3, 30);
}

TEST(EngineCases_Tests, AWatchOnAPageTheCycleDidNotRegisterIsPublishedByTheNext) {
    expect_clean_runs("weak_late_watch", "weak_late_watch: in the node's cycle drained 0 live 1; then drained 1, called 1, alive in the call 0; after live 0", 3, 30);
}

// weak_ptr (DESIGN 1277): the collector ended between cycles, after one that
// decided 100 000 dying weak cells beside 100 000 live ones: no cell's word
// is left with the collector's mark, no live object's cell expired, and
// every dead object's cell holds its address with the expiry bit (DESIGN 1380)
TEST(EngineCases_Tests, NoWeakCellIsLeftMarkedWhenTheCollectorEnds) {
    expect_clean_runs("weak_marks_after_terminate", "weak_marks_after_terminate: marked 0 live cleared 0 dead not expired 0", 3, 60);
}

// collector::statistics, weak_cells (DESIGN 1161, 1163): a cell on a page of
// cells a thread first uses after a cycle's registration is counted from
// the next cycle. A process of its own: in a program other tests ran in, a
// thread's first weak_ptr may take a page an earlier thread left in the
// type's buffer, registered already, and be counted by the same cycle
TEST(EngineCases_Tests, AWeakCellOnAPageFirstUsedDuringACycleIsCountedFromTheNext) {
    expect_clean_runs("weak_page_after_registration", "counted from the next cycle", 3, 30);
}

// collector.h, MarkChunk: a 2 M-element array of pointers grows the mark
// stacks by its chunks' items and one chunk's children per marker, not by
// its elements (32 MB before the chunks); in a process of its own, whose
// stacks no earlier cycle has grown
TEST(EngineCases_Tests, LargeArrayMarkStackIsBoundedByItsChunks) {
    expect_clean_runs("large_array_mark_stack", "mark stacks of a large array:", 1, 60);
}

// collector.h, PageReleaser: terminate() while every cycle hands the
// releaser a batch (pool pages and large objects' ranges): the last cycles
// wait for it, the thread is stopped and joined
TEST(EngineCases_Tests, TerminateWhileThePagesAreReleased) {
    expect_clean_runs("terminate_while_releasing", "terminated while releasing", 3, 30);
}

#if !defined(_WIN32)
// collector.h, PageReleaser: forks while the releaser gives pages back (it
// may hold the heap's or the buffers' lock at the fork); the children read
// the managed heap and exit, which takes no lock
TEST(EngineCases_Tests, ForksWhileThePagesAreReleased) {
    expect_clean_runs("fork_while_releasing", "forked 30 times while releasing, 0 failed", 1, 60);
}

// collector.h, get_live_objects, collect_young, step_begin: in the child of
// a fork the collector does not run, and these waited for it for ever (or,
// collect_young without the wait, returned with a request no one serves);
// they end the child with the line of fail_after_fork, as force_collect
// and a managed allocation do (os.h: forked_child)
TEST(EngineCases_Tests, CallsWaitingForTheCollectorEndAForkedChild) {
    struct Case {
        const char* which;
        const char* line;
    };
    const Case cases[] = {
        {"fork_live_objects", "a query of the live objects in the child of a fork"},
        {"fork_live_object_count", "a query of the live objects in the child of a fork"},
        {"fork_collect_young", "a young collection requested in the child of a fork"},
        {"fork_collect_young_nowait", "a young collection requested in the child of a fork"},
        {"fork_stepper", "a stepper made in the child of a fork"},
    };
    for (const auto& c : cases) {
        expect_clean_runs(c.which, c.line, 1, 20);
    }
}
#endif

// A pause_guard held on one thread and another thread allocating past the
// wake rule: the allocations must not wait for the guard ("None of them
// stops a mutator", collector/README.md), nor force_collect(false), which
// does not wait (finding 1)
TEST(CollectorPause_Tests, OtherThreadsAllocateWhileAGuardIsHeld) {
    struct Big {
        char bytes[4096 - 64];
    };
    collector::force_collect(true);
    std::atomic<bool> done = false;
    bool done_under_guard = false;
    std::thread other;
    {
        auto [guard, objects] = collector::get_live_objects();
        other = std::thread([&] {
            tracked_ptr<Big> keep;
            for (int i = 0; i < 64 * 256; ++i) {   // 64 MB
                keep = make_tracked<Big>();
            }
            collector::force_collect(false);
            done = true;
        });
        // the guard held until the other thread is done, 30 s at most (a
        // net: the engine's mutators have no timed wait, an allocation or
        // force_collect(false) that waited for the guard waits until it goes)
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!done.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        done_under_guard = done.load();
    }
    other.join();
    // seen directly, not against the clock (RULES, tests under load;
    // the bounds were 250 ms an allocation and for force_collect): the
    // other thread finished while the guard was held
    EXPECT_TRUE(done_under_guard) << "an allocation or force_collect(false) waited for the guard";
}

#if defined(SGCL_TSAN)
// detail/types.h, SGCL_TSAN_DROP (engine/engine_cases.cpp: drop_mask): a
// drop of plain data orders nothing in the thread sanitizer's eyes, not
// what another thread does after waiting for a collection. The child must
// report the race on the global (the first form of the annotation hid it:
// none of 3 runs reported). Under the thread sanitizer only: the case is a
// deliberate data race, undefined behaviour in any other build.
TEST(EngineCases_Tests, ADropOfPlainDataOrdersNothingAfterTheCycle) {
    const CaseRun run = run_case("drop_mask", 60);
    EXPECT_NE(run.err.find("WARNING: ThreadSanitizer: data race"), std::string::npos) << run.how << "\n" << run.err;
    EXPECT_NE(run.err.find("drop_mask_value"), std::string::npos) << run.how << "\n" << run.err;
}

// The same for a buffer of plain data (collector.h: _tsan_acquire_dropped
// reads the buffer's element metadata): every buffer was acquired, and the
// race went unreported
TEST(EngineCases_Tests, ADropOfABufferOfPlainDataOrdersNothingAfterTheCycle) {
    const CaseRun run = run_case("drop_buffer_mask", 60);
    EXPECT_NE(run.err.find("WARNING: ThreadSanitizer: data race"), std::string::npos) << run.how << "\n" << run.err;
    EXPECT_NE(run.err.find("drop_buffer_mask_value"), std::string::npos) << run.how << "\n" << run.err;
}

// A drop's key lies outside the object (detail/types.h: tsan::key): at the
// object's byte 1 an acquire load of an atomic<char> there took the drop
TEST(EngineCases_Tests, ADropsKeyIsNoAtomicOfTheObject) {
    const CaseRun run = run_case("drop_key_collision", 60);
    EXPECT_NE(run.err.find("WARNING: ThreadSanitizer: data race"), std::string::npos) << run.how << "\n" << run.err;
    EXPECT_NE(run.err.find("drop_key_value"), std::string::npos) << run.how << "\n" << run.err;
}

// A failed compare-exchange dropped nothing (detail/pointer.h): it released
// the thread's history on the expected object's key all the same
TEST(EngineCases_Tests, AFailedCompareExchangeDropsNothing) {
    const CaseRun run = run_case("cas_fail_drop", 120);
    EXPECT_NE(run.err.find("destroyed 1"), std::string::npos) << run.how << "\n" << run.err;
    EXPECT_NE(run.err.find("WARNING: ThreadSanitizer: data race"), std::string::npos) << run.how << "\n" << run.err;
    EXPECT_NE(run.err.find("cas_fail_value"), std::string::npos) << run.how << "\n" << run.err;
}
#endif
