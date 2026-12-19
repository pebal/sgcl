//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ssh::server's caps on connections (DESIGN 1056): max_connections (the
// connections of one serve() at once, from the accept to the end),
// max_connections_per_user (authenticated connections of one user name)
// and max_startups_per_address (handshakes in progress from one IP
// address). Each at its cap and one past it, a place freed by a close, the
// process's descriptors back after a refused connection, and what the
// client sees: a connection past max_connections or past its address's
// places is closed before the server's version line (a raw client reads
// the end of the stream, no byte; ssh::client::connect fails); one past
// its user's places reads SSH_MSG_DISCONNECT, too many connections (RFC
// 4253 §11.1, reason 12), where USERAUTH_SUCCESS would come.
#include <tests/net/ssh/helpers.h>
#include <tests/net/hook_throw.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/collector.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/timeout.h>
#include <src/net/connection_state.h>
#include <src/net/ssh/server_state.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <dirent.h>
#include <exception>
#include <stdexcept>
#include <type_traits>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace d = sgcl::net::ssh::detail;

namespace {
    net::ip_address ip(const char* text) {
        return *net::ip_address::parse(sgcl::string(text));
    }

    // The descriptors the process holds now
    int open_descriptors() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }

    // A raw connection from `from`'s side to the server, its version line
    // read (a handshake in progress the server holds a place for); empty
    // when the server closed it first
    optional<net::connection> held(optional<net::connection> c) {
        if (!c) {
            return nullopt;
        }
        c->set_read_deadline(sgcl::clock::now() + 30 * second);   // a net (RULES, tests under load), not a measure
        vector<byte> buf(256);
        auto n = c->read(buf.as_slice());
        if (!n || *n == 0) {
            (void)c->close();
            return nullopt;
        }
        return *c;
    }

    optional<net::connection> held(const net::endpoint& to) {
        auto c = net::tcp::connect(to);
        return held(c ? optional<net::connection>(*c) : nullopt);
    }

    // A fresh raw connection gets the server's version line: true; closed
    // without a byte: false (the 30 s window is a net for a line that
    // comes; a refusal closes at once; refused() tells a refusal apart)
    bool admitted(const net::endpoint& to) {
        auto c = net::tcp::connect(to);
        if (!c) {
            return false;
        }
        c->set_read_deadline(sgcl::clock::now() + 30 * second);
        vector<byte> buf(256);
        auto n = c->read(buf.as_slice());
        (void)c->close();
        return n && *n > 0;
    }

    // A fresh raw connection the server refuses: closed before its version
    // line, so the read here gets the end of the stream (0) or a reset
    // (ECONNRESET: the close found the socket unread). A read that times
    // out (the 30 s deadline, a net and not a measure: RULES §7 "Under
    // load") is no refusal: a connection let in that answers late fails
    // here, as does one that answers (DESIGN 1056, review D3)
    void refused(net::connection c) {
        c.set_read_deadline(sgcl::clock::now() + 30 * second);
        vector<byte> buf(256);
        auto n = c.read(buf.as_slice());
        (void)c.close();
        if (n) {
            EXPECT_EQ(*n, 0u) << "the server's version line came: the connection was let in";
        } else if (n.error().is_timeout()) {
            ADD_FAILURE() << "neither closed nor answered within 30 s: " << text(n.error().message());
        } else {
            EXPECT_TRUE(n.error().code() == std::errc::connection_reset) << "neither the end of the stream nor a reset: " << text(n.error().message());
        }
    }

    void refused(const net::endpoint& to) {
        auto c = net::tcp::connect(to);
        ASSERT_TRUE(c) << text(c.error().message());
        refused(*c);
    }

    // A refused connection's descriptors on both sides closed: the count
    // taken after earlier tests' garbage is swept (a descriptor a sweep
    // closes is no part of this connection), then after the refusal
    struct DescriptorCount {
        int before;

        DescriptorCount() {
            collector::force_collect(true);
            before = open_descriptors();
        }

        bool back() const {
            return test_wait::eventually([&] { return open_descriptors() == before; });
        }
    };

    // A serve() of the server on a listener of the test's
    struct Serving {
        net::ssh::server srv;
        net::endpoint at;

        Serving(net::ssh::server s, const char* address)
        : srv(s) {
            auto l = net::tcp::listen(sgcl::string(address));
            EXPECT_TRUE(l);
            at = l->local_endpoint();
            async::go(serve_task(srv, *l));
        }

        Serving(const Serving&) = delete;

        ~Serving() {
            srv.close();
        }

        net::endpoint v4() const {
            return net::endpoint(ip("127.0.0.1"), at.port());
        }

        sgcl::string address() const {
            return sgcl::string("127.0.0.1:" + std::to_string(at.port()));
        }
    };

    net::ssh::client::options as(const char* user) {
        auto o = client_options();
        o.user = sgcl::string(user);
        return o;
    }
}

