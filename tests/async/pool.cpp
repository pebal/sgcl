//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    // A resource of the tests: a number, the count of the made and the alive
    struct Conn {
        explicit Conn(int id)
        : id(id) {
            ++alive;
        }

        Conn(const Conn& o)
        : id(o.id), broken(o.broken) {
            ++alive;
        }

        Conn(Conn&& o) noexcept
        : id(o.id), broken(o.broken) {
            ++alive;
        }

        Conn& operator=(Conn&&) = default;

        ~Conn() {
            --alive;
        }

        int id;
        bool broken = false;
        inline static std::atomic<int> alive = {0};
    };

    struct DbError {
        sgcl::string message() const {
            return "refused";
        }
    };

    struct Made {
        std::atomic<int> count = 0;
    };

    // A resource whose move throws while `fail_moves` is set (exception
    // policy: an element's move may throw, and the pool must stay whole)
    struct Flaky {
        explicit Flaky(int id)
        : id(id) {
        }

        Flaky(Flaky&& o)
        : id(o.id) {
            if (fail_moves.load()) {
                throw std::runtime_error("the move of a resource");
            }
        }

        Flaky& operator=(Flaky&& o) {
            if (fail_moves.load()) {
                throw std::runtime_error("the move of a resource");
            }
            id = o.id;
            return *this;
        }

        int id;
        inline static std::atomic<bool> fail_moves = false;
    };

    // A resource whose move assignment throws while `fail_assigns` is set
    // (its move constructor does not), and whose destructor takes the lock
    // of the pool in `probe` (a destructor run under that lock would never
    // get it: its ParkLock is not recursive). A moved-from one (id 0)
    // takes nothing
    struct Shaky {
        explicit Shaky(int id)
        : id(id) {
        }

        Shaky(Shaky&& o) noexcept
        : id(o.id) {
            o.id = 0;
        }

        Shaky& operator=(Shaky&& o) {
            if (fail_assigns.load()) {
                throw std::runtime_error("the move of a resource");
            }
            id = o.id;
            o.id = 0;
            return *this;
        }

        ~Shaky() {
            if (id != 0 && probe != nullptr) {
                (void)sgcl::async::detail::PoolAccess::queued(*probe);
            }
        }

        int id;
        inline static std::atomic<bool> fail_assigns = false;
        inline static const async::pool<Shaky>* probe = nullptr;
    };

    // A move-only resource whose n-th move from the moment `moves_left` is
    // set to n throws (0: none does); `moves` counts every move
    struct Counted {
        explicit Counted(int id)
        : id(id) {
        }

        Counted(Counted&& o)
        : id(o.id) {
            ++moves;
            if (moves_left.load() > 0 && --moves_left == 0) {
                throw std::runtime_error("the move of a resource");
            }
            o.id = 0;
        }

        Counted& operator=(Counted&& o) noexcept {
            id = o.id;
            o.id = 0;
            return *this;
        }

        int id;
        inline static std::atomic<int> moves_left = 0;
        inline static std::atomic<int> moves = 0;
    };

    // f run on a thread of its own: whether it returned within 5 s. A thread
    // that hangs (on a lock never given back) is left behind, and the test
    // fails; f takes what it uses by reference, the handles on this stack
    template<class F>
    bool finishes(F& f) {
        std::atomic<bool> done = false;
        std::thread t([&] {
            f();
            done = true;
        });
        (void)test_wait::eventually([&] { return done.load(); });   // a hang net (5 s before)
        if (!done.load()) {
            t.detach();
            return false;
        }
        t.join();
        return true;
    }
}

TEST(Pool_Test, ALeaseGoesBackAndIsHandedOutAgain) {
    std::atomic<int> made = 0;
    {
        async::pool<Conn> p([&] { return Conn(++made); });
        EXPECT_EQ(p.size(), 0u);
        {
            auto a = p.get().wait();
            ASSERT_TRUE(a.has_value());
            EXPECT_EQ((*a)->id, 1);
            EXPECT_TRUE((bool)*a);
            EXPECT_EQ(p.size(), 1u);
            EXPECT_EQ(p.idle(), 0u);
        }
        EXPECT_EQ(p.idle(), 1u);
        auto b = p.get().wait();
        ASSERT_TRUE(b.has_value());
        EXPECT_EQ((*b)->id, 1);   // the idle one, not a new one
        EXPECT_EQ(made.load(), 1);
        auto c = p.get().wait();
        ASSERT_TRUE(c.has_value());
        EXPECT_EQ((**c).id, 2);
        EXPECT_EQ(p.size(), 2u);
    }
    collector::clear_stack();
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Conn::alive.load(), 0);
}

TEST(Pool_Test, MaxSizeMakesTheGetsWait) {
    async::pool_options o;
    o.max_size = 2;
    async::pool<Conn> p([n = 0]() mutable { return Conn(++n); }, o);
    auto a = p.get().wait();
    auto b = p.get().wait();
    ASSERT_TRUE(a && b);
    std::atomic<int> got = 0;
    std::thread t([&] {
        auto mine = p;
        auto c = mine.get().wait();
        got = c ? (*c)->id : -1;
    });
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(got.load(), 0);
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // the lease of a ends
    t.join();
    EXPECT_EQ(got.load(), 1);
}

TEST(Pool_Test, AGetTimesOut) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    auto b = p.get(20ms).wait();
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().why(), async::pool_error::reason::timed_out);
    EXPECT_EQ(b.error().message(), "timed out");
    auto c = p.get(sgcl::duration::zero()).wait();   // zero: no wait at all
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().why(), async::pool_error::reason::timed_out);
}

