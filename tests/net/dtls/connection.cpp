//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dtls's connection and listener over loopback UDP: resumption, client
// certificates, ALPN, a hello in fragments (a hybrid key share alone), a
// listener flooded with hellos keeps nothing of them, a replayed cookie
// hello leaves a live association working while a real new client from the
// same address gets its own, a client that starts again where a handshake
// was abandoned replaces that handshake at once, a stale handshake's timeout
// sends nothing in the clear, the write deadline, cookies bound to the
// peer and refused when changed, and every public method at its
// boundaries (max_message_size and one byte more, an empty message, a
// short buffer, deadlines, close and what follows it, a silent server,
// default handles), and the secrets an association kept for after its
// handshake zeroed at its close while it lives on, and at its task's end
// without a close.
#include <tests/types.h>
#include <tests/managed_scan.h>
#include <tests/net/dtls/dtls_test.h>
#include <sgcl/async/async.h>
#include <sgcl/io/stream.h>
#include <src/net/dtls_state.h>
#include <src/net/tls/detail/record.h>
#include <tests/common/text_bytes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace dtls = sgcl::net::dtls;
    namespace tls = sgcl::net::tls;
    namespace dd = sgcl::net::dtls::detail;
    using namespace dtls_test;

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // Accepts `count` associations, echoes each message back until the peer closes
    async::task<int> echo(dtls::listener l, int count) {
        int served = 0;
        for (int i = 0; i < count; ++i) {
            auto c = co_await l.async_accept();
            if (!c) {
                break;
            }
            ++served;
            sgcl::vector<byte> buf(16384);
            for (;;) {
                auto n = co_await c->async_receive(buf.as_slice());
                if (!n) {
                    break;
                }
                (void)co_await c->async_send(kept_bytes(span<const byte>(buf.data(), *n)));
                if (*n == 4 && std::string(reinterpret_cast<const char*>(buf.data()), 4) == "quit") {
                    break;
                }
            }
            (void)c->close();
        }
        co_return served;
    }

    std::string round_trip(const dtls::connection& c, const std::string& m) {
        if (!c.send(bytes(m))) {
            return "send failed";
        }
        sgcl::vector<byte> buf(16384);
        c.set_read_deadline(sgcl::clock::now() + 10 * second);
        auto n = c.receive(buf.as_slice());
        if (!n) {
            return "receive: " + str(n.error().message());
        }
        return std::string(reinterpret_cast<const char*>(buf.data()), *n);
    }
}

// A second association resumes the first's session (the client's cache), in both versions
TEST(DtlsConnection, Resumption) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto sc = server();
        auto l = dtls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l);
        auto served = async::spawn(echo(*l, 2));
        auto cc = client();
        cc.min_version = v;
        cc.max_version = v;
        cc.session_cache = tls::session_cache();
        for (int i = 0; i < 2; ++i) {
            auto c = dtls::connect(l->local_endpoint().to_string(), cc);
            ASSERT_TRUE(c) << str(c.error().message());
            EXPECT_EQ(round_trip(*c, "r" + std::to_string(i)), "r" + std::to_string(i));
            EXPECT_EQ(c->state().resumed, i == 1) << "version " << int(v);
            // the NewSessionTicket (1.3) comes after the handshake: one round trip has passed by now
            EXPECT_EQ(round_trip(*c, "quit"), "quit");
            (void)c->close();
        }
        EXPECT_EQ(served.wait(), 2);
        (void)l->close();
    }
}

// A client certificate required: sent, verified, seen by the server; without one the handshake fails
TEST(DtlsConnection, ClientCertificates) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto sc = server();
        sc.client_auth = tls::client_auth::require;
        sc.client_roots = sgcl::crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata() + "ca.pem")));
        auto l = dtls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l);
        auto accepted = async::spawn([](dtls::listener l) -> async::task<size_t> {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return 0;
            }
            const size_t n = c->state().peer_certificates.size();
            (void)c->close();
            co_return n;
        }(*l));
        auto cc = client();
        cc.min_version = v;
        cc.max_version = v;
        cc.identities = {identity("client_ecdsa")};
        auto c = dtls::connect(l->local_endpoint().to_string(), cc);
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_GE(accepted.wait(), 1u);
        (void)c->close();
        // no certificate: refused
        auto bare = client();
        bare.min_version = v;
        bare.max_version = v;
        dtls::options o;
        o.handshake_timeout = 3 * second;
        // 1.2 refuses in the handshake; 1.3's client is done once its Finished goes, the server's
        // certificate_required then ends it at the first read (RFC 8446 §4.4.2.4)
        auto refused = dtls::connect(l->local_endpoint().to_string(), bare, o);
        if (v == tls::version::tls12) {
            EXPECT_FALSE(refused);
        } else if (refused) {
            EXPECT_NE(round_trip(*refused, "x"), "x");
            (void)refused->close();
        }
        (void)l->close();
    }
}

// ALPN, and use_srtp between two of ours: the server's first profile the client offers
TEST(DtlsConnection, AlpnAndSrtp) {
    auto sc = server();
    sc.alpn = {"coap", "h3"};
    dtls::options so;
    so.srtp_profiles = {0x0007, 0x0001};
    auto l = dtls::listen("127.0.0.1:0", sc, so);
    ASSERT_TRUE(l);
    auto served = async::spawn(echo(*l, 1));
    auto cc = client();
    cc.alpn = {"h3", "coap"};
    dtls::options co;
    co.srtp_profiles = {0x0001, 0x0007};
    auto c = dtls::connect(l->local_endpoint().to_string(), cc, co);
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(str(c->state().alpn), "coap");
    EXPECT_EQ(c->srtp_profile(), 0x0007);
    auto a = c->export_keying_material("EXTRACTOR-dtls_srtp", {}, 60);
    ASSERT_TRUE(a);
    EXPECT_EQ(a->size(), 60u);
    EXPECT_EQ(round_trip(*c, "quit"), "quit");
    (void)c->close();
    EXPECT_EQ(served.wait(), 1);
    (void)l->close();
}

// A client of the hybrid share alone: its hello over 1200 bytes goes in fragments, which the listener gathers
TEST(DtlsConnection, HelloInFragments) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    auto served = async::spawn(echo(*l, 1));
    auto cc = client();
    cc.min_version = tls::version::tls13;
    cc.groups = {tls::group::x25519_mlkem768};
    auto c = dtls::connect(l->local_endpoint().to_string(), cc);
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(c->state().group, tls::group::x25519_mlkem768);
    EXPECT_EQ(round_trip(*c, "quit"), "quit");
    (void)c->close();
    EXPECT_EQ(served.wait(), 1);
    (void)l->close();
}

