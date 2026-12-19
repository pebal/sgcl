//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What leaves the simulated world (DESIGN 531, 609, sketch section 8): a
// thread outside the run touching it, a real descriptor (a pipe, a child
// process), a thread's blocking form on the run's own thread (the run fails
// and the process ends: a death test), a step that does not return in real
// time (the watchdog ends the process: a death test).
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>
#include <src/sim/world_test.h>   // foreign_report_test_hook

#include <atomic>
#include <chrono>
#include <csignal>
#include <thread>

namespace {
    using namespace std::chrono_literals;
    using sim_test::plain;
    using sim_test::with_dir;
}

TEST(SimEscapes_Tests, AThreadOutsideTheRunWakingATask) {
    // the receiver parks on the channel (the test sleeps meanwhile), then
    // the test's step starts a thread of its own whose send wakes it from
    // outside the world
    auto r = sim::run(1, [](sim::world) -> async::task<> {
        async::channel<int> ch;
        async::go([ch]() -> async::task<> {
            (void)co_await ch.receive();
        });
        co_await async::sleep(1ms);
        std::thread outside([ch_word = &ch] { (void)ch_word->try_send(1); });
        outside.join();
        co_await async::sleep(1s);
    }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind(), sim::failure_kind::escape) << r.error().message();
    EXPECT_NE(std::string(r.error().signature().as_string_view()).find("a thread outside the run"), std::string::npos) << r.error().message();
}

TEST(SimEscapes_Tests, ARealPipeAndAChildProcess) {
    auto pipe = sim::run(1, [](sim::world) -> async::task<> {
        auto p = io::pipe();
        (void)p;
        co_return;
    }, plain());
    ASSERT_FALSE(pipe);
    EXPECT_EQ(pipe.error().kind(), sim::failure_kind::escape);
    EXPECT_NE(std::string(pipe.error().signature().as_string_view()).find("io::pipe"), std::string::npos);
    auto child = sim::run(1, [](sim::world) -> async::task<> {
        io::command c("true");
        (void)c.start();
        (void)c.wait();
        co_return;
    }, plain());
    ASSERT_FALSE(child);
    EXPECT_EQ(child.error().kind(), sim::failure_kind::escape);
}

TEST(SimEscapes_Tests, AThreadsWaitOnTheRunsThreadEndsTheProcess) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        (void)sim::run(3, [](sim::world) -> async::task<> {
            auto t = async::spawn([]() -> async::task<int> {
                co_await async::sleep(1ms);
                co_return 1;
            });
            (void)t.wait();   // blocks the one thread the run has
            co_return;
        }, plain());
        std::exit(0);
    }, ::testing::ExitedWithCode(86), "blocking_wait.*replay: sim::run\\(3, \\.\\.\\.\\) again in");
}

TEST(SimEscapes_Tests, AStepThatNeverReturnsEndsTheProcess) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        (void)sim::run(4, [](sim::world) -> async::task<> {
            std::this_thread::sleep_for(30s);   // a call that blocks: the step does not return
            co_return;
        }, with_dir(sim::options{.step_wall_limit = 200 * millisecond}));
        std::exit(0);
    }, ::testing::ExitedWithCode(87), "stuck.*replay: sim::run\\(4, \\.\\.\\.\\) again in");
}

// A thread that is not the run's never touches the world (DESIGN 909): what
// it does that leaves the world (an escape, a timer armed, a task woken, a
// job submitted, from a thread of the program or a destructor the
// collector runs) is recorded in one atomic word of the run, which the
// run's thread reads before each step and turns into the failure there, at
// its own step and time. Before, such a thread called fail() on the world
// itself: it read the run's step and time while the run's thread changed
// them, and the run's thread read the failure without the lock it was
// written under (a data race: under the agent-tsan preset these tests
// report it on the old code). Each thread outside acts while the run's
// thread steps (a task yielding in a loop), never joined inside a step.
namespace {
    struct Outside {
        std::atomic<bool> done = false;
        std::atomic<bool> dropped = false;
        std::atomic<bool> cycles_done = false;
        bool set_in_run = true;   // written by the run's thread, read after the run
        std::thread thread;
    };