TEST(Pool_Test, AFailedMakeIsAnErrorAndFreesItsPlace) {
    async::pool_options o;
    o.max_size = 1;
    int calls = 0;
    async::pool<Conn> p([&]() -> sgcl::expected<Conn, DbError> {
        if (++calls == 1) {
            return sgcl::unexpected(DbError());
        }
        return Conn(calls);
    }, o);
    auto a = p.get().wait();
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().why(), async::pool_error::reason::failed);
    EXPECT_EQ(a.error().message(), "the resource could not be made: refused");
    auto b = p.get(1s).wait();   // the place was given back
    ASSERT_TRUE(b);
    EXPECT_EQ((*b)->id, 2);
    // an exception of the maker
    async::pool<Conn> q([]() -> Conn { throw std::runtime_error("no route"); });
    auto c = q.get().wait();
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().message(), "the resource could not be made: no route");
}

TEST(Pool_Test, ACoroutineMaker) {
    async::pool<Conn> p([n = 0]() mutable -> async::task<sgcl::expected<Conn, DbError>> {
        co_await async::yield();
        co_return Conn(++n);
    });
    auto t = async::spawn([](async::pool<Conn> p) -> async::task<int> {
        auto a = co_await p.get();
        if (!a) {
            co_return -1;
        }
        co_return (*a)->id;
    }(p));
    EXPECT_EQ(t.wait(), 1);
    EXPECT_EQ(p.idle(), 1u);
    async::scheduler::stop();
}

TEST(Pool_Test, TheHealthCheckDropsABrokenOne) {
    std::atomic<int> made = 0;
    async::pool<Conn> p([&] { return Conn(++made); }, [](Conn& c) { return !c.broken; });
    {
        auto a = p.get().wait();
        ASSERT_TRUE(a);
        (*a)->broken = true;
    }
    EXPECT_EQ(p.idle(), 1u);
    auto b = p.get().wait();
    ASSERT_TRUE(b);
    EXPECT_EQ((*b)->id, 2);   // the broken one dropped, a new one made
    EXPECT_EQ(p.size(), 1u);
}

TEST(Pool_Test, DiscardDropsTheResource) {
    std::atomic<int> made = 0;
    async::pool<Conn> p([&] { return Conn(++made); });
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    a->discard();
    EXPECT_FALSE((bool)*a);
    a->discard();   // twice: nothing
    EXPECT_EQ(p.size(), 0u);
    EXPECT_EQ(p.idle(), 0u);
    auto b = p.get().wait();
    ASSERT_TRUE(b);
    EXPECT_EQ((*b)->id, 2);
}

TEST(Pool_Test, MaxIdleDropsTheExtraOnes) {
    async::pool_options o;
    o.max_size = 4;
    o.max_idle = 1;
    async::pool<Conn> p([n = 0]() mutable { return Conn(++n); }, o);
    {
        auto a = p.get().wait();
        auto b = p.get().wait();
        auto c = p.get().wait();
        EXPECT_EQ(p.size(), 3u);
    }
    EXPECT_EQ(p.idle(), 1u);
    EXPECT_EQ(p.size(), 1u);
}

TEST(Pool_Test, LifetimeAndIdleTime) {
    async::manual_clock clock;
    clock.install();
    async::pool_options o;
    o.max_lifetime = 10min;
    o.max_idle_time = 1min;
    std::atomic<int> made = 0;
    async::pool<Conn> p([&] { return Conn(++made); }, o);
    {
        auto a = p.get().wait();
    }
    clock.advance(2min);   // idle too long: dropped at the next look
    {
        auto b = p.get().wait();
        ASSERT_TRUE(b);
        EXPECT_EQ((*b)->id, 2);
        clock.advance(11min);   // too old by its return: dropped then
    }
    EXPECT_EQ(p.idle(), 0u);
    EXPECT_EQ(p.size(), 0u);
    {
        auto c = p.get().wait();
        ASSERT_TRUE(c);
        EXPECT_EQ((*c)->id, 3);
        EXPECT_EQ((*c).made(), clock::now());
    }
    clock.uninstall();
}

TEST(Pool_Test, CloseEndsTheGets) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    std::atomic<int> why = -1;
    std::thread t([&] {
        auto mine = p;
        auto b = mine.get().wait();
        why = b ? 100 : (int)b.error().why();
    });
    std::this_thread::sleep_for(20ms);
    p.close();
    t.join();
    EXPECT_EQ(why.load(), (int)async::pool_error::reason::closed);
    EXPECT_TRUE(p.closed());
    auto c = p.get().wait();
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().message(), "the pool is closed");
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // returned to a closed pool: dropped
    EXPECT_EQ(p.idle(), 0u);
    EXPECT_EQ(p.size(), 0u);
}

// gets waiting in tasks, with and without a timeout, and on a thread: the
// close wakes every one of them with closed, the permits going round
TEST(Pool_Test, CloseWakesEveryWaitingGet) {
    async::pool_options o;
    o.max_size = 2;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    auto b = p.get().wait();
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    std::vector<async::task<int>> ts;
    for (int i = 0; i < 6; ++i) {
        ts.push_back(async::spawn([](async::pool<Conn> p, bool timed) -> async::task<int> {
            auto r = timed ? co_await p.get(std::chrono::hours(1)) : co_await p.get();
            co_return r ? 100 : (int)r.error().why();
        }(p, i % 2 == 0)));
    }
    std::atomic<int> thread_why = -1;
    std::thread t([&] {
        auto mine = p;
        auto r = mine.get().wait();
        thread_why = r ? 100 : (int)r.error().why();
    });
    std::this_thread::sleep_for(20ms);
    p.close();
    for (auto& task : ts) {
        EXPECT_EQ(task.wait(), (int)async::pool_error::reason::closed);
    }
    t.join();
    EXPECT_EQ(thread_why.load(), (int)async::pool_error::reason::closed);
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));
    b = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));
    EXPECT_EQ(p.size(), 0u);
    async::scheduler::stop();
}

