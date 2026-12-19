//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The TLS listener's caps (DESIGN 1073): config::max_handshakes, the
// handshakes a listener holds at once, and max_handshakes_per_address, the
// share of one peer address. A connection past either is closed in the
// accept loop before its handshake starts, nothing read or sent; a place is
// held from the accept until the connection is in accept's queue or is
// dropped, and close() gives every place back. The listener is built as
// tls::listen builds it (make_listener's steps), its object kept to read the
// places it holds. A connection let in that never speaks is held until
// handshake_timeout (120 s here), so a refusal is told apart by the end of
// the stream (or a reset) within the 30 s net: a timeout there is a
// connection let in (ssh's form, DESIGN 1056 round 1, D3).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/common/runtime_warm.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <sgcl/async/scheduler.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/net/net.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/tls.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/tls_state.h>

#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <string>

namespace tls = sgcl::net::tls;

namespace {
    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    tls::config server_config(duration timeout = 120 * sgcl::second) {
        tls::config c;
        c.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        c.handshake_timeout = timeout;
        return c;
    }

    tls::config client_config() {
        tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        c.server_name = sgcl::string("localhost");
        return c;
    }

    // A TLS listener over `inner` with the caps, its object kept
    struct Listening {
        tracked_ptr<tls::detail::TlsListenerImpl> impl;
        net::listener l;

        net::endpoint at() const {
            return l.local_endpoint();
        }

        net::endpoint v4() const {
            return net::endpoint(net::ip_address("127.0.0.1"), at().port());
        }

        net::endpoint v6() const {
            return net::endpoint(net::ip_address("::1"), at().port());
        }

        // The places reach n (the loop took the connections made)
        bool holds(size_t n) const {
            return test_wait::eventually([&] { return impl->running() == n; });
        }
    };

    Listening listening(const net::listener& inner, uint32_t max, uint32_t per_address, duration timeout = 120 * sgcl::second) {
        tls::config c = server_config(timeout);
        tracked_ptr<tls::detail::TlsListenerImpl> impl = make_tracked<tls::detail::TlsListenerImpl>(inner, tls::detail::server_setup(c), timeout, max, per_address);
        tls::detail::TlsListenerImpl::start(impl);
        return Listening{impl, net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(impl))};
    }

    Listening listening(const char* address, uint32_t max, uint32_t per_address, duration timeout = 120 * sgcl::second) {
        auto inner = net::tcp::listen(address);
        return listening(value_of(inner), max, per_address, timeout);   // an error there fails the test with its message
    }

    // A connection the listener refuses: closed before a byte is sent, so
    // the read gets the end of the stream (0) or a reset (the close found
    // the socket unread). A read that times out (the 30 s deadline, a net
    // and not a measure: RULES §7 "Under load") is a connection let in
    void expect_refused(net::connection c) {
        c.set_read_deadline(sgcl::clock::now() + 30 * sgcl::second);
        byte buf[256];
        auto n = c.read(buf);
        (void)c.close();
        if (n) {
            EXPECT_EQ(*n, 0u) << "the server sent something: the connection was let in";
        } else if (n.error().is_timeout()) {
            ADD_FAILURE() << "neither closed nor answered within 30 s (let in): " << text(n.error().message());
        } else {
            EXPECT_TRUE(n.error().code() == std::errc::connection_reset) << "neither the end of the stream nor a reset: " << text(n.error().message());
        }
    }

    void expect_refused(const net::endpoint& to) {
        auto c = net::tcp::connect(to);
        ASSERT_TRUE(c) << text(c.error().message());
        expect_refused(*c);
    }

    // A silent TCP connection, held by the listener once accepted
    net::connection silent(const net::endpoint& to) {
        auto c = net::tcp::connect(to);
        EXPECT_TRUE(c) << text(c.error().message());
        return c ? *c : net::connection();
    }

    void close_all(sgcl::vector<net::connection>& cs) {
        for (auto& c : cs) {
            (void)c.close();
        }
        cs.clear();
    }

    // The descriptors open in the process now
    int open_descriptors() {
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1;
        }
        return n;
    }

    // A connection the listener let in and then closed: the read gets the
    // end (close_notify, or the transport's end) or a reset, within the
    // 30 s net, never data and never the net's timeout
    void expect_ended(net::connection c) {
        c.set_read_deadline(sgcl::clock::now() + 30 * sgcl::second);
        byte buf[256];
        auto n = c.read(buf);
        if (n) {
            EXPECT_EQ(*n, 0u);
        } else {
            EXPECT_FALSE(n.error().is_timeout()) << text(n.error().message());
        }
    }
}

