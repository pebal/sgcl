//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// semaphore's permits in amounts (acquire(n), try_acquire(n), release(n),
// on_acquire(n, f)): Go's x/sync/semaphore.Weighted
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    // n permits held for a while, the most held at once kept
    struct Gauge {
        std::atomic<long> held = 0;
        std::atomic<long> most = 0;
        std::atomic<long> over = 0;

        void in(long n, long limit) {
            long now = held += n;
            long m = most.load();
            while (now > m && !most.compare_exchange_weak(m, now)) {
            }
            if (now > limit) {
                ++over;
            }
        }

        void out(long n) {
            held -= n;
        }
    };

    async::task<> hold(async::semaphore& s, Gauge& g, long n, long limit, int rounds) {
        for (int i = 0; i < rounds; ++i) {
            co_await s.acquire((size_t)n);
            g.in(n, limit);
            co_await async::yield();
            g.out(n);
            s.release((size_t)n);
        }
    }
}

TEST(SemaphoreWeighted_Test, TheMaxAndTheFirstPermits) {
    async::semaphore a(5);
    EXPECT_EQ(a.max(), 5u);
    EXPECT_EQ(a.available(), 5u);
    async::semaphore b(0);
    EXPECT_EQ(b.max(), 1u);
    EXPECT_EQ(b.available(), 0u);
    async::semaphore c(2, 10);
    EXPECT_EQ(c.max(), 10u);
    EXPECT_EQ(c.available(), 2u);
    async::semaphore d(10, 4);   // more permits than the max: the max
    EXPECT_EQ(d.available(), 4u);
}

// the largest max: the permits a word, a release past it saturates at the
// max rather than wrapping
TEST(SemaphoreWeighted_Test, TheLargestMaxSaturates) {
    async::semaphore s(1, SIZE_MAX);
    EXPECT_EQ(s.max(), SIZE_MAX);
    EXPECT_EQ(s.available(), 1u);
    s.release(SIZE_MAX);
    EXPECT_EQ(s.available(), SIZE_MAX);
    EXPECT_TRUE(s.try_acquire(SIZE_MAX));
    EXPECT_EQ(s.available(), 0u);
    s.release(SIZE_MAX - 1);
    s.release(5);
    EXPECT_EQ(s.available(), SIZE_MAX);
}

TEST(SemaphoreWeighted_Test, AmountsTakenAndGivenBack) {
    async::semaphore s(10);
    EXPECT_TRUE(s.try_acquire(4));
    EXPECT_EQ(s.available(), 6u);
    EXPECT_FALSE(s.try_acquire(7));   // all or none
    EXPECT_EQ(s.available(), 6u);
    EXPECT_TRUE(s.acquire(6).wait());
    EXPECT_EQ(s.available(), 0u);
    s.release(3);
    EXPECT_EQ(s.available(), 3u);
    s.release(100);   // past the max: dropped
    EXPECT_EQ(s.available(), 10u);
    EXPECT_TRUE(s.try_acquire(0));
    EXPECT_TRUE(s.acquire(0).wait());
    s.release(0);
    EXPECT_EQ(s.available(), 10u);
    EXPECT_TRUE(s.try_acquire(10));
    EXPECT_FALSE(s.try_acquire());
    s.release();
    EXPECT_TRUE(s.try_acquire());
}

TEST(SemaphoreWeighted_Test, MoreThanTheMaxFailsAtOnce) {
    async::semaphore s(4);
    EXPECT_FALSE(s.acquire(5).wait());
    EXPECT_FALSE(s.try_acquire(5));
    EXPECT_FALSE(s.try_acquire(SIZE_MAX));
    auto t = async::spawn([](async::semaphore& s) -> async::task<bool> {
        co_return co_await s.acquire(SIZE_MAX);
    }(s));
    EXPECT_FALSE(t.wait());
    EXPECT_EQ(s.available(), 4u);
    // a select case of it is never served
    EXPECT_EQ(async::select(s.on_acquire(5, [] {}), async::otherwise([] {})).wait(), 1u);
    EXPECT_EQ(s.available(), 4u);
    async::scheduler::stop();
}

TEST(SemaphoreWeighted_Test, AThreadWaitsForTheWholeAmount) {
    async::semaphore s(4);
    EXPECT_TRUE(s.try_acquire(4));
    std::atomic<bool> got = false;
    std::thread t([&] {
        got = s.acquire(3).wait();
    });
    s.release(1);
    s.release(1);
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(got.load());   // two of three
    s.release(1);
    t.join();
    EXPECT_TRUE(got.load());
    EXPECT_EQ(s.available(), 0u);
}

