//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The NTS key exchange's sessions in progress (RFC 8915 §4; package 1465,
// DESIGN 1465):
// clients that complete the TLS handshake with ntske/1 and then send
// nothing hold a session each for up to its 10 s; the server's
// max_connections and max_connections_per_address bound them, a client past
// either closed at once at its accept. A session is counted as the server's
// descriptor of its connection: every descriptor the process holds past
// the start, less the clients' own (one each), is a connection the server
// holds. The loopback has no 127.0.0.2: a second address is ::1.
#include <gtest/gtest.h>

#include <tests/common/eventually.h>
#include <tests/source_root.h>
#include <sgcl/async/async.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/io/io.h>
#include <sgcl/net/net.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/tls.h>
#include <src/net/detail/nts.h>
#include <tests/common/temp_dir.h>
#include <sgcl/core/thread.h>
#include <sgcl/io/path.h>
#include <sgcl/net/socket.h>

#include <fcntl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace sgcl;

namespace {
    namespace nd = sgcl::net::ntp::detail;

    std::string testdata(const char* name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    net::tls::config server_tls() {
        net::tls::config c;
        c.identities = {net::tls::identity(io::read_text(sgcl::string(testdata("ecdsa.pem"))).value(), sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string(testdata("ecdsa.key"))).value()))};
        return c;
    }

    net::tls::config ke_client_tls() {
        net::tls::config c;
        c.server_name = "localhost";
        c.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
        c.alpn = {sgcl::string("ntske/1")};
        c.min_version = net::tls::version::tls13;
        return c;
    }

    // The descriptors open in the process now
    int open_descriptors() {
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1;
        }
        return n;
    }

    // The limits set where the server has them (package 1465): on the code
    // before it the test that needs them fails, by name, instead of not
    // compiling (the old-code check builds every test of the program)
    template<class S>
    bool set_limits(S& s, size_t total, size_t per_address) {
        if constexpr (requires { s.max_connections; s.max_connections_per_address; }) {
            s.max_connections = total;
            s.max_connections_per_address = per_address;
            return true;
        } else {
            return false;
        }
    }

    template<class S>
    long connections_of(const S& s) {
        if constexpr (requires { s.connections(); }) {
            return long(s.connections());
        } else {
            return -1;   // no such count before package 1465
        }
    }

    // A key exchange's server on 127.0.0.1 and ::1, until the object goes
    struct KeServed {
        net::ntp::server srv;
        net::listener v4, v6;
        async::task<expected<void, io::error>> on_v4, on_v6;
        int before = 0;   // the descriptors open once both serve and one exchange went through

        explicit KeServed(net::ntp::server s)
        : srv(s) {
            srv.nts_tls = server_tls();
            v4 = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
            v6 = net::tcp::listen(sgcl::string("[::1]:0")).value();
            on_v4 = async::spawn(srv.async_serve_key_exchange(v4));
            on_v6 = async::spawn(srv.async_serve_key_exchange(v6));
            // one whole exchange on each first: the scheduler's, the
            // reactor's and the TLS listeners' own descriptors are open
            // before the count starts
            EXPECT_EQ(exchange(address4()), 0u);
            EXPECT_EQ(exchange(address6()), 0u);
            EXPECT_TRUE(test_wait::eventually([&] { return srv.key_exchanges() == 2; }));
            EXPECT_TRUE(test_wait::eventually([&] { return connections_of(srv) <= 0; }));
            before = open_descriptors();
        }

        ~KeServed() {
            srv.close();
            (void)on_v4.wait();
            (void)on_v6.wait();
        }

        sgcl::string address4() const {
            return sgcl::string("127.0.0.1:" + std::to_string(v4.local_endpoint().port()));
        }

        sgcl::string address6() const {
            return sgcl::string("[::1]:" + std::to_string(v6.local_endpoint().port()));
        }

        // The connections the server holds now: every descriptor past the
        // start less the clients' own
        int held(size_t clients) const {
            return open_descriptors() - before - int(clients);
        }

        // A whole key exchange (NTPv4, AES-SIV-CMAC-256): 0 when it ended
        // with its End of Message after the cookies, 1 when the connection
        // ended first (refused), 2 for a TLS failure
        unsigned exchange(const sgcl::string& address) const {
            auto c = net::tls::connect(address, ke_client_tls());
            if (!c) {
                return 2;
            }
            std::string request;
            nd::nts_ke_put16(request, true, 1, 0);
            nd::nts_ke_put16(request, true, 4, 15);
            nd::nts_ke_put(request, true, 0, nullptr, 0);
            c->set_deadline(sgcl::clock::now() + 30 * second);
            (void)c->write(span<const byte>(reinterpret_cast<const byte*>(request.data()), request.size()));
            std::string out;
            char buf[4096];
            for (;;) {
                auto r = c->read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
                if (!r || *r == 0) {
                    break;
                }
                out.append(buf, *r);
            }
            (void)c->close();
            return out.size() >= 4 && out.find(std::string("\x80\x00\x00\x00", 4)) != std::string::npos ? 0 : 1;
        }
    };

    // What k silent clients of one address hold: the most connections the
    // server held at once while they came (sampled after each client's
    // handshake), and how many of them the server ended, read once every
    // one is in
    struct Silent {
        int most = 0;
        size_t ended = 0;
    };

    // A connection the server let in and then closed: its read gets the end
    // (close_notify, or the transport's end) or a reset within the 30 s net;
    // a session's answer to a request that never came (its Error record,
    // after the session's 10 s) is data, no end
    bool ends(net::connection& c) {
        c.set_read_deadline(sgcl::clock::now() + 30 * second);
        byte buf[256];
        auto n = c.read(buf);
        return !n || *n == 0;
    }

    Silent silent_clients(const KeServed& s, const sgcl::string& address, size_t k, size_t share) {
        Silent out;
        sgcl::vector<net::connection> cs;
        for (size_t i = 0; i < k; ++i) {
            auto c = net::tls::connect(address, ke_client_tls());
            EXPECT_TRUE(c) << i;
            if (!c) {
                break;
            }
            cs.push_back(*c);
            out.most = std::max(out.most, s.held(cs.size()));
        }
        // the clients past the share were ended at their accept; those
        // within it are held: their reads are not waited on (a session ends
        // only at its 10 s)
        for (size_t i = std::min(share, cs.size()); i < cs.size(); ++i) {
            out.ended += ends(cs[i]);
        }
        for (auto& c : cs) {
            (void)c.close();
        }
        const size_t clients = cs.size();
        cs.clear();
        // every session ends with its client: nothing held after (the
        // clients' descriptors closed too)
        EXPECT_TRUE(test_wait::eventually([&] { return s.held(0) == 0; })) << s.held(0) << " held after " << clients << " clients";
        return out;
    }
}

