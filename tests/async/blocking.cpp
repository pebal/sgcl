//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// spawn_blocking: a blocking call on a pool apart from the workers, its
// result back through a promise; the pool grows, idles out, stops and
// restarts.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/let_go_plain.h>   // the let-go loop of the closures' captures
#include <tests/common/linearity.h>   // process_cpu_seconds, report

using namespace sgcl::async;

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        inline static sgcl::atomic<int> alive = {0};
    };

    SGCL_ALWAYS_INLINE void settle() {
        collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
    }

    // Blocking waits on the pool, all at once, awaited one after another;
    // the waits in flight now, and the most of them at once. Each job
    // blocks until `release` says (a hang net): until enough of them block
    // at once and the workers have made progress meanwhile, so that both
    // are facts the test waits for and not outcomes of 50 ms sleeps and the
    // scheduling (pitfall 20). A pool that ran the jobs one after another,
    // or on the workers, never lets them go, and the hang net says so
    std::atomic<int> sleeping = {0};
    std::atomic<int> most_sleeping = {0};

    sgcl::async::task<int> sleeps(int count, bool (*release)()) {
        sgcl::vector<sgcl::async::blocking_task<int>> jobs;   // in the task's frame: a container of the library (a tracked word each)
        for (int i = 0; i < count; ++i) {
            jobs.push_back(sgcl::async::spawn_blocking([=] {
                const int now = ++sleeping;
                for (int most = most_sleeping.load(); now > most && !most_sleeping.compare_exchange_weak(most, now);) {
                }
                (void)test_wait::eventually(release);
                --sleeping;
                return i;
            }));
        }
        int sum = 0;
        for (auto& j : jobs) {
            sum += co_await j;
        }
        co_return sum;
    }

    // A task that makes progress on the workers while the sleeps block
    sgcl::async::task<> ticker(std::atomic<int>& ticks, std::atomic<bool>& stop) {
        while (!stop.load()) {
            co_await sgcl::async::sleep(2ms);
            ++ticks;
        }
    }

    void restore_idle_time() {
        sgcl::async::blocking_pool::set_idle_time(std::chrono::milliseconds(sgcl::config::blocking_idle_milliseconds));
    }
}

TEST(Blocking_Tests, ReturnsAValue) {
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        int r = co_await sgcl::async::spawn_blocking([] {
            EXPECT_FALSE(sgcl::async::scheduler::on_worker());   // on a thread of the pool, not a worker
            std::this_thread::sleep_for(5ms);
            return 21;
        });
        co_return r * 2;
    }());
    EXPECT_EQ(t.wait(), 42);
    // a move-only result
    auto u = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        auto p = co_await sgcl::async::spawn_blocking([] { return std::make_unique<int>(9); });
        co_return *p;
    }());
    EXPECT_EQ(u.wait(), 9);
    sgcl::async::scheduler::stop();
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);   // stopped with the scheduler
}

TEST(Blocking_Tests, ReturnsNothing) {
    std::atomic<bool> ran = {false};
    auto t = sgcl::async::spawn([](std::atomic<bool>& ran) -> sgcl::async::task<int> {
        co_await sgcl::async::spawn_blocking([&] { ran = true; });
        co_return ran ? 1 : 0;
    }(ran));
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

TEST(Blocking_Tests, ThrowsThrough) {
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<std::string> {
        try {
            co_await sgcl::async::spawn_blocking([]() -> int { throw std::runtime_error("from the pool"); });
        } catch (const std::runtime_error& e) {
            co_return e.what();
        }
        co_return "nothing";
    }());
    EXPECT_EQ(t.wait(), "from the pool");
    // from a thread, through join()
    EXPECT_THROW(sgcl::async::spawn_blocking([] { throw std::logic_error("no"); }).wait(), std::logic_error);
    EXPECT_EQ(sgcl::async::spawn_blocking([] { return 5; }).result(), 5);
    // result() of a job that ran is its value, as a task's; on_done its select case
    auto job = sgcl::async::spawn_blocking([] { return 6; });
    EXPECT_EQ(sgcl::async::select(job.on_done([] {})).wait(), 0u);
    EXPECT_TRUE(job.done());
    EXPECT_EQ(job.result(), 6);
    auto thrower = sgcl::async::spawn_blocking([] { throw std::logic_error("again"); });
    (void)sgcl::async::select(thrower.on_done([] {})).wait();
    EXPECT_THROW(thrower.result(), std::logic_error);
    sgcl::async::scheduler::stop();
}

// A handle with a job is spawn_blocking's to make: its constructor from
// the job, a type of the library's own, is not public
TEST(Blocking_Tests, AHandleIsMadeOnlyBySpawnBlocking) {
    static_assert(!std::is_constructible_v<sgcl::async::blocking_task<int>, const sgcl::tracked_ptr<sgcl::async::detail::BlockingJob<int>>&>);
    static_assert(!std::is_constructible_v<sgcl::async::blocking_task<void>, const sgcl::tracked_ptr<sgcl::async::detail::BlockingJob<void>>&>);
    static_assert(std::is_default_constructible_v<sgcl::async::blocking_task<int>>);
    auto job = sgcl::async::spawn_blocking([] { return 3; });
    EXPECT_EQ(job.wait(), 3);
    sgcl::async::blocking_pool::stop();
}

// A handle moved from holds no job (DESIGN 645: the word of a tracked_ptr
// is copied by a move, so the move resets the source): done() false on the
// source of a move and of a move-assignment, the job waited for through
// the handle moved to; a move-assignment to itself keeps the job, and one
// over a handle with a job lets that job go (it ran all the same)
TEST(Blocking_Tests, AMovedFromHandleHoldsNoJob) {
    auto a = sgcl::async::spawn_blocking([] { return 1; });
    sgcl::async::blocking_task<int> b(std::move(a));
    EXPECT_FALSE(a.done());
    EXPECT_EQ(b.wait(), 1);
    EXPECT_TRUE(b.done());
    auto c = sgcl::async::spawn_blocking([] { return 2; });
    c = std::move(b);                                    // c's job let go of, b's taken over
    EXPECT_FALSE(b.done());
    EXPECT_TRUE(c.done());
    auto& alias = c;
    c = std::move(alias);                                // to itself: the job kept
    EXPECT_TRUE(c.done());
    b = std::move(a);                                    // empty over empty
    EXPECT_FALSE(a.done());
    EXPECT_FALSE(b.done());
    sgcl::async::blocking_pool::wait_idle();
    sgcl::async::blocking_pool::stop();
}

TEST(Blocking_Tests, TheClosureMayCaptureATrackedPtr) {
    settle();
    const int before = Node::alive.load();
    sgcl::async::blocking_task<int> job;
    off_frame([&] {
        sgcl::tracked_ptr node = sgcl::make_tracked<Node>(8);
        job = sgcl::async::spawn_blocking([node] {                 // the closure lives in the job, a managed object: the node is traced through it
            std::this_thread::sleep_for(50ms);
            return node->value;
        });
    });
    settle();                                                // while the job runs: the node held by the closure alone
    EXPECT_EQ(Node::alive.load(), before + 1);
    off_frame([&] { EXPECT_EQ(job.result(), 8); });        // in a frame of its own: no word of the job left on this one
    job = sgcl::async::blocking_task<int>();
    sgcl::async::blocking_pool::stop();
    settle();
    EXPECT_EQ(Node::alive.load(), before);                   // the job gone, the closure and its node with it
}

