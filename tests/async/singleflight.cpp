//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::singleflight: one call per key at a time. Under a manual clock,
// whose advance first waits until the workers are idle (a condition, not
// a time: every task then stands at its wait): many callers of a key, one
// call and one result for all; keys apart run apart; a call after the end
// runs again; what f throws reaches every caller; forget during a call; a
// void result, an expected, a plain function and a coroutine function; the
// blocking form on threads; the empty key; a caller of the key with
// another result type, a const one included (run alone; release builds,
// the debug ones assert);
// copies and equality; and many threads and tasks on few keys, every
// result the one of a call that was in flight. A test whose meaning is
// that a caller joined one particular call (the abandoned runners, the
// threads, the many keys) waits for that call's waiters
// (FlightAccess::waiters) rather than for the idle workers, which say only
// that the caller stands at some wait.
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    struct Clocked {
        async::manual_clock clock;

        Clocked() {
            clock.install();
        }

        ~Clocked() {
            clock.uninstall();
            async::scheduler::stop();
        }
    };

    std::atomic<int> calls{0};

    async::task<int> slow_value(int v) {
        calls.fetch_add(1);
        co_await async::sleep(1s);
        co_return v;
    }

    async::task<int> ask(async::singleflight flights, string key, int v) {
        co_return co_await flights.run(key, [v] { return slow_value(v); });
    }

    async::task<string> slow_text() {
        co_await async::sleep(1s);
        co_return string("slow");
    }

    async::task<string> ask_text(async::singleflight flights, string key) {
        co_return co_await flights.run(key, [] { return slow_text(); });
    }
}

// Many callers of one key: one call, its result for all
TEST(Singleflight_Test, ManyCallersOneCall) {
    Clocked c;
    calls = 0;
    async::singleflight flights;
    vector<async::task<int>> ts;
    for (int i : range(20)) {
        ts.push_back(async::spawn(ask(flights, "k", 100 + i)));
    }
    c.clock.advance(1s);   // every caller joined before the time moves
    int first = ts[0].wait();
    for (auto& t : ts) {
        EXPECT_EQ(t.wait(), first);
    }
    EXPECT_EQ(calls.load(), 1);
    // after the end, the next caller runs again
    auto again = async::spawn(ask(flights, "k", 7));
    c.clock.advance(1s);
    EXPECT_EQ(again.wait(), 7);
    EXPECT_EQ(calls.load(), 2);
}

// Keys apart run apart
TEST(Singleflight_Test, KeysApart) {
    Clocked c;
    calls = 0;
    async::singleflight flights;
    auto a = async::spawn(ask(flights, "a", 1));
    auto b = async::spawn(ask(flights, "b", 2));
    auto e = async::spawn(ask(flights, "", 3));   // the empty key is a key
    auto a2 = async::spawn(ask(flights, "a", 4));
    c.clock.advance(1s);
    EXPECT_EQ(a.wait(), a2.wait());
    EXPECT_EQ(b.wait(), 2);
    EXPECT_EQ(e.wait(), 3);
    EXPECT_EQ(calls.load(), 3);
}

namespace {
    async::task<int> failing() {
        co_await async::sleep(1s);
        throw std::runtime_error("down");
    }

    async::task<string> ask_failing(async::singleflight flights) {
        try {
            co_await flights.run("x", [] { return failing(); });
        } catch (const std::runtime_error& e) {
            co_return string(e.what());
        }
        co_return string("no throw");
    }
}

// What f throws reaches every caller of the call
TEST(Singleflight_Test, AnExceptionForEveryCaller) {
    Clocked c;
    async::singleflight flights;
    vector<async::task<string>> ts;
    for (int i : range(5)) {
        (void)i;
        ts.push_back(async::spawn(ask_failing(flights)));
    }
    c.clock.advance(1s);
    for (auto& t : ts) {
        EXPECT_EQ(t.wait(), "down");
    }
    // the key is free again
    int v = flights.run("x", [] { return 5; }).wait();
    EXPECT_EQ(v, 5);
}

