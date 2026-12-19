//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The DTLS listener's cookies (DESIGN 1085, the later list of 1077's review).
// E1: a hello whose cookie does not check (not one the listener made for the
// peer, or an old one) is answered as the specifications say: DTLS 1.2 as a
// hello without a cookie, a fresh HelloVerifyRequest (RFC 6347 §4.2.1, so a
// client whose cookie went bad starts over), DTLS 1.3 with an
// illegal_parameter alert, which ends the handshake (RFC 9147 §5.1); both
// statelessly. Before, both were dropped unanswered. E2: a copy of the cookie
// that made the address's association (or one older) is refused by the
// cookie hook, before the server's flight is made; before, the flight was
// made and the hello dropped after it. E4: options::handshake_timeout of
// duration::max() is no deadline; before, now + its nanoseconds overflowed.
// The clients are real ones behind a relay of the test's (one address and
// port at the listener), which flips the last byte of the first hello's
// cookie it carries; what the listener answered is told by its first
// datagram after that hello, never by a time.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/text_bytes.h>
#include <tests/net/dtls/dtls_test.h>
#include <sgcl/async/async.h>
#include <src/net/dtls_state.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

namespace {
    namespace dtls = sgcl::net::dtls;
    namespace tls = sgcl::net::tls;
    namespace dd = sgcl::net::dtls::detail;
    using namespace dtls_test;

    bool is_hello(const std::vector<uint8_t>& d) {
        return d.size() > 25 && d[0] == 22 && d[3] == 0 && d[4] == 0 && d[13] == 1;
    }

    // The last byte (the MAC's) of the cookie a ClientHello carries flipped: DTLS 1.2's legacy_cookie, or 1.3's cookie
    // extension (RFC 9147 §5.3: legacy_cookie empty); false for a hello without one
    bool corrupt_cookie(std::vector<uint8_t>& d) {
        size_t at = 13 + 12 + 2 + 32;   // the record's header, the handshake's, client_version, random
        if (d.size() <= at) {
            return false;
        }
        at += 1 + size_t(d[at]);   // legacy_session_id
        if (d.size() <= at) {
            return false;
        }
        const size_t legacy = d[at];
        if (legacy != 0) {
            if (at + legacy >= d.size()) {
                return false;
            }
            d[at + legacy] ^= 1;
            return true;
        }
        at += 1;
        if (at + 2 > d.size()) {
            return false;
        }
        at += 2 + (size_t(d[at]) << 8 | d[at + 1]);   // cipher_suites
        if (at + 1 > d.size()) {
            return false;
        }
        at += 1 + size_t(d[at]);   // legacy_compression_methods
        if (at + 2 > d.size()) {
            return false;
        }
        const size_t end = std::min(d.size(), at + 2 + (size_t(d[at]) << 8 | d[at + 1]));
        at += 2;
        while (at + 4 <= end) {
            const unsigned type = unsigned(d[at]) << 8 | d[at + 1];
            const size_t len = size_t(d[at + 2]) << 8 | d[at + 3];
            if (type == 44 && len > 0 && at + 4 + len <= end) {
                d[at + 4 + len - 1] ^= 1;
                return true;
            }
            at += 4 + len;
        }
        return false;
    }

    // Every key of the key_share extension (51) of a DTLS 1.3 ClientHello zeroed in place: an X25519 share of all
    // zeros is of small order, a P-256 one no point, so the server's share fails (RFC 8446 §7.4.2, illegal_parameter);
    // false for a hello without one
    bool zero_key_share(std::vector<uint8_t>& d) {
        size_t at = 13 + 12 + 2 + 32;   // the record's header, the handshake's, client_version, random
        if (d.size() <= at) {
            return false;
        }
        at += 1 + size_t(d[at]);   // legacy_session_id
        if (d.size() <= at) {
            return false;
        }
        at += 1 + size_t(d[at]);   // legacy_cookie
        if (at + 2 > d.size()) {
            return false;
        }
        at += 2 + (size_t(d[at]) << 8 | d[at + 1]);   // cipher_suites
        if (at + 1 > d.size()) {
            return false;
        }
        at += 1 + size_t(d[at]);   // legacy_compression_methods
        if (at + 2 > d.size()) {
            return false;
        }
        const size_t end = std::min(d.size(), at + 2 + (size_t(d[at]) << 8 | d[at + 1]));
        at += 2;
        bool zeroed = false;
        while (at + 4 <= end) {
            const unsigned type = unsigned(d[at]) << 8 | d[at + 1];
            const size_t len = size_t(d[at + 2]) << 8 | d[at + 3];
            if (type == 51 && at + 4 + len <= end && len >= 2) {
                size_t e = at + 6;   // the client_shares, past their length
                const size_t shares_end = at + 4 + len;
                while (e + 4 <= shares_end) {
                    const size_t key = size_t(d[e + 2]) << 8 | d[e + 3];
                    if (e + 4 + key > shares_end) {
                        break;
                    }
                    std::fill(d.begin() + std::ptrdiff_t(e + 4), d.begin() + std::ptrdiff_t(e + 4 + key), uint8_t(0));
                    zeroed = zeroed || key > 0;
                    e += 4 + key;
                }
            }
            at += 4 + len;
        }
        return zeroed;
    }