// A thread of the pool that ran a job and parked holds nothing of it: the
// dead frames of the job are cleared before the park, so its closure and
// what the closure holds are the collector's at once — not at the thread's
// next job, nor at its exit the idle time later. Found through
// ZipHeap_Tests (tests/compress/heap.cpp): a 32 KB block a writer handed
// the pool outlived its test, held by the parked thread's stack, and died
// in the middle of the next one (12 blocks against 13)
TEST(Blocking_Tests, AParkedThreadOfThePoolHoldsNoFinishedJob) {
    settle();
    const int before = Node::alive.load();
    off_frame([&] {
        sgcl::tracked_ptr node = sgcl::make_tracked<Node>(9);
        auto job = sgcl::async::spawn_blocking([node] { return node->value; });
        EXPECT_EQ(job.wait(), 9);
    });
    // the thread parked: idle, with nothing queued
    (void)test_wait::eventually([] {
        auto st = sgcl::async::blocking_pool::get_statistics();
        return st.threads > 0 && st.idle == st.threads && st.queued == 0;
    });
    settle();
    EXPECT_EQ(Node::alive.load(), before);   // no next job, no stop(): the node gone with its job
}

// DESIGN 645 (RULES section 11, point 10): an object of the program holds
// the handle, and the job reaches back to it: the job's closure captured
// the object. The handle's word is a tracked word of the object, so once
// the job ran and the pool let go of it, the object, the job and its
// closure die together
namespace {
    struct JobHolder {
        sgcl::async::blocking_task<int> job;
        Node node{14};
    };
}

TEST(Blocking_Tests, AnObjectHoldingAHandleWhoseJobReachesBackIsCollected) {
    settle();
    const int before = Node::alive.load();
    off_frame([&] {
        tracked_ptr h = make_tracked<JobHolder>();
        h->job = sgcl::async::spawn_blocking([h] { return h->node.value; });   // the closure holds the object
        EXPECT_EQ(h->job.wait(), 14);
        EXPECT_EQ(Node::alive.load(), before + 1);
    });
    // the thread parked: idle, with nothing queued, its dead frames cleared
    (void)test_wait::eventually([] {
        auto st = sgcl::async::blocking_pool::get_statistics();
        return st.threads > 0 && st.idle == st.threads && st.queued == 0;
    });
    settle();
    EXPECT_EQ(Node::alive.load(), before);
    sgcl::async::blocking_pool::stop();
}

// A job lets go of its callable when the run ends (DESIGN 1432): the
// closure's captures are destroyed on the pool's thread before the result
// is published, on the value's path and on the exception's, so that a
// waiter that sees the end sees the captures gone, and a job its handle
// still holds keeps nothing the closure captured. Before, the closure
// lived until the job's sweep: a capture of plain memory was held,
// uncounted, past its use, and a captured object stayed reachable as long
// as anything held the job
namespace {
    // A capture whose destructor marks the flag it points at; a moved-from
    // one marks nothing
    struct EndMark {
        explicit EndMark(std::atomic<int>* f) noexcept
        : flag(f) {
        }

        EndMark(EndMark&& o) noexcept
        : flag(std::exchange(o.flag, nullptr)) {
        }

        EndMark(const EndMark&) = delete;
        EndMark& operator=(const EndMark&) = delete;
        EndMark& operator=(EndMark&&) = delete;

        ~EndMark() {
            if (flag) {
                flag->fetch_add(1);
            }
        }

        std::atomic<int>* flag;
    };
}

TEST(Blocking_Tests, TheClosureEndsBeforeTheResultIsPublished) {
    std::atomic<int> ended = {0};
    auto job = sgcl::async::spawn_blocking([m = EndMark(&ended)] { return m.flag != nullptr ? 7 : 0; });
    EXPECT_EQ(job.wait(), 7);
    EXPECT_EQ(ended.load(), 1);   // seen with the end, the handle still held
    // the exception's path
    std::atomic<int> ended_throwing = {0};
    auto thrower = sgcl::async::spawn_blocking([m = EndMark(&ended_throwing)]() -> int { (void)m; throw std::logic_error("thrown"); });
    EXPECT_THROW(thrower.wait(), std::logic_error);
    EXPECT_EQ(ended_throwing.load(), 1);
    // from a task, a void job
    std::atomic<int> ended_void = {0};
    auto t = sgcl::async::spawn([](std::atomic<int>* ended) -> sgcl::async::task<int> {
        co_await sgcl::async::spawn_blocking([m = EndMark(ended)] { (void)m; });
        co_return ended->load();
    }(&ended_void));
    EXPECT_EQ(t.wait(), 1);
    // go_blocking: no handle; the closure ends with its run, before the pool is idle
    std::atomic<int> ended_detached = {0};
    sgcl::async::go_blocking([m = EndMark(&ended_detached)] { (void)m; });
    sgcl::async::blocking_pool::wait_idle();
    EXPECT_EQ(ended_detached.load(), 1);
    sgcl::async::scheduler::stop();
}

// A job that never ran (no thread of the pool could start, so its submit
// threw, the job dropped): its closure ends in the job's sweep, as before,
// once; and the jobs that ran above ended theirs once each, the sweep of
// their jobs adding nothing
TEST(Blocking_Tests, TheClosureOfAJobThatNeverRanEndsInItsSweep) {
    sgcl::async::blocking_pool::stop();
    std::atomic<int> ended = {0};
    std::atomic<int> ended_ran = {0};
    off_frame([&] {
        EXPECT_EQ(sgcl::async::spawn_blocking([m = EndMark(&ended_ran)] { return m.flag != nullptr; }).wait(), true);
        sgcl::async::detail::blocking_start_test_hook.store([]() noexcept {
            return true;   // refused: the start throws what std::thread throws
        });
        sgcl::async::blocking_pool::stop();   // no thread: the next submit starts one, and the hook refuses it
        EXPECT_THROW((void)sgcl::async::spawn_blocking([m = EndMark(&ended)] { return m.flag != nullptr; }), std::system_error);
        sgcl::async::detail::blocking_start_test_hook.store(nullptr);
        EXPECT_EQ(sgcl::async::spawn_blocking([] { return 3; }).wait(), 3);   // its drop unlinked the job from the queue (never run)
    });
    EXPECT_EQ(ended.load(), 0);       // never run: the closure is the job's until its sweep
    EXPECT_EQ(ended_ran.load(), 1);   // ran: ended at its run's end
    settle();
    EXPECT_EQ(ended.load(), 1);       // the sweep ended it, once
    EXPECT_EQ(ended_ran.load(), 1);   // and did not end the one that ran a second time
    sgcl::async::blocking_pool::stop();
}