// an idle resource in a task: handed out at once, no wait; and an idle one
// after the close: none
TEST(Pool_Test, AnIdleResourceInATaskAndAfterTheClose) {
    Made made;
    async::pool<Conn> p([&made] { return Conn(++made.count); }, {.max_size = 1});
    auto first = async::spawn([](async::pool<Conn> p) -> async::task<int> {
        int sum = 0;
        for (int i = 0; i < 100; ++i) {
            auto r = co_await p.get();
            sum += (*r)->id;
        }
        co_return sum;
    }(p)).wait();
    EXPECT_EQ(first, 100);
    EXPECT_EQ(made.count.load(), 1);
    EXPECT_EQ(p.idle(), 1u);
    p.close();
    EXPECT_EQ(p.idle(), 0u);
    auto r = async::spawn([](async::pool<Conn> p) -> async::task<bool> {
        auto r = co_await p.get();
        co_return !r && r.error().why() == async::pool_error::reason::closed;
    }(p)).wait();
    EXPECT_TRUE(r);
    async::scheduler::stop();
}

TEST(Pool_Test, BadOptions) {
    async::pool_options o;
    o.max_size = 0;
    EXPECT_THROW(async::pool<Conn>([] { return Conn(1); }, o), std::invalid_argument);
}

TEST(Pool_Test, ALeaseMoved) {
    async::pool<Conn> p([n = 0]() mutable { return Conn(++n); });
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    async::pool<Conn>::lease l = std::move(*a);
    EXPECT_FALSE((bool)*a);
    EXPECT_TRUE((bool)l);
    EXPECT_EQ(l->id, 1);
    auto b = p.get().wait();
    ASSERT_TRUE(b);
    l = std::move(*b);   // the first given back
    EXPECT_EQ(l->id, 2);
    EXPECT_EQ(p.idle(), 1u);
}

TEST(Pool_Test, TasksShareAFewResources) {
    async::pool_options o;
    o.max_size = 4;
    std::atomic<int> made = 0;
    std::atomic<int> inside = 0, most = 0;
    async::pool<Conn> p([&] { return Conn(++made); }, o);
    std::vector<async::task<int>> ts;
    for (int i = 0; i < 32; ++i) {
        ts.push_back(async::spawn([](async::pool<Conn> p, std::atomic<int>& inside, std::atomic<int>& most) -> async::task<int> {
            int ok = 0;
            for (int k = 0; k < 50; ++k) {
                auto c = co_await p.get();
                if (!c) {
                    co_return -1;
                }
                int now = ++inside;
                int m = most.load();
                while (now > m && !most.compare_exchange_weak(m, now)) {
                }
                co_await async::yield();
                --inside;
                ++ok;
            }
            co_return ok;
        }(p, inside, most)));
    }
    for (auto& t : ts) {
        EXPECT_EQ(t.wait(), 50);
    }
    EXPECT_LE(most.load(), 4);
    EXPECT_LE(made.load(), 4);
    EXPECT_EQ(p.idle(), p.size());
    async::scheduler::stop();
}

