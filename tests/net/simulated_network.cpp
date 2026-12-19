//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::simulated_network: the hosts and their names and addresses, TCP and
// UDP routed to it from the module's calls while it is installed, the
// arithmetic of latency and bandwidth exact under the manual clock, the
// draws of loss, duplication and reordering the same for the same seed (and
// the counts a model of the hash in Python gives), partitions and heals,
// deadlines, close and flow control, multicast, and HTTP over it unchanged.
// The socket's behaviour the simulation keeps (net-conn 14): a client port
// never shared by two live connections, a write to a peer that closed taken
// and its reset back a round trip later, a close with bytes unread a reset,
// a full backlog dropping the SYN until connect_timeout, and a connected UDP
// socket's ECONNREFUSED for a port no socket holds.
#include <tests/types.h>
#include <sgcl/net/http.h>
#include <sgcl/net/net.h>
#include <tests/common/text_bytes.h>
#include <src/net/connection_state.h>
#include <src/net/socket_state.h>
#include <src/net/simulated_network_state.h>   // SimWaiters: the waits on a signal (white box)

#include <chrono>
#include <stdexcept>

namespace {
    using namespace std::chrono_literals;
    using sim_t = net::simulated_network;

    duration since(const async::manual_clock& clock, time_point t0) {
        return duration(clock.now() - t0);
    }

    async::task<string> echo_once(net::listener l) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return string("accept failed");
        }
        auto line = co_await c->async_read_line();
        if (!line || !*line) {
            co_return string("no line");
        }
        co_await c->async_write(**line + "\n");
        co_return **line;
    }

    async::task<string> ask(string address, string text) {
        auto c = co_await net::tcp::async_connect(address);
        if (!c) {
            co_return string(c.error().message());
        }
        co_await c->async_write(text + "\n");
        auto line = co_await c->async_read_line();
        if (!line || !*line) {
            co_return string("no reply");
        }
        co_return **line;
    }

    // The datagrams a socket has now, each as text, until a read would wait
    // (a deadline of zero more of the clock)
    vector<string> drain(const net::udp::socket& s) {
        vector<string> out;
        vector<byte> room(2048);
        for (;;) {
            s.set_read_deadline(sgcl::clock::now() + 1ms);
            auto d = s.receive_from(room);
            if (!d) {
                break;
            }
            out.push_back(string(room.as_slice().first(d->size)));
        }
        s.set_read_deadline(time_point());
        return out;
    }

    async::task<net::endpoint> peer_of_accept(net::listener l) {
        auto c = co_await l.async_accept();
        co_return c ? c->remote_endpoint() : net::endpoint();
    }

    async::task<expected<net::udp::datagram, io::error>> receive_one(net::udp::socket s) {
        vector<byte> room(64);
        co_return co_await s.async_receive_from(room);
    }

    async::task<net::endpoint> local_of_connect(string address) {
        auto c = co_await net::tcp::async_connect(address);
        co_return c ? c->local_endpoint() : net::endpoint();
    }
}

// --- install, hosts, names ------------------------------------------------

// sim_span(r, limit), a link's jitter: r modulo the count of nanosecond spans
// from 0 to limit (limit + 1), in uint64_t. At duration::max() the count is
// 2^63: r = 2^64 - 1 gives 2^63 - 1, the whole limit, r = 2^63 gives 0.
// Checked at compile time, where a signed overflow does not compile: before,
// the count was n + 1 in int64_t, undefined at duration::max() (DESIGN 1095)
namespace {
    using net::detail::sim_span;
    static_assert(sim_span(0, duration::max()) == duration::zero());
    static_assert(sim_span(1, duration::max()) == duration(std::chrono::nanoseconds(1)));
    static_assert(sim_span(UINT64_MAX, duration::max()) == duration::max());
    static_assert(sim_span(uint64_t(1) << 63, duration::max()) == duration::zero());
    static_assert(sim_span(25, duration(std::chrono::nanoseconds(10))) == duration(std::chrono::nanoseconds(3)));
    static_assert(sim_span(UINT64_MAX, duration::zero()) == duration::zero());
    static_assert(sim_span(UINT64_MAX, -duration(std::chrono::nanoseconds(1))) == duration::zero());
}

TEST(SimulatedNetwork_Tests, InstallAndUninstall) {
    sim_t sim;
    EXPECT_FALSE(sim.installed());
    sim.install();
    EXPECT_TRUE(sim.installed());
    sim.install();   // twice: the same network
    EXPECT_TRUE(sim.installed());
    sim.uninstall();
    EXPECT_FALSE(sim.installed());
    sim.uninstall();   // not installed: nothing
    EXPECT_FALSE(sim.installed());
}

TEST(SimulatedNetwork_Tests, TheDestructorUninstalls) {
    {
        sim_t sim;
        sim.install();
    }
    sim_t other;   // a second network may be installed now
    other.install();
    EXPECT_TRUE(other.installed());
}

TEST(SimulatedNetwork_Tests, HostsAndTheirAddresses) {
    sim_t sim;
    EXPECT_EQ(sim.main_host().name(), "main");
    EXPECT_EQ(sim.main_host().address(), net::ip_address("10.0.0.1"));
    auto a = sim.add_host("A");
    auto b = sim.add_host("b", net::ip_address("fd00::b"));
    auto c = sim.add_host("c");
    EXPECT_EQ(a.name(), "a");
    EXPECT_EQ(a.address(), net::ip_address("10.0.0.2"));
    EXPECT_EQ(b.address(), net::ip_address("fd00::b"));
    EXPECT_EQ(c.address(), net::ip_address("10.0.0.3"));
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == b);
    net::simulated_network::host none;
    EXPECT_FALSE(static_cast<bool>(none));
    EXPECT_TRUE(static_cast<bool>(a));
    EXPECT_TRUE(none == net::simulated_network::host());
}

TEST(SimulatedNetwork_Tests, HostsRefusedForBadNamesAndAddresses) {
    sim_t sim;
    sim.add_host("db");
    EXPECT_THROW(sim.add_host(""), std::invalid_argument);
    EXPECT_THROW(sim.add_host("DB."), std::invalid_argument);
    EXPECT_THROW(sim.add_host("localhost"), std::invalid_argument);
    EXPECT_THROW(sim.add_host("main"), std::invalid_argument);
    EXPECT_THROW(sim.add_host("x", net::ip_address("127.0.0.1")), std::invalid_argument);
    EXPECT_THROW(sim.add_host("y", net::ip_address("0.0.0.0")), std::invalid_argument);
    EXPECT_THROW(sim.add_host("z", net::ip_address("239.1.2.3")), std::invalid_argument);
    EXPECT_THROW(sim.add_host("w", net::ip_address("10.0.0.1")), std::invalid_argument);
    EXPECT_THROW(sim.add_host("v", net::ip_address("10.0.0.2")), std::invalid_argument);
    sim_t other;   // an address taken by hand is skipped by the ones in order
    other.add_host("x", net::ip_address("10.0.0.2"));
    EXPECT_EQ(other.add_host("y").address(), net::ip_address("10.0.0.3"));
}