// --- max_connections ---------------------------------------------------------------

TEST(SshServerCaps, MaxConnections) {
    EXPECT_EQ(net::ssh::server().max_connections, 1000u);
    net::ssh::server srv = echo_server();
    srv.max_connections = 2;
    Serving s(srv, "127.0.0.1:0");
    // at the cap: an authenticated connection and one in its handshake
    auto c = net::ssh::client::connect(s.address(), client_options());
    ASSERT_TRUE(c) << text(c.error().message());
    auto raw = held(s.v4());
    ASSERT_TRUE(raw);
    {
        // one past: closed at once, before the version line
        DescriptorCount fds;
        refused(s.v4());
        EXPECT_TRUE(fds.back());
    }
    {
        // the client sees the connection end before the version line:
        // "the connection ended: SSH connection closed by the peer", or,
        // when its own version line reached the server before the close
        // (unread there: the close resets), ECONNRESET on its read
        DescriptorCount fds;
        auto refused = net::ssh::client::connect(s.address(), client_options());
        ASSERT_FALSE(refused);
        const std::string m(refused.error().message().as_string_view());
        const bool ended = refused.error().code() == net::errc::ssh_disconnected && m.find("closed by the peer") != std::string::npos;
        const bool reset = refused.error().code() == std::errc::connection_reset;   // system:54 on macOS
        EXPECT_TRUE(ended || reset) << m;
        EXPECT_TRUE(fds.back());
    }
    // the handshake's end frees its place: the next connection is let in
    // once the server has given the place back, which it does when its task
    // for the closed connection ends, a moment after the close. The test
    // waits on that by the connection itself, each refused try leaving no
    // place behind; never by a probe of admitted(), whose own connection
    // holds a place until the server has seen its close, so that a
    // connection made right after the probe found the cap full (the stage
    // close's run, seed 68440: "Connection reset by peer"; DESIGN 1116). An
    // authenticated connection holds its place to its end: two of them fill
    // the cap
    (void)raw->close();
    optional<net::ssh::client> c2;
    std::string other;   // a failure that is no refusal ends the wait
    EXPECT_TRUE(test_wait::eventually([&] {
        auto t = net::ssh::client::connect(s.address(), client_options());
        if (t) {
            c2 = *t;
            return true;
        }
        const std::string m(t.error().message().as_string_view());
        const bool ended = t.error().code() == net::errc::ssh_disconnected && m.find("closed by the peer") != std::string::npos;
        if (!ended && t.error().code() != std::errc::connection_reset) {
            other = m;
            return true;
        }
        return false;
    }));
    ASSERT_TRUE(c2) << other;
    refused(s.v4());
    EXPECT_TRUE(c->run(sgcl::string("x")));
    EXPECT_TRUE(c->close());
    EXPECT_TRUE(test_wait::eventually([&] { return admitted(s.v4()); }));
    EXPECT_TRUE(c2->close());
    // zero: no limit
    net::ssh::server any = echo_server();
    any.max_connections = 0;
    Serving a(any, "127.0.0.1:0");
    auto h1 = held(a.v4());
    auto h2 = held(a.v4());
    ASSERT_TRUE(h1 && h2);
    EXPECT_TRUE(admitted(a.v4()));
    (void)h1->close();
    (void)h2->close();
}

// --- max_connections_per_user ---------------------------------------------------------