// forget during a call: the next caller starts a new call, the old one's
// callers get the old result, and its end does not erase the new call
TEST(Singleflight_Test, ForgetDuringACall) {
    Clocked c;
    calls = 0;
    async::singleflight flights;
    auto old1 = async::spawn(ask(flights, "k", 1));
    auto old2 = async::spawn(ask(flights, "k", 2));
    c.clock.advance(500ms);
    flights.forget("k");
    auto new1 = async::spawn(ask(flights, "k", 3));
    c.clock.advance(500ms);   // the old call ends; the new one is half way
    EXPECT_EQ(old1.wait(), old2.wait());
    EXPECT_EQ(calls.load(), 2);
    auto new2 = async::spawn(ask(flights, "k", 4));   // joins the new call: the old end left it in place
    c.clock.advance(500ms);
    EXPECT_EQ(new1.wait(), 3);
    EXPECT_EQ(new2.wait(), 3);
    EXPECT_EQ(calls.load(), 2);
    flights.forget("absent");   // nothing to forget
    flights.forget("k");
}

namespace {
    std::atomic<int> voids{0};

    async::task<> slow_void() {
        voids.fetch_add(1);
        co_await async::sleep(1s);
    }

    async::task<> ask_void(async::singleflight flights) {
        co_await flights.run("v", [] { return slow_void(); });
    }

    async::task<expected<int, string>> ask_expected(async::singleflight flights, bool ok) {
        co_return co_await flights.run("e", [ok]() -> expected<int, string> {
            if (ok) {
                return 9;
            }
            return unexpected(string("no"));
        });
    }
}

// A void result; an expected passed on as it is; a plain function
TEST(Singleflight_Test, VoidExpectedAndPlainFunctions) {
    Clocked c;
    voids = 0;
    async::singleflight flights;
    auto a = async::spawn(ask_void(flights));
    auto b = async::spawn(ask_void(flights));
    c.clock.advance(1s);
    a.wait();
    b.wait();
    EXPECT_EQ(voids.load(), 1);
    auto good = async::spawn(ask_expected(flights, true)).wait();
    ASSERT_TRUE(good);
    EXPECT_EQ(*good, 9);
    auto bad = async::spawn(ask_expected(flights, false)).wait();
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error(), "no");
    int plain = 0;
    flights.run("p", [&] { ++plain; }).wait();
    EXPECT_EQ(plain, 1);
    string s = flights.run("s", [] { return string("text"); }).wait();
    EXPECT_EQ(s, "text");
}

// The blocking form on threads: one call while it runs, its result for all
TEST(Singleflight_Test, ThreadsShareACall) {
    async::singleflight flights;
    std::atomic<int> runs{0};
    std::atomic<bool> inside{false}, release{false};
    std::atomic<int> sum{0};
    auto body = [&] {
        runs.fetch_add(1);
        inside = true;
        while (!release) {
            std::this_thread::yield();
        }
        return 11;
    };
    std::thread first([&] {
        async::singleflight mine = flights;
        sum += mine.run("t", body).wait();
    });
    while (!inside) {
        std::this_thread::yield();
    }
    std::vector<std::thread> rest;
    for (int i : range(6)) {
        (void)i;
        rest.emplace_back([&] {
            async::singleflight mine = flights;
            sum += mine.run("t", body).wait();
        });
    }
    // the six at their waits on the call (in flight until the release): a
    // thread that came later would find the key free and run body again
    ASSERT_TRUE(test_wait::eventually([&] { return async::detail::FlightAccess::waiters<int>(flights, "t") == 6; }));
    release = true;
    first.join();
    for (auto& t : rest) {
        t.join();
    }
    EXPECT_EQ(sum.load(), 77);
    EXPECT_EQ(runs.load(), 1);
}

// A coroutine function from a thread: its task waited for there
TEST(Singleflight_Test, ACoroutineFunctionFromAThread) {
    async::singleflight flights;
    int v = flights.run("c", [] { return []() -> async::task<int> { co_return 3; }(); }).wait();
    EXPECT_EQ(v, 3);
}

#ifdef NDEBUG
// A caller of the key with another result type runs alone
TEST(Singleflight_Test, AnotherTypeRunsAlone) {
    Clocked c;
    calls = 0;
    async::singleflight flights;
    auto t = async::spawn(ask(flights, "k", 1));
    c.clock.advance(100ms);
    string other = flights.run("k", [] { return string("alone"); }).wait();
    EXPECT_EQ(other, "alone");
    c.clock.advance(900ms);
    EXPECT_EQ(t.wait(), 1);
}