TEST(SimulatedNetwork_Tests, NamesAreLookedUpInTheNetwork) {
    sim_t sim;
    sim.install();
    sim.add_host("Web.Example");
    auto r = net::dns::lookup("web.example.");
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 1u);
    EXPECT_EQ(r->front(), net::ip_address("10.0.0.2"));
    auto local = net::dns::lookup("localhost");
    ASSERT_TRUE(local);
    EXPECT_EQ(local->size(), 2u);
    auto missing = net::dns::lookup("nowhere.example");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), net::errc::host_not_found);
    auto number = net::dns::lookup("192.0.2.1");
    ASSERT_TRUE(number);
    EXPECT_EQ(number->front(), net::ip_address("192.0.2.1"));
}

// --- TCP ------------------------------------------------------------------

TEST(SimulatedNetwork_Tests, AConnectionBetweenTwoHosts) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    EXPECT_EQ(l->local_endpoint(), net::endpoint(net::ip_address::any_v6(), 7));
    auto serving = async::spawn(server.run(echo_once(*l)));
    auto c = net::tcp::connect("server:7");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->local_endpoint(), net::endpoint(net::ip_address("10.0.0.1"), 49152));
    EXPECT_EQ(c->remote_endpoint(), net::endpoint(net::ip_address("10.0.0.2"), 7));
    ASSERT_TRUE(c->write("hello\n"));
    auto line = c->read_line();
    ASSERT_TRUE(line);
    ASSERT_TRUE(*line);
    EXPECT_EQ(**line, "hello");
    EXPECT_EQ(serving.wait(), "hello");
    EXPECT_TRUE(c->set_no_delay(true));      // a socket's options succeed and change nothing
    EXPECT_TRUE(c->set_keep_alive(1s));
    EXPECT_EQ(c->fd(), -1);
}

TEST(SimulatedNetwork_Tests, TheAcceptSeesTheClientsAddress) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto client = sim.add_host("client");
    auto l = server.run(net::tcp::async_listen(":80")).wait();
    ASSERT_TRUE(l);
    auto seen = async::spawn(server.run(peer_of_accept(*l)));
    auto local = client.run(local_of_connect("server:80")).wait();
    EXPECT_EQ(local.address(), net::ip_address("10.0.0.3"));
    EXPECT_EQ(seen.wait(), local);
}

TEST(SimulatedNetwork_Tests, LoopbackIsTheHostItself) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen("127.0.0.1:9")).wait();
    ASSERT_TRUE(l);
    // the main host's loopback has no listener at 9
    auto refused = net::tcp::connect(net::endpoint(net::ip_address::loopback_v4(), 9));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::connection_refused);
    // the server's own loopback has, but its address does not (bound to the loopback alone)
    auto own = server.run(net::tcp::async_connect(net::endpoint(net::ip_address::loopback_v4(), 9))).wait();
    EXPECT_TRUE(own);
    auto by_address = net::tcp::connect("server:9");
    ASSERT_FALSE(by_address);
}

TEST(SimulatedNetwork_Tests, AnAddressOfNoHostIsUnreachable) {
    sim_t sim;
    sim.install();
    auto c = net::tcp::connect(net::endpoint(net::ip_address("192.0.2.9"), 80));
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), std::errc::host_unreachable);
}

TEST(SimulatedNetwork_Tests, APortTakenAndReusePort) {
    sim_t sim;
    sim.install();
    auto a = net::tcp::listen(":8080");
    ASSERT_TRUE(a);
    auto b = net::tcp::listen(":8080");
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().code(), std::errc::address_in_use);
    auto c = net::tcp::listen("10.0.0.9:8081");   // not the host's address
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), std::errc::address_not_available);
    a->close();
    auto again = net::tcp::listen(":8080");   // closed: free again
    EXPECT_TRUE(again);
    // reuse_port: both take connections, in turn
    auto r1 = net::tcp::listen(":9000", net::reuse_port);
    auto r2 = net::tcp::listen(":9000", net::reuse_port);
    ASSERT_TRUE(r1);
    ASSERT_TRUE(r2);
    auto c1 = net::tcp::connect("localhost:9000");
    auto c2 = net::tcp::connect("localhost:9000");
    ASSERT_TRUE(c1);
    ASSERT_TRUE(c2);
    auto s1 = r1->accept();
    auto s2 = r2->accept();
    EXPECT_TRUE(s1);
    EXPECT_TRUE(s2);
}

TEST(SimulatedNetwork_Tests, AListenOnPortZeroTakesTheEphemeralOnes) {
    sim_t sim;
    sim.install();
    auto a = net::tcp::listen(":0");
    auto b = net::tcp::listen(":0");
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_EQ(a->local_endpoint().port(), 49152);
    EXPECT_EQ(b->local_endpoint().port(), 49153);
}

TEST(SimulatedNetwork_Tests, TheLatencyOfAConnectAndOfItsBytes) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 50ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto serving = async::spawn(server.run(echo_once(*l)));
    time_point t0 = clock.now();
    string reply = clock.run(ask("server:7", "ping"));
    EXPECT_EQ(reply, "ping");
    EXPECT_EQ(since(clock, t0), duration(200ms));   // the round trip of the connect, and of the line
}

TEST(SimulatedNetwork_Tests, ALinkOfItsOwnEachWay) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 10ms}, {.latency = 40ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto serving = async::spawn(server.run(echo_once(*l)));
    time_point t0 = clock.now();
    EXPECT_EQ(clock.run(ask("server:7", "x")), "x");
    EXPECT_EQ(since(clock, t0), duration(100ms));   // 10 + 40, then 10 + 40
}

namespace {
    async::task<string> count_all(net::listener l) {
        auto c = co_await l.async_accept();
        auto all = co_await c->async_read_all();
        co_await c->async_write(to_string(all->size()) + "\n");
        co_return string("done");
    }

    async::task<string> upload(size_t n) {
        auto c = co_await net::tcp::async_connect("store:9");
        time_point start = sgcl::clock::now();
        vector<byte> data(n);
        co_await c->async_write(data);
        (void)c->close_write();
        auto line = co_await c->async_read_line();
        co_return **line + " in " + duration(sgcl::clock::now() - start).to_string();
    }
}

TEST(SimulatedNetwork_Tests, TheBandwidthOfAPath) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto store = sim.add_host("store");
    sim.set_link(sim.main_host(), store, {.latency = 10ms, .bandwidth = 1000000}, {.latency = 10ms});
    auto l = store.run(net::tcp::async_listen(":9")).wait();
    ASSERT_TRUE(l);
    auto serving = async::spawn(store.run(count_all(*l)));
    EXPECT_EQ(clock.run(upload(1000000)), "1000000 in 1.02s");   // the docs' example: 1 s of bytes, 10 ms there, 10 back
    EXPECT_EQ(sim.get_statistics().bytes, 1000000u + 8u);
}

namespace {
    async::task<string> read_in_order(net::listener l, size_t n) {
        auto c = co_await l.async_accept();
        auto all = co_await c->async_read_all();
        if (!all || all->size() != n) {
            co_return string("short");
        }
        for (size_t i = 0; i < n; ++i) {
            if (uint8_t((*all)[i]) != uint8_t(i)) {
                co_return string("out of order");
            }
        }
        co_return string("in order");
    }

