//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::simulated_network::host::crash, restart, is_up (DESIGN 531, 609): a
// process crash closes the host's sockets as a process's end does (TCP:
// the peer reads the end, or ECONNRESET where bytes it sent were unread
// there; the listeners gone, a connect refused); a power loss makes the host
// silent (a connect to it waits until connect_timeout, a peer's read until
// its deadline; nothing comes back) until restart(), after which a peer's
// segment to an old connection brings back a reset (RFC 9293, 3.5.3: a
// segment for a connection that does not exist is answered with a reset).
#include <tests/types.h>
#include <sgcl/net/net.h>

#include <chrono>

namespace {
    using namespace std::chrono_literals;
    using sim_t = net::simulated_network;

    async::task<net::connection> accept_one(net::listener l) {
        auto c = co_await l.async_accept();
        co_return c ? *c : net::connection();
    }
}

TEST(SimulatedNetworkCrash_Tests, IsUpUntilAPowerLoss) {
    sim_t sim;
    sim.install();
    auto h = sim.add_host("h");
    EXPECT_TRUE(h.is_up());
    h.crash(io::crash_kind::process);
    EXPECT_TRUE(h.is_up());   // the system stays up
    h.crash(io::crash_kind::power);
    EXPECT_FALSE(h.is_up());
    h.restart();
    EXPECT_TRUE(h.is_up());
    h.restart();              // up already: nothing
    EXPECT_TRUE(h.is_up());
}

TEST(SimulatedNetworkCrash_Tests, AProcessCrashClosesTheSockets) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = net::tcp::connect("server:7");
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    server.crash(io::crash_kind::process);
    // nothing of the client's unread there: the end
    vector<byte> room(16);
    auto end = c->read(room);
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
    // the listener gone: a connect refused
    auto again = net::tcp::connect("server:7");
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), std::errc::connection_refused);
    // its port free: a new listen takes it
    auto l2 = server.run(net::tcp::async_listen(":7")).wait();
    EXPECT_TRUE(l2);
}

TEST(SimulatedNetworkCrash_Tests, AProcessCrashWithBytesUnreadIsAReset) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = net::tcp::connect("server:7");
    ASSERT_TRUE(c);
    ASSERT_TRUE(accepted.wait());
    ASSERT_TRUE(c->write("never read"));
    server.crash(io::crash_kind::process);
    vector<byte> room(16);
    auto r = c->read(room);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::connection_reset);
}

TEST(SimulatedNetworkCrash_Tests, APowerLossIsSilentUntilRestart) {
    async::manual_clock clock;
    clock.install();
    sim_t sim(sim_t::options{.connect_timeout = 10s});
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 5ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    ASSERT_TRUE(accepted.wait());
    server.crash(io::crash_kind::power);
    EXPECT_FALSE(server.is_up());
    // a read waits: no end, no reset comes from a host without power
    const time_point t0 = clock.now();
    c->set_read_deadline(t0 + 2s);
    vector<byte> room(16);
    auto r = clock.run(c->async_read(room));
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    EXPECT_EQ(duration(clock.now() - t0), duration(2s));
    // a connect waits, then times out
    const time_point t1 = clock.now();
    auto dial = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_FALSE(dial);
    EXPECT_EQ(dial.error().code(), std::errc::timed_out);
    EXPECT_EQ(duration(clock.now() - t1), duration(10s));
    // up again: the old connection's next segment brings back a reset
    server.restart();
    c->set_read_deadline(time_point());
    ASSERT_TRUE(clock.run(c->async_write("after")));
    auto reset = clock.run(c->async_read(room));
    ASSERT_FALSE(reset);
    EXPECT_EQ(reset.error().code(), std::errc::connection_reset);
    // and a new listen and connect work, its old listener gone
    auto l2 = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l2);
    auto accepted2 = async::spawn(server.run(accept_one(*l2)));
    auto c2 = clock.run(net::tcp::async_connect("server:7"));
    EXPECT_TRUE(c2);
    EXPECT_TRUE(accepted2.wait());
}

TEST(SimulatedNetworkCrash_Tests, APowerLossDropsWhatTheHostHadOnItsWay) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 50ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s.write("in flight"));   // arrives 50 ms later
    server.crash(io::crash_kind::power);  // before it does
    c->set_read_deadline(clock.now() + 1s);
    vector<byte> room(16);
    auto r = clock.run(c->async_read(room));
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
}

TEST(SimulatedNetworkCrash_Tests, ACrashClosesTheUdpSockets) {
    sim_t sim;
    sim.install();
    auto h = sim.add_host("h");
    auto u = h.run([]() -> async::task<expected<net::udp::socket, io::error>> {
        co_return net::udp::bind(":53");
    }()).wait();
    ASSERT_TRUE(u);
    h.crash(io::crash_kind::process);
    EXPECT_TRUE(u->is_closed());
    auto u2 = h.run([]() -> async::task<expected<net::udp::socket, io::error>> {
        co_return net::udp::bind(":53");
    }()).wait();
    EXPECT_TRUE(u2);   // the port free again
}