TEST(SshServerCaps, MaxConnectionsPerUser) {
    EXPECT_EQ(net::ssh::server().max_connections_per_user, 100u);
    net::ssh::server srv = echo_server();
    srv.max_connections_per_user = 2;
    tracked_ptr reported = make_tracked<std::atomic<int>>(0);
    srv.on_error = [reported](const sgcl::string&) { reported->fetch_add(1); };
    Serving s(srv, "127.0.0.1:0");
    auto c1 = net::ssh::client::connect(s.address(), as("user"));
    ASSERT_TRUE(c1) << text(c1.error().message());
    auto c2 = net::ssh::client::connect(s.address(), as("user"));
    ASSERT_TRUE(c2) << text(c2.error().message());
    {
        // one past: its authentication answered by DISCONNECT, too many
        // connections, and the connection ended on both sides
        DescriptorCount fds;
        auto refused = net::ssh::client::connect(s.address(), as("user"));
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), net::errc::ssh_disconnected);
        const std::string m(refused.error().message().as_string_view());
        EXPECT_NE(m.find("too many connections of the user"), std::string::npos) << m;
        EXPECT_TRUE(fds.back());
    }
    // no authentication failure, nothing for on_error
    EXPECT_EQ(reported->load(), 0);
    // another user is let in
    auto other = net::ssh::client::connect(s.address(), as("other"));
    ASSERT_TRUE(other) << text(other.error().message());
    EXPECT_TRUE(other->run(sgcl::string("x")));
    // a close frees the user's place: the user's next connection is let
    // in once the server has seen the close. The one let in is kept and
    // closed, never dropped open, so that its socket and its session on the
    // server do not outlive the test (RULES §14 pitfall 17; DESIGN 1146):
    // the three connections open here (c1, c2, other), both their ends in
    // this process, give back their six descriptors, and the one let in
    // leaves none
    const int open_before = open_descriptors();
    EXPECT_TRUE(c1->close());
    optional<net::ssh::client> c3;
    EXPECT_TRUE(test_wait::eventually([&] {
        auto t = net::ssh::client::connect(s.address(), as("user"));
        if (t) {
            c3 = *t;
        }
        return bool(t);
    }));
    ASSERT_TRUE(c3);
    EXPECT_TRUE(c3->close());
    EXPECT_TRUE(c2->close());
    EXPECT_TRUE(other->close());
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() == open_before - 6; }))
        << "a connection of the test left open: " << open_descriptors() << " descriptors, " << open_before - 6 << " expected";
    // zero: no limit
    net::ssh::server any = echo_server();
    any.max_connections_per_user = 0;
    Serving a(any, "127.0.0.1:0");
    vector<net::ssh::client> clients;
    for (int i = 0; i < 3; ++i) {
        auto c = net::ssh::client::connect(a.address(), as("user"));
        ASSERT_TRUE(c) << text(c.error().message());
        clients.push_back(*c);
    }
    for (auto& c : clients) {
        EXPECT_TRUE(c.close());
    }
}

// The table of the users' places costs memory per distinct user name, its
// rows dropped when their counts go back to zero. Derived bound: a row is a
// node of the tree (libc++: three links and the colour, 32 bytes, then the
// std::string and the count, 32: one block of 64), a name past the
// string's inline 22 bytes one block of 32 (the names here are 24 bytes):
// 96 bytes a user, peak and allocated alike (nothing is copied as it grows)
TEST(SshServerCaps, TheUsersTableCostsMemoryPerUser) {
    auto names = [](size_t n) {
        std::vector<std::string> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            char b[32];
            std::snprintf(b, sizeof b, "user-%019zu", (i * 7919) % n);   // 24 bytes, out of order
            v.emplace_back(b);
        }
        return v;
    };
    EXPECT_MEMORY_LINEAR(names,
                         [](const std::vector<std::string>& v) {
                             tracked_ptr cfg = make_tracked<d::ServerSettings>();
                             cfg->max_connections_per_user = 100;
                             for (const auto& u : v) {
                                 EXPECT_TRUE(cfg->enter_user(u));
                             }
                             EXPECT_EQ(cfg->users.size(), v.size());
                             return cfg->users.size();
                         },
                         memory_linearity::Options{.peak_per_unit = 96, .allocated_per_unit = 96});
    // at the cap and past it; rows dropped at zero
    tracked_ptr cfg = make_tracked<d::ServerSettings>();
    cfg->max_connections_per_user = 2;
    EXPECT_TRUE(cfg->enter_user("a"));
    EXPECT_TRUE(cfg->enter_user("a"));
    EXPECT_FALSE(cfg->enter_user("a"));
    EXPECT_TRUE(cfg->enter_user("b"));
    cfg->leave_user("a");
    EXPECT_TRUE(cfg->enter_user("a"));
    cfg->leave_user("a");
    cfg->leave_user("a");
    cfg->leave_user("b");
    EXPECT_TRUE(cfg->users.empty());
}