    // Yields (one step each) until `flag`, then a few more: the run fails at
    // the step after the report, before them
    async::task<> steps_until(std::atomic<bool>* flag) {
        while (!flag->load(std::memory_order_acquire)) {
            co_await async::yield();
        }
        for (int i = 0; i < 1000; ++i) {
            co_await async::yield();
        }
    }

    async::task<> sets_workers_from_a_thread(sim::world, Outside* o) {
        o->thread = std::thread([o] {
            async::scheduler::set_workers(2);   // during a run: an escape, nothing set
            o->done.store(true, std::memory_order_release);
        });
        co_await steps_until(&o->done);
    }

    async::task<> arms_a_timer_from_a_thread(sim::world, Outside* o) {
        o->thread = std::thread([o] {
            (void)async::after(1 * hour);   // Timers::add: the world's hook, off its thread
            o->done.store(true, std::memory_order_release);
        });
        co_await steps_until(&o->done);
    }

    sim::options untraced() {
        return with_dir(sim::options{.faults = fault::none, .trace = sim::trace_level::off});   // a failed seed not run again: each run starts its thread once
    }

    void expect_escape(const expected<sim::summary, sim::failure>& r, std::string_view text) {
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().kind(), sim::failure_kind::escape) << r.error().message();
        EXPECT_NE(std::string(r.error().signature().as_string_view()).find(text), std::string::npos) << r.error().message();
        EXPECT_GE(r.error().step(), 1u) << "the run's own step";
        EXPECT_EQ(r.error().at(), duration::zero()) << "the run's own time: nothing slept";
    }
}

TEST(SimEscapes_Tests, AThreadOutsideEscapingWhileTheRunStepsFailsItAtItsOwnStep) {
    Outside o;
    auto r = sim::run(5, [&o](sim::world w) { return sets_workers_from_a_thread(w, &o); }, untraced());
    o.thread.join();
    expect_escape(r, "scheduler::set_workers during a run");
}

TEST(SimEscapes_Tests, AThreadOutsideArmingATimerWhileTheRunStepsFailsItAtItsOwnStep) {
    Outside o;
    auto r = sim::run(6, [&o](sim::world w) { return arms_a_timer_from_a_thread(w, &o); }, untraced());
    o.thread.join();
    expect_escape(r, "a thread outside the run armed a timer");
}

// A thread outside the run that sets the environment or registers signals
// during it: before, it wrote the main machine's environment and its list of
// registrations without a lock while the run's thread read them (a data
// race); the run's thread then saw the thread's variable, the process did not
// after the run, and a registration of signals passed unnoticed. Now the
// thread outside reads and writes the process's environment, and its
// registration of signals fails the run (escape)
namespace {
    constexpr const char* EnvName = "SGCL_TEST_909_OUTSIDE";

    async::task<> sets_the_environment_from_a_thread(sim::world, Outside* o) {
        o->thread = std::thread([o] {
            (void)io::setenv(string(EnvName), string("set"));
            o->done.store(true, std::memory_order_release);
        });
        while (!o->done.load(std::memory_order_acquire)) {
            co_await async::yield();
        }
        o->set_in_run = io::getenv(string(EnvName)).has_value();   // the machine's environment
    }

    async::task<> registers_signals_from_a_thread(sim::world, Outside* o) {
        o->thread = std::thread([o] {
            (void)async::signals({SIGUSR2});
            o->done.store(true, std::memory_order_release);
        });
        co_await steps_until(&o->done);
    }
}

TEST(SimEscapes_Tests, AThreadOutsideSettingTheEnvironmentDuringARunSetsTheProcesss) {
    ASSERT_TRUE(io::unsetenv(string(EnvName)));
    Outside o;
    auto r = sim::run(10, [&o](sim::world w) { return sets_the_environment_from_a_thread(w, &o); }, untraced());
    o.thread.join();
    EXPECT_TRUE(r) << r.error().message();
    EXPECT_FALSE(o.set_in_run) << "the machine's environment took the variable of a thread outside the run";
    auto after = io::getenv(string(EnvName));
    ASSERT_TRUE(after.has_value()) << "the process's environment did not take it";
    EXPECT_EQ(*after, string("set"));
    EXPECT_TRUE(io::unsetenv(string(EnvName)));
}