// Threads that get and return on one pool at once: the lock is found taken
// (its spin and park out of line, the free lock taken in the caller), and
// the returns go both ways, into the room of the idle list in one hold of
// the lock and, with a get waiting or the list at max_idle, through the
// rest of the return. No get is lost, at most max_size are out, and every
// resource left is idle
TEST(Pool_Test, ThreadsGetAndReturnAtOnce) {
    for (size_t max_idle : {size_t(1), size_t(4)}) {
        async::pool_options o;
        o.max_size = 3;
        o.max_idle = max_idle;
        std::atomic<int> made = 0, inside = 0, most = 0, served = 0;
        async::pool<Conn> p([&] { return Conn(++made); }, o);
        constexpr int threads = 8, each = 20000;
        std::vector<std::thread> ts;
        for (int i = 0; i < threads; ++i) {
            ts.emplace_back([&] {
                async::pool<Conn> mine = p;   // a handle on the thread's stack, never in its closure
                for (int k = 0; k < each; ++k) {
                    auto c = mine.get().wait();
                    if (!c) {
                        return;
                    }
                    int now = ++inside;
                    int m = most.load();
                    while (now > m && !most.compare_exchange_weak(m, now)) {
                    }
                    --inside;
                    ++served;
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        EXPECT_EQ(served.load(), threads * each) << "max_idle " << max_idle;
        EXPECT_LE(most.load(), 3) << "max_idle " << max_idle;
        EXPECT_EQ(p.idle(), p.size()) << "max_idle " << max_idle;
        EXPECT_LE(p.idle(), max_idle) << "max_idle " << max_idle;
        if (max_idle == 4) {
            EXPECT_LE(made.load(), 3);   // nothing dropped: every return kept, or handed to a get waiting
        }
    }
}

// A lease ends and the move of its resource back into the pool throws: the
// resource is lost, its permit given back, and the pool goes on (the move
// ran under the pool's lock, which the throw left held: the lease's catch,
// giving the permit back, took the same lock and the thread hung, and with
// it every later get; audit async 5)
TEST(Pool_Test, AMoveThatThrowsAtTheReturnLosesTheResourceNotThePool) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Flaky> p([n = 0]() mutable { return Flaky(++n); }, o);
    std::atomic<int> first = 0;
    std::atomic<int> second = 0;
    auto run = [&] {
        auto mine = p;
        {
            auto a = mine.get().wait();
            first = a ? (*a)->id : -1;
            Flaky::fail_moves = true;
        }   // the lease ends: the move into the pool throws, inside the lease's end
        Flaky::fail_moves = false;
        auto b = mine.get(1s).wait();   // the permit back: a new one made
        second = b ? (*b)->id : -1;
    };
    ASSERT_TRUE(finishes(run)) << "the end of a lease whose move threw hung";
    EXPECT_EQ(first.load(), 1);
    EXPECT_EQ(second.load(), 2);
    async::scheduler::stop();
}

// A move that throws as an idle resource is handed out: the get ends with
// the throw, the resource lost, the permit given back (a later get makes one)
TEST(Pool_Test, AMoveThatThrowsAtAGetGivesThePermitBack) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Flaky> p([n = 0]() mutable { return Flaky(++n); }, o);
    {
        auto a = p.get().wait();
        ASSERT_TRUE(a);
    }   // idle now
    std::atomic<int> thrown = 0;
    std::atomic<int> second = 0;
    auto run = [&] {
        auto mine = p;
        Flaky::fail_moves = true;
        try {
            (void)mine.get().wait();
        } catch (const std::runtime_error&) {
            ++thrown;
        }
        Flaky::fail_moves = false;
        auto b = mine.get(1s).wait();   // the permit was given back: not timed out
        second = b ? (*b)->id : -1;
    };
    ASSERT_TRUE(finishes(run)) << "a get whose move threw left the pool's lock held";
    EXPECT_EQ(thrown.load(), 1);
    EXPECT_EQ(second.load(), 2);
    async::scheduler::stop();
}

// A get of an idle resource on a thread moves it twice (get.md, How it
// works): out of the idle list, then into the lease. The second move throws:
// the resource is lost, its permit given back (get.md, Exceptions). The
// lease's constructor kept the permit taken and the lost resource counted
// alive, so with max_size 1 the next timed get timed out and an untimed one
// waited for good (review of fix-coordination-go, finding 1)
TEST(Pool_Test, AMoveThatThrowsIntoTheLeaseGivesThePermitBack) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
    {
        auto a = p.get().wait();
        ASSERT_TRUE(a);
    }   // idle now
    {
        int before = Counted::moves.load();
        auto a = p.get().wait();
        ASSERT_TRUE(a);
        ASSERT_EQ(Counted::moves.load() - before, 2) << "the moves of a get of an idle resource";
    }
    ASSERT_EQ(p.idle(), 1u);
    Counted::moves_left = 2;   // the move into the lease
    EXPECT_THROW((void)p.get().wait(), std::runtime_error);
    Counted::moves_left = 0;
    EXPECT_EQ(p.size(), 0u);
    EXPECT_EQ(p.idle(), 0u);
    auto b = p.get(1s).wait();   // the permit back: a new one made, not timed out
    ASSERT_TRUE(b);
    EXPECT_EQ((*b)->id, 2);
    EXPECT_EQ(p.size(), 1u);
    async::scheduler::stop();
}

namespace {
    // What a task of the tests below saw, written to the test's stack (plain
    // data; the test reads it after the task's wait)
    struct Seen {
        int moves = -1;
        int thrown = 0;
        size_t size = 99;
        size_t idle = 99;
        int id = -1;
    };
}

// The same in a task: `co_await p.get()` moves the resource three times, the
// second into the lease in the awaiter; that move throws, and the permit
// comes back
TEST(Pool_Test, AMoveThatThrowsIntoTheLeaseInATaskGivesThePermitBack) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
    {
        auto a = p.get().wait();
        ASSERT_TRUE(a);
    }   // idle now
    Seen seen;
    auto t = async::spawn([](async::pool<Counted> p, Seen* seen) -> async::task<> {
        {
            int before = Counted::moves.load();
            auto a = co_await p.get();
            seen->moves = a ? Counted::moves.load() - before : -1;
        }
        Counted::moves_left = 2;   // the move into the lease, in the awaiter
        try {
            (void)co_await p.get();
        } catch (const std::runtime_error&) {
            ++seen->thrown;
        }
        Counted::moves_left = 0;
        seen->size = p.size();
        seen->idle = p.idle();
        auto b = co_await p.get(1s);   // the permit back: a new one made, not timed out
        seen->id = b ? (*b)->id : -1;
    }(p, &seen));
    t.wait();
    Counted::moves_left = 0;
    EXPECT_EQ(seen.moves, 3);
    EXPECT_EQ(seen.thrown, 1);
    EXPECT_EQ(seen.size, 0u);
    EXPECT_EQ(seen.idle, 0u);
    EXPECT_EQ(seen.id, 2);
    async::scheduler::stop();
}

// Two permits, two idle resources: a throw into the lease loses one resource
// and no permit, so two gets after it are served, the idle one and a new one.
// The lost permit used to leave room for one get: the second timed out
TEST(Pool_Test, AMoveThatThrowsIntoTheLeaseLeavesThePermitsWhole) {
    async::pool_options o;
    o.max_size = 2;
    async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
    {
        auto a = p.get().wait();
        auto b = p.get().wait();
        ASSERT_TRUE(a && b);
    }   // b given back first, then a: the idle list 2, 1, the newest (1) handed out first
    ASSERT_EQ(p.idle(), 2u);
    Counted::moves_left = 2;
    EXPECT_THROW((void)p.get().wait(), std::runtime_error);
    Counted::moves_left = 0;
    EXPECT_EQ(p.size(), 1u);
    EXPECT_EQ(p.idle(), 1u);
    auto x = p.get(1s).wait();
    auto y = p.get(1s).wait();
    ASSERT_TRUE(x);
    ASSERT_TRUE(y) << "a permit lost with the resource";
    EXPECT_EQ((*x)->id, 2);
    EXPECT_EQ((*y)->id, 3);
    EXPECT_EQ(p.size(), 2u);
    EXPECT_EQ(p.idle(), 0u);
    async::scheduler::stop();
}

