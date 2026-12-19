//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The scheduler: tasks spawned on a pool of workers, joined from threads,
// awaited from tasks, detached; the channel as the way they talk.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/async/scheduler_hooks.h>   // scheduler_steal_test_hook

using namespace sgcl::async;

#include <algorithm>
#include <array>
#include <chrono>
#include <coroutine>
#include <fcntl.h>
#include <memory>
#include <random>
#include <stdexcept>
#include <thread>
#include <unistd.h>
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

    task<int> square(int v) {
        co_return v * v;
    }

    task<> throwing() {
        throw std::runtime_error("boom");
        co_return;
    }

    // A task that awaits others: the awaits suspend it, no thread held
    task<int> sum_of_squares(int n) {
        int sum = 0;
        for (int i = 1; i <= n; ++i) {
            sum += co_await sgcl::async::spawn(square(i));
        }
        co_return sum;
    }

    // Many tasks on one channel, each receiving one element
    task<> receiver(sgcl::async::channel<int>& ch, sgcl::atomic<long>& sum, sgcl::atomic<int>& done) {
        if (auto v = co_await ch.receive()) {
            sum += *v;
        }
        ++done;
    }

    task<> on_worker_check(sgcl::atomic<int>& seen) {
        seen = sgcl::async::scheduler::on_worker() ? 1 : 2;
        co_return;
    }

    task<int> yielder(int n) {
        int steps = 0;
        for (int i = 0; i < n; ++i) {
            co_await sgcl::async::yield();
            ++steps;
        }
        co_return steps;
    }

    task<> holds_node(tracked_ptr<Node> node, sgcl::async::channel<void>& go, sgcl::atomic<int>& seen) {
        co_await go.receive();   // suspended with the node in the frame
        seen = node->value;
    }
}

TEST(Scheduler_Tests, SpawnAndJoin) {
    auto t = sgcl::async::spawn(square(7));
    EXPECT_EQ(t.wait(), 49);
    EXPECT_TRUE(t.done());
    EXPECT_EQ(t.result(), 49);        // again, after
    EXPECT_GE(sgcl::async::scheduler::workers(), 1u);
    EXPECT_FALSE(sgcl::async::scheduler::on_worker());
    sgcl::async::scheduler::stop();
}

TEST(Scheduler_Tests, AnExceptionComesOutOfJoin) {
    auto t = sgcl::async::spawn(throwing());
    EXPECT_THROW(t.wait(), std::runtime_error);
    EXPECT_TRUE(t.done());
    sgcl::async::scheduler::stop();
}

TEST(Scheduler_Tests, ATaskAwaitsTasks) {
    auto t = sgcl::async::spawn(sum_of_squares(100));
    EXPECT_EQ(t.wait(), 338350);
    auto seen_task = [](sgcl::atomic<int>& seen) -> task<> {
        auto inner = sgcl::async::spawn(on_worker_check(seen));
        co_await inner;               // the same task twice: done already the second time
        co_await inner;
    };
    sgcl::atomic<int> seen = {0};
    sgcl::async::spawn(seen_task(seen)).wait();
    EXPECT_EQ(seen.load(), 1);        // the inner task ran on a worker
    auto rethrown = []() -> task<int> {
        co_await sgcl::async::spawn(throwing());
        co_return 1;
    };
    auto r = sgcl::async::spawn(rethrown());
    EXPECT_THROW(r.wait(), std::runtime_error);
    sgcl::async::scheduler::stop();
}