    async::task<> send_counting(size_t n) {
        auto c = co_await net::tcp::async_connect("server:5");
        vector<byte> one(1);
        for (size_t i = 0; i < n; ++i) {
            one[0] = byte(uint8_t(i));
            co_await c->async_write(one);
        }
        co_await c->async_close();
    }
}

TEST(SimulatedNetwork_Tests, JitterKeepsAStreamInOrder) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 5ms, .jitter = 20ms});
    auto l = server.run(net::tcp::async_listen(":5")).wait();
    ASSERT_TRUE(l);
    auto reading = async::spawn(server.run(read_in_order(*l, 200)));
    clock.run(send_counting(200));
    EXPECT_EQ(clock.run(std::move(reading)), "in order");
}

TEST(SimulatedNetwork_Tests, ARefusalComesAfterTheRoundTrip) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 30ms});
    time_point t0 = clock.now();
    auto c = clock.run(net::tcp::async_connect(net::endpoint(server.address(), 1)));
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), std::errc::connection_refused);
    EXPECT_EQ(since(clock, t0), duration(60ms));
    EXPECT_EQ(sim.get_statistics().refused, 1u);
    EXPECT_EQ(sim.get_statistics().connections, 0u);
}

// --- close, deadlines, flow control -----------------------------------------

TEST(SimulatedNetwork_Tests, CloseAndCloseWrite) {
    sim_t sim;
    sim.install();
    auto l = net::tcp::listen(":7");
    ASSERT_TRUE(l);
    auto c = net::tcp::connect("localhost:7");
    ASSERT_TRUE(c);
    auto s = l->accept();
    ASSERT_TRUE(s);
    // close_write: the peer reads the end, this side still reads
    ASSERT_TRUE(c->write("half"));
    ASSERT_TRUE(c->close_write());
    auto all = s->read_all_text();
    ASSERT_TRUE(all);
    EXPECT_EQ(*all, "half");
    ASSERT_TRUE(s->write("back"));
    vector<byte> room(16);
    auto n = c->read(room);
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 4u);
    auto w = c->write("more");   // after close_write: closed
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), io::errc::closed);
    // close: this side's operations closed; the peer's first write goes out
    // (a socket's does), the reset it brings back makes the next EPIPE
    ASSERT_TRUE(c->close());
    EXPECT_TRUE(c->is_closed());
    auto r = c->read(room);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::closed);
    EXPECT_TRUE(s->write("anyone?"));
    auto broken = s->write("anyone?");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code(), std::errc::broken_pipe);
    auto reset = s->read(room);
    ASSERT_FALSE(reset);
    EXPECT_EQ(reset.error().code(), std::errc::connection_reset);
    EXPECT_TRUE(c->close());   // twice: nothing
}

namespace {
    // The client's side of a connection to a peer that closed: what its
    // writes and reads give, and when, the time moved by the clock's run
    struct AfterTheClose {
        bool first_write = false;
        duration until_epipe;
        std::error_code read_error;
    };

    async::task<AfterTheClose> write_until_broken(net::connection c, time_point t0) {
        AfterTheClose out;
        out.first_write = (bool)co_await c.async_write(string("first"));
        for (;;) {
            auto w = co_await c.async_write(string("again"));
            if (!w) {
                out.until_epipe = duration(sgcl::clock::now() - t0);
                EXPECT_EQ(w.error().code(), std::errc::broken_pipe);
                break;
            }
            co_await async::sleep(5ms);
        }
        vector<byte> room(16);
        auto r = co_await c.async_read(room);
        out.read_error = r ? std::error_code() : r.error().code();
        co_return out;
    }

    async::task<expected<net::connection, io::error>> accept_one(net::listener l) {
        co_return co_await l.async_accept();
    }
}

// A peer that closed: the first write after it goes out and comes to
// nothing; the reset it brings back arrives a round trip later (30 ms out,
// 30 ms back), and only then are writes EPIPE and reads ECONNRESET (both
// were EPIPE at once, with no latency and across a cut)
TEST(SimulatedNetwork_Tests, AWriteToAPeerThatClosedBringsBackAReset) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 30ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();   // offered as the connect went through
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->close());
    clock.advance(30ms);   // the end arrives at the client
    time_point t0 = clock.now();
    auto seen = clock.run(write_until_broken(*c, t0));
    EXPECT_TRUE(seen.first_write);
    EXPECT_GE(seen.until_epipe, duration(60ms));
    EXPECT_LT(seen.until_epipe, duration(70ms));
    EXPECT_EQ(seen.read_error, std::errc::connection_reset);
}

// A close with bytes unread is a reset in place of the end: the peer's
// read, once it arrives, is ECONNRESET (it read the end, as after a close
// with nothing unread)
TEST(SimulatedNetwork_Tests, ACloseWithBytesUnreadIsAReset) {
    sim_t sim;
    sim.install();
    auto l = net::tcp::listen(":7");
    ASSERT_TRUE(l);
    auto c = net::tcp::connect("localhost:7");
    ASSERT_TRUE(c);
    auto s = l->accept();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->write("never read"));
    ASSERT_TRUE(c->close());
    vector<byte> room(16);
    auto r = s->read(room);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::connection_reset);
    // nothing unread: the end
    auto c2 = net::tcp::connect("localhost:7");
    auto s2 = l->accept();
    ASSERT_TRUE(c2);
    ASSERT_TRUE(s2);
    ASSERT_TRUE(c2->close());
    auto end = s2->read(room);
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
}

// The client ports go round the ephemeral range: one still in use by a
// live connection is passed over (after 16 384 connects two live
// connections shared it, and their draws)
TEST(SimulatedNetwork_Tests, AClientPortOfALiveConnectionIsNotReused) {
    sim_t sim;
    sim.install();
    auto l = net::tcp::listen(":7");
    ASSERT_TRUE(l);
    auto kept = net::tcp::connect("localhost:7");
    ASSERT_TRUE(kept);
    auto kept_s = l->accept();
    ASSERT_TRUE(kept_s);
    const uint16_t port = kept->local_endpoint().port();
    for (int i = 0; i < 65536 - 49152; ++i) {
        auto c = net::tcp::connect("localhost:7");
        ASSERT_TRUE(c) << i;
        auto s = l->accept();
        ASSERT_TRUE(s) << i;
        ASSERT_NE(c->local_endpoint().port(), port) << i;
        (void)c->close();
        (void)s->close();
    }
    EXPECT_TRUE(kept->write("still mine"));
}

namespace {
    // A connect that waits for a full backlog: one accept frees it half a
    // second in, and the SYN sent again a second after the first gets
    // through; the time it took and the client's port
    struct AfterAnAccept {
        duration took;
        uint16_t port = 0;
    };

    async::task<AfterAnAccept> connect_after_an_accept(net::listener l, string address, time_point t0) {
        auto c = async::spawn(net::tcp::async_connect(address));
        co_await async::sleep(500ms);
        auto one = co_await l.async_accept();
        EXPECT_TRUE(one);
        auto got = co_await c;
        EXPECT_TRUE(got);
        AfterAnAccept out;
        out.took = duration(sgcl::clock::now() - t0);
        out.port = got ? got->local_endpoint().port() : 0;
        co_return out;
    }
}