// The work of the places tables grows as n log n with n distinct keys
// (DESIGN 1056, review D1: the sorted vectors of the package moved O(rows)
// elements an entry and a leave, 16 times the work at 4 times the keys).
// The tables of ServerSettings are PlaceTable's (asserted below); a key of
// the test's own counts what a table does with its keys (comparisons,
// copies, moves). n keys entered with the cap at zero, in descending order
// (each the least so far: a sorted vector's worst case) and scattered (a
// permutation), a second place of each, one refused past a cap of two,
// then every place given back in ascending order: the work at 4n against
// n bounded by 1.25 x 4 x log2(4n) / log2(n) = 6.0 at n = 1000, a tree's
// ratio with a margin (printed: 4.81 descending, 4.68 scattered), where
// the vectors' is 15.54 and 15.43 (about n^2 / 2 moves in each pass)
namespace {
    struct CountedKey {
        static inline size_t work = 0;   // reset by each count
        uint64_t v = 0;

        explicit CountedKey(uint64_t x) noexcept
        : v(x) {
        }

        CountedKey(const CountedKey& o) noexcept
        : v(o.v) {
            ++work;
        }

        CountedKey(CountedKey&& o) noexcept
        : v(o.v) {
            ++work;
        }

        CountedKey& operator=(const CountedKey& o) noexcept {
            v = o.v;
            ++work;
            return *this;
        }

        CountedKey& operator=(CountedKey&& o) noexcept {
            v = o.v;
            ++work;
            return *this;
        }

        friend bool operator<(const CountedKey& a, const CountedKey& b) noexcept {
            ++work;
            return a.v < b.v;
        }

        friend bool operator==(const CountedKey& a, const CountedKey& b) noexcept {
            ++work;
            return a.v == b.v;
        }
    };

    // 10.0.x.y, the address number i
    net::ip_address v4_of(int i) {
        return net::ip_address::v4(10, 0, uint8_t(i >> 8), uint8_t(i));
    }

    // The key entered k-th of n: descending, or scattered (7919 is a prime
    // dividing neither n nor 4n here, so k -> 7919 k mod n is a permutation)
    uint64_t key_of(size_t k, size_t n, bool scattered) {
        return scattered ? uint64_t(k * 7919 % n) : uint64_t(n - 1 - k);
    }

    size_t places_work(size_t n, bool scattered) {
        d::PlaceTable<CountedKey> t;
        CountedKey::work = 0;
        for (size_t k = 0; k < n; ++k) {
            EXPECT_TRUE(t.enter(CountedKey(key_of(k, n, scattered)), 0));
        }
        for (size_t k = 0; k < n; ++k) {
            EXPECT_TRUE(t.enter(CountedKey(key_of(k, n, scattered)), 2));
        }
        EXPECT_FALSE(t.enter(CountedKey(0), 2));
        EXPECT_EQ(t.size(), n);
        for (size_t i = 0; i < n; ++i) {
            t.leave(CountedKey(i));
            t.leave(CountedKey(i));
        }
        EXPECT_TRUE(t.empty());
        return CountedKey::work;
    }
}

TEST(SshServerCaps, ThePlacesTablesCostLogarithmicWorkAnEntry) {
    static_assert(std::is_same_v<decltype(d::ServerSettings::users), d::PlaceTable<std::string>>);
    static_assert(std::is_same_v<decltype(d::ServerSettings::addresses), d::PlaceTable<net::ip_address>>);
    constexpr size_t n = 1000;
    const double bound = 1.25 * 4 * std::log2(4.0 * n) / std::log2(double(n));
    for (bool scattered : {false, true}) {
        const size_t at_n = places_work(n, scattered);
        const size_t at_4n = places_work(4 * n, scattered);
        const double ratio = double(at_4n) / double(at_n);
        std::printf("places tables, %s keys: work %zu at %zu keys, %zu at %zu: ratio %.2f, bound %.2f\n", scattered ? "scattered" : "descending", at_n, n, at_4n,
                    4 * n, ratio, bound);
        EXPECT_LE(ratio, bound) << (scattered ? "scattered" : "descending") << " keys";
    }
    // the tables of a serve() through their entries: 4n distinct keys,
    // descending, entered with a cap of one and given back, the rows gone
    tracked_ptr cfg = make_tracked<d::ServerSettings>();
    cfg->max_connections_per_user = 1;
    cfg->max_startups_per_address = 1;
    for (int i = 4 * int(n); i-- > 0;) {
        EXPECT_TRUE(cfg->enter_user("user-" + std::to_string(i)));
        EXPECT_TRUE(cfg->enter_address(v4_of(i)));
    }
    EXPECT_FALSE(cfg->enter_user("user-0"));
    EXPECT_FALSE(cfg->enter_address(v4_of(0)));
    EXPECT_EQ(cfg->users.size(), 4 * n);
    EXPECT_EQ(cfg->addresses.size(), 4 * n);
    for (int i = 0; i < 4 * int(n); ++i) {
        cfg->leave_user("user-" + std::to_string(i));
        cfg->leave_address(v4_of(i));
    }
    EXPECT_TRUE(cfg->users.empty());
    EXPECT_TRUE(cfg->addresses.empty());
}

