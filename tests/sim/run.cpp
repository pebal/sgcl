//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::run (DESIGN 531, 609): one seed, one thread, the same steps and the
// same trace hash every time; the time jumping to the next timer; the
// failures by their kinds and signatures; the program's draws (math, crypto,
// select, retry) the seed's; buggify's sites, rates and allow list; the
// options' limits. A run's facts are counted (steps, the virtual time),
// never read from the real clock.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/net/imap/maildir.h>
#include <sgcl/sim.h>
#include <sgcl/time.h>
#include <tests/sim/sim_test.h>

#include <atomic>
#include <chrono>
#include <set>
#include <source_location>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace {
    using namespace std::chrono_literals;

    // Six tasks that sleep a drawn while, then log a step, yield, log again:
    // the order of the log is the schedule's
    async::task<> ordering(sim::world w) {
        tracked_ptr order = make_tracked<vector<int>>();
        async::wait_group wg;
        auto rnd = w.random();
        for (int i : range(6)) {
            wg.add(1);
            async::go([order, wg, i, d = rnd.next_int(0, 3)]() -> async::task<> {
                co_await async::sleep(duration(std::chrono::milliseconds(d)));
                order->push_back(i);
                co_await async::yield();
                order->push_back(10 + i);
                wg.done();
            });
        }
        co_await wg;
        w.check(order->size() == 12, "every task ran its two steps");
        w.sometimes(order->front() == 0, "task 0 first");
    }

    using sim_test::quiet;
    using sim_test::plain;
    using sim_test::with_dir;

    // Five hits of one buggify point: the hits that fired
    vector<int> five_points() {
        vector<int> fired;
        for (int i = 0; i < 5; ++i) {
            if (buggify()) {
                fired.push_back(i);
            }
        }
        return fired;
    }
}

TEST(SimRun_Tests, TheSameSeedTheSameRun) {
    auto a = sim::run(7, ordering, quiet());
    auto b = sim::run(7, ordering, quiet());
    ASSERT_TRUE(a) << a.error().message();
    ASSERT_TRUE(b) << b.error().message();
    EXPECT_EQ(a->trace_hash, b->trace_hash);
    EXPECT_EQ(a->steps, b->steps);
    EXPECT_EQ(a->elapsed, b->elapsed);
}

TEST(SimRun_Tests, OtherSeedsOtherRuns) {
    std::set<uint64_t> hashes;
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        auto r = sim::run(seed, ordering, quiet());
        ASSERT_TRUE(r) << r.error().message();
        hashes.insert(r->trace_hash);
    }
    EXPECT_GE(hashes.size(), 15u);   // nearly every seed a schedule of its own
}

TEST(SimRun_Tests, EverySchedule) {
    for (auto order : {sim::schedule::random, sim::schedule::pct, sim::schedule::fifo}) {
        sim::options o = quiet();
        o.order = order;
        auto a = sim::run(3, ordering, o);
        auto b = sim::run(3, ordering, o);
        ASSERT_TRUE(a) << a.error().message();
        EXPECT_EQ(a->trace_hash, b->trace_hash);
    }
}

TEST(SimRun_Tests, TimeJumpsToTheNextTimer) {
    const auto real0 = std::chrono::steady_clock::now();
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        const time_point t0 = clock::now();
        const int64_t wall0 = time::now().unix_nano();
        co_await async::sleep(1h);
        w.check(duration(clock::now() - t0) == duration(1h), "an hour passed on the clock");
        w.check(time::now().unix_nano() - wall0 == int64_t(3600) * 1000000000, "and on the wall clock");
        w.check(wall0 == int64_t(1767225600) * 1000000000, "the wall clock starts at options::start");
    }, with_dir(sim::options{.time_limit = 2 * hour}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->elapsed, duration(1h));
    EXPECT_LT(std::chrono::steady_clock::now() - real0, std::chrono::seconds(60));   // a safety net: no real hour
}