// The handle held after its result was read: the object the closure
// captured is the collector's at once (its destructor, run by the sweep,
// counts on the test's own flag)
namespace {
    struct Watched {
        Watched(std::atomic<int>* f, int v) noexcept
        : flag(f)
        , value(v) {
        }

        ~Watched() {
            flag->fetch_add(1);
        }

        std::atomic<int>* flag;
        int value;
    };
}

TEST(Blocking_Tests, AHeldHandleKeepsNothingItsClosureCaptured) {
    std::atomic<int> swept = {0};
    sgcl::async::blocking_task<int> job;
    off_frame([&] {
        sgcl::tracked_ptr w = sgcl::make_tracked<Watched>(&swept, 11);
        job = sgcl::async::spawn_blocking([w] { return w->value; });
        EXPECT_EQ(job.result(), 11);
    });
    settle();
    EXPECT_TRUE(job.done());
    EXPECT_EQ(swept.load(), 1);   // the job still held, its closure ended: the object the collector's
    off_frame([&] { EXPECT_EQ(job.result(), 11); });   // the result stays
    job = sgcl::async::blocking_task<int>();
    sgcl::async::blocking_pool::stop();
    settle();
    EXPECT_EQ(swept.load(), 1);   // once
}

// The let-go loop (tests/common/let_go_plain.h; RULES 3.6 e, pitfall 34):
// jobs whose closures capture a std::string of 32 KiB, run and let go of,
// the collector parked: what the loop leaves in the malloc heap against a
// control whose closures capture an empty string. A closure that lived to
// its job's sweep left a block of malloc_good_size(32 KiB + 1) a job
// (spawn_blocking's and go_blocking's alike); one that ends with its run
// leaves only the engine's slack
TEST(Blocking_Tests, JobsLetGoOfKeepNoPlainMemoryTheirClosuresCaptured) {
    static constexpr size_t Capture = size_t(32) << 10;
    auto waited = [](size_t) {
        auto t = sgcl::async::spawn_blocking([s = std::string(Capture, 'x')] { return s.size(); });
        EXPECT_EQ(t.wait(), Capture);
    };
    auto waited_control = [](size_t) {
        auto t = sgcl::async::spawn_blocking([s = std::string()] { return s.size() + Capture; });
        EXPECT_EQ(t.wait(), Capture);
    };
    auto detached = [](size_t) {
        sgcl::async::go_blocking([s = std::string(Capture, 'x')] { (void)s.size(); });
        sgcl::async::blocking_pool::wait_idle();
    };
    auto detached_control = [](size_t) {
        sgcl::async::go_blocking([s = std::string()] { (void)s.size(); });
        sgcl::async::blocking_pool::wait_idle();
    };
    for (size_t n : {size_t(32), size_t(128)}) {
        LetGoPlain r = let_go_plain("spawn_blocking_32k_capture", n, waited);
        LetGoPlain c = let_go_plain("spawn_blocking_empty_capture", n, waited_control);
        EXPECT_LE(r.held - c.held, engine_slack(r, c)) << "n=" << n << ": a job's closure held past its run (a block of " << allocator_block(Capture + 1) << " B)";
        LetGoPlain d = let_go_plain("go_blocking_32k_capture", n, detached);
        LetGoPlain e = let_go_plain("go_blocking_empty_capture", n, detached_control);
        EXPECT_LE(d.held - e.held, engine_slack(d, e)) << "n=" << n << ": a detached job's closure held past its run";
    }
    sgcl::async::scheduler::stop();
}

// Handles in unmanaged memory are held by a box (DESIGN 645): a
// std::vector of boxes, each handle in a managed object of its own, the
// boxes moved as the vector grows; the results read through them
TEST(Blocking_Tests, HandlesInAStdVectorAreHeldByBoxes) {
    std::vector<sgcl::box<sgcl::async::blocking_task<int>>> jobs;
    for (int i = 0; i < 8; ++i) {
        jobs.push_back(sgcl::box(sgcl::async::spawn_blocking([i] { return i; })));
    }
    collector::force_collect(true);   // the jobs held by the boxes' roots through it
    int sum = 0;
    for (auto& j : jobs) {
        sum += j->wait();
    }
    EXPECT_EQ(sum, 28);
    sgcl::async::blocking_pool::stop();
}

TEST(Blocking_Tests, TheWorkersAreNotTaken) {
    static std::atomic<int> ticks = {0};
    static int at_once = 4;
    ticks = 0;
    at_once = (int)std::min(100u, sgcl::async::blocking_pool::max_threads());
    std::atomic<bool> stop = {false};
    auto tick = sgcl::async::spawn(ticker(ticks, stop));
    most_sleeping = 0;
    // 100 blocking waits at once: more than the workers; let go once all of
    // them (or the pool's cap) have blocked at the same time and the ticker
    // has ticked five times, so that the pool's growth to them is a fact
    // and not the outcome of 50 ms sleeps against the threads' starts
    auto t = sgcl::async::spawn(sleeps(100, [] { return most_sleeping.load() >= at_once && ticks.load() >= 5; }));
    EXPECT_EQ(t.wait(), 99 * 100 / 2);
    // the waits ran in parallel, not one after another: counted, not timed
    // (RULES, tests under load; at least 4 of 50 ms sleeps before):
    // one after another is 1 at once
    EXPECT_GE(most_sleeping.load(), at_once);
    auto st = sgcl::async::blocking_pool::get_statistics();
    EXPECT_GE(st.threads, std::min(100u, sgcl::async::blocking_pool::max_threads()));   // grown to the jobs, or the cap; parked now
    stop = true;
    tick.wait();
    EXPECT_GE(ticks.load(), 5);                              // the ticker ran on the workers meanwhile
    sgcl::async::scheduler::stop();
}