// --- max_startups_per_address ----------------------------------------------------------

// One serve() on both stacks ("[::]:0"): 127.0.0.1 (as the IPv4-mapped
// address) and ::1 are two addresses of one table
TEST(SshServerCaps, MaxStartupsPerAddress) {
    EXPECT_EQ(net::ssh::server().max_startups_per_address, 10u);
    net::ssh::server srv = echo_server();
    srv.max_startups = 64;
    Serving s(srv, "[::]:0");
    const net::endpoint v6(ip("::1"), s.at.port());
    vector<net::connection> in_progress;
    for (int i = 0; i < 10; ++i) {
        auto h = held(s.v4());
        ASSERT_TRUE(h) << i;
        in_progress.push_back(*h);
    }
    {
        // the 11th from the address: closed at once, before the version line
        DescriptorCount fds;
        refused(s.v4());
        EXPECT_TRUE(fds.back());
    }
    // another address is let in
    EXPECT_TRUE(admitted(v6));
    // a handshake's end frees its address's place
    (void)in_progress[0].close();
    EXPECT_TRUE(test_wait::eventually([&] { return admitted(s.v4()); }));
    // an authenticated connection holds none: its place goes with its
    // authentication
    for (size_t i = 1; i < in_progress.size(); ++i) {
        (void)in_progress[i].close();
    }
    vector<net::ssh::client> clients;
    for (int i = 0; i < 11; ++i) {
        auto c = net::ssh::client::connect(s.address(), client_options());
        for (const auto end = std::chrono::steady_clock::now() + test_wait::hang_net(); !c && std::chrono::steady_clock::now() < end;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));   // a closed handshake's place given back a moment later
            c = net::ssh::client::connect(s.address(), client_options());
        }
        ASSERT_TRUE(c) << i << ": " << text(c.error().message());
        clients.push_back(*c);
    }
    for (auto& c : clients) {
        EXPECT_TRUE(c.close());
    }
    // zero: no limit
    net::ssh::server any = echo_server();
    any.max_startups_per_address = 0;
    Serving a(any, "127.0.0.1:0");
    vector<net::connection> many;
    for (int i = 0; i < 11; ++i) {
        auto h = held(a.v4());
        ASSERT_TRUE(h) << i;
        many.push_back(*h);
    }
    EXPECT_TRUE(admitted(a.v4()));
    for (auto& h : many) {
        (void)h.close();
    }
}

namespace {
    // A listener of the program's over two TCP listeners, one of IPv4 and
    // one of both stacks, whose accept gives the connections of either; those
    // of the second report their peer in the IPv4-mapped form
    // (::ffff:127.0.0.1). The library's sockets report an IPv4 peer of a
    // listener of both stacks unmapped already (src/net/detail/sockaddr.h,
    // from_sockaddr), and so does the PROXY protocol's header: the mapped form
    // comes only from a transport of another kind (a simulated host given such
    // an address, a channel's originator text, a program's transport), which
    // the test stands for by setting the peer of the accepted socket. The
    // listener's base is the library's (src/net/connection_state.h), as
    // tls::listen's is
    class Merged final : public net::detail::ListenerImpl {
    public:
        net::listener v4 = value_of(net::tcp::listen(sgcl::string("127.0.0.1:0")));
        net::listener dual = value_of(net::tcp::listen(sgcl::string("[::]:0")));
        async::channel<net::connection> ready{16};