// 600 hellos from 30 addresses that never answer the cookie: the listener keeps no association and no handshake
TEST(DtlsConnection, HelloFloodKeepsNothing) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    // a real hello to copy: the first datagram a client sends
    auto capture = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(capture);
    auto cc = client();
    dtls::options o;
    o.handshake_timeout = 1 * second;
    auto attempt = async::spawn(dtls::async_connect(capture->local_endpoint().to_string(), cc, o));
    sgcl::vector<byte> hello(2048);
    auto got = capture->receive_from(hello.as_slice());
    ASSERT_TRUE(got);
    (void)attempt.wait();
    (void)capture->close();
    sgcl::vector<sgcl::net::udp::socket> spoofers;
    for (int i = 0; i < 30; ++i) {
        auto u = sgcl::net::udp::connect(l->local_endpoint().to_string());
        ASSERT_TRUE(u);
        for (int k = 0; k < 20; ++k) {
            (void)u->send(span<const byte>(hello.data(), got->size));
        }
        spoofers.push_back(*u);
    }
    // the hello-verify replies came back (each answered statelessly): wait for the last socket's
    sgcl::vector<byte> buf(2048);
    spoofers.back().set_read_deadline(sgcl::clock::now() + 10 * second);
    ASSERT_TRUE(spoofers.back().receive(buf.as_slice()));
    const auto& st = dd::DtlsAccess::state(*l);
    {
        std::lock_guard<std::mutex> g(st->lock);
        EXPECT_EQ(st->peers.size(), 0u);
        EXPECT_EQ(st->handshaking, 0u);
        EXPECT_EQ(st->hellos.size(), 0u);
    }
    for (auto& u : spoofers) {
        (void)u.close();
    }
    (void)l->close();
}

namespace {
    // An on-path observer between a client and a listener: datagrams relayed both ways from one address of its
    // own (the listener's peer), the client's kept
    struct Tap {
        sgcl::net::udp::socket front;   // the client's server
        sgcl::net::udp::socket back;    // connected to the listener
        std::mutex m;
        sgcl::net::endpoint client;     // the latest client (under m)
        std::vector<std::vector<uint8_t>> from_client;   // under m
    };

    async::task<> tap_up(Tap* t) {
        sgcl::vector<byte> buf(65536);
        for (;;) {
            auto d = co_await t->front.async_receive_from(buf.as_slice());
            if (!d) {
                if (t->front.is_closed()) {
                    break;
                }
                continue;
            }
            {
                std::lock_guard<std::mutex> g(t->m);
                t->client = d->from;
                const auto* b = reinterpret_cast<const uint8_t*>(buf.data());
                t->from_client.emplace_back(b, b + d->size);
            }
            (void)co_await t->back.async_send(kept_bytes(span<const byte>(buf.data(), d->size)));
        }
    }

    async::task<> tap_down(Tap* t) {
        sgcl::vector<byte> buf(65536);
        for (;;) {
            auto n = co_await t->back.async_receive(buf.as_slice());
            if (!n) {
                if (t->back.is_closed()) {
                    break;
                }
                continue;
            }
            sgcl::net::endpoint to;
            {
                std::lock_guard<std::mutex> g(t->m);
                to = t->client;
            }
            (void)co_await t->front.async_send_to(kept_bytes(span<const byte>(buf.data(), *n)), to);
        }
    }
}

// RFC 6347 §4.2.8: a hello with a valid cookie from the address of a live association starts a new handshake
// beside it, and the live one ends only once that one is established. An on-path observer replays the client's
// own hello with the cookie (valid for 60 s, bound to the address it came from) after the association is up: the
// association keeps working (before, it was closed at once for a handshake nobody finished). A real client from
// the same address again (another client behind the same relay) still gets its new association
TEST(DtlsConnection, ReplayedCookieHelloKeepsTheAssociation) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto l = dtls::listen("127.0.0.1:0", server());
        ASSERT_TRUE(l);
        auto served = async::spawn(echo(*l, 2));
        Tap tap;
        tap.front = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        tap.back = sgcl::net::udp::connect(l->local_endpoint().to_string()).value();
        auto up = async::spawn(tap_up(&tap));
        auto down = async::spawn(tap_down(&tap));
        auto cc = client();
        cc.min_version = cc.max_version = v;
        auto c1 = dtls::client(sgcl::net::udp::connect(tap.front.local_endpoint().to_string()).value(), cc);
        ASSERT_TRUE(c1) << str(c1.error().message());
        EXPECT_EQ(round_trip(*c1, "one"), "one");
        // the client's hello with the cookie: its last ClientHello in the clear
        std::vector<uint8_t> hello;
        {
            std::lock_guard<std::mutex> g(tap.m);
            for (auto& d : tap.from_client) {
                if (d.size() > 13 && d[0] == 22 && d[3] == 0 && d[4] == 0 && d[13] == 1) {
                    hello = d;
                }
            }
        }
        ASSERT_FALSE(hello.empty());
        const auto& st = dd::DtlsAccess::state(*l);
        sgcl::tracked_ptr<dd::DtlsConnectionState> first;
        {
            std::lock_guard<std::mutex> g(st->lock);
            ASSERT_EQ(st->peers.size(), 1u);
            first = st->peers.begin()->second;
        }
        const uint64_t dropped = st->dropped.load();
        ASSERT_TRUE(tap.back.send(span<const byte>(reinterpret_cast<const byte*>(hello.data()), hello.size())));
        // the listener's verdict: the copy refused (dropped), or (before) the association replaced; a minute at most
        bool replaced = false;
        for (int i = 0; i < 12000 && st->dropped.load() == dropped && !replaced; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            std::lock_guard<std::mutex> g(st->lock);
            replaced = st->peers.size() != 1 || st->peers.begin()->second != first;
        }
        EXPECT_FALSE(replaced) << int(v);
        EXPECT_EQ(round_trip(*c1, "two"), "two") << int(v);
        // a real client again from the relay's address: its own cookie exchange and handshake, a new association
        auto c2 = dtls::client(sgcl::net::udp::connect(tap.front.local_endpoint().to_string()).value(), cc);
        ASSERT_TRUE(c2) << str(c2.error().message());
        EXPECT_EQ(round_trip(*c2, "three"), "three") << int(v);
        {
            std::lock_guard<std::mutex> g(st->lock);
            ASSERT_EQ(st->peers.size(), 1u);
            EXPECT_NE(st->peers.begin()->second, first);   // the old association ended with the new one's handshake
        }
        EXPECT_EQ(round_trip(*c2, "quit"), "quit");
        (void)c2->close();
        (void)c1->close();
        EXPECT_EQ(served.wait(), 2) << int(v);
        (void)l->close();
        (void)tap.front.close();
        (void)tap.back.close();
        up.wait();
        down.wait();
    }
}

namespace {
    bool is_hello(const uint8_t* d, size_t n) {
        return n > 25 && d[0] == 22 && d[3] == 0 && d[4] == 0 && d[13] == 1;
    }