// max_handshakes at its limit: four silent connections hold four places,
// the fifth is closed before it gets a byte and counted among the failed;
// once one of the four ends (its client gone: the handshake fails), the
// next connection gets its place
TEST(TlsListenerCaps, MaxHandshakesAtTheLimit) {
    Listening s = listening("127.0.0.1:0", 4, 0);
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 4; ++i) {
        held.push_back(silent(s.at()));
    }
    ASSERT_TRUE(s.holds(4));
    const uint64_t failed = s.impl->failed();
    expect_refused(s.at());
    EXPECT_TRUE(test_wait::eventually([&] { return s.impl->failed() == failed + 1; }));
    EXPECT_EQ(s.impl->running(), 4u);
    EXPECT_EQ(s.impl->addresses(), 0u);   // the share zero: nothing counted per address
    (void)held[0].close();
    ASSERT_TRUE(s.holds(3));
    held[0] = silent(s.at());
    EXPECT_TRUE(s.holds(4));
    close_all(held);
    (void)s.l.close();
    EXPECT_EQ(s.impl->running(), 0u);
}

// The share of one address on a listener of both stacks ("[::]:0"):
// 127.0.0.1 reaches it as ::ffff:127.0.0.1 and is counted as 127.0.0.1;
// past its three places it is refused while ::1 is let in; once one of its
// connections ends, it is let in again
TEST(TlsListenerCaps, MaxHandshakesPerAddress) {
    Listening s = listening("[::]:0", 64, 3);
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 3; ++i) {
        held.push_back(silent(s.v4()));
    }
    ASSERT_TRUE(s.holds(3));
    EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 3u);
    EXPECT_EQ(s.impl->places_of(net::ip_address("::ffff:127.0.0.1")), 0u);   // folded: one row for the client
    expect_refused(s.v4());
    held.push_back(silent(s.v6()));
    ASSERT_TRUE(s.holds(4));
    EXPECT_EQ(s.impl->addresses(), 2u);
    EXPECT_EQ(s.impl->places_of(net::ip_address("::1")), 1u);
    (void)held[0].close();
    ASSERT_TRUE(s.holds(3));
    EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 2u);
    held[0] = silent(s.v4());
    EXPECT_TRUE(s.holds(4));
    EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 3u);
    close_all(held);
    (void)s.l.close();
}

// Zero is no limit: with both caps zero 40 connections of one address are
// all held and nothing is counted per address; with the total zero and a
// share of 2, the share still refuses the third of an address
TEST(TlsListenerCaps, ZeroIsNoLimit) {
    {
        Listening s = listening("127.0.0.1:0", 0, 0);
        sgcl::vector<net::connection> held;
        for (int i = 0; i < 40; ++i) {
            held.push_back(silent(s.at()));
        }
        EXPECT_TRUE(s.holds(40));
        EXPECT_EQ(s.impl->addresses(), 0u);
        EXPECT_EQ(s.impl->failed(), 0u);
        close_all(held);
        (void)s.l.close();
    }
    {
        Listening s = listening("127.0.0.1:0", 0, 2);
        sgcl::vector<net::connection> held;
        held.push_back(silent(s.at()));
        held.push_back(silent(s.at()));
        ASSERT_TRUE(s.holds(2));
        expect_refused(s.at());
        EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 2u);
        close_all(held);
        (void)s.l.close();
    }
}