// The third move of `co_await p.get()`, out of the awaiter's lease into the
// result, throws: the awaiter's lease keeps the resource and gives it back as
// it ends, whole (a regression test of what has held)
TEST(Pool_Test, AMoveThatThrowsOutOfTheAwaiterKeepsTheResource) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
    {
        auto a = p.get().wait();
        ASSERT_TRUE(a);
    }   // idle now
    Seen seen;
    auto t = async::spawn([](async::pool<Counted> p, Seen* seen) -> async::task<> {
        Counted::moves_left = 3;   // out of the awaiter
        try {
            (void)co_await p.get();
        } catch (const std::runtime_error&) {
            ++seen->thrown;
        }
        Counted::moves_left = 0;
        seen->size = p.size();
        seen->idle = p.idle();
        auto b = co_await p.get(1s);
        seen->id = b ? (*b)->id : -1;
    }(p, &seen));
    t.wait();
    Counted::moves_left = 0;
    EXPECT_EQ(seen.thrown, 1);
    EXPECT_EQ(seen.size, 1u);
    EXPECT_EQ(seen.idle, 1u);
    EXPECT_EQ(seen.id, 1);   // the same resource, not a moved-from one or a new one
    async::scheduler::stop();
}

// A get that waits, served by a lease's return: a throw at any move of T on
// the way (out of the lease, into the waiter, out of it, into the get's
// lease, out of the get's task, the lease's own return in the task) loses at
// most that resource, and the pool stays whole: no lease out, so every
// resource alive is idle, and a get after it is served. The move into the
// lease of a get that waited kept its permit, as on the get without a wait
TEST(Pool_Test, AMoveThatThrowsAsAWaitingGetIsServedLeavesThePoolWhole) {
    int total = 0;   // the moves of the run that throws nothing
    for (int n = 0; n == 0 || n <= total; ++n) {
        async::pool_options o;
        o.max_size = 1;
        async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
        auto x = p.get().wait();
        ASSERT_TRUE(x);
        Seen seen;
        auto t = async::spawn([](async::pool<Counted> p, Seen* seen) -> async::task<> {
            try {
                auto c = co_await p.get();
                seen->id = c ? (*c)->id : -1;
            } catch (const std::runtime_error&) {
                ++seen->thrown;
            }
        }(p, &seen));
        ASSERT_TRUE(test_wait::eventually([&] { return sgcl::async::detail::PoolAccess::queued(p) == 1; }));
        int before = Counted::moves.load();
        Counted::moves_left = n;
        x = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // its return: handed to the waiting get
        t.wait();
        Counted::moves_left = 0;
        if (n == 0) {
            total = Counted::moves.load() - before;
            ASSERT_GE(total, 3);
            EXPECT_EQ(seen.id, 1);
        }
        EXPECT_EQ(p.size(), p.idle()) << "move " << n << " of " << total;
        auto z = p.get(1s).wait();
        ASSERT_TRUE(z) << "a permit lost at move " << n << " of " << total;
        async::scheduler::stop();
    }
}

// A get that makes a resource: a throw at any move of T on the way (in the
// maker's task, out of it, into the lease, the lease's return) loses at most
// that resource and no permit. A throw out of the maker's task, or into the
// lease, kept the permit taken (and the second counted the lost resource
// alive)
TEST(Pool_Test, AMoveThatThrowsAsAGetMakesAResourceLeavesThePoolWhole) {
    int total = 0;   // the moves of the run that throws nothing
    for (int n = 0; n == 0 || n <= total; ++n) {
        async::pool_options o;
        o.max_size = 1;
        async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
        int before = Counted::moves.load();
        Counted::moves_left = n;
        try {
            auto a = p.get().wait();   // a failed maker's move is its pool_error: a fails
            if (n == 0) {
                EXPECT_TRUE(a);
            }
        } catch (const std::runtime_error&) {
        }   // the lease ends: given back
        Counted::moves_left = 0;
        if (n == 0) {
            total = Counted::moves.load() - before;
            ASSERT_GE(total, 2);
        }
        EXPECT_EQ(p.size(), p.idle()) << "move " << n << " of " << total;
        auto z = p.get(1s).wait();
        ASSERT_TRUE(z) << "a permit lost at move " << n << " of " << total;
        async::scheduler::stop();
    }
}

// Gets with a timeout on a pool kept exhausted (a lease never returned):
// each that times out left its waiter on the pool's list until a permit came
// back, one more per get, for good (audit async 11). Now swept: the list
// stays within twice what the last sweep left, 64 at least
TEST(Pool_Test, TimedOutGetsAreSweptFromAnExhaustedPool) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    for (int i : range(300)) {
        (void)i;
        auto b = p.get(1us).wait();
        ASSERT_FALSE(b);
        EXPECT_EQ(b.error().why(), async::pool_error::reason::timed_out);
    }
    EXPECT_LE(sgcl::async::detail::PoolAccess::queued(p), 64u);
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // the lease ends: handed to nobody, every waiter timed out
    auto c = p.get(1s).wait();
    ASSERT_TRUE(c);
    EXPECT_EQ(sgcl::async::detail::PoolAccess::queued(p), 0u);
    async::scheduler::stop();
}

