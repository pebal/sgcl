//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

TEST(Counter_Test, AddsAndSubtracts) {
    concurrent::counter c;
    EXPECT_EQ(c.value(), 0);
    EXPECT_EQ(c.cells(), 0u);
    c.add();
    c.add(5);
    c += 10;
    ++c;
    EXPECT_EQ(c.value(), 17);
    c.sub();
    c.sub(3);
    c -= 4;
    --c;
    EXPECT_EQ(c.value(), 8);
    c.add(-20);
    EXPECT_EQ(c.value(), -12);
    c.add(0);
    EXPECT_EQ(c.value(), -12);
    EXPECT_EQ(c.cells(), 0u);   // one thread never collides
}

TEST(Counter_Test, ResetTakesTheSum) {
    concurrent::counter c;
    c.add(42);
    EXPECT_EQ(c.reset(), 42);
    EXPECT_EQ(c.value(), 0);
    EXPECT_EQ(c.reset(), 0);
    c.add(INT64_MAX);
    EXPECT_EQ(c.value(), INT64_MAX);
    EXPECT_EQ(c.reset(), INT64_MAX);
}

// DESIGN 1008, C2: the count wraps in two's complement on every path, as
// the page says, with no signed overflow on any (the base's compare-
// exchange added b + n, sub negated n, value() and reset() summed the cells
// in int64_t: undefined past INT64_MAX, a wrap in Release by luck, a report
// under UBSan's signed-integer-overflow)
TEST(Counter_Test, TheCountWrapsOnTheBase) {
    concurrent::counter c;
    c.add(INT64_MAX);
    c.add(1);
    EXPECT_EQ(c.value(), INT64_MIN);
    c.add(-1);
    EXPECT_EQ(c.value(), INT64_MAX);
    c += INT64_MAX;   // INT64_MAX + INT64_MAX = -2
    EXPECT_EQ(c.value(), -2);
    ++c;
    ++c;
    EXPECT_EQ(c.value(), 0);
    --c;
    c.add(INT64_MIN);   // -1 + INT64_MIN = INT64_MAX
    EXPECT_EQ(c.value(), INT64_MAX);
    EXPECT_EQ(c.cells(), 0u);   // the base alone
}

TEST(Counter_Test, SubtractingTheLeastNumber) {
    concurrent::counter c;
    c.sub(INT64_MIN);   // -INT64_MIN is INT64_MIN in two's complement
    EXPECT_EQ(c.value(), INT64_MIN);
    c -= INT64_MIN;
    EXPECT_EQ(c.value(), 0);
    c.sub(INT64_MAX);
    EXPECT_EQ(c.value(), -INT64_MAX);
    c.sub(2);   // -INT64_MAX - 2 = INT64_MAX
    EXPECT_EQ(c.value(), INT64_MAX);
    EXPECT_EQ(c.reset(), INT64_MAX);
    EXPECT_EQ(c.value(), 0);
}

namespace {
    // The cells made: threads add and take back until two adds collide
    // (none of them changes the sum). Threads that never meet (one CPU) make
    // none: the caller says so instead of skipping
    bool make_cells(concurrent::counter& c) {
        for (int round = 0; round < 200 && c.cells() == 0; ++round) {
            std::atomic<int> ready = 0;
            std::vector<std::thread> ts;
            for (int i = 0; i < 8; ++i) {
                ts.emplace_back([&] {
                    ready.fetch_add(1);
                    while (ready.load() < 8) {
                        std::this_thread::yield();
                    }
                    for (int k = 0; k < 2000; ++k) {
                        c.add(1);
                        c.add(-1);
                    }
                });
            }
            for (auto& t : ts) {
                t.join();
            }
        }
        return c.cells() != 0;
    }
}