// The total is checked first: a connection it refuses takes no place of its
// address and makes no row
TEST(TlsListenerCaps, TheTotalFirst) {
    Listening s = listening("127.0.0.1:0", 2, 100);
    sgcl::vector<net::connection> held;
    held.push_back(silent(s.at()));
    held.push_back(silent(s.at()));
    ASSERT_TRUE(s.holds(2));
    expect_refused(s.at());
    EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 2u);
    EXPECT_EQ(s.impl->addresses(), 1u);
    close_all(held);
    (void)s.l.close();
}

// close() gives every place back as it returns (the table and the count
// empty), and the held clients read the end, not the handshake's timeout
TEST(TlsListenerCaps, CloseGivesBackEveryPlace) {
    Listening s = listening("127.0.0.1:0", 8, 8);
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 5; ++i) {
        held.push_back(silent(s.at()));
    }
    ASSERT_TRUE(s.holds(5));
    EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 5u);
    (void)s.l.close();
    EXPECT_EQ(s.impl->running(), 0u);
    EXPECT_EQ(s.impl->addresses(), 0u);
    for (auto& c : held) {
        expect_refused(c);   // the end (or a reset) within the net, never the 120 s timeout
    }
    held.clear();
}

// Every end of a place gives it back, with a share of one, which a place
// never given back would close for good: a handshake that fails (bytes
// that are no TLS record), one that times out, one done and taken by
// accept; after each the address is let in again
TEST(TlsListenerCaps, PlacesGivenBackOnEveryEnd) {
    const net::ip_address loopback("127.0.0.1");
    {
        Listening s = listening("127.0.0.1:0", 0, 1);
        auto c = silent(s.at());
        ASSERT_TRUE(s.holds(1));
        ASSERT_TRUE(c.write(sgcl::string("GET / HTTP/1.1\r\n\r\n")));
        ASSERT_TRUE(test_wait::eventually([&] { return s.impl->failed() == 1; }));
        EXPECT_EQ(s.impl->running(), 0u);
        EXPECT_EQ(s.impl->places_of(loopback), 0u);
        (void)c.close();
        auto again = silent(s.at());
        EXPECT_TRUE(s.holds(1));
        (void)again.close();
        (void)s.l.close();
    }
    {
        // the timeout is the property here: a silent client's handshake
        // ends after 200 ms, its end waited for as the failed count's
        Listening s = listening("127.0.0.1:0", 0, 1, 200 * sgcl::millisecond);
        auto c = silent(s.at());
        ASSERT_TRUE(test_wait::eventually([&] { return s.impl->failed() == 1; }));
        EXPECT_EQ(s.impl->running(), 0u);
        EXPECT_EQ(s.impl->places_of(loopback), 0u);
        (void)c.close();
        (void)s.l.close();
    }
    {
        Listening s = listening("127.0.0.1:0", 0, 1);
        auto c = tls::connect(s.at().to_string(), client_config());
        ASSERT_TRUE(c) << text(c.error().message());
        auto a = s.l.accept();
        ASSERT_TRUE(a) << text(a.error().message());
        EXPECT_TRUE(test_wait::eventually([&] { return s.impl->running() == 0; }));
        EXPECT_EQ(s.impl->places_of(loopback), 0u);
        auto next = tls::connect(s.at().to_string(), client_config());
        EXPECT_TRUE(next) << text(next.error().message());
        if (next) {
            (void)next->close();
        }
        (void)c->close();
        (void)a->close();
        (void)s.l.close();
    }
}