// A run's tasks run on the run's thread, the workers stopped: no task of a
// run is on a worker (async::scheduler::on_worker() answers false), so the
// assertions of async's rule 1, a thread's waiting form called in a task
// (DESIGN 1234), never fire in a run. The run answers such a call itself: a
// task's, a group's or an executor's wait on the run's thread fails the run
// (blocking_wait: SimEscapes_Tests.AThreadsWaitOnTheRunsThreadEndsTheProcess),
// and a wait that never returns is a step stuck past its wall limit
// (SimEscapes_Tests.AStepThatNeverReturnsEndsTheProcess)
TEST(SimRun_Tests, NoTaskOfARunIsOnAWorker) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        w.check(!async::scheduler::on_worker(), "the test's task on no worker");
        co_await async::sleep(1ms);
        w.check(!async::scheduler::on_worker(), "and after a wait");
        bool spawned_on_worker = true;
        co_await async::spawn([&spawned_on_worker]() -> async::task<> {
            spawned_on_worker = async::scheduler::on_worker();
            co_return;
        });
        w.check(!spawned_on_worker, "a task the test spawns on no worker");
    }, plain());
    ASSERT_TRUE(r) << r.error().message();
}

TEST(SimRun_Tests, ATestThatReturnsAnErrorFails) {
    auto r = sim::run(1, [](sim::world) -> async::task<expected<void, string>> {
        co_return unexpected(string("the store refused"));
    }, plain());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind(), sim::failure_kind::check);
    EXPECT_EQ(r.error().signature(), string("the store refused"));
    auto ok = sim::run(1, [](sim::world) -> async::task<expected<void, string>> {
        co_return expected<void, string>();
    }, plain());
    EXPECT_TRUE(ok);
}

TEST(SimRun_Tests, CheckFailsTheRunEvenWhenCaught) {
    auto r = sim::run(5, [](sim::world w) -> async::task<> {
        try {
            w.check(1 + 1 == 3, "arithmetic");
        } catch (const sim::check_failed& e) {
            w.check(std::string(e.what()) == "arithmetic", "the exception's text");
        }
        co_await async::sleep(1s);
    }, plain());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind(), sim::failure_kind::check);
    EXPECT_EQ(r.error().signature(), string("arithmetic"));
    EXPECT_EQ(r.error().seed(), 5u);
    EXPECT_TRUE(r.error().scenario().empty());
    const std::string m(r.error().message().as_string_view());
    EXPECT_NE(m.find("seed 5"), std::string::npos) << m;
    EXPECT_NE(m.find("replay: sim::run(5, ...) again in "), std::string::npos) << m;   // run's replay is the same call
}

TEST(SimRun_Tests, FailureKinds) {
    auto exception = sim::run(1, [](sim::world) -> async::task<> {
        throw std::runtime_error("boom");
        co_return;
    }, plain());
    ASSERT_FALSE(exception);
    EXPECT_EQ(exception.error().kind(), sim::failure_kind::exception);
    EXPECT_EQ(exception.error().signature(), string("std::runtime_error: boom"));

    auto unhandled = sim::run(1, [](sim::world) -> async::task<> {
        async::go([]() -> async::task<> {
            throw std::logic_error("lost");
            co_return;
        });
        co_await async::sleep(1s);
    }, plain());
    ASSERT_FALSE(unhandled);
    EXPECT_EQ(unhandled.error().kind(), sim::failure_kind::unhandled);
    EXPECT_EQ(unhandled.error().signature(), string("std::logic_error: lost"));

    auto deadlock = sim::run(1, [](sim::world) -> async::task<> {
        async::channel<int> never(1);
        (void)co_await never.receive();
    }, plain());
    ASSERT_FALSE(deadlock);
    EXPECT_EQ(deadlock.error().kind(), sim::failure_kind::deadlock);

    auto late = sim::run(1, [](sim::world) -> async::task<> {
        co_await async::sleep(2h);
    }, with_dir(sim::options{.time_limit = 1 * hour}));
    ASSERT_FALSE(late);
    EXPECT_EQ(late.error().kind(), sim::failure_kind::time_limit);

    auto spin = sim::run(1, [](sim::world) -> async::task<> {
        for (;;) {
            co_await async::yield();
        }
    }, with_dir(sim::options{.step_limit = 1000}));
    ASSERT_FALSE(spin);
    EXPECT_EQ(spin.error().kind(), sim::failure_kind::step_limit);
    EXPECT_EQ(spin.error().step(), 1000u);
}

