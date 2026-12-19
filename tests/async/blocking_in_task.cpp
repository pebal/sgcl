//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A thread's waiting form called in a task (DESIGN 1234). Rule 1 of async: a
// task waits with co_await; a blocking call on a worker takes the worker
// from every other task, and in a pool of one worker a task that blocks on
// another task's step never ends. A build with assertions says so at the
// entry of every thread's form of the module, whether or not the call would
// wait: an operation's wait() (a channel's receive and send, a semaphore's
// acquire, a mutex's scoped_lock), a mutex's and a shared mutex's Lockable
// lock() and lock_shared() (so std::lock_guard over one), a condition
// variable's wait over a lock, a select's wait() (one with an otherwise case
// never waits and is not asserted), sleep's and sleep_until's wait(), a
// promise's, a blocking job's, a retry's and a flight's wait(), a range-for
// over a delay queue, an executor's run() and run_until(t), and a manual
// clock's advance() and run(t).
//
// The first four tests are the cases the design review's verification
// found hanging (one worker, the partner another task): on the code before
// the assertions each child holds its one worker for good, and the net
// below ends it with a line no regex here matches, so the test fails rather
// than hangs. The others call each form where it would not wait (a free
// lock, a value there, a zero sleep): on the code before they returned, and
// the death test failed with "failed to die". A build without assertions
// (NDEBUG) checks nothing: each test says so and is skipped. A thread that
// is no worker takes every form as before: the tests of the forms (named in
// the report of package 1234) cover it.
#include <tests/types.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace {
    using namespace std::chrono_literals;

#ifdef NDEBUG
    constexpr bool assertions = false;
#else
    constexpr bool assertions = true;
#endif

    // The child's start: one worker, and a net for a wait the assertion
    // does not end (the code before it): the child leaves after 20 s with a
    // line the death test's pattern does not match
    void one_worker_and_a_net() {
        std::thread([] {
            std::this_thread::sleep_for(20s);
            std::fputs("the task held the one worker: nothing asserted\n", stderr);
            std::_Exit(3);
        }).detach();
        async::scheduler::set_workers(1);
    }

    // A lock of the program's own, for a condition variable's thread form
    struct NoLock {
        void lock() {
        }
        void unlock() {
        }
    };
}

#define SGCL_SKIP_WITHOUT_ASSERTIONS() \
    if (!assertions) \
        GTEST_SKIP() << "a build without assertions (NDEBUG): the thread's forms assert nothing, as before"

// --- the four cases of the verification: the partner is another task ---

TEST(BlockingInTask_DeathTest, ALockGuardOfAMutexAnotherTaskHoldsAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::mutex m;
        async::event held;
        auto holder = async::spawn([m, held]() -> async::task<> {
            auto g = co_await m.scoped_lock();
            held.set();
            co_await async::sleep(20ms);
        });
        held.wait();
        auto taker = async::spawn([m]() -> async::task<int> {
            async::mutex held = m;   // the capture is const; std::lock_guard takes the mutex by reference
            std::lock_guard<async::mutex> g(held);
            co_return 1;
        });
        (void)taker.wait();
        holder.wait();
    }, "lock.. blocks the worker: co_await m.scoped_lock");
}

TEST(BlockingInTask_DeathTest, AReceiveWaitedForAnotherTasksSendAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::channel<int> ch(1);
        auto sender = async::spawn([ch]() -> async::task<> {
            co_await async::sleep(20ms);
            (void)co_await ch.send(1);
        });
        auto receiver = async::spawn([ch]() -> async::task<int> {
            co_return ch.receive().wait().value_or(0);
        });
        (void)receiver.wait();
        sender.wait();
    }, "blocks the worker: co_await the operation from a task");
}

TEST(BlockingInTask_DeathTest, ARendezvousSendWaitedForAnotherTasksReceiveAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::channel<int> ch;   // a rendezvous
        auto receiver = async::spawn([ch]() -> async::task<int> {
            co_await async::sleep(20ms);
            co_return (co_await ch.receive()).value_or(0);
        });
        auto sender = async::spawn([ch]() -> async::task<bool> {
            co_return ch.send(1).wait();
        });
        (void)sender.wait();
        (void)receiver.wait();
    }, "blocks the worker: co_await the operation from a task");
}

TEST(BlockingInTask_DeathTest, AnAcquireWaitedForAnotherTasksReleaseAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::semaphore sem(0);
        auto releaser = async::spawn([&sem]() -> async::task<> {
            co_await async::sleep(20ms);
            sem.release();
        });
        auto acquirer = async::spawn([&sem]() -> async::task<> {
            sem.acquire().wait();
            sem.release();
            co_return;
        });
        acquirer.wait();
        releaser.wait();
    }, "blocks the worker: co_await the operation from a task");
}

// --- at the entry: each form where it would not wait ---

TEST(BlockingInTask_DeathTest, AFreeMutexLockedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::mutex m;
        async::spawn([m]() -> async::task<> {
            async::mutex held = m;   // the capture is const; std::lock_guard takes the mutex by reference
            std::lock_guard<async::mutex> g(held);
            co_return;
        }).wait();
    }, "lock.. blocks the worker: co_await m.scoped_lock");
}

TEST(BlockingInTask_DeathTest, AReceiveOfAValueThereInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::channel<int> ch(1);
        (void)ch.try_send(7);
        (void)async::spawn([ch]() -> async::task<int> {
            co_return ch.receive().wait().value_or(0);
        }).wait();
    }, "blocks the worker: co_await the operation from a task");
}