// The defect (package 1465, probe 1458's row G3 at src/net/ntp_nts.cpp:674):
// every accepted connection started a session, none counted. 30 silent
// clients of 127.0.0.1 and then 120: the sessions the server holds at once
// stay within the default share of one address, 100, the 20 past it closed
// at their accept. The most connections the server holds at once is sampled
// after each handshake; 2 above the share is the slack of a connection
// accepted and not yet closed at the sample. Before the package all 120
// were held (each session up to its 10 s).
TEST(NtsKeSessions, SilentClientsOfOneAddressStayWithinItsShare) {
    KeServed s{net::ntp::server()};
    const size_t share = 100;
    Silent n = silent_clients(s, s.address4(), 30, share);
    EXPECT_LE(n.most, 30 + 2);
    EXPECT_GE(n.most, 30 - 2);
    EXPECT_EQ(n.ended, 0u);
    Silent four_n = silent_clients(s, s.address4(), 120, share);
    EXPECT_LE(four_n.most, int(share) + 2) << "sessions held at once by 120 silent clients of one address";
    EXPECT_EQ(four_n.ended, 120u - share);
    // the server still exchanges keys
    EXPECT_EQ(s.exchange(s.address4()), 0u);
}

namespace {
    // The server's two limits, where it has them; {-1, -1} before package 1465
    template<class S>
    std::pair<long, long> limits_of(const S& s) {
        if constexpr (requires { s.max_connections; s.max_connections_per_address; }) {
            return {long(s.max_connections), long(s.max_connections_per_address)};
        } else {
            return {-1, -1};
        }
    }

    // k silent clients of the address (each with its TLS handshake done,
    // sending nothing), appended to cs
    void add_silent(sgcl::vector<net::connection>& cs, const sgcl::string& address, size_t k) {
        for (size_t i = 0; i < k; ++i) {
            auto c = net::tls::connect(address, ke_client_tls());
            EXPECT_TRUE(c) << i;
            if (c) {
                cs.push_back(*c);
            }
        }
    }