TEST(Blocking_Tests, ThePoolGrowsAndIdlesOut) {
    sgcl::async::blocking_pool::set_idle_time(50ms);
    EXPECT_EQ(sgcl::async::blocking_pool::idle_time(), 50ms);
    // the jobs held until the test lets them go, so that none is done (and
    // its thread idle for the next) before all are started: a 20 ms job of
    // before ended first when the spawns were slow
    static std::atomic<bool> go_on;
    static std::atomic<int> running;
    go_on = false;
    running = 0;
    sgcl::vector<sgcl::async::blocking_task<int>> jobs;   // on the stack: a container of the library (a tracked word each)
    for (int i = 0; i < 8; ++i) {
        jobs.push_back(sgcl::async::spawn_blocking([i] {
            ++running;
            (void)test_wait::eventually([] { return go_on.load(); });
            return i;
        }));
    }
    // The pool grew to the jobs: waited for, as the fact it is (RULES,
    // tests under load; pitfall 18). Each job holds its thread until the
    // test lets it go and the pool never runs a job on a busy thread (its
    // README: a job that finds no thread idle and none looking starts one;
    // the last looker that takes a job while more are queued wakes or
    // starts one for them), so once the eight run at once, eight threads
    // run them and none of those is idle. Exactly eight is not promised:
    // a thread counts from its start and looks only once it runs, so a
    // burst of submits starts one each, and a started thread that finds
    // its jobs taken, or one started for the jobs a looker left, parks at
    // once (the README's burst case; 9 under the address sanitizer, where
    // a thread starts slowly: the probe of 2026-10-25). The count right
    // after the spawns is not a fact either: a job may still be queued
    // with its thread on the way
    EXPECT_TRUE(test_wait::eventually([] { return running.load() == 8; }));
    auto st = sgcl::async::blocking_pool::get_statistics();
    EXPECT_GE(st.threads, 8u);                               // one per job running, at least
    EXPECT_LE(st.threads, sgcl::async::blocking_pool::max_threads());
    EXPECT_GE(st.threads - st.idle, 8u);                     // the eight on threads of their own, none of them idle
    EXPECT_EQ(st.queued, 0u);
    go_on = true;
    int sum = 0;
    for (auto& j : jobs) {
        sum += j.wait();
    }
    EXPECT_EQ(sum, 28);
    sgcl::async::blocking_pool::wait_idle();
    // parked: a thread counts itself idle a moment after its job's end, and
    // with the eight let go at once the last may not have yet (seen once in
    // a run beside other programs: 7 of 8). Every thread there is parks (a
    // ninth, above, parked before the eight), and one parked past the idle
    // time is gone and counted no more: the condition is that every thread
    // counted is parked, which holds from the last park on, through the
    // exits, to none (the old "idle == 8" held at no instant when a thread
    // exited before the last one parked, or a ninth parked beside them:
    // 90 s of waiting, then 0 threads, under the address sanitizer)
    EXPECT_TRUE(test_wait::eventually([] {
        auto s = sgcl::async::blocking_pool::get_statistics();
        return s.idle == s.threads;
    }));
    st = sgcl::async::blocking_pool::get_statistics();
    EXPECT_EQ(st.idle, st.threads);                          // parked, all of them that are left
    EXPECT_EQ(st.queued, 0u);
    // past the idle time, waited for and not slept for (200 ms before)
    EXPECT_TRUE(test_wait::eventually([] { return sgcl::async::blocking_pool::get_statistics().threads == 0; }));   // gone
    // a job after the exit starts a thread again, and an idle thread is reused
    EXPECT_EQ(sgcl::async::spawn_blocking([] { return 1; }).wait(), 1);
    sgcl::async::blocking_pool::wait_idle();                        // the thread parked (a join returns at the set, before the park)
    EXPECT_EQ(sgcl::async::spawn_blocking([] { return 2; }).wait(), 2);
    st = sgcl::async::blocking_pool::get_statistics();
    EXPECT_EQ(st.threads, 1u);
    restore_idle_time();
    sgcl::async::blocking_pool::stop();
}

TEST(Blocking_Tests, StoppedAndRestarted) {
    std::atomic<int> ran = {0};
    for (int i = 0; i < 4; ++i) {
        sgcl::async::spawn_blocking([&] {
            std::this_thread::sleep_for(10ms);
            ++ran;
        });                                                  // the handle dropped: the job runs all the same
    }
    sgcl::async::blocking_pool::stop();                             // the jobs queued run to the end first
    EXPECT_EQ(ran.load(), 4);
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);
    sgcl::async::blocking_pool::stop();                             // twice is nothing
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        co_return co_await sgcl::async::spawn_blocking([] { return 3; });   // the pool started again
    }());
    EXPECT_EQ(t.wait(), 3);
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 1u);
    sgcl::async::scheduler::stop();
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 0u);
}

// A thread of the pool that cannot be started (the test hook refuses it,
// and the start throws what std::thread throws then): with no thread to run the job, spawn_blocking
// throws, the job never runs and nothing of it is left behind (no entry
// stop() would wait for, no job wait_idle() would wait for); with a thread
// running, the pool does not grow and the job waits for that thread
TEST(Blocking_Tests, AThreadThatCannotStartLeavesNothingBehind) {
    sgcl::async::blocking_pool::stop();
    sgcl::async::detail::blocking_start_test_hook.store([]() noexcept {
        return true;   // refused: the start throws what std::thread throws
    });
    std::atomic<bool> ran = {false};
    EXPECT_THROW((void)sgcl::async::spawn_blocking([&] { ran = true; }), std::system_error);
    auto st = sgcl::async::blocking_pool::get_statistics();
    EXPECT_EQ(st.threads, 0u);                               // no entry without a thread
    sgcl::async::detail::blocking_start_test_hook.store(nullptr);
    ASSERT_EQ(st.threads, 0u);                               // (an entry left would hang the stop below)
    sgcl::async::blocking_pool::wait_idle();                 // the job that could not run is owed to nobody
    sgcl::async::blocking_pool::stop();
    EXPECT_EQ(sgcl::async::spawn_blocking([] { return 7; }).wait(), 7);
    EXPECT_FALSE(ran.load());                                // never run, not even by the next thread
    // a thread running: the job waits for it instead of failing
    sgcl::async::blocking_pool::wait_idle();                 // the thread of 7 parked: the next job is its
    std::atomic<bool> release = {false};
    auto first = sgcl::async::spawn_blocking([&] {
        while (!release.load()) {
            std::this_thread::sleep_for(1ms);
        }
        return 1;
    });
    sgcl::async::detail::blocking_start_test_hook.store([]() noexcept {
        return true;   // refused: the start throws what std::thread throws
    });
    auto second = sgcl::async::spawn_blocking([] { return 2; });
    sgcl::async::detail::blocking_start_test_hook.store(nullptr);
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 1u);
    release = true;
    EXPECT_EQ(first.wait() + second.wait(), 3);
    sgcl::async::blocking_pool::stop();
}

namespace {
    // The pool's start refused, as std::thread refuses one in a process at
    // its limit of threads (the pool's test hook), and counted; while
    // `refusing` is set only, for the scenario of many submitters
    std::atomic<int> pool_refusals = {0};
    std::atomic<bool> refusing = {false};