    // Clients one after another behind one address of a relay's (as behind one NAT mapping, or one client
    // restarted on its port): each client's datagrams to the listener from the relay's socket, the listener's to
    // the latest client (or to `redirect` once set). `mute` drops for good every datagram but the hellos of the
    // next client that comes: a client whose handshake is abandoned at the listener after its hellos
    struct Relay {
        sgcl::net::udp::socket front;   // the clients' server
        sgcl::net::udp::socket back;    // connected to the listener
        std::mutex m;                   // what follows
        sgcl::net::endpoint client;     // the latest client
        sgcl::net::endpoint redirect;   // the listener's datagrams to it once set
        bool mute = false;
        bool muted_set = false;
        sgcl::net::endpoint muted;
        std::vector<std::vector<uint8_t>> hellos;   // every hello a client sent
        // `hold`: the second hello of the next client that comes kept back (in `held`, not sent on) until the test
        // sends it; `passed_down` counts the listener's datagrams passed on to clients
        bool hold = false;
        bool hold_set = false;
        sgcl::net::endpoint holder;
        int holder_hellos = 0;
        size_t first_size = 0;
        std::vector<uint8_t> held;
        size_t passed_down = 0;
        size_t down_at_hold = 0;
        std::condition_variable changed;   // held or down, under m
        async::task<> up_task, down_task;

        explicit Relay(const dtls::listener& l) {
            front = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
            back = sgcl::net::udp::connect(l.local_endpoint().to_string()).value();
            up_task = async::spawn(up(this));
            down_task = async::spawn(down(this));
        }

        ~Relay() {
            (void)front.close();
            (void)back.close();
            up_task.wait();
            down_task.wait();
        }

        sgcl::net::udp::socket client_socket() {
            return sgcl::net::udp::connect(front.local_endpoint().to_string()).value();
        }

        static async::task<> up(Relay* r) {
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
                bool drop = false;
                {
                    std::lock_guard<std::mutex> g(r->m);
                    r->client = d->from;
                    if (r->mute && !r->muted_set) {
                        r->muted_set = true;
                        r->muted = d->from;
                    }
                    const bool hello = is_hello(b, d->size);
                    drop = r->muted_set && d->from == r->muted && !hello;
                    if (hello) {
                        r->hellos.emplace_back(b, b + d->size);
                    }
                    if (r->hold && !r->hold_set && hello && !(r->muted_set && d->from == r->muted)) {   // the next client's first hello
                        r->hold_set = true;
                        r->holder = d->from;
                    }
                    // the second hello: the one with the cookie (a copy of the first is the first's size)
                    if (r->hold_set && d->from == r->holder && hello && r->held.empty()
                        && (r->holder_hellos++ == 0 ? (r->first_size = d->size, false) : d->size != r->first_size)) {
                        r->held.assign(b, b + d->size);
                        r->down_at_hold = r->passed_down;
                        drop = true;
                        r->changed.notify_all();
                    }
                }
                if (!drop) {
                    (void)co_await r->back.async_send(kept_bytes(span<const byte>(buf.data(), d->size)));
                }
            }
        }

        static async::task<> down(Relay* r) {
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
                    to = r->redirect.port() ? r->redirect : r->client;
                }
                (void)co_await r->front.async_send_to(kept_bytes(span<const byte>(buf.data(), *n)), to);
                std::lock_guard<std::mutex> g(r->m);
                ++r->passed_down;
                r->changed.notify_all();
            }
        }
    };

    // The listener's handshake still incomplete at the relay's address: its association's new handshake, or the
    // association itself while in its handshake
    sgcl::tracked_ptr<dd::DtlsConnectionState> pending_at(const dtls::listener& l) {
        const auto& st = dd::DtlsAccess::state(l);
        sgcl::tracked_ptr<dd::DtlsConnectionState> a;
        {
            std::lock_guard<std::mutex> g(st->lock);
            if (st->peers.size() != 1) {
                return {};
            }
            a = st->peers.begin()->second;
            if (a->successor) {
                return a->successor;
            }
        }
        std::lock_guard<std::mutex> g(a->lock);
        return a->engine->status() == sgcl::net::tls::detail::DtlsStatus::handshaking ? a : sgcl::tracked_ptr<dd::DtlsConnectionState>();
    }

    // A client whose handshake the listener keeps waiting for: it stops at the server's certificate (a name the
    // certificate does not hold), and nothing of it but its hellos reaches the listener
    void abandon(Relay& relay, tls::config cc) {
        {
            std::lock_guard<std::mutex> g(relay.m);
            relay.mute = true;
            relay.muted_set = false;
        }
        cc.server_name = sgcl::string("wrong.invalid");
        dtls::options o;
        o.handshake_timeout = 20 * second;
        auto c = dtls::client(relay.client_socket(), cc, o);
        EXPECT_FALSE(c);
        std::lock_guard<std::mutex> g(relay.m);
        relay.mute = false;
    }
}

// RFC 6347 §4.2.8, RFC 9147 §5: a new ClientHello with a valid cookie from an address whose handshake is still
// incomplete is a client that started again there, and that handshake is replaced at once. The stale handshake
// (its client gone after its hellos) is the address's new handshake beside a live association, or the address's
// association itself; the listener waits 120 s for it. The next client from the address gets its own handshake
// without waiting: its hellos (another random) are answered statelessly, not sent to the stale handshake, its
// cookie hello replaces it, its handshake slot is given back, and nothing the stale handshake sent before ends
// the new client. Before, the new client failed: 1.3 after its whole handshake_timeout (the stale handshake's
// ServerHello taken as the answer to its second hello), 1.2 likewise (its hellos answered by the stale flight)
TEST(DtlsConnection, AbandonedHandshakeNeverBlocksTheNextClient) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        for (bool live : {true, false}) {
            dtls::options lo;
            lo.handshake_timeout = 120 * second;
            auto l = dtls::listen("127.0.0.1:0", server(), lo);
            ASSERT_TRUE(l);
            auto served = async::spawn(echo(*l, live ? 2 : 1));
            auto cc = client();
            cc.min_version = cc.max_version = v;
            {
                Relay relay(*l);
                optional<dtls::connection> c1;
                if (live) {
                    auto c = dtls::client(relay.client_socket(), cc);
                    ASSERT_TRUE(c) << str(c.error().message());
                    c1 = *c;
                    EXPECT_EQ(round_trip(*c1, "one"), "one");
                }
                abandon(relay, cc);
                auto stale = pending_at(*l);
                ASSERT_TRUE(stale) << int(v) << live;
                // the next client from the address: established in its own handshake's time (20 s at most, the
                // stale one held for 120 s)
                dtls::options o;
                o.handshake_timeout = 20 * second;
                auto c3 = dtls::client(relay.client_socket(), cc, o);
                ASSERT_TRUE(c3) << int(v) << live << " " << str(c3.error().message());
                EXPECT_EQ(round_trip(*c3, "three"), "three");
                const auto& st = dd::DtlsAccess::state(*l);
                {
                    std::lock_guard<std::mutex> g(st->lock);
                    EXPECT_EQ(st->handshaking, 0u);   // the stale handshake's slot given back
                    ASSERT_EQ(st->peers.size(), 1u);
                    EXPECT_NE(st->peers.begin()->second, stale);
                    EXPECT_FALSE(st->peers.begin()->second->successor);
                }
                EXPECT_TRUE(stale->closed.load());
                EXPECT_EQ(round_trip(*c3, "quit"), "quit");
                (void)c3->close();
                if (c1) {
                    (void)c1->close();
                }
                EXPECT_EQ(served.wait(), live ? 2 : 1) << int(v) << live;
            }
            (void)l->close();
        }
    }
}

