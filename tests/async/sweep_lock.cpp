//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The check of a lock a destructor of the sweep takes (src/async/sweep_lock.h,
// RULES 3.8, DESIGN 1233): in a build with assertions a section that makes a
// managed object is reported, by the test hook here, else by the end of the
// program. First what the count it reads sees: a pool object, a block of
// root_ptr cells (taken by the first root of a thread, and by every 16th
// after it), a large buffer (a range of pages) and a coroutine's frame. The
// count is kept by code built with assertions only (memory_counters.h), so
// the cases state that condition and do nothing in an optimized build.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/sweep_lock_record.h>
#include <sgcl/async/async.h>
#include <sgcl/async/reactor.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/memory_counters.h>
#include <sgcl/core/root_ptr.h>
#include <src/async/sweep_lock.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <thread>
#include <typeinfo>
#include <unistd.h>
#include <vector>

using namespace sgcl;

namespace {
    size_t allocations() noexcept {
        return sgcl::detail::debug_thread_allocations.count;
    }

    async::task<int> one() {
        co_return 1;
    }

    // On a thread of its own: no block of cells yet, so its first root
    // takes one
    struct Counts {
        size_t object = 0;
        size_t first_root = 0;
        size_t second_root = 0;
        size_t large = 0;
        size_t frame = 0;
    };

    SGCL_NOINLINE void count_kinds(Counts& out) {
        size_t at = allocations();
        tracked_ptr<int> p = make_tracked<int>(1);
        out.object = allocations() - at;
        at = allocations();
        root_ptr<int> r1(p);
        out.first_root = allocations() - at;
        at = allocations();
        root_ptr<int> r2(p);
        out.second_root = allocations() - at;
        vector<std::byte> big;   // its state made here
        at = allocations();
        big.reserve(256 * 1024);   // a buffer of pages of its own: a range of the large-object allocator
        out.large = allocations() - at;
        at = allocations();
        auto t = one();
        out.frame = allocations() - at;
        (void)t.wait();
    }

    // The reactor's one-shot waits alive (async::detail::IoWait, each kept
    // by its own root from its registration to its end), after a full cycle
    size_t live_waits() {
        const char* name = typeid(async::detail::IoWait).name();
        size_t n = 0;
        for (auto& t : collector::get_type_statistics()) {
            if (!t.buffers && std::strcmp(t.type->name(), name) == 0) {
                n += t.live_objects;
            }
        }
        return n;
    }

    struct Pipe {
        int fd[2] = {-1, -1};
        Pipe() {
            if (::pipe(fd) == 0) {
                ::fcntl(fd[0], F_SETFL, O_NONBLOCK);
                ::fcntl(fd[1], F_SETFL, O_NONBLOCK);
            }
        }
        ~Pipe() {
            for (int f : fd) {
                if (f >= 0) {
                    async::cancel_waits(f);
                    ::close(f);
                }
            }
        }
    };

#if defined(NDEBUG)
    constexpr bool Counted = false;
#else
    constexpr bool Counted = true;
#endif
}

TEST(SweepLock_Tests, TheCountSeesEveryKindOfManagedAllocation) {
    if (!Counted) {
        GTEST_SKIP() << "the count of a thread's managed allocations is kept in builds with assertions only (memory_counters.h)";
    }
    Counts c;
    std::thread([&c] { count_kinds(c); }).join();
    EXPECT_EQ(c.object, 1u) << "an object of a pool";
    EXPECT_EQ(c.first_root, 1u) << "the first root of a thread takes a block of cells, a managed object";
    EXPECT_EQ(c.second_root, 0u) << "the next cell of the block";
    EXPECT_EQ(c.large, 1u) << "a large buffer, a range of pages";
    EXPECT_EQ(c.frame, 1u) << "a coroutine's frame";
}

TEST(SweepLock_Tests, AnAllocationUnderTheLockIsCaught) {
    if (!Counted) {
        GTEST_SKIP() << "the check runs in builds with assertions only (sweep_lock.h)";
    }
    SweepLockRecord record;
    std::mutex m;
    {
        async::detail::SweepLock g(m, "a test's lock");
        auto p = make_tracked<int>(1);   // under the lock
        (void)p;
    }
    ASSERT_EQ(record.count("a test's lock"), 1u);
    EXPECT_EQ(record.allocations("a test's lock"), 1u);
    EXPECT_NE(record.where("a test's lock").find("sweep_lock.cpp"), std::string::npos) << record.where("a test's lock");
    {
        auto p = make_tracked<int>(2);   // before the lock: made, then published
        async::detail::SweepLock g(m, "a test's lock");
        (void)p;
    }
    EXPECT_EQ(record.count("a test's lock"), 1u) << "a section that makes nothing";
    {
        async::detail::SweepLock g(m, "a test's lock");
        g.unlock();
        auto p = make_tracked<int>(3);   // with the lock let go
        g.lock();
        (void)p;
    }
    EXPECT_EQ(record.count("a test's lock"), 1u) << "an allocation between unlock() and lock()";
    {
        async::detail::SweepLock g(m, "a test's lock");
        root_ptr<int> r[40];   // past a block of cells: at least one block made
        g.unlock();
    }
    EXPECT_EQ(record.count("a test's lock"), 2u) << "the cells of roots made under the lock";
}

