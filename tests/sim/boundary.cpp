//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::world and sim::machine at their boundaries (DESIGN 408, 1005; module
// review D6): both handles of the atomic protocol (req::handle, ==, a word
// of atomic<>), every public method of a default-constructed (empty) and of
// a moved-from handle — an empty one throws std::logic_error at the call
// for every operation but operator bool and == (DESIGN 782), a moved-from
// one is the same handle (a handle's move copies its word) — and the cycle
// of RULES 11.10: an object of the program holding the handle while the
// handle's state reaches back to it, collected whole. sim::failure (package
// 1274): an empty one throws at every observer, a moved-from one is the same. Before: no ==, no
// protocol, and an empty handle's operations were null dereferences where
// assertions are off.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
    using namespace std::chrono_literals;
    using sim_test::quiet;

    // The message of an empty handle's logic_error, or "" when the call
    // threw nothing (or something else)
    template<class F>
    std::string logic_error_of(F&& f) {
        try {
            f();
        } catch (const std::logic_error& e) {
            return e.what();
        } catch (...) {
            return "another exception";
        }
        return "";
    }

    const std::string EmptyWorld = "sgcl::sim::world: an operation on an empty handle (default-constructed)";
    const std::string EmptyMachine = "sgcl::sim::machine: an operation on an empty handle (default-constructed)";
    const std::string EmptyFailure = "sgcl::sim::failure: an operation on an empty handle (default-constructed)";
}

static_assert(sgcl::req::handle<sim::world> && sizeof(sim::world) == sizeof(void*));
static_assert(sgcl::req::handle<sim::machine> && sizeof(sim::machine) == sizeof(void*));
static_assert(std::is_nothrow_default_constructible_v<sim::world> && std::is_nothrow_default_constructible_v<sim::machine>);
// an empty handle's operations throw: none of them is noexcept but bool and ==
static_assert(!noexcept(std::declval<const sim::world&>().now()) && !noexcept(std::declval<const sim::world&>().seed()));
static_assert(!noexcept(std::declval<const sim::machine&>().is_up()) && !noexcept(std::declval<const sim::machine&>().disk()));
static_assert(noexcept(bool(std::declval<const sim::world&>())) && noexcept(std::declval<const sim::world&>() == std::declval<const sim::world&>()));
static_assert(noexcept(bool(std::declval<const sim::machine&>())) && noexcept(std::declval<const sim::machine&>() == std::declval<const sim::machine&>()));