namespace {
    // What the hooks of the stale handshake's timer see (StaleRetransmissionNeverReachesTheNextClient)
    struct TimerWatch {
        std::mutex m;
        std::condition_variable changed;
        const dd::DtlsConnectionState* stale = nullptr;   // the handshake watched (null: none)
        Relay* relay = nullptr;
        bool done = false;                                 // its timer ran once since the watch began
        size_t sent = 0;                                   // the datagrams it sent then
    };

    TimerWatch timer_watch;
}

// The window of the residual L4 race, made every time: the stale handshake's retransmission timer comes due while
// the next client from the address has sent its second hello (held by the relay) and the listener has not seen it
// yet. The hook holds the timer until then. After the new client's first hello the listener stopped the stale
// handshake's timer under its gate: nothing is sent, and the new client is established. Before, the stale
// ServerHello sent then reached the new client after its second hello, which took it for its server's answer and
// failed at its handshake_timeout
TEST(DtlsConnection, StaleRetransmissionNeverReachesTheNextClient) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        dtls::options lo;
        lo.handshake_timeout = 120 * second;
        lo.retransmit = 200 * millisecond;   // the stale handshake's timer comes soon
        auto l = dtls::listen("127.0.0.1:0", server(), lo);
        ASSERT_TRUE(l);
        auto served = async::spawn(echo(*l, 1));
        auto cc = client();
        cc.min_version = cc.max_version = v;
        {
            Relay relay(*l);
            abandon(relay, cc);
            auto stale = pending_at(*l);
            ASSERT_TRUE(stale);
            {
                std::lock_guard<std::mutex> g(timer_watch.m);
                timer_watch.stale = stale.get();
                timer_watch.relay = &relay;
                timer_watch.done = false;
                timer_watch.sent = 0;
            }
            dd::retransmit_test_hook.store([](const dd::DtlsConnectionState* s) {
                std::unique_lock<std::mutex> g(timer_watch.m);
                if (s != timer_watch.stale || timer_watch.done) {
                    return;
                }
                Relay* r = timer_watch.relay;
                g.unlock();
                std::unique_lock<std::mutex> rg(r->m);   // until the next client's second hello is held (a minute at most)
                r->changed.wait_for(rg, std::chrono::seconds(60), [&] { return !r->held.empty(); });
            });
            dd::retransmitted_test_hook.store([](const dd::DtlsConnectionState* s, size_t sent) {
                std::lock_guard<std::mutex> g(timer_watch.m);
                if (s != timer_watch.stale || timer_watch.done) {
                    return;
                }
                bool held = false;
                {
                    std::lock_guard<std::mutex> rg(timer_watch.relay->m);
                    held = !timer_watch.relay->held.empty();
                }
                if (held) {
                    timer_watch.done = true;
                    timer_watch.sent = sent;
                    timer_watch.changed.notify_all();
                }
            });
            {
                std::lock_guard<std::mutex> g(relay.m);
                relay.hold = true;
            }
            dtls::options o;
            o.handshake_timeout = 20 * second;
            auto c3 = async::spawn(dtls::async_client(relay.client_socket(), cc, o));
            size_t sent = 0;
            {
                std::unique_lock<std::mutex> g(timer_watch.m);
                const bool ran = timer_watch.changed.wait_for(g, std::chrono::seconds(90), [] { return timer_watch.done; });
                if (!ran) {
                    std::lock_guard<std::mutex> rg(relay.m);
                    ADD_FAILURE() << int(v) << " the stale timer never ran; the next client's hellos " << relay.holder_hellos << ", held "
                                  << relay.held.size() << " bytes";
                }
                ASSERT_TRUE(ran);
                sent = timer_watch.sent;
                timer_watch.stale = nullptr;
            }
            dd::retransmit_test_hook.store(nullptr);
            dd::retransmitted_test_hook.store(nullptr);
            std::vector<uint8_t> held;
            {
                // what the stale timer sent, passed on to the new client before its second hello goes on
                std::unique_lock<std::mutex> g(relay.m);
                relay.changed.wait_for(g, std::chrono::seconds(60), [&] { return relay.passed_down >= relay.down_at_hold + sent; });
                held = relay.held;
            }
            EXPECT_EQ(sent, 0u) << int(v);   // the stale flight not sent again after the new client's first hello
            ASSERT_TRUE(relay.back.send(span<const byte>(reinterpret_cast<const byte*>(held.data()), held.size())));
            auto c = c3.wait();
            ASSERT_TRUE(c) << int(v) << " " << str(c.error().message());
            EXPECT_EQ(round_trip(*c, "quit"), "quit");
            (void)c->close();
            EXPECT_EQ(served.wait(), 1);
        }
        (void)l->close();
    }
}

namespace {
    // A client's datagrams to the listener and back, the listener's lost from the client's cookie hello until the
    // client sends that hello again (its flight lost once, whatever the timing); right after the cookie hello a
    // hello with another random from the same address (an off-path sender's: a copy with one byte of the random
    // changed)
    struct LossyRelay {
        sgcl::net::udp::socket front;
        sgcl::net::udp::socket back;
        std::mutex m;                   // what follows
        sgcl::net::endpoint client;
        int hellos = 0;
        bool losing = false;
        size_t lost = 0;
        async::task<> up_task, down_task;

        explicit LossyRelay(const dtls::listener& l) {
            front = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
            back = sgcl::net::udp::connect(l.local_endpoint().to_string()).value();
            up_task = async::spawn(up(this));
            down_task = async::spawn(down(this));
        }

        ~LossyRelay() {
            (void)front.close();
            (void)back.close();
            up_task.wait();
            down_task.wait();
        }

        static async::task<> up(LossyRelay* r) {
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
                bool forge = false;
                {
                    std::lock_guard<std::mutex> g(r->m);
                    r->client = d->from;
                    if (is_hello(b, d->size) && d->size > 13 + 12 + 2 + 32) {
                        ++r->hellos;
                        forge = r->hellos == 2;
                        r->losing = r->hellos == 2;   // lost from the cookie hello until its copy
                    }
                }
                (void)co_await r->back.async_send(kept_bytes(span<const byte>(buf.data(), d->size)));
                if (forge) {
                    std::vector<uint8_t> f(b, b + d->size);
                    f[13 + 12 + 2 + 5] ^= 0x5a;   // another random
                    (void)co_await r->back.async_send(kept_bytes(span<const byte>(reinterpret_cast<const byte*>(f.data()), f.size())));
                }
            }
        }

        static async::task<> down(LossyRelay* r) {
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
                bool lose = false;
                {
                    std::lock_guard<std::mutex> g(r->m);
                    to = r->client;
                    lose = r->losing;
                    r->lost += lose;
                }
                if (!lose) {
                    (void)co_await r->front.async_send_to(kept_bytes(span<const byte>(buf.data(), *n)), to);
                }
            }
        }
    };
}