// The expired resources are dropped from the front of the idle list and the
// move that closes the gap throws: the idle list is dropped whole, its
// resources destroyed after the pool's lock (a destructor that closes a
// socket, or uses the pool, never runs under it), each counted off once,
// and the pool goes on. Under the lock the probe's destructor hung
TEST(Pool_Test, AMoveThatThrowsInTheIdleListDropsItAfterTheLock) {
    async::manual_clock clock;
    clock.install();
    async::pool_options o;
    o.max_size = 3;
    o.max_lifetime = 10s;
    async::pool<Shaky> p([n = 0]() mutable { return Shaky(++n); }, o);
    {
        auto a = p.get().wait();   // made at 0 s
        clock.advance(5s);
        auto b = p.get().wait();   // made at 5 s
        auto c = p.get().wait();
        ASSERT_TRUE(a && b && c);
        a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // returned first: the front
        b = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));
    }
    ASSERT_EQ(p.idle(), 3u);
    clock.advance(5s);   // the first one too old, the other two not
    std::atomic<int> thrown = 0;
    auto run = [&] {
        auto mine = p;
        Shaky::probe = &mine;
        Shaky::fail_assigns = true;
        try {
            (void)mine.get().wait();
        } catch (const std::runtime_error&) {
            ++thrown;
        }
        Shaky::fail_assigns = false;
        Shaky::probe = nullptr;
    };
    ASSERT_TRUE(finishes(run)) << "a resource dropped by the throw was destroyed under the pool's lock";
    EXPECT_EQ(thrown.load(), 1);
    EXPECT_EQ(p.idle(), 0u);
    EXPECT_EQ(p.size(), 0u);   // each of the three counted off once
    auto d = p.get(1s).wait();   // the permit was given back
    ASSERT_TRUE(d);
    EXPECT_EQ((*d)->id, 4);
    EXPECT_EQ(p.size(), 1u);
    clock.uninstall();
}

// A lease's return whose move throws as the resource goes into the room the
// idle list has: the list is as it was (the vector constructs the new
// element first), so the idle resource stays. Whichever move of the return
// throws (out of the lease, into the list, or none), the counts agree
TEST(Pool_Test, AMoveThatThrowsIntoTheIdleListLeavesTheOthersIdle) {
    for (int n : range(1, 6)) {
        async::pool_options o;
        o.max_size = 4;
        o.max_idle = 4;
        async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
        {
            auto a = p.get().wait();
            auto b = p.get().wait();
            auto c = p.get().wait();
        }   // three idle: the list has room for three at least
        auto x = p.get().wait();
        auto y = p.get().wait();
        ASSERT_TRUE(x && y);
        ASSERT_EQ(p.idle(), 1u);
        Counted::moves_left = n;
        x = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // its return: the n-th move throws, or none
        Counted::moves_left = 0;
        EXPECT_GE(p.idle(), 1u) << "the idle resource dropped with the throw, at move " << n;
        EXPECT_EQ(p.size(), p.idle() + 1) << "at move " << n;   // y out
        auto z = p.get().wait();   // an idle one, intact
        ASSERT_TRUE(z);
        EXPECT_NE((*z)->id, 0) << "a moved-from resource handed out, at move " << n;
    }
}

// The bar of the sweep of timed-out gets follows a burst of waiting gets
// up, and comes back to 64 once the list empties: a burst does not leave
// the list free to grow to twice its peak before the next sweep
TEST(Pool_Test, TheSweepBarComesBackOnceTheListEmpties) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(sgcl::async::detail::PoolAccess::sweep_at(p), 64u);
    sgcl::vector<async::task<int>> ts;
    for (int i : range(100)) {
        (void)i;
        ts.push_back(async::spawn([](async::pool<Conn> p) -> async::task<int> {
            auto c = co_await p.get();
            co_return c ? 1 : 0;
        }(p)));
    }
    (void)test_wait::eventually([&] { return sgcl::async::detail::PoolAccess::queued(p) >= 100; });
    ASSERT_EQ(sgcl::async::detail::PoolAccess::queued(p), 100u);
    EXPECT_GT(sgcl::async::detail::PoolAccess::sweep_at(p), 64u);   // the sweep at 64 found nobody timed out: the bar went up
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // handed down the list, one get after another
    for (auto& t : ts) {
        EXPECT_EQ(t.wait(), 1);
    }
    EXPECT_EQ(sgcl::async::detail::PoolAccess::queued(p), 0u);
    EXPECT_EQ(sgcl::async::detail::PoolAccess::sweep_at(p), 64u);
    async::scheduler::stop();
}

// A return whose move throws, wherever it falls, with an idle list of every
// length from 0 to 5: some returns grow the list, and a throw in the
// relocation of a growth drops it whole. The counts agree, and no resource
// handed out afterwards is a moved-from one. A throw of the returned
// resource's own moves keeps the list: into a list with room the return
// is one move, its push under the lock; into a full one, two of its own,
// out of the lease in the hold that finds the list full and the push after
// the growth's m (a throw of its construction in a growth used to drop the
// list)
TEST(Pool_Test, AMoveThatThrowsAsTheIdleListGrowsHandsOutNoMovedFromResource) {
    for (int m : range(6)) {
        int total = 0;   // the moves of a return that throws nothing: the push alone into room, or the move out of the lease, a growth's m and the push
        for (int n : range(0, m + 5)) {   // 0 first: no throw, the moves counted
            async::pool_options o;
            o.max_size = 8;
            o.max_idle = 8;
            async::pool<Counted> p([k = 0]() mutable { return Counted(++k); }, o);
            sgcl::vector<decltype(p.get().wait())> out;
            for (int i : range(m + 1)) {
                (void)i;
                out.push_back(p.get().wait());
                ASSERT_TRUE(out.back());
            }
            auto x = std::move(out.back());
            out.clear();   // m returned: the idle list m long
            ASSERT_EQ(p.idle(), size_t(m));
            int before = Counted::moves.load();
            Counted::moves_left = n;
            x = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // its return: the n-th move throws, or none
            Counted::moves_left = 0;
            if (n == 0) {
                total = Counted::moves.load() - before;
                ASSERT_GE(total, 1);
            } else if (n > total) {
                EXPECT_EQ(p.idle(), size_t(m) + 1) << "a return without a throw, idle " << m << ", move " << n << " of " << total;
            } else if (n == total || (total > 1 && n <= 2)) {   // the push; or the move out of the lease of a return into a full list
                EXPECT_EQ(p.idle(), size_t(m)) << "the list dropped by a throw of the returned resource's move, idle " << m << ", move " << n << " of " << total;
            }
            EXPECT_EQ(p.size(), p.idle()) << "idle " << m << ", move " << n;
            size_t idle = p.idle();
            for (size_t i : range(idle)) {
                (void)i;
                out.push_back(p.get().wait());
                ASSERT_TRUE(out.back());
                EXPECT_NE((*out.back())->id, 0) << "a moved-from resource handed out, idle " << m << ", move " << n;
            }
        }
    }
}

