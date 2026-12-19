//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server's write_idle_timeout over the pair in memory
// (net::connection::in_memory) and the simulated network (DESIGN 1276):
// the cases of write_idle_transports.h on each, and a transport dropped
// without close() while its writer waits under the bound, collected with
// its writer's frame, the bound's one timer holding it weakly. Before: both
// transports ignored the bound (set_write_idle did nothing), so a client
// that took nothing held its connection, the handler and the place for
// good. The SSH channel's cases are net/ssh/write_idle.cpp's
#include <tests/types.h>
#include <tests/net/http/write_idle_transports.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/socket.h>

#include <chrono>

using namespace sgcl;
using namespace std::chrono_literals;
using namespace write_idle_test;

namespace {
    // The simulated network's ends: a listener on the main host, a client
    // connected to it (its connect waited for with the timers due fired,
    // the manual clock never moved by it)
    Ends simulated_ends(async::manual_clock& clock) {
        auto l = net::tcp::listen(":80");
        EXPECT_TRUE(l);
        Ends e;
        e.listener = *l;
        e.connect = [&clock]() {
            auto t = async::spawn(net::tcp::async_connect(net::endpoint(net::ip_address::loopback_v4(), 80)));
            EXPECT_TRUE(test_wait::eventually([&] {
                clock.advance(0ms);
                return t.done();
            }));
            auto c = t.wait();
            EXPECT_TRUE(c);
            return c ? *c : net::connection();
        };
        return e;
    }

    // A case run over the pair in memory and over the simulated network,
    // each under a manual clock of its own
    template<class F>
    void on_memory(F&& f) {
        async::manual_clock clock;
        clock.install();
        f(clock, memory_ends());
        clock.uninstall();
    }

    template<class F>
    void on_simulated(F&& f) {
        async::manual_clock clock;
        clock.install();
        {
            net::simulated_network sim;
            sim.install();
            f(clock, simulated_ends(clock));
        }
        clock.uninstall();
    }
}

TEST(HttpWriteIdleTransports_Tests, InMemoryAClientThatTakesNothingIsCut) {
    on_memory([](async::manual_clock& clock, const Ends& ends) { cut_after_the_bound(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, InMemoryAClientTakingAStepWithinEachBoundIsNotCut) {
    on_memory([](async::manual_clock& clock, const Ends& ends) { steps_within_the_bound(clock, ends, 64 * 1024); });
}

TEST(HttpWriteIdleTransports_Tests, InMemoryZeroIsNone) {
    on_memory([](async::manual_clock& clock, const Ends& ends) { zero_is_none(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, InMemoryWriteTimeoutEarlierEndsTheWriteUnmarked) {
    on_memory([](async::manual_clock& clock, const Ends& ends) { write_timeout_first(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, SimulatedAClientThatTakesNothingIsCut) {
    on_simulated([](async::manual_clock& clock, const Ends& ends) { cut_after_the_bound(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, SimulatedAClientTakingAStepWithinEachBoundIsNotCut) {
    on_simulated([](async::manual_clock& clock, const Ends& ends) { steps_within_the_bound(clock, ends, 64 * 1024); });
}

TEST(HttpWriteIdleTransports_Tests, SimulatedZeroIsNone) {
    on_simulated([](async::manual_clock& clock, const Ends& ends) { zero_is_none(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, SimulatedWriteTimeoutEarlierEndsTheWriteUnmarked) {
    on_simulated([](async::manual_clock& clock, const Ends& ends) { write_timeout_first(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, InMemoryAWriteEndedByItsDeadlineLeavesNoPointToTheNext) {
    on_memory([](async::manual_clock& clock, const Ends& ends) { no_point_carried(clock, ends); });
}

TEST(HttpWriteIdleTransports_Tests, SimulatedAWriteEndedByItsDeadlineLeavesNoPointToTheNext) {
    on_simulated([](async::manual_clock& clock, const Ends& ends) { no_point_carried(clock, ends); });
}

// A pair in memory dropped without close() while its writer waits under
// the bound: the pair and the writer's frame are collected (the bound's
// timer holds the pair weakly, RULES 3.4), one timer made for the wait,
// and its fire past the point reaches nothing
TEST(HttpWriteIdleTransports_Tests, APairDroppedWhileItsWriterWaitsIsCollected) {
    async::manual_clock clock;
    clock.install();
    {
        ArmCounter counter;
        tracked_ptr<weak_ptr<int>> mark = make_tracked<weak_ptr<int>>();
        weak_ptr<net::detail::ConnImpl> pair;
        uint64_t added = 0;
        off_frame([&] {
            auto [near, far] = net::connection::in_memory();
            net::detail::ConnectionAccess::impl(far).set_write_idle(60s);
            pair = weak_ptr<net::detail::ConnImpl>(tracked_ptr<net::detail::ConnImpl>(&net::detail::ConnectionAccess::impl(far)));
            const int before = arms.load();
            added = async::detail::timers_instance().counts().added;
            async::spawn(parked_writer(far, mark)).detach();
            ASSERT_TRUE(armed(clock, before));   // the write waits for a reader that never comes
        });
        settle_heap();
        EXPECT_TRUE(pair.expired());
        EXPECT_TRUE(mark->expired());   // the writer's frame gone with its locals
        EXPECT_EQ(async::detail::timers_instance().counts().added - added, 1u);   // the bound's one timer
        clock.advance(61s);   // it fires into nothing
        settle(clock);
    }
    clock.uninstall();
}

// The same over the simulated network: both ends dropped while the
// server's end waits for room under the bound
TEST(HttpWriteIdleTransports_Tests, ASimulatedConnectionDroppedWhileItsWriterWaitsIsCollected) {
    async::manual_clock clock;
    clock.install();
    {
        net::simulated_network sim;
        sim.install();
        ArmCounter counter;
        tracked_ptr<weak_ptr<int>> mark = make_tracked<weak_ptr<int>>();
        weak_ptr<net::detail::ConnImpl> conn;
        uint64_t added = 0;
        off_frame([&] {
            Ends ends = simulated_ends(clock);
            auto near = ends.connect();
            auto far = ends.listener.accept();
            ASSERT_TRUE(far);
            net::detail::ConnectionAccess::impl(*far).set_write_idle(60s);
            conn = weak_ptr<net::detail::ConnImpl>(tracked_ptr<net::detail::ConnImpl>(&net::detail::ConnectionAccess::impl(*far)));
            const int before = arms.load();
            added = async::detail::timers_instance().counts().added;
            async::spawn(parked_writer(*far, mark)).detach();
            ASSERT_TRUE(armed(clock, before));   // the write waits for room the reader never gives
            (void)ends.listener.close();
        });
        settle_heap();
        EXPECT_TRUE(conn.expired());
        EXPECT_TRUE(mark->expired());
        EXPECT_EQ(async::detail::timers_instance().counts().added - added, 1u);
        clock.advance(61s);
        settle(clock);
    }
    clock.uninstall();
}