// An off-path hello of another random at the address stops the incomplete handshake's timer (FIX 2), and the
// handshake's own client still recovers a lost server flight: its copy of its cookie hello is answered with the
// flight in both versions (RFC 9147 §5.8.1). Before, a 1.3 server refused that copy in the clear once it had read
// its handshake keys, its timer stopped: the client failed at its handshake_timeout (review M1)
TEST(DtlsConnection, ForgedHelloNeverStopsTheResendOfALostFlight) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto l = dtls::listen("127.0.0.1:0", server());
        ASSERT_TRUE(l);
        auto served = async::spawn(echo(*l, 1));
        auto cc = client();
        cc.min_version = cc.max_version = v;
        {
            LossyRelay relay(*l);
            dtls::options o;
            o.handshake_timeout = 20 * second;   // a safety net: the flight comes again at the client's first copy (1 s)
            auto c = dtls::client(sgcl::net::udp::connect(relay.front.local_endpoint().to_string()).value(), cc, o);
            {
                std::lock_guard<std::mutex> g(relay.m);
                EXPECT_GT(relay.lost, 0u) << int(v);   // the flight was lost once
                EXPECT_GE(relay.hellos, 3) << int(v);   // and the client sent its hello again
            }
            ASSERT_TRUE(c) << int(v) << " " << str(c.error().message());
            EXPECT_EQ(round_trip(*c, "quit"), "quit");
            (void)c->close();
            EXPECT_EQ(served.wait(), 1);
        }
        (void)l->close();
    }
}

// A server's handshake that times out sends no close_notify in the clear: one would reach whoever holds the address
// by then (a client that started there takes a plaintext alert during its handshake as its own server's: 1.2 ended
// such a client at the stale handshake's timeout). The listener's datagrams after the abandoned client's end go to
// a socket of the test's; a stateless answer to a hello sent after the stale handshake ended marks the end of what
// it sent (the same socket pair, in order). Before, 1.2 sent a plaintext close_notify (an alert record, epoch 0)
TEST(DtlsConnection, StaleHandshakeTimeoutSendsNothingInTheClear) {
    for (auto v : {tls::version::tls12, tls::version::tls13}) {
        dtls::options lo;
        lo.handshake_timeout = 1 * second;
        auto l = dtls::listen("127.0.0.1:0", server(), lo);
        ASSERT_TRUE(l);
        auto cc = client();
        cc.min_version = cc.max_version = v;
        Relay relay(*l);
        auto capture = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        abandon(relay, cc);
        auto stale = pending_at(*l);
        ASSERT_TRUE(stale);
        std::vector<uint8_t> hello;
        {
            std::lock_guard<std::mutex> g(relay.m);
            relay.redirect = capture.local_endpoint();
            ASSERT_FALSE(relay.hellos.empty());
            hello = relay.hellos.front();   // the first hello, without a cookie: answered statelessly
        }
        // the stale handshake's end: its timeout (1 s; a minute at most under load)
        for (int i = 0; i < 12000 && !stale->closed.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ASSERT_TRUE(stale->closed.load());
        ASSERT_TRUE(relay.back.send(span<const byte>(reinterpret_cast<const byte*>(hello.data()), hello.size())));
        sgcl::vector<byte> buf(65536);
        bool answered = false;
        int alerts_in_clear = 0;
        capture.set_read_deadline(sgcl::clock::now() + 30 * second);
        while (!answered) {
            auto d = capture.receive_from(buf.as_slice());
            ASSERT_TRUE(d) << int(v);
            const auto* b = reinterpret_cast<const uint8_t*>(buf.data());
            if (d->size >= 13 && b[0] == 21 && b[3] == 0 && b[4] == 0) {
                ++alerts_in_clear;
            }
            // the stateless answer: a HelloVerifyRequest (1.2) or a HelloRetryRequest (1.3), message_seq 0
            answered = d->size > 25 && b[0] == 22 && b[3] == 0 && b[4] == 0 && b[17] == 0 && b[18] == 0
                    && (b[13] == 3 || b[13] == 2);
        }
        EXPECT_EQ(alerts_in_clear, 0) << int(v);
        (void)capture.close();
        (void)l->close();
    }
}

// set_write_deadline: a send past it fails with ETIMEDOUT (is_timeout()) and sends nothing (no record sealed: the
// next message is the first the peer gets); one before it goes; set_deadline sets both; cleared, sends go again.
// Before, the write deadline was only stored: the late send went
TEST(DtlsConnection, WriteDeadline) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto l = dtls::listen("127.0.0.1:0", server());
        ASSERT_TRUE(l);
        auto served = async::spawn(echo(*l, 1));
        auto cc = client();
        cc.min_version = cc.max_version = v;
        auto c = dtls::connect(l->local_endpoint().to_string(), cc);
        ASSERT_TRUE(c) << str(c.error().message());
        const time_point past = sgcl::clock::now();
        c->set_write_deadline(past);
        EXPECT_EQ(c->write_deadline(), past);
        auto late = c->send(bytes("late"));
        ASSERT_FALSE(late) << int(v);
        EXPECT_TRUE(late.error().is_timeout());
        EXPECT_EQ(late.error().code(), std::errc::timed_out);
        auto late_async = c->async_send(kept_bytes("late")).wait();
        ASSERT_FALSE(late_async);
        EXPECT_TRUE(late_async.error().is_timeout());
        c->set_write_deadline(sgcl::clock::now() + 60 * second);
        EXPECT_EQ(round_trip(*c, "first"), "first") << int(v);   // nothing of the late sends reached the peer
        c->set_deadline(past);
        EXPECT_TRUE(c->send(bytes("late")).error().is_timeout());
        sgcl::vector<byte> buf(100);
        EXPECT_TRUE(c->receive(buf.as_slice()).error().is_timeout());
        c->set_deadline(time_point());
        EXPECT_EQ(c->write_deadline(), time_point());
        EXPECT_EQ(round_trip(*c, "quit"), "quit");
        (void)c->close();
        EXPECT_EQ(served.wait(), 1);
        (void)l->close();
    }
}

// A cookie is the peer's: another address's, one of another hello, or one changed in a byte is refused
TEST(DtlsConnection, CookieBoundToPeer) {
    dd::DtlsListenerState st;
    st.current_peer = sgcl::net::endpoint::parse(sgcl::string("192.0.2.1:5000")).value();
    uint8_t info[33] = {12};
    uint8_t cookie[255];
    const size_t n = dd::make_cookie(&st, info, sizeof info, cookie);
    ASSERT_GT(n, 0u);
    uint8_t out[64];
    size_t out_size = 0;
    EXPECT_TRUE(dd::check_cookie(&st, cookie, n, out, out_size));
    EXPECT_EQ(out_size, sizeof info);
    st.current_peer = sgcl::net::endpoint::parse(sgcl::string("192.0.2.1:5001")).value();
    EXPECT_FALSE(dd::check_cookie(&st, cookie, n, out, out_size));
    st.current_peer = sgcl::net::endpoint::parse(sgcl::string("192.0.2.1:5000")).value();
    for (size_t i = 0; i < n; ++i) {
        cookie[i] ^= 1;
        EXPECT_FALSE(dd::check_cookie(&st, cookie, n, out, out_size)) << i;
        cookie[i] ^= 1;
    }
    EXPECT_FALSE(dd::check_cookie(&st, cookie, 10, out, out_size));
}

