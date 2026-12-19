//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <coroutine>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    // An element whose move may throw: its channel's awaiter is not noexcept
    struct ThrowingMove {
        ThrowingMove() = default;
        ThrowingMove(ThrowingMove&&) noexcept(false) {}
        ThrowingMove& operator=(ThrowingMove&&) noexcept(false) { return *this; }
    };

    // Every layer of a receive and of a scoped_lock, from the call to the
    // awaiter: co_await (await_ready, await_suspend, await_resume) and wait()
    using AnyTask = std::coroutine_handle<sgcl::async::task<>::promise_type>;
    template<class C>
    constexpr bool receive_is_noexcept = noexcept(std::declval<C&>().receive().await_ready())
        && noexcept(std::declval<C&>().receive().await_suspend(std::declval<AnyTask>()))
        && noexcept(std::declval<C&>().receive().await_resume())
        && noexcept(std::declval<C&>().receive().wait());
    template<class C>
    constexpr bool receive_may_throw = !noexcept(std::declval<C&>().receive().await_ready())
        && !noexcept(std::declval<C&>().receive().await_suspend(std::declval<AnyTask>()))
        && !noexcept(std::declval<C&>().receive().await_resume())
        && !noexcept(std::declval<C&>().receive().wait());
}

TEST(Sync_Test, AMutexBetweenTasksAndThreads) {
    sgcl::async::mutex m;
    int shared = 0;                                        // guarded by m
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < 8; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::mutex& m, int& shared) -> sgcl::async::task<> {
            for (int k = 0; k < 1000; ++k) {
                auto guard = co_await m.scoped_lock();
                ++shared;
            }
        }(m, shared)));
    }
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&] {
            for (int k = 0; k < 1000; ++k) {
                std::lock_guard lock(m);                   // a Lockable
                ++shared;
            }
        });
    }
    for (auto& t : tasks) {
        t.wait();
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(shared, 12000);
    EXPECT_TRUE(m.try_lock());
    EXPECT_FALSE(m.try_lock());
    m.unlock();
    // scoped_lock and unlock by hand; a select case
    auto t = sgcl::async::spawn([](sgcl::async::mutex& m) -> sgcl::async::task<int> {
        (void)(co_await m.scoped_lock()).release();
        m.unlock();
        co_return co_await sgcl::async::select(m.on_lock([] {})) == 0 ? 1 : 0;
    }(m));
    EXPECT_EQ(t.wait(), 1);
    m.unlock();
    sgcl::async::scheduler::stop();
}

// A guard moved from or released holds nothing, and there is no mutex
// without a state: its owner() and release() give nothing, where they gave
// a mutex whose every member crashed
TEST(Sync_Test, AnEmptyGuardHasNoMutex) {
    sgcl::async::mutex m;
    auto g = m.scoped_lock().wait();
    auto h = std::move(g);
    EXPECT_FALSE(g.owner());
    EXPECT_FALSE(g.release());
    ASSERT_TRUE(h.owner());
    EXPECT_TRUE(*h.owner() == m);
    auto held = h.release();                                   // still locked, the caller's to unlock
    ASSERT_TRUE(held);
    EXPECT_TRUE(*held == m);
    EXPECT_FALSE(h.owner());
    EXPECT_FALSE(m.try_lock());
    held->unlock();
    EXPECT_TRUE(m.try_lock());
    m.unlock();
}