namespace {
    // The waiters a semaphore counts, read where the header's layout puts
    // the count (offset 16, asserted under SGCL_ABI_LAYOUT): a test that
    // orders waiters waits on it instead of sleeping for them to arrive
    size_t waiting_of(const async::semaphore& s) {
        return reinterpret_cast<const std::atomic<size_t>*>(reinterpret_cast<const char*>(&s) + 16)->load();
    }
}

// Go's head of line: a large request at the head is not overtaken. Each
// waiter's arrival waited for on the count, not slept for (20 ms before
// each, which a thread not yet run did not meet: the order of arrival is
// what the test is about)
TEST(SemaphoreWeighted_Test, WaitersAreServedInOrder) {
    async::semaphore s(10);
    EXPECT_TRUE(s.try_acquire(10));
    std::atomic<int> got = 0;
    std::thread big([&] {
        s.acquire(8).wait();
        ++got;
    });
    EXPECT_TRUE(test_wait::eventually([&] { return waiting_of(s) == 1; }));
    std::thread small([&] {
        s.acquire(1).wait();
        ++got;
    });
    EXPECT_TRUE(test_wait::eventually([&] { return waiting_of(s) == 2; }));
    EXPECT_FALSE(s.try_acquire(1));   // somebody waits before it
    s.release(5);                     // fits the small one, not the big one at the head
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(got.load(), 0);
    EXPECT_EQ(s.available(), 5u);     // nothing granted past the head
    s.release(5);                     // 10: the big one (8), then the small one (1)
    big.join();
    small.join();
    EXPECT_EQ(got.load(), 2);
    EXPECT_EQ(s.available(), 1u);
}

TEST(SemaphoreWeighted_Test, OneReleaseServesEveryWaiterThatFits) {
    async::semaphore s(6);
    EXPECT_TRUE(s.try_acquire(6));
    std::vector<async::task<bool>> ts;
    for (int i = 0; i < 3; ++i) {
        ts.push_back(async::spawn([](async::semaphore& s) -> async::task<bool> {
            co_return co_await s.acquire(2);
        }(s)));
    }
    std::this_thread::sleep_for(20ms);
    s.release(6);
    for (auto& t : ts) {
        EXPECT_TRUE(t.wait());
    }
    EXPECT_EQ(s.available(), 0u);
    async::scheduler::stop();
}

TEST(SemaphoreWeighted_Test, ASelectCaseTakesItsPermitsOnlyWhenServed) {
    async::semaphore s(5);
    int body = 0;
    EXPECT_EQ(async::select(s.on_acquire(3, [&] { ++body; }), async::otherwise([] {})).wait(), 0u);
    EXPECT_EQ(body, 1);
    EXPECT_EQ(s.available(), 2u);
    // not enough: the otherwise, and nothing left on the list
    EXPECT_EQ(async::select(s.on_acquire(3, [&] { ++body; }), async::otherwise([] {})).wait(), 1u);
    EXPECT_EQ(body, 1);
    EXPECT_TRUE(s.try_acquire(1));   // nobody waits before it
    s.release(1);
    // enough, but another case wins: the permits come back
    async::channel<int> ch(1);
    ch.try_send(1);
    for (int i = 0; i < 20; ++i) {
        ch.try_send(1);
        (void)async::select(s.on_acquire(2, [&] { s.release(2); }), ch.on_receive([](int) {})).wait();
        EXPECT_EQ(s.available(), 2u);
    }
    // a task in a select waits for the release
    s.release(3);
    EXPECT_TRUE(s.try_acquire(5));
    auto t = async::spawn([](async::semaphore& s) -> async::task<size_t> {
        co_return co_await async::select(s.on_acquire(4, [] {}), async::timeout(10s, [] {}));
    }(s));
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(t.done());
    s.release(4);
    EXPECT_EQ(t.wait(), 0u);
    EXPECT_EQ(s.available(), 0u);
    s.release(5);
    async::scheduler::stop();
}