        static async::task<> pump(tracked_ptr<Merged> self, net::listener from, bool mapped) {
            for (;;) {
                auto c = co_await from.async_accept();
                if (!c) {
                    break;
                }
                if (mapped) {
                    auto* socket = dynamic_cast<net::detail::SocketConn*>(&net::detail::ConnectionAccess::impl(*c));
                    if (socket) {
                        const net::endpoint peer = c->remote_endpoint();
                        socket->set_remote(net::endpoint(ip(("::ffff:" + std::string(peer.address().to_string().as_string_view())).c_str()), peer.port()));
                    }
                }
                if (!co_await self->ready.send(*c)) {
                    (void)c->close();
                    break;
                }
            }
        }

        expected<net::connection, io::error> _block_accept() override {
            auto c = ready.receive().wait();
            if (!c) {
                return unexpected(io::error(io::errc::closed, "accept", describe()));
            }
            return *c;
        }

        async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
            auto c = co_await ready.receive();
            if (!c) {
                co_return unexpected(io::error(io::errc::closed, "accept", describe()));
            }
            co_return *c;
        }

        expected<void, io::error> close() noexcept override {
            (void)v4.close();
            (void)dual.close();
            ready.close();
            while (auto c = ready.try_receive()) {
                (void)c->close();
            }
            return {};
        }

        bool is_closed() const noexcept override {
            return v4.is_closed();
        }

        net::endpoint local_endpoint() const noexcept override {
            return v4.local_endpoint();
        }

        sgcl::string path() const noexcept override {
            return sgcl::string();
        }

        sgcl::string describe() const noexcept override {
            return sgcl::string("merged");
        }
    };
}

// The address unmapped (DESIGN 1077), as tls::listen's (DESIGN 1073) and
// the mail servers' (DESIGN 1044): one serve() over a listener whose
// connections from 127.0.0.1 report it as 127.0.0.1 and as ::ffff:127.0.0.1
// (Merged): with a share of one, the second connection of the client is
// refused in either order, the two forms being one row of the table. Before,
// they were two rows, and the second was let in
TEST(SshServerCaps, AnIPv4MappedAddressSharesItsIPv4Places) {
    for (bool mapped_first : {false, true}) {
        net::ssh::server srv = echo_server();
        srv.max_startups_per_address = 1;
        tracked_ptr<Merged> m = make_tracked<Merged>();
        async::go(Merged::pump(m, m->v4, false));
        async::go(Merged::pump(m, m->dual, true));
        async::go(serve_task(srv, net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(m))));
        const net::endpoint plain(ip("127.0.0.1"), m->v4.local_endpoint().port());
        const net::endpoint mapped(ip("127.0.0.1"), m->dual.local_endpoint().port());   // reported as ::ffff:127.0.0.1
        auto first = held(mapped_first ? mapped : plain);
        ASSERT_TRUE(first) << mapped_first;
        EXPECT_EQ(first->remote_endpoint().port(), (mapped_first ? mapped : plain).port());   // the listener meant
        refused(mapped_first ? plain : mapped);
        (void)first->close();
        // its handshake's end frees the client's one place, whichever form comes next
        EXPECT_TRUE(test_wait::eventually([&] { return admitted(mapped_first ? plain : mapped); })) << mapped_first;
        srv.close();
        (void)m->close();
    }
}

// --- a hook of the program's that throws (DESIGN 1144, 1244) ----------------------

namespace {
    using hook_throw::kind;

    // The server's shutdown ends: every connection's task has ended (a net
    // of 30 s, RULES tests under load)
    bool shut_down(const net::ssh::server& srv) {
        return async::with_timeout(srv.async_shutdown(), 30 * second).wait().has_value();
    }
}