TEST(SimRun_Tests, ARunInsideARunAndAnInstalledClock) {
    auto outer = sim::run(1, [](sim::world w) -> async::task<> {
        auto inner = sim::run(2, [](sim::world) -> async::task<> { co_return; });
        w.check(!inner && inner.error().kind() == sim::failure_kind::escape, "a run inside a run refused");
        co_return;
    });
    EXPECT_TRUE(outer) << outer.error().message();
    async::manual_clock clock;
    clock.install();
    auto r = sim::run(1, [](sim::world) -> async::task<> { co_return; });
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind(), sim::failure_kind::escape);
}

TEST(SimRun_Tests, TheProgramsDrawsAreTheSeeds) {
    auto draws = [](uint64_t seed) {
        tracked_ptr out = make_tracked<std::string>();
        auto r = sim::run(seed, [out](sim::world) -> async::task<> {
            auto key = crypto::random::bytes(16);
            for (auto b : key) {
                *out += std::to_string(unsigned(b)) + ".";
            }
            math::random m;
            *out += std::to_string(m.next_int(1000000));
            *out += "|" + std::string(encoding::uuid::v4().to_string().as_string_view());
            co_return;
        }, quiet());
        EXPECT_TRUE(r);
        return *out;
    };
    EXPECT_EQ(draws(11), draws(11));
    EXPECT_NE(draws(11), draws(12));
    // outside a run the system's again
    EXPECT_NE(crypto::random::bytes(16), crypto::random::bytes(16));
}

TEST(SimRun_Tests, UuidV7TakesTheRunsClock) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        co_await async::sleep(90s);
        auto t = encoding::uuid::v7().timestamp();
        w.check(bool(t), "a v7 has a time");
        w.check(t->unix_milli() == (int64_t(1767225600) + 90) * 1000, "the run's wall clock, not the machine's");
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimRun_Tests, TheWorkersOfTheOptions) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        w.check(async::scheduler::workers() == 7, "options::workers");
        tracked_ptr sum = make_tracked<int64_t>(0);
        async::parallel_for(100, [sum](int i) { *sum += i; });   // one lane: the caller
        w.check(*sum == 4950, "parallel_for's result");
        int v = co_await async::spawn_blocking([] { return 42; });
        w.check(v == 42, "a blocking job is a step of the world");
    }, with_dir(sim::options{.faults = fault::none, .workers = 7}));
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimRun_Tests, BuggifyOutsideARunIsFalse) {
    for (int i = 0; i < 100; ++i) {
        EXPECT_FALSE(buggify());
        EXPECT_EQ(buggify_value(fault::small_buffers, 4096, 3), 4096);
    }
}