// A caller whose result type differs from the call's by a const alone
// runs alone too: const string is another type than string (the call's
// identity keeps cv; typeid of the type itself would join it to the call
// of string and leave it waiting on a promise the end never sets). The
// caller waits on a thread of its own with the hang net, so that a join
// shows as a failure rather than a test that never ends
TEST(Singleflight_Test, AConstResultTypeRunsAlone) {
    Clocked c;
    async::singleflight flights;
    auto t = async::spawn(ask_text(flights, "k"));
    c.clock.advance(100ms);
    ASSERT_TRUE(async::detail::FlightAccess::call(flights, "k"));   // the call of string in flight
    std::atomic<int> got{0};   // 1: its own value, 2: another
    std::thread other([&] {
        const string v = flights.run("k", []() -> const string { return string("alone"); }).wait();
        got.store(v == "alone" ? 1 : 2);
    });
    const bool ended = test_wait::eventually([&] { return got.load() != 0; });
    if (ended) {
        other.join();
    } else {
        other.detach();   // joined to the call and never woken: the defect
    }
    ASSERT_TRUE(ended);
    EXPECT_EQ(got.load(), 1);
    c.clock.advance(900ms);
    EXPECT_EQ(t.wait(), "slow");
}
#else
// A build with assertions asserts on a caller of another result type, a
// const one included (const string beside a call of string)
TEST(Singleflight_DeathTest, AnotherTypeAsserts) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        Clocked c;
        async::singleflight flights;
        auto t = async::spawn(ask(flights, "k", 1));
        c.clock.advance(100ms);
        (void)flights.run("k", [] { return string("alone"); }).wait();
    }, "another result type is in flight");
}

TEST(Singleflight_DeathTest, AConstResultTypeAsserts) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH({
        Clocked c;
        async::singleflight flights;
        auto t = async::spawn(ask_text(flights, "k"));
        c.clock.advance(100ms);
        (void)flights.run("k", []() -> const string { return string("alone"); }).wait();
    }, "another result type is in flight");
}
#endif

// Copies share the table; == is identity
TEST(Singleflight_Test, CopiesShareTheTable) {
    Clocked c;
    calls = 0;
    async::singleflight a;
    async::singleflight b = a;
    async::singleflight other;
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == other);
    auto x = async::spawn(ask(a, "k", 1));
    auto y = async::spawn(ask(b, "k", 2));
    auto z = async::spawn(ask(other, "k", 3));
    c.clock.advance(1s);
    EXPECT_EQ(x.wait(), y.wait());
    EXPECT_EQ(z.wait(), 3);
    EXPECT_EQ(calls.load(), 2);
}

namespace {
    std::atomic<long> stress_calls{0};

    async::task<long> stress_task(async::singleflight flights, int key, int n) {
        long got = 0;
        for (int i : range(n)) {
            (void)i;
            got += co_await flights.run(to_string(key), [key] {
                stress_calls.fetch_add(1);
                return (long)key;
            });
        }
        co_return got;
    }
}

// Threads and tasks on few keys at once: every result the key's, f run
// at most once per call
// Many keys in flight at once (about 37 a shard): a shard's buckets grow
// from 8 to 64, each growth made before the shard's lock (DESIGN 686), and
// every call stays found through them: the second caller of each key joins
// the first's call (its waiters, one a key, waited for). Once the calls end
// their entries are gone, and every key runs anew
TEST(Singleflight_Test, ManyKeysInFlightAtOnce) {
    Clocked c;
    async::singleflight flights;
    constexpr int Keys = 600;
    for (int round : range(2)) {
        calls = 0;
        vector<async::task<int>> tasks;
        for (int k : range(2 * Keys)) {
            tasks.push_back(async::spawn(ask(flights, to_string(k % Keys), k % Keys)));
        }
        // every key's second caller joined its call: none of them runs f,
        // so the calls f counts reach Keys and no more
        for (int k : range(Keys)) {
            ASSERT_TRUE(test_wait::eventually([&] { return async::detail::FlightAccess::waiters<int>(flights, to_string(k)) == 1; })) << "round " << round << ", key " << k << ": a caller of a key in flight did not join its call";
        }
        EXPECT_TRUE(test_wait::eventually([&] { return calls.load() >= Keys; }));
        EXPECT_EQ(calls.load(), Keys) << "round " << round << ": a caller of a key in flight ran f again";
        c.clock.advance(1s);
        for (int i : range(2 * Keys)) {
            EXPECT_EQ(tasks[i].wait(), i % Keys);
        }
    }
}