// A full backlog (128) drops the SYN: the connect sends it again 1, 2, 4...
// seconds after the first, from the same port, through when an accept made
// room, ETIMEDOUT at connect_timeout when none did; never refused (it was
// ECONNREFUSED at once). One address: a name of two ("localhost") would race
// two connects, the second 250 ms behind
TEST(SimulatedNetwork_Tests, AFullBacklogDropsTheSyn) {
    async::manual_clock clock;
    clock.install();
    sim_t::options o;
    o.connect_timeout = 10s;
    sim_t sim(o);
    sim.install();
    auto l = net::tcp::listen(":7");
    ASSERT_TRUE(l);
    vector<net::connection> waiting;
    for (int i = 0; i < 128; ++i) {
        auto c = net::tcp::connect("127.0.0.1:7");
        ASSERT_TRUE(c) << i;
        waiting.push_back(*c);
    }
    time_point t0 = clock.now();
    auto through = clock.run(connect_after_an_accept(*l, "127.0.0.1:7", t0));
    EXPECT_EQ(through.took, duration(1s));
    EXPECT_EQ(through.port, waiting.back().local_endpoint().port() + 1);   // the first SYN's port kept (a port a SYN, before)
    time_point t1 = clock.now();
    auto late = clock.run(net::tcp::async_connect("127.0.0.1:7"));
    ASSERT_FALSE(late);
    EXPECT_EQ(late.error().code(), std::errc::timed_out);
    EXPECT_EQ(duration(clock.now() - t1), duration(10s));
    EXPECT_EQ(sim.get_statistics().refused, 0u);
}

// The SYN sent again is timed from the first one's sending, not from its
// drop at the server: over a path of 100 ms, 1 s after the first, through at
// 1.1 s, the answer back at 1.2 s (1.3 s before: the pause began at the drop)
TEST(SimulatedNetwork_Tests, ASynSentAgainIsTimedFromTheFirst) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 100ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    vector<net::connection> waiting;
    for (int i = 0; i < 128; ++i) {
        auto c = clock.run(net::tcp::async_connect("server:7"));
        ASSERT_TRUE(c) << i;
        waiting.push_back(*c);
    }
    time_point t0 = clock.now();
    auto through = clock.run(connect_after_an_accept(*l, server.address().to_string() + ":7", t0));
    EXPECT_EQ(through.took, duration(1200ms));
}

namespace {
    // A write to a peer that closed, then a read: the read's result (-1 for
    // an error) and when it came
    struct WriteThenRead {
        bool wrote = false;
        int64_t got = -1;
        std::error_code error;
        duration after;
    };

    async::task<WriteThenRead> write_then_read(net::connection c, time_point t0) {
        WriteThenRead out;
        out.wrote = (bool)co_await c.async_write(string("late"));
        vector<byte> room(16);
        auto r = co_await c.async_read(room);
        out.after = duration(sgcl::clock::now() - t0);
        if (r) {
            out.got = int64_t(*r);
        } else {
            out.error = r.error().code();
        }
        co_return out;
    }

    async::task<expected<size_t, io::error>> read_once(net::connection c) {
        vector<byte> room(16);
        co_return co_await c.async_read(room);
    }
}

// The peer closed and its end is on the way when this side writes: the
// reset that write brings back comes a round trip later, and the read sees
// the end when it arrives, 30 ms in (it waited for the reset, 60 ms, and
// gave ECONNRESET)
TEST(SimulatedNetwork_Tests, AnEndThatComesBeforeTheResetIsRead) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 30ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->close());   // the end arrives 30 ms from now
    time_point t0 = clock.now();
    auto seen = clock.run(write_then_read(*c, t0));
    EXPECT_TRUE(seen.wrote);
    EXPECT_EQ(seen.got, 0) << seen.error.message();
    EXPECT_EQ(seen.after, duration(30ms));
}

// Bytes still on their way when this side closes are no bytes unread: the
// peer reads the end (it read ECONNRESET: the close counted them as unread)
TEST(SimulatedNetwork_Tests, BytesOnTheirWayAtACloseLetTheEndThrough) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 30ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->write("on its way"));   // arrives 30 ms from now
    ASSERT_TRUE(c->close());               // before it arrived
    auto r = clock.run(read_once(*s));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(*r, 0u);
}

// A write toward a peer that closed, across a one-way cut of that write's
// direction: the reset waits until both ways are open (a heal of other
// hosts released it, one latency later), then comes a round trip later
TEST(SimulatedNetwork_Tests, AResetHeldByACutWaitsForBothWays) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto a = sim.add_host("a");
    auto b = sim.add_host("b");
    sim.set_link(sim.main_host(), server, {.latency = 10ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->close());
    clock.advance(10ms);                                // the end arrived
    sim.partition_one_way(sim.main_host(), server);    // this side's bytes cannot reach the peer
    ASSERT_TRUE(c->write("lost"));
    sim.partition(a, b);
    sim.heal(a, b);                                     // a heal elsewhere
    clock.advance(100ms);
    EXPECT_TRUE(c->write("still taken"));               // no reset: the bytes never reached the peer
    sim.heal(sim.main_host(), server);
    clock.advance(15ms);
    EXPECT_TRUE(c->write("one more"));                  // the round trip (20 ms) not over
    clock.advance(10ms);
    auto broken = c->write("now");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code(), std::errc::broken_pipe);
}

// A close with bytes on their way and more held behind a cut: the ones on
// their way bring the reset, a latency after they arrive (it waited for a
// heal that never came: the held bytes held it back)
TEST(SimulatedNetwork_Tests, BytesOnTheirWayBringTheResetPastHeldOnes) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 30ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->write("on its way"));                   // arrives 30 ms from now
    sim.partition_one_way(server, sim.main_host());        // the server's next bytes held
    ASSERT_TRUE(s->write("held"));
    ASSERT_TRUE(c->close());
    clock.advance(55ms);
    EXPECT_TRUE(s->write("taken"));                        // the reset (30 + 30 ms) not back yet
    clock.advance(10ms);
    auto broken = s->write("now");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code(), std::errc::broken_pipe);
}

// A close with every byte on its way held by a cut: after the heal they
// cross at their path's bandwidth (100 bytes at 1000 B/s), then the reset
// comes back (it came a round trip after the heal, as if they took no time)
TEST(SimulatedNetwork_Tests, AHeldResetWaitsForTheHeldBytesToCross) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 10ms}, {.latency = 10ms, .bandwidth = 1000});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto accepted = async::spawn(server.run(accept_one(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    auto s = accepted.wait();
    ASSERT_TRUE(s);
    sim.partition_one_way(server, sim.main_host());
    ASSERT_TRUE(s->write(string(std::string(100, 'x'))));  // held
    ASSERT_TRUE(c->close());
    clock.advance(50ms);
    sim.heal(server, sim.main_host());
    clock.advance(100ms);
    EXPECT_TRUE(s->write("taken"));                        // 100 ms of bytes, 10 there, 10 back: 120 ms
    clock.advance(25ms);
    auto broken = s->write("now");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code(), std::errc::broken_pipe);
}

// A host's accepted connections leave its own client ports alone: a server
// that took a connection from port 49152 of another host dials from its own
// 49152 (it passed it over, as if its own dial held it)
TEST(SimulatedNetwork_Tests, AcceptedConnectionsHoldNoClientPort) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    auto back = net::tcp::listen(":8");
    ASSERT_TRUE(back);
    auto c = net::tcp::connect("server:7");
    ASSERT_TRUE(c);
    auto s = l->accept();
    ASSERT_TRUE(s);
    const uint16_t first = c->local_endpoint().port();
    auto out = server.run(net::tcp::async_connect(sim.main_host().address().to_string() + ":8")).wait();
    ASSERT_TRUE(out) << out.error().message();
    EXPECT_EQ(out->local_endpoint().port(), first);   // both hosts' first ephemeral port
}