    bool refuse_pool_start() noexcept {
        pool_refusals.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    bool refuse_pool_start_while_refusing() noexcept {
        return refusing.load() && refuse_pool_start();
    }

    // The hook cleared on every way out of a test, a failed ASSERT's included
    struct ClearedPoolHook {
        ClearedPoolHook() = default;
        ClearedPoolHook(const ClearedPoolHook&) = delete;

        ~ClearedPoolHook() {
            sgcl::async::detail::blocking_start_test_hook.store(nullptr);
            refusing = false;
        }
    };

    // What a dropped job's closure holds by a tracked_ptr: its destructor,
    // run by the sweep, counts on the test's flag
    struct Captured {
        explicit Captured(std::atomic<int>* f) noexcept
        : gone(f) {
        }

        ~Captured() {
            gone->fetch_add(1);
        }

        std::atomic<int>* gone;
    };

    // n submits whose start the pool refuses, each closure holding an
    // EndMark and an object of its own; in a frame of its own, so that
    // nothing of the jobs stays in the test's frame
    SGCL_NOINLINE int refused_submits(int n, std::atomic<int>* ended, std::atomic<int>* gone) {
        int threw = 0;
        for (int i = 0; i < n; ++i) {
            tracked_ptr<Captured> held = make_tracked<Captured>(gone);
            try {
                (void)sgcl::async::spawn_blocking([m = EndMark(ended), held] { return m.flag != nullptr && held != nullptr; });
            } catch (const std::system_error&) {
                ++threw;
            }
        }
        return threw;
    }
}

// DESIGN 1500 (the review of package 1495, L1): a job whose start the system
// refused is dropped by its submit. It stayed linked in the pool's queue,
// marked, until a pop passed it by, and a pool with no thread makes no pop:
// n refused starts held n jobs, with what their closures captured (the
// old code fails both counts below at n and at 4n). Now the drop unlinks it: after n refused starts and after 4n, every closure has ended
// in its job's sweep and every object a closure held is collected
TEST(Blocking_Tests, JobsWhoseStartWasRefusedAreLetGoOf) {
    ClearedPoolHook cleared;
    for (int n : {16, 64}) {
        sgcl::async::blocking_pool::stop();   // no thread: every submit has to start one
        pool_refusals = 0;
        sgcl::async::detail::blocking_start_test_hook.store(&refuse_pool_start);
        std::atomic<int> ended = {0};
        std::atomic<int> gone = {0};
        int threw = 0;
        off_frame([&] { threw = refused_submits(n, &ended, &gone); });
        sgcl::async::detail::blocking_start_test_hook.store(nullptr);
        settle();
        EXPECT_EQ(threw, n) << "n " << n;
        EXPECT_EQ(pool_refusals.load(), n) << "n " << n;
        EXPECT_EQ(ended.load(), n) << "n " << n << ": closures of dropped jobs still held (by the pool's queue)";
        EXPECT_EQ(gone.load(), n) << "n " << n << ": objects the dropped jobs captured still reachable";
        EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().queued, 0u);
    }
    EXPECT_EQ(sgcl::async::spawn_blocking([] { return 5; }).wait(), 5);   // the pool starts again, its queue right
    sgcl::async::blocking_pool::wait_idle();
    sgcl::async::blocking_pool::stop();
}

// RULES 7 "Concurrent algorithms" for the pool's queue (DESIGN 1500): more
// submitters than cores and than the pool's cap, every one submitting and
// waiting while another thread empties the pool and refuses its starts and
// allows them in turn. Every submit either throws (refused, its job never
// run) or runs its job once with the right result; at the end nothing is
// queued or running, and every closure has ended, the refused ones' in
// their jobs' sweeps
TEST(Blocking_Tests, ManySubmittersWhileStartsAreRefusedAndAllowedInTurn) {
    ClearedPoolHook cleared;
    struct Restore {
        ~Restore() {
            sgcl::async::blocking_pool::set_threads(0);   // the default cap again, as the other tests leave it
            restore_idle_time();
        }
    } restore;
    constexpr unsigned Cap = 4;
    constexpr int Rounds = 150;
    sgcl::async::blocking_pool::stop();
    sgcl::async::blocking_pool::set_threads(Cap);
    sgcl::async::blocking_pool::set_idle_time(std::chrono::milliseconds(1));   // threads leave at once: starts keep coming
    const unsigned submitters = std::max(std::thread::hardware_concurrency(), Cap) + 4;
    std::atomic<int> ended = {0};
    std::atomic<int> ran = {0};
    std::atomic<int> refused = {0};
    std::atomic<int> wrong = {0};
    std::atomic<unsigned> finished = {0};
    pool_refusals = 0;
    sgcl::async::detail::blocking_start_test_hook.store(&refuse_pool_start_while_refusing);
    std::thread toggler([&] {
        while (finished.load() < submitters) {
            refusing = true;
            sgcl::async::blocking_pool::stop();   // the pool emptied: the next submit has to start a thread
            std::this_thread::sleep_for(1ms);
            refusing = false;
            std::this_thread::sleep_for(1ms);
        }
    });
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < submitters; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < Rounds; ++i) {
                const int v = int(t) * Rounds + i;
                try {
                    auto job = sgcl::async::spawn_blocking([m = EndMark(&ended), v, &ran] {
                        ran.fetch_add(1);
                        return m.flag != nullptr ? v : -1;
                    });
                    if (job.wait() != v) {
                        wrong.fetch_add(1);
                    }
                } catch (const std::system_error&) {
                    refused.fetch_add(1);
                }
            }
            finished.fetch_add(1);
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    toggler.join();
    sgcl::async::detail::blocking_start_test_hook.store(nullptr);
    sgcl::async::blocking_pool::wait_idle();
    const int total = int(submitters) * Rounds;
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(ran.load() + refused.load(), total) << "a job ran twice, or a refused one ran";
    EXPECT_LE(refused.load(), pool_refusals.load());
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().queued, 0u);
    settle();
    EXPECT_EQ(ended.load(), total) << "a closure left held";
    std::printf("submitters %u, jobs %d, ran %d, refused %d, starts refused %d\n", submitters, total, ran.load(), refused.load(), pool_refusals.load());
    sgcl::async::blocking_pool::stop();
}

TEST(Blocking_Tests, ManyQuickJobs) {
    std::atomic<int> count = {0};
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < 8; ++i) {
        tasks.push_back(sgcl::async::spawn([](std::atomic<int>& count) -> sgcl::async::task<> {
            for (int k = 0; k < 200; ++k) {
                co_await sgcl::async::spawn_blocking([&] { ++count; });
            }
        }(count)));
    }
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(count.load(), 1600);
    EXPECT_LE(sgcl::async::blocking_pool::get_statistics().threads, sgcl::async::blocking_pool::max_threads());
    sgcl::async::scheduler::stop();
}

namespace {
    // A submitter: 64 jobs at once, then awaited, `rounds` times
    sgcl::async::task<long> blocking_rounds(long rounds) {
        long s = 0;
        sgcl::vector<sgcl::async::blocking_task<int>> jobs;   // in the task's frame: a container of the library (a tracked word each)
        jobs.reserve(64);
        for (long r = 0; r < rounds; ++r) {
            for (int i = 0; i < 64; ++i) {
                jobs.push_back(sgcl::async::spawn_blocking([i] { return i; }));
            }
            for (auto& j : jobs) {
                s += co_await j;
            }
            jobs.clear();
        }
        co_return s;
    }

    // k submitters at once on the workers, `rounds` rounds of 64 jobs in all
    long blocking_submitters(unsigned k, long rounds) {
        sgcl::vector<sgcl::async::task<long>> submitters;
        for (unsigned t = 0; t < k; ++t) {
            submitters.push_back(sgcl::async::spawn(blocking_rounds(rounds / k)));
        }
        long s = 0;
        for (auto& t : submitters) {
            s += t.wait();
        }
        return s;
    }

    // One side of the measure on a thread of its own, waited for within a
    // net: its sum and its wall time, or nothing when it missed the net.
    // Plain data comes back (pitfall 11); a side that missed is left
    // running, its state left to it (the test has failed)
    struct SubmittersRun {
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        long sum = 0;
    };