// The listener's cookie keys (RULES 3.17; DESIGN 999 D3) are zeroed when its
// work ends: at close(), under the state's lock, never left to the
// destructor the collector runs; a cookie made before is not taken after
// and none is made. On the old code the keys stayed until the sweep and the
// cookie was still taken
TEST(DtlsConnection, CloseZeroesTheCookieKeys) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    const sgcl::tracked_ptr<dd::DtlsListenerState> st = dd::DtlsAccess::state(*l);
    st->current_peer = sgcl::net::endpoint::parse(sgcl::string("192.0.2.1:5000")).value();   // the loop's, while no datagram comes
    auto keys_zero = [&] {
        std::lock_guard<std::mutex> g(st->lock);
        const uint8_t* k = &st->keys[0][0];
        return std::all_of(k, k + sizeof st->keys, [](uint8_t b) { return b == 0; });
    };
    uint8_t info[33] = {12};
    uint8_t cookie[255];
    const size_t n = dd::make_cookie(st.get(), info, sizeof info, cookie);   // the keys made with the first cookie
    ASSERT_GT(n, 0u);
    uint8_t out[64];
    size_t out_size = 0;
    ASSERT_TRUE(dd::check_cookie(st.get(), cookie, n, out, out_size));
    EXPECT_FALSE(keys_zero());
    ASSERT_TRUE(l->close());
    EXPECT_TRUE(keys_zero());
    EXPECT_FALSE(dd::check_cookie(st.get(), cookie, n, out, out_size));
    EXPECT_EQ(dd::make_cookie(st.get(), info, sizeof info, cookie), 0u);
    EXPECT_TRUE(keys_zero());
}

// The same at the end of the listener's loop without close(): a listener
// over the program's socket, which the program closes
TEST(DtlsConnection, LoopEndZeroesTheCookieKeys) {
    auto sock = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(sock);
    auto l = dtls::listen(*sock, server());
    ASSERT_TRUE(l);
    const sgcl::tracked_ptr<dd::DtlsListenerState> st = dd::DtlsAccess::state(*l);
    st->current_peer = sgcl::net::endpoint::parse(sgcl::string("192.0.2.1:5000")).value();
    uint8_t info[33] = {12};
    uint8_t cookie[255];
    const size_t n = dd::make_cookie(st.get(), info, sizeof info, cookie);
    ASSERT_GT(n, 0u);
    auto keys_zero = [&] {
        std::lock_guard<std::mutex> g(st->lock);
        const uint8_t* k = &st->keys[0][0];
        return std::all_of(k, k + sizeof st->keys, [](uint8_t b) { return b == 0; });
    };
    EXPECT_FALSE(keys_zero());
    (void)sock->close();
    // the loop sees the socket closed and ends: waited on that condition (a net of 30 s, not a measure)
    const auto until = sgcl::clock::now() + 30 * second;
    while (!keys_zero() && sgcl::clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(keys_zero());
    uint8_t out[64];
    size_t out_size = 0;
    EXPECT_FALSE(dd::check_cookie(st.get(), cookie, n, out, out_size));
    (void)l->close();
}

// The one rule of both exporters (RFC 5705 §4, RFC 8446 §7.5 with "dtls13"
// labels; DESIGN 999 C1): a label of at most 249 bytes holding no NUL, a
// length of 1 to 255 times the suite's hash length, a context of at most
// 0xFFFF bytes; each refusal EINVAL before anything is derived, the
// association intact after. On the old code a 2000-byte label on 1.3 wrote
// past a stack array of 514 bytes, a 300-byte label wrapped HkdfLabel's
// length into wrong material, a length of 9000 on 1.3 threw inside a
// noexcept function (terminate), a context of 65541 bytes on 1.2 wrapped its
// 16-bit length, a NUL exported the shorter label's material
TEST(DtlsConnection, ExporterBoundaries) {
    struct Suite {
        const char* what;
        tls::version version;
        bool sha384;
        size_t most;
    };
    const Suite suites[] = {
        {"1.2, SHA-256", tls::version::tls12, false, 255 * 32},
        {"1.3, SHA-256", tls::version::tls13, false, 255 * 32},
        {"1.3, SHA-384", tls::version::tls13, true, 255 * 48},
    };
    for (const Suite& s : suites) {
        SCOPED_TRACE(s.what);
        auto l = dtls::listen("127.0.0.1:0", server());
        ASSERT_TRUE(l);
        auto served = async::spawn(echo(*l, 1));
        auto cc = client();
        cc.min_version = s.version;
        cc.max_version = s.version;
        if (s.sha384) {
            cc.ciphers = {tls::cipher::aes_256_gcm_sha384};
        }
        auto c = dtls::connect(l->local_endpoint().to_string(), cc);
        ASSERT_TRUE(c) << str(c.error().message());
        ASSERT_EQ(c->state().version, s.version);
        auto refused = [&](std::string_view label, span<const byte> context, size_t length) {
            auto r = c->export_keying_material(label, context, length);
            return !r && r.error().code() == std::errc::invalid_argument;
        };
        const std::vector<uint8_t> context(65541, 7);
        const span<const byte> whole(reinterpret_cast<const byte*>(context.data()), context.size());
        EXPECT_TRUE(refused("x", whole, 32));
        EXPECT_TRUE(refused("x", whole.first(0x10000), 32));
        auto widest = c->export_keying_material("x", whole.first(0xFFFF), 32);
        ASSERT_TRUE(widest);
        EXPECT_TRUE(refused("x", span<const byte>(), 0));
        EXPECT_TRUE(refused(std::string_view("EXPERIMENTAL\0x", 14), span<const byte>(), 32));
        EXPECT_TRUE(refused(std::string(300, 'L'), span<const byte>(), 32));
        EXPECT_TRUE(refused(std::string(250, 'L'), span<const byte>(), 32));
        auto longest = c->export_keying_material(std::string(249, 'L'), span<const byte>(), 32);
        ASSERT_TRUE(longest);
        EXPECT_EQ(longest->size(), 32u);
        EXPECT_TRUE(refused("x", span<const byte>(), s.most + 1));
        EXPECT_EQ(refused("x", span<const byte>(), 9000), s.most < 9000);
        auto most = c->export_keying_material("x", span<const byte>(), s.most);
        ASSERT_TRUE(most);
        EXPECT_EQ(most->size(), s.most);
        EXPECT_TRUE(refused(std::string(2000, 'L'), span<const byte>(), 32));
        // intact: the same export answers the same bytes, the association still carries messages
        auto a = c->export_keying_material("EXTRACTOR-dtls_srtp", span<const byte>(), 60);
        auto b = c->export_keying_material("EXTRACTOR-dtls_srtp", span<const byte>(), 60);
        ASSERT_TRUE(a);
        ASSERT_TRUE(b);
        EXPECT_EQ(*a, *b);
        EXPECT_EQ(round_trip(*c, "after"), "after");
        EXPECT_EQ(round_trip(*c, "quit"), "quit");
        (void)c->close();
        EXPECT_EQ(served.wait(), 1);
        (void)l->close();
    }
}

// The public methods at their edges
TEST(DtlsConnection, Boundaries) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l);
    EXPECT_FALSE(l->is_closed());
    auto served = async::spawn(echo(*l, 1));
    dtls::options o;
    o.mtu = 600;
    auto c = dtls::connect(l->local_endpoint().to_string(), client(), o);
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(c->remote_endpoint(), l->local_endpoint());
    EXPECT_NE(c->local_endpoint().port(), 0);
    const size_t max = c->max_message_size();
    EXPECT_EQ(max, 600u - 5 - 1 - 16);   // 1.3: the unified header (5), the inner type, the tag
    EXPECT_EQ(round_trip(*c, std::string(max, 'm')), std::string(max, 'm'));
    auto too_big = c->send(bytes(std::string(max + 1, 'm')));
    ASSERT_FALSE(too_big);
    EXPECT_EQ(too_big.error().code(), std::errc::message_size);
    EXPECT_EQ(round_trip(*c, ""), "");   // an empty message
    // a short buffer: the message cut to it
    ASSERT_TRUE(c->send(bytes("abcdefgh")));
    sgcl::vector<byte> small(3);
    c->set_read_deadline(sgcl::clock::now() + 10 * second);
    auto n = c->receive(small.as_slice());
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 3u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(small.data()), 3), "abc");
    // a deadline with nothing to read
    c->set_read_deadline(sgcl::clock::now() + 100 * millisecond);
    EXPECT_NE(c->read_deadline(), time_point());
    sgcl::vector<byte> buf(100);
    auto nothing = c->receive(buf.as_slice());
    ASSERT_FALSE(nothing);
    EXPECT_TRUE(nothing.error().is_timeout());
    c->set_deadline(time_point());
    EXPECT_EQ(c->read_deadline(), time_point());
    EXPECT_EQ(c->write_deadline(), time_point());
    EXPECT_EQ(round_trip(*c, "quit"), "quit");
    // close: twice is nothing; after it the operations fail
    ASSERT_TRUE(c->close());
    ASSERT_TRUE(c->close());
    EXPECT_TRUE(c->is_closed());
    EXPECT_FALSE(c->send(bytes("late")));
    EXPECT_FALSE(c->receive(buf.as_slice()));
    EXPECT_EQ(served.wait(), 1);
    ASSERT_TRUE(l->close());
    ASSERT_TRUE(l->close());
    EXPECT_TRUE(l->is_closed());
    EXPECT_FALSE(l->accept());
    // a silent server: ETIMEDOUT within the handshake's time
    auto silent = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(silent);
    dtls::options quick;
    quick.handshake_timeout = 500 * millisecond;
    quick.retransmit = 100 * millisecond;
    auto t = dtls::connect(silent->local_endpoint().to_string(), client(), quick);
    ASSERT_FALSE(t);
    EXPECT_TRUE(t.error().is_timeout()) << str(t.error().message());
    (void)silent->close();
    // a config the client cannot use; a listener without an identity
    tls::config none;
    EXPECT_FALSE(dtls::connect("127.0.0.1:9", none, quick));
    EXPECT_FALSE(dtls::listen("127.0.0.1:0", tls::config()));
    // default handles
    dtls::connection empty;
    EXPECT_FALSE(bool(empty));
    dtls::listener nol;
    EXPECT_FALSE(bool(nol));
}