TEST(SimEscapes_Tests, AThreadOutsideRegisteringSignalsDuringARunFailsIt) {
    Outside o;
    auto r = sim::run(11, [&o](sim::world w) { return registers_signals_from_a_thread(w, &o); }, untraced());
    o.thread.join();
    expect_escape(r, "a thread outside the run registered signals");
}

// A destructor the collector runs during the run, its sweep on the
// collector's threads while the run's thread steps: the stepper on a thread
// of its own runs the cycles that free an object of the run whose
// destructor wakes a task of the run (take_frames) or submits a job
// (take_job)
namespace {
    // A channel's receiving end woken by a destructor: the receiver is a
    // task of the run, parked on the channel
    struct WakesOnDeath {
        explicit WakesOnDeath(const async::channel<int>& c)
        : ch(c) {
        }

        async::channel<int> ch;

        ~WakesOnDeath() {
            ch.close();   // used in place: the channel's state lives on, its receiver holds it
        }
    };

    struct SubmitsOnDeath {
        ~SubmitsOnDeath() {
            async::go_blocking([] {});
        }
    };

    async::task<> receives(async::channel<int> ch) {
        (void)co_await ch.receive();
    }

    SGCL_NOINLINE void drop_a_waker(const async::channel<int>& ch) {
        tracked_ptr<WakesOnDeath> w = make_tracked<WakesOnDeath>(ch);
        (void)w;
    }

    SGCL_NOINLINE void drop_a_submitter() {
        tracked_ptr<SubmitsOnDeath> s = make_tracked<SubmitsOnDeath>();
        (void)s;
    }

    async::task<> drops_a_waker(sim::world, Outside* o) {
        async::channel<int> ch;
        async::go(receives(ch));
        for (int i = 0; i < 100; ++i) {
            co_await async::yield();   // the receiver parked on the channel meanwhile
        }
        drop_a_waker(ch);
        collector::clear_stack(SIZE_MAX);
        o->dropped.store(true, std::memory_order_release);
        co_await steps_until(&o->cycles_done);
    }

    async::task<> drops_a_submitter(sim::world, Outside* o) {
        drop_a_submitter();
        collector::clear_stack(SIZE_MAX);
        o->dropped.store(true, std::memory_order_release);
        co_await steps_until(&o->cycles_done);
    }