// A select that times out while waiting cancels its place: the waiter
// behind it is served by the next release
TEST(SemaphoreWeighted_Test, ACancelledWaiterGivesWayToTheNext) {
    async::semaphore s(4);
    EXPECT_TRUE(s.try_acquire(4));
    auto quitter = async::spawn([](async::semaphore& s) -> async::task<size_t> {
        co_return co_await async::select(s.on_acquire(4, [] {}), async::timeout(30ms, [] {}));
    }(s));
    std::this_thread::sleep_for(5ms);
    auto next = async::spawn([](async::semaphore& s) -> async::task<bool> {
        co_return co_await s.acquire(2);
    }(s));
    EXPECT_EQ(quitter.wait(), 1u);
    s.release(2);
    EXPECT_TRUE(next.wait());
    EXPECT_EQ(s.available(), 0u);
    async::scheduler::stop();
}

TEST(SemaphoreWeighted_Test, TasksOfManySizesNeverPassTheLimit) {
    constexpr long limit = 16;
    async::semaphore s(limit);
    Gauge g;
    std::vector<async::task<>> ts;
    for (int i = 0; i < 32; ++i) {
        ts.push_back(async::spawn(hold(s, g, 1 + i % 7, limit, 300)));
    }
    for (auto& t : ts) {
        t.wait();
    }
    EXPECT_EQ(g.over.load(), 0);
    EXPECT_LE(g.most.load(), limit);
    EXPECT_EQ(s.available(), (size_t)limit);
    async::scheduler::stop();
}