    // Whether the connection's end comes within the 30 s net, whatever data
    // comes before it
    bool drained(net::connection& c) {
        c.set_read_deadline(sgcl::clock::now() + 30 * second);
        byte buf[256];
        for (;;) {
            auto n = c.read(buf);
            if (!n) {
                return !n.error().is_timeout();
            }
            if (*n == 0) {
                return true;
            }
        }
    }

    bool count_is(const net::ntp::server& s, long n) {
        return test_wait::eventually([&] { return connections_of(s) == n; });
    }
}

// The defaults, read: 1000 sessions, 100 an address; a server that served
// nothing holds none
TEST(NtsKeSessions, TheDefaults) {
    net::ntp::server s;
    EXPECT_EQ(limits_of(s), std::make_pair(1000L, 100L));
    EXPECT_EQ(connections_of(s), 0);
    net::ntp::server copy = s;   // a copy is the same server: its count too
    EXPECT_EQ(connections_of(copy), 0);
}

// max_connections bounds every listener's sessions together: 3 across
// 127.0.0.1 and ::1, the fourth closed at its accept whichever its address;
// a session's end gives its place back, and the next client is served
TEST(NtsKeSessions, MaxConnectionsBoundsEveryAddressTogether) {
    net::ntp::server srv;
    ASSERT_TRUE(set_limits(srv, 3, 0));
    KeServed s(srv);
    sgcl::vector<net::connection> cs;
    add_silent(cs, s.address4(), 2);
    add_silent(cs, s.address6(), 1);
    ASSERT_EQ(cs.size(), 3u);
    EXPECT_TRUE(count_is(s.srv, 3));
    sgcl::vector<net::connection> past;
    add_silent(past, s.address4(), 1);
    add_silent(past, s.address6(), 1);
    for (auto& c : past) {
        EXPECT_TRUE(ends(c));
        (void)c.close();
    }
    EXPECT_EQ(connections_of(s.srv), 3);
    // a client gone: its session ends, its place given back
    (void)cs[0].close();
    EXPECT_TRUE(count_is(s.srv, 2));
    // a whole exchange now fits; its session's end gives the place back
    EXPECT_EQ(s.exchange(s.address6()), 0u);
    EXPECT_TRUE(count_is(s.srv, 2));
    for (auto& c : cs) {
        (void)c.close();
    }
    EXPECT_TRUE(count_is(s.srv, 0));
    EXPECT_TRUE(test_wait::eventually([&] { return s.held(0) == 0; }));
}

// max_connections_per_address: a share of 2 for 127.0.0.1 and another for
// ::1, the third of either closed at its accept; zero: none
TEST(NtsKeSessions, TheShareIsPerAddress) {
    net::ntp::server srv;
    ASSERT_TRUE(set_limits(srv, 0, 2));
    KeServed s(srv);
    sgcl::vector<net::connection> cs;
    add_silent(cs, s.address4(), 2);
    add_silent(cs, s.address6(), 2);
    EXPECT_TRUE(count_is(s.srv, 4));
    for (const sgcl::string& at : {s.address4(), s.address6()}) {
        sgcl::vector<net::connection> past;
        add_silent(past, at, 1);
        ASSERT_EQ(past.size(), 1u);
        EXPECT_TRUE(ends(past[0])) << at.as_string_view();
        (void)past[0].close();
    }
    EXPECT_EQ(connections_of(s.srv), 4);
    // the address's place given back at a session's end
    (void)cs[0].close();
    EXPECT_TRUE(count_is(s.srv, 3));
    add_silent(cs, s.address4(), 1);
    EXPECT_TRUE(count_is(s.srv, 4));
    for (auto& c : cs) {
        (void)c.close();
    }
    EXPECT_TRUE(count_is(s.srv, 0));
}

// Zero for both: no limit, 110 silent clients of one address held at once,
// past the default share of 100
TEST(NtsKeSessions, ZeroIsNone) {
    net::ntp::server srv;
    ASSERT_TRUE(set_limits(srv, 0, 0));
    KeServed s(srv);
    sgcl::vector<net::connection> cs;
    add_silent(cs, s.address4(), 110);
    EXPECT_TRUE(count_is(s.srv, 110));
    for (auto& c : cs) {
        (void)c.close();
    }
    EXPECT_TRUE(count_is(s.srv, 0));
}

