//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The DTLS listener's caps (DESIGN 1077): tls::config::max_handshakes, the
// handshakes a listener holds at once, and max_handshakes_per_address, the
// share of one peer address (without its port, an IPv4-mapped address as
// its IPv4 one), read as tls::listen reads them (DESIGN 1073). A peer takes
// a place only once its cookie proved its address: a hello without a cookie
// is answered statelessly whatever the caps, and a hello whose cookie
// checked past a cap is dropped unanswered, before the server's flight is
// made, nothing kept. A place is given back when its handshake ends:
// established, failed, timed out, replaced by its client starting again at
// the same address and port, or ended by the listener's close(). The peers
// are real clients behind relays of their own (one address and port at the
// listener each), whose hellos pass and the rest is held back until the
// test lets it on: a handshake the listener waits for (120 s), told from a
// refused one by the listener's counts (its handshakes in progress, the
// places of each address, the refused hellos) and by the listener's
// datagrams after the hello with the cookie (its flight), never by a time.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/common/text_bytes.h>
#include <tests/net/dtls/dtls_test.h>
#include <sgcl/async/async.h>
#include <src/net/dtls_state.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace {
    namespace dtls = sgcl::net::dtls;
    namespace tls = sgcl::net::tls;
    namespace dd = sgcl::net::dtls::detail;
    using namespace dtls_test;

    bool is_hello(const uint8_t* d, size_t n) {
        return n > 25 && d[0] == 22 && d[3] == 0 && d[4] == 0 && d[13] == 1;
    }

    // A peer that makes the cookie exchange and stalls: a client behind a relay of its own, whose socket connected
    // to the listener from `from` is the peer the listener sees. The client's hellos pass on; anything else it sends
    // is held back until open(); the listener's datagrams pass back. With `fails` the client's name is one the
    // certificate does not hold: it stops at the server's certificate and its alert waits among the held datagrams,
    // so that open() fails the handshake at the listener; else open() lets the handshake finish
    struct Staller {
        sgcl::net::udp::socket front;    // the client's server
        sgcl::net::udp::socket back;     // connected to the listener
        sgcl::net::udp::socket client;   // the client's own
        std::mutex m;                    // what follows
        sgcl::net::endpoint at;          // the client's address
        bool opened = false;
        size_t first_size = 0;
        bool cookie_sent = false;        // the client's hello with the cookie passed on (another size than the first)
        size_t answers = 0;              // the listener's datagrams after it: its flight
        std::vector<std::vector<uint8_t>> held;
        async::task<> up_task, down_task;
        async::task<sgcl::expected<dtls::connection, sgcl::io::error>> attempt;

        // The listener's flight came: the handshake holds a place
        bool served() {
            std::lock_guard<std::mutex> g(m);
            return answers > 0;
        }

        bool sent_cookie() {
            std::lock_guard<std::mutex> g(m);
            return cookie_sent;
        }

        // What was held back, sent on, and everything after it
        void open() {
            std::vector<std::vector<uint8_t>> out;
            {
                std::lock_guard<std::mutex> g(m);
                opened = true;
                out.swap(held);
            }
            for (auto& d : out) {
                (void)back.send(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size()));
            }
        }

        bool stopped = false;

        void stop() {
            if (stopped) {
                return;
            }
            stopped = true;
            (void)client.close();
            (void)front.close();
            (void)back.close();
            (void)attempt.wait();
            up_task.wait();
            down_task.wait();
        }
    };

    async::task<> staller_up(sgcl::tracked_ptr<Staller> s) {
        sgcl::vector<byte> buf(65536);
        for (;;) {
            auto d = co_await s->front.async_receive_from(buf.as_slice());
            if (!d) {
                if (s->front.is_closed()) {
                    break;
                }
                continue;
            }
            const auto* b = reinterpret_cast<const uint8_t*>(buf.data());
            bool pass = true;
            {
                std::lock_guard<std::mutex> g(s->m);
                s->at = d->from;
                if (is_hello(b, d->size)) {
                    if (s->first_size == 0) {
                        s->first_size = d->size;
                    } else if (d->size != s->first_size) {
                        s->cookie_sent = true;
                    }
                } else if (!s->opened) {
                    s->held.emplace_back(b, b + d->size);
                    pass = false;
                }
            }
            if (pass) {
                (void)co_await s->back.async_send(kept_bytes(span<const byte>(buf.data(), d->size)));
            }
        }
    }

    async::task<> staller_down(sgcl::tracked_ptr<Staller> s) {
        sgcl::vector<byte> buf(65536);
        for (;;) {
            auto n = co_await s->back.async_receive(buf.as_slice());
            if (!n) {
                if (s->back.is_closed()) {
                    break;
                }
                continue;
            }
            sgcl::net::endpoint to;
            {
                std::lock_guard<std::mutex> g(s->m);
                to = s->at;
                s->answers += s->cookie_sent;
            }
            (void)co_await s->front.async_send_to(kept_bytes(span<const byte>(buf.data(), *n)), to);
        }
    }

    // A staller of `v` to the listener from `from` ("127.0.0.1" or "::1")
    sgcl::tracked_ptr<Staller> stall(const dtls::listener& l, const char* from, tls::version v, bool fails) {
        sgcl::tracked_ptr<Staller> s = make_tracked<Staller>();
        s->front = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        s->back = sgcl::net::udp::connect(sgcl::net::endpoint(sgcl::net::ip_address(from), l.local_endpoint().port()).to_string()).value();
        s->client = sgcl::net::udp::connect(s->front.local_endpoint().to_string()).value();
        s->up_task = async::spawn(staller_up(s));
        s->down_task = async::spawn(staller_down(s));
        auto cc = client();
        cc.min_version = cc.max_version = v;
        if (fails) {
            cc.server_name = sgcl::string("wrong.invalid");
        }
        dtls::options o;
        o.handshake_timeout = 120 * second;   // ended by stop() (its socket closed), never by the time
        s->attempt = async::spawn(dtls::async_client(s->client, cc, o));
        return s;
    }

    struct Counts {
        size_t handshaking = 0;
        size_t addresses = 0;
        size_t peers = 0;
    };

    Counts counts(const dtls::listener& l) {
        const auto& st = dd::DtlsAccess::state(l);
        std::lock_guard<std::mutex> g(st->lock);
        return Counts{st->handshaking, st->addresses.size(), st->peers.size()};
    }

    size_t places_of(const dtls::listener& l, const char* a) {
        const auto& st = dd::DtlsAccess::state(l);
        std::lock_guard<std::mutex> g(st->lock);
        auto at = st->addresses.rows.find(sgcl::net::ip_address(a));
        return at == st->addresses.rows.end() ? 0 : at->second;
    }

    uint64_t refused(const dtls::listener& l) {
        return dd::DtlsAccess::state(l)->refused.load();
    }

    // The staller's hello with the cookie judged: let in (the listener's flight came back) or refused (counted, and
    // nothing came back after it); the net is the hang net (30 s), never a measure
    bool let_in(Staller& s) {
        return test_wait::eventually([&] { return s.served(); });
    }

    // The staller is stopped after the verdict: its client would send the hello again every second and take the
    // next place freed (each copy queued at the listener before a later datagram is read before it)
    void expect_refused(const dtls::listener& l, Staller& s, uint64_t before) {
        EXPECT_TRUE(test_wait::eventually([&] { return refused(l) > before || s.served(); }));
        EXPECT_GT(refused(l), before);
        EXPECT_TRUE(s.sent_cookie());
        EXPECT_FALSE(s.served()) << "the listener's flight came: the hello was let in";
        s.stop();
    }

    dtls::listener listening(uint32_t max, uint32_t per_address, const char* address = "127.0.0.1:0", duration timeout = 120 * second) {
        auto c = server();
        c.max_handshakes = max;
        c.max_handshakes_per_address = per_address;
        dtls::options o;
        o.handshake_timeout = timeout;
        return value_of(dtls::listen(sgcl::string(address), c, o));
    }

    void stop_all(sgcl::vector<sgcl::tracked_ptr<Staller>>& all) {
        for (auto& s : all) {
            s->stop();
        }
        all.clear();
    }

    const tls::version versions[] = {tls::version::tls13, tls::version::tls12};
}