TEST(SemaphoreWeighted_Test, ThreadsOfManySizesNeverPassTheLimit) {
    constexpr long limit = 10;
    async::semaphore s(limit);
    Gauge g;
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; ++i) {
        ts.emplace_back([&, i] {
            long n = 1 + i % 5;
            for (int k = 0; k < 2000; ++k) {
                if (k % 3 == 0 ? s.try_acquire((size_t)n) : s.acquire((size_t)n).wait()) {
                    g.in(n, limit);
                    g.out(n);
                    s.release((size_t)n);
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(g.over.load(), 0);
    EXPECT_EQ(s.available(), (size_t)limit);
}

TEST(SemaphoreWeighted_Test, InsideAManagedObject) {
    struct Budget {
        async::semaphore bytes{1 << 20};
    };
    tracked_ptr<Budget> b = make_tracked<Budget>();
    EXPECT_TRUE(b->bytes.acquire(65536).wait());
    EXPECT_EQ(b->bytes.available(), (1u << 20) - 65536);
    b->bytes.release(65536);
    EXPECT_EQ(b->bytes.available(), 1u << 20);
}

// A select case on the semaphore costs what it needs (later-list L9): a
// case that waits is its waiter alone, six words (n, the state and its
// padding, the task's frame, the next on the list, the signal's slot, the
// signal's flag and its padding: 48 bytes, the slot of a 48-byte object),
// and a case granted at once, or one past the max, nothing managed. It was
// the waiter (56 bytes) and a whole channel's state of 720 beside it, for
// every case, granted or not. Counted in pages (managed_bytes_of), n large
// enough that a page's rounding is a few bytes a case. Printed (Release,
// arm64): 983 040 bytes for the 20 000 cases that wait, 15 pages of 64 KB
// for 960 000; the old code 15 466 496 (773 a case) there and about as
// much for each of the three kinds that take nothing now. Under the
// address sanitizer the waiter's slot holds a redzone of 16 (page_info.h:
// SlotSize): 65 bytes a case printed, the bound 64 and the page
TEST(SemaphoreWeighted_Test, Memory_ASelectCaseCostsItsWaiterAlone) {
    constexpr size_t n = 20000;
#if defined(SGCL_ASAN)
    constexpr size_t CaseBytes = 48 + 16;
#else
    constexpr size_t CaseBytes = 48;
#endif
    async::semaphore none(0, 4);   // nothing free: every case waits, and is dropped (cancelled) at once
    size_t waiting = managed_bytes_of(n, [&] {
        auto c = none.on_acquire(1, [] {});
    });
    EXPECT_LE(waiting, n * CaseBytes + config::page_size) << waiting / n << " bytes a case";
    EXPECT_EQ(none.available(), 0u);
    async::semaphore some(4);
    EXPECT_EQ(managed_bytes_of(n, [&] {
        auto c = some.on_acquire(1, [] {});   // granted at once, given back when dropped
    }), 0u);
    EXPECT_EQ(managed_bytes_of(n, [&] {
        auto c = some.on_acquire(5, [] {});   // past the max: never served
    }), 0u);
    EXPECT_EQ(managed_bytes_of(n, [&] {
        (void)async::select(some.on_acquire(2, [&] { some.release(2); }), async::otherwise([] {})).wait();   // served at once
    }), 0u);
    EXPECT_EQ(some.available(), 4u);
}

// The bytes of the live objects of a type whose name holds `part`, after
// a full cycle (collector::get_type_statistics)
static size_t live_bytes_named(const char* part) {
    size_t bytes = 0;
    for (auto& t : collector::get_type_statistics()) {
        if (std::string(t.type->name()).find(part) != std::string::npos) {
            bytes += t.live_bytes;
        }
    }
    return bytes;
}

// Selects lost behind a large request that does not fit (fix-async-m M7):
// each one's case waited on the list and was dropped, cancelled. A
// cancelled waiter left the list only when it reached the head, so behind
// a head that never fits every one stayed, 48 bytes a lost select for as
// long as the head waited (2 M of them: 6 -> 102 MB). Now the list is
// compacted once its cancelled waiters are sixteen or more and outnumber
// the live ones: it holds at most twice the live waiters and fifteen more,
// here the head and at most fifteen cancelled (768 bytes) whatever the
// count of lost selects; the bound allows two more for words a dead frame
// may still hold. Printed (Release, arm64): 48 bytes, the head alone
// (20 000 a multiple of sixteen: the last sixteen compacted); the old code
// 20 001 waiters, 960 048 bytes
TEST(SemaphoreWeighted_Test, Memory_LostSelectsBehindALargeRequestAreReclaimed) {
    constexpr size_t n = 20000;
    async::semaphore s(0, 4);
    auto big = s.on_acquire(4, [] {});   // the head: waits until the four are free
    off_frame([&] {
        for (size_t i = 0; i < n; ++i) {
            EXPECT_EQ(async::select(s.on_acquire(1, [] {}), async::otherwise([] {})).wait(), 1u);
        }
    });
    size_t bytes = live_bytes_named("SemaphoreWaiter");
    EXPECT_LE(bytes, 18 * 48u) << (double)bytes / n << " bytes a lost select";
    EXPECT_EQ(s.available(), 0u);
    s.release(4);
    EXPECT_EQ(async::select(std::move(big), async::otherwise([] {})).wait(), 0u);   // the head granted
    EXPECT_EQ(s.available(), 0u);
}

// The compaction keeps the live waiters in their order: each release
// serves the oldest live one, whatever was cancelled around it
TEST(SemaphoreWeighted_Test, CancelledWaitersLeaveTheLiveOnesInOrder) {
    async::semaphore s(0, 8);
    auto lose = [&](int k) {
        for (int i = 0; i < k; ++i) {
            EXPECT_EQ(async::select(s.on_acquire(1, [] {}), async::otherwise([] {})).wait(), 1u);
        }
    };
    auto big = s.on_acquire(8, [] {});
    lose(3);
    auto a = s.on_acquire(2, [] {});
    lose(20);                            // a compaction with live waiters on both sides
    auto b = s.on_acquire(1, [] {});
    lose(7);
    auto c = s.on_acquire(3, [] {});
    lose(2);
    s.release(8);                        // the head takes the eight; a does not fit
    EXPECT_EQ(s.available(), 0u);
    EXPECT_EQ(async::select(std::move(big), async::otherwise([] {})).wait(), 0u);
    s.release(2);                        // a
    EXPECT_EQ(s.available(), 0u);
    EXPECT_EQ(async::select(std::move(a), async::otherwise([] {})).wait(), 0u);
    lose(40);                            // more cancelled behind b and c: compactions again
    s.release(1);                        // b
    EXPECT_EQ(s.available(), 0u);
    EXPECT_EQ(async::select(std::move(b), async::otherwise([] {})).wait(), 0u);
    s.release(2);                        // two of c's three: nothing granted
    EXPECT_EQ(s.available(), 2u);
    s.release(1);                        // c
    EXPECT_EQ(s.available(), 0u);
    EXPECT_EQ(async::select(std::move(c), async::otherwise([] {})).wait(), 0u);
    s.release(8);
    EXPECT_TRUE(s.try_acquire(8));       // nobody waits: the cancelled left behind c were dropped with it
}

// Selects of a semaphore case beside a channel case, on threads and in
// tasks, against releases and sends from other threads: every select is
// served by exactly one of the two (a permit or an element), whichever
// claims it first; a grant that finds the select in another taker's hand
// waits it out (SemaphoreSignal::close). The releaser gives a permit only
// once the last one was taken, so that a release nearly always finds a
// select waiting on the semaphore (released in a burst, the permits filled
// the semaphore and the selects took them at once, a grant meeting a
// waiting select a few times in 40 000). Each select takes one of P + Q
// resources and there are P + Q selects: all end, every permit and every
// element taken exactly once; a free permit is always taken in the end
// (the selects left outnumber the elements left), so the releaser's wait ends
TEST(SemaphoreWeighted_Test, SelectCasesRaceReleasesAndSends) {
    constexpr int Selectors = 4, Rounds = 10000;   // half threads, half tasks
    constexpr int Total = Selectors * Rounds;
    constexpr int P = Total / 2, Q = Total - P;
    async::semaphore s(0, P);
    async::channel<int> ch;
    std::atomic<int> permits = 0, elements = 0;
    auto one = [&] {
        return async::select(s.on_acquire(1, [&] { ++permits; }), ch.on_receive([&](int) { ++elements; }));
    };
    std::vector<std::thread> threads;
    std::vector<async::task<>> tasks;
    for (int i = 0; i < Selectors / 2; ++i) {
        threads.emplace_back([&] {
            for (int k = 0; k < Rounds; ++k) {
                (void)one().wait();
            }
        });
        tasks.push_back(async::spawn([](auto& one) -> async::task<> {
            for (int k = 0; k < Rounds; ++k) {
                (void)co_await one();
            }
        }(one)));
    }
    std::thread releaser([&] {
        for (int k = 0; k < P; ++k) {
            while (s.available() > 0) {
                std::this_thread::yield();
            }
            s.release(1);
        }
    });
    std::thread sender([&] {
        for (int k = 0; k < Q; ++k) {
            EXPECT_TRUE(ch.send(k).wait());
        }
    });
    releaser.join();
    sender.join();
    for (auto& t : threads) {
        t.join();
    }
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(permits.load(), P);
    EXPECT_EQ(elements.load(), Q);
    EXPECT_EQ(s.available(), 0u);
    async::scheduler::stop();
}

namespace {
    // The workers' start refused (async::detail::scheduler_start_test_hook),
    // as std::thread refuses one in a process at its limit of threads, and
    // the hook cleared on every way out of the test
    bool refuse_start(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    struct ClearedStartHook {
        ClearedStartHook() = default;
        ClearedStartHook(const ClearedStartHook&) = delete;

        ~ClearedStartHook() {
            async::detail::scheduler_start_test_hook.store(nullptr);
        }
    };
}

// DESIGN 1119: a release grants the waiters at the head and wakes them after
// the lock, in their order. Where the workers cannot start, the wake of a
// select case (its channel's close) throws to the caller (rule 5 of the
// module); the walk used to stop there, and the waiters granted after it,
// off the list with their permits, were never woken. Now every granted
// waiter is woken and the first error rethrown: a select first, a task
// behind it, one release, one throw, both run at the workers' next start
TEST(SemaphoreWeighted_Test, AReleaseWhereTheWorkersCannotStartWakesEveryGrantedWaiter) {
    ClearedStartHook cleared;
    async::semaphore s(2);
    EXPECT_TRUE(s.try_acquire(2));
    async::channel<int> never(1);   // the select's other case: nothing is ever sent
    auto in_select = async::spawn([](async::semaphore& s, async::channel<int>& never) -> async::task<size_t> {
        co_return co_await async::select(s.on_acquire(1, [] {}), never.on_receive([](int) {}));
    }(s, never));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting_of(s) == 1; }));
    auto behind = async::spawn([](async::semaphore& s) -> async::task<bool> {
        co_return co_await s.acquire(1);
    }(s));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting_of(s) == 2; }));
    async::detail::scheduler_instance().stop();   // the workers alone: both tasks suspended
    async::detail::scheduler_start_test_hook.store(&refuse_start);
    int threw = 0;
    try {
        s.release(2);
    } catch (const std::system_error&) {
        ++threw;
    }
    async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_EQ(s.available(), 0u);   // both granted
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return in_select.done() && behind.done(); })) << "a granted waiter was never woken";
    if (in_select.done()) {
        EXPECT_EQ(in_select.wait(), 0u);
    }
    if (behind.done()) {
        EXPECT_TRUE(behind.wait());
    }
    async::scheduler::stop();
}