// A done handshake holds its place until its connection is in accept's
// queue (16): with nobody accepting, 17 done handshakes (the server's side
// done, waited for as its count) leave 16 in the queue and one place held,
// and the next connection past a total of 17 is refused; when accept takes
// one, the 17th goes in and its place is given back
TEST(TlsListenerCaps, ADoneHandshakeHoldsItsPlaceUntilQueued) {
    Listening s = listening("127.0.0.1:0", 17, 0);
    sgcl::vector<net::connection> clients;
    for (int i = 0; i < 17; ++i) {
        auto c = tls::connect(s.at().to_string(), client_config());
        ASSERT_TRUE(c) << i << ": " << text(c.error().message());
        clients.push_back(*c);
    }
    ASSERT_TRUE(test_wait::eventually([&] { return s.impl->done() == 17; }));
    // the 17th, done, waits for the queue in its place; an earlier one may
    // still stand between its count and its release, so the places are
    // waited down to 1, never read once (review D1)
    ASSERT_TRUE(s.holds(1));
    for (int i = 0; i < 16; ++i) {
        auto held = silent(s.at());
        clients.push_back(held);
    }
    EXPECT_TRUE(s.holds(17));
    expect_refused(s.at());   // the 17th's place counts against the total
    for (size_t i = 17; i < clients.size(); ++i) {
        (void)clients[i].close();
    }
    ASSERT_TRUE(s.holds(1));
    sgcl::vector<net::connection> accepted;
    auto a = s.l.accept();
    ASSERT_TRUE(a);
    accepted.push_back(*a);
    EXPECT_TRUE(s.holds(0));
    for (int i = 0; i < 16; ++i) {
        auto b = s.l.accept();
        ASSERT_TRUE(b);
        accepted.push_back(*b);
    }
    close_all(accepted);
    close_all(clients);
    (void)s.l.close();
}

// Both caps at 1: the total's second connection refused; the share's second
// of 127.0.0.1 refused while ::1 is let in
TEST(TlsListenerCaps, BoundariesOfOne) {
    {
        Listening s = listening("127.0.0.1:0", 1, 0);
        auto c = silent(s.at());
        ASSERT_TRUE(s.holds(1));
        expect_refused(s.at());
        (void)c.close();
        (void)s.l.close();
    }
    {
        Listening s = listening("[::]:0", 0, 1);
        auto c = silent(s.v4());
        ASSERT_TRUE(s.holds(1));
        expect_refused(s.v4());
        auto d = silent(s.v6());
        EXPECT_TRUE(s.holds(2));
        (void)c.close();
        (void)d.close();
        (void)s.l.close();
    }
}

// A connection without an IP address (a unix socket's, listen(inner, c))
// counts in no address: a share of 1 refuses none of them, the total does
TEST(TlsListenerCaps, AUnixListenerCountsNoAddress) {
    auto dir = io::make_temp_dir("/tmp", "u");
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string at = io::path::join(*dir, sgcl::string("s"));
    auto inner = net::unix_domain::listen(at);
    ASSERT_TRUE(inner) << text(inner.error().message());
    Listening s = listening(*inner, 3, 1);
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 3; ++i) {
        auto c = net::unix_domain::connect(at);
        ASSERT_TRUE(c) << text(c.error().message());
        held.push_back(*c);
    }
    ASSERT_TRUE(s.holds(3));
    EXPECT_EQ(s.impl->addresses(), 0u);
    auto past = net::unix_domain::connect(at);
    ASSERT_TRUE(past) << text(past.error().message());
    expect_refused(*past);
    close_all(held);
    (void)s.l.close();
}