// What cannot throw is noexcept: the waits whose channels never have a
// waiting sender to wake (the one throw of a receive), the executor's
// loops over its own frames, and what only a std::mutex used rightly guards
// (the manual clock, the signals' reset and ignore)
TEST(Sync_Test, TheWaitsThatCannotThrowAreNoexcept) {
    static_assert(noexcept(std::declval<sgcl::async::mutex&>().lock()));
    static_assert(noexcept(std::declval<sgcl::async::mutex&>().try_lock()));
    static_assert(noexcept(std::declval<sgcl::async::mutex&>().scoped_lock().wait()));   // the lock() and the guard's word (DESIGN 688)
    // the task form too: the awaiter of scoped_lock() and the receives of signals under it (DESIGN 688)
    static_assert(noexcept(std::declval<sgcl::async::mutex::scoped_lock_op&>().await_ready()));
    static_assert(noexcept(std::declval<sgcl::async::mutex::scoped_lock_op&>().await_resume()));
    static_assert(noexcept(std::declval<sgcl::async::detail::ChannelState<void>::receive_op&>().await_ready()));
    static_assert(noexcept(std::declval<sgcl::async::detail::ChannelState<void>::receive_op&>().await_resume()));
    static_assert(noexcept(std::declval<sgcl::async::detail::ChannelState<long>::receive_op&>().await_ready()));
    static_assert(noexcept(std::declval<sgcl::async::detail::ChannelState<long>::receive_op&>().await_resume()));
    static_assert(!noexcept(std::declval<sgcl::async::detail::ChannelState<ThrowingMove>::receive_op&>().await_ready()));
    static_assert(!noexcept(std::declval<sgcl::async::detail::ChannelState<ThrowingMove>::receive_op&>().await_resume()));
    static_assert(receive_is_noexcept<sgcl::async::channel<long>>);
    static_assert(receive_is_noexcept<sgcl::async::channel<void>>);
    static_assert(receive_may_throw<sgcl::async::channel<ThrowingMove>>);
    static_assert(noexcept(std::declval<sgcl::async::mutex&>().scoped_lock().await_ready()));
    static_assert(noexcept(std::declval<sgcl::async::mutex&>().scoped_lock().await_suspend(std::declval<AnyTask>())));
    static_assert(noexcept(std::declval<sgcl::async::mutex&>().scoped_lock().await_resume()));
    static_assert(noexcept(std::declval<sgcl::async::semaphore&>().try_acquire()));
    static_assert(noexcept(std::declval<sgcl::async::shared_mutex&>().lock()));
    static_assert(noexcept(std::declval<sgcl::async::shared_mutex&>().lock_shared()));
    static_assert(noexcept(std::declval<sgcl::async::event&>().wait()));
    static_assert(noexcept(std::declval<sgcl::async::wait_group&>().wait()));
    static_assert(noexcept(std::declval<sgcl::async::executor&>().run()));
    static_assert(noexcept(std::declval<sgcl::async::executor&>().run_until(std::declval<sgcl::async::task<int>&>())));
    static_assert(noexcept(std::declval<sgcl::async::executor&>().poll()));
    static_assert(noexcept(std::declval<sgcl::async::manual_clock&>().install()));
    static_assert(noexcept(std::declval<sgcl::async::manual_clock&>().uninstall()));
    static_assert(noexcept(std::declval<sgcl::async::manual_clock&>().advance(sgcl::duration())));
    static_assert(noexcept(std::declval<sgcl::async::manual_clock&>().advance_to(std::declval<sgcl::async::manual_clock&>().now())));
    static_assert(noexcept(sgcl::async::reset_signals({})));
    static_assert(noexcept(sgcl::async::ignore_signals({})));
    sgcl::async::semaphore s(1);
    EXPECT_TRUE(s.try_acquire());
    EXPECT_FALSE(s.try_acquire());
}

TEST(Sync_Test, ASemaphoreBoundsTheConcurrency) {
    sgcl::async::semaphore sem(3);
    std::atomic<int> inside = {0}, peak = {0};
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < 20; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::semaphore& sem, std::atomic<int>& inside, std::atomic<int>& peak) -> sgcl::async::task<> {
            co_await sem.acquire();
            int now = ++inside;
            int p = peak.load();
            while (now > p && !peak.compare_exchange_weak(p, now)) {
            }
            co_await sgcl::async::sleep(1ms);
            --inside;
            sem.release();
        }(sem, inside, peak)));
    }
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_LE(peak, 3);
    EXPECT_GE(peak, 1);
    EXPECT_EQ(sem.available(), 3u);
    EXPECT_TRUE(sem.try_acquire());
    sem.release();
    sgcl::async::scheduler::stop();
}

TEST(Sync_Test, AnEventReleasesEveryWaiter) {
    sgcl::async::event ev;
    EXPECT_FALSE(ev.is_set());
    std::vector<sgcl::async::task<int>> tasks;
    for (int i = 0; i < 10; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::event& ev, int i) -> sgcl::async::task<int> {
            co_await ev;
            co_return i;
        }(ev, i)));
    }
    std::thread th([&] { ev.wait(); });
    std::this_thread::sleep_for(10ms);
    ev.set();
    int sum = 0;
    for (auto& t : tasks) {
        sum += t.wait();
    }
    th.join();
    EXPECT_EQ(sum, 45);
    EXPECT_TRUE(ev.is_set());
    ev.wait();                                             // set already: no wait
    EXPECT_EQ(sgcl::async::select(ev.on_set([] {})).wait(), 0u);
    sgcl::async::scheduler::stop();
}