// The defaults read by the public path: 1000 and 100, tls::listen's
TEST(DtlsListenerCaps, TheConfigsDefaults) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    const auto& st = dd::DtlsAccess::state(*l);
    EXPECT_EQ(st->max_handshakes, 1000u);
    EXPECT_EQ(st->max_handshakes_per_address, 100u);
    (void)l->close();
}

// max_handshakes at its limit, in both versions: three peers hold three places; the fourth's hello with the cookie is
// dropped unanswered (counted, no association, no place); once one of the three ends (its alert let on: its handshake
// fails), the next peer gets its place
TEST(DtlsListenerCaps, MaxHandshakesAtTheLimit) {
    for (auto v : versions) {
        dtls::listener l = listening(3, 0);
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        for (int i = 0; i < 3; ++i) {
            all.push_back(stall(l, "127.0.0.1", v, true));
            ASSERT_TRUE(let_in(*all.back())) << int(v) << " " << i;
        }
        EXPECT_EQ(counts(l).handshaking, 3u);
        const uint64_t before = refused(l);
        all.push_back(stall(l, "127.0.0.1", v, true));
        expect_refused(l, *all.back(), before);
        Counts c = counts(l);
        EXPECT_EQ(c.handshaking, 3u);
        EXPECT_EQ(c.peers, 3u);       // nothing kept of the refused peer
        EXPECT_EQ(c.addresses, 0u);   // the share zero: nothing counted per address
        all[0]->open();               // its alert reaches the listener: the handshake fails, its place given back
        ASSERT_TRUE(test_wait::eventually([&] { return counts(l).handshaking == 2; })) << int(v);
        all.push_back(stall(l, "127.0.0.1", v, true));
        EXPECT_TRUE(let_in(*all.back())) << int(v);
        EXPECT_EQ(counts(l).handshaking, 3u);
        stop_all(all);
        (void)l.close();
    }
}