    std::optional<std::pair<long, double>> blocking_submitters_within(unsigned k, long rounds, std::chrono::seconds net) {
        auto* run = new SubmittersRun;
        const auto t0 = std::chrono::steady_clock::now();
        std::thread side([run, k, rounds] {
            const long s = blocking_submitters(k, rounds);
            std::lock_guard g(run->m);
            run->sum = s;
            run->done = true;
            run->cv.notify_one();
        });
        bool ended;
        {
            std::unique_lock l(run->m);
            ended = run->cv.wait_for(l, net, [&] { return run->done; });
        }
        if (!ended) {
            side.detach();   // never ended: run stays with it, deliberately not freed
            return std::nullopt;
        }
        side.join();
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const long s = run->sum;
        delete run;
        return std::pair{s, wall};
    }
}

// As many submitters as workers, 64 jobs each at once: past the cap, the
// pool's threads and the submitters outnumber the cores, and the queue's
// lock is held now and then by a thread taken off its processor. The CPU
// time of the process (every thread's) per job stays near one submitter's:
// the lock's waiters spin a bounded while, then park (sgcl::detail::ParkLock). The
// exchange loop it replaced only paused: its waiters burned whole quanta
// while the holder was off the processor (DESIGN 1120). CPU time, not
// instructions: a waiter's pauses (isb) retire few instructions for the
// time they hold the core, and the old lock's ratio by instructions was
// 1.0 to 1.2. The same jobs on both sides, the ratio of one run, the best
// of three (RULES 7, tests under load; the figures printed with
// SGCL_LINEARITY_VERBOSE). Measured at 24 workers, load 44-50: the park
// 0.64 to 1.03; the old lock 2.9 to 18.3 an attempt, its best of three
// 2.9 to 7.6, failing 3 of 3. At load 59 the park 0.64 to 0.90 an attempt,
// one submitter 51 to 88 ms of wall time, 24 submitters 22 to 36 ms
// (DESIGN 1431). The address and the undefined behaviour sanitizers double
// the bound, not measured.
//
// Under the thread sanitizer the ratio means nothing and is printed, not
// asserted (DESIGN 1431): its runtime serializes every atomic access to a
// word through a lock of its own, and the many side's 24 submitters wait
// there on the same words, the channel that signals a job's end, the
// queue's lock, the workers' looks for work (a sample of the many side:
// the channel's waiter queue and its tracked words 17.6 %, the job's
// publish into the channel 16.6 %, the queue's push and pop 7.3 % and
// 7.0 %, the lock's waits 8.7 % in all, the workers' looks 9.1 %). The
// fewer other threads the machine runs, the more submitters wait there at
// once: an attempt's ratio
// 17.9 to 48.3 at load 8-11 (one submitter 1.2 to 2.0 s of CPU in 0.56 to
// 0.96 s, 24 submitters 36.6 to 62.1 s of CPU in 3.4 to 4.6 s), 2.8 to 7.0
// beside 24 busy processes of the test's own at load 12-44 (many side 1.6
// to 2.1 s of wall time), 2.1 to 78.5 over the runs of 2026-11-15, with
// the workers' spin or without it. DESIGN 1120's 1.85 to 2.50 were taken
// in the sanitizer's unoptimized build, which DESIGN 1128 replaced by -O1
// the same day; the bound of 5 never held at -O1 (1120's own tree there:
// 21.5 to 46.2, failing 3 of 3). There the test asserts the sums and that
// each side ends within its net of 60 s, 13 times the longest side seen
// (4.6 s): the old exchange loop, which never ended under this sanitizer,
// fails it, as it fails GoBlocking_Tests.ManyAtOncePastTheCap
TEST(Blocking_Tests, ManySubmittersPastTheCapCostNoMoreProcessorPerJobThanOne) {
    ASSERT_GE(linearity::process_cpu_seconds(), 0) << "needs the process's CPU time";   // -1 where the system has no such clock: the ratio would be 0 and prove nothing; first, before the warm-up starts the workers and the pool
#if defined(SANITIZER_SLOWDOWN_TSAN)
    constexpr bool asserted = false;   // the ratio printed, each attempt run
#else
    constexpr bool asserted = true;
#endif
    const double bound = sanitizer::slowdown > 1 ? 5.0 : 2.5;
    const unsigned k = std::max(2u, sgcl::async::scheduler::workers());
    const long rounds = long(k) * 32;   // 64 * 32 jobs a submitter, past the cap of max(64, 4 x the cores) from two on
    const std::chrono::seconds net(60);
    blocking_submitters(k, long(k) * 2);   // the pool at its cap, the workers started
    double best = 1e300;
    for (int attempt = 0; attempt < 3 && (!asserted || best > bound); ++attempt) {
        const double c0 = linearity::process_cpu_seconds();
        const auto one = blocking_submitters_within(1, rounds, net);
        const double c1 = linearity::process_cpu_seconds();
        const auto many = one ? blocking_submitters_within(k, rounds, net) : std::nullopt;
        const double c2 = linearity::process_cpu_seconds();
        ASSERT_TRUE(one) << "one submitter's " << rounds * 64 << " jobs did not end within " << net.count() << " s";
        ASSERT_TRUE(many) << k << " submitters' " << rounds * 64 << " jobs did not end within " << net.count() << " s";
        EXPECT_EQ(one->first, rounds * 2016);   // 0 + 1 + ... + 63 a round
        EXPECT_EQ(many->first, rounds * 2016);
        const double ratio = (c2 - c1) / std::max(c1 - c0, 1e-3);
        linearity::report("one submitter " + std::to_string(c1 - c0) + " s of CPU in " + std::to_string(one->second) +
                          " s, " + std::to_string(k) + " submitters " + std::to_string(c2 - c1) + " s in " +
                          std::to_string(many->second) + " s: ratio " + std::to_string(ratio));
        best = std::min(best, ratio);
    }
    if (asserted) {
        EXPECT_LE(best, bound);
    }
    sgcl::async::scheduler::stop();
}

// A job of the pool waits for a task that sleeps: scheduler::stop() returns
// once the task's timer fires and the job ends. The stop joined the timer
// thread before it stopped the pool, which waits for its jobs: the task's
// timer never fired, the job never ended, and the stop never returned
TEST(Blocking_Tests, AStopWaitsForAJobThatWaitsOnATasksTimer) {
    sgcl::async::channel<int> ch(1);
    auto job = sgcl::async::spawn_blocking([ch] {
        return ch.receive().wait().value_or(-1);
    });
    auto t = sgcl::async::spawn([](sgcl::async::channel<int> ch) -> sgcl::async::task<> {
        co_await sgcl::async::sleep(200ms);
        (void)co_await ch.send(7);
    }(ch));
    std::this_thread::sleep_for(20ms);   // the task asleep on its timer, the job waiting on the channel
    std::atomic<bool> stopped = false;
    std::thread stopping([&] {
        sgcl::async::scheduler::stop();
        stopped = true;
    });
    (void)test_wait::eventually([&] { return stopped.load(); });
    if (!stopped.load()) {
        stopping.detach();   // hung for good: left behind, the test fails
        FAIL() << "scheduler::stop() waited for a job that waited for a timer the stop had joined";
    }
    stopping.join();
    EXPECT_EQ(job.wait(), 7);
    EXPECT_TRUE(t.done());
    sgcl::async::scheduler::stop();
}