// on_done of a group at zero is served at once, a group that never counted
// up included: its first round's channel is closed from the start (found by
// tests/async/fuzz/channels_fuzz.cpp: select took otherwise instead)
TEST(Sync_Test, AFreshWaitGroupIsDoneAsACase) {
    sgcl::async::wait_group wg;
    int done = 0, other = 0;
    auto served = [&] {
        return sgcl::async::select(wg.on_done([&] { ++done; }), sgcl::async::otherwise([&] { ++other; })).wait();
    };
    EXPECT_EQ(served(), 0u);                     // fresh
    EXPECT_EQ(done, 1);
    wg.wait();                                   // at zero: no wait
    wg.add(2);
    EXPECT_EQ(served(), 1u);                     // counting: otherwise
    EXPECT_EQ(other, 1);
    wg.done();
    EXPECT_EQ(served(), 1u);
    wg.done();
    EXPECT_EQ(served(), 0u);                     // back at zero
    EXPECT_EQ(done, 2);
    wg.add();                                    // a new round
    EXPECT_EQ(served(), 1u);
    wg.add(-1);
    EXPECT_EQ(served(), 0u);
    EXPECT_EQ(done, 3);
    EXPECT_EQ(other, 3);
}

TEST(Sync_Test, AWaitGroupCountsTheWork) {
    sgcl::async::wait_group wg;
    std::atomic<int> done = {0};
    for (int i = 0; i < 50; ++i) {
        wg.add();
        sgcl::async::go([](sgcl::async::wait_group& wg, std::atomic<int>& done) -> sgcl::async::task<> {
            co_await sgcl::async::sleep(1ms);
            ++done;
            wg.done();
        }(wg, done));
    }
    EXPECT_LE(wg.count(), 50);   // some may be done already: under TSan the fifty go() calls outlast a 1 ms sleep
    wg.wait();
    EXPECT_EQ(done, 50);
    EXPECT_EQ(wg.count(), 0);
    // from a task, and as a case
    auto t = sgcl::async::spawn([](sgcl::async::wait_group& wg) -> sgcl::async::task<int> {
        co_await wg;
        co_return co_await sgcl::async::select(wg.on_done([] {})) == 0 ? 1 : 0;
    }(wg));
    EXPECT_EQ(t.wait(), 1);
    // a second round: add after zero, the tasks done at once, wait again
    std::atomic<int> quick = {0};
    for (int i = 0; i < 20; ++i) {
        wg.add();
        sgcl::async::go([](sgcl::async::wait_group& wg, std::atomic<int>& quick) -> sgcl::async::task<> {
            ++quick;
            wg.done();
            co_return;
        }(wg, quick));
    }
    wg.wait();
    EXPECT_EQ(quick, 20);
    sgcl::async::scheduler::stop();
}

TEST(Sync_Test, AOnceRunsOnce) {
    sgcl::async::once o;
    std::atomic<int> inits = {0};
    std::vector<sgcl::async::task<>> callers;
    for (int i = 0; i < 8; ++i) {
        callers.push_back(sgcl::async::spawn([](sgcl::async::once& o, std::atomic<int>& inits) -> sgcl::async::task<> {
            co_await o.call([](std::atomic<int>& inits) -> sgcl::async::task<> {
                co_await sgcl::async::sleep(5ms);
                ++inits;
            }(inits));
            EXPECT_EQ(inits, 1);                           // done before any caller goes on
        }(o, inits)));
    }
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&] { o.call([&] { ++inits; }).wait(); EXPECT_EQ(inits, 1); });
    }
    for (auto& c : callers) {
        c.wait();
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(inits, 1);
    EXPECT_TRUE(o.called());
    sgcl::async::scheduler::stop();
}

// call(f) is an operation: the tasks co_await it, the first runs f and
// the others wait for it holding no worker; a thread waits with .wait()
TEST(Sync_Test, AOnceOfAFunctionIsAnOperation) {
    sgcl::async::once o;
    std::atomic<int> inits = {0};
    std::vector<sgcl::async::task<>> callers;
    for (int i = 0; i < 64; ++i) {                         // more callers than workers
        callers.push_back(sgcl::async::spawn([](sgcl::async::once& o, std::atomic<int>& inits) -> sgcl::async::task<> {
            co_await o.call([&inits] {
                std::this_thread::sleep_for(5ms);
                ++inits;
            });
            EXPECT_EQ(inits, 1);                           // done before any caller goes on
        }(o, inits)));
    }
    o.call([&] { ++inits; }).wait();                       // a thread: the call made already, or its wait
    for (auto& c : callers) {
        c.wait();
    }
    EXPECT_EQ(inits, 1);
    sgcl::async::scheduler::stop();
}