// The share of one address on a listener of both stacks ("[::]:0"): 127.0.0.1, which reaches its socket as
// ::ffff:127.0.0.1, is counted as 127.0.0.1 (the library's sockets report it unmapped, and the listener unmaps the
// address it counts besides, as tls::listen does); past its two places it is refused while ::1 is let in; once one of
// its handshakes ends it is let in again
TEST(DtlsListenerCaps, MaxHandshakesPerAddress) {
    for (auto v : versions) {
        dtls::listener l = listening(64, 2, "[::]:0");
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        for (int i = 0; i < 2; ++i) {
            all.push_back(stall(l, "127.0.0.1", v, true));
            ASSERT_TRUE(let_in(*all.back())) << int(v) << " " << i;
        }
        EXPECT_EQ(places_of(l, "127.0.0.1"), 2u);
        EXPECT_EQ(places_of(l, "::ffff:127.0.0.1"), 0u);   // folded: one row for the client
        const uint64_t before = refused(l);
        all.push_back(stall(l, "127.0.0.1", v, true));
        expect_refused(l, *all.back(), before);
        all.push_back(stall(l, "::1", v, true));
        EXPECT_TRUE(let_in(*all.back())) << int(v);
        Counts c = counts(l);
        EXPECT_EQ(c.handshaking, 3u);
        EXPECT_EQ(c.addresses, 2u);
        EXPECT_EQ(places_of(l, "::1"), 1u);
        all[0]->open();
        ASSERT_TRUE(test_wait::eventually([&] { return places_of(l, "127.0.0.1") == 1; })) << int(v);
        all.push_back(stall(l, "127.0.0.1", v, true));
        EXPECT_TRUE(let_in(*all.back())) << int(v);
        EXPECT_EQ(places_of(l, "127.0.0.1"), 2u);
        stop_all(all);
        (void)l.close();
    }
}