TEST(SimRun_Tests, BuggifySitesRatesAndAllow) {
    // every site live, every hit fired, every class on
    sim::options all = with_dir(sim::options{.faults = fault::user, .swarm = false, .site_activation = 1.0, .site_rate = 1.0});   // the program's points alone
    tracked_ptr fired = make_tracked<int>(0);
    auto always = sim::run(1, [fired](sim::world) -> async::task<> {
        for (int i = 0; i < 5; ++i) {
            if (buggify()) {
                ++*fired;
            }
        }
        co_return;
    }, all);
    ASSERT_TRUE(always);
    EXPECT_EQ(*fired, 5);
    EXPECT_EQ(always->faults, 5u);
    // the class turned off: none
    *fired = 0;
    sim::options none = all;
    none.faults = fault::none;
    auto off = sim::run(1, [fired](sim::world) -> async::task<> {
        for (int i = 0; i < 5; ++i) {
            if (buggify()) {
                ++*fired;
            }
        }
        co_return;
    }, none);
    ASSERT_TRUE(off);
    EXPECT_EQ(*fired, 0);
    // set_faults from the test: quiet from then on
    *fired = 0;
    auto later = sim::run(1, [fired](sim::world w) -> async::task<> {
        w.set_faults(fault::none);
        for (int i = 0; i < 5; ++i) {
            if (buggify()) {
                ++*fired;
            }
        }
        co_return;
    }, all);
    ASSERT_TRUE(later);
    EXPECT_EQ(*fired, 0);
    // the allow list: only the hit it names (the third, #2), of the same site
    auto first = sim::run(1, [](sim::world w) -> async::task<> {
        (void)five_points();
        w.check(false, "list the faults");
        co_return;
    }, all);
    ASSERT_FALSE(first);
    ASSERT_EQ(first.error().faults().size(), 5u);
    const string third = first.error().faults()[2];
    EXPECT_NE(std::string(third.as_string_view()).find("user@tests/sim/run.cpp:"), std::string::npos) << third;
    EXPECT_NE(std::string(third.as_string_view()).find("#2"), std::string::npos) << third;
    sim::options allowed = all;
    allowed.allow.push_back(third);
    tracked_ptr hits = make_tracked<vector<int>>();
    auto only = sim::run(1, [hits](sim::world) -> async::task<> {
        *hits = five_points();
        co_return;
    }, allowed);
    ASSERT_TRUE(only);
    ASSERT_EQ(hits->size(), 1u);
    EXPECT_EQ((*hits)[0], 2);
}

TEST(SimRun_Tests, BuggifyNamesTheCallersLine) {
    // The default argument of buggify and buggify_value takes the place of
    // the call (DESIGN 799: source_location through the alias of
    // core/aliases.h): the fault a run lists names this file and the line
    // of the call, not a line of buggify.h
    sim::options all = with_dir(sim::options{.faults = fault::user, .swarm = false, .site_activation = 1.0, .site_rate = 1.0});   // the program's points alone
    tracked_ptr line = make_tracked<uint32_t>(0);
    auto point = sim::run(1, [line](sim::world w) -> async::task<> {
        *line = std::source_location::current().line() + 1;
        (void)buggify();
        w.check(false, "list the faults");
        co_return;
    }, all);
    ASSERT_FALSE(point);
    ASSERT_EQ(point.error().faults().size(), 1u);
    EXPECT_EQ(std::string(point.error().faults()[0].as_string_view()), "user@tests/sim/run.cpp:" + std::to_string(*line) + "#0");
    // a knob fires at a site with odds of one half per run: the first seed
    // whose knob fires lists it, under the line of its call
    bool listed = false;
    for (uint64_t seed = 1; seed <= 64 && !listed; ++seed) {
        auto knob = sim::run(seed, [line](sim::world w) -> async::task<> {
            *line = std::source_location::current().line() + 1;
            (void)buggify_value(fault::user, 4096, 3);
            w.check(false, "list the faults");
            co_return;
        }, all);
        ASSERT_FALSE(knob);
        if (knob.error().faults().size() == 1) {
            EXPECT_EQ(std::string(knob.error().faults()[0].as_string_view()), "user@tests/sim/run.cpp:" + std::to_string(*line) + "#0");
            listed = true;
        }
    }
    EXPECT_TRUE(listed);
}

TEST(SimRun_Tests, AKnobHoldsForTheRun) {
    sim::options all = with_dir(sim::options{.faults = fault::user, .swarm = false, .site_activation = 1.0, .site_rate = 1.0});   // the program's points alone
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        tracked_ptr values = make_tracked<std::set<int>>();
        auto r = sim::run(seed, [values](sim::world) -> async::task<> {
            for (int i = 0; i < 10; ++i) {
                values->insert(buggify_value(fault::small_buffers, 4096, 3));
            }
            co_return;
        }, all);
        ASSERT_TRUE(r);
        EXPECT_EQ(values->size(), 1u) << "seed " << seed;
    }
}

TEST(SimRun_Tests, SometimesIsReported) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        w.sometimes(true, "reached");
        w.sometimes(false, "not reached");
        co_return;
    });
    ASSERT_TRUE(r);
    ASSERT_EQ(r->reached.size(), 1u);
    EXPECT_EQ(r->reached[0], string("reached"));
}