// value() and reset() sum the base and the cells: a sum that passes
// INT64_MAX wraps there too
TEST(Counter_Test, TheSumOfTheCellsWraps) {
    concurrent::counter c;
    c.add(INT64_MAX);   // into the base: no cells yet
    ASSERT_TRUE(make_cells(c)) << "eight threads never collided in 200 rounds: the cells were not made, the sum over them not tested";
    EXPECT_EQ(c.value(), INT64_MAX);   // the colliding adds took back what they added
    c.add(1);   // into this thread's cell
    EXPECT_EQ(c.value(), INT64_MIN);
    c.sub(INT64_MIN);   // into the cell: INT64_MIN + INT64_MIN = 0
    EXPECT_EQ(c.value(), 0);
    c.add(INT64_MIN);
    c.add(-1);   // INT64_MIN - 1 = INT64_MAX
    EXPECT_EQ(c.value(), INT64_MAX);
    c.add(3);   // INT64_MAX + 3 = INT64_MIN + 2
    EXPECT_EQ(c.reset(), INT64_MIN + 2);
    EXPECT_EQ(c.value(), 0);
    EXPECT_EQ(c.reset(), 0);
}

TEST(Counter_Test, ManyThreadsLoseNothing) {
    concurrent::counter c;
    constexpr int threads = 16, each = 200000;
    std::atomic<bool> go = false;
    std::vector<std::thread> ts;
    for (int i = 0; i < threads; ++i) {
        ts.emplace_back([&, i] {
            while (!go) {
            }
            for (int k = 0; k < each; ++k) {
                if (i % 4 == 3) {
                    c.sub(1);
                } else {
                    c.add(2);
                }
            }
        });
    }
    go = true;
    for (auto& t : ts) {
        t.join();
    }
    int64_t want = (int64_t)each * (12 * 2 - 4);
    EXPECT_EQ(c.value(), want);
    EXPECT_GE(c.cells(), 2u);   // the adds collided: the cells made
    EXPECT_EQ(c.cells() & (c.cells() - 1), 0u);
}

// The first adds that collide make the cells: one thread's exchange puts
// its in, the others take that one from their failed exchange (audit
// conc-imm 7: they spun until the winner stored the raw pointer, a core
// burnt while a preempted winner slept). Every thread sees its own add
// right after it, the cells made or not: a loser stores the pointer
// itself before it adds. Many fresh counters, so the first collision is
// raced many times; a stall shows as the test's time, not a failure
TEST(Counter_Test, TheFirstCollisionTakesTheWinnersCells) {
    constexpr int threads = 8, rounds = 500;
    int made = 0;   // the rounds whose adds collided: the path under test ran
    for (int round = 0; round < rounds; ++round) {
        concurrent::counter c;
        std::atomic<int> ready = 0;
        std::atomic<int> unseen = 0;
        std::vector<std::thread> ts;
        for (int i = 0; i < threads; ++i) {
            ts.emplace_back([&] {
                ready.fetch_add(1);
                while (ready.load() < threads) {
                    std::this_thread::yield();
                }
                c.add(1);
                if (c.value() < 1) {
                    unseen.fetch_add(1);
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        ASSERT_EQ(unseen.load(), 0) << "round " << round;
        ASSERT_EQ(c.value(), threads) << "round " << round;
        size_t cells = c.cells();
        EXPECT_EQ(cells & (cells - 1), 0u);   // none, or a power of two
        made += cells != 0;
    }
    // Shown, not asserted: threads serialized (one CPU of a cgroup, valgrind)
    // may never meet while the machine reports many cores
    RecordProperty("rounds_with_cells", made);
}

TEST(Counter_Test, ResetUnderAddsLosesNothing) {
    concurrent::counter c;
    std::atomic<bool> stop = false;
    std::vector<std::thread> ts;
    for (int i = 0; i < 6; ++i) {
        ts.emplace_back([&] {
            for (int k = 0; k < 300000; ++k) {
                c.add(1);
            }
        });
    }
    int64_t taken = 0;
    std::thread taker([&] {
        while (!stop) {
            taken += c.reset();
        }
    });
    for (auto& t : ts) {
        t.join();
    }
    stop = true;
    taker.join();
    taken += c.reset();
    EXPECT_EQ(taken, 6 * 300000);
}

TEST(Counter_Test, InsideAManagedObject) {
    struct Stats {
        concurrent::counter requests;
        concurrent::counter bytes;
    };
    tracked_ptr<Stats> s = make_tracked<Stats>();
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i) {
        ts.emplace_back([&] {
            for (int k = 0; k < 10000; ++k) {
                ++s->requests;
                s->bytes += 100;
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(s->requests.value(), 40000);
    EXPECT_EQ(s->bytes.value(), 4000000);
}