// Zero is no limit: with both caps zero eight peers of one address all hold places and nothing is counted per
// address; with the total zero and a share of 2, the share still refuses the third of an address
TEST(DtlsListenerCaps, ZeroIsNoLimit) {
    {
        dtls::listener l = listening(0, 0);
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        for (int i = 0; i < 8; ++i) {
            all.push_back(stall(l, "127.0.0.1", tls::version::tls13, true));
            ASSERT_TRUE(let_in(*all.back())) << i;
        }
        Counts c = counts(l);
        EXPECT_EQ(c.handshaking, 8u);
        EXPECT_EQ(c.addresses, 0u);
        EXPECT_EQ(refused(l), 0u);
        stop_all(all);
        (void)l.close();
    }
    {
        dtls::listener l = listening(0, 2);
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        for (int i = 0; i < 2; ++i) {
            all.push_back(stall(l, "127.0.0.1", tls::version::tls13, true));
            ASSERT_TRUE(let_in(*all.back())) << i;
        }
        all.push_back(stall(l, "127.0.0.1", tls::version::tls13, true));
        expect_refused(l, *all.back(), 0);
        EXPECT_EQ(places_of(l, "127.0.0.1"), 2u);
        stop_all(all);
        (void)l.close();
    }
}

// The total is checked first: a hello it refuses takes no place of its address
TEST(DtlsListenerCaps, TheTotalFirst) {
    dtls::listener l = listening(2, 100);
    sgcl::vector<sgcl::tracked_ptr<Staller>> all;
    for (int i = 0; i < 2; ++i) {
        all.push_back(stall(l, "127.0.0.1", tls::version::tls12, true));
        ASSERT_TRUE(let_in(*all.back())) << i;
    }
    all.push_back(stall(l, "127.0.0.1", tls::version::tls12, true));
    expect_refused(l, *all.back(), 0);
    EXPECT_EQ(places_of(l, "127.0.0.1"), 2u);
    EXPECT_EQ(counts(l).addresses, 1u);
    stop_all(all);
    (void)l.close();
}

// The cookie comes before the place: with every place taken, first hellos without a cookie from twenty sockets (a
// spoofed source looks so: it never answers the cookie) are each answered statelessly, and take no place, make no
// row and are not counted as refused
TEST(DtlsListenerCaps, AHelloWithoutACookieTakesNoPlace) {
    for (auto v : versions) {
        dtls::listener l = listening(1, 1);
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        all.push_back(stall(l, "127.0.0.1", v, true));
        ASSERT_TRUE(let_in(*all.back())) << int(v);
        // a real first hello to copy
        auto capture = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
        ASSERT_TRUE(capture);
        auto cc = client();
        cc.min_version = cc.max_version = v;
        dtls::options o;
        o.handshake_timeout = 1 * second;
        auto attempt = async::spawn(dtls::async_connect(capture->local_endpoint().to_string(), cc, o));
        sgcl::vector<byte> hello(4096);
        auto got = capture->receive_from(hello.as_slice());
        ASSERT_TRUE(got);
        (void)attempt.wait();
        (void)capture->close();
        for (int i = 0; i < 20; ++i) {
            auto u = sgcl::net::udp::connect(l.local_endpoint().to_string());
            ASSERT_TRUE(u);
            ASSERT_TRUE(u->send(span<const byte>(hello.data(), got->size)));
            sgcl::vector<byte> buf(4096);
            u->set_read_deadline(sgcl::clock::now() + 30 * second);   // a net, not a measure
            auto n = u->receive(buf.as_slice());
            ASSERT_TRUE(n) << int(v) << " " << i;   // the stateless answer: a HelloVerifyRequest or HelloRetryRequest
            EXPECT_GT(*n, 13u);
            (void)u->close();
        }
        Counts c = counts(l);
        EXPECT_EQ(c.handshaking, 1u);
        EXPECT_EQ(c.addresses, 1u);
        EXPECT_EQ(c.peers, 1u);
        EXPECT_EQ(places_of(l, "127.0.0.1"), 1u);
        EXPECT_EQ(refused(l), 0u);
        stop_all(all);
        (void)l.close();
    }
}