namespace {
    bool refuse_timer_thread() noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// A get with a timeout on an exhausted pool whose timer cannot be armed (the
// timers' thread refused): the get ends with the std::system_error and its
// waiter leaves the list. It stayed on it, and the next lease's end was
// granted to it: the resource and its permit lost for good, the pool dead
TEST(Pool_Test, AGetWhoseTimerCannotBeArmedLosesNoPermit) {
    async::scheduler::stop();   // the timers' thread joined: the next timer starts it
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    sgcl::async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    EXPECT_THROW((void)p.get(1s).wait(), std::system_error);
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // the lease ends: kept idle, nobody waits
    EXPECT_EQ(p.idle(), 1u);
    auto b = p.get(1s).wait();
    ASSERT_TRUE(b) << "the resource and its permit went to the get that threw";
    EXPECT_EQ(p.size(), 1u);
    async::scheduler::stop();
}

namespace {
    bool refuse_worker(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// The close wakes a timed get (the close of its channel) and two untimed
// ones, the workers stopped and their start refused: every get is woken all
// the same and gives `closed` at the workers' next start. The timed get's
// wake threw out of the walk: the gets after it, unlinked already, were
// never granted nor woken, and waited on a closed pool for good
TEST(Pool_Test, ACloseThatCannotStartTheWorkersWakesEveryGet) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    auto getter = [](async::pool<Conn> p, bool timed) -> async::task<int> {
        auto b = timed ? co_await p.get(1h) : co_await p.get();
        co_return b ? 100 : (int)b.error().why();
    };
    auto first = async::spawn(getter(p, true));   // first on the list: its wake closes its channel
    (void)test_wait::eventually([&] { return sgcl::async::detail::PoolAccess::queued(p) >= 1; });
    auto second = async::spawn(getter(p, false));
    auto third = async::spawn(getter(p, false));
    (void)test_wait::eventually([&] { return sgcl::async::detail::PoolAccess::queued(p) >= 3; });
    ASSERT_EQ(sgcl::async::detail::PoolAccess::queued(p), 3u);
    async::scheduler::stop();   // the gets suspended: their wakes must start the workers
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker);
    EXPECT_NO_THROW(p.close());
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    (void)async::scheduler::workers();   // started: the gets queued run
    (void)test_wait::eventually([&] { return first.done() && second.done() && third.done(); });
    ASSERT_TRUE(first.done() && second.done() && third.done()) << "a get after the failed wake was never woken";
    EXPECT_EQ(first.wait(), (int)async::pool_error::reason::closed);
    EXPECT_EQ(second.wait(), (int)async::pool_error::reason::closed);
    EXPECT_EQ(third.wait(), (int)async::pool_error::reason::closed);
    async::scheduler::stop();
}

// A timed get that waits is served by a lease's end, on a thread and in a
// task: the grant closes the get's signal, which its select takes before
// the timeout, and the resource handed on is the one given back
TEST(Pool_Test, ATimedGetThatWaitsIsServedByAReturn) {
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(7); }, o);
    auto until_queued = [&] {
        (void)test_wait::eventually([&] { return sgcl::async::detail::PoolAccess::queued(p) != 0; });   // until the get is on the list (a hang net)
        return sgcl::async::detail::PoolAccess::queued(p);
    };
    // in a task
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    auto t = async::spawn([](async::pool<Conn> p) -> async::task<int> {
        auto r = co_await p.get(std::chrono::hours(1));
        co_return r ? (*r)->id : -1;
    }(p));
    ASSERT_EQ(until_queued(), 1u);
    a = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));   // the lease ends: handed to the get
    EXPECT_EQ(t.wait(), 7);
    EXPECT_EQ(p.idle(), 1u);
    // on a thread
    auto b = p.get().wait();
    ASSERT_TRUE(b);
    std::atomic<int> id = 0;
    std::thread th([&] {
        auto mine = p;
        auto r = mine.get(std::chrono::hours(1)).wait();
        id = r ? (*r)->id : -1;
    });
    ASSERT_EQ(until_queued(), 1u);
    b = sgcl::unexpected(async::pool_error(async::pool_error::reason::closed));
    th.join();
    EXPECT_EQ(id.load(), 7);
    EXPECT_EQ(p.size(), 1u);
    EXPECT_EQ(p.idle(), 1u);
    async::scheduler::stop();
}