// An empty connection and listener (DESIGN 1100): operator bool, == and
// the assignment work, every other operation throws the logic_error at the
// call, an async form before a task is made, and so do the functions that
// take an empty udp::socket to go on over it. On acd0cebde the first call
// ended the process with SIGSEGV (a null state read)
static_assert(!noexcept(std::declval<const dtls::connection&>().async_receive(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const dtls::connection&>().close()));
static_assert(!noexcept(std::declval<const dtls::connection&>().set_deadline(time_point())));
static_assert(!noexcept(std::declval<const dtls::listener&>().async_accept()));
static_assert(!noexcept(dtls::async_client(std::declval<sgcl::net::udp::socket>(), std::declval<tls::config>())));
static_assert(noexcept(bool(std::declval<const dtls::connection&>())));
static_assert(noexcept(std::declval<const dtls::connection&>() == std::declval<const dtls::connection&>()));
static_assert(noexcept(std::declval<const dtls::listener&>() == std::declval<const dtls::listener&>()));

namespace {
    template<class E, class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const E& e) {
            return e.what();
        }
        return {};
    }
}

TEST(DtlsConnection, AnEmptyHandleThrowsLogicError) {
    tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();
    const slice<byte> out(block, block->data(), block->size());
    const slice<const byte> in(block, block->data(), block->size());
    dtls::connection c;
    const dtls::connection ccopy = c;
    dtls::connection cmoved = c;
    const dtls::connection cafter = std::move(cmoved);
    EXPECT_FALSE(c);
    EXPECT_TRUE(c == ccopy);
    const std::string cm = "sgcl::net::dtls::connection: an operation on an empty handle (default-constructed)";
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.send(in); }), cm);
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.async_receive(out); }), cm);
    const span<const byte> context;
    for (const dtls::connection& h : {c, ccopy, cmoved, cafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.receive(out), std::logic_error);
        EXPECT_THROW((void)h.async_receive(out), std::logic_error);
        EXPECT_THROW((void)h.send(in), std::logic_error);
        EXPECT_THROW((void)h.async_send(in), std::logic_error);
        EXPECT_THROW((void)h.max_message_size(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.local_endpoint(), std::logic_error);
        EXPECT_THROW((void)h.remote_endpoint(), std::logic_error);
        EXPECT_THROW(h.set_deadline(time_point()), std::logic_error);
        EXPECT_THROW(h.set_read_deadline(time_point()), std::logic_error);
        EXPECT_THROW(h.set_write_deadline(time_point()), std::logic_error);
        EXPECT_THROW((void)h.read_deadline(), std::logic_error);
        EXPECT_THROW((void)h.write_deadline(), std::logic_error);
        EXPECT_THROW((void)h.state(), std::logic_error);
        EXPECT_THROW((void)h.srtp_profile(), std::logic_error);
        EXPECT_THROW((void)h.export_keying_material("EXPERIMENTAL x", context, 16), std::logic_error);
        EXPECT_THROW((void)h.export_keying_material("", context, 0), std::logic_error);   // the empty handle before the arguments
    }
    dtls::listener l;
    const dtls::listener lcopy = l;
    dtls::listener lmoved = l;
    const dtls::listener lafter = std::move(lmoved);
    EXPECT_FALSE(l);
    EXPECT_TRUE(l == lcopy);
    const std::string lm = "sgcl::net::dtls::listener: an operation on an empty handle (default-constructed)";
    EXPECT_EQ(thrown<std::logic_error>([&] { return l.async_accept(); }), lm);
    for (const dtls::listener& h : {l, lcopy, lmoved, lafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.accept(), std::logic_error);
        EXPECT_THROW((void)h.async_accept(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.local_endpoint(), std::logic_error);
    }
    // the functions over an empty udp::socket: its logic_error at the call
    const sgcl::net::udp::socket none;
    const std::string um = "sgcl::net::udp::socket: an operation on an empty handle (default-constructed)";
    EXPECT_EQ(thrown<std::logic_error>([&] { return dtls::client(none, client()); }), um);
    EXPECT_EQ(thrown<std::logic_error>([&] { return dtls::async_client(none, client()); }), um);
    EXPECT_EQ(thrown<std::logic_error>([&] { return dtls::listen(none, server()); }), um);
    // the assignment gives a handle an association
    auto live = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(live);
    l = *live;
    ASSERT_TRUE(l);
    EXPECT_FALSE(l.is_closed());
    EXPECT_TRUE(live->close());
    EXPECT_TRUE(l.is_closed());
}

// The end of an association's work zeroes what it kept for after the
// handshake (RULES 3.17), the association still alive: every epoch's keys
// (unmanaged: the zeroing probe's `wiped` hears of each as it is zeroed)
// and the exporter's secret (inline in the engine's managed machine: looked
// for in the managed pages, its bytes from the key log, EXPORTER_SECRET of
// 1.3, the master secret of CLIENT_RANDOM in 1.2). The collector is parked
// from before the handshake to after the scan: on the old code, which
// zeroed them only when the sweep destroyed the engine, no `wiped` is heard
// at close, the exporter is found and the export after close still answers
namespace {
    std::atomic<size_t> dtls_wiped{0};

    void on_dtls_wiped(const void*, size_t, tls::detail::ZeroingProbe::Kind k) {
        if (k == tls::detail::ZeroingProbe::wiped) {
            dtls_wiped.fetch_add(1);
        }
    }

    managed_scan::bytes_t logged_secret(const std::string& log, const std::string& label) {
        std::stringstream text(log);
        for (std::string line; std::getline(text, line);) {
            if (line.rfind(label + " ", 0) == 0) {
                const std::string hex = line.substr(line.rfind(' ') + 1);
                managed_scan::bytes_t out;
                for (size_t i = 0; i + 1 < hex.size(); i += 2) {
                    out.push_back(uint8_t(std::stoi(hex.substr(i, 2), nullptr, 16)));
                }
                return out;
            }
        }
        return {};
    }
}

TEST(DtlsConnection, SecretsZeroedAtClose) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        SCOPED_TRACE(v == tls::version::tls13 ? "DTLS 1.3" : "DTLS 1.2");
        dtls_wiped.store(0);
        tls::detail::ZeroingProbe::released.store(&on_dtls_wiped);
        std::vector<managed_scan::bytes_t> patterns;
        bool before = false, after_closed = false;
        size_t at_close = 0, before_close = 0;
        const size_t found = managed_scan::found_after(patterns, [&] {
            std::thread([&] {
                auto l = dtls::listen("127.0.0.1:0", server());
                ASSERT_TRUE(l);
                auto served = async::spawn(echo(*l, 1));
                io::buffer key_log;
                auto cc = client();
                cc.min_version = v;
                cc.max_version = v;
                cc.session_cache = tls::session_cache();   // 1.3: the client's resumption master secret kept for the tickets
                cc.key_log = io::writer(key_log);
                auto c = dtls::connect(l->local_endpoint().to_string(), cc);
                ASSERT_TRUE(c) << str(c.error().message());
                EXPECT_EQ(round_trip(*c, "x"), "x");
                before = c->export_keying_material("EXTRACTOR-dtls_srtp", {}, 60).has_value();
                EXPECT_EQ(round_trip(*c, "quit"), "quit");
                EXPECT_EQ(served.wait(), 1);   // the server's association closed
                before_close = dtls_wiped.load();
                (void)c->close();
                at_close = dtls_wiped.load();
                auto after = c->export_keying_material("EXTRACTOR-dtls_srtp", {}, 60);
                after_closed = !after && after.error().code() == io::errc::closed;
                (void)l->close();
                auto secret = logged_secret(std::string(key_log.text().as_string_view()), v == tls::version::tls13 ? "EXPORTER_SECRET" : "CLIENT_RANDOM");
                ASSERT_FALSE(secret.empty()) << "no exporter's secret in the key log";
                patterns.push_back(secret);
            }).join();
        });
        tls::detail::ZeroingProbe::released.store(nullptr);
        EXPECT_TRUE(before);
        EXPECT_TRUE(after_closed);
        EXPECT_GE(before_close, 2u);           // the server's association: its read and write epochs at least
        EXPECT_GE(at_close - before_close, 2u);   // the client's, by its close
        EXPECT_EQ(found, 0u) << "the exporter's secret in managed memory after close";
    }
}