// A session that ends on a request that does not read (records past the
// end of the stream, an Error record answered) gives its places back as one
// that ends well: a cap and a share of 1 serve the next client each time
TEST(NtsKeSessions, AFailedSessionGivesItsPlacesBack) {
    net::ntp::server srv;
    ASSERT_TRUE(set_limits(srv, 1, 1));
    KeServed s(srv);
    for (int i = 0; i < 3; ++i) {
        auto c = net::tls::connect(s.address4(), ke_client_tls());
        ASSERT_TRUE(c) << i;
        const char junk[] = {char(0x80), char(0x01), char(0x7f), char(0xff), 'x'};   // a critical record claiming 32767 bytes, then the stream's end
        (void)c->write(span<const byte>(reinterpret_cast<const byte*>(junk), sizeof junk));
        (void)c->close_write();
        EXPECT_TRUE(drained(*c)) << i;   // the session answered and ended
        (void)c->close();
        EXPECT_TRUE(count_is(s.srv, 0)) << i;
    }
    EXPECT_EQ(s.exchange(s.address4()), 0u);
    EXPECT_TRUE(count_is(s.srv, 0));
}

// A client of a Unix socket has no address: it counts in none, two of them
// held with a share of one, and max_connections still bounds them
TEST(NtsKeSessions, AUnixSocketCountsInNoAddress) {
    auto dir = io::make_temp_dir("/tmp", "n");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string path = io::path::join(*dir, "ke");
    net::ntp::server srv;
    ASSERT_TRUE(set_limits(srv, 2, 1));
    KeServed s(srv);
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    auto serving = async::spawn(s.srv.async_serve_key_exchange(*l));
    sgcl::vector<net::connection> cs;
    for (int i = 0; i < 3; ++i) {
        auto raw = net::unix_domain::connect(path);
        ASSERT_TRUE(raw);
        auto c = net::tls::client(*raw, ke_client_tls());   // the handshake done
        ASSERT_TRUE(c) << i;
        if (i < 2) {
            cs.push_back(*c);
        } else {
            EXPECT_TRUE(ends(*c));   // the third past max_connections: closed at its accept
            (void)c->close();
        }
    }
    EXPECT_TRUE(count_is(s.srv, 2));
    for (auto& c : cs) {
        (void)c.close();
    }
    EXPECT_TRUE(count_is(s.srv, 0));
    (void)l->close();
    (void)serving.wait();
}

// Many clients at once from as many threads as the machine has cores, on
// both listeners, with a cap of half of them: the sessions held never pass
// the cap at any sample, the clients past it end at their accept, and every
// place comes back once they go (RULES 7, concurrent algorithms)
TEST(NtsKeSessions, ManyThreadsAtOnceStayWithinTheCap) {
    const unsigned threads = std::max(8u, std::thread::hardware_concurrency());
    const size_t each = 6;
    const size_t cap = threads * each / 2;
    net::ntp::server srv;
    ASSERT_TRUE(set_limits(srv, cap, 0));
    KeServed s(srv);
    std::atomic<size_t> made{0}, done{0};
    std::atomic<bool> go{false}, release{false};
    std::vector<sgcl::thread> ts;   // the threads hold no tracked word themselves; their closures run on registered threads
    const sgcl::string a4 = s.address4(), a6 = s.address6();
    for (unsigned t = 0; t < threads; ++t) {
        ts.push_back(sgcl::thread([&, t] {
            while (!go.load()) {
                std::this_thread::yield();
            }
            sgcl::vector<net::connection> cs;
            add_silent(cs, t % 2 ? a6 : a4, each);
            made.fetch_add(cs.size());
            done.fetch_add(1);
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            for (auto& c : cs) {
                (void)c.close();
            }
        }));
    }
    go = true;
    long most = 0;
    while (done.load() < threads) {
        most = std::max(most, connections_of(s.srv));
    }
    most = std::max(most, connections_of(s.srv));
    EXPECT_LE(most, long(cap));
    EXPECT_EQ(made.load(), threads * each);
    EXPECT_TRUE(count_is(s.srv, long(cap)));   // the cap filled: half the clients held, the rest closed
    release = true;
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_TRUE(count_is(s.srv, 0));
    EXPECT_TRUE(test_wait::eventually([&] { return s.held(0) == 0; }));
}