TEST(SimRun_Tests, ATraceIsWrittenForAFailure) {
    auto r = sim::run(9, [](sim::world w) -> async::task<> {
        co_await async::sleep(10ms);
        w.check(false, "traced");
    }, plain());
    ASSERT_FALSE(r);
    const std::string path(r.error().trace_path().as_string_view());
    ASSERT_FALSE(path.empty());
    FILE* f = std::fopen(path.c_str(), "r");
    ASSERT_NE(f, nullptr);
    char line[512] = {};
    ASSERT_NE(std::fgets(line, sizeof line, f), nullptr);
    EXPECT_NE(std::string(line).find("\"sgcl_sim\":1,\"seed\":9"), std::string::npos) << line;
    std::string all;
    while (std::fgets(line, sizeof line, f)) {
        all += line;
    }
    std::fclose(f);
    EXPECT_NE(all.find("\"ev\":\"fail\",\"kind\":\"check\",\"what\":\"traced\""), std::string::npos);
    std::remove(path.c_str());
    // trace_level::off: none written
    auto off = sim::run(9, [](sim::world w) -> async::task<> {
        w.check(false, "untraced");
        co_return;
    }, with_dir(sim::options{.trace = sim::trace_level::off}));
    ASSERT_FALSE(off);
    EXPECT_TRUE(off.error().trace_path().empty());
}

TEST(SimRun_Tests, CheckDeterminismPasses) {
    auto r = sim::run(4, ordering, with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
    EXPECT_TRUE(r) << r.error().message();
}

// The collector runs on threads of its own whenever it likes; nothing it
// does decides what runs next (sketch 3.3): the same hashes with a thread
// forcing collections all the time
TEST(SimRun_Tests, TheCollectorIsInvisible) {
    std::vector<uint64_t> quiet_hashes;
    for (uint64_t seed = 1; seed <= 10; ++seed) {
        auto r = sim::run(seed, ordering);
        ASSERT_TRUE(r) << r.error().message();
        quiet_hashes.push_back(r->trace_hash);
    }
    std::atomic<bool> stop = false;
    std::thread busy([&stop] {
        while (!stop.load()) {
            collector::force_collect();
            std::this_thread::sleep_for(1ms);
        }
    });
    for (uint64_t seed = 1; seed <= 10; ++seed) {
        auto r = sim::run(seed, ordering);
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->trace_hash, quiet_hashes[seed - 1]) << "seed " << seed;
    }
    stop = true;
    busy.join();
}

TEST(SimRun_Tests, TheRuntimeWorksAfterARun) {
    ASSERT_TRUE(sim::run(1, ordering));
    // the workers and the timers' thread start again for the program's own tasks
    auto t = async::spawn([]() -> async::task<int> {
        co_await async::sleep(1ms);
        co_return 5;
    });
    EXPECT_EQ(t.wait(), 5);
}

TEST(SimRun_Tests, ALateTimerIsHeldBackOnce) {
    // late_timer at every firing (found by the world's fuzzing: a timer held
    // back at every turn never fired, a sleep ran to the time limit): each
    // firing is late once, at most 10 ms
    sim::options every = with_dir(sim::options{.faults = fault::late_timer, .swarm = false, .site_activation = 1.0, .site_rate = 1.0});
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        const time_point t0 = clock::now();
        for (int i = 0; i < 100; ++i) {
            co_await async::sleep(10ms);
        }
        const duration took = duration(clock::now() - t0);
        w.check(took >= duration(1s) && took <= duration(2s) + duration(1ms), "100 sleeps of 10 ms, each late 10 ms at most");
    }, every);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_GE(r->faults, 100u);
}

TEST(SimRun_Tests, TheMessageListsTheFirstSixteenFaults) {
    sim::options every = with_dir(sim::options{.faults = fault::late_timer, .swarm = false, .site_activation = 1.0, .site_rate = 1.0});
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        for (int i = 0; i < 20; ++i) {
            co_await async::sleep(1ms);
        }
        w.check(false, "after twenty late timers");
    }, every);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().faults().size(), 20u);
    const string m = r.error().message();
    EXPECT_NE(m.as_string_view().find("20 faults ["), std::string_view::npos) << m;
    EXPECT_NE(m.as_string_view().find(" and 4 more]"), std::string_view::npos) << m;
}