TEST(Singleflight_Test, ManyCallersManyKeys) {
    stress_calls = 0;
    async::singleflight flights;
    std::atomic<long> total{0};
    std::vector<std::thread> ts;
    for (int t : range(4)) {
        ts.emplace_back([&, t] {
            async::singleflight mine = flights;
            long got = 0;
            for (int i : range(2000)) {
                int key = (t + i) % 3;
                got += mine.run(to_string(key), [key] {
                    stress_calls.fetch_add(1);
                    return (long)key;
                }).wait();
            }
            total += got;
        });
    }
    vector<async::task<long>> tasks;
    for (int k : range(8)) {
        tasks.push_back(async::spawn(stress_task(flights, k % 3, 2000)));
    }
    long want = 0;
    for (int t : range(4)) {
        for (int i : range(2000)) {
            want += (t + i) % 3;
        }
    }
    for (int k : range(8)) {
        want += (long)(k % 3) * 2000;
    }
    for (auto& t : ts) {
        t.join();
    }
    for (auto& t : tasks) {
        total += t.wait();
    }
    EXPECT_EQ(total.load(), want);
    EXPECT_LE(stress_calls.load(), 4 * 2000 + 8 * 2000);
    EXPECT_GT(stress_calls.load(), 0);
    async::scheduler::stop();
}

namespace {
    // A result whose copy throws while `armed` is set; its move does not
    struct CopyBomb {
        explicit CopyBomb(int v)
        : v(v) {
        }

        CopyBomb(const CopyBomb& o)
        : v(o.v) {
            if (armed.load()) {
                throw std::runtime_error("the copy of a result");
            }
        }

        CopyBomb(CopyBomb&&) noexcept = default;
        CopyBomb& operator=(const CopyBomb&) = default;
        CopyBomb& operator=(CopyBomb&&) noexcept = default;

        int v;
        inline static std::atomic<bool> armed = false;
    };

    async::task<CopyBomb> slow_bomb() {
        co_await async::sleep(1s);
        co_return CopyBomb(7);
    }

    async::task<int> ask_bomb(async::singleflight flights) {
        try {
            CopyBomb b = co_await flights.run("bomb", [] { return slow_bomb(); });
            co_return b.v;
        } catch (const std::runtime_error&) {
            co_return -1;
        }
    }
}

// The copy of the result for the callers that wait throws (exception
// policy: a copy of an element may throw): every caller of the call gets
// that exception, the one that ran f too. It used to reach the runner
// alone, the waiters' promise never set: they waited for good (audit
// async 7). A caller still waiting past its timeout gives timed_out
TEST(Singleflight_Test, ACopyForTheWaitersThatThrowsReachesThemAll) {
    Clocked c;
    async::singleflight flights;
    vector<async::task<sgcl::expected<int, async::timed_out>>> ts;
    for (int i : range(3)) {
        (void)i;
        ts.push_back(async::spawn(async::with_timeout(ask_bomb(flights), 10s)));
    }
    CopyBomb::armed = true;
    c.clock.advance(1s);    // every caller joined: the call ends, its copy for the waiters throws
    c.clock.advance(10s);   // past the timeouts: a caller left waiting ends with timed_out
    int threw = 0;
    for (auto& t : ts) {
        auto r = t.wait();
        ASSERT_TRUE(r.has_value()) << "a caller left waiting for a promise nobody set";
        if (*r == -1) {
            ++threw;
        }
    }
    CopyBomb::armed = false;
    EXPECT_EQ(threw, 3);
    // the key is free again
    EXPECT_EQ(flights.run("bomb", [] { return CopyBomb(8); }).wait().v, 8);
}

namespace {
    std::atomic<int> sf_hung{0};
    std::atomic<int> sf_runner_gone{0};

    struct RunnerMark {
        ~RunnerMark() {
            ++sf_runner_gone;
        }
    };