TEST(SweepLock_Tests, WithoutTheHookTheProgramEnds) {
    if (!Counted) {
        GTEST_SKIP() << "the check runs in builds with assertions only (sweep_lock.h)";
    }
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    std::mutex m;
    EXPECT_DEATH(
        {
            async::detail::SweepLock g(m, "a test's lock");
            auto p = make_tracked<int>(1);
            (void)p;
        },
        "managed allocation\\(s\\) under a test's lock");
}

// The reactor's lock (Reactor::_m): the one-shot waits of a descriptor
// registered, joining one registration, and cancelled. Each wait was held by
// a root_ptr moved into the registration's vector and out of it under the
// lock, a cell taken at each move (a block every 16 cells, and at a thread's
// first); now each keeps itself by a root taken before the lock. Every wait
// ends, and none is left alive after a full cycle (a root not cleared would
// keep it)
TEST(SweepLock_Tests, TheReactorsWaitsTakeNoCellUnderItsLock) {
    collector::force_collect(true);
    const size_t waits_before = live_waits();
    {
        SweepLockRecord record;
        Pipe p;
        ASSERT_GE(p.fd[0], 0);
        vector<async::event> waits;
        for (int i = 0; i < 64; ++i) {   // past the registration's first drop of given-up waits (8, then twice what is left)
            waits.push_back(async::readable(p.fd[0]));
        }
        async::cancel_waits(p.fd[0]);
        for (auto& e : waits) {
            e.wait();   // ended with nothing
        }
        // and the ready way: a byte written, every wait set
        vector<async::event> ready;
        for (int i = 0; i < 32; ++i) {
            ready.push_back(async::readable(p.fd[0]));
        }
        ASSERT_EQ(::write(p.fd[1], "x", 1), 1);
        for (auto& e : ready) {
            e.wait();
        }
        EXPECT_EQ(record.count("the reactor's lock"), 0u) << "sections that allocated:\n" << record.where("the reactor's lock");
    }
    EXPECT_TRUE(test_wait::eventually([&] {
        collector::force_collect(true);
        return live_waits() == waits_before;
    })) << "waits left alive: " << live_waits() - waits_before;
}

// The concurrent scenario (RULES §7): more threads than the cores, each
// registering one-shot waits on a pipe of its own and on one pipe they all
// share, ended in turn by a cancel and by a byte written, at once. Every wait
// ends; nothing under the reactor's lock allocates; none is left alive
TEST(SweepLock_Tests, ManyThreadsRegisterAndCancelWaitsAtOnce) {
    const int threads = std::max(32, int(std::thread::hardware_concurrency()) + 8);
    constexpr int Rounds = 200;
    collector::force_collect(true);
    const size_t waits_before = live_waits();
    Pipe shared;
    ASSERT_GE(shared.fd[0], 0);
    std::atomic<int> ended{0};
    std::atomic<int> failed{0};
    {
        SweepLockRecord record;
        std::vector<std::thread> ts;
        for (int t = 0; t < threads; ++t) {
            ts.emplace_back([&, t] {
                Pipe own;
                if (own.fd[0] < 0) {
                    ++failed;
                    return;
                }
                for (int r = 0; r < Rounds; ++r) {
                    auto a = async::readable(own.fd[0]);
                    auto b = async::readable(own.fd[0]);
                    auto c = async::readable(shared.fd[0]);   // a registration of all the threads
                    if ((r + t) % 2) {
                        async::cancel_waits(own.fd[0]);
                    } else {
                        if (::write(own.fd[1], "x", 1) != 1) {
                            ++failed;
                        }
                    }
                    a.wait();
                    b.wait();
                    char x;
                    while (::read(own.fd[0], &x, 1) == 1) {
                    }
                    ended += 2;
                    (void)c;   // given up: its channel closed by nobody, dropped by a later join or at the end
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        async::cancel_waits(shared.fd[0]);
        EXPECT_EQ(record.count("the reactor's lock"), 0u) << "sections that allocated:\n" << record.where("the reactor's lock");
    }
    EXPECT_EQ(failed.load(), 0);
    EXPECT_EQ(ended.load(), threads * Rounds * 2);
    EXPECT_TRUE(test_wait::eventually([&] {
        collector::force_collect(true);
        return live_waits() == waits_before;
    })) << "waits left alive: " << live_waits() - waits_before;
}