// DESIGN 687: a thread of the pool that ran its jobs looks for more before
// it parks, and a submit that sees it looking wakes nobody. Two jobs
// submitted back to back while the only free thread spins: the first
// blocks until the second has run, so the second must not wait behind it.
// The submits saw a looker and woke nobody; the looker that took the first
// job was the last one with the second still queued, and it woke (or
// started) a thread for it. Without that the second job waits for a thread
// that never comes and the first one for the hang net. Many rounds, since
// the spinner may take the first job before the second is queued (then the
// second's submit sees no looker and wakes a thread itself)
TEST(Blocking_Tests, AJobQueuedBehindABusyThreadIsTakenByAnother) {
    sgcl::async::scheduler::set_worker_spin(20us);   // the default: the pool's threads spin as the workers do
    std::atomic<int> rounds = {0};
    std::atomic<bool> hung = {false};
    for (int r = 0; r < 2000 && !hung.load(); ++r) {
        (void)sgcl::async::spawn_blocking([] {}).wait();   // a thread of the pool free and looking (it ran a job just now)
        std::atomic<bool> second_ran = {false};
        auto first = sgcl::async::spawn_blocking([&] {
            if (!test_wait::eventually([&] { return second_ran.load(); })) {
                hung = true;   // the second job waited behind this one
            }
        });
        auto second = sgcl::async::spawn_blocking([&] { second_ran = true; });
        second.wait();
        first.wait();
        ++rounds;
    }
    EXPECT_FALSE(hung.load());
    EXPECT_EQ(rounds.load(), 2000);
    sgcl::async::scheduler::stop();
}

// A submit made while the only thread of the pool goes from its look at the
// queue to its park (no spin: set_worker_spin(0)) is seen by the look or
// wakes the thread: every round trip ends. A thread of the test makes them
// and the test waits for its count, so that a lost wake fails the test at
// the hang net instead of hanging it
TEST(Blocking_Tests, ASubmitAsTheThreadParksIsRun) {
    sgcl::async::scheduler::set_worker_spin(0us);
    sgcl::async::blocking_pool::set_threads(1);   // the one thread: its park and the next submit race every round
    std::atomic<int> done = {0};
    std::thread caller([&] {
        for (int i = 0; i < 20000; ++i) {
            if (sgcl::async::spawn_blocking([i] { return i; }).wait() != i) {
                return;
            }
            ++done;
        }
    });
    const bool all = test_wait::eventually([&] { return done.load() == 20000; });
    if (!all) {
        caller.detach();   // hung for good: left behind, the test fails
        FAIL() << "a round trip of the pool never ended: " << done.load() << " of 20000";
    }
    caller.join();
    sgcl::async::blocking_pool::set_threads(0);
    sgcl::async::scheduler::set_worker_spin(20us);
    sgcl::async::scheduler::stop();
}

// wait() and result() on a thread spin the runtime's window on the job's
// end before they block: a job that ends within it, one that ends long
// after it (the kernel's wait), one that throws after it, a job that ended
// before the call (no spin), and a window of zero (straight to the wait)
TEST(Blocking_Tests, AThreadsWaitSpinsThenBlocks) {
    for (auto spin : {20us, 0us}) {
        sgcl::async::scheduler::set_worker_spin(spin);
        EXPECT_EQ(sgcl::async::spawn_blocking([] { return 1; }).wait(), 1);
        EXPECT_EQ(sgcl::async::spawn_blocking([] {
            std::this_thread::sleep_for(30ms);   // far past the window: the waiter blocks in the kernel
            return 2;
        }).wait(), 2);
        EXPECT_EQ(sgcl::async::spawn_blocking([] {
            std::this_thread::sleep_for(30ms);
            return 3;
        }).result(), 3);
        EXPECT_THROW(sgcl::async::spawn_blocking([]() -> int {
            std::this_thread::sleep_for(30ms);
            throw std::range_error("late");
        }).wait(), std::range_error);
        auto ended = sgcl::async::spawn_blocking([] { return 4; });
        (void)sgcl::async::select(ended.on_done([] {})).wait();
        EXPECT_TRUE(ended.done());
        EXPECT_EQ(ended.wait(), 4);   // ended before the call: read at once
        auto nothing = sgcl::async::spawn_blocking([] { std::this_thread::sleep_for(30ms); });
        nothing.wait();
        EXPECT_TRUE(nothing.done());
    }
    sgcl::async::scheduler::set_worker_spin(20us);
    sgcl::async::scheduler::stop();
}

// wait_idle() and the statistics with the counts the queue keeps: jobs
// queued at the cap, then running, then none; wait_idle returns once the
// last of them ended, a thread spinning or not
TEST(Blocking_Tests, TheCountsOfQueuedAndRunningJobs) {
    sgcl::async::blocking_pool::set_threads(2);
    std::atomic<bool> release = {false};
    std::atomic<int> ran = {0};
    std::vector<sgcl::box<sgcl::async::blocking_task<void>>> jobs;
    for (int i = 0; i < 6; ++i) {
        jobs.push_back(sgcl::box(sgcl::async::spawn_blocking([&] {
            (void)test_wait::eventually([&] { return release.load(); });
            ++ran;
        })));
    }
    EXPECT_TRUE(test_wait::eventually([] { return sgcl::async::blocking_pool::get_statistics().queued == 4; }));   // two running at the cap, four waiting
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().threads, 2u);
    release = true;
    sgcl::async::blocking_pool::wait_idle();
    EXPECT_EQ(ran.load(), 6);
    EXPECT_EQ(sgcl::async::blocking_pool::get_statistics().queued, 0u);
    for (auto& j : jobs) {
        EXPECT_TRUE(j->done());
    }
    sgcl::async::blocking_pool::wait_idle();   // nothing pending: at once
    sgcl::async::blocking_pool::set_threads(0);
    sgcl::async::scheduler::stop();
}

// DESIGN 815, 855: a task the pool wakes goes back to the worker that ran
// it last while that worker looks, else to another worker that looks, else
// to the global queue (Scheduler::_hand_to_looker, every wake from a thread
// outside the pool): every resume is
// on a worker with its job's value, eight tasks at once (some workers
// looking, some running), a job that throws, and a task on a strand and
// one on an executor, whose frames go to their own queues as before
namespace {
    sgcl::async::task<long> awaits_jobs(int n, int base) {
        long sum = 0;
        for (int i = 0; i < n; ++i) {
            const int v = co_await sgcl::async::spawn_blocking([i, base] { return base + i; });
            if (!sgcl::async::scheduler::on_worker()) {
                co_return -1;
            }
            if (v != base + i) {
                co_return -2;
            }
            sum += v;
        }
        co_return sum;
    }

    sgcl::async::task<int> throws_through(int n) {
        int caught = 0;
        for (int i = 0; i < n; ++i) {
            try {
                (void)co_await sgcl::async::spawn_blocking([i]() -> int { throw std::runtime_error(std::to_string(i)); });
            } catch (const std::runtime_error& e) {
                caught += e.what() == std::to_string(i) && sgcl::async::scheduler::on_worker();
            }
        }
        co_return caught;
    }