// The end of the association's task with no close(): a client whose
// handshake runs out of time against a silent peer. The task's way out
// zeroes the engine (every epoch's keys: `wiped` for each, the epoch 0's
// read and write at least; the machine given up: `handshake` once, its
// state's secrets, the key shares, zeroed and let go) before the failed
// connect returns, as nothing else does: the connection is never made, so
// nobody closes it. The collector parked: nothing swept; on the code
// without the task's own zeroing, nothing is heard
namespace {
    std::atomic<size_t> dtls_handshakes{0};

    void on_dtls_heard(const void*, size_t, tls::detail::ZeroingProbe::Kind k) {
        if (k == tls::detail::ZeroingProbe::wiped) {
            dtls_wiped.fetch_add(1);
        } else if (k == tls::detail::ZeroingProbe::handshake) {
            dtls_handshakes.fetch_add(1);
        }
    }
}

TEST(DtlsConnection, SecretsZeroedWhenTheTaskEndsWithoutClose) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        SCOPED_TRACE(v == tls::version::tls13 ? "DTLS 1.3" : "DTLS 1.2");
        dtls_wiped.store(0);
        dtls_handshakes.store(0);
        tls::detail::ZeroingProbe::released.store(&on_dtls_heard);
        std::vector<managed_scan::bytes_t> patterns;
        bool timed_out = false;
        size_t wiped = 0, handshakes = 0;
        (void)managed_scan::found_after(patterns, [&] {
            std::thread([&] {
                auto silent = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
                ASSERT_TRUE(silent);
                dtls::options quick;
                quick.handshake_timeout = 300 * millisecond;
                quick.retransmit = 100 * millisecond;
                auto cc = client();
                cc.min_version = v;
                cc.max_version = v;
                auto t = dtls::connect(silent->local_endpoint().to_string(), cc, quick);
                wiped = dtls_wiped.load();
                handshakes = dtls_handshakes.load();
                timed_out = !t && t.error().is_timeout();
                (void)silent->close();
            }).join();
        });
        tls::detail::ZeroingProbe::released.store(nullptr);
        EXPECT_TRUE(timed_out);
        EXPECT_GE(wiped, 2u) << "the epochs' keys, by the task's end";
        EXPECT_EQ(handshakes, 1u) << "the client's machine, by the task's end";
    }
}