    // f's task waits on a channel only the frames of the runner and of
    // f's task, and the test, hold:
    // once the test lets go of it, the runner's frame, awaiting the task,
    // is abandoned with it (DESIGN 597)
    async::task<int> sf_hang(async::channel<int> ch) {
        ++sf_hung;
        auto v = co_await ch.receive();
        co_return v.value_or(0);
    }

    async::task<> sf_runner(async::singleflight flights, async::channel<int> ch) {
        RunnerMark mark;
        (void)co_await flights.run("k", [ch] { return sf_hang(ch); });
    }

    // A caller of the key: f's value 7 when it runs the call, -1 for the
    // exception of a call that ended without a value
    async::task<int> sf_caller(async::singleflight flights) {
        try {
            co_return co_await flights.run("k", []() -> async::task<int> { co_return 7; });
        } catch (const std::runtime_error&) {
            co_return -1;
        }
    }

    // The runner of the key started, f's task at its wait on `hold`, which
    // the test keeps until it lets the runner go: a collection before that
    // finds the runner reachable, whatever started it. A runner swept by a
    // cycle that the garbage of the tests before started, before the
    // caller meant to join its call came, left the key free: that caller
    // ran f itself (DESIGN 880). The collection here is that case
    SGCL_NOINLINE void start_abandoned_runner(async::singleflight& flights, async::channel<int>& hold) {
        sf_hung = 0;
        sf_runner_gone = 0;
        async::go(sf_runner(flights, hold));
        ASSERT_TRUE(test_wait::eventually([] { return sf_hung.load() == 1; })) << "the runner never started f";
        collector::force_collect(true);
        ASSERT_EQ(sf_runner_gone.load(), 0) << "the runner swept while the test held it";
    }

    // The caller at its wait on the runner's call
    bool joined_the_call(const async::singleflight& flights) {
        return test_wait::eventually([&] { return async::detail::FlightAccess::waiters<int>(flights, "k") == 1; });
    }

    bool sweep_the_runner() {
        for (int i = 0; i < 30 && sf_runner_gone.load() == 0; ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return sf_runner_gone.load() == 1;
    }
}

namespace {
    using Timed = sgcl::expected<int, async::timed_out>;

    // What a test of an abandoned runner keeps past the sweep: the table and
    // the tasks of the callers, none of which reaches the runner's frame. The
    // tests touch the flights, the channel and the tasks only in frames of
    // their own (off_frame) and look for the runner's end in the test's
    // frame, which never touched them (RULES 7, counting objects): an
    // inlined call of the library leaves words of what it worked on in the
    // frame it runs in, more of them in a build with the sanitizers'
    // instrumentation, and a word of the test's frame that reached the
    // runner (its channel, its frame, f's task) kept it alive through the
    // conservative scan of the stack. The optimized build with the
    // undefined-behaviour sanitizer of the stage close (Apple clang) never
    // collected the runner after a forget() with a caller joined, 5 of 5
    // (DESIGN 941)
    struct AbandonedCase {
        async::singleflight flights;
        async::task<Timed> joined;
        async::task<Timed> next;
    };