    // A relay between a client and a listener (one address and port at the listener): the client's datagrams on,
    // the first hello with a cookie corrupted (corrupt_cookie), the listener's back; the listener's first datagram
    // after that hello kept, the client's hello with the cookie kept, the client's hellos counted
    struct Relay {
        sgcl::net::udp::socket front;   // the client's server
        sgcl::net::udp::socket back;    // connected to the listener
        std::mutex m;                   // what follows
        sgcl::net::endpoint at;         // the client's address
        bool corrupt = false;           // the first hello with a cookie to be corrupted
        bool zero_share = false;        // or, instead, its key shares zeroed (zero_key_share)
        bool corrupted = false;
        std::vector<uint8_t> answer;    // the listener's first datagram after the corrupted hello
        std::vector<uint8_t> cookie_hello;   // the client's last hello with a cookie, as it sent it
        int hellos = 0;
        async::task<> up_task, down_task;

        void stop() {
            (void)front.close();
            (void)back.close();
            up_task.wait();
            down_task.wait();
        }
    };

    async::task<> relay_up(sgcl::tracked_ptr<Relay> r) {
        sgcl::vector<byte> buf(65536);
        for (;;) {
            auto d = co_await r->front.async_receive_from(buf.as_slice());
            if (!d) {
                if (r->front.is_closed()) {
                    break;
                }
                continue;
            }
            const auto* b = reinterpret_cast<const uint8_t*>(buf.data());
            std::vector<uint8_t> x(b, b + d->size);
            {
                std::lock_guard<std::mutex> g(r->m);
                r->at = d->from;
                if (is_hello(x)) {
                    ++r->hellos;
                    std::vector<uint8_t> probe = x;
                    if (corrupt_cookie(probe)) {
                        r->cookie_hello = x;
                        if (r->corrupt && !r->corrupted) {
                            x = probe;
                            r->corrupted = true;
                        } else if (r->zero_share && !r->corrupted) {
                            std::vector<uint8_t> zeroed = x;
                            if (zero_key_share(zeroed)) {
                                x = zeroed;
                                r->corrupted = true;
                            }
                        }
                    }
                }
            }
            (void)co_await r->back.async_send(kept_bytes(span<const byte>(reinterpret_cast<const byte*>(x.data()), x.size())));
        }
    }

    async::task<> relay_down(sgcl::tracked_ptr<Relay> r) {
        sgcl::vector<byte> buf(65536);
        for (;;) {
            auto n = co_await r->back.async_receive(buf.as_slice());
            if (!n) {
                if (r->back.is_closed()) {
                    break;
                }
                continue;
            }
            sgcl::net::endpoint to;
            {
                std::lock_guard<std::mutex> g(r->m);
                to = r->at;
                if (r->corrupted && r->answer.empty()) {
                    const auto* b = reinterpret_cast<const uint8_t*>(buf.data());
                    r->answer.assign(b, b + *n);
                }
            }
            (void)co_await r->front.async_send_to(kept_bytes(span<const byte>(buf.data(), *n)), to);
        }
    }

    sgcl::tracked_ptr<Relay> relay(const dtls::listener& l, bool corrupt) {
        sgcl::tracked_ptr<Relay> r = make_tracked<Relay>();
        r->corrupt = corrupt;
        r->front = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        r->back = sgcl::net::udp::connect(l.local_endpoint().to_string()).value();
        r->up_task = async::spawn(relay_up(r));
        r->down_task = async::spawn(relay_down(r));
        return r;
    }

    std::vector<uint8_t> answer_of(Relay& r) {
        std::lock_guard<std::mutex> g(r.m);
        return r.answer;
    }

    // A listener that accepts `count` associations and echoes one message on each
    async::task<int> echo_once(dtls::listener l, int count) {
        int served = 0;
        for (int i = 0; i < count; ++i) {
            auto c = co_await l.async_accept();
            if (!c) {
                break;
            }
            sgcl::vector<byte> buf(2048);
            auto n = co_await c->async_receive(buf.as_slice());
            if (n) {
                (void)co_await c->async_send(kept_bytes(span<const byte>(buf.data(), *n)));
            }
            (void)c->close();
            ++served;
        }
        co_return served;
    }