// Every operation of an empty world throws the empty handle's logic_error at
// the call; operator bool and == answer
TEST(SimBoundary_Tests, AnEmptyWorldThrowsAtTheCall) {
    sim::world w;   // add_machine is not const
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == sim::world());
    EXPECT_EQ(logic_error_of([&] { (void)w.add_machine("m"); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { (void)w.add_machine("m", sim::machine_options()); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { (void)w.main_machine(); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { (void)w.network(); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { (void)w.seed(); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { (void)w.now(); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { (void)w.random(); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { w.set_faults(fault::none); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { w.check(true, "fine"); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { w.check(false, "not fine"); }), EmptyWorld);
    EXPECT_EQ(logic_error_of([&] { w.sometimes(true, "reached"); }), EmptyWorld);
}

// The same for an empty machine, run() refusing it before a task is made
TEST(SimBoundary_Tests, AnEmptyMachineThrowsAtTheCall) {
    const sim::machine m;
    EXPECT_FALSE(m);
    EXPECT_TRUE(m == sim::machine());
    EXPECT_EQ(logic_error_of([&] { (void)m.name(); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { (void)m.host(); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { (void)m.disk(); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { (void)m.run([]() -> async::task<> { co_return; }()); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { m.crash(); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { m.crash(io::crash_kind::process); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { m.restart(); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { (void)m.is_up(); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { m.signal(SIGTERM); }), EmptyMachine);
    EXPECT_EQ(logic_error_of([&] { m.set_faults(fault::none); }), EmptyMachine);
}

// Every operation of a default-constructed failure, and of one moved from
// it, throws the empty handle's logic_error at the call (package 1274: on the
// old code each read the null state, a SIGSEGV where assertions are off)
TEST(SimBoundary_Tests, AnEmptyFailureThrowsAtTheCall) {
    sim::failure f;
    sim::failure moved(std::move(f));
    for (const sim::failure* e : {&f, &moved}) {
        EXPECT_EQ(logic_error_of([&] { (void)e->message(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->kind(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->seed(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->scenario(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->signature(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->step(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->at(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->faults(); }), EmptyFailure);
        EXPECT_EQ(logic_error_of([&] { (void)e->trace_path(); }), EmptyFailure);
    }
}

// A failure moved from is the same failure (the move copies the word): every
// observer answers as the one moved to, from the same state
TEST(SimBoundary_Tests, AMovedFromFailureIsTheSame) {
    sim::options o = quiet();
    o.trace = sim::trace_level::off;   // no trace written: trace_path() empty
    auto r = sim::run(8, [](sim::world w) -> async::task<> {
        co_await async::sleep(2s);
        w.check(false, "the invariant");
    }, o);
    ASSERT_FALSE(r.has_value());
    sim::failure f = r.error();
    sim::failure g(std::move(f));
    EXPECT_EQ(f.message(), g.message());
    EXPECT_EQ(f.kind(), sim::failure_kind::check);
    EXPECT_EQ(f.kind(), g.kind());
    EXPECT_EQ(f.seed(), 8u);
    EXPECT_EQ(f.seed(), g.seed());
    EXPECT_EQ(&f.scenario(), &g.scenario());
    EXPECT_EQ(f.signature(), string("the invariant"));
    EXPECT_EQ(&f.signature(), &g.signature());
    EXPECT_EQ(f.step(), g.step());
    EXPECT_EQ(f.at(), duration(2s));
    EXPECT_EQ(f.at(), g.at());
    EXPECT_EQ(&f.faults(), &g.faults());
    EXPECT_EQ(&f.trace_path(), &g.trace_path());
    EXPECT_TRUE(f.trace_path().empty());
}

// A moved-from world and machine are the same handles (the move copies the
// word): every method answers as the handle moved to does; == by identity
TEST(SimBoundary_Tests, MovedFromHandlesAreTheSame) {
    auto r = sim::run(7, [](sim::world w) -> async::task<> {
        sim::world other = w;
        sim::world moved(std::move(other));
        w.check(bool(other) && other == w && moved == w, "a moved-from world is the same world");
        w.check(other.seed() == 7 && other.now() == w.now(), "the moved-from world's seed and clock");
        w.check(&other.network() == &w.network(), "the same network");
        w.check(other.main_machine() == w.main_machine(), "the same main machine");
        sim::machine db = other.add_machine("db");
        w.check(bool(db) && db.name() == string("db"), "a machine added through the moved-from world");
        (void)other.random().next_int(10);
        other.set_faults(fault::none);
        other.check(true, "a check through the moved-from world");
        other.sometimes(true, "reached through the moved-from world");
        sim::machine m2 = db;
        sim::machine m3(std::move(m2));
        w.check(bool(m2) && m2 == db && m3 == db, "a moved-from machine is the same machine");
        w.check(m2.name() == string("db") && m2.is_up(), "its name and state");
        w.check(&m2.disk() == &db.disk(), "the same disk");
        w.check(m2.host().address() == db.host().address(), "the same host");
        m2.set_faults(fault::none);
        m2.signal(SIGTERM);
        m2.crash(io::crash_kind::process);
        w.check(!db.is_up(), "crashed through the moved-from machine");
        m2.restart();
        w.check(db.is_up(), "restarted through the moved-from machine");
        co_await m2.run([]() -> async::task<> { co_return; }());
        // two worlds of two runs, two machines of one: not equal
        w.check(!(db == w.main_machine()), "two machines");
        w.check(!(w == sim::world()), "a run is not an empty world");
        co_return;
    }, quiet());
    ASSERT_TRUE(r) << r.error().message();
}

// A world and a machine as words of atomic<>: stored, loaded, compared
// by identity
TEST(SimBoundary_Tests, AtomicHandles) {
    auto r = sim::run(3, [](sim::world w) -> async::task<> {
        sgcl::atomic<sim::world> aw;
        w.check(!aw.load(), "an empty atomic world");
        aw.store(w);
        w.check(aw.load() == w, "the world stored");
        sgcl::atomic<sim::machine> am;
        am.store(w.main_machine());
        w.check(am.load() == w.main_machine(), "the machine stored");
        sim::machine expected_m = w.main_machine();
        w.check(am.compare_exchange_strong(expected_m, sim::machine()), "exchanged by identity");
        w.check(!am.load(), "the empty machine stored");
        co_return;
    }, quiet());
    ASSERT_TRUE(r) << r.error().message();
}

// RULES 11.10: an object of the program holds the world and a machine,
// and the run's state reaches back to it (a task of the machine sleeping
// past the test's end holds it in its frame, the world's timer holds the
// frame): when the run is over, a full collection leaves nothing of either
namespace {
    std::atomic<int> holders_destroyed{0};

    struct Holder {
        sim::world w;
        sim::machine m;

        ~Holder() {
            holders_destroyed.fetch_add(1);
        }
    };
}

TEST(SimBoundary_Tests, ACycleThroughTheHandlesIsCollected) {
    collector::force_collect(true);
    const int before = holders_destroyed.load();
    const size_t worlds_before = live_objects_named("WorldState");
    off_frame([] {
        auto r = sim::run(5, [](sim::world w) -> async::task<> {
            tracked_ptr<Holder> h = make_tracked<Holder>();
            h->w = w;
            h->m = w.add_machine("db");
            async::go(h->m.run([](tracked_ptr<Holder> h) -> async::task<> {
                co_await async::sleep(24h);   // past the test's end: the run's timer holds the frame
                (void)h;
            }(h)));
            co_return;
        }, quiet());
        EXPECT_TRUE(r) << r.error().message();
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(holders_destroyed.load() - before, 1);
    EXPECT_EQ(live_objects_named("WorldState"), worlds_before);
}