    sgcl::async::task<int> awaits_on_strand(sgcl::async::strand& s, int n) {
        co_await sgcl::async::on(s);
        int ok = 0;
        for (int i = 0; i < n; ++i) {
            const int v = co_await sgcl::async::spawn_blocking([i] { return i; });
            ok += v == i && s.busy() && sgcl::async::scheduler::on_worker();   // resumed in the strand's turn, on a worker
        }
        co_await sgcl::async::on_workers();
        co_return ok;
    }

    sgcl::async::task<int> awaits_on_executor(int n, std::thread::id id) {
        int ok = 0;
        for (int i = 0; i < n; ++i) {
            const int v = co_await sgcl::async::spawn_blocking([i] { return i; });
            ok += v == i && std::this_thread::get_id() == id;   // resumed on the executor's thread
        }
        co_return ok;
    }
}

TEST(Blocking_Tests, ATaskThePoolWakesGoesOnWhereItRan) {
    std::vector<sgcl::async::task<long>> tasks;
    for (int k = 0; k < 8; ++k) {
        tasks.push_back(sgcl::async::spawn(awaits_jobs(500, k * 1000)));
    }
    for (int k = 0; k < 8; ++k) {
        EXPECT_EQ(tasks[k].wait(), 500L * k * 1000 + 499L * 500 / 2);   // the sum of base + i over i < 500
    }
    EXPECT_EQ(sgcl::async::spawn(throws_through(200)).wait(), 200);
    sgcl::async::strand s;
    EXPECT_EQ(sgcl::async::spawn(awaits_on_strand(s, 200)).wait(), 200);
    sgcl::async::executor ex;
    EXPECT_EQ(ex.run(awaits_on_executor(200, std::this_thread::get_id())), 200);
    sgcl::async::scheduler::stop();
}

// A stop requested while the job runs stops nothing of the hand-off: the
// co_await of a job is no cancellation point (RULES 3.10: a stop reaches a
// job only through a token its function reads), so the task gets the
// value the function returned after it saw the stop
TEST(Blocking_Tests, AStopDuringTheHandOffLeavesTheJobsResult) {
    sgcl::async::stop_source source;
    std::atomic<bool> started = {false};
    auto t = sgcl::async::spawn([](sgcl::async::stop_token token, std::atomic<bool>& started) -> sgcl::async::task<int> {
        const int v = co_await sgcl::async::spawn_blocking([token, &started] {
            started = true;
            return test_wait::eventually([&] { return token.stop_requested(); }) ? 7 : 0;
        });
        co_return v + (token.stop_requested() ? 10 : 0);
    }(source.token(), started));
    EXPECT_TRUE(test_wait::eventually([&] { return started.load(); }));
    source.request_stop();
    EXPECT_EQ(t.wait(), 17);
    sgcl::async::scheduler::stop();
}

// A task gone before its job ends (it dropped the handle and returned) and
// a task let go of (go) that its job wakes: once both jobs ran and the
// thread parked, nothing of them is kept, neither by the parked thread nor
// by a worker's inbox the wake went through
TEST(Blocking_Tests, ATaskGoneBeforeItsJobLeavesNothingToTheParkedThread) {
    settle();
    const int before = Node::alive.load();
    std::atomic<bool> release = {false};
    std::atomic<int> done = {0};
    off_frame([&] {
        sgcl::async::spawn([](std::atomic<bool>& release, std::atomic<int>& done) -> sgcl::async::task<> {
            sgcl::tracked_ptr node = sgcl::make_tracked<Node>(1);
            (void)sgcl::async::spawn_blocking([node, &release, &done] {
                (void)test_wait::eventually([&] { return release.load(); });
                done += node->value;
            });   // the handle dropped: the job runs on after the task
            co_return;
        }(release, done)).wait();
        sgcl::async::go([](std::atomic<bool>& release, std::atomic<int>& done) -> sgcl::async::task<> {
            sgcl::tracked_ptr node = sgcl::make_tracked<Node>(2);
            const int v = co_await sgcl::async::spawn_blocking([node, &release] {
                (void)test_wait::eventually([&] { return release.load(); });
                return node->value;
            });
            done += v;
        }(release, done));
    });
    release = true;
    EXPECT_TRUE(test_wait::eventually([&] { return done.load() == 3; }));
    EXPECT_TRUE(test_wait::eventually([] {
        auto st = sgcl::async::blocking_pool::get_statistics();
        return st.threads > 0 && st.idle == st.threads && st.queued == 0;
    }));
    settle();
    EXPECT_EQ(Node::alive.load(), before);   // both nodes gone with their jobs and frames
    sgcl::async::scheduler::stop();
}

namespace {
    std::atomic<int> workers_refused = {0};

    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook), and counted
    bool refuse_worker(unsigned) noexcept {
        ++workers_refused;
        return true;   // refused: the start throws what std::thread throws
    }

    // The hook cleared on every way out of a test, a failed ASSERT's included
    struct RefuseWorkers {
        RefuseWorkers() {
            workers_refused = 0;
            sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker);
        }

        ~RefuseWorkers() {
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
        }
    };
}

// A job whose end wakes its task where the workers are stopped and their
// start is refused (std::thread's std::system_error): the wake throws
// nothing (publish() is a noexcept step, where a throw ended the program:
// tests_io of the stage close of 1103, a job a task submitted between
// scheduler::stop()'s stop of the pool and its stop of the workers, which
// a thread of the pool ended once the workers were gone), and the task,
// queued, gets the job's value at their next start. The job runs on this
// thread through run(), the pool's two steps compute() and publish(): a
// thread of the pool reaches that moment only by that race. The workers'
// start is refused from before their stop to after the look at the task:
// the hook stored after the stop and cleared before the look left two
// windows in which another thread of the process (a wake of an earlier
// test's task) could start them, the task then run and done (the review of
// DESIGN 1106; DESIGN 1146)
TEST(Blocking_Tests, AJobsEndWhereTheWorkersCannotStartQueuesItsTask) {
    auto seven = [] { return 7; };
    using Job = sgcl::async::detail::BlockingJobOf<decltype(seven), int>;
    sgcl::tracked_ptr<Job> job = sgcl::make_tracked<Job>(seven);
    job->result.link();   // as spawn_blocking does before the pool is given the job
    std::atomic<bool> awaiting = {false};
    auto t = sgcl::async::spawn([](sgcl::tracked_ptr<Job> job, std::atomic<bool>& awaiting) -> sgcl::async::task<int> {
        awaiting = true;
        co_return co_await job->result;
    }(job, awaiting));
    ASSERT_TRUE(test_wait::eventually([&] { return awaiting.load(); }));
    {
        RefuseWorkers refused;
        sgcl::async::scheduler::stop();   // the workers joined once the task's step ends: suspended in its co_await
        job->run();
        EXPECT_FALSE(t.done());
        EXPECT_GE(workers_refused.load(), 1) << "the job's end started nothing: the case was not reached";
    }
    (void)sgcl::async::scheduler::workers();
    EXPECT_EQ(t.wait(), 7);
    sgcl::async::scheduler::stop();
}