    // The collector's cycles from a thread of their own, once the run
    // dropped its object: they run while the run's thread steps
    void cycles_after_the_drop(Outside* o, std::atomic<bool>* ready) {
        collector::stepper s;
        s.finish_cycle();
        ready->store(true, std::memory_order_release);
        while (!o->dropped.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        s.finish_cycle();
        s.finish_cycle();
        o->cycles_done.store(true, std::memory_order_release);
    }

    template<class Test>
    expected<sim::summary, sim::failure> run_beside_cycles(Outside& o, Test test) {
        std::atomic<bool> ready = false;
        std::thread cycles([&o, &ready] { cycles_after_the_drop(&o, &ready); });
        while (!ready.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        auto r = sim::run(7, test, untraced());
        o.dropped.store(true, std::memory_order_release);   // a run that failed before its drop lets the cycles end
        cycles.join();
        return r;
    }
}

TEST(SimEscapes_Tests, ADestructorTheCollectorRunsWakingATaskOfTheRunFailsItAtItsOwnStep) {
    collector::force_collect(true);
    Outside o;
    auto r = run_beside_cycles(o, [&o](sim::world w) { return drops_a_waker(w, &o); });
    expect_escape(r, "a destructor the collector ran woke a task of the run");
    collector::force_collect(true);
}

TEST(SimEscapes_Tests, ADestructorTheCollectorRunsSubmittingAJobFailsTheRunAtItsOwnStep) {
    collector::force_collect(true);
    Outside o;
    auto r = run_beside_cycles(o, [&o](sim::world w) { return drops_a_submitter(w, &o); });
    expect_escape(r, "a destructor the collector ran submitted a blocking job");
    collector::force_collect(true);
}

// A thread that read the run's word and is held, by the tests' hook, before
// it records its report, across the run's end and into the next run: its
// report is refused (the word holds the next run's number), so neither run
// fails from it and the world of the first run, let go of at its end, is
// never touched. Before, such a thread kept the first run's world in its
// pointer and called fail() on it after the run had let it go
namespace {
    std::atomic<bool> held = false;
    std::atomic<bool> release_held = false;
    std::atomic<std::thread::id> held_thread;

    void hold_the_report() {
        if (std::this_thread::get_id() != held_thread.load()) {
            return;
        }
        held.store(true, std::memory_order_release);
        while (!release_held.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    }

    async::task<> leaves_a_thread_held(sim::world, Outside* o) {
        o->thread = std::thread([o] {
            held_thread.store(std::this_thread::get_id());
            (void)async::after(1 * hour);   // read the run's word, held before its report
            o->done.store(true, std::memory_order_release);
        });
        while (!held.load(std::memory_order_acquire)) {
            co_await async::yield();
        }
    }   // the run ends with the thread held

    async::task<> releases_the_held_thread(sim::world, Outside* o) {
        release_held.store(true, std::memory_order_release);
        co_await steps_until(&o->done);
    }
}

TEST(SimEscapes_Tests, AThreadHoldingTheRunsWordAcrossItsEndFailsNoRun) {
    held = false;
    release_held = false;
    sim::detail::foreign_report_test_hook.store(&hold_the_report);
    Outside o;
    auto first = sim::run(8, [&o](sim::world w) { return leaves_a_thread_held(w, &o); }, untraced());
    EXPECT_TRUE(first) << first.error().message();
    EXPECT_FALSE(o.done.load()) << "the thread is held past the run's end";
    collector::force_collect(true);   // the first run's world, let go of, collected
    auto second = sim::run(9, [&o](sim::world w) { return releases_the_held_thread(w, &o); }, untraced());
    o.thread.join();
    sim::detail::foreign_report_test_hook.store(nullptr);
    EXPECT_TRUE(second) << second.error().message();
    EXPECT_TRUE(o.done.load());
}

namespace {
    // On a machine: the machine's file at the host file's path, then the trash
    struct Trash {
        bool refused = false;   // move_to_trash answered not_supported
        string trashed;         // what the old code answered: the host's file's place in the trash
        string left;            // the machine's file after the call
    };

    async::task<> trash_on(string path, tracked_ptr<Trash> got) {
        (void)io::mkdir_all(io::path::dir(path));
        (void)io::write_file(path, "the machine's");
        auto r = io::move_to_trash(path);
        if (r) {
            got->trashed = *r;
        } else {
            got->refused = r.error().code() == std::errc::not_supported;
        }
        auto t = io::read_text(path);
        got->left = t ? *t : string();
        co_return;
    }

    async::task<> trash_on_a_machine(sim::world w, string path, tracked_ptr<Trash> got) {
        auto m = w.add_machine("m");
        co_await m.run(trash_on(path, got));
    }
}

// io::move_to_trash in a run: the trash is the real file system's, so the
// call fails the run (escape) and is refused (not_supported) before any call
// of the system; the host's file of the same path is not touched (DESIGN
// 1585). Before, lstat and the trash took the host's file: the test's own
// temporary file went to the user's real trash and the run passed
TEST(SimEscapes_Tests, MoveToTrashTouchesNoFileOfTheHost) {
    const std::string host = std::string(sgcl_test::temp_root_str()) + "/sgcl-sim-trash-" + std::to_string(::getpid()) + ".txt";
    ASSERT_TRUE(io::write_file(host, "the host's"));
    tracked_ptr<Trash> got = make_tracked<Trash>();
    auto r = sim::run(12, [&host, got](sim::world w) { return trash_on_a_machine(w, string(host), got); }, untraced());
    if (!got->trashed.empty()) {
        (void)io::remove_all(got->trashed);   // the old code's: the test's own file out of the trash again
    }
    auto left = io::read_text(host);
    EXPECT_TRUE(left && *left == string("the host's")) << "the host's file was touched";
    EXPECT_TRUE(io::remove(host));
    EXPECT_TRUE(got->refused);
    EXPECT_EQ(got->left, string("the machine's"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind(), sim::failure_kind::escape) << r.error().message();
    EXPECT_NE(std::string(r.error().signature().as_string_view()).find("io::move_to_trash"), std::string::npos) << r.error().message();
}