TEST(SimRun_Tests, MaildirNamesAreTheRunsOwn) {
    // a maildir's unique names (time, process id, counter, host) from the
    // run's clock and machine: the same seed, the same names, run after run
    std::string names[2];
    for (int i = 0; i < 2; ++i) {
        std::string* out = &names[i];
        auto r = sim::run(5, [out](sim::world) -> async::task<> {
            co_await async::sleep(3ms);
            *out = net::imap::detail::unique_base(10, 12) + " " + net::imap::detail::unique_base(10, 12);
        }, quiet());
        ASSERT_TRUE(r) << r.error().message();
    }
    EXPECT_EQ(names[0], names[1]);
    EXPECT_NE(names[0].find("P1Q1."), std::string::npos) << names[0];   // a run's process id, its own count
}

namespace {
    struct NameOutside {
        std::string name;
        std::atomic<bool> done = false;
        std::thread thread;
    };

    async::task<> names_from_a_thread(sim::world, NameOutside* o) {
        o->thread = std::thread([o] {
            o->name = net::imap::detail::unique_base(10, 12);
            o->done.store(true, std::memory_order_release);
        });
        while (!o->done.load(std::memory_order_acquire)) {
            co_await async::yield();
        }
    }
}

TEST(SimRun_Tests, MaildirNamesOffTheRunsThreadAreTheProcesss) {
    // a maildir's unique name made by a thread outside the run, during it:
    // the process's id and host name (the clock is still the run's); before,
    // the host name was the main machine's, read off the run's thread
    // (DESIGN 909)
    char host[256] = {0};
    ASSERT_EQ(::gethostname(host, sizeof(host) - 1), 0);
    std::string expected_host;
    for (const char* p = host; *p; ++p) {   // maildir's escapes of '/' and ':' (the maildir specification)
        expected_host += *p == '/' ? std::string("\\057") : *p == ':' ? std::string("\\072") : std::string(1, *p);
    }
    NameOutside o;
    auto r = sim::run(5, [&o](sim::world w) { return names_from_a_thread(w, &o); },
                      with_dir(sim::options{.faults = fault::none, .trace = sim::trace_level::off}));   // a failed seed not run again: one thread
    o.thread.join();
    ASSERT_TRUE(r) << r.error().message();
    const std::string& name = o.name;
    EXPECT_NE(name.find("P" + std::to_string(::getpid()) + "Q"), std::string::npos) << name;   // the process's id
    EXPECT_NE(name.find("." + expected_host), std::string::npos) << name << " (the process's host " << expected_host << ")";
    EXPECT_EQ(name.find(".main"), std::string::npos) << name;   // not the run's main machine
}

// A failed run's frames, swept after the run (DESIGN 907; P1 of the review
// of lint-fix-io). world::check throws check_failed in a task whose awaiter
// the step queues; the run ends on the failure there and abandons its
// frames, the queued awaiter holding the failed task. A sweep that frees
// the awaiter while the failed task's frame lives on destroys the task's
// object in the sweep, and before the fix its unread check_failed went to
// the handler installed then: the program's between runs (the default one
// ends the process), on_unhandled_in_run during a later run, which failed
// that run from the collector's thread. The collector's stepper runs the
// cycles at the points the tests choose; the program's handler counts what
// reaches it, and a probe in the failed task's parameters counts its
// destruction (the sweep reached the path: the awaiter freed, the task's
// frame alive).
namespace {
    std::atomic<int> program_reports = 0;
    std::atomic<int> failed_tasks_destroyed = 0;

    // The program's own handler: counts what reaches it, on any thread
    void count_report(std::exception_ptr) {
        program_reports.fetch_add(1, std::memory_order_relaxed);
    }

    // A parameter of the failed task: counts the task's destruction
    struct Probe {
        bool armed = false;