// Under the simulation a number the C library reads but ip_address refuses
// ("127.1") is refused as it is without one (the simulation's resolver
// answered it: host not found)
TEST(SimulatedNetwork_Tests, NumbersTheParserRefusesAreRefusedHereToo) {
    sim_t sim;
    sim.install();
    auto r = net::dns::lookup("127.1");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::invalid_address);
    auto c = net::tcp::connect("127.1:7");
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), net::errc::invalid_address);
}

// A connected UDP socket that sends to a port no socket holds hears of it
// (ICMP's port unreachable): its next receive is ECONNREFUSED, once; an
// unconnected one hears nothing (both heard nothing)
TEST(SimulatedNetwork_Tests, AConnectedSocketHearsOfAPortNoSocketHolds) {
    sim_t sim;
    sim.install();
    auto a = net::udp::connect("localhost:7999");
    ASSERT_TRUE(a);
    ASSERT_TRUE(a->send(text_bytes("anyone?")));
    vector<byte> room(16);
    a->set_read_deadline(sgcl::clock::now() + 1s);
    auto r = a->receive(room);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::connection_refused);
    a->set_read_deadline(sgcl::clock::now() + 20ms);
    auto again = a->receive(room);
    ASSERT_FALSE(again);
    EXPECT_TRUE(again.error().is_timeout());
    // a datagram of the connected socket to another address: not its peer's refusal
    ASSERT_TRUE(a->send_to(text_bytes("elsewhere"), net::endpoint(net::ip_address::loopback_v4(), 7998)));
    a->set_read_deadline(sgcl::clock::now() + 20ms);
    auto other = a->receive(room);
    ASSERT_FALSE(other);
    EXPECT_TRUE(other.error().is_timeout());
    auto b = net::udp::bind(":0");
    ASSERT_TRUE(b);
    ASSERT_TRUE(b->send_to(text_bytes("anyone?"), net::endpoint(net::ip_address::loopback_v4(), 7999)));
    b->set_read_deadline(sgcl::clock::now() + 20ms);
    auto quiet = b->receive_from(room);
    ASSERT_FALSE(quiet);
    EXPECT_TRUE(quiet.error().is_timeout());
}

namespace {
    async::task<expected<size_t, io::error>> read_some(net::connection c) {
        vector<byte> room(16);
        co_return co_await c.async_read(room);
    }
}

TEST(SimulatedNetwork_Tests, ACloseFromAnotherTaskEndsARead) {
    sim_t sim;
    sim.install();
    auto l = net::tcp::listen(":7");
    auto c = net::tcp::connect("localhost:7");
    auto s = l->accept();
    ASSERT_TRUE(c);
    auto reading = async::spawn(read_some(*c));
    std::this_thread::sleep_for(5ms);
    ASSERT_TRUE(c->close());
    auto r = reading.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::closed);
}

TEST(SimulatedNetwork_Tests, ReadAndWriteDeadlines) {
    async::manual_clock clock;
    clock.install();
    sim_t::options o;
    o.buffer = 1024;
    sim_t sim(o);
    sim.install();
    auto l = net::tcp::listen(":7");
    auto c = clock.run(net::tcp::async_connect(net::endpoint(net::ip_address::loopback_v4(), 7)));
    auto s = l->accept();
    ASSERT_TRUE(c);
    ASSERT_TRUE(s);
    // a read with nothing to come past its deadline
    c->set_read_deadline(clock.now() + 2s);
    EXPECT_EQ(c->read_deadline(), clock.now() + 2s);
    time_point t0 = clock.now();
    auto r = clock.run(read_some(*c));
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    EXPECT_EQ(since(clock, t0), duration(2s));
    // a write that fills the buffer waits; past its deadline it fails, the bytes taken stay
    c->set_write_deadline(clock.now() + 1s);
    vector<byte> big(4096);
    auto w = clock.run(c->async_write(big));
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_timeout());
    c->set_deadline(time_point());
    EXPECT_EQ(c->write_deadline(), time_point());
}

// Reads that end at their deadlines one after another, then the bytes:
// each wait's timer wakes its read, and the read after them takes what
// came; the times exact on the manual clock
TEST(SimulatedNetwork_Tests, ReadsPastTheirDeadlinesThenTheBytes) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto l = net::tcp::listen(":7");
    auto c = clock.run(net::tcp::async_connect(net::endpoint(net::ip_address::loopback_v4(), 7)));
    auto s = l->accept();
    ASSERT_TRUE(c);
    ASSERT_TRUE(s);
    time_point t0 = clock.now();
    for (int i = 0; i < 1000; ++i) {
        c->set_read_deadline(clock.now() + 1ms);
        auto r = clock.run(read_some(*c));
        ASSERT_FALSE(r);
        ASSERT_TRUE(r.error().is_timeout());
    }
    EXPECT_EQ(since(clock, t0), duration(1s));
    c->set_read_deadline(time_point());
    ASSERT_TRUE(s->write(text_bytes("hello")));
    auto r = clock.run(read_some(*c));
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 5u);
}

// The waits on one signal that were given up (their point passed, or a look
// that never waited) are dropped once the list has doubled since the last
// look: a signal nobody wakes holds at most twice its live waits and 8, not
// one waiter per wait; the live ones stay, and a wake wakes them all
TEST(SimulatedNetwork_Tests, WaitsGivenUpAreDropped) {
    using net::detail::SimWaiter;
    using net::detail::SimWaiters;
    SimWaiters signal;
    vector<tracked_ptr<SimWaiter>> live;
    for (int i = 0; i < 3; ++i) {
        live.push_back(signal.wait_on(false));
    }
    uint32_t most = 0;
    for (int i = 0; i < 10000; ++i) {
        tracked_ptr<SimWaiter> w = signal.wait_on(false);
        net::detail::sim_wake(*w);   // given up: its point passed
        most = std::max(most, signal.count);
    }
    EXPECT_LE(most, 2u * 3 + 8);
    for (auto& w : live) {
        EXPECT_EQ(w->state.load(), net::detail::SimArmed);
    }
    tracked_ptr<SimWaiter> list = signal.take();
    size_t kept = 0;
    for (tracked_ptr<SimWaiter> w = list; w; w = w->next) {
        ++kept;
        net::detail::sim_wake(*w);
    }
    EXPECT_LE(kept, 2u * 3 + 8);
    for (auto& w : live) {
        EXPECT_EQ(w->state.load(), net::detail::SimWoken);
    }
    EXPECT_EQ(signal.count, 0u);
}