// Through tls::listen, the public path: the config's fields reach the
// listener (a third silent connection refused with max_handshakes 2, a
// handshake let in once a place is free), and the defaults are 1000 and 100
TEST(TlsListenerCaps, ThroughListen) {
    EXPECT_EQ(tls::config().max_handshakes, 1000u);
    EXPECT_EQ(tls::config().max_handshakes_per_address, 100u);
    tls::config c = server_config();
    c.max_handshakes = 2;
    auto l = tls::listen("127.0.0.1:0", c);
    ASSERT_TRUE(l) << text(l.error().message());
    const net::endpoint at = l->local_endpoint();
    auto first = silent(at);
    auto second = silent(at);
    expect_refused(at);   // the loop takes the connections in their order: the first two hold the places
    (void)first.close();
    // the first's place is given back once its handshake has read the end:
    // a handshake tried until then is refused, the next let in (its client
    // completes without the program's accept)
    auto r = tls::connect(at.to_string(), client_config());
    EXPECT_TRUE(test_wait::eventually([&] {
        if (!r) {
            r = tls::connect(at.to_string(), client_config());
        }
        return r.has_value();
    }));
    ASSERT_TRUE(r) << text(r.error().message());
    auto a = l->accept();
    ASSERT_TRUE(a) << text(a.error().message());
    (void)r->close();
    (void)a->close();
    (void)second.close();
    (void)l->close();
}

// Over a listener that reads the PROXY protocol's header, the address is
// the header's source: the second connection naming 203.0.113.7 is
// refused, one naming 203.0.113.8 let in
TEST(TlsListenerCaps, ThroughAProxiedListener) {
    auto proxied = net::proxy_protocol::listen("127.0.0.1:0");
    ASSERT_TRUE(proxied) << text(proxied.error().message());
    Listening s = listening(*proxied, 0, 1);
    const sgcl::string address = s.at().to_string();
    auto from = [&](const char* source) {
        net::proxy_protocol::header h;
        h.source = net::endpoint(net::ip_address(source), 51000);
        h.destination = net::endpoint("192.0.2.1:443");
        auto c = net::proxy_protocol::connect(address, h);
        EXPECT_TRUE(c) << text(c.error().message());
        return c ? *c : net::connection();
    };
    auto first = from("203.0.113.7");
    ASSERT_TRUE(s.holds(1));
    EXPECT_EQ(s.impl->places_of(net::ip_address("203.0.113.7")), 1u);
    expect_refused(from("203.0.113.7"));
    auto other = from("203.0.113.8");
    EXPECT_TRUE(s.holds(2));
    EXPECT_EQ(s.impl->places_of(net::ip_address("203.0.113.8")), 1u);
    (void)first.close();
    (void)other.close();
    (void)s.l.close();
}

// DESIGN 1085 (A2, the review of 1073): close() while a done handshake waits
// in its place for room in accept's full queue (16 queued, nobody
// accepting, the 17th waiting): close() returns, the waiting place is given
// back as it returns (no place, no address row), the waiting send ends on
// the closed queue and its connection is closed, the queued ones are closed
// by close(): every client reads the end. Nothing stays (RULES 7, an object
// holding a resource): the process's descriptors are back to their count
// before the listener once the clients are closed, and no task stays: the
// listener's object, held by its loop's task and by every handshake's, is
// collected once the test lets go of it (force_collect(true))
TEST(TlsListenerCaps, CloseWhileADoneHandshakeWaitsForTheQueue) {
    sgcl_test::warm_the_runtime();
    collector::force_collect(true);
    sgcl::async::scheduler::stop();   // the runtime's own descriptors (the reactor's) closed: counted in the same state at the end
    const int before = open_descriptors();
    sgcl::weak_ptr<tls::detail::TlsListenerImpl> gone;
    off_frame([&] {
        Listening s = listening("127.0.0.1:0", 17, 17);   // a share as large as the total: refuses nothing, its row counts the waiting place
        gone = s.impl;
        sgcl::vector<net::connection> clients;
        for (int i = 0; i < 17; ++i) {
            auto c = tls::connect(s.at().to_string(), client_config());
            ASSERT_TRUE(c) << i << ": " << text(c.error().message());
            clients.push_back(*c);
        }
        ASSERT_TRUE(test_wait::eventually([&] { return s.impl->done() == 17; }));
        ASSERT_TRUE(s.holds(1));   // the 17th waits for the queue in its place
        EXPECT_EQ(s.impl->places_of(net::ip_address("127.0.0.1")), 1u);
        (void)s.l.close();
        EXPECT_EQ(s.impl->running(), 0u);
        EXPECT_EQ(s.impl->addresses(), 0u);
        for (auto& c : clients) {
            expect_ended(c);
        }
        close_all(clients);
    });
    for (int i = 0; i < 3 && !gone.expired(); ++i) {
        collector::clear_stack();
        collector::force_collect(true);
        sgcl::async::scheduler::stop();   // the workers' dead stacks too
    }
    EXPECT_TRUE(gone.expired()) << "a task of the listener still holds it";
    sgcl::async::scheduler::stop();   // the state of the count before: the reactor's descriptors closed
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() == before; })) << open_descriptors() << " open, " << before << " before";
}