        Probe() = default;

        explicit Probe(bool a)
        : armed(a) {
        }

        Probe(Probe&& o) noexcept
        : armed(std::exchange(o.armed, false)) {
        }

        ~Probe() {
            if (armed) {
                failed_tasks_destroyed.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };

    // The failed task's frame, inverted (the address itself in a frame
    // would be a root): noted by the task at its first step
    uintptr_t failed_frame_inverted = 0;

    async::task<> fails_its_check(sim::world w, Probe) {
        failed_frame_inverted = ~(uintptr_t)async::detail::current_frame;
        co_await async::sleep(1ms);
        w.check(false, "the run's own failure");
    }

    async::task<> awaits(async::task<> child) {
        co_await child;
    }

    async::task<> sleeps(sim::world) {
        co_await async::sleep(1h);
    }

    sim::options untraced() {
        return with_dir(sim::options{.faults = fault::none, .trace = sim::trace_level::off});   // the failed seed not run again
    }

    // Forced inline: the collection runs from the caller's own frame (and
    // clears the dead stack below it); a frame of its own would keep the
    // words of the caller's earlier calls it never writes (DESIGN 1115,
    // rules_lint W3)
    SGCL_ALWAYS_INLINE void start_counting() {
        collector::force_collect(true);
        program_reports = 0;
        failed_tasks_destroyed = 0;
    }

    // A run whose test task fails its check: the awaiters of the test's
    // task (sim::run's own frames: call_test's, which the step queues, and
    // run_on's, which waits for it) are abandoned with it
    SGCL_NOINLINE void fail_a_run() {
        auto r = sim::run(1, [](sim::world w) { return fails_its_check(w, Probe(true)); }, untraced());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().kind(), sim::failure_kind::check);
        EXPECT_EQ(r.error().signature(), string("the run's own failure"));
        EXPECT_EQ(failed_tasks_destroyed.load(), 0);
    }

    // The failed task's frame held by a word of this frame, as a word a
    // dead frame of the run's thread holds it there (the stack is scanned
    // conservatively; the run's thread resumed the task last), and two
    // cycles: the awaiters, allocated before the task's frame and held by
    // nothing, swept apart from it
    SGCL_NOINLINE void sweep_its_awaiters(collector::stepper& s) {
        volatile uintptr_t held = ~failed_frame_inverted;
        s.finish_cycle();
        s.finish_cycle();
        held = 0;
    }
}

TEST(SimRun_Tests, AFailedRunsFramesSweptAfterItReachNoHandler) {
    start_counting();
    auto previous = async::on_unhandled(&count_report);
    {
        collector::stepper s;
        s.finish_cycle();
        fail_a_run();
        collector::clear_stack(SIZE_MAX);
        sweep_its_awaiters(s);
    }
    EXPECT_EQ(failed_tasks_destroyed.load(), 1) << "the awaiters swept, the failed task's frame alive";
    EXPECT_EQ(program_reports.load(), 0) << "a frame of a finished run reported its check_failed";
    async::on_unhandled(previous);
    collector::force_collect(true);
}

TEST(SimRun_Tests, AFailedRunsFramesSweptDuringALaterRunLeaveItAlone) {
    start_counting();
    auto previous = async::on_unhandled(&count_report);
    {
        collector::stepper s;
        s.finish_cycle();
        fail_a_run();
        collector::clear_stack(SIZE_MAX);
        // swept on the collector's thread while this run runs, its handler installed
        auto later = sim::run(2, [&s](sim::world w) {
            sweep_its_awaiters(s);
            return sleeps(w);
        }, untraced());
        EXPECT_TRUE(later) << later.error().message();
    }
    EXPECT_EQ(failed_tasks_destroyed.load(), 1);
    EXPECT_EQ(program_reports.load(), 0);
    async::on_unhandled(previous);
    collector::force_collect(true);
}

// Any task's check, not only the test's, and the order of the review's
// reading: a child that fails its check, made before a flip and marked by
// that cycle (old), awaited by a task let go of made after it (young); a
// young cycle after the run frees the awaiter alone
TEST(SimRun_Tests, AFailedChildsAwaiterSweptAfterTheRunReachesNoHandler) {
    start_counting();
    auto previous = async::on_unhandled(&count_report);
    {
        collector::stepper s(false);   // young cycles: the old child stays
        s.finish_cycle();
        auto r = sim::run(1, [&s](sim::world w) {
            async::task<> child = fails_its_check(w, Probe(true));
            s.finish_cycle();
            async::go(awaits(std::move(child)));
            return sleeps(w);
        }, untraced());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().kind(), sim::failure_kind::check);
        EXPECT_EQ(r.error().signature(), string("the run's own failure"));
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
        s.finish_cycle();
    }
    EXPECT_EQ(failed_tasks_destroyed.load(), 1) << "the awaiter swept, the child's frame alive";
    EXPECT_EQ(program_reports.load(), 0);
    async::on_unhandled(previous);
    collector::force_collect(true);
}