    std::string round_trip(dtls::connection& c, const std::string& text) {
        if (!c.send(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()))) {
            return "(send failed)";
        }
        sgcl::vector<byte> buf(2048);
        auto n = c.receive(span<byte>(buf.data(), buf.size()));
        return n ? std::string(reinterpret_cast<const char*>(buf.data()), *n) : std::string("(receive failed)");
    }
}

// E1, DTLS 1.2 (RFC 6347 §4.2.1: "If a server receives a ClientHello with an invalid cookie, it SHOULD treat it the
// same as a ClientHello with no cookie"): the hello whose cookie the relay corrupted is answered statelessly with a
// fresh HelloVerifyRequest (handshake type 3), the client sends its hello again with the new cookie, and the handshake
// ends established. On abe5693bd the corrupted hello was dropped: the listener's first datagram after it was the
// ServerHello flight answering the client's copy of its hello a second later
TEST(DtlsListenerCookies, AnInvalidCookieOf12IsAnsweredAsNoCookie) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    auto served = async::spawn(echo_once(*l, 1));
    auto r = relay(*l, true);
    auto cc = client();
    cc.min_version = cc.max_version = tls::version::tls12;
    auto c = dtls::client(sgcl::net::udp::connect(r->front.local_endpoint().to_string()).value(), cc);
    ASSERT_TRUE(c) << str(c.error().message());
    const auto answer = answer_of(*r);
    ASSERT_GT(answer.size(), 13u);
    EXPECT_EQ(answer[0], 22);   // a handshake record
    EXPECT_EQ(answer[13], 3);   // hello_verify_request
    {
        std::lock_guard<std::mutex> g(r->m);
        EXPECT_GE(r->hellos, 3);   // without a cookie, the corrupted one, the one with the fresh cookie (and a copy on the client's timer, if its 1 s passed)
    }
    EXPECT_EQ(round_trip(*c, "after"), "after");
    (void)c->close();
    EXPECT_EQ(served.wait(), 1);
    const auto& st = dd::DtlsAccess::state(*l);
    EXPECT_EQ(st->flights.load(), 1u);   // the server's flight made once, for the hello with the fresh cookie
    r->stop();
    (void)l->close();
}

// E1, DTLS 1.3 (RFC 9147 §5.1: "If a server receives a ClientHello with an invalid cookie, it MUST terminate the
// handshake with an "illegal_parameter" alert"): the hello whose cookie the relay corrupted is answered with a fatal
// illegal_parameter alert in the clear (content type 21, level 2, description 47), statelessly: the client's handshake
// fails, the listener keeps nothing of it and made no flight. The alert is 15 bytes against the hello's hundreds:
// it amplifies nothing, as the HelloRetryRequest a hello without a cookie gets. On abe5693bd the corrupted hello was
// dropped, and the client's copy of its hello a second later was let in (the first datagram after it a ServerHello)
TEST(DtlsListenerCookies, AnInvalidCookieOf13IsAnsweredWithIllegalParameter) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    auto r = relay(*l, true);
    auto cc = client();
    cc.min_version = cc.max_version = tls::version::tls13;
    dtls::options o;
    o.handshake_timeout = 20 * second;   // a net: the alert ends the handshake at once
    auto c = dtls::client(sgcl::net::udp::connect(r->front.local_endpoint().to_string()).value(), cc, o);
    const auto answer = answer_of(*r);
    ASSERT_EQ(answer.size(), 15u);   // the record's header and the alert
    EXPECT_EQ(answer[0], 21);        // an alert record
    EXPECT_EQ(answer[3], 0);         // of epoch 0: in the clear
    EXPECT_EQ(answer[4], 0);
    EXPECT_EQ(answer[13], 2);        // fatal
    EXPECT_EQ(answer[14], 47);       // illegal_parameter
    ASSERT_FALSE(c);
    EXPECT_FALSE(c.error().is_timeout()) << str(c.error().message());
    const auto& st = dd::DtlsAccess::state(*l);
    EXPECT_EQ(st->flights.load(), 0u);
    {
        std::lock_guard<std::mutex> g(st->lock);
        EXPECT_EQ(st->peers.size(), 0u);
        EXPECT_EQ(st->handshaking, 0u);
    }
    r->stop();
    (void)l->close();
}