// close() during handshakes in progress: every place given back (the count and the table empty once the
// associations' tasks end), nothing kept
TEST(DtlsListenerCaps, CloseGivesBackEveryPlace) {
    dtls::listener l = listening(8, 8);
    sgcl::vector<sgcl::tracked_ptr<Staller>> all;
    for (int i = 0; i < 5; ++i) {
        all.push_back(stall(l, "127.0.0.1", i % 2 ? tls::version::tls12 : tls::version::tls13, i % 2 == 0));
        ASSERT_TRUE(let_in(*all.back())) << i;
    }
    EXPECT_EQ(places_of(l, "127.0.0.1"), 5u);
    (void)l.close();
    EXPECT_TRUE(test_wait::eventually([&] {
        Counts c = counts(l);
        return c.handshaking == 0 && c.addresses == 0 && c.peers == 0;
    }));
    stop_all(all);
}

// Every end of a place gives it back, with a share of one, which a place never given back would close for good: a
// handshake that fails (the client's alert), one established (and accepted), one replaced by its client starting
// again at the same address and port (the place passes to the new hello, which a share of one would otherwise
// refuse), one that times out; after each the address is let in again
TEST(DtlsListenerCaps, EveryEndGivesThePlaceBack) {
    for (auto v : versions) {
        dtls::listener l = listening(0, 1);
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        // failed
        all.push_back(stall(l, "127.0.0.1", v, true));
        ASSERT_TRUE(let_in(*all.back())) << int(v);
        all.push_back(stall(l, "127.0.0.1", v, true));
        expect_refused(l, *all.back(), 0);
        all[0]->open();
        ASSERT_TRUE(test_wait::eventually([&] { return places_of(l, "127.0.0.1") == 0; })) << int(v);
        // established
        auto good = stall(l, "127.0.0.1", v, false);
        all.push_back(good);
        ASSERT_TRUE(let_in(*good)) << int(v);
        EXPECT_EQ(places_of(l, "127.0.0.1"), 1u);
        good->open();
        optional<dtls::connection> accepted;
        ASSERT_TRUE(test_wait::eventually([&] {
            accepted = dd::DtlsAccess::state(l)->ready.try_receive();   // accept()'s queue, without a wait that could hang
            return bool(accepted);
        })) << int(v);
        EXPECT_EQ(counts(l).handshaking, 0u);
        EXPECT_EQ(places_of(l, "127.0.0.1"), 0u);
        (void)accepted->close();
        // replaced: a second client through the same relay (the same address and port at the listener)
        auto first = stall(l, "127.0.0.1", v, true);
        all.push_back(first);
        ASSERT_TRUE(let_in(*first)) << int(v);
        const uint64_t before = refused(l);
        {
            // the same relay's sockets for the new client: a client that started again at the address and port
            std::lock_guard<std::mutex> g(first->m);
            first->first_size = 0;
            first->cookie_sent = false;
            first->answers = 0;
        }
        auto cc = client();
        cc.min_version = cc.max_version = v;
        cc.server_name = sgcl::string("wrong.invalid");
        dtls::options o;
        o.handshake_timeout = 120 * second;
        auto restarted = sgcl::net::udp::connect(first->front.local_endpoint().to_string()).value();
        auto attempt = async::spawn(dtls::async_client(restarted, cc, o));
        EXPECT_TRUE(let_in(*first)) << int(v);   // the new client's flight: the place passed to it
        EXPECT_EQ(refused(l), before);
        EXPECT_EQ(counts(l).handshaking, 1u);
        EXPECT_EQ(places_of(l, "127.0.0.1"), 1u);
        (void)restarted.close();
        (void)attempt.wait();
        stop_all(all);
        (void)l.close();   // the new client's handshake, held for 120 s, ended by the close
        EXPECT_TRUE(test_wait::eventually([&] { return counts(l).handshaking == 0 && counts(l).addresses == 0; })) << int(v);
    }
    // timed out: a listener whose handshakes end after 1 s
    dtls::listener l = listening(0, 1, "127.0.0.1:0", 1 * second);
    sgcl::vector<sgcl::tracked_ptr<Staller>> all;
    all.push_back(stall(l, "127.0.0.1", tls::version::tls13, false));
    ASSERT_TRUE(let_in(*all.back()));
    ASSERT_TRUE(test_wait::eventually([&] { return counts(l).handshaking == 0; }));
    EXPECT_EQ(places_of(l, "127.0.0.1"), 0u);
    all.push_back(stall(l, "127.0.0.1", tls::version::tls13, false));
    EXPECT_TRUE(let_in(*all.back()));
    stop_all(all);
    (void)l.close();
}