namespace {
    async::task<size_t> slow_reader(net::connection s, size_t total) {
        vector<byte> room(100);
        size_t got = 0;
        while (got < total) {
            co_await async::sleep(10ms);
            auto n = co_await s.async_read(room);
            if (!n || *n == 0) {
                break;
            }
            got += *n;
        }
        co_return got;
    }
}

TEST(SimulatedNetwork_Tests, AWriteWaitsForTheReaderPastTheBuffer) {
    async::manual_clock clock;
    clock.install();
    sim_t::options o;
    o.buffer = 300;
    sim_t sim(o);
    sim.install();
    auto l = net::tcp::listen(":7");
    auto c = net::tcp::connect(net::endpoint(net::ip_address::loopback_v4(), 7));
    auto s = l->accept();
    ASSERT_TRUE(c);
    ASSERT_TRUE(s);
    auto reading = async::spawn(slow_reader(*s, 1000));
    time_point t0 = clock.now();
    vector<byte> data(1000);
    auto w = clock.run(c->async_write(data));
    ASSERT_TRUE(w);
    EXPECT_EQ(*w, 1000u);
    EXPECT_GE(since(clock, t0), duration(70ms));   // 300 at once, the rest as the reader takes 100 every 10 ms
    EXPECT_EQ(clock.run(std::move(reading)), 1000u);
}

// --- partitions -------------------------------------------------------------

namespace {
    async::task<string> first_line(net::listener l) {
        auto c = co_await l.async_accept();
        auto line = co_await c->async_read_line();
        co_return line && *line ? **line : string("none");
    }
}

TEST(SimulatedNetwork_Tests, BytesAcrossACutWaitForTheHeal) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 10ms});
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    auto reading = async::spawn(server.run(first_line(*l)));
    auto c = clock.run(net::tcp::async_connect("server:7"));
    ASSERT_TRUE(c);
    sim.partition(sim.main_host(), server);
    ASSERT_TRUE(c->write("held\n"));   // the write is taken: it waits in the stream
    time_point t0 = clock.now();
    clock.advance(5s);
    EXPECT_FALSE(reading.done());
    sim.heal(sim.main_host(), server);
    EXPECT_EQ(clock.run(std::move(reading)), "held");
    EXPECT_EQ(since(clock, t0), duration(5s + 10ms));
}

TEST(SimulatedNetwork_Tests, AConnectAcrossACut) {
    async::manual_clock clock;
    clock.install();
    sim_t::options o;
    o.connect_timeout = 20s;
    sim_t sim(o);
    sim.install();
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    ASSERT_TRUE(l);
    sim.isolate(server);
    time_point t0 = clock.now();
    auto c = clock.run(net::tcp::async_connect(net::endpoint(server.address(), 7)));
    ASSERT_FALSE(c);
    EXPECT_TRUE(c.error().is_timeout());
    EXPECT_EQ(since(clock, t0), duration(20s));
    // a connect that waits goes on at the heal
    auto connecting = async::spawn(net::tcp::async_connect(net::endpoint(server.address(), 7)));
    clock.advance(3s);
    EXPECT_FALSE(connecting.done());
    sim.heal(server);
    auto later = clock.run(std::move(connecting));
    EXPECT_TRUE(later);
}

TEST(SimulatedNetwork_Tests, AConnectAcrossACutStopped) {
    async::manual_clock clock;
    clock.install();
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.partition(sim.main_host(), server);
    async::stop_source stop;
    auto connecting = async::spawn(net::tcp::async_connect("server:7", stop.token()));
    clock.advance(1s);
    stop.request_stop();
    auto c = clock.run(std::move(connecting));
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), std::errc::operation_canceled);
}

TEST(SimulatedNetwork_Tests, PartitionsOneWayAndTheirHeals) {
    sim_t sim;
    sim.install();
    auto a = sim.add_host("a");
    auto b = sim.add_host("b");
    auto at_b = b.run(net::udp::async_bind(":9")).wait();
    auto at_main = net::udp::bind(":9");
    ASSERT_TRUE(at_b);
    ASSERT_TRUE(at_main);
    auto from_a = a.run(net::udp::async_connect("b:9")).wait();
    ASSERT_TRUE(from_a);
    sim.partition_one_way(a, b);
    ASSERT_TRUE(from_a->send(text_bytes("lost")));
    EXPECT_TRUE(drain(*at_b).empty());
    // the other way still goes
    ASSERT_TRUE(at_b->send_to(text_bytes("back"), from_a->local_endpoint()));
    vector<byte> room(16);
    auto got = from_a->receive(room);
    ASSERT_TRUE(got);
    EXPECT_EQ(*got, 4u);
    // heal(a, b) undoes it; an isolation stays until heal(h)
    sim.heal(a, b);
    ASSERT_TRUE(from_a->send(text_bytes("through")));
    EXPECT_EQ(drain(*at_b).size(), 1u);
    sim.isolate(b);
    ASSERT_TRUE(from_a->send(text_bytes("cut")));
    EXPECT_TRUE(drain(*at_b).empty());
    sim.heal(a, b);
    ASSERT_TRUE(from_a->send(text_bytes("still cut")));
    EXPECT_TRUE(drain(*at_b).empty());
    sim.heal(b);
    ASSERT_TRUE(from_a->send(text_bytes("healed")));
    EXPECT_EQ(drain(*at_b).size(), 1u);
    sim.partition(a, b);
    sim.heal();
    ASSERT_TRUE(from_a->send(text_bytes("all healed")));
    EXPECT_EQ(drain(*at_b).size(), 1u);
    auto st = sim.get_statistics();
    EXPECT_EQ(st.lost, 3u);
}

// --- datagrams --------------------------------------------------------------

namespace {
    // A network with a link of `l` from the main host to "server", a socket
    // bound there at 9 and one of the main host connected to it (the first
    // UDP port of the main host, 49152: the sender of the draws)
    struct DatagramBench {
        sim_t sim;
        net::simulated_network::host server;
        net::udp::socket there;
        net::udp::socket here;

        DatagramBench(const sim_t::options& o, const sim_t::link& l)
        : sim(o) {
            sim.install();
            server = sim.add_host("server");
            sim.set_link(sim.main_host(), server, l);
            there = *server.run(net::udp::async_bind(":9")).wait();
            here = *net::udp::connect("server:9");
        }
    };
}

TEST(SimulatedNetwork_Tests, LossIsTheSameForTheSameSeed) {
    sim_t::options o;
    o.seed = 1;
    DatagramBench d(o, {.loss = 0.25});
    for (int i : range(1000)) {
        ASSERT_TRUE(d.here.send(text_bytes("tick")));
    }
    auto got = drain(d.there);
    auto st = d.sim.get_statistics();
    EXPECT_EQ(st.datagrams, 1000u);
    EXPECT_EQ(st.lost, 254u);   // the Python model of the draws
    EXPECT_EQ(got.size(), 746u);
}

