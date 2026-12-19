//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/async/barrier_state.h>   // BarrierState::arrived

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    // The arrivals of the barrier's current phase, read from its state (the
    // handle is the one word of a tracked_ptr to it): a test that orders
    // arrivals waits on them instead of sleeping for them
    uint64_t arrived(const async::barrier& b) {
        using Ptr = sgcl::tracked_ptr<async::detail::BarrierState>;
        static_assert(sizeof(async::barrier) == sizeof(Ptr));
        const Ptr& s = *reinterpret_cast<const Ptr*>(&b);
        return async::detail::BarrierState::arrived(s->word.load());
    }

    // A participant: in every round it writes its slot, waits, then checks
    // that every participant wrote this round (nobody passed the barrier
    // early), and waits again before the next round's writes
    struct Rounds {
        std::atomic<int> slots[16] = {};
        std::atomic<int> wrong = 0;
        std::atomic<int> leaders = 0;
    };

    async::task<> participant(async::barrier b, Rounds& r, int id, int n, int rounds) {
        for (int round = 1; round <= rounds; ++round) {
            r.slots[id] = round;
            if (co_await b.arrive_and_wait()) {
                ++r.leaders;
            }
            for (int k = 0; k < n; ++k) {
                if (r.slots[k].load() < round) {
                    ++r.wrong;
                }
            }
            co_await b.arrive_and_wait();
        }
    }
}

TEST(Barrier_Test, ParticipantsAndPhases) {
    async::barrier b(3);
    EXPECT_EQ(b.expected(), 3u);
    EXPECT_EQ(b.phase(), 0u);
    EXPECT_THROW(async::barrier(0), std::invalid_argument);
    EXPECT_THROW(async::barrier(size_t(1) << 21), std::invalid_argument);
    async::barrier most((size_t(1) << 21) - 1);
    EXPECT_EQ(most.expected(), (size_t(1) << 21) - 1);
    async::barrier one(1);
    EXPECT_TRUE(one.arrive_and_wait().wait());   // the only one: the last at once
    EXPECT_TRUE(one.arrive_and_wait().wait());
    EXPECT_EQ(one.phase(), 2u);
}

TEST(Barrier_Test, CopiesShareTheBarrier) {
    async::barrier a(2);
    async::barrier b = a;
    async::barrier c(2);
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == c);
    std::thread t([&] {
        async::barrier mine = b;
        mine.arrive_and_wait().wait();
    });
    a.arrive_and_wait().wait();
    t.join();
    EXPECT_EQ(a.phase(), 1u);
}

TEST(Barrier_Test, TasksWaitForEachOtherEveryPhase) {
    constexpr int n = 8, rounds = 200;
    async::barrier b(n);
    Rounds r;
    std::vector<async::task<>> ts;
    for (int i = 0; i < n; ++i) {
        ts.push_back(async::spawn(participant(b, r, i, n, rounds)));
    }
    for (auto& t : ts) {
        t.wait();
    }
    EXPECT_EQ(r.wrong.load(), 0);
    EXPECT_EQ(r.leaders.load(), rounds);   // one last arrival per phase
    EXPECT_EQ(b.phase(), (uint64_t)2 * rounds);
    async::scheduler::stop();
}

TEST(Barrier_Test, ThreadsAndTasksTogether) {
    constexpr int rounds = 300;
    async::barrier b(4);
    Rounds r;
    std::vector<async::task<>> ts;
    for (int i = 0; i < 2; ++i) {
        ts.push_back(async::spawn(participant(b, r, i, 4, rounds)));
    }
    std::vector<std::thread> threads;
    for (int i = 2; i < 4; ++i) {
        threads.emplace_back([&, i] {
            async::barrier mine = b;
            for (int round = 1; round <= rounds; ++round) {
                r.slots[i] = round;
                if (mine.arrive_and_wait().wait()) {
                    ++r.leaders;
                }
                for (int k = 0; k < 4; ++k) {
                    if (r.slots[k].load() < round) {
                        ++r.wrong;
                    }
                }
                mine.arrive_and_wait().wait();
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    for (auto& t : ts) {
        t.wait();
    }
    EXPECT_EQ(r.wrong.load(), 0);
    EXPECT_EQ(r.leaders.load(), rounds);
    async::scheduler::stop();
}

TEST(Barrier_Test, TheCompletionRunsBeforeAnyoneGoes) {
    std::atomic<int> phases = 0;
    std::atomic<int> wrong = 0;
    async::barrier b(3, [&] { ++phases; });
    std::vector<async::task<>> ts;
    for (int i = 0; i < 3; ++i) {
        ts.push_back(async::spawn([](async::barrier b, std::atomic<int>& phases, std::atomic<int>& wrong) -> async::task<> {
            for (int round = 1; round <= 50; ++round) {
                co_await b.arrive_and_wait();
                if (phases.load() < round) {
                    ++wrong;
                }
            }
        }(b, phases, wrong)));
    }
    for (auto& t : ts) {
        t.wait();
    }
    EXPECT_EQ(phases.load(), 50);
    EXPECT_EQ(wrong.load(), 0);
    async::scheduler::stop();
}

TEST(Barrier_Test, ACompletionThatThrowsReachesTheLastOnly) {
    async::barrier b(2, [] { throw std::runtime_error("completion"); });
    std::atomic<bool> other_ok = false;
    std::thread t([&] {
        async::barrier mine = b;
        try {
            mine.arrive_and_wait().wait();
            other_ok = true;
        } catch (...) {
            other_ok = false;
        }
    });
    // the other arrived first, waited for and not slept for (20 ms before,
    // after which a thread not yet run made this arrival the first)
    ASSERT_TRUE(test_wait::eventually([&] { return arrived(b) == 1; }));
    EXPECT_THROW(b.arrive_and_wait().wait(), std::runtime_error);   // the last: ran it
    t.join();
    EXPECT_TRUE(other_ok.load());
    EXPECT_EQ(b.phase(), 1u);
}

TEST(Barrier_Test, ADropLowersThisPhaseAndTheNext) {
    async::barrier b(3);
    std::atomic<int> passed = 0;
    std::thread t([&] {
        async::barrier mine = b;
        mine.arrive_and_wait().wait();
        ++passed;
        mine.arrive_and_wait().wait();   // phase 2: two expected
        ++passed;
    });
    EXPECT_TRUE(test_wait::eventually([&] { return arrived(b) == 1; }));   // 10 ms slept for before
    b.arrive_and_drop();   // two of three expected now: one arrived, one more
    EXPECT_EQ(b.expected(), 2u);
    b.arrive_and_wait().wait();
    EXPECT_TRUE(test_wait::eventually([&] { return passed.load() == 1; }));   // 10 ms slept for before
    std::this_thread::sleep_for(10ms);
    EXPECT_EQ(passed.load(), 1);
    EXPECT_EQ(b.expected(), 2u);
    b.arrive_and_wait().wait();
    t.join();
    EXPECT_EQ(passed.load(), 2);
    EXPECT_EQ(b.phase(), 2u);
}

TEST(Barrier_Test, TheLastDropEndsThePhase) {
    async::barrier b(2);
    std::thread t([&] {
        async::barrier mine = b;
        mine.arrive_and_wait().wait();
    });
    EXPECT_TRUE(test_wait::eventually([&] { return arrived(b) == 1; }));   // 10 ms slept for before
    b.arrive_and_drop();   // the one waiting is now the whole phase
    t.join();
    EXPECT_EQ(b.phase(), 1u);
    EXPECT_EQ(b.expected(), 1u);
    EXPECT_TRUE(b.arrive_and_wait().wait());
}