// Both at 1: one handshake held, the next refused whatever its address
TEST(DtlsListenerCaps, BoundariesOfOne) {
    dtls::listener l = listening(1, 1, "[::]:0");
    sgcl::vector<sgcl::tracked_ptr<Staller>> all;
    all.push_back(stall(l, "127.0.0.1", tls::version::tls13, true));
    ASSERT_TRUE(let_in(*all.back()));
    all.push_back(stall(l, "::1", tls::version::tls13, true));
    expect_refused(l, *all.back(), 0);
    EXPECT_EQ(places_of(l, "::1"), 0u);
    EXPECT_EQ(counts(l).addresses, 1u);
    stop_all(all);
    (void)l.close();
}

namespace {
    // n peers of `v` stalled after the cookie exchange at a listener of the total `max` (0: none): with none every
    // one held after the listener's flight; with 1 all but the first refused before it. Then all stopped
    void hold_peers(size_t n, uint32_t max, tls::version v) {
        dtls::listener l = listening(max, 0);
        sgcl::vector<sgcl::tracked_ptr<Staller>> all;
        for (size_t i = 0; i < n; ++i) {
            all.push_back(stall(l, "127.0.0.1", v, true));
            if (max == 0 || i == 0) {
                EXPECT_TRUE(let_in(*all.back()));
            } else {
                EXPECT_TRUE(test_wait::eventually([&] { return refused(l) >= i; }));
            }
        }
        stop_all(all);
        (void)l.close();
    }

    memory_linearity::Result held_memory(uint32_t max, tls::version v, double bound) {
        return memory_linearity::measure([](size_t n) { return n; }, [max, v](size_t n) { hold_peers(n, max, v); },
                                         memory_linearity::Options{.n = 8, .factor = 4, .peak_per_unit = bound, .allocated_per_unit = bound,
                                                                   .which = memory_linearity::memory::managed, .process_wide = true});
    }
}

// DESIGN 1085 (E5; DESIGN 1077's figure, from a probe never committed): the managed memory a handshake held after
// the listener's flight costs, per peer, at n and 4n (EXPECT_MEMORY_LINEAR's measure, the managed bytes of every
// thread). The peers are in this process (a client behind a relay each), so their cost is taken out by a control in
// the same run: the same peers to a listener of a total of 1, all but the first refused by the cookie hook before
// the flight. The difference per peer is the listener's own: the association's state, its engine with the
// handshake's state and its flight. Printed for the pages, in both versions; the process's whole cost, the engines'
// plain memory with it, is DESIGN 1077's probe (about 60 to 68 KB). Debug only (managed memory is counted there).
// Printed on the tree of DESIGN 1085, two runs: 1.3 held 491936 and 492033, refused 455593 and 455622, the
// listener's own 36343 and 36411 bytes; 1.2 491125 and 491148, 455280 and 455285, 35846 and 35863
TEST(DtlsListenerCaps, AHeldHandshakeMemoryLinear) {
    constexpr double PerPeer = 576 * 1024;   // a bound for each series alone (the client's, its relay's and the listener's): at most 492033 printed, about a sixth more
    for (auto v : versions) {
        const auto held = held_memory(0, v, PerPeer);
        if (held.skipped) {
            GTEST_SKIP() << held.reason;
        }
        const auto refused = held_memory(1, v, PerPeer);
        EXPECT_TRUE(held.ok) << held.describe();
        EXPECT_TRUE(refused.ok) << refused.describe();
        const double server = held.allocated_per_unit - refused.allocated_per_unit;
        std::printf("dtls %s listener, managed bytes per peer: held %.0f, refused before the flight %.0f: a held handshake's own %.0f\n",
                    v == tls::version::tls13 ? "1.3" : "1.2", held.allocated_per_unit, refused.allocated_per_unit, server);
        EXPECT_GT(server, 0.0) << int(v);
        EXPECT_LE(server, 44 * 1024.0) << int(v);   // at most 36411 printed, about a fifth more
    }
}