// check_public_key throwing during the login, both kinds, more logins than
// max_connections (1): each client reads SSH_MSG_DISCONNECT, by application
// ("internal error"), the connection's places are given back, on_error is
// told once a login, and a user the hook takes then logs in; on_unhandled
// hears nothing and the shutdown ends. Before, the exception went on to
// on_unhandled, whose default handler ends the process (DESIGN 1244); before
// DESIGN 1144 the place of max_connections stayed taken
TEST(SshServerCaps, AThrowingLoginHookEndsThatConnectionAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    net::ssh::server srv = echo_server();
    srv.max_connections = 1;
    srv.check_public_key = [](const sgcl::string& user, const net::ssh::public_key&) -> bool {
        if (user.as_string_view() == "boom0") {
            hook_throw::raise(kind::standard);
        }
        if (user.as_string_view() == "boom1") {
            hook_throw::raise(kind::other);
        }
        return true;
    };
    srv.on_error = hook_throw::sink(log);
    Serving s(srv, "127.0.0.1:0");
    for (int i = 0; i < 4; ++i) {
        const kind k = hook_throw::kinds[i % 2];
        const char* user = i % 2 == 0 ? "boom0" : "boom1";
        // a try the server refuses (the place of the one before not yet
        // given back) is tried again; one it serves reaches the hook
        std::string last;
        EXPECT_TRUE(test_wait::eventually([&] {
            auto c = net::ssh::client::connect(s.address(), as(user));
            EXPECT_FALSE(c) << i;
            if (!c) {
                last = text(c.error().message());
            }
            return log->size() >= size_t(i + 1);
        })) << i;
        EXPECT_NE(last.find("(internal error)"), std::string::npos) << last;
        EXPECT_EQ(log->size(), size_t(i + 1));
        EXPECT_TRUE(hook_throw::told(log->at(size_t(i)), k)) << log->at(size_t(i));
        EXPECT_NE(log->at(size_t(i)).find(": a login hook threw"), std::string::npos) << log->at(size_t(i));
    }
    optional<net::ssh::client> good;
    EXPECT_TRUE(test_wait::eventually([&] {
        auto c = net::ssh::client::connect(s.address(), client_options());
        if (c) {
            good = *c;
        }
        return c.has_value();
    }));
    ASSERT_TRUE(good);
    auto r = good->run(sgcl::string("hi"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(text(r->out), "cmd=hi sub= in=");
    (void)good->close();
    EXPECT_EQ(log->size(), 4u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
    EXPECT_TRUE(shut_down(s.srv));
}

// allow_direct_tcpip throwing on a channel's open, both kinds: that open is
// refused (the client's dial fails), on_error is told once an open, and the
// connection goes on: a dial the hook allows then reaches an echo server; a
// second client is served after the first closes (max_connections 1). Before,
// the exception ended the connection and went on to on_unhandled (DESIGN
// 1144), whose default handler ends the process
TEST(SshServerCaps, AThrowingChannelHookRefusesThatOpenAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    EchoServer echo;
    net::ssh::server srv = echo_server();
    srv.max_connections = 1;
    // port 9 throws a std::exception, port 10 an int; any other is allowed
    srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t port) -> bool {
        if (port == 9) {
            hook_throw::raise(kind::standard);
        }
        if (port == 10) {
            hook_throw::raise(kind::other);
        }
        return true;
    };
    srv.on_error = hook_throw::sink(log);
    Serving s(srv, "127.0.0.1:0");
    const sgcl::string to_echo("127.0.0.1:" + std::to_string(echo.port));
    for (int round = 0; round < 2; ++round) {
        optional<net::ssh::client> c;
        EXPECT_TRUE(test_wait::eventually([&] {
            auto t = net::ssh::client::connect(s.address(), client_options());
            if (t) {
                c = *t;
            }
            return t.has_value();
        })) << round;
        ASSERT_TRUE(c) << round;
        for (int i = 0; i < 2; ++i) {
            const size_t n = size_t(round * 2 + i);
            // the dial's answer (its failure) comes: the 30 s a net, so that
            // a dial that waits for good fails here and does not hang
            auto d = async::with_timeout(c->async_dial(sgcl::string(i == 0 ? "127.0.0.1:9" : "127.0.0.1:10")), 30 * second).wait();
            ASSERT_TRUE(d) << n << ": the dial waited past 30 s";
            EXPECT_FALSE(*d) << n;
            ASSERT_TRUE(test_wait::eventually([&] { return log->size() == n + 1; })) << n;
            EXPECT_TRUE(hook_throw::told(log->at(n), hook_throw::kinds[i])) << log->at(n);
            EXPECT_NE(log->at(n).find(": allow_direct_tcpip threw"), std::string::npos) << log->at(n);
        }
        auto conn = c->dial(to_echo);
        ASSERT_TRUE(conn) << round << ": " << text(conn.error().message());
        EXPECT_EQ(round_trip(*conn, "after the throws"), "after the throws");
        (void)conn->close();
        (void)c->close();
    }
    EXPECT_EQ(log->size(), 4u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
    EXPECT_TRUE(shut_down(s.srv));
}