namespace {
    // n silent connections to a listener of the total `max` (0: none), held
    // until the loop has taken every one (held, or refused past the total),
    // then all closed
    void hold_silent(size_t n, uint32_t max) {
        Listening s = listening("127.0.0.1:0", max, 0);
        sgcl::vector<net::connection> cs;
        for (size_t i = 0; i < n; ++i) {
            cs.push_back(silent(s.at()));
        }
        EXPECT_TRUE(test_wait::eventually([&] { return s.impl->running() + s.impl->failed() == n; }));
        close_all(cs);
        (void)s.l.close();
    }

    memory_linearity::Result held_memory(uint32_t max, double bound) {
        return memory_linearity::measure([](size_t n) { return n; }, [max](size_t n) { hold_silent(n, max); },
                                         memory_linearity::Options{.n = 16, .factor = 4, .peak_per_unit = bound, .allocated_per_unit = bound,
                                                                   .which = memory_linearity::memory::managed, .process_wide = true});
    }
}

// DESIGN 1085 (E5, A3; DESIGN 1073's figure): the managed memory a held
// silent handshake costs the listener, per connection, at n and 4n
// (EXPECT_MEMORY_LINEAR's measure, the managed bytes of every thread: the
// handshakes run on the workers). The clients are in this process, so their
// cost is taken out by a control in the same run: the same connections to a
// listener of a total of 1, all but one closed in the accept loop before a
// handshake starts. The difference per connection is the listener's own:
// the handshake's task, its transport's state, its deadline. Printed for the
// pages; the process's whole cost (the plain memory of the read, the
// kernel's socket aside) is measured apart, by the server's RSS with its
// clients in another process (DESIGN 1085: about 25 KB a held handshake).
// Debug only (managed memory is counted there). Printed on the tree of
// DESIGN 1085, two runs: held 9668 and 9988, refused 2646 and 2670, the
// listener's own 7022 and 7318 bytes
TEST(TlsListenerCaps, AHeldHandshakeMemoryLinear) {
    constexpr double PerConnection = 12 * 1024;   // a bound for each series alone (the client's and the server's managed bytes): 9668 and 9988 printed, about a fifth more
    const auto held = held_memory(0, PerConnection);
    if (held.skipped) {
        GTEST_SKIP() << held.reason;
    }
    const auto refused = held_memory(1, PerConnection);
    EXPECT_TRUE(held.ok) << held.describe();
    EXPECT_TRUE(refused.ok) << refused.describe();
    const double server = held.allocated_per_unit - refused.allocated_per_unit;
    std::printf("tls listener, managed bytes per connection: held %.0f, refused at accept %.0f: a held handshake's own %.0f\n",
                held.allocated_per_unit, refused.allocated_per_unit, server);
    EXPECT_GT(server, 0.0);
    EXPECT_LE(server, 8 * 1024.0);   // 7022 and 7318 printed: the task's frame, the transport's state, the deadline's timer
}