// Timed gets of a few microseconds against the ends of leases, on threads:
// each get is served or times out, never both, and nothing is lost (a
// grant that meets a get whose timeout won gives the resource back to the
// next one): in the end every resource is idle and the pool hands out its
// max at once
TEST(Pool_Test, TimedGetsRaceTheReturns) {
    constexpr int Threads = 4, Rounds = 2000, Max = 2;
    async::pool_options o;
    o.max_size = Max;
    std::atomic<int> made = 0;
    async::pool<Conn> p([&made] { return Conn(++made); }, o);
    std::atomic<int> got = 0, timed_out = 0;
    std::vector<std::thread> ts;
    for (int k = 0; k < Threads; ++k) {
        ts.emplace_back([&, k] {
            auto mine = p;
            for (int i = 0; i < Rounds; ++i) {
                auto r = mine.get(std::chrono::microseconds(1 + (i + k) % 50)).wait();
                if (r) {
                    ++got;
                    std::this_thread::yield();
                } else {
                    EXPECT_EQ(r.error().why(), async::pool_error::reason::timed_out);
                    ++timed_out;
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(got.load() + timed_out.load(), Threads * Rounds);
    EXPECT_GT(got.load(), 0);
    EXPECT_EQ(p.size(), (size_t)made.load());
    EXPECT_EQ(p.idle(), p.size());
    auto a = p.get(1s).wait();
    auto b = p.get(1s).wait();
    EXPECT_TRUE(a && b);   // the max, at once: no permit lost
    async::scheduler::stop();
}

// A timed get that waits costs no channel (fix-async-m M5): the grant
// closes a signal inside the get's waiter, which the get's select waits on
// beside the timeout; it was a channel's whole state (720 bytes) and its
// ring made for every timed get that waited. A get of 1 us on an exhausted
// pool, on a thread, timing out: what it allocates is its task's frame,
// its waiter, the select's state and waiters and the timeout's timer.
// Counted in pages (managed_bytes_of), n large enough that a page's
// rounding is a few bytes a get. Printed (Release, arm64): 2080 to 2162
// bytes a get (the timer's and the select's objects vary a little with
// the timer thread's pace); the old code 2916, a channel's state and ring
// more. The bound, 2400, lies between: a channel's state alone passes it
TEST(Pool_Test, Memory_ATimedGetThatWaitsMakesNoChannel) {
    constexpr size_t n = 4000;
    async::pool_options o;
    o.max_size = 1;
    async::pool<Conn> p([] { return Conn(1); }, o);
    auto a = p.get().wait();
    ASSERT_TRUE(a);
    size_t bytes = managed_bytes_of(n, [&] {
        auto b = p.get(1us).wait();
        EXPECT_FALSE(b);
    });
    EXPECT_LE(bytes, n * 2400 + config::page_size) << bytes / n << " bytes a get";
    async::scheduler::stop();
}


namespace {
    // A resource that holds a tracked word (the lease's pool<tracked_ptr<..>>):
    // its object counts its destruction and clears its mark
    struct SweptRes {
        ~SweptRes() {
            magic = 0;
            ++destroyed;
        }

        uint64_t magic = 0xC0FFEE;
        inline static std::atomic<int> destroyed = {0};
    };

    struct FrameMark {
        ~FrameMark() {
            ++destroyed;
        }

        inline static std::atomic<int> destroyed = {0};
    };

    // A task that takes a lease and waits on a channel only its frame holds:
    // abandoned with the lease (DESIGN 597), the sweep ends the lease
    template<class T>
    async::task<> lease_holder(async::pool<T> p, async::channel<int> ch, std::atomic<int>* reached) {
        FrameMark mark;
        auto l = co_await p.get();
        ++*reached;
        (void)co_await ch.receive();   // never: the channel is dropped with the frame
    }

    template<class T>
    SGCL_NOINLINE void abandon_a_lease(async::pool<T>& p, std::atomic<int>& reached) {
        async::channel<int> ch;
        async::go(lease_holder(p, ch, &reached));
        ASSERT_TRUE(test_wait::eventually([&] { return reached.load() == 1; })) << "the task never took its lease";
    }

    template<class P>
    bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }
}

// A lease ended by the sweep (its task abandoned) whose resource holds a
// tracked word drops the resource and frees its place: the lease held the
// only reference to the resource's object, which dies in the same sweep, so
// a resource given back to the pool was a destroyed object handed to the
// next get (audit async-io C1: made 1, destroyed 1, idle 1, the next get's
// object with its destructor run and no new one made)
TEST(Pool_Test, ALeaseEndedByTheSweepDropsItsResource) {
    std::atomic<int> made = 0, reached = 0;
    SweptRes::destroyed = 0;
    FrameMark::destroyed = 0;
    async::pool<tracked_ptr<SweptRes>> p([&made] {
        ++made;
        return make_tracked<SweptRes>();
    });
    abandon_a_lease(p, reached);
    ASSERT_TRUE(collect_until([] { return FrameMark::destroyed.load() == 1 && SweptRes::destroyed.load() == 1; }))
        << "the abandoned task's frame or its resource never collected";
    EXPECT_EQ(p.idle(), 0u) << "a resource of the swept lease went back to the pool";
    EXPECT_EQ(p.size(), 0u) << "the dropped resource's place not freed";
    auto l = p.get().wait();
    ASSERT_TRUE(l);
    EXPECT_EQ((**l)->magic, 0xC0FFEEu) << "the pool handed out a destroyed object";
    EXPECT_EQ(made.load(), 2) << "the get after the sweep made a new resource";
    async::scheduler::stop();
}

// The same lease over a resource of plain data: given back to the pool, as
// before (nothing of it can die with the frame)
TEST(Pool_Test, ALeaseOfPlainDataEndedByTheSweepGoesBack) {
    std::atomic<int> made = 0, reached = 0;
    FrameMark::destroyed = 0;
    async::pool<long> p([&made] { return long(++made); });
    abandon_a_lease(p, reached);
    ASSERT_TRUE(collect_until([] { return FrameMark::destroyed.load() == 1; })) << "the abandoned task's frame never collected";
    EXPECT_EQ(p.idle(), 1u);
    EXPECT_EQ(p.size(), 1u);
    auto l = p.get().wait();
    ASSERT_TRUE(l);
    EXPECT_EQ(**l, 1);
    EXPECT_EQ(made.load(), 1);
    async::scheduler::stop();
}