TEST(SimulatedNetwork_Tests, AnotherSeedLosesOthers) {
    uint64_t lost[3];
    uint64_t seeds[3] = {1, 2, 1};
    for (int k : range(3)) {
        sim_t::options o;
        o.seed = seeds[k];
        DatagramBench d(o, {.loss = 0.5});
        for (int i : range(100)) {
            ASSERT_TRUE(d.here.send(text_bytes("datagram")));
        }
        lost[k] = d.sim.get_statistics().lost;
    }
    EXPECT_EQ(lost[0], 52u);
    EXPECT_EQ(lost[1], 48u);
    EXPECT_EQ(lost[2], lost[0]);
}

TEST(SimulatedNetwork_Tests, ReorderingHoldsSomeBack) {
    sim_t::options o;
    DatagramBench d(o, {.reorder = 0.5, .reorder_delay = 5ms});
    for (int i : range(6)) {
        ASSERT_TRUE(d.here.send(text_bytes(to_string(i))));
    }
    // the held ones come 5 ms of the real clock later: taken as they come
    // until all six are in (a pause of 20 ms stood for it; 30 s a net), in
    // their order of arrival
    vector<string> got;
    for (int i = 0; i < 30000 && got.size() < 6; ++i) {
        for (auto& g : drain(d.there)) {
            got.push_back(g);
        }
    }
    ASSERT_EQ(got.size(), 6u);
    string order;
    for (auto& g : got) {
        order = order + g;
    }
    EXPECT_EQ(order, "013524");
    EXPECT_EQ(d.sim.get_statistics().reordered, 2u);
}

TEST(SimulatedNetwork_Tests, DuplicatesComeTwice) {
    sim_t::options o;
    DatagramBench d(o, {.duplicate = 1.0});
    for (int i : range(10)) {
        ASSERT_TRUE(d.here.send(text_bytes("dup")));
    }
    EXPECT_EQ(drain(d.there).size(), 20u);
    EXPECT_EQ(d.sim.get_statistics().duplicated, 10u);
}

TEST(SimulatedNetwork_Tests, TheLatencyOfADatagram) {
    async::manual_clock clock;
    clock.install();
    sim_t::options o;
    DatagramBench d(o, {.latency = 25ms});
    auto receiving = async::spawn(receive_one(d.there));
    ASSERT_TRUE(d.here.send(text_bytes("late")));
    clock.advance(24ms);
    EXPECT_FALSE(receiving.done());
    clock.advance(1ms);
    EXPECT_TRUE(receiving.done());
    auto got = receiving.wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(got->size, 4u);
}

TEST(SimulatedNetwork_Tests, DatagramBoundaries) {
    sim_t::options o;
    o.buffer = 100;
    DatagramBench d(o, {});
    vector<byte> big(65508);
    auto too_big = d.here.send(big);
    ASSERT_FALSE(too_big);
    EXPECT_EQ(too_big.error().code(), std::errc::message_size);
    // a datagram cut to the buffer, and an empty one
    ASSERT_TRUE(d.here.send(text_bytes("abcdef")));
    vector<byte> small(3);
    auto r = d.there.receive_from(small);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size, 3u);
    EXPECT_TRUE(r->truncated);
    EXPECT_EQ(r->from, d.here.local_endpoint());
    // the receiver's queue past its buffer: lost
    vector<byte> sixty(60);
    ASSERT_TRUE(d.here.send(sixty));
    ASSERT_TRUE(d.here.send(sixty));
    EXPECT_EQ(drain(d.there).size(), 1u);
    // a socket not connected sends nowhere without an address
    auto unbound = net::udp::bind(":0");
    ASSERT_TRUE(unbound);
    auto nowhere = unbound->send(text_bytes("x"));
    ASSERT_FALSE(nowhere);
    EXPECT_EQ(nowhere.error().code(), std::errc::destination_address_required);
    // to a port no socket holds: sent, lost
    ASSERT_TRUE(unbound->send_to(text_bytes("y"), net::endpoint(d.server.address(), 10)));
    // a closed socket
    ASSERT_TRUE(unbound->close());
    EXPECT_TRUE(unbound->is_closed());
    ASSERT_FALSE(unbound->send_to(text_bytes("z"), net::endpoint(d.server.address(), 9)));
}

TEST(SimulatedNetwork_Tests, AConnectedSocketTakesItsPeersAlone) {
    sim_t sim;
    sim.install();
    auto b = net::udp::bind(":7000");
    auto c = net::udp::bind(":7001");
    ASSERT_TRUE(b);
    ASSERT_TRUE(c);
    auto a = net::udp::connect("localhost:7000");
    ASSERT_TRUE(a);
    ASSERT_TRUE(b->send_to(text_bytes("from b"), a->local_endpoint()));
    ASSERT_TRUE(c->send_to(text_bytes("from c"), a->local_endpoint()));
    vector<byte> room(16);
    a->set_read_deadline(sgcl::clock::now() + 20ms);
    auto first = a->receive(room);
    ASSERT_TRUE(first);
    EXPECT_EQ(string(room.as_slice().first(*first)), "from b");
    auto second = a->receive(room);
    ASSERT_FALSE(second);   // c's was not taken
    EXPECT_TRUE(second.error().is_timeout());
}

namespace {
    async::task<expected<net::udp::socket, io::error>> join(string group) {
        co_return net::udp::listen_multicast(group);
    }
}

TEST(SimulatedNetwork_Tests, MulticastToTheHostsThatJoined) {
    sim_t sim;
    sim.install();
    auto a = sim.add_host("a");
    auto b = sim.add_host("b");
    auto c = sim.add_host("c");
    auto in_a = a.run(join("239.1.2.3:5000")).wait();
    auto in_b = b.run(join("239.1.2.3:5000")).wait();
    auto in_c = c.run(net::udp::async_bind(":5000")).wait();   // bound, not joined
    auto in_main = net::udp::listen_multicast("239.1.2.3:5000");
    ASSERT_TRUE(in_a);
    ASSERT_TRUE(in_b);
    ASSERT_TRUE(in_c);
    ASSERT_TRUE(in_main);
    auto sender = net::udp::bind(":0");
    ASSERT_TRUE(sender);
    ASSERT_TRUE(sender->send_to(text_bytes("all"), net::endpoint(net::ip_address("239.1.2.3"), 5000)));
    EXPECT_EQ(drain(*in_a).size(), 1u);
    EXPECT_EQ(drain(*in_b).size(), 1u);
    EXPECT_TRUE(drain(*in_c).empty());
    EXPECT_EQ(drain(*in_main).size(), 1u);   // the sender's own host: multicast loopback is on
    ASSERT_TRUE(sender->set_multicast_loopback(false));
    auto loop = sender->multicast_loopback();
    ASSERT_TRUE(loop);
    EXPECT_FALSE(*loop);
    ASSERT_TRUE(in_b->leave_group(net::ip_address("239.1.2.3")));
    ASSERT_TRUE(sender->send_to(text_bytes("again"), net::endpoint(net::ip_address("239.1.2.3"), 5000)));
    EXPECT_EQ(drain(*in_a).size(), 1u);
    EXPECT_TRUE(drain(*in_b).empty());
    EXPECT_TRUE(drain(*in_main).empty());
    auto bad = in_a->join_group(net::ip_address("10.0.0.1"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), net::errc::invalid_address);
}