TEST(Scheduler_Tests, DetachedTasksRunAndAreReclaimed) {
    settle();
    const int before = Node::alive.load();
    sgcl::atomic<int> ran = {0};
    auto job = [](sgcl::atomic<int>& ran, int v) -> task<> {
        tracked_ptr<Node> n = make_tracked<Node>(v);
        co_await sgcl::async::yield();
        ran += n->value;
    };
    off_frame([&] {
        for (int i = 1; i <= 100; ++i) {
            sgcl::async::go(job(ran, i));   // the task object let go of: the frame lives while it runs
        }
    });
    auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (ran.load() != 5050 && std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    EXPECT_EQ(ran.load(), 5050);
    sgcl::async::scheduler::stop();
    settle();
    EXPECT_EQ(Node::alive.load(), before);   // the frames, and the nodes in them, gone with the tasks
}

TEST(Scheduler_Tests, YieldGoesRound) {
    auto a = sgcl::async::spawn(yielder(1000));
    auto b = sgcl::async::spawn(yielder(1000));
    EXPECT_EQ(a.wait(), 1000);
    EXPECT_EQ(b.wait(), 1000);
    sgcl::async::scheduler::stop();
}

// A hundred thousand tasks waiting on one channel cost their frames and
// nothing else: no thread, no worker held
TEST(Scheduler_Tests, AHundredThousandTasksWaitOnAChannel) {
    sgcl::async::channel<int> ch;
    sgcl::atomic<long> sum = {0};
    sgcl::atomic<int> done = {0};
    constexpr int N = 100'000;
    std::vector<task<>> tasks;
    tasks.reserve(N);
    for (int i = 0; i < N; ++i) {
        tasks.push_back(sgcl::async::spawn(receiver(ch, sum, done)));
    }
    for (int i = 1; i <= N; ++i) {
        ch.send(i).wait();                   // a rendezvous each: the task is there
    }
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(done.load(), N);
    EXPECT_EQ(sum.load(), long(N) * (N + 1) / 2);
    sgcl::async::scheduler::stop();
}

// close() makes a thousand waiting tasks ready at once
TEST(Scheduler_Tests, CloseWakesAThousandTasks) {
    sgcl::async::channel<int> ch;
    sgcl::atomic<long> sum = {0};
    sgcl::atomic<int> done = {0};
    std::vector<task<>> tasks;
    for (int i = 0; i < 1000; ++i) {
        tasks.push_back(sgcl::async::spawn(receiver(ch, sum, done)));
    }
    ch.close();
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(done.load(), 1000);
    EXPECT_EQ(sum.load(), 0);
    sgcl::async::scheduler::stop();
}

// The frame of a suspended task is a root for its locals and parameters
// wherever it waits, a detached one included
TEST(Scheduler_Tests, ASuspendedDetachedFrameIsARoot) {
    settle();
    const int before = Node::alive.load();
    sgcl::async::channel<void> go;
    sgcl::atomic<int> seen = {0};
    off_frame([&] {
        sgcl::async::go(holds_node(make_tracked<Node>(42), go, seen));
    });
    settle();
    EXPECT_EQ(Node::alive.load(), before + 1);   // held by the waiting frame, held by the channel's waiter
    go.send().wait();
    auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (seen.load() != 42 && std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    EXPECT_EQ(seen.load(), 42);
    sgcl::async::scheduler::stop();
    settle();
    EXPECT_EQ(Node::alive.load(), before);
}

// Tasks as producers and consumers of a channel: the pipeline of the
// channel tests, all of it on the scheduler
TEST(Scheduler_Tests, TasksOnBothEndsOfAChannel) {
    sgcl::async::channel<int> ch(8);
    auto producer = [](sgcl::async::channel<int>& ch, int n) -> task<> {
        for (int i = 1; i <= n; ++i) {
            co_await ch.send(i);
        }
    };
    auto consumer = [](sgcl::async::channel<int>& ch) -> task<long> {
        long sum = 0;
        while (auto v = co_await ch.receive()) {
            sum += *v;
        }
        co_return sum;
    };
    std::vector<task<>> producers;
    for (int p = 0; p < 4; ++p) {
        producers.push_back(sgcl::async::spawn(producer(ch, 10000)));
    }
    auto c = sgcl::async::spawn(consumer(ch));
    for (auto& p : producers) {
        p.wait();
    }
    ch.close();
    EXPECT_EQ(c.wait(), 4L * 10000 * 10001 / 2);
    sgcl::async::scheduler::stop();
}

TEST(Scheduler_Tests, StopAndStartAgain) {
    EXPECT_EQ(sgcl::async::spawn(square(3)).wait(), 9);
    sgcl::async::scheduler::stop();
    EXPECT_EQ(sgcl::async::spawn(square(4)).wait(), 16);   // started again by the spawn
    sgcl::async::scheduler::stop();
    sgcl::async::scheduler::stop();                        // twice is nothing
}

namespace {
    // A task that holds its worker until all n of its kind are running at
    // once (a barrier of n, spun on, never a wait the scheduler sees): with
    // n the number of workers, every worker must run one at the same time,
    // so every sleeper must have been woken. False when the barrier was not
    // reached within the hang net (a lost wake: the test fails instead of
    // hanging; five seconds before, which the threads of a loaded machine
    // could take to all be running). The spin reads the count relaxed and
    // gives the processor up between reads (the task keeps its worker, the
    // thread yields as this file's other spins do): with n - 1 workers
    // loading the word with seq_cst and no pause, the last arrivals'
    // fetch_add waited behind them under the thread sanitizer, about two
    // minutes a barrier, the test ended by its watchdog at 40 minutes
    // (DESIGN 1120, AH's starvation in the test's own loop)
    task<bool> barrier_task(std::atomic<int>* arrived, int n) {
        arrived->fetch_add(1);
        auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (arrived->load(std::memory_order_relaxed) < n) {
            if (std::chrono::steady_clock::now() > end) {
                co_return false;
            }
            std::this_thread::yield();
        }
        co_return true;
    }
}

// The wakes the spinners' cap and the conditional cascade must still give
// (scheduler.h: _find_work): n = the workers tasks enqueued at once, each
// holding its worker at a barrier of n, from a thread that is no worker
// (the global queue) and from a task on a worker (its ring, taken by
// thieves); every round with the workers asleep first
TEST(Scheduler_Tests, AsManyBarrierTasksAsWorkersAllRunAtOnce) {
    int n = (int)sgcl::async::scheduler::workers();
    for (int round = 0; round < 20; ++round) {
        std::this_thread::sleep_for(2ms);                 // the workers asleep
        std::atomic<int> arrived = {0};
        std::vector<task<bool>> ts;
        for (int i = 0; i < n; ++i) {
            ts.push_back(spawn(barrier_task(&arrived, n)));
        }
        for (auto& t : ts) {
            EXPECT_TRUE(t.wait());
        }
        std::this_thread::sleep_for(2ms);
        std::atomic<int> arrived2 = {0};
        auto from_task = spawn([](std::atomic<int>* a, int n) -> task<int> {
            std::vector<task<bool>> inner;
            for (int i = 0; i < n - 1; ++i) {             // onto this worker's ring; this task is the n-th
                inner.push_back(spawn(barrier_task(a, n)));
            }
            bool mine = co_await barrier_task(a, n);
            int ok = mine ? 1 : 0;
            for (auto& t : inner) {
                ok += (co_await t) ? 1 : 0;
            }
            co_return ok;
        }(&arrived2, n));
        EXPECT_EQ(from_task.wait(), n);
    }
    sgcl::async::scheduler::stop();
}

// Work left in a busy worker's ring while another worker spins: the spinner
// takes something else (a task from outside, a steady trickle of them), and
// the busy worker's second task must not wait for the busy one to finish.
// A long task spawns two short ones onto its own ring and then holds its
// worker until both have started, which only another worker can make
// happen: the scheduler has no timed fallback (a sleeping worker waits for
// a wake alone), so a push that woke nobody and a spinner that went back to
// sleep without looking at the ring leave the two there for good, and the
// hold ends at its safety net, ten seconds, with the round failed. The test
// does not ask how soon a thief came: the latency bound it had (5 ms over
// the worst of 30 rounds) failed under load with nothing missed, a thief
// taken off its core by the system between its steal and the task's start
TEST(Scheduler_Tests, WorkInABusyWorkersRingIsTakenWhileItRuns) {
    ASSERT_GE(sgcl::async::scheduler::workers(), 2u) << "a busy worker's ring is taken by another worker: the test needs two";
    std::atomic<bool> trickle = {true};
    std::thread outside([&] {                             // tasks from outside now and then: someone is spinning when the long task pushes
        while (trickle.load()) {
            spawn([]() -> task<> { co_return; }()).wait();
            std::this_thread::sleep_for(20us);
        }
    });
    for (int round = 0; round < 30; ++round) {
        bool taken = spawn([]() -> task<bool> {
            std::atomic<int> started = {0};
            auto short_task = [](std::atomic<int>& started) -> task<> {
                started.fetch_add(1);
                co_return;
            };
            auto begin = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - begin < 2ms) {
            }
            auto a = spawn(short_task(started));
            auto b = spawn(short_task(started));
            auto until = std::chrono::steady_clock::now() + test_wait::hang_net();   // the safety net: a missed steal never ends the hold
            while (started.load() < 2 && std::chrono::steady_clock::now() < until) {   // this worker busy: the two wait in its ring for a thief
            }
            bool both = started.load() == 2;
            co_await a;
            co_await b;
            co_return both;
        }()).wait();
        EXPECT_TRUE(taken) << "round " << round << ": the busy worker's ring was not taken while it ran";
    }
    trickle = false;
    outside.join();
    sgcl::async::scheduler::stop();
}

// The same with every other worker asleep and nobody looking: a busy
// worker's push is the only thing that happens, so the push itself must
// wake a sleeper (one when nobody looks). Before each round the test waits
// until every worker sleeps in the kernel (the scheduler's statistics: a
// condition, not a time); then a task on a worker pushes a short one onto
// its own ring and holds its worker until the short one has started, which
// only a woken sleeper can make happen: the scheduler has no timed fallback,
// so a push that woke nobody leaves the short task there for good and the
// hold ends at its safety net, ten seconds, with the round failed. The test
// does not ask how soon the sleeper came: the latency bound it had (5 ms
// over the worst of 30 rounds) failed under load (9.2 and 11.1 ms at a
// machine load of 20-30) with no wake lost, a woken worker taken off its
// core by the system (pitfall 20)
TEST(Scheduler_Tests, ABusyWorkersPushWakesASleeperWhenNobodyLooks) {
    ASSERT_GE(sgcl::async::scheduler::workers(), 2u) << "a busy worker's push wakes another worker: the test needs two";
    (void)spawn([]() -> task<> { co_return; }()).wait();   // the workers started
    for (int round = 0; round < 30; ++round) {
        auto net = std::chrono::steady_clock::now() + test_wait::hang_net();   // the safety net of the wait for the sleepers
        for (;;) {   // every worker asleep, nobody looking
            auto st = sgcl::async::scheduler::get_statistics();
            if (st.sleeping == st.workers || std::chrono::steady_clock::now() > net) {
                break;
            }
            std::this_thread::yield();
        }
        bool woken = spawn([]() -> task<bool> {
            std::atomic<bool> started = {false};
            auto short_task = [](std::atomic<bool>& started) -> task<> {
                started.store(true);
                co_return;
            };
            auto a = spawn(short_task(started));
            auto until = std::chrono::steady_clock::now() + test_wait::hang_net();   // the safety net: a lost wake never ends the hold
            while (!started.load() && std::chrono::steady_clock::now() < until) {   // this worker busy: the task waits in its ring for a sleeper woken by the push
            }
            bool ran = started.load();
            co_await a;
            co_return ran;
        }()).wait();
        EXPECT_TRUE(woken) << "round " << round << ": the busy worker's push woke no sleeper";
    }
    sgcl::async::scheduler::stop();
}

// One worker looking (right after a short task) and three tasks pushed
// from a thread at once that wait for one another: a push that sees the
// looker wakes nobody, the looker takes one and holds it, so the other two
// need a wake from somewhere else (the finder's look at what still waits).
// Every round with a hang net on the meeting (2 s before)
TEST(Scheduler_Tests, OneLookerAndThreeTasksThatWaitForOneAnother) {
    for (int round = 0; round < 20; ++round) {
        std::this_thread::sleep_for(2ms);
        spawn([]() -> task<> { co_return; }()).wait();   // its worker now looks for its window
        std::atomic<int> arrived = {0};
        std::vector<task<bool>> ts;
        for (int i = 0; i < 3; ++i) {
            ts.push_back(spawn([](std::atomic<int>& arrived) -> task<bool> {
                arrived.fetch_add(1);
                auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
                while (arrived.load() < 3) {
                    if (std::chrono::steady_clock::now() > end) {
                        co_return false;
                    }
                }
                co_return true;
            }(arrived)));
        }
        for (auto& t : ts) {
            ASSERT_TRUE(t.wait()) << "round " << round << ": " << arrived.load() << " of 3 met";
        }
    }
    sgcl::async::scheduler::stop();
}

// Cold pushes from many threads at once, every worker asleep: each push
// that finds nobody looking wakes a sleeper; whatever the interleaving,
// every task runs soon (40 rounds, a hang net a round: 2 s before)
TEST(Scheduler_Tests, ColdPushesFromManyThreadsAllRun) {
    constexpr int Threads = 8, Tasks = 4, Rounds = 40;
    for (int round = 0; round < Rounds; ++round) {
        std::this_thread::sleep_for(2ms);   // every worker past its spin, asleep
        std::atomic<int> ran = {0};
        std::atomic<bool> go = {false};
        std::vector<std::thread> pushers;
        for (int t = 0; t < Threads; ++t) {
            pushers.emplace_back([&] {
                while (!go.load()) {
                }
                for (int i = 0; i < Tasks; ++i) {
                    sgcl::async::go([](std::atomic<int>& ran) -> task<> {
                        ran.fetch_add(1);
                        co_return;
                    }(ran));
                }
            });
        }
        go = true;
        for (auto& p : pushers) {
            p.join();
        }
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (ran.load() != Threads * Tasks && std::chrono::steady_clock::now() < until) {
            std::this_thread::yield();
        }
        ASSERT_EQ(ran.load(), Threads * Tasks) << "round " << round;
    }
    sgcl::async::scheduler::stop();
}

namespace sgcl::async::detail {
    // The ring's operations on rings of the test's own (Scheduler is a friend)
    struct SchedulerRingAccess {
        using Local = Scheduler::Local;
        using Frame = Scheduler::Frame;

        static void push(Scheduler& s, Local& l, Frame f) {
            s._push_local(l, std::move(f));
        }

        static Frame pop(Local& l) {
            return Scheduler::_pop_local(l);
        }

        static Frame steal(Scheduler& s, Local& victim, Local& mine) {
            return s._steal(victim, mine);
        }

        // what _find_work does before a thief's first look
        static void clear(Local& l) {
            Scheduler::_clear_taken(l, l.head.load(std::memory_order_acquire));
        }

        // the ring of worker i of a scheduler, and how many rings it has
        static Local& local(Scheduler& s, unsigned i) {
            return *s._locals[i];
        }

        static size_t rings(Scheduler& s) {
            return s._locals.size();
        }

        // a wake from a thread outside the pool handed to a looking
        // worker's inbox (true), as enqueue does while one looks
        static bool hand_to_looker(Scheduler& s, Frame& f) {
            return s._hand_to_looker(f);
        }

        // worker i looks for work (its inbox open), or sleeps (its bit set)
        static bool looking(Scheduler& s, unsigned i) {
            return s._locals[i]->looking.load(std::memory_order_relaxed);
        }

        static bool asleep(Scheduler& s, unsigned i) {
            return (s._sleepers.load(std::memory_order_acquire) >> i) & 1;
        }

        // worker i's inbox lock taken and given back by the test, as a
        // hand-over or the owner holds it
        static void lock_inbox(Scheduler& s, unsigned i) {
            Scheduler::_inbox_lock(*s._locals[i]);
        }

        static void unlock_inbox(Scheduler& s, unsigned i) {
            Scheduler::_inbox_unlock(*s._locals[i]);
        }

        // the transfers a worker makes before its loop resumes a frame again
        static constexpr uint32_t transfer_depth = Scheduler::TransferDepth;

        // the transfers this worker made since its loop last resumed a
        // frame (0 on a thread that is no worker)
        static uint32_t depth() noexcept {
            return Scheduler::_local ? Scheduler::_local->depth : 0;
        }
    };
}

namespace {
    using Ring = sgcl::async::detail::SchedulerRingAccess;

    size_t held_slots(const Ring::Local& l) {
        size_t n = 0;
        for (auto& s : l.slots) {
            n += s != nullptr;
        }
        return n;
    }
}

// The ring under its owner and eight thieves, a million frames: the owner
// pushes bursts and pops some, the thieves steal halves into rings of their
// own and pop those empty, clearing them before each steal as _find_work
// does. Every frame is taken exactly once (a count per frame: none lost to
// a slot nulled under it, none taken twice), and once drained no ring
// holds a frame: the slots taken were nulled, the owner's by its batches
// and its last clear, a thief's copies left by a failed exchange by the
// thief. Run under the thread sanitizer as well: the thieves' reads of the
// slots against the owner's nulls
TEST(Scheduler_Tests, TheRingLosesNoFrameAndHoldsNoneTaken) {
    const uint32_t frames = 1'000'000;
    constexpr int thieves = 8;
    sgcl::async::detail::Scheduler s;   // never started: its rings' operations only
    tracked_ptr<Ring::Local> owner = make_tracked<Ring::Local>();
    std::vector<std::atomic<uint8_t>> taken(frames);
    auto count = [&](const Ring::Frame& f) {
        auto id = uint32_t(uintptr_t(f->word) >> 1);
        taken[id].fetch_add(1, std::memory_order_relaxed);
    };
    std::atomic<bool> done = {false};
    std::atomic<uint64_t> stolen = {0};
    std::atomic<bool> any_stolen = {false};
    std::atomic<size_t> left_in_thieves = {0};
    std::vector<std::thread> threads;
    for (int t = 0; t < thieves; ++t) {
        threads.emplace_back([&] {
            tracked_ptr<Ring::Local> mine = make_tracked<Ring::Local>();
            uint64_t got = 0;
            for (;;) {
                bool finished = done.load(std::memory_order_acquire);
                Ring::clear(*mine);
                if (auto f = Ring::steal(s, *owner, *mine)) {
                    count(f);
                    ++got;
                    any_stolen.store(true, std::memory_order_relaxed);
                    while (auto g = Ring::pop(*mine)) {
                        count(g);
                        ++got;
                    }
                } else if (finished) {
                    break;
                }
            }
            Ring::clear(*mine);
            left_in_thieves.fetch_add(held_slots(*mine));
            stolen.fetch_add(got);
        });
    }
    std::mt19937 rng(20260927);
    uint32_t next = 0;
    // the thieves' part made sure of and not left to the scheduling
    // (pitfall 20): a first batch waits on the ring until a thief has
    // taken from it
    for (; next < 16; ++next) {
        tracked_ptr<sgcl::detail::FrameWord> f = make_tracked<sgcl::detail::FrameWord>();
        f->word = (void*)(uintptr_t(next) << 1 | 1);
        Ring::push(s, *owner, f);
    }
    EXPECT_TRUE(test_wait::eventually([&] { return any_stolen.load(); }));
    while (next < frames) {
        uint32_t burst = 1 + rng() % 32;
        for (uint32_t i = 0; i < burst && next < frames; ++i) {
            if (owner->tail.load() - owner->head.load() >= Ring::Local::Size) {
                break;   // full: the scheduler would spill to the global queue, which this one does not have
            }
            tracked_ptr<sgcl::detail::FrameWord> f = make_tracked<sgcl::detail::FrameWord>();
            f->word = (void*)(uintptr_t(next++) << 1 | 1);   // an odd word: never an address
            Ring::push(s, *owner, f);
        }
        uint32_t pops = rng() % 32;
        for (uint32_t i = 0; i < pops; ++i) {
            auto f = Ring::pop(*owner);
            if (!f) {
                break;
            }
            count(f);
        }
    }
    while (auto f = Ring::pop(*owner)) {
        count(f);
    }
    done.store(true, std::memory_order_release);
    for (auto& t : threads) {
        t.join();
    }
    size_t lost = 0, twice = 0;
    for (auto& c : taken) {
        lost += c.load() == 0;
        twice += c.load() > 1;
    }
    EXPECT_EQ(lost, 0u);
    EXPECT_EQ(twice, 0u);
    EXPECT_GT(stolen.load(), 0u);   // the thieves took part
    Ring::clear(*owner);
    EXPECT_EQ(held_slots(*owner), 0u);
    EXPECT_EQ(left_in_thieves.load(), 0u);
}

namespace {
    // A frame of the ring tests whose end is counted
    struct CountedFrame : sgcl::detail::FrameWord {
        ~CountedFrame() {
            destroyed.fetch_add(1, std::memory_order_relaxed);
        }
        inline static std::atomic<int> destroyed = {0};
    };

    // A thief held between its read of the victim's first slot and its
    // copies (scheduler_steal_test_hook), or inside the hazard window of
    // that read (detail::debug_hazard_window_hook, assertion builds): flags
    // in unmanaged memory, the address hidden
    struct StealHold {
        std::atomic<bool> held = {false};
        std::atomic<bool> release = {false};
        std::atomic<uintptr_t> address = {0};   // hidden: what the hazard window held (the seam's case)
    };

    StealHold* steal_hold = nullptr;
    thread_local bool hold_this_steal = false;

    bool wait_released(const StealHold& h) noexcept {
        return test_wait::eventually([&] { return h.release.load(std::memory_order_acquire); });
    }

    void hold_steal() noexcept {
        if (!hold_this_steal) {
            return;
        }
        hold_this_steal = false;
        collector::clear_stack();   // the dead frames below: only what the steal's own frame holds stays
        steal_hold->held.store(true, std::memory_order_release);
        wait_released(*steal_hold);
    }

#if !defined(NDEBUG)
    void hold_in_hazard_window(void*& p) noexcept {
        if (!hold_this_steal) {
            return;
        }
        hold_this_steal = false;
        steal_hold->address.store(hide(p));
        steal_hold->held.store(true, std::memory_order_release);
        wait_released(*steal_hold);
    }
#endif

    // The owner takes the frame a held thief has read (the thief's head is
    // stale then) and nulls its slot, then cycles complete: the frame is
    // referenced by nothing but what the thief holds. What was destroyed
    // meanwhile, and what the thief's steal returned (hidden)
    struct HoldOutcome {
        int destroyed_while_held = -1;
        uintptr_t stolen = 1;
        uintptr_t frame = 0;
        bool held = false;
    };

    HoldOutcome steal_across_owners_null(bool hazard_seam) {
        HoldOutcome out;
        sgcl::async::detail::Scheduler s;   // never started: its rings' operations only
        tracked_ptr<Ring::Local> owner = make_tracked<Ring::Local>();
        tracked_ptr<Ring::Local> mine = make_tracked<Ring::Local>();
        const int start = CountedFrame::destroyed.load();
        off_frame([&] {
            tracked_ptr<CountedFrame> f = make_tracked<CountedFrame>();
            out.frame = hide(f.get());
            Ring::push(s, *owner, f);   // the ring's word alone holds it
        });
        collector::clear_stack();
        auto hold = std::make_unique<StealHold>();
        steal_hold = hold.get();
#if !defined(NDEBUG)
        if (hazard_seam) {
            sgcl::detail::debug_hazard_window_hook.store(hold_in_hazard_window);
        } else
#endif
        {
            (void)hazard_seam;
            sgcl::async::detail::scheduler_steal_test_hook.store(hold_steal);
        }
        std::atomic<uintptr_t> stolen = {1};
        std::thread thief([&] {
            Ring::clear(*mine);
            hold_this_steal = true;
            off_frame([&] {
                auto f = Ring::steal(s, *owner, *mine);
                stolen.store(hide(f.get()));
            });
            hold_this_steal = false;
        });
        out.held = test_wait::eventually([&] { return hold->held.load(std::memory_order_acquire); });
        if (out.held) {
            off_frame([&] {
                auto f = Ring::pop(*owner);   // the frame the thief read, taken by its owner
                EXPECT_EQ(hide(f.get()), out.frame);
            });
            Ring::clear(*owner);   // its slot nulled (_clear_taken): no word of the ring holds it
            collector::clear_stack();
            for (int i = 0; i < 3; ++i) {
                collector::force_collect(true);
            }
            out.destroyed_while_held = CountedFrame::destroyed.load() - start;
        }
        hold->release.store(true, std::memory_order_release);
        thief.join();
        sgcl::async::detail::scheduler_steal_test_hook.store(nullptr);
#if !defined(NDEBUG)
        sgcl::detail::debug_hazard_window_hook.store(nullptr);
#endif
        steal_hold = nullptr;
        if (hazard_seam) {
            EXPECT_EQ(hold->address.load(), out.frame) << "the hazard window held another address";
        }
        out.stolen = stolen.load();
        EXPECT_EQ(held_slots(*mine), 0u);
        EXPECT_EQ(held_slots(*owner), 0u);
        collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
        EXPECT_EQ(CountedFrame::destroyed.load() - start, 1) << "the frame dies once, after its last holder, the thief, let go";
        return out;
    }
}

// The thief's read of a stale slot (DESIGN 1132): a thief loads the
// victim's head and tail and reads the first slot; meanwhile the owner
// takes that frame and nulls the slot (_clear_taken, DESIGN 254), so the
// thief's read is the frame's last reference, and collections complete.
// The thief reads every slot through an atomic_ref's load, under its hazard
// pointer, so the frame is held from that read on: it is not destroyed
// while the thief stands between the read and its copies (held there by
// scheduler_steal_test_hook), and the thief's exchange of the head fails
// (the owner has taken the frame: an exchange that won would run it twice),
// so the steal returns nothing, its copies nulled. Before, the thief read
// the slot plainly: the frame was the thief's register alone, freed by the
// collection, and the copy's barrier wrote into a free slot ("a copy of a
// dangling pointer" in a build with assertions). Three writers may rewrite
// a stale thief's slot: the owner's null of a slot taken (_clear_taken), the
// owner's push a lap later (_push_local, _enqueue_batch) and the victim's own
// writes past its tail as a thief of a third ring (its copies, its nulls
// after a failed exchange). Two of those stores drop the frame the slot
// held: the owner's null, which this test places, and the victim's null of
// its copies. The push and the copies overwrite a null (_clear_before_push,
// and a thief's ring cleared to its head before a look); a push a lap later
// gives the stale thief another, live frame to read, whose last reference
// the owner's later null may then drop. All meet the same hazard;
// ManyOwnersStealingFromEachOtherLoseNoFrame runs them all at once. In a
// build without assertions this test checks the frame's survival; the
// form of the read (through the hazard) is checked by
// AThiefReadsTheSlotUnderItsHazardPointer in builds with assertions
TEST(Scheduler_Tests, AThiefHoldsTheFrameItReadThroughTheOwnersNullAndACollection) {
    auto out = steal_across_owners_null(false);
    ASSERT_TRUE(out.held) << "the thief never reached the hook";
    EXPECT_EQ(out.destroyed_while_held, 0) << "the frame the thief read was destroyed while the thief held it";
    EXPECT_EQ(out.stolen, hide(nullptr)) << "the thief's exchange failed: the owner had taken the frame";
}

// The same with the thief held inside the hazard window of its read
// (detail::debug_hazard_window_hook, assertion builds only): the window
// opens on the thief's thread with the frame's address, so the read is the
// hazard protocol of atomic_word.h (_load), whose hold across the
// collector's rounds tests/core/hazard_window.cpp proves (DESIGN 586); the
// frame survives the owner's null and the collections there too
TEST(Scheduler_Tests, AThiefReadsTheSlotUnderItsHazardPointer) {
#if defined(NDEBUG)
    GTEST_SKIP() << "the hazard window's seam is called only in builds with assertions (thread.h: debug_hazard_window_hook)";
#else
    auto out = steal_across_owners_null(true);
    ASSERT_TRUE(out.held) << "the thief's read never opened a hazard window";
    EXPECT_EQ(out.destroyed_while_held, 0) << "the frame the thief read was destroyed while the thief held it";
    EXPECT_EQ(out.stolen, hide(nullptr)) << "the thief's exchange failed: the owner had taken the frame";
#endif
}

// Many rings, each with its owner, as many as the machine has cores (at
// least 8; RULES 7, concurrent algorithms, DESIGN 1122): each owner pushes
// bursts of its frames and pops some, and once its ring is empty steals
// half of another's, as a worker does; a thread makes the collector run
// cycles meanwhile, and no ring ends before one has completed. How many
// steals succeed is the scheduling's and printed, not asserted. Hundreds
// of frames in flight across the rings (up to a
// ring's 256 on each). Every frame is taken exactly once (a count per
// frame: none lost, none taken twice), and once drained no ring holds a
// frame; in a build with assertions no copy of a dangling pointer fires.
// Its time, against the base and against Go's work-stealing, is
// benchmarks/async: fanoutmany
TEST(Scheduler_Tests, ManyOwnersStealingFromEachOtherLoseNoFrame) {
    const unsigned rings = std::max(8u, std::thread::hardware_concurrency());
    const uint32_t per = 100'000;
    const uint32_t frames = rings * per;
    sgcl::async::detail::Scheduler s;   // never started: its rings' operations only
    sgcl::vector<tracked_ptr<Ring::Local>> locals;   // tracked words: a managed vector
    for (unsigned i = 0; i < rings; ++i) {
        locals.push_back(make_tracked<Ring::Local>());
    }
    std::vector<std::atomic<uint8_t>> taken(frames);
    std::atomic<uint32_t> total = {0};
    std::atomic<uint64_t> stolen = {0};
    std::atomic<size_t> left = {0};
    std::atomic<bool> collecting = {true};
    std::atomic<unsigned> cycles = {0};
    std::thread collector_thread([&] {
        while (collecting.load(std::memory_order_acquire)) {
            collector::force_collect(true);
            cycles.fetch_add(1, std::memory_order_release);
        }
    });
    std::vector<std::thread> threads;
    for (unsigned w = 0; w < rings; ++w) {
        threads.emplace_back([&, w] {
            Ring::Local& me = *locals[w];   // the vector holds the ring for the whole run
            std::mt19937 rng(20261109 + w);
            uint32_t made = 0;
            uint64_t got = 0;
            auto count = [&](const Ring::Frame& f) {
                auto id = uint32_t(uintptr_t(f->word) >> 1);
                taken[id].fetch_add(1, std::memory_order_relaxed);
                total.fetch_add(1, std::memory_order_relaxed);
            };
            while (total.load(std::memory_order_relaxed) != frames) {
                if (made < per) {
                    uint32_t burst = 1 + rng() % 32;
                    for (uint32_t i = 0; i < burst && made < per; ++i) {
                        if (me.tail.load() - me.head.load() >= Ring::Local::Size) {
                            break;   // full: the scheduler would spill to the global queue, which this one does not have
                        }
                        tracked_ptr<sgcl::detail::FrameWord> f = make_tracked<sgcl::detail::FrameWord>();
                        f->word = (void*)(uintptr_t(w * per + made++) << 1 | 1);   // an odd word: never an address
                        Ring::push(s, me, f);
                    }
                }
                uint32_t pops = rng() % 32;
                bool empty = false;
                for (uint32_t i = 0; i < pops || made == per; ++i) {
                    auto f = Ring::pop(me);
                    if (!f) {
                        empty = true;
                        break;
                    }
                    count(f);
                }
                if (empty) {
                    Ring::clear(me);   // what _find_work does before a look
                    auto v = (w + 1 + rng() % (rings - 1)) % rings;
                    if (auto f = Ring::steal(s, *locals[v], me)) {
                        count(f);
                        ++got;
                    }
                }
            }
            // a full collection inside the run, made sure of rather than
            // left to the scheduling (pitfall 18): the rings end only once one
            // has completed; the hang net is the cap
            test_wait::eventually([&] { return cycles.load(std::memory_order_acquire) >= 1; });
            Ring::clear(me);
            left.fetch_add(held_slots(me));
            stolen.fetch_add(got);
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    collecting.store(false, std::memory_order_release);
    collector_thread.join();
    size_t lost = 0, twice = 0;
    for (auto& c : taken) {
        lost += c.load() == 0;
        twice += c.load() > 1;
    }
    EXPECT_EQ(lost, 0u);
    EXPECT_EQ(twice, 0u);
    EXPECT_EQ(total.load(), frames);
    EXPECT_GT(cycles.load(), 0u);   // a collection completed while the rings ran (each waited for one); the steals are a printed figure
    EXPECT_EQ(left.load(), 0u);
    std::printf("[ rings  ] %u rings, %u frames, %llu steals, %u cycles\n", rings, frames, (unsigned long long)stolen.load(), cycles.load());
}

// The same on the scheduler itself: as many tasks as the machine has cores
// (at least 8), each spawning 64 children at once and awaiting them, 1000
// rounds; the children's frames wait on the spawners' rings and are stolen
// by the other workers. Each child counts its run (none lost, none run twice)
TEST(Scheduler_Tests, ManySpawnersEachChildRunsOnce) {
    const unsigned spawners = std::max(8u, std::thread::hardware_concurrency());
    constexpr unsigned Children = 64, Rounds = 1000;
    const size_t runs_total = size_t(spawners) * Children * Rounds;
    auto runs = std::make_unique<std::atomic<uint8_t>[]>(runs_total);
    struct Child {
        static task<int> run(std::atomic<uint8_t>* slot) {
            slot->fetch_add(1, std::memory_order_relaxed);
            co_return 1;
        }
    };
    sgcl::vector<task<long>> tasks;   // handles hold tracked words: a managed vector
    for (unsigned k = 0; k < spawners; ++k) {
        tasks.push_back(spawn([](std::atomic<uint8_t>* mine) -> task<long> {
            long n = 0;
            sgcl::vector<task<int>> kids;
            kids.reserve(Children);
            for (unsigned r = 0; r < Rounds; ++r) {
                for (unsigned c = 0; c < Children; ++c) {
                    kids.push_back(spawn(Child::run(mine + r * Children + c)));
                }
                for (auto& c : kids) {
                    n += co_await c;
                }
                kids.clear();
            }
            co_return n;
        }(runs.get() + size_t(k) * Children * Rounds)));
    }
    long sum = 0;
    for (auto& t : tasks) {
        sum += t.wait();
    }
    EXPECT_EQ(size_t(sum), runs_total);
    size_t lost = 0, twice = 0;
    for (size_t i = 0; i < runs_total; ++i) {
        lost += runs[i].load() == 0;
        twice += runs[i].load() > 1;
    }
    EXPECT_EQ(lost, 0u);
    EXPECT_EQ(twice, 0u);
    sgcl::async::scheduler::stop();
}

// A finished task's frame is not held by the ring it was queued on: tasks
// spawned from a task (onto its worker's ring) keep a raw pointer to a node
// across a yield (a word of the frame no destructor nulls, as the frames of
// the HTTP server keep their requests); once they have finished and the
// workers are idle, the nodes are collected. Failed while the ring kept
// the words of the slots taken
TEST(Scheduler_Tests, AFinishedTasksFrameIsNotHeldByTheRing) {
    settle();
    const int before = Node::alive.load();
    sgcl::atomic<int> ran = {0};
    spawn([](sgcl::atomic<int>& ran) -> task<> {
        for (int i = 1; i <= 100; ++i) {
            sgcl::async::go([](sgcl::atomic<int>& ran, int v) -> task<> {
                tracked_ptr<Node> n = make_tracked<Node>(v);
                Node* volatile raw = n.get();   // in the frame, and left there by the end
                co_await sgcl::async::yield();
                ran += raw->value;
            }(ran, i));
        }
        co_return;
    }(ran)).wait();
    auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (ran.load() != 5050 && std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    EXPECT_EQ(ran.load(), 5050);
    sgcl::async::scheduler::stop();   // the workers idle, their stacks cleared
    settle();
    EXPECT_EQ(Node::alive.load(), before);
}

namespace {
    using Frame = sgcl::async::detail::Scheduler::Frame;
    using Global = sgcl::async::detail::Scheduler::Global;

    // A frame buffer as a coroutine's would be (a header, then one word
    // with the frame's number, odd: never an address), for the queue alone
    Frame numbered_frame(uint32_t id) {
        using namespace sgcl::detail;
        auto words = Maker<FrameWord[]>::make_tracked_data(FrameHeaderWords + 1).release();
        Frame f = sgcl::unique_ptr<FrameWord>(UniquePtr<FrameWord>(words));
        f.get()[FrameHeaderWords].word = (void*)(uintptr_t(id) << 1 | 1);
        return f;
    }

    uint32_t number_of(const Frame& f) {
        return uint32_t(uintptr_t(f.get()[sgcl::detail::FrameHeaderWords].word) >> 1);
    }
}

// The global queue (a concurrent::queue of frames, a node each) under
// eight producers pushing ranges of 1 to 64 new frames (the reactor's
// batches) and eight consumers popping one at a time and pushing a frame
// back a few times (a frame made ready again after its run). Every push is
// taken exactly once (a count per frame against the pushes it was given),
// and the queue ends empty
TEST(Scheduler_Tests, TheGlobalQueueTakesEveryPushOnce) {
    constexpr uint32_t Frames = 200'000;
    constexpr int Producers = 8, Consumers = 8;
    tracked_ptr<Global> q = make_tracked<Global>();
    std::vector<std::atomic<uint8_t>> taken(Frames);
    std::vector<uint8_t> again(Frames);                   // the pushes back each frame is given, written before its first push
    std::mt19937 seeds(20260927);
    for (auto& a : again) {
        a = uint8_t(seeds() % 4);
    }
    std::atomic<uint32_t> made = {0};
    std::atomic<uint32_t> producers_left = {Producers};
    std::atomic<uint64_t> pops = {0};
    uint64_t expected = Frames;
    for (auto a : again) {
        expected += a;
    }
    std::vector<std::thread> threads;
    for (int p = 0; p < Producers; ++p) {
        threads.emplace_back([&, p] {
            std::mt19937 rng(p + 1);
            Frame batch[64];
            for (;;) {
                uint32_t n = 1 + rng() % 64;
                uint32_t first = made.fetch_add(n);
                if (first >= Frames) {
                    break;
                }
                n = std::min(n, Frames - first);
                for (uint32_t i = 0; i < n; ++i) {
                    batch[i] = numbered_frame(first + i);
                }
                q->ready.push_range(batch, batch + n);
                for (uint32_t i = 0; i < n; ++i) {
                    batch[i] = nullptr;
                }
            }
            producers_left.fetch_sub(1);
        });
    }
    for (int c = 0; c < Consumers; ++c) {
        threads.emplace_back([&] {
            for (;;) {
                auto f = q->ready.try_pop();
                if (!f) {
                    if (!producers_left.load() && pops.load() == expected) {
                        break;
                    }
                    continue;
                }
                auto id = number_of(*f);
                auto n = taken[id].fetch_add(1) + 1;
                pops.fetch_add(1);
                if (n <= again[id]) {
                    q->ready.push(*f);   // made ready again: the same frame on the queue once more
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    size_t wrong = 0;
    for (uint32_t i = 0; i < Frames; ++i) {
        wrong += taken[i].load() != 1u + again[i];
    }
    EXPECT_EQ(wrong, 0u);
    EXPECT_EQ(pops.load(), expected);
    EXPECT_TRUE(q->ready.empty());
}

namespace {
    // A coroutine parked by putting its frame where a plain thread takes
    // it: the frame copied into the handoff (a copy of the promise's word:
    // a frame is a buffer, which a tracked_ptr is never made from by its
    // raw address), then the flag set, the thread's acquire its order
    struct Handoff {
        Frame frame;
        std::atomic<bool> full = {false};

        Frame take() {
            while (!full.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            Frame f = frame;
            frame = nullptr;
            full.store(false, std::memory_order_relaxed);
            return f;
        }
    };

    struct ParkHere {
        Handoff& handoff;

        bool await_ready() const noexcept {
            return false;
        }

        template<class P>
        void await_suspend(std::coroutine_handle<P> h) {
            handoff.frame = sgcl::detail::frame_of(h);
            handoff.full.store(true, std::memory_order_release);
        }

        void await_resume() const noexcept {
        }
    };
}

// A wake from off the workers (the reactor's, a timer's, a plain thread's)
// allocates one node of the global queue at most and nothing more: a task
// parks with its frame in a slot, a plain thread takes the frame and makes
// it ready, and waits for the next park. The node is 32 bytes (its link, the
// frame in an optional, the claim); an intrusive list through the frames,
// which allocated nothing, was measured and dropped (the global queue
// stays on its nodes). A frame handed to the inbox of a worker that looks
// for work (Scheduler::_hand_to_looker, DESIGN 855) allocates nothing, and
// the parker's worker looks for work after each park, so the count may be
// anything from zero up to a node a wake: only the upper bound is asserted
TEST(Scheduler_Tests, AWakeFromOffTheWorkersAllocatesAtMostOneNode) {
#if defined(SGCL_ASAN)
    constexpr size_t Wakes = 20'000, NodeBytes = 32 + 16;   // the node's slot holds a redzone under the address sanitizer (page_info.h: SlotSize)
#else
    constexpr size_t Wakes = 20'000, NodeBytes = 32;
#endif
    Handoff handoff;
    std::atomic<bool> stop = {false};
    std::atomic<uint64_t> rounds = {0};
    auto parker = spawn([](Handoff& handoff, std::atomic<bool>& stop, std::atomic<uint64_t>& rounds) -> task<> {
        while (!stop.load()) {
            co_await ParkHere{handoff};
            rounds.fetch_add(1);
        }
    }(handoff, stop, rounds));
    auto wake_once = [&] {
        sgcl::async::detail::enqueue(handoff.take(), false);   // not a worker: the global queue, or a looking worker's inbox
    };
    size_t bytes = managed_bytes_of(Wakes, wake_once);
    EXPECT_LE(bytes, Wakes * NodeBytes + config::page_size);   // counted in pages: 655 360 for 640 000
    stop = true;
    wake_once();
    parker.wait();
    EXPECT_GT(rounds.load(), 2 * Wakes);
    sgcl::async::scheduler::stop();
}

// A plain thread and a task in a rendezvous ping-pong, each of the
// thread's sends a wake from off the workers, through the global queue or
// a looking worker's inbox (DESIGN 855): the same frame on it again at
// every round, never lost, never twice
TEST(Scheduler_Tests, APlainThreadAndATaskPingPongThroughTheGlobalQueue) {
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
    const int n = 100'000;   // the sanitizer's pace
#else
    const int n = 1'000'000;
#endif
#else
    const int n = 1'000'000;
#endif
    sgcl::async::channel<int> ping, pong;
    auto echo = spawn([](sgcl::async::channel<int>& ping, sgcl::async::channel<int>& pong) -> task<long> {
        long sum = 0;
        while (auto v = co_await ping.receive()) {
            sum += *v;
            co_await pong.send(*v + 1);
        }
        co_return sum;
    }(ping, pong));
    long back = 0;
    for (int i = 0; i < n; ++i) {
        ping.send(i).wait();
        auto r = pong.receive().wait();
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, i + 1);
        back += *r;
    }
    ping.close();
    EXPECT_EQ(echo.wait(), long(n) * (n - 1) / 2);
    EXPECT_EQ(back, long(n) * (n + 1) / 2);
    sgcl::async::scheduler::stop();
}

// A wake from a thread outside the pool while workers look for work
// (DESIGN 855, Scheduler::_hand_to_looker): the frame goes to the inbox of
// the worker that ran it last when that one looks, else of another looker,
// and nobody is woken; with nobody looking it is not handed (the global
// queue and a sleeper's wake, enqueue's way). The tests below drive the
// hand-off from the test's thread as enqueue does, so that they know what
// was handed; each state they hand in is one that lasts (a look of a
// second, a worker held, a sleeper), checked before the hand
namespace {
    using Sched = sgcl::async::detail::Scheduler;

    // A frame parked in a handoff, taken within the hang net (null: the
    // task never parked again, which a lost wake would leave)
    Frame take_within(Handoff& h) {
        const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (!h.full.load(std::memory_order_acquire)) {
            if (std::chrono::steady_clock::now() > end) {
                return Frame();
            }
            std::this_thread::yield();
        }
        return h.take();
    }

    // Whether a worker of the pool's n other than `but` looks for work
    bool another_looks(Sched& s, unsigned n, unsigned but) {
        for (unsigned i = 0; i < n; ++i) {
            if (i != but && Ring::looking(s, i)) {
                return true;
            }
        }
        return false;
    }

    bool all_asleep() {
        auto st = sgcl::async::scheduler::get_statistics();
        return st.workers != 0 && st.sleeping == st.workers;
    }

    // What a task that parks again and again tells of its runs
    struct Runs {
        std::atomic<unsigned> on = {~0u};          // the worker of the last run
        std::atomic<int> count = {0};              // the runs so far
        std::atomic<bool> last = {false};          // the next run ends the task
        std::atomic<bool> hold_next = {false};     // the next run wakes the holder (into its worker's next slot)
        std::atomic<bool> sent = {false};          // that wake served the holder
        std::atomic<bool> handed = {false};        // the waker handed this run's frame to an inbox
        std::atomic<int> handed_runs = {0};        // the runs whose frame was handed
    };

    task<> parks_and_tells(tracked_ptr<Handoff> handoff, Runs& runs, sgcl::async::channel<int> hold) {
        for (;;) {
            runs.on.store(Sched::worker_index(), std::memory_order_relaxed);
            if (runs.handed.exchange(false)) {
                runs.handed_runs.fetch_add(1);
            }
            if (runs.hold_next.exchange(false)) {
                runs.sent.store(hold.try_send(1));   // the holder, waiting on the rendezvous, into this worker's next slot: it runs here after this park
            }
            runs.count.fetch_add(1, std::memory_order_release);
            if (runs.last.load()) {
                co_return;
            }
            co_await ParkHere{*handoff};
        }
    }

    // Holds its worker from its wake until released (a hang net on the hold)
    task<> holds_its_worker(sgcl::async::channel<int> hold, std::atomic<bool>& waiting, std::atomic<bool>& holding, std::atomic<unsigned>& on, std::atomic<bool>& release) {
        waiting.store(true);
        (void)co_await hold.receive();
        on.store(Sched::worker_index());
        holding.store(true);
        const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (!release.load() && std::chrono::steady_clock::now() < end) {
        }
    }

    // The frame back on the queues as a thread's wake puts it, the caller's
    // copy let go of
    void wake_from_here(Frame& f) {
        sgcl::async::detail::enqueue(std::exchange(f, Frame()), false);
    }
}

// Three workers, one task that parks into a handoff: nobody looking (not
// handed); its last worker looking (its inbox: the task runs there); its
// last worker refused a look by the limit of the lookers and asleep, another
// looking (with the reactor's queue in the workers: the other's inbox); its
// last worker busy with a task woken into its next slot, another looking
// (the other's inbox). Every state waited for as a condition
TEST(Scheduler_Tests, AWakeFromOutsideThePoolGoesToALooker) {
    constexpr unsigned N = 3;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    auto& s = sgcl::async::detail::scheduler_instance();
    sgcl::async::scheduler::set_workers(N);
    sgcl::async::channel<int> hold;   // a rendezvous: the holder's wake is a served receive
    std::atomic<bool> waiting = {false}, holding = {false}, release = {false};
    std::atomic<unsigned> held_on = {~0u};
    auto holder = spawn(holds_its_worker(hold, waiting, holding, held_on, release));
    tracked_ptr<Handoff> handoff = make_tracked<Handoff>();
    Runs runs;
    auto parker = spawn(parks_and_tells(handoff, runs, hold));
    Frame f = take_within(*handoff);
    ASSERT_TRUE(f);
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load(); }));

    // nobody looks: not handed, the frame left to the caller
    ASSERT_TRUE(test_wait::eventually(all_asleep));
    EXPECT_FALSE(Ring::hand_to_looker(s, f));
    ASSERT_TRUE(f);

    // from here a look lasts a second, so that a state below stays while
    // the test hands in it
    sgcl::async::scheduler::set_worker_spin(std::chrono::seconds(1));
    wake_from_here(f);   // nobody looks: the global queue and a sleeper woken, which wakes the next as it takes it
    f = take_within(*handoff);
    ASSERT_TRUE(f);

    // its last worker looks (past the limit of the lookers once, after its sleep)
    const unsigned k = runs.on.load();
    ASSERT_LT(k, N);
    ASSERT_TRUE(test_wait::eventually([&] { return Ring::looking(s, k); }));
    runs.handed = true;
    ASSERT_TRUE(Ring::hand_to_looker(s, f));
    f = take_within(*handoff);
    ASSERT_TRUE(f);
    EXPECT_EQ(runs.on.load(), k) << "handed to the worker that ran it last, which looked";
    EXPECT_EQ(runs.handed_runs.load(), 1);

#if SGCL_REACTOR_IN_WORKERS
    // the same worker, back from the task, is refused a look (one of the
    // three looks, two awake: _may_look) and sleeps: another's inbox
    ASSERT_TRUE(test_wait::eventually([&] { return Ring::asleep(s, k) && another_looks(s, N, k); }));
    runs.handed = true;
    ASSERT_TRUE(Ring::hand_to_looker(s, f));
    f = take_within(*handoff);
    ASSERT_TRUE(f);
    EXPECT_NE(runs.on.load(), k) << "its last worker was refused a look: another looker's inbox";
    EXPECT_EQ(runs.handed_runs.load(), 2);
#endif

    // its last worker busy: the run wakes the holder into the worker's next
    // slot, which it runs after the park; another worker woken to look
    runs.hold_next = true;
    wake_from_here(f);
    f = take_within(*handoff);
    ASSERT_TRUE(f);
    ASSERT_TRUE(runs.sent.load());
    const unsigned busy = runs.on.load();
    ASSERT_TRUE(test_wait::eventually([&] { return holding.load(); }));
    EXPECT_EQ(held_on.load(), busy);
    spawn([]() -> task<> { co_return; }()).wait();   // a worker to look: the one that ran it, or another the wake brought up
    ASSERT_TRUE(test_wait::eventually([&] { return another_looks(s, N, busy); }));
    EXPECT_FALSE(Ring::looking(s, busy));
    const int handed_before = runs.handed_runs.load();
    runs.handed = true;
    ASSERT_TRUE(Ring::hand_to_looker(s, f));
    f = take_within(*handoff);
    ASSERT_TRUE(f);
    EXPECT_NE(runs.on.load(), busy) << "its last worker was busy: another looker's inbox";
    EXPECT_EQ(runs.handed_runs.load(), handed_before + 1);

    release = true;
    holder.wait();
    runs.last = true;
    wake_from_here(f);
    parker.wait();
    sgcl::async::scheduler::set_worker_spin(spin);
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// A push into a busy worker's ring at the moment the last looker leaves
// with a hand-over, which wakes nobody by itself (the analogue of
// ABusyWorkersPushWakesASleeperWhenNobodyLooks): three workers, one held by
// task A, one looking, one asleep. At one signal A spawns R onto its own
// ring and the test's thread hands the parked task P to the looker; A and P
// then hold their workers until R starts, which only the sleeper can make
// happen. Either A's push sees nobody looking and wakes the sleeper, or the
// looker's look after its fence sees R and wakes it (_find_work, DESIGN
// 279): a lost wake leaves R in the ring for good and the round ends at its
// hang net, failed. 200 rounds, every one from every worker asleep
TEST(Scheduler_Tests, APushAtTheQuietExitOfTheLastLookerWakesASleeper) {
    constexpr unsigned N = 3;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    sgcl::async::scheduler::set_workers(N);
    tracked_ptr<Handoff> handoff = make_tracked<Handoff>();
    Runs runs;
    struct Round {
        std::atomic<bool> a_started = {false}, go = {false}, r_started = {false}, p_held = {false};
    };
    std::atomic<Round*> current = {nullptr};
    auto parker = spawn([](tracked_ptr<Handoff> handoff, std::atomic<Round*>& current, Runs& runs) -> task<> {
        for (;;) {
            if (runs.last.load()) {
                co_return;
            }
            if (Round* r = current.load()) {   // a round's run: hold this worker until R starts
                const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
                while (!r->r_started.load() && std::chrono::steady_clock::now() < end) {
                }
                r->p_held.store(r->r_started.load());
            }
            runs.count.fetch_add(1, std::memory_order_release);
            co_await ParkHere{*handoff};
        }
    }(handoff, current, runs));
    Frame f = take_within(*handoff);
    ASSERT_TRUE(f);
    for (int round = 0; round < 200; ++round) {
        Round r;
        ASSERT_TRUE(test_wait::eventually(all_asleep)) << "round " << round;
        sgcl::async::scheduler::set_worker_spin(std::chrono::seconds(1));   // the looker the cascade brings up looks until the hand-over
        current.store(&r);
        auto a = spawn([](Round& r) -> task<bool> {
            r.a_started.store(true);
            const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
            while (!r.go.load() && std::chrono::steady_clock::now() < end) {
            }
            auto child = spawn([](Round& r) -> task<> {   // onto this busy worker's ring
                r.r_started.store(true);
                co_return;
            }(r));
            while (!r.r_started.load() && std::chrono::steady_clock::now() < end) {   // this worker held: R waits for the sleeper
            }
            bool ran = r.r_started.load();
            co_await child;
            co_return ran;
        }(r));
        ASSERT_TRUE(test_wait::eventually([&] { return r.a_started.load(); })) << "round " << round;
        auto& s = sgcl::async::detail::scheduler_instance();
        ASSERT_TRUE(test_wait::eventually([&] { return another_looks(s, N, Sched::MaxWorkers); })) << "round " << round;
        r.go.store(true);
        wake_from_here(f);   // someone looks: the looker's inbox, as A pushes R
        sgcl::async::scheduler::set_worker_spin(spin);   // the looks after this round's short again: every worker asleep soon
        EXPECT_TRUE(a.wait()) << "round " << round << ": R waited in the busy worker's ring";
        f = take_within(*handoff);
        ASSERT_TRUE(f) << "round " << round;
        EXPECT_TRUE(r.p_held.load()) << "round " << round;
        current.store(nullptr);
    }
    runs.last = true;
    wake_from_here(f);
    parker.wait();
    sgcl::async::scheduler::set_worker_spin(spin);
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// stop() with a frame in an inbox: a worker takes what its inbox holds as
// it stops looking (_inbox_leave) and runs it before it leaves, so a task
// handed has run when stop() returns. Each round hands the parked task to
// a looker and stops at once: in some rounds the stop comes while the
// frame waits in the inbox, in others after its run; the task has run in
// each (30 rounds, a start each)
TEST(Scheduler_Tests, AStopWithAFrameInAnInboxRunsIt) {
    const auto spin = sgcl::async::scheduler::worker_spin();
    auto& s = sgcl::async::detail::scheduler_instance();
    tracked_ptr<Handoff> handoff = make_tracked<Handoff>();
    Runs runs;
    sgcl::async::channel<int> unused;
    sgcl::async::scheduler::set_worker_spin(std::chrono::seconds(1));   // the lookers look until the stop
    auto parker = spawn(parks_and_tells(handoff, runs, unused));
    Frame f = take_within(*handoff);
    ASSERT_TRUE(f);
    for (int round = 0; round < 30; ++round) {
        spawn([]() -> task<> { co_return; }()).wait();   // the workers running, and the one that ran it looks
        const unsigned n = sgcl::async::scheduler::workers();
        ASSERT_TRUE(test_wait::eventually([&] { return another_looks(s, n, Sched::MaxWorkers); })) << "round " << round;
        const int count = runs.count.load();
        runs.handed = true;
        if (Ring::hand_to_looker(s, f)) {
            sgcl::async::scheduler::stop();
            EXPECT_EQ(runs.count.load(), count + 1) << "round " << round << ": the frame in the inbox did not run before the stop's end";
        } else {
            runs.handed = false;   // the looker gone meanwhile: the queues, as any wake
            wake_from_here(f);
        }
        f = take_within(*handoff);
        ASSERT_TRUE(f) << "round " << round;
        sgcl::async::scheduler::stop();
    }
    runs.last = true;
    wake_from_here(f);
    parker.wait();
    sgcl::async::scheduler::set_worker_spin(spin);
    sgcl::async::scheduler::stop();
}

// A worker woken with a looker's credit for a frame of the global queue
// (an event from outside the pool that finds every worker asleep) wakes
// the next sleeper as it takes it, as before: only a hand-over to a worker
// that was looking already leaves the cascade (DESIGN 855). Every worker
// asleep, then a task from the test's thread that holds its worker: with
// nothing else queued a second worker comes to look while the first runs
// it (a look of a second: still looking when the test checks)
TEST(Scheduler_Tests, AWorkerWokenForTheGlobalQueueWakesTheNext) {
    constexpr unsigned N = 3;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    sgcl::async::scheduler::set_workers(N);
    for (int round = 0; round < 10; ++round) {
        spawn([]() -> task<> { co_return; }()).wait();   // the workers started
        ASSERT_TRUE(test_wait::eventually(all_asleep)) << "round " << round;
        sgcl::async::scheduler::set_worker_spin(std::chrono::seconds(1));
        std::atomic<bool> running = {false}, release = {false};
        auto t = spawn([](std::atomic<bool>& running, std::atomic<bool>& release) -> task<> {
            running.store(true);
            const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
            while (!release.load() && std::chrono::steady_clock::now() < end) {
            }
            co_return;
        }(running, release));
        ASSERT_TRUE(test_wait::eventually([&] { return running.load(); })) << "round " << round;
        EXPECT_TRUE(test_wait::eventually([] { return sgcl::async::scheduler::get_statistics().spinning >= 1; })) << "round " << round << ": the worker woken for the frame woke nobody";
        release = true;
        t.wait();
        sgcl::async::scheduler::set_worker_spin(spin);
        sgcl::async::scheduler::stop();   // the looker's second ended
    }
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// Every frame handed to an inbox runs, counted: four threads outside the
// pool wake a task of their own each, 20 000 times, through a looker's
// inbox when one takes it (the frames handed) and through the queues
// otherwise, while tasks on the workers spawn and await short tasks (the
// lookers come and go). Each task counts its runs and the runs of a frame
// handed; a frame lost leaves its thread at its hang net
TEST(Scheduler_Tests, EveryFrameHandedToAnInboxRuns) {
    constexpr int Threads = 4, Wakes = 20'000, Loaders = 4;
    auto& s = sgcl::async::detail::scheduler_instance();
    std::atomic<bool> load_on = {true};
    sgcl::vector<task<long>> loaders;   // handles hold tracked words: a managed vector
    for (int i = 0; i < Loaders; ++i) {
        loaders.push_back(spawn([](std::atomic<bool>& on) -> task<long> {
            long n = 0;
            while (on.load()) {
                std::array<task<int>, 8> kids;
                for (auto& k : kids) {
                    k = spawn(square(3));
                }
                for (auto& k : kids) {
                    n += co_await k;
                }
            }
            co_return n;
        }(load_on)));
    }
    struct Tally {
        int wakes = 0, handed = 0, runs = 0, handed_runs = 0;
        bool lost = false;
    };
    std::array<Tally, Threads> tally{};
    std::vector<std::thread> wakers;
    for (int t = 0; t < Threads; ++t) {
        wakers.emplace_back([&s, &tally, t] {
            tracked_ptr<Handoff> handoff = make_tracked<Handoff>();
            Runs runs;
            sgcl::async::channel<int> unused;
            auto parker = spawn(parks_and_tells(handoff, runs, unused));
            Frame f = take_within(*handoff);
            Tally& my = tally[t];
            for (int i = 0; i < Wakes && f; ++i) {
                runs.handed = true;
                if (Ring::hand_to_looker(s, f)) {
                    ++my.handed;
                } else {
                    runs.handed = false;
                    wake_from_here(f);
                }
                ++my.wakes;
                f = take_within(*handoff);
            }
            my.lost = !f;
            if (f) {
                runs.last = true;
                wake_from_here(f);
                parker.wait();
            }
            my.runs = runs.count.load();
            my.handed_runs = runs.handed_runs.load();
        });
    }
    for (auto& w : wakers) {
        w.join();
    }
    load_on = false;
    for (auto& l : loaders) {
        EXPECT_GT(l.wait(), 0);
    }
    int handed = 0;
    for (int t = 0; t < Threads; ++t) {
        const Tally& my = tally[t];
        EXPECT_FALSE(my.lost) << "thread " << t << ": a frame did not come back within the hang net";
        EXPECT_EQ(my.wakes, Wakes) << "thread " << t;
        EXPECT_EQ(my.runs, Wakes + 2) << "thread " << t << ": its first run, one a wake and the last (runs.last)";
        EXPECT_EQ(my.handed_runs, my.handed) << "thread " << t << ": the frames handed and the runs of frames handed";
        handed += my.handed;
    }
    std::printf("[ handed ] %d of %d wakes went through an inbox\n", handed, Threads * Wakes);
    sgcl::async::scheduler::stop();
}

// Many threads outside the pool start tasks at once while the workers go to
// sleep and wake: the load of a test of http's cache (24 plain threads, each
// sending requests through a client and reading the bodies) that, under the
// thread sanitizer, spun for 27 minutes in the hand-over to a looking
// worker while every other worker slept (DESIGN 1430). Twice as many threads
// as cores, each starting a short task and waiting for it, a pause now and
// then so that the workers' looks end and they sleep; every task runs, and
// every thread ends within the hang net
TEST(Scheduler_Tests, ManyThreadsOutsideThePoolStartTasksAsTheWorkersSleep) {
    const unsigned threads = 2 * std::max(4u, std::thread::hardware_concurrency());
    constexpr int Starts = 400;
    std::atomic<int> wrong = {0};
    std::atomic<unsigned> done = {0};
    std::atomic<bool> go = {false};
    std::vector<long long> slowest(threads, 0);   // plain data from the threads (pitfall 11), microseconds
    std::vector<std::thread> all;
    const auto began = std::chrono::steady_clock::now();
    for (unsigned t = 0; t < threads; ++t) {
        all.emplace_back([&, t] {
            while (!go.load()) {
                std::this_thread::yield();
            }
            for (int i = 0; i < Starts; ++i) {
                const auto start = std::chrono::steady_clock::now();
                if (spawn(square(i)).wait() != i * i) {
                    ++wrong;
                }
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
                slowest[t] = std::max<long long>(slowest[t], us);
                if (i % 16 == 15) {
                    std::this_thread::sleep_for(200us);   // the workers' looks end: some sleep before the next start
                }
            }
            done.fetch_add(1);
        });
    }
    go = true;
    const bool ended = test_wait::eventually([&] { return done.load() == threads; });
    EXPECT_TRUE(ended) << done.load() << " of " << threads << " threads ended within the hang net";
    for (auto& t : all) {
        t.join();
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    std::printf("[ starts ] %u threads x %d starts in %lld ms, the slowest start %lld us\n", threads, Starts, (long long)ms,
                *std::max_element(slowest.begin(), slowest.end()));
    EXPECT_EQ(wrong.load(), 0);
    sgcl::async::scheduler::stop();
}

// A hand-over from a thread outside the pool never waits for the lock of a
// looker's inbox (DESIGN 1430): a lock held means the inbox is being filled
// by another thread or emptied by its owner as it stops looking, and the
// thread passes that worker over (another looker's inbox, else the global
// queue), as it passes over one whose inbox is full. Three workers, a look
// of a second; once a worker looks, the test holds the inbox lock of every
// worker and another thread hands the parked task over: it returns while
// the locks are held, the task not handed, and the task then runs once
// through the queues. On the old code the thread waits for the lock: the
// round fails at the hang net. The look of a second is set before the
// task's first run, and a round finding nobody looking brings a worker up
// with a task of nothing: a look takes its length when it begins, so a
// worker that ran the task before the setting looked for the spin then in
// effect (20 us by default) and slept, and with the test's thread held
// meanwhile nothing woke a worker again (DESIGN 1668: round 0 at the hang
// net under the address sanitizer; with the test's thread held 50 ms
// there, every worker asleep in any build)
TEST(Scheduler_Tests, AHandOverPassesOverALookerWhoseInboxLockIsHeld) {
    constexpr unsigned N = 3;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    struct Restore {   // the spin and the workers given back also when an ASSERT ends the test early
        unsigned workers;
        decltype(sgcl::async::scheduler::worker_spin()) spin;
        ~Restore() {
            sgcl::async::scheduler::set_worker_spin(spin);
            sgcl::async::scheduler::set_workers(workers);
        }
    } restore{before, spin};
    auto& s = sgcl::async::detail::scheduler_instance();
    sgcl::async::scheduler::set_workers(N);
    tracked_ptr<Handoff> handoff = make_tracked<Handoff>();
    Runs runs;
    sgcl::async::channel<int> unused;
    sgcl::async::scheduler::set_worker_spin(std::chrono::seconds(1));   // a worker back from the task looks a second (or another, the one refused sleeps)
    auto parker = spawn(parks_and_tells(handoff, runs, unused));
    Frame f = take_within(*handoff);
    ASSERT_TRUE(f);
    for (int round = 0; round < 20; ++round) {
        ASSERT_TRUE(test_wait::eventually([&] {
            if (another_looks(s, N, Sched::MaxWorkers)) {
                return true;
            }
            spawn([]() -> task<> { co_return; }()).wait();   // nobody looks (the test's thread held past a look): the worker that runs this looks a second
            return another_looks(s, N, Sched::MaxWorkers);
        })) << "round " << round;
        const int count = runs.count.load();
        for (unsigned i = 0; i < N; ++i) {
            Ring::lock_inbox(s, i);
        }
        std::atomic<bool> returned = {false}, handed = {false};
        std::thread hander([&] {
            handed = Ring::hand_to_looker(s, f);
            returned = true;
        });
        const bool while_held = test_wait::eventually([&] { return returned.load(); });
        for (unsigned i = 0; i < N; ++i) {
            Ring::unlock_inbox(s, i);
        }
        hander.join();
        ASSERT_TRUE(while_held) << "round " << round << ": the hand-over waited for an inbox lock";
        EXPECT_FALSE(handed.load()) << "round " << round << ": handed into an inbox whose lock the test held";
        if (!handed) {
            wake_from_here(f);   // as enqueue does: the global queue, a looker takes it
        }
        f = take_within(*handoff);
        ASSERT_TRUE(f) << "round " << round;
        EXPECT_EQ(runs.count.load(), count + 1) << "round " << round;
    }
    runs.last = true;
    wake_from_here(f);
    parker.wait();
    sgcl::async::scheduler::stop();
}

#if SGCL_REACTOR_IN_WORKERS
// A task that a looking worker's own poll of the reactor's queue gives it
// wakes no other worker when no work waits elsewhere (DESIGN 884), as Go's
// netpoll(0) in findrunnable wakes no M: before, the last looker leaving
// with it woke a sleeper to look in its place, which then took the next event
// of the same exchange, so a ping-pong over a connection ran on two workers,
// each looking while the other ran. Two workers, a look of a second; a task
// R waits on a pipe's readability. Each round starts from the state where
// only R's worker can take the event: R waits, its worker W looks holding the
// seat at the reactor's queue (the one poller: the reactor's thread does not
// hold it, no worker sleeps in the queue), the other worker sleeps. A byte
// written: W's poll takes the event and keeps R (it ran R last), and R, run
// there, finds the other worker still asleep. The state is waited for as a
// condition; the rounds before it is first reached (the reactor's thread
// holds the seat at the start and hands the first events over) are not
// counted, nor a round within the window of a worker found away or one in
// which a worker is found away (the system stalled it: then the polled task
// wakes the other, DESIGN 884 point 5, the tests below). 20 counted rounds
TEST(Scheduler_Tests, ATaskALookersPollGivesItWakesNoOtherWorker) {
    constexpr unsigned N = 2;
    constexpr int Rounds = 20;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    auto& s = sgcl::async::detail::scheduler_instance();
    auto& seat = sgcl::async::detail::poll_seat;
    const uint64_t window = sgcl::detail::ticks_of_microseconds(sgcl::async::detail::PollSeat::WakeWindowUs);
    sgcl::async::scheduler::set_workers(N);
    int fd[2];
    ASSERT_EQ(::pipe(fd), 0);
    struct Seen {
        std::atomic<unsigned> on = {~0u};          // the worker of R's last run
        std::atomic<int> runs = {0};
        std::atomic<bool> waits = {false};         // R about to wait again (set before its co_await)
        std::atomic<bool> count = {false};         // this run is a counted round's
        std::atomic<int> woke = {0};               // counted runs that found the other worker awake
        std::atomic<bool> last = {false};
    };
    Seen seen;
    auto reader = spawn([](int rfd, Seen& seen, Sched& s) -> task<> {
        for (;;) {
            seen.waits.store(true);
            co_await sgcl::async::readable(rfd);
            seen.waits.store(false);
            const unsigned me = Sched::worker_index();
            if (seen.count.exchange(false)) {
                for (unsigned i = 0; i < N; ++i) {
                    if (i != me && !Ring::asleep(s, i)) {
                        seen.woke.fetch_add(1);
                    }
                }
            }
            char c = 0;
            [[maybe_unused]] auto n = ::read(rfd, &c, 1);
            seen.on.store(me);
            seen.runs.fetch_add(1, std::memory_order_release);
            if (seen.last.load()) {
                co_return;
            }
        }
    }(fd[0], seen, s));
    sgcl::async::scheduler::set_worker_spin(std::chrono::seconds(1));   // a look lasts while the test checks the state and writes
    // the state of a round: R waits, its worker looks with the seat, the other sleeps
    auto only_its_worker_polls = [&]() -> bool {
        const unsigned w = seen.on.load();
        if (w >= N || !seen.waits.load() || !Ring::looking(s, w) || seat.holder.load() != w + 1) {
            return false;
        }
        for (unsigned i = 0; i < N; ++i) {
            if (i != w && !Ring::asleep(s, i)) {
                return false;
            }
        }
        return true;
    };
    auto write_and_wait = [&](bool counted) {
        const int runs = seen.runs.load(std::memory_order_acquire);
        seen.count.store(counted);
        char c = 'x';
        [[maybe_unused]] auto n = ::write(fd[1], &c, 1);
        return test_wait::eventually([&] { return seen.runs.load(std::memory_order_acquire) > runs; });
    };
    // R's start; then the rounds. A round begins from the state above, which
    // comes, where it comes, as soon as R waits again on the worker that
    // ran it. Where it does not, the seat is moved on: the reactor's thread
    // holding it (as at the start, or kept after it handed R to a worker
    // that had stopped looking when the thread looked: under load, round
    // after round) is woken for nothing and gives it up to the looking
    // worker; the other worker holding it (woken for it), an event not
    // counted, one a looking worker polls, gives R to that worker
    ASSERT_TRUE(write_and_wait(false));
    int counted = 0;
    const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (counted < Rounds && std::chrono::steady_clock::now() < end) {
        if (!test_wait::eventually([&] { if (seat.holder.load() == sgcl::async::detail::PollSeat::Reactor) { seat.wake_poller(); } return only_its_worker_polls(); }, std::chrono::milliseconds(200))) {   // the reactor's thread, left the seat by a hand-over to a worker that stopped looking for it, gives it up when woken for nothing
            ASSERT_TRUE(write_and_wait(false));
            continue;
        }
        const unsigned w = seen.on.load();
        const uint64_t stamp = seat.away_at.load();
        if (sgcl::detail::cpu_ticks() - stamp < window) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;   // a worker found away lately (the system stalled one): the window's wake, the test below
        }
        const int woke = seen.woke.load();
        ASSERT_TRUE(write_and_wait(true)) << "round " << counted;
        if (seat.away_at.load() != stamp) {
            continue;   // a worker found away during this round: not counted
        }
        EXPECT_EQ(seen.on.load(), w) << "round " << counted << ": the poll's worker kept the task it ran last";
        ASSERT_EQ(seen.woke.load(), woke) << "round " << counted << ": the task the look's poll gave its worker woke the other";
        ++counted;
    }
    EXPECT_EQ(counted, Rounds) << "the rounds that began with R's worker polling alone";
    seen.last = true;
    ASSERT_TRUE(write_and_wait(false));
    reader.wait();
    ::close(fd[0]);
    ::close(fd[1]);
    sgcl::async::scheduler::set_worker_spin(spin);
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// A take-over of the seat by the reactor's thread restores the wake for a
// while (DESIGN 884 point 5): the thread takes the free seat when no worker
// has read the queue for a period, that is when the worker of the exchange
// was away (taken off its core, or in a long task), and for WakeWindowUs
// after it a task a look's own poll gives its worker wakes a sleeper to look,
// as every found task did before DESIGN 884; after the window the rule of the
// test above is back. Two workers, a look of half a second, a task R on a
// pipe as above. A round of the first half: from the state above (R waits,
// its worker W polls alone with the seat, the other sleeps) once the window
// of the last stamp has passed (in it, R's poll would wake the other worker,
// which would take the seat in the reactor's thread's place), a byte 'b' makes
// R run on W until the reactor's thread holds the seat (a condition, the net
// generous); R waits again and W looks without the seat; the thread is woken
// in its queue with nothing to dispatch (the user event of a worker's wake,
// which it ignores) and gives the seat up to the looking W, so the state is
// back with the other worker still asleep; a counted byte: W's poll gives it
// R, and R finds the other worker awake (woken to look). A round that took
// longer than the window is not judged. The second half, after the window:
// counted rounds as in the test above, R finds the other worker asleep; a
// round in which a worker was found away again meanwhile (the system stalled
// W during R's run: a take-over, or a late run) is not judged. 3 judged
// rounds a half, each half under its own net
TEST(Scheduler_Tests, ATakeOverByTheReactorsThreadRestoresTheWakeForAWhile) {
    constexpr unsigned N = 2;
    constexpr int Rounds = 3;
    using PollSeat = sgcl::async::detail::PollSeat;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    auto& s = sgcl::async::detail::scheduler_instance();
    auto& seat = sgcl::async::detail::poll_seat;
    const uint64_t window = sgcl::detail::ticks_of_microseconds(PollSeat::WakeWindowUs);
    sgcl::async::scheduler::set_workers(N);
    int fd[2];
    ASSERT_EQ(::pipe(fd), 0);
    ASSERT_EQ(::fcntl(fd[0], F_SETFL, ::fcntl(fd[0], F_GETFL) | O_NONBLOCK), 0);   // a resume without a byte never blocks the worker in read
    struct Seen {
        std::atomic<unsigned> on = {~0u};          // the worker of R's last run
        std::atomic<int> runs = {0};
        std::atomic<int> spurious = {0};           // resumes that found no byte
        std::atomic<bool> waits = {false};         // R about to wait again (set before its co_await)
        std::atomic<bool> count = {false};         // this run is a counted round's
        std::atomic<int> awake = {-1};             // the other workers the counted run found awake
        std::atomic<bool> taken = {false};         // the busy run ended with the reactor's thread holding the seat
        std::atomic<bool> stamped = {false};       // and the thread had stamped the time by then (the run itself, still going, had not)
        std::atomic<bool> last = {false};
    };
    Seen seen;
    auto reader = spawn([](int rfd, Seen& seen, Sched& s, std::atomic<uint32_t>& holder, std::atomic<uint64_t>& away) -> task<> {
        for (;;) {
            char c = 0;
            for (;;) {
                seen.waits.store(true);
                co_await sgcl::async::readable(rfd);
                seen.waits.store(false);
                if (::read(rfd, &c, 1) == 1) {
                    break;
                }
                seen.spurious.fetch_add(1);
            }
            const unsigned me = Sched::worker_index();
            if (seen.count.exchange(false)) {
                int awake = 0;
                for (unsigned i = 0; i < N; ++i) {
                    awake += i != me && !Ring::asleep(s, i);
                }
                seen.awake.store(awake);
            }
            if (c == 'b') {
                // busy on the worker the poll gave this task to, the seat free
                // and no worker reading the queue, until the reactor's thread
                // takes it (one or two periods; the net the hang net)
                const uint64_t before = away.load();
                const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
                while (holder.load(std::memory_order_seq_cst) != PollSeat::Reactor && std::chrono::steady_clock::now() < end) {
                }
                seen.taken.store(holder.load(std::memory_order_seq_cst) == PollSeat::Reactor);
                while (away.load() == before && std::chrono::steady_clock::now() < end) {   // the stamp follows the exchange that took the seat
                }
                seen.stamped.store(away.load() != before);
            }
            seen.on.store(me);
            seen.runs.fetch_add(1, std::memory_order_release);
            if (seen.last.load()) {
                co_return;
            }
        }
    }(fd[0], seen, s, seat.holder, seat.away_at));
    sgcl::async::scheduler::set_worker_spin(std::chrono::milliseconds(500));   // a look lasts while the test checks the state and writes
    struct End {   // on every way out, a failed ASSERT's too: R ended (it holds the test's frame), the pipe closed, the workers and the spin as before
        decltype(reader)& reader;
        Seen& seen;
        int* fd;
        decltype(spin) spin;
        unsigned before;
        ~End() {
            seen.last.store(true);
            char c = 'x';
            [[maybe_unused]] auto n = ::write(fd[1], &c, 1);
            reader.wait();
            ::close(fd[0]);
            ::close(fd[1]);
            sgcl::async::scheduler::set_worker_spin(spin);
            sgcl::async::scheduler::set_workers(before);
            sgcl::async::scheduler::stop();
        }
    } leave{reader, seen, fd, spin, before};
    auto state_text = [&]() {
        std::string t = "holder " + std::to_string(seat.holder.load()) + " waits " + std::to_string(seen.waits.load()) + " on " + std::to_string(seen.on.load())
            + " runs " + std::to_string(seen.runs.load()) + " spurious " + std::to_string(seen.spurious.load());
        for (unsigned i = 0; i < N; ++i) {
            t += " w" + std::to_string(i) + (Ring::looking(s, i) ? " looking" : "") + (Ring::asleep(s, i) ? " asleep" : "");
        }
        return t;
    };
    // the state of a round: R waits, one worker looks with the seat, every
    // other sleeps; that worker, or N. Not always R's last (the test above):
    // a worker late with its run, back while the other one it woke looks, is
    // refused its look (_may_look) and sleeps, and the looking one polls
    auto seated_looker = [&]() -> unsigned {
        const uint32_t holder = seat.holder.load();
        if (!seen.waits.load() || holder == 0 || holder > N || !Ring::looking(s, holder - 1)) {
            return N;
        }
        for (unsigned i = 0; i < N; ++i) {
            if (i != holder - 1 && !Ring::asleep(s, i)) {
                return N;
            }
        }
        return holder - 1;
    };
    auto write_and_wait = [&](char c, bool counted) {
        const int runs = seen.runs.load(std::memory_order_acquire);
        seen.count.store(counted);
        [[maybe_unused]] auto n = ::write(fd[1], &c, 1);
        return test_wait::eventually([&] { return seen.runs.load(std::memory_order_acquire) > runs; });
    };
    ASSERT_TRUE(write_and_wait('x', false));
    // the first half: within the window after a take-over, the polled task wakes the other worker
    int judged = 0;
    auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (judged < Rounds && std::chrono::steady_clock::now() < end) {
        unsigned w = N;
        if (!test_wait::eventually([&] { if (seat.holder.load() == PollSeat::Reactor) { seat.wake_poller(); } return (w = seated_looker()) < N; }, std::chrono::milliseconds(200))) {   // the reactor's thread, left the seat by a hand-over to a worker that stopped looking for it, gives it up when woken for nothing
            ASSERT_TRUE(write_and_wait('x', false));
            continue;
        }
        if (sgcl::detail::cpu_ticks() - seat.away_at.load() < window) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;   // the window of the last stamp open: the polled task of the round's first byte would wake the other worker (it would take the seat, or look through the run)
        }
        seen.taken.store(false);
        ASSERT_TRUE(write_and_wait('b', false)) << "round " << judged;
        ASSERT_TRUE(seen.taken.load()) << "round " << judged << ": the reactor's thread took the seat while R held its worker";
        EXPECT_TRUE(seen.stamped.load()) << "round " << judged << ": the take-over stamped the time";
        const uint64_t stamp = seat.away_at.load();
        EXPECT_NE(stamp, 0u);
        // R waits and W looks, without the seat; the reactor's thread, woken
        // in its queue for nothing, gives it up to the looking worker
        ASSERT_TRUE(test_wait::eventually([&] { return seen.waits.load() && Ring::looking(s, w); })) << "round " << judged << ": R waits and W looks; " << state_text();
        seat.wake_poller();
        ASSERT_TRUE(test_wait::eventually([&] {
            if (seat.holder.load() == PollSeat::Reactor) {
                seat.wake_poller();   // taken again while W, stalled, had not taken it: given up again
            }
            return (w = seated_looker()) < N;
        })) << "round " << judged << ": the seat back from the reactor's thread to the looking worker; " << state_text();
        seen.awake.store(-1);
        ASSERT_TRUE(write_and_wait('x', true)) << "round " << judged << "; " << state_text();
        if (sgcl::detail::cpu_ticks() - stamp >= window) {
            continue;   // the window passed before the round ended: not judged
        }
        EXPECT_EQ(seen.on.load(), w) << "round " << judged << ": the poll's worker kept the task it ran last";
        EXPECT_EQ(seen.awake.load(), 1) << "round " << judged << ": within the window the polled task woke the other worker; " << state_text();
        ++judged;
    }
    EXPECT_EQ(judged, Rounds) << "the rounds judged within the window of a take-over; " << state_text();
    // the second half: the window passed, the polled task wakes nobody again
    std::this_thread::sleep_for(std::chrono::microseconds(PollSeat::WakeWindowUs + PollSeat::WakeWindowUs / 4));
    judged = 0;
    end = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (judged < Rounds && std::chrono::steady_clock::now() < end) {
        unsigned w = N;
        if (!test_wait::eventually([&] { if (seat.holder.load() == PollSeat::Reactor) { seat.wake_poller(); } return (w = seated_looker()) < N; }, std::chrono::milliseconds(200))) {   // the reactor's thread, left the seat by a hand-over to a worker that stopped looking for it, gives it up when woken for nothing
            ASSERT_TRUE(write_and_wait('x', false));
            continue;
        }
        const uint64_t stamp = seat.away_at.load();
        if (sgcl::detail::cpu_ticks() - stamp < window) {
            ASSERT_TRUE(write_and_wait('x', false));
            continue;   // a worker found away since (the system stalled R's worker during its run): the window is open again
        }
        seen.awake.store(-1);
        ASSERT_TRUE(write_and_wait('x', true)) << "round " << judged;
        if (seat.away_at.load() != stamp) {
            continue;   // a worker found away during this round: not judged
        }
        EXPECT_EQ(seen.on.load(), w) << "round " << judged << ": the poll's worker kept the task it ran last";
        EXPECT_EQ(seen.awake.load(), 0) << "round " << judged << ": after the window the polled task woke nobody; " << state_text();
        ++judged;
    }
    EXPECT_EQ(judged, Rounds) << "the rounds judged after the window; " << state_text();
}

// A late run of a task a look's poll gave its worker restores the wake for a
// while too (DESIGN 884 point 5): a run longer than LateUs, measured by the
// worker from that look's end to the point where it is out of work again
// (before its next look, or the sleep of a look refused), says the worker was
// away (off its core, or in a long task), and for WakeWindowUs after it a
// polled task wakes a sleeper, as the test above shows for the take-over. Two
// workers, a look of half a second, R on a pipe as above. A round: from the
// state (R waits, one worker W polls alone with the seat, the other sleeps)
// once the window of the last stamp has passed, a byte 'l' makes R run for
// 1.2 times LateUs on W; R waits, and the time is
// stamped as soon as W is out of work (a take-over of the free seat by the
// reactor's thread meanwhile stamps it too, a worker found away either way;
// the thread, woken for nothing, gives the seat up). Then the state again,
// with W or, when W was refused its look while the other one it woke looked,
// the other worker polling; a counted byte, and R finds the other worker
// awake. A round that ended outside the window of the stamp, or in which the
// time was stamped again, is not judged. 3 judged rounds
TEST(Scheduler_Tests, ALateRunOfAPolledTaskRestoresTheWakeForAWhile) {
    constexpr unsigned N = 2;
    constexpr int Rounds = 3;
    using PollSeat = sgcl::async::detail::PollSeat;
    const unsigned before = sgcl::async::scheduler::workers();
    const auto spin = sgcl::async::scheduler::worker_spin();
    auto& s = sgcl::async::detail::scheduler_instance();
    auto& seat = sgcl::async::detail::poll_seat;
    const uint64_t window = sgcl::detail::ticks_of_microseconds(PollSeat::WakeWindowUs);
    sgcl::async::scheduler::set_workers(N);
    int fd[2];
    ASSERT_EQ(::pipe(fd), 0);
    ASSERT_EQ(::fcntl(fd[0], F_SETFL, ::fcntl(fd[0], F_GETFL) | O_NONBLOCK), 0);   // a resume without a byte never blocks the worker in read
    struct Seen {
        std::atomic<unsigned> on = {~0u};
        std::atomic<int> runs = {0};
        std::atomic<int> spurious = {0};
        std::atomic<bool> waits = {false};
        std::atomic<bool> count = {false};
        std::atomic<int> awake = {-1};
        std::atomic<bool> last = {false};
    };
    Seen seen;
    auto reader = spawn([](int rfd, Seen& seen, Sched& s) -> task<> {
        for (;;) {
            char c = 0;
            for (;;) {
                seen.waits.store(true);
                co_await sgcl::async::readable(rfd);
                seen.waits.store(false);
                if (::read(rfd, &c, 1) == 1) {
                    break;
                }
                seen.spurious.fetch_add(1);
            }
            const unsigned me = Sched::worker_index();
            if (seen.count.exchange(false)) {
                int awake = 0;
                for (unsigned i = 0; i < N; ++i) {
                    awake += i != me && !Ring::asleep(s, i);
                }
                seen.awake.store(awake);
            }
            if (c == 'l') {
                const uint64_t from = sgcl::detail::cpu_ticks();
                const uint64_t late = sgcl::detail::ticks_of_microseconds(PollSeat::LateUs + PollSeat::LateUs / 5);
                while (sgcl::detail::cpu_ticks() - from < late) {
                }
            }
            seen.on.store(me);
            seen.runs.fetch_add(1, std::memory_order_release);
            if (seen.last.load()) {
                co_return;
            }
        }
    }(fd[0], seen, s));
    sgcl::async::scheduler::set_worker_spin(std::chrono::milliseconds(500));
    struct End {   // on every way out, a failed ASSERT's too: R ended (it holds the test's frame), the pipe closed, the workers and the spin as before
        decltype(reader)& reader;
        Seen& seen;
        int* fd;
        decltype(spin) spin;
        unsigned before;
        ~End() {
            seen.last.store(true);
            char c = 'x';
            [[maybe_unused]] auto n = ::write(fd[1], &c, 1);
            reader.wait();
            ::close(fd[0]);
            ::close(fd[1]);
            sgcl::async::scheduler::set_worker_spin(spin);
            sgcl::async::scheduler::set_workers(before);
            sgcl::async::scheduler::stop();
        }
    } leave{reader, seen, fd, spin, before};
    auto state_text = [&]() {
        std::string t = "holder " + std::to_string(seat.holder.load()) + " waits " + std::to_string(seen.waits.load()) + " on " + std::to_string(seen.on.load())
            + " runs " + std::to_string(seen.runs.load()) + " spurious " + std::to_string(seen.spurious.load());
        for (unsigned i = 0; i < N; ++i) {
            t += " w" + std::to_string(i) + (Ring::looking(s, i) ? " looking" : "") + (Ring::asleep(s, i) ? " asleep" : "");
        }
        return t;
    };
    // the state of a round: R waits, one worker looks with the seat, every
    // other sleeps; that worker, or N. Not always R's last (the test above):
    // a worker late with its run, back while the other one it woke looks, is
    // refused its look (_may_look) and sleeps, and the looking one polls
    auto seated_looker = [&]() -> unsigned {
        const uint32_t holder = seat.holder.load();
        if (!seen.waits.load() || holder == 0 || holder > N || !Ring::looking(s, holder - 1)) {
            return N;
        }
        for (unsigned i = 0; i < N; ++i) {
            if (i != holder - 1 && !Ring::asleep(s, i)) {
                return N;
            }
        }
        return holder - 1;
    };
    auto write_and_wait = [&](char c, bool counted) {
        const int runs = seen.runs.load(std::memory_order_acquire);
        seen.count.store(counted);
        [[maybe_unused]] auto n = ::write(fd[1], &c, 1);
        return test_wait::eventually([&] { return seen.runs.load(std::memory_order_acquire) > runs; });
    };
    ASSERT_TRUE(write_and_wait('x', false));
    int judged = 0;
    const auto end = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (judged < Rounds && std::chrono::steady_clock::now() < end) {
        unsigned w = N;
        if (!test_wait::eventually([&] { if (seat.holder.load() == PollSeat::Reactor) { seat.wake_poller(); } return (w = seated_looker()) < N; }, std::chrono::milliseconds(200))) {   // the reactor's thread, left the seat by a hand-over to a worker that stopped looking for it, gives it up when woken for nothing
            ASSERT_TRUE(write_and_wait('x', false));
            continue;
        }
        if (sgcl::detail::cpu_ticks() - seat.away_at.load() < window) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;   // the window of the last stamp open: the polled task of the round's first byte would wake the other worker (it would take the seat, or look through the run)
        }
        const uint64_t before_run = seat.away_at.load();
        ASSERT_TRUE(write_and_wait('l', false)) << "round " << judged << "; " << state_text();
        // R waits, and W, out of work after the late run, stamped the time
        // before its next look or sleep (a take-over of the seat by the
        // reactor's thread meanwhile stamps it too: a worker found away either way)
        ASSERT_TRUE(test_wait::eventually([&] { return seen.waits.load() && seat.away_at.load() != before_run; })) << "round " << judged << ": R waits and the late run stamped the time; " << state_text();
        const uint64_t stamp = seat.away_at.load();
        ASSERT_TRUE(test_wait::eventually([&] {
            if (seat.holder.load() == PollSeat::Reactor) {
                seat.wake_poller();   // taken while no worker had the seat: given up to a looking worker
            }
            return (w = seated_looker()) < N;
        })) << "round " << judged << ": one worker polls alone again; " << state_text();
        seen.awake.store(-1);
        ASSERT_TRUE(write_and_wait('x', true)) << "round " << judged << "; " << state_text();
        if (sgcl::detail::cpu_ticks() - stamp >= window || seat.away_at.load() != stamp) {
            continue;   // the window passed before the round ended, or the stamp is another's (a take-over meanwhile): not judged
        }
        EXPECT_EQ(seen.on.load(), w) << "round " << judged << ": the poll's worker kept the task it ran last";
        EXPECT_EQ(seen.awake.load(), 1) << "round " << judged << ": within the window of a late run the polled task woke the other worker; " << state_text();
        ++judged;
    }
    EXPECT_EQ(judged, Rounds) << "the rounds judged within the window of a late run; " << state_text();
}
#endif

// set_workers at run time: the workers stopped and started again with the
// new number, the tasks run under each; set_worker_spin applies at once
TEST(Scheduler_Tests, SetWorkersAtRunTime) {
    const unsigned before = sgcl::async::scheduler::workers();   // started
    for (unsigned n : {3u, 1u, 5u, 2u}) {
        sgcl::async::scheduler::set_workers(n);
        EXPECT_EQ(sgcl::async::scheduler::workers(), n);
        EXPECT_EQ(sgcl::async::scheduler::get_statistics().workers, n);
        sgcl::vector<task<int>> tasks;   // handles hold tracked words: a managed vector
        for (int i = 0; i < 200; ++i) {
            tasks.push_back(sgcl::async::spawn(square(i)));
        }
        long sum = 0;
        for (auto& t : tasks) {
            sum += t.wait();
        }
        EXPECT_EQ(sum, 2646700);   // the squares of 0..199
    }
    sgcl::async::scheduler::set_workers(2);
    sgcl::async::scheduler::set_workers(2);                    // the same number: nothing
    EXPECT_EQ(sgcl::async::scheduler::workers(), 2u);
    const auto spin = sgcl::async::scheduler::worker_spin();
    sgcl::async::scheduler::set_worker_spin(std::chrono::microseconds(7));
    EXPECT_EQ(sgcl::async::scheduler::worker_spin(), std::chrono::microseconds(7));
    EXPECT_EQ(sgcl::async::spawn(square(6)).wait(), 36);
    sgcl::async::scheduler::set_worker_spin(spin);
    sgcl::async::scheduler::set_workers(before);
    EXPECT_EQ(sgcl::async::scheduler::workers(), before);
    sgcl::async::scheduler::stop();
}

namespace {
    using Frame = sgcl::async::detail::Scheduler::Frame;

    // Suspends its coroutine and hands its frame out, made ready by nobody
    struct HandOut {
        Frame* out;

        bool await_ready() const noexcept {
            return false;
        }

        template<class P>
        void await_suspend(std::coroutine_handle<P> h) {
            *out = sgcl::async::detail::frame_of(h);
        }

        void await_resume() const noexcept {
        }
    };

    task<int> parked(Frame* out, sgcl::atomic<int>* ran, int value) {
        co_await HandOut{out};
        ran->fetch_add(1);
        co_return value;
    }
}

// The tasks in the rings (and the next slots) of workers that a smaller
// set_workers takes away run after the start: the start hands them to the
// global queue. Two parked tasks, put while the scheduler is stopped into
// the ring and the next slot of worker 3 of 4, then two workers
TEST(Scheduler_Tests, TheRingsOfWorkersTakenAwayAreRun) {
    const unsigned before = sgcl::async::scheduler::workers();
    auto& s = sgcl::async::detail::scheduler_instance();
    sgcl::async::scheduler::set_workers(4);
    ASSERT_GE(Ring::rings(s), 4u);
    sgcl::atomic<int> ran = {0};
    Frame a, b;
    task<int> ta = sgcl::async::spawn(parked(&a, &ran, 10));
    task<int> tb = sgcl::async::spawn(parked(&b, &ran, 20));
    auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
    while ((!a || !b) && std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    ASSERT_TRUE(a && b);
    sgcl::async::scheduler::stop();
    Ring::Local& gone = Ring::local(s, 3);
    Ring::push(s, gone, std::move(a));
    gone.next = std::move(b);
    a = nullptr;
    b = nullptr;
    sgcl::async::scheduler::set_workers(2);                    // stopped: taken by the next start
    EXPECT_EQ(sgcl::async::scheduler::workers(), 2u);          // the start
    EXPECT_EQ(ta.wait(), 10);
    EXPECT_EQ(tb.wait(), 20);
    EXPECT_EQ(ran.load(), 2);
    EXPECT_EQ(gone.head.load(), gone.tail.load());
    EXPECT_EQ(held_slots(gone), 0u);
    EXPECT_FALSE(gone.next);
    sgcl::async::scheduler::set_workers(4);                    // and back: the ring is a worker's again
    EXPECT_EQ(sgcl::async::spawn(square(9)).wait(), 81);
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// blocking_pool::set_threads: the cap from now on
TEST(Scheduler_Tests, BlockingPoolSetThreads) {
    const unsigned before = sgcl::async::blocking_pool::max_threads();
    sgcl::async::blocking_pool::set_threads(3);
    EXPECT_EQ(sgcl::async::blocking_pool::max_threads(), 3u);
    sgcl::vector<sgcl::async::blocking_task<int>> jobs;
    for (int i = 0; i < 12; ++i) {
        jobs.push_back(sgcl::async::spawn_blocking([i] { return i; }));
    }
    int sum = 0;
    for (auto& j : jobs) {
        sum += j.wait();
    }
    EXPECT_EQ(sum, 66);
    EXPECT_LE(sgcl::async::blocking_pool::get_statistics().threads, 3u);
    sgcl::async::blocking_pool::set_threads(before);
    EXPECT_EQ(sgcl::async::blocking_pool::max_threads(), before);
    sgcl::async::scheduler::stop();
}

// The processor's counter the spins run on (core/detail/ticks.h): never
// backwards, and its rate the steady clock's within 5% over 10 ms
TEST(Scheduler_Tests, TheSpinsCounterIsMonotonicAndAtItsRate) {
    uint64_t last = sgcl::detail::cpu_ticks();
    for (int i = 0; i < 1'000'000; ++i) {
        const uint64_t now = sgcl::detail::cpu_ticks();
        ASSERT_GE(now, last);
        last = now;
    }
    EXPECT_GT(sgcl::detail::ticks_per_microsecond(), 0.0);
    // Each end a pair of readings with nothing between them: the counter's
    // read between two of the clock's, taken again until the two are
    // within 20 us. Read one after the other, a thread preempted between
    // the reads (a loaded machine: a millisecond is a tenth of the span)
    // put the preemption into one measure and not the other
    struct Pair {
        std::chrono::steady_clock::time_point at;
        uint64_t ticks;
    };
    auto read_pair = [] {
        Pair p{};
        for (int i = 0; i < 1000; ++i) {
            const auto a = std::chrono::steady_clock::now();
            p.ticks = sgcl::detail::cpu_ticks();
            const auto b = std::chrono::steady_clock::now();
            p.at = a + (b - a) / 2;
            if (b - a < 20us) {
                break;
            }
        }
        return p;
    };
    const Pair first = read_pair();
    while (std::chrono::steady_clock::now() - first.at < 10ms) {
    }
    const Pair second = read_pair();
    const double us = std::chrono::duration<double, std::micro>(second.at - first.at).count();
    const double measured = double(second.ticks - first.ticks) / sgcl::detail::ticks_per_microsecond();
    EXPECT_NEAR(measured / us, 1.0, 0.05) << measured << " us of ticks against " << us << " us";
    EXPECT_EQ(sgcl::detail::ticks_of_microseconds(20), sgcl::detail::ticks_per_second() * 20 / 1'000'000);
}

namespace {
    // The start of a worker's thread refused, as std::thread refuses one
    // when the system has no thread to give (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    bool refuse_second_thread(unsigned i) noexcept {
        return i == 1 && refuse_thread(i);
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

// A start of the workers that fails part-way: the workers started are
// joined again and the std::system_error is the caller's; the next start
// makes the number asked for, no more
TEST(Scheduler_Tests, AStartThatFailsLeavesNoWorkerBehind) {
    const unsigned before = sgcl::async::scheduler::workers();
    sgcl::async::scheduler::stop();
    sgcl::async::scheduler::set_workers(3);                    // stopped: what the next start takes
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_second_thread);
    EXPECT_THROW((void)sgcl::async::scheduler::workers(), std::system_error);
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(sgcl::async::scheduler::get_statistics().workers, 0u);   // not running
    EXPECT_EQ(sgcl::async::scheduler::workers(), 3u);
    EXPECT_EQ(sgcl::async::spawn(square(5)).wait(), 25);
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// A wake that has to start the workers and cannot: the std::system_error
// is the waker's, and the task it woke is not lost: queued before the
// start, it runs when the workers next start
TEST(Scheduler_Tests, AWakeThatCannotStartTheWorkersLosesNoTask) {
    sgcl::async::scheduler::stop();
    sgcl::async::channel<int> ch(1);
    auto t = [](sgcl::async::channel<int> ch) -> task<int> {
        co_return *co_await ch.receive();
    }(ch);
    t.resume();                                                // by hand, on this thread, to its wait
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    EXPECT_THROW((void)ch.try_send(5), std::system_error);     // delivered; the wake could not start the workers
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_FALSE(t.done());
    (void)sgcl::async::scheduler::workers();                   // started: the task queued runs
    ASSERT_TRUE(soon([&] { return t.done(); }));
    EXPECT_EQ(t.result(), 5);
    sgcl::async::scheduler::stop();
}

// DESIGN 563: a worker that runs out of work clears the dead part of its
// stack right before it sleeps in the kernel, so the words its last task
// (and its own look for work) left there do not keep that task's objects
// alive until the worker's next run. The task leaves the address of a large
// object on the worker's stack, in its own frame and a callee's, just below
// the worker's loop; with the worker asleep, a full collection takes the
// object. A guard: the look's clear (_find_work) took these words before
// too; what it did not is in the test after this one.
namespace {
    struct LargeInFrame {
        LargeInFrame() { ++alive; }
        ~LargeInFrame() { --alive; }
        std::array<std::byte, 32 * 1024> bytes{};
        inline static std::atomic<int> alive = {0};
    };

    SGCL_NOINLINE void leave_words(const void* p) {
        void* volatile words[256];
        for (auto& w : words) {
            w = const_cast<void*>(p);
        }
    }
}

TEST(Scheduler_Tests, AnIdleWorkerHoldsNothingOfItsLastTask) {
    static std::atomic<bool> done = {false};
    done = false;
    LargeInFrame::alive = 0;
    off_frame([] {
        go([]() -> task<> {
            LargeInFrame* raw = nullptr;
            {
                auto big = sgcl::make_tracked<LargeInFrame>();
                raw = big.get();
                void* volatile words[128];         // on the worker's stack, just below its loop (not kept across a suspension)
                for (auto& w : words) {
                    w = raw;
                }
                leave_words(raw);                  // and a callee's below
            }
            co_await sgcl::async::yield();         // raw a word of the coroutine's frame now, kept across the suspension
            leave_words(raw);
            done = true;
        }());
    });
    (void)test_wait::eventually([&] { return done.load(); });
    ASSERT_TRUE(done.load());
    // the worker asleep a moment after the task's end: a collection at
    // each look until then, with a hang net (100 looks 5 ms apart before,
    // which a loaded machine's worker could outlast)
    EXPECT_TRUE(test_wait::eventually([] {
        std::this_thread::sleep_for(5ms);
        collector::clear_stack();
        collector::force_collect(true);
        return LargeInFrame::alive.load() == 0;
    }));
}

// What a worker runs on its way to the sleep, after its look for work (the
// idle hook: slog's buffered lines written), lies just below the worker's
// loop, where the sleep's own frame comes next: the look's clear has been
// and gone, and the words it leaves kept their objects alive while the
// worker slept (the connection of H2Client_Tests.AClosedConnectionIsGarbageAtOnce,
// held by a word the look's spin left there), until the clear moved to the
// sleep itself (DESIGN 563). The hook leaves the address of an object at
// every call (a number: it never reads the object); once every worker sleeps
// and the object's last root is gone, a full collection takes it.
namespace {
    std::atomic<uintptr_t> address_to_leave = {0};   // inverted: not a root
    std::atomic<int> hook_calls = {0};

    SGCL_NOINLINE void hook_leaves_words(unsigned) {
        leave_words((const void*)~address_to_leave.load());
        ++hook_calls;
    }
}

TEST(Scheduler_Tests, AnIdleWorkerHoldsNothingOfWhatRanBeforeItsSleep) {
    LargeInFrame::alive = 0;
    hook_calls = 0;
    auto root = std::make_unique<root_ptr<LargeInFrame>>(nullptr);
    off_frame([&] {
        *root = sgcl::make_tracked<LargeInFrame>();
        address_to_leave = ~(uintptr_t)root->get();
    });
    sgcl::async::detail::worker_idle_hook.store(&hook_leaves_words, std::memory_order_relaxed);
    EXPECT_EQ(spawn(square(3)).wait(), 9);   // the workers it woke run out of work after it, through the hook
    (void)test_wait::eventually([&] { return hook_calls.load() != 0; });
    ASSERT_GT(hook_calls.load(), 0);
    std::this_thread::sleep_for(20ms);       // those workers in their sleep
    sgcl::async::detail::worker_idle_hook.store(nullptr, std::memory_order_relaxed);
    root.reset();
    // a collection at each look until then, with a hang net (100 looks
    // 5 ms apart before, which a loaded machine's worker could outlast)
    EXPECT_TRUE(test_wait::eventually([] {
        std::this_thread::sleep_for(5ms);
        collector::clear_stack();
        collector::force_collect(true);
        return LargeInFrame::alive.load() == 0;
    }));
}

// The start of a task by its co_await and the end of a task its awaiter
// waits for go on by a symmetric transfer on a worker (coroutine.h:
// task::awaiter, final_awaiter; DESIGN 876): the frame runs at once, on
// the core it was made ready on, and the worker's next slot is left to a
// wake. What the transfer must keep, checked here: the stack does not grow
// with the chain, the other tasks of the worker are not starved by it, and
// a frame whose only holder was the word it was taken from lives while it runs.
namespace {
    task<int> at_once(int v) {
        co_return v;
    }

    // The stack a chain of awaits took on its worker: the stack pointer at
    // the outermost level, the deepest any level went below it on the same
    // stack, and how many places were measured there (plain integers on the
    // test's stack, written by the worker, read after the wait)
    struct ChainStack {
        uintptr_t bottom = 0;
        uintptr_t deepest = 0;
        long measured = 0;
    };

    SGCL_NOINLINE void measure(ChainStack& s) {
        const uintptr_t sp = sgcl::detail::os::stack_pointer();
        if (s.bottom == 0) {
            s.bottom = sp;
        }
        if (sgcl::detail::current_thread().on_stack(reinterpret_cast<void*>(s.bottom))) {
            s.deepest = std::max(s.deepest, sp < s.bottom ? s.bottom - sp : 0);
            ++s.measured;
        }
    }

    // Every level measured where it starts (after the transfer that started
    // it) and where its await returns (after the transfer from the end of
    // the level below): the two places a chain of transfers nests in
    task<long> depth(long n, ChainStack& s) {
        measure(s);
        if (n == 0) {
            co_return 0;
        }
        const long below = co_await depth(n - 1, s);
        measure(s);
        co_return 1 + below;
    }

    task<> set_flag(std::atomic<bool>& flag) {
        flag = true;
        co_return;
    }

    // Awaits tasks that end at once until a task spawned onto its own
    // worker's queue runs, or a bound far past the chain's (61 hand-overs)
    task<long> await_until_the_other_runs(std::atomic<bool>& other) {
        auto o = spawn(set_flag(other));   // from a worker: on its ring, behind nothing
        long n = 0;
        while (!other.load() && n < 50'000'000) {
            n += co_await at_once(1);
        }
        co_await o;
        co_return n;
    }

    // The awaiter of a task that ends between the awaiter's await_ready
    // and its await_suspend, as one another thread ends in that window
    // does: here the task runs by hand to its end in between, so the race
    // is the test's choice, and await_suspend finds the task done and goes
    // on in the awaiting coroutine itself
    struct EndedInBetween {
        explicit EndedInBetween(task<int> t)
        : _t(std::move(t)), _aw(_t.operator co_await()) {
        }

        bool await_ready() {
            const bool ready = _aw.await_ready();   // not done: it never ran
            _t.resume();                            // done, on this thread
            return ready;
        }

        template<class P>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) {
            return _aw.await_suspend(h);
        }

        int await_resume() {
            return _aw.await_resume();
        }

        task<int> _t;
        decltype(std::declval<task<int>&>().operator co_await()) _aw;
    };

    // The worker's depth after each such await (plain integers on the
    // test's stack, written by the worker, read after the wait): the
    // deepest, and how many times the loop resumed the coroutine (a depth
    // lower than the one before)
    struct GoesOn {
        uint32_t deepest = 0;
        long by_the_loop = 0;
    };

    task<long> await_tasks_ended_in_between(long n, GoesOn& g) {
        long sum = 0;
        uint32_t last = 0;
        for (long i = 0; i < n; ++i) {
            sum += co_await EndedInBetween(at_once(1));
            const uint32_t d = sgcl::async::detail::SchedulerRingAccess::depth();
            g.deepest = std::max(g.deepest, d);
            g.by_the_loop += d < last;
            last = d;
        }
        co_return sum;
    }

    task<> await_with_a_node(std::atomic<long>& sum, std::atomic<bool>& done) {
        tracked_ptr<Node> node = make_tracked<Node>(1);
        for (int i = 0; i < 200'000; ++i) {
            sum += co_await at_once(node->value);   // a dead frame would read -1, or crash
        }
        done = true;
    }
}

// A chain of a hundred thousand awaits, each level started by its awaiter
// and ending into it: every start and every end a transfer. Where the
// compiler makes the transfer a tail call (clang, at every level of
// optimisation) the stack stays as it is; where it makes it a call (g++ at
// -O0) every transfer nests one resume frame, and the worker's depth
// (Scheduler::TransferDepth, 64) sends the frame through its next slot to
// its loop before the stack grows further: the stack below the outermost
// level stays under 64 frames of 1 KB each, a generous size for a resume
// frame (a model of the chain under g++ -O0 nests 80 B a transfer), where
// the chain without the bound needs 200 000 frames, 16 MB at those 80 B,
// past a worker's stack. With clang this test shows the fixed stack and
// that the chain's frames, sent to the loop every 64 transfers, all run
TEST(Scheduler_Tests, ADeepChainOfAwaitsRunsOnAFixedStack) {
    ChainStack s;
    EXPECT_EQ(spawn(depth(100'000, s)).wait(), 100'000);
    EXPECT_GT(s.measured, 0);   // the outermost level's own, at least
    RecordProperty("stack_below_the_outermost_level_bytes", std::to_string(s.deepest));   // in --gtest_output=xml
    EXPECT_LT(s.deepest, uintptr_t(sgcl::async::detail::SchedulerRingAccess::transfer_depth) * 1024);
    sgcl::async::scheduler::stop();
}

// An awaiter that finds the task done in await_suspend, after await_ready
// found it running (another thread ended it in between), resumes the
// awaiting coroutine itself by the handle it returns: where the compiler
// makes that a call (g++ at -O0) it nests one resume frame, as a transfer
// does, so it counts in the worker's depth as a transfer: at 64 the
// coroutine goes through the next slot to the loop, which resumes it with
// the depth at 0. Ten thousand such awaits in a row: the depth reaches 64
// and no more, and the loop resumes the coroutine once every 65 awaits (64
// at once, the 65th through the loop), 10 000 / 65 = 153 times; uncounted,
// the depth stays 0 and the stack of such a run has no bound
TEST(Scheduler_Tests, ATaskEndedBeforeItsAwaiterSuspendsCountsInTheDepth) {
    constexpr long N = 10'000;
    constexpr uint32_t D = sgcl::async::detail::SchedulerRingAccess::transfer_depth;
    GoesOn g;
    EXPECT_EQ(spawn(await_tasks_ended_in_between(N, g)).wait(), N);
    EXPECT_EQ(g.deepest, D);
    EXPECT_EQ(g.by_the_loop, N / (D + 1));
    sgcl::async::scheduler::stop();
}

// One worker, a task that awaits tasks that end at once and so never waits
// on anything else, and a task it spawned onto that worker's ring: the
// chain of transfers is bounded as the next slot's is, so the ring gets its
// turn and the other task runs while the loop goes on: after at most
// NextChain (61) hand-overs, two to an await (its start, its end), so the
// loop has awaited fewer than 61 tasks by then; 1000 leaves room for a
// count that starts a few hand-overs early; a chain without the bound
// would hold the worker until the loop's own 50 million
TEST(Scheduler_Tests, ALoopOfAwaitsLetsTheOtherTasksOfItsWorkerRun) {
    const unsigned before = sgcl::async::scheduler::workers();
    sgcl::async::scheduler::set_workers(1);
    std::atomic<bool> other = {false};
    const long n = spawn(await_until_the_other_runs(other)).wait();
    EXPECT_TRUE(other.load());
    EXPECT_LT(n, 1000);   // the other task ran within the chain's bound
    sgcl::async::scheduler::set_workers(before);
    sgcl::async::scheduler::stop();
}

// A task let go of (go) has no holder but the word that made it ready: at
// the end of the task it awaits, that word is the awaited task's, nulled
// there, and the worker holds the frame it goes on in by the transfer.
// Collections all along: a frame taken would read its node dead, or crash.
// A guard, not a test that fails without the worker's hold (Local::running):
// the hold covers the frame only while it runs, and a running coroutine
// addresses its frame from a register or a slot of the worker's stack for
// the whole run, which the collector scans conservatively, so the frame is
// found there too (with the hold removed in a scratch copy, 10 runs of 10
// pass). The hold makes the frame's life its own, not that scan's
TEST(Scheduler_Tests, ATaskLetGoOfLivesThroughItsTransfers) {
    std::atomic<long> sum = {0};
    std::atomic<bool> done = {false};
    off_frame([&] {
        go(await_with_a_node(sum, done));
    });
    EXPECT_TRUE(test_wait::eventually([&] {
        collector::force_collect(true);
        return done.load();
    }));
    EXPECT_EQ(sum.load(), 200'000);
    sgcl::async::scheduler::stop();
}