// E2: a copy of the client's own hello with the cookie that made its association, replayed from its address and
// port (an on-path observer's, within the cookie's 60 s) N times, is refused by the cookie hook before the server's
// flight is made: the flights the listener made stay 1, its association's own; each copy counted dropped, the
// association kept. On abe5693bd each copy cost a flight (key share and signature) dropped after it was made: N + 1
TEST(DtlsListenerCookies, AReplayedCookieMakesNoFlight) {
    constexpr uint64_t N = 8;
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto l = dtls::listen("127.0.0.1:0", server());
        ASSERT_TRUE(l);
        auto served = async::spawn(echo_once(*l, 1));
        auto r = relay(*l, false);
        auto cc = client();
        cc.min_version = cc.max_version = v;
        auto c = dtls::client(sgcl::net::udp::connect(r->front.local_endpoint().to_string()).value(), cc);
        ASSERT_TRUE(c) << str(c.error().message());
        std::vector<uint8_t> hello;
        {
            std::lock_guard<std::mutex> g(r->m);
            hello = r->cookie_hello;
        }
        ASSERT_FALSE(hello.empty());
        const auto& st = dd::DtlsAccess::state(*l);
        EXPECT_EQ(st->flights.load(), 1u);
        // the server's side of the handshake ended too (in 1.3 the client's Finished comes last): a copy of the hello
        // while it runs goes to that handshake as its client's retransmission, answered with its flight, by design
        ASSERT_TRUE(test_wait::eventually([&] {
            std::lock_guard<std::mutex> g(st->lock);
            return st->handshaking == 0;
        }));
        const uint64_t dropped = st->dropped.load();
        for (uint64_t i = 0; i < N; ++i) {
            ASSERT_TRUE(r->back.send(span<const byte>(reinterpret_cast<const byte*>(hello.data()), hello.size())));
        }
        EXPECT_TRUE(test_wait::eventually([&] { return st->dropped.load() >= dropped + N; })) << int(v);
        EXPECT_EQ(st->flights.load(), 1u) << int(v);
        EXPECT_EQ(round_trip(*c, "kept"), "kept") << int(v);   // the association itself untouched
        (void)c->close();
        EXPECT_EQ(served.wait(), 1);
        r->stop();
        (void)l->close();
    }
}

// The review of DESIGN 1085, F1 (RULES 3.17): every engine the listener lets go before an association keeps it is
// wiped then, not left to the sweep: the cookie-less hello's, answered statelessly, and the engine of a DTLS 1.3 hello
// whose cookie the hook took but whose key share the server refuses (the relay zeroes the shares of the first hello
// with a cookie). The client's next copy of its hello, unchanged, ends the handshake established. On abe5693bd (a
// counter stubbed at the old drop) the cookie-less hello's engine was let go unwiped; the refused one had wiped itself
// by its failure. The engine of a flight not kept after all (the listener closed or the address changed meanwhile,
// both races of the listener's own steps; the caps and a replayed cookie are refused by the hook, before a flight) is
// let go through the same let_go_engine
TEST(DtlsListenerCookies, AnEngineLetGoBeforeItsAssociationIsWiped) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    auto served = async::spawn(echo_once(*l, 1));
    sgcl::tracked_ptr<Relay> r = make_tracked<Relay>();
    r->zero_share = true;
    r->front = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    r->back = sgcl::net::udp::connect(l->local_endpoint().to_string()).value();
    r->up_task = async::spawn(relay_up(r));
    r->down_task = async::spawn(relay_down(r));
    auto cc = client();
    cc.min_version = cc.max_version = tls::version::tls13;
    auto c = dtls::client(sgcl::net::udp::connect(r->front.local_endpoint().to_string()).value(), cc);
    ASSERT_TRUE(c) << str(c.error().message());
    {
        std::lock_guard<std::mutex> g(r->m);
        EXPECT_TRUE(r->corrupted);   // the hello with the zeroed shares went to the listener
    }
    const auto& st = dd::DtlsAccess::state(*l);
    EXPECT_GE(st->let_go.load(), 2u);   // the cookie-less hello's engine and the refused share's
    EXPECT_EQ(st->let_go_unwiped.load(), 0u);
    EXPECT_EQ(st->flights.load(), 1u);   // the kept hello's alone
    EXPECT_EQ(round_trip(*c, "wiped"), "wiped");
    (void)c->close();
    EXPECT_EQ(served.wait(), 1);
    r->stop();
    (void)l->close();
}

// E4: a handshake_timeout of duration::max() is no deadline, on both sides: the handshake ends established. On
// abe5693bd now + its nanoseconds overflowed into a deadline in the past, and the handshake timed out at once
TEST(DtlsListenerCookies, AHandshakeTimeoutOfDurationMaxIsNone) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        dtls::options o;
        o.handshake_timeout = duration::max();
        auto l = dtls::listen("127.0.0.1:0", server(), o);
        ASSERT_TRUE(l);
        auto served = async::spawn(echo_once(*l, 1));
        auto cc = client();
        cc.min_version = cc.max_version = v;
        auto c = dtls::client(sgcl::net::udp::connect(l->local_endpoint().to_string()).value(), cc, o);
        ASSERT_TRUE(c) << int(v) << " " << str(c.error().message());
        EXPECT_EQ(round_trip(*c, "no end"), "no end");
        (void)c->close();
        EXPECT_EQ(served.wait(), 1);
        (void)l->close();
    }
}