TEST(Sync_Test, AWaitGroupsNegativeAddReleasesAndAClosedSemaphoreOpens) {
    sgcl::async::wait_group wg;
    wg.add(2);
    auto t = sgcl::async::spawn([](sgcl::async::wait_group& wg) -> sgcl::async::task<int> {
        co_await wg;
        co_return 1;
    }(wg));
    std::this_thread::sleep_for(5ms);
    EXPECT_FALSE(t.done());
    wg.add(-2);                                              // Go's Add(-n): the count to zero releases the waiters
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::semaphore closed(0);                               // made closed: a release opens it (a rendezvous would lose the release)
    closed.release();
    EXPECT_TRUE(closed.try_acquire());
    sgcl::async::scheduler::stop();
}

// A call that throws is made all the same, as a promise set with an
// exception: the first caller gets the exception, every later caller gets
// it again, and nobody waits for good
TEST(Sync_Test, AOnceThatThrowsIsDoneAndGivesItsException) {
    sgcl::async::once o;
    int runs = 0;
    EXPECT_THROW(o.call([&] { ++runs; throw std::runtime_error("init"); }).wait(), std::runtime_error);
    EXPECT_TRUE(o.called());
    EXPECT_THROW(o.call([&] { ++runs; }).wait(), std::runtime_error);   // not run again, the first one's exception
    auto t = sgcl::async::spawn([](sgcl::async::once& o) -> sgcl::async::task<> {
        co_await o.call([] {});
    }(o));
    EXPECT_THROW(t.wait(), std::runtime_error);
    EXPECT_EQ(runs, 1);

    // a coroutine function with captures is run as the task it gives
    sgcl::async::once lazy;
    std::atomic<int> ran = {0};
    lazy.call([&ran]() -> sgcl::async::task<> { ++ran; co_return; }).wait();
    lazy.call([&ran]() -> sgcl::async::task<> { ++ran; co_return; }).wait();
    EXPECT_EQ(ran.load(), 1);
    sgcl::async::scheduler::stop();
}

namespace {
    sgcl::async::task<bool> got_the_calls_error(sgcl::async::once* o, std::atomic<bool>* waiting) {
        *waiting = true;
        try {
            co_await o->call([] {});
        } catch (const std::runtime_error&) {
            co_return true;
        }
        co_return false;
    }
}

// DESIGN 1130: a call that throws wakes the callers waiting for it (once::
// _fail, noexcept). Where the workers are stopped and their start refused,
// the wake threw std::system_error through the noexcept and ended the
// program (std::terminate). Now the wake is quiet: the call's own exception
// goes to its caller, and the waiter, queued for the workers' next start,
// gets it there
TEST(Sync_Test, AOnceThatThrowsWhereTheWorkersCannotStartQueuesItsWaiters) {
    sgcl::async::once o;
    std::atomic<bool> waiting = {false};
    std::optional<sgcl_test::RefusedStart> refused;
    std::optional<sgcl::async::task<bool>> waiter;
    EXPECT_THROW(o.call([&] {
                      waiter = sgcl::async::spawn(got_the_calls_error(&o, &waiting));   // after this call's claim: it waits for the call
                      ASSERT_TRUE(test_wait::eventually([&] { return waiting.load(); }));
                      refused.emplace();   // the workers stopped after the waiter's step: it waits on the once
                      throw std::runtime_error("init");
                  }).wait(),
                 std::runtime_error);
    ASSERT_TRUE(refused);
    EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the failure woke nobody: the case was not reached";
    EXPECT_FALSE(waiter->done());
    refused.reset();
    (void)sgcl::async::scheduler::workers();   // the next start: the queued waiter runs
    EXPECT_TRUE(waiter->wait());
    sgcl::async::scheduler::stop();
}

namespace {
    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    template<class F>
    bool soon(F&& f) {
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (!f()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }
}

// A guard ends, and its unlock hands the mutex to a task waiting for it
// with the workers stopped, whose wake cannot start them: the destructor
// throws nothing (it is noexcept), the task is not lost, and it takes the
// mutex when the workers next start
TEST(Sync_Test, AGuardWhoseUnlockCannotStartTheWorkersLosesNoTask) {
    sgcl::async::scheduler::stop();
    sgcl::async::mutex m;
    auto t = [](sgcl::async::mutex m) -> sgcl::async::task<int> {
        auto g = co_await m.scoped_lock();
        co_return 4;
    }(m);
    {
        auto g = m.scoped_lock().wait();
        t.resume();                                            // by hand: waits for the mutex
        sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_FALSE(t.done());
    (void)sgcl::async::scheduler::workers();
    ASSERT_TRUE(soon([&] { return t.done(); }));
    EXPECT_EQ(t.result(), 4);
    EXPECT_TRUE(m.try_lock());                                 // the task's guard let it go
    m.unlock();
    sgcl::async::scheduler::stop();
}