// --- the host a task runs on ----------------------------------------------

namespace {
    async::task<net::endpoint> listen_here() {
        auto l = net::tcp::listen(":0");
        co_return l ? l->local_endpoint() : net::endpoint();
    }

    async::task<string> child_dials(string address) {
        auto inner = async::spawn(local_of_connect(address));   // a task started here is on this host
        auto e = co_await inner;
        co_return e.address().to_string();
    }
}

TEST(SimulatedNetwork_Tests, TheTasksOfAHostAreOnIt) {
    sim_t sim;
    sim.install();
    auto server = sim.add_host("server");
    auto worker = sim.add_host("worker");
    auto l = server.run(net::tcp::async_listen(":80")).wait();
    ASSERT_TRUE(l);
    auto accepting = async::spawn(server.run(peer_of_accept(*l)));
    EXPECT_EQ(worker.run(child_dials("server:80")).wait(), "10.0.0.3");
    EXPECT_EQ(accepting.wait().address(), net::ip_address("10.0.0.3"));
    // ports are per host: each host's first ephemeral port is the same
    auto fresh = sim.add_host("fresh");
    EXPECT_EQ(server.run(listen_here()).wait().port(), 49152);
    EXPECT_EQ(fresh.run(listen_here()).wait().port(), 49152);
    EXPECT_EQ(worker.run(listen_here()).wait().port(), 49153);   // its connect took 49152
    // a host of another network runs on the installed one's main host
    sim_t other;
    auto stranger = other.add_host("stranger");
    auto l2 = net::tcp::listen(":81");
    ASSERT_TRUE(l2);
    auto accepting2 = async::spawn(peer_of_accept(*l2));
    (void)stranger.run(local_of_connect("localhost:81")).wait();
    EXPECT_TRUE(accepting2.wait().address().is_loopback());
}

TEST(SimulatedNetwork_Tests, TheSameSeedTheSameTimes) {
    // jitter on a stream: the arrival of the last byte of a run is the same twice
    duration took[2];
    for (int k : range(2)) {
        async::manual_clock clock;
        clock.install();
        sim_t::options o;
        o.seed = 7;
        sim_t sim(o);
        sim.install();
        auto server = sim.add_host("server");
        sim.set_link(sim.main_host(), server, {.latency = 3ms, .jitter = 11ms, .bandwidth = 50000});
        auto l = server.run(net::tcp::async_listen(":5")).wait();
        auto reading = async::spawn(server.run(read_in_order(*l, 100)));
        time_point t0 = clock.now();
        clock.run(send_counting(100));
        EXPECT_EQ(clock.run(std::move(reading)), "in order");
        took[k] = since(clock, t0);
    }
    EXPECT_EQ(took[0], took[1]);
    EXPECT_GT(took[0], duration(3ms));
}

// --- what goes over it ------------------------------------------------------

TEST(SimulatedNetwork_Tests, HttpOverTheNetwork) {
    sim_t sim;
    sim.install();
    auto api = sim.add_host("api");
    auto worker = sim.add_host("worker");
    net::http::server srv;
    srv.h2c = true;
    srv.route("GET /who", [](net::http::request req, net::http::response_writer w) {
        w.write(req.remote_endpoint().address().to_string() + " " + req.proto());
    });
    auto l = api.run(net::tcp::async_listen(":80")).wait();
    ASSERT_TRUE(l);
    auto serving = async::spawn(api.run(srv.async_serve(*l)));
    net::http::client web;
    auto r = web.get("http://api/who");
    ASSERT_TRUE(r);
    EXPECT_EQ(*r->text(), "10.0.0.1 HTTP/1.1");
    net::http::client h2;
    h2.h2c = true;
    auto from_worker = worker.run(h2.async_get("http://api/who")).wait();
    ASSERT_TRUE(from_worker);
    EXPECT_EQ(*from_worker->text(), "10.0.0.3 HTTP/2.0");
    srv.close();
}

TEST(SimulatedNetwork_Tests, AnUninstalledNetworkKeepsItsConnections) {
    sim_t sim;
    sim.install();
    auto l = net::tcp::listen(":7");
    auto c = net::tcp::connect("localhost:7");
    auto s = l->accept();
    ASSERT_TRUE(c);
    ASSERT_TRUE(s);
    sim.uninstall();
    ASSERT_TRUE(c->write("still\n"));
    auto line = s->read_line();
    ASSERT_TRUE(line);
    EXPECT_EQ(**line, "still");
}

// A stream over a path whose conditions were lifted: its segments arrive at
// the points the conditions gave while one of them is still to come; once
// all are past, the next segments are there at once (time_point(), which a
// read takes with no clock read: the page's "a path without conditions
// reads none"), and so are the ones after them (white box: SimNet's
// push_segment on a pipe of its own)
TEST(SimulatedNetwork_Tests, SegmentsAfterLiftedConditionsArriveAtOnce) {
    using namespace net::detail;
    async::manual_clock clock;
    clock.install();
    tracked_ptr<SimNet> sim = make_tracked<SimNet>();
    tracked_ptr<SimHost> a = make_tracked<SimHost>();
    tracked_ptr<SimHost> b = make_tracked<SimHost>();
    b->index = 1;
    sim->hosts.push_back(a);
    sim->hosts.push_back(b);
    tracked_ptr<SimPipe> pipe = make_tracked<SimPipe>();
    pipe->from = a;
    pipe->to = b;
    pipe->path = sim->path_ptr(*a, *b);
    auto bytes = [] {
        vector<byte> v;
        v.resize(10);
        return v;
    };
    sim->push_segment(*pipe, bytes());   // no conditions from the start: there at once
    EXPECT_EQ(pipe->segments.back().arrival, time_point());
    pipe->path->conditions.latency = 1ms;
    pipe->path->conditions.bandwidth = 1000;   // 10 bytes: 10 ms on the path
    const time_point sent = clock.now();
    sim->push_segment(*pipe, bytes());
    const time_point conditioned = pipe->segments.back().arrival;
    EXPECT_EQ(conditioned, sent + 11ms);
    pipe->path->conditions = net::simulated_network::link();   // lifted
    sim->push_segment(*pipe, bytes());   // the conditioned one still to come: after it
    EXPECT_EQ(pipe->segments.back().arrival, conditioned);
    clock.advance(5ms);
    sim->push_segment(*pipe, bytes());   // the path still busy, the arrival to come
    EXPECT_EQ(pipe->segments.back().arrival, conditioned);
    clock.advance(6ms);                  // all of it past
    sim->push_segment(*pipe, bytes());
    EXPECT_EQ(pipe->segments.back().arrival, time_point());
    EXPECT_EQ(pipe->last, time_point());
    EXPECT_EQ(pipe->path->busy_until, time_point());
    sim->push_segment(*pipe, bytes());
    EXPECT_EQ(pipe->segments.back().arrival, time_point());
    EXPECT_EQ(pipe->segments.size(), 6u);
    EXPECT_EQ(pipe->queued, 60u);
    pipe->path->conditions.latency = 2ms;   // conditions again: from now, after the last
    sim->push_segment(*pipe, bytes());
    EXPECT_EQ(pipe->segments.back().arrival, clock.now() + 2ms);
}
