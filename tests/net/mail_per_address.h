//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The share of one peer address in the connections of the mail servers
// (max_connections_per_address, DESIGN 1044), the same tests for smtp,
// pop3 and imap: each program gives its server's side (Side: the server,
// its access to the shared state, its greeting and its refusal) and runs
// the bodies below. A client is the connection's remote address without
// its port: 127.0.0.1 and ::1 are two clients (the loopback of this
// machine has no 127.0.0.2), each server serving a listener of each.
#pragma once

#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <cstdio>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mail_per_address {
    using namespace sgcl;
    using namespace std::chrono_literals;

    // A client of raw lines; its deadline of 30 s a net for a server that
    // never answers (RULES, tests under load), not a measure
    struct Peer {
        net::connection c;
        std::string buf;

        explicit Peer(const sgcl::string& address) {
            auto conn = net::tcp::connect(address);
            EXPECT_TRUE(conn) << address.as_string_view();
            if (conn) {
                c = *conn;
                c.set_deadline(sgcl::clock::now() + 30s);
            }
        }

        explicit Peer(const net::connection& conn)
        : c(conn) {
            c.set_deadline(sgcl::clock::now() + 30s);
        }

        // One line without its CRLF; "EOF" at the end
        std::string line() {
            for (;;) {
                const size_t nl = buf.find("\r\n");
                if (nl != std::string::npos) {
                    std::string l = buf.substr(0, nl);
                    buf.erase(0, nl + 2);
                    return l;
                }
                char tmp[1024];
                auto r = c.read(span<byte>(reinterpret_cast<byte*>(tmp), sizeof tmp));
                if (!r || *r == 0) {
                    return "EOF";
                }
                buf.append(tmp, *r);
            }
        }

        void send(std::string_view s) {
            EXPECT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
        }

        void close() {
            (void)c.close();
        }
    };

    template<class Side>
    bool greeted(const std::string& line) {
        return line.rfind(Side::greeting, 0) == 0;
    }

    // The places an address holds in the server's table, read under its lock
    template<class Side>
    uint32_t places(const typename Side::server& s, const net::ip_address& a) {
        auto& impl = *Side::access::impl(s);
        std::lock_guard<std::mutex> g(impl.lock);
        auto at = impl.addresses.rows.find(a);
        return at == impl.addresses.rows.end() ? 0 : at->second;
    }

    // The addresses the table holds a row of
    template<class Side>
    size_t rows(const typename Side::server& s) {
        auto& impl = *Side::access::impl(s);
        std::lock_guard<std::mutex> g(impl.lock);
        return impl.addresses.size();
    }

    // A server on 127.0.0.1 and ::1 for as long as the object lives (on
    // the test's stack); its fields set by the test before start()
    template<class Side>
    struct Running {
        typename Side::server srv;
        net::listener l4;
        net::listener l6;
        async::task<expected<void, io::error>> serving4;
        async::task<expected<void, io::error>> serving6;
        bool started = false;

        void start() {
            l4 = net::tcp::listen("127.0.0.1:0").value();
            l6 = net::tcp::listen("[::1]:0").value();
            serving4 = async::spawn(srv.async_serve(l4));
            serving6 = async::spawn(srv.async_serve(l6));
            started = true;
        }

        sgcl::string at4() const {
            return l4.local_endpoint().to_string();
        }

        sgcl::string at6() const {
            return l6.local_endpoint().to_string();
        }

        // Every listener and connection closed, and every session ended:
        // the shutdown after the close waits for them (pitfall 17)
        void stop() {
            if (started) {
                started = false;
                srv.close();
                (void)serving4.wait();
                (void)serving6.wait();
                srv.shutdown();
            }
        }

        ~Running() {
            stop();
        }
    };

    // Two places of 127.0.0.1 taken, the third connection of the address
    // refused with the server's answer and closed, its place never
    // counted, while ::1, another client, is greeted; once one of the two
    // ends, its place is given back and the address is greeted again
    template<class Side>
    void the_share_of_one_address() {
        const net::ip_address v4 = net::ip_address::loopback_v4();
        const net::ip_address v6 = net::ip_address::loopback_v6();
        Running<Side> r;
        r.srv.max_connections_per_address = 2;
        ASSERT_EQ(r.srv.max_connections, 1000u);
        r.start();
        Peer a(r.at4());
        EXPECT_TRUE(greeted<Side>(a.line()));
        Peer b(r.at4());
        EXPECT_TRUE(greeted<Side>(b.line()));   // at the share
        EXPECT_EQ(places<Side>(r.srv, v4), 2u);
        Peer c(r.at4());
        EXPECT_EQ(c.line(), Side::refusal);   // one past it
        EXPECT_EQ(c.line(), "EOF");
        EXPECT_EQ(places<Side>(r.srv, v4), 2u);   // the refused one took no place
        Peer d(r.at6());
        EXPECT_TRUE(greeted<Side>(d.line()));   // another address has its own share
        EXPECT_EQ(places<Side>(r.srv, v6), 1u);
        EXPECT_EQ(rows<Side>(r.srv), 2u);
        a.close();
        // a's place is given back when its session ends, after the server
        // read the end (a net of 30 s)
        EXPECT_TRUE(test_wait::eventually([&] { return places<Side>(r.srv, v4) == 1; }));
        Peer e(r.at4());
        EXPECT_TRUE(greeted<Side>(e.line()));
        EXPECT_EQ(places<Side>(r.srv, v4), 2u);
        r.stop();
        EXPECT_EQ(rows<Side>(r.srv), 0u);
    }

    // Zero is no share, as max_connections reads zero: with both zero, 1001
    // connections of one address are greeted, and no address is counted
    template<class Side>
    void zero_is_no_share() {
        Running<Side> r;
        r.srv.max_connections = 0;
        r.srv.max_connections_per_address = 0;
        r.start();
        {
            sgcl::vector<Peer> open;   // managed: a Peer holds a connection's word
            open.reserve(1001);
            for (size_t i = 0; i < 1001; ++i) {
                open.emplace_back(r.at4());
                ASSERT_TRUE(greeted<Side>(open.back().line())) << i;
            }
            EXPECT_EQ(rows<Side>(r.srv), 0u);
        }
        r.stop();
    }

    // The server's limit is checked first and wins: with max_connections
    // 2 and a share of 100, the third connection is refused, and the
    // address holds the two places of the sessions served
    template<class Side>
    void the_server_limit_comes_first() {
        const net::ip_address v4 = net::ip_address::loopback_v4();
        Running<Side> r;
        r.srv.max_connections = 2;
        ASSERT_EQ(r.srv.max_connections_per_address, 100u);
        r.start();
        Peer a(r.at4());
        EXPECT_TRUE(greeted<Side>(a.line()));
        Peer b(r.at6());
        EXPECT_TRUE(greeted<Side>(b.line()));
        Peer c(r.at4());
        EXPECT_EQ(c.line(), Side::refusal);
        EXPECT_EQ(c.line(), "EOF");
        EXPECT_EQ(places<Side>(r.srv, v4), 1u);   // c was never counted
        EXPECT_EQ(rows<Side>(r.srv), 2u);
        r.stop();
        EXPECT_EQ(rows<Side>(r.srv), 0u);
    }

    // close() with sessions at work: each ends, and the table holds
    // nothing once they have (the shutdown after the close waits for them)
    template<class Side>
    void close_empties_the_table() {
        Running<Side> r;
        r.start();
        Peer a(r.at4());
        Peer b(r.at4());
        Peer d(r.at6());
        EXPECT_TRUE(greeted<Side>(a.line()));
        EXPECT_TRUE(greeted<Side>(b.line()));
        EXPECT_TRUE(greeted<Side>(d.line()));
        EXPECT_EQ(rows<Side>(r.srv), 2u);
        r.srv.close();
        EXPECT_EQ(a.line(), "EOF");
        EXPECT_EQ(b.line(), "EOF");
        EXPECT_EQ(d.line(), "EOF");
        r.stop();
        EXPECT_EQ(rows<Side>(r.srv), 0u);
    }

    // close() reaching a session at its look at the shutdown, the race
    // behind a red of CloseEmptiesTheTable in a repeated pass (2026-12-15,
    // DESIGN 1665): close() stores its flags, then closes the listeners and
    // the connections; a session that had written its greeting and came to
    // its look in between saw the shutdown's flag and wrote the answer of a
    // shutdown ("421 4.3.2 Service shutting down", "-ERR [SYS/TEMP] Server
    // shutting down", "* BYE") before close() closed its connection, where
    // close() ends the sessions at once, without a word (its page). The
    // server's two hooks fix the order: the session's look hook holds it at
    // its look until close() has stored its flags; close()'s hook, called
    // then, before close() closes anything, reads the client's next line,
    // which only the session's own end ("EOF") may give
    namespace close_look {
        // Plain flags: the hooks are plain function pointers; reset by the
        // test before it starts (pitfall 19)
        inline std::atomic<bool> armed{false};
        inline std::atomic<bool> at_look{false};
        inline std::atomic<bool> closing{false};
        inline Peer* peer = nullptr;   // the test's client, read by close()'s hook on the test's thread
        inline std::string seen;

        inline void reset() {
            armed = false;
            at_look = false;
            closing = false;
            peer = nullptr;
            seen.clear();
        }

        // The session's look hook, on its worker: once armed, held until
        // close() has stored its flags
        inline void look() {
            if (!armed.exchange(false)) {
                return;
            }
            at_look = true;
            const auto limit = sgcl::clock::now() + 30s;   // a net for a close() that never comes, not a measure
            while (!closing && sgcl::clock::now() < limit) {
                std::this_thread::yield();
            }
        }

        // close()'s hook: its flags stored, nothing closed yet
        inline void closed_flags() {
            closing = true;
            seen = peer ? peer->line() : std::string("no client");
        }

        inline bool wait_at_look() {
            const auto limit = sgcl::clock::now() + 30s;   // a net for a session that never comes to its look, not a measure
            while (!at_look && sgcl::clock::now() < limit) {
                std::this_thread::sleep_for(1ms);
            }
            return at_look;
        }

        // Both hooks taken back however the test ends (pitfall 17)
        template<class Side>
        struct Hooks {
            Hooks() {
                reset();
                Side::look_hook().store(&look);
            }

            ~Hooks() {
                Side::closing_hook().store(nullptr);
                Side::look_hook().store(nullptr);
                reset();
            }
        };
    }

    template<class Side>
    void close_ends_a_session_at_its_look_without_a_word() {
        close_look::Hooks<Side> hooks;
        Running<Side> r;
        r.start();
        close_look::armed = true;
        Peer a(r.at4());
        EXPECT_TRUE(greeted<Side>(a.line()));
        Side::to_look(a);   // the session's next look: after its greeting, or after a command
        ASSERT_TRUE(close_look::wait_at_look());
        close_look::peer = &a;
        Side::closing_hook().store(&close_look::closed_flags);
        r.srv.close();
        EXPECT_TRUE(close_look::closing.load());
        EXPECT_EQ(close_look::seen, "EOF");
        EXPECT_EQ(a.line(), "EOF");
        r.stop();
        EXPECT_EQ(rows<Side>(r.srv), 0u);
    }

    // A moved-from server: the server has no move of its own, a move
    // copies it, so the moved-from one keeps its fields and the state it
    // shares with the copy, and serves with its share
    template<class Side>
    void a_moved_from_server_keeps_its_share() {
        const net::ip_address v4 = net::ip_address::loopback_v4();
        Running<Side> r;
        r.srv.max_connections_per_address = 1;
        typename Side::server moved(std::move(r.srv));
        EXPECT_EQ(r.srv.max_connections_per_address, 1u);
        EXPECT_EQ(moved.max_connections_per_address, 1u);
        EXPECT_EQ(Side::access::impl(r.srv), Side::access::impl(moved));
        r.start();   // the moved-from server serves
        Peer a(r.at4());
        EXPECT_TRUE(greeted<Side>(a.line()));
        Peer b(r.at4());
        EXPECT_EQ(b.line(), Side::refusal);
        EXPECT_EQ(places<Side>(moved, v4), 1u);   // one table for both
        r.stop();
    }

    // Both limits at 1: the first connection served, a second of the same
    // address and one of another address both refused by the server's
    // limit, checked first (the share at 1 decides in
    // a_moved_from_server_keeps_its_share); once the first ends, both counts
    // are down and a connection of either address is greeted
    template<class Side>
    void both_limits_at_one() {
        const net::ip_address v4 = net::ip_address::loopback_v4();
        Running<Side> r;
        r.srv.max_connections = 1;
        r.srv.max_connections_per_address = 1;
        r.start();
        Peer a(r.at4());
        EXPECT_TRUE(greeted<Side>(a.line()));
        Peer b(r.at4());
        EXPECT_EQ(b.line(), Side::refusal);
        Peer c(r.at6());
        EXPECT_EQ(c.line(), Side::refusal);
        EXPECT_EQ(places<Side>(r.srv, v4), 1u);
        EXPECT_EQ(rows<Side>(r.srv), 1u);
        a.close();
        EXPECT_TRUE(test_wait::eventually([&] { return rows<Side>(r.srv) == 0 && Side::access::impl(r.srv)->active.load() == 0; }));
        Peer d(r.at6());
        EXPECT_TRUE(greeted<Side>(d.line()));
        r.stop();
    }

    // The default, 100, holds: a hundred connections of one address
    // greeted, the next refused, one of another address greeted
    template<class Side>
    void the_default_share_holds() {
        Running<Side> r;
        ASSERT_EQ(r.srv.max_connections_per_address, 100u);
        r.start();
        {
            sgcl::vector<Peer> open;   // managed: a Peer holds a connection's word
            open.reserve(101);
            for (size_t i = 0; i < 100; ++i) {
                open.emplace_back(r.at4());
                ASSERT_TRUE(greeted<Side>(open.back().line())) << i;
            }
            open.emplace_back(r.at4());
            EXPECT_EQ(open.back().line(), Side::refusal);
            Peer other(r.at6());
            EXPECT_TRUE(greeted<Side>(other.line()));
            EXPECT_EQ(places<Side>(r.srv, net::ip_address::loopback_v4()), 100u);
        }
        r.stop();
    }

    // A connection without an IP address (a Unix socket's) counts in no
    // address: two of them greeted with a share of 1, the table empty
    template<class Side>
    void a_unix_socket_counts_in_no_address() {
        auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
        ASSERT_TRUE(dir);
        auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
        const sgcl::string path = io::path::join(*dir, "s");
        typename Side::server srv;
        srv.max_connections_per_address = 1;
        auto l = net::unix_domain::listen(path);
        ASSERT_TRUE(l) << l.error().message();
        auto serving = async::spawn(srv.async_serve(*l));
        {
            auto ca = net::unix_domain::connect(path);
            auto cb = net::unix_domain::connect(path);
            ASSERT_TRUE(ca);
            ASSERT_TRUE(cb);
            Peer a(*ca);
            Peer b(*cb);
            EXPECT_TRUE(greeted<Side>(a.line()));
            EXPECT_TRUE(greeted<Side>(b.line()));
            EXPECT_EQ(rows<Side>(srv), 0u);
        }
        srv.close();
        (void)serving.wait();
        srv.shutdown();
    }

    // The table's memory grows by a row per address with a place, nothing
    // else (DESIGN 1044). Derived bound: a row is a node of the tree
    // (libc++: three links, 24 bytes, and the colour, 1, then the address
    // and its count, aligned to 4: 32 and 4 from offset 28, 64 bytes, a
    // block of malloc's 16-byte quantum exactly), peak and allocated alike
    // (nothing copied as it grows). Printed: 64.0 B a row, peak and
    // allocated, at n = 1000 and 4000 for each of the three servers
    template<class Impl>
    void the_table_costs_a_row_per_address() {
        static_assert(sizeof(net::ip_address) == 32);
        auto addresses = [](size_t n) {
            std::vector<net::ip_address> v;   // plain: addresses hold no tracked word
            v.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                array<uint8_t, 16> b = {0x20, 0x01, 0x0d, 0xb8};
                const uint64_t k = (uint64_t(i) * 7919) % n;   // out of order
                for (int j = 0; j < 8; ++j) {
                    b[8 + j] = uint8_t(k >> (56 - 8 * j));
                }
                v.push_back(net::ip_address::v6(b));
            }
            return v;
        };
        const auto r = memory_linearity::measure(addresses,
                                                 [](const std::vector<net::ip_address>& v) {
                                                     tracked_ptr impl = make_tracked<Impl>();
                                                     for (const auto& a : v) {
                                                         EXPECT_TRUE(impl->enter_address(a, 100));
                                                     }
                                                     EXPECT_EQ(impl->addresses.size(), v.size());
                                                     return impl->addresses.size();
                                                 },
                                                 memory_linearity::Options{.peak_per_unit = 64, .allocated_per_unit = 64});
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("the addresses' table: %s", r.describe().c_str());
        EXPECT_TRUE(r.ok) << r.describe();
        // at the share and past it; a row dropped with its last place
        tracked_ptr impl = make_tracked<Impl>();
        const net::ip_address a = net::ip_address::loopback_v4();
        const net::ip_address b = net::ip_address::loopback_v6();
        EXPECT_TRUE(impl->enter_address(a, 2));
        EXPECT_TRUE(impl->enter_address(a, 2));
        EXPECT_FALSE(impl->enter_address(a, 2));
        EXPECT_TRUE(impl->enter_address(b, 2));
        impl->leave_address(a);
        EXPECT_TRUE(impl->enter_address(a, 2));
        impl->leave_address(a);
        impl->leave_address(a);
        impl->leave_address(b);
        EXPECT_TRUE(impl->addresses.empty());
    }
    // The exceptions on_unhandled's handler was given, counted by the test's
    // own handler (the bodies below install it and put the old one back)
    inline std::atomic<int> unhandled_seen = {0};

    inline void count_unhandled(std::exception_ptr) noexcept {
        unhandled_seen.fetch_add(1);
    }

    // A hook of the program's that throws inside a session (Side::arm sets
    // it, and an on_error that throws too; Side::provoke sends the lines that
    // call it and reads the answers) gives the session's place back (DESIGN
    // 1144): with a share of one, three connections of 127.0.0.1 one after
    // another are each greeted, and the shutdown ends. What the server lets
    // reach on_unhandled is Side::unhandled_per_throw a session. Before, the
    // place stayed taken, the second connection was refused, and the
    // shutdown waited for good for a session that had ended (the server is
    // then closed without its shutdown, so the old code fails, not hangs)
    template<class Side>
    void a_throwing_hook_gives_its_place_back() {
        const net::ip_address v4 = net::ip_address::loopback_v4();
        unhandled_seen.store(0);
        struct Restore {
            void (*h)(std::exception_ptr);
            ~Restore() {
                async::on_unhandled(h);
            }
        } restore{async::on_unhandled(&count_unhandled)};
        Running<Side> r;
        r.srv.max_connections_per_address = 1;
        Side::arm(r.srv);
        r.start();
        auto abandon = [&] {
            r.srv.close();
            (void)r.serving4.wait();
            (void)r.serving6.wait();
            r.started = false;
        };
        for (int i = 0; i < 3; ++i) {
            Peer a(r.at4());
            const std::string greeting = a.line();
            if (!greeted<Side>(greeting)) {
                ADD_FAILURE() << "connection " << i << ": " << greeting;
                abandon();
                return;
            }
            Side::provoke(a);
            a.close();
            if (!test_wait::eventually([&] { return places<Side>(r.srv, v4) == 0 && Side::access::impl(r.srv)->active.load() == 0; })) {
                ADD_FAILURE() << "connection " << i << ": its place kept";
                abandon();
                return;
            }
        }
        EXPECT_TRUE(test_wait::eventually([&] { return unhandled_seen.load() == 3 * Side::unhandled_per_throw; }));
        r.stop();
        EXPECT_EQ(rows<Side>(r.srv), 0u);
        EXPECT_EQ(unhandled_seen.load(), 3 * Side::unhandled_per_throw);
    }
}