    // The runner started and let go of in a frame of its own (its channel
    // ends with it), after a caller joined its call when `join`, and the
    // key forgotten when `forget`; whether the caller joined
    SGCL_NOINLINE bool abandon_a_runner(tracked_ptr<AbandonedCase>& k, bool join, bool forget) {
        bool joined = true;
        off_frame([&] {
            k = make_tracked<AbandonedCase>();
            async::channel<int> hold;
            start_abandoned_runner(k->flights, hold);
            if (join) {
                k->joined = async::spawn(async::with_timeout(sf_caller(k->flights), 10s));
                joined = joined_the_call(k->flights);
            }
            if (forget) {
                k->flights.forget("k");
            }
        });
        return joined;
    }
}

// A runner whose frame the sweep destroys (f's task waits on what was
// dropped with it) ends its call: a caller that joined it gets an exception,
// and the next caller of the key runs f. The call stayed in the table, and
// every later caller of the key waited for good (audit async-io M2)
TEST(Singleflight_Test, AnAbandonedRunnerEndsItsCall) {
    Clocked c;
    tracked_ptr<AbandonedCase> k;
    const bool joined = abandon_a_runner(k, true, false);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(joined) << "the caller never joined the call in flight";
    ASSERT_TRUE(sweep_the_runner()) << "the abandoned runner's frame never collected";
    optional<Timed> j, n;
    off_frame([&] {
        k->next = async::spawn(async::with_timeout(sf_caller(k->flights), 10s));
        c.clock.advance(10s);   // past the timeouts: a caller left waiting ends with timed_out
        j = k->joined.wait();
        n = k->next.wait();
    });
    ASSERT_TRUE(j->has_value()) << "the caller that joined the abandoned call waited for good";
    EXPECT_EQ(**j, -1);
    ASSERT_TRUE(n->has_value()) << "the next caller of the key waited for the abandoned call";
    EXPECT_EQ(**n, 7);
}

// The end of an abandoned runner in the sweep takes the call's entry out of
// the table, as any end does (DESIGN 686). It used to leave it there, marked
// ended, for the next caller of the key to take out (DESIGN 676): a key
// nobody called again kept its call, and its promise, for good
TEST(Singleflight_Test, AnAbandonedRunnersEntryLeavesTheTable) {
    Clocked c;
    tracked_ptr<AbandonedCase> k;
    size_t before = 0;
    off_frame([&] {
        k = make_tracked<AbandonedCase>();
        async::channel<int> hold;
        start_abandoned_runner(k->flights, hold);
        before = async::detail::FlightAccess::calls(k->flights);
    });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(before, 1u);
    ASSERT_TRUE(sweep_the_runner()) << "the abandoned runner's frame never collected";
    EXPECT_EQ(async::detail::FlightAccess::calls(k->flights), 0u) << "the abandoned call left in the table";
}

// The same after a forget(): the key's entry is gone, the call only the
// runner's and its waiters'. A waiter holds the call, so that the runner's
// end, run by the sweep, finds it alive and gives its waiters the exception
TEST(Singleflight_Test, AnAbandonedRunnerAfterAForgetEndsItsCall) {
    Clocked c;
    tracked_ptr<AbandonedCase> k;
    const bool joined = abandon_a_runner(k, true, true);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(joined) << "the caller never joined the call in flight";
    ASSERT_TRUE(sweep_the_runner()) << "the abandoned runner's frame never collected";
    optional<Timed> j;
    int again = 0;
    off_frame([&] {
        c.clock.advance(10s);
        j = k->joined.wait();
        again = k->flights.run("k", [] { return 8; }).wait();
    });
    ASSERT_TRUE(j->has_value()) << "the caller that joined the abandoned call waited for good";
    EXPECT_EQ(**j, -1);
    EXPECT_EQ(again, 8);
}

namespace {
    async::task<int> seven() {
        co_return 7;
    }

    // f, a function that returns a task, throws before it makes one: out of
    // the runner's await_ready, its awaiter destroyed with the call open
    async::task<int> sf_factory_throws(async::singleflight flights) {
        try {
            co_return co_await flights.run("f", []() -> async::task<int> {
                if (calls.fetch_add(1) >= 0) {
                    throw std::runtime_error("no task");
                }
                return seven();
            });
        } catch (const std::runtime_error&) {
            co_return -1;
        }
    }

    async::task<int> sf_factory_seven(async::singleflight flights) {
        co_return co_await flights.run("f", [] { return seven(); });
    }
}

// The runner's awaiter destroyed with its call open off the sweep (f threw
// before it made its task) ends the call: the next caller of the key runs f.
// The call stayed in the table, and the next caller waited for good
TEST(Singleflight_Test, AFactoryThatThrowsEndsItsCall) {
    Clocked c;
    calls = 0;
    async::singleflight flights;
    auto first = async::spawn(async::with_timeout(sf_factory_throws(flights), 10s));
    auto f = first.wait();   // its call ended before the next caller of the key comes
    ASSERT_TRUE(f.has_value());
    EXPECT_EQ(*f, -1);
    auto next = async::spawn(async::with_timeout(sf_factory_seven(flights), 10s));
    c.clock.advance(10s);   // past the timeouts: a caller left waiting ends with timed_out
    auto n = next.wait();
    ASSERT_TRUE(n.has_value()) << "the next caller of the key waited for the call whose f threw";
    EXPECT_EQ(*n, 7);
}