// A task of a run whose object the program holds outside the run, or that a
// thread of the program lets go of (DESIGN 907; D1 of its review): its
// unread exception is found where the object is dropped, on a thread that
// does not sweep, and goes to the handler in place there, as on_unhandled
// says ("the thread that detaches or drops a task already done"): the
// program's after the run and, from a thread of the program, during it.
// Only what the collector finds in a frame a run abandoned reaches no
// handler. A task of an earlier run let go of on a later run's thread is not
// the later run's: the program's handler, the later run untouched.
namespace {
    async::task<> throws_later() {
        co_await async::sleep(1ms);
        throw std::runtime_error("a kept task's exception");
    }

    async::task<> keeps(sim::world, async::task<>* kept) {
        *kept = throws_later();
        (void)kept->spawn();
        co_await async::sleep(10ms);
    }

    async::task<> lets_a_thread_drop_its_child(sim::world w) {
        async::task<> child = throws_later();
        (void)child.spawn();
        co_await async::sleep(10ms);
        w.check(child.done(), "the child ended with its exception");
        std::thread([&child] { child = async::task<>(); }).join();   // a thread of the program lets go of it
    }
}

TEST(SimRun_Tests, ARunsTaskKeptByTheCallerReachesTheProgramsHandler) {
    start_counting();
    auto previous = async::on_unhandled(&count_report);
    {
        async::task<> kept;
        auto r = sim::run(1, [&kept](sim::world w) { return keeps(w, &kept); }, untraced());
        EXPECT_TRUE(r) << r.error().message();
        EXPECT_TRUE(kept.done());
        EXPECT_EQ(program_reports.load(), 0);
    }   // let go of here, on this thread, after the run
    EXPECT_EQ(program_reports.load(), 1) << "a task of a finished run dropped by the program reported nothing";
    async::on_unhandled(previous);
}

TEST(SimRun_Tests, ARunsTaskLetGoOfByAThreadOfTheProgramReachesTheProgramsHandler) {
    start_counting();
    auto previous = async::on_unhandled(&count_report);
    auto r = sim::run(1, lets_a_thread_drop_its_child, untraced());
    EXPECT_TRUE(r) << r.error().message();
    EXPECT_EQ(program_reports.load(), 1) << "a task of the run dropped by a thread of the program reported nothing";
    async::on_unhandled(previous);
}

TEST(SimRun_Tests, AnEarlierRunsTaskLetGoOfInALaterRunReachesTheProgramsHandler) {
    start_counting();
    auto previous = async::on_unhandled(&count_report);
    {
        async::task<> kept;
        auto r = sim::run(1, [&kept](sim::world w) { return keeps(w, &kept); }, untraced());
        EXPECT_TRUE(r) << r.error().message();
        auto later = sim::run(2, [&kept](sim::world w) {
            kept = async::task<>();   // let go of on the later run's thread, while it runs
            return sleeps(w);
        }, untraced());
        EXPECT_TRUE(later) << later.error().message();
        EXPECT_EQ(program_reports.load(), 1) << "an earlier run's task let go of in a later run";
    }
    async::on_unhandled(previous);
}