TEST(BlockingInTask_DeathTest, ASharedMutexLockedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::shared_mutex sm;
        async::spawn([&sm]() -> async::task<> {
            sm.lock();
            sm.unlock();
            co_return;
        }).wait();
    }, "lock.. blocks the worker: co_await m.scoped_lock");
}

TEST(BlockingInTask_DeathTest, ASharedMutexLockedSharedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::shared_mutex sm;
        async::spawn([&sm]() -> async::task<> {
            sm.lock_shared();
            sm.unlock_shared();
            co_return;
        }).wait();
    }, "lock_shared.. blocks the worker: co_await m.scoped_lock_shared");
}

TEST(BlockingInTask_DeathTest, AConditionWaitOverALockInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::condition_variable cv;
        async::spawn([&cv]() -> async::task<> {
            NoLock l;
            cv.wait(l, [] { return true; });   // the predicate holds: no wait
            co_return;
        }).wait();
    }, "wait.lock, pred. blocks the worker");
}

TEST(BlockingInTask_DeathTest, AConditionWaitOverALockWithoutAPredicateInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::condition_variable cv;
        auto notifier = async::spawn([&cv]() -> async::task<> {
            co_await async::sleep(20ms);
            cv.notify_all();
        });
        async::spawn([&cv]() -> async::task<> {
            NoLock l;
            cv.wait(l);
            co_return;
        }).wait();
        notifier.wait();
    }, "wait.lock. blocks the worker");
}

TEST(BlockingInTask_DeathTest, ASelectWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::channel<int> ch(1);
        (void)ch.try_send(1);
        (void)async::spawn([ch]() -> async::task<size_t> {
            co_return async::select(ch.on_receive([](optional<int>) {})).wait();
        }).wait();
    }, "blocks the worker: co_await the select from a task");
}

// A select with an otherwise case never waits: no assertion, in a task too
TEST(BlockingInTask_Tests, ASelectWithAnOtherwiseCaseInATaskIsNotAsserted) {
    async::channel<int> ch(1);
    auto n = async::spawn([ch]() -> async::task<size_t> {
        co_return async::select(ch.on_receive([](optional<int>) {}), async::otherwise([] {})).wait();
    }).wait();
    EXPECT_EQ(n, 1u);
    async::scheduler::stop();
}

TEST(BlockingInTask_DeathTest, AZeroSleepWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::spawn([]() -> async::task<> {
            async::sleep(0ms).wait();
            co_return;
        }).wait();
    }, "blocks the worker: co_await sleep.d. from a task");
}

TEST(BlockingInTask_DeathTest, ASleepUntilAPastPointWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::spawn([]() -> async::task<> {
            async::sleep_until(sgcl::clock::now() - 1ms).wait();
            co_return;
        }).wait();
    }, "blocks the worker: co_await sleep_until.t. from a task");
}

TEST(BlockingInTask_DeathTest, ASetPromiseWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::promise<int> p;
        p.set_value(1);
        (void)async::spawn([p]() -> async::task<int> {
            co_return p.wait();
        }).wait();
    }, "blocks the worker: co_await the promise from a task");
}

TEST(BlockingInTask_DeathTest, ABlockingJobWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        (void)async::spawn([]() -> async::task<int> {
            co_return async::spawn_blocking([] { return 1; }).wait();
        }).wait();
    }, "blocks the worker: co_await the job from a task");
}

TEST(BlockingInTask_DeathTest, ARetryWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        (void)async::spawn([]() -> async::task<int> {
            co_return async::retry([] { return 1; }, async::retry_policy{}, [](const int&) { return false; }).wait();
        }).wait();
    }, "blocks the worker: co_await retry");
}

TEST(BlockingInTask_DeathTest, AFlightWaitedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::singleflight sf;
        (void)async::spawn([&sf]() -> async::task<int> {
            co_return sf.run("k", [] { return 1; }).wait();
        }).wait();
    }, "blocks the worker: co_await the flight from a task");
}

TEST(BlockingInTask_DeathTest, ARangeForOverADelayQueueInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::delay_queue<int> q;
        (void)q.insert(1, sgcl::clock::now());
        (void)async::spawn([q]() -> async::task<int> {
            for (int v : q) {
                co_return v;
            }
            co_return 0;
        }).wait();
    }, "a range-for over a delay queue blocks the worker");
}

TEST(BlockingInTask_DeathTest, AnExecutorRunInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::executor ex;
        async::spawn([&ex]() -> async::task<> {
            ex.run();
            co_return;
        }).wait();
    }, "blocks the worker: run an executor on a thread of its own");
}

TEST(BlockingInTask_DeathTest, AnExecutorRunUntilATaskDoneInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::executor ex;
        auto done = async::spawn([]() -> async::task<int> { co_return 1; });
        (void)done.wait();
        async::spawn([&ex, &done]() -> async::task<> {
            ex.run_until(done);   // done already: no wait
            co_return;
        }).wait();
    }, "run_until.t. blocks the worker");
}

TEST(BlockingInTask_DeathTest, AManualClockAdvancedInATaskAsserts) {
    SGCL_SKIP_WITHOUT_ASSERTIONS();
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        one_worker_and_a_net();
        async::manual_clock c;
        c.install();
        async::spawn([&c]() -> async::task<> {
            c.advance(1ms);
            co_return;
        }).wait();
    }, "advance.. blocks the worker, which it waits for");
}
