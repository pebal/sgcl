//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tls::config::identity_for, a server's identity chosen per hello (Go's
// GetCertificate): the name and the protocols the hello asked for given to
// the function, its identity served (by the listener, by server() on a
// thread, by async_server() in a task), an error or an exception of it
// ending the handshake with internal_error, a slow one bounded by
// identity_for_timeout and holding its listener's places to its end, the
// handshake's timeout left to the peer's bytes, many hellos at once, resumption beside it, a hello
// without SNI, the identities of the config left for it; acme-tls/1 as
// tls-alpn-01 negotiates it; an identity its manager closed as it gave it
// asked for again.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/net/hook_throw.h>
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>
#include <src/net/tls_state.h>

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;

namespace {
    // A CA and identities of names it issues, made here
    struct Ca {
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        optional<crypto::x509::certificate> root;
        crypto::x509::certificate_pool pool;

        Ca() {
            crypto::x509::certificate_template t;
            t.common_name = "identity_for test root";
            t.is_ca = true;
            root = value_of(crypto::x509::create_certificate(t, key));
            pool.add(*root);
        }

        net::tls::identity issue(const std::string& name) const {
            auto k = crypto::p256::private_key::generate();
            crypto::x509::certificate_template t;
            t.dns_names = {string(name)};
            auto spki = k.public_key().to_pkix_der();
            auto leaf = value_of(crypto::x509::create_certificate(t, spki.as_slice(), *root, key));
            auto pem = encoding::pem("CERTIFICATE", vector<byte>(leaf.raw().begin(), leaf.raw().end())).to_string();
            auto key_pem = k.to_pem();
            return net::tls::identity(pem, key_pem.as_span());
        }
    };

    net::tls::config client_for(const Ca& ca, const std::string& name) {
        net::tls::config c;
        c.server_name = string(name);
        c.roots = ca.pool;
        return c;
    }

    // The leaf's first DNS name of what the server sent
    std::string served(const net::connection& c) {
        auto st = net::tls::state_of(c);
        if (!st || st->peer_certificates.empty() || st->peer_certificates[0].dns_names().empty()) {
            return "";
        }
        auto& n = st->peer_certificates[0].dns_names()[0];
        return std::string(n.data(), n.size());
    }

    // An accept loop answering "ok" on every connection
    async::task<> answer(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            (void)co_await c->async_write("ok\n");
            (void)co_await c->async_close();
        }
    }

    // One line of a connection, "" at its end or on an error
    std::string line_of(const net::connection& c) {
        auto l = c.read_line();
        if (!l || !*l) {
            return "";
        }
        return std::string((*l)->data(), (*l)->size());
    }

    std::string at(const net::listener& l) {
        return "127.0.0.1:" + std::to_string(l.local_endpoint().port());
    }
}

TEST(TlsIdentityFor, TheListenerServesEachNameItsIdentity) {
    Ca ca;
    auto a = ca.issue("a.test");
    auto b = ca.issue("b.test");
    std::atomic<int> calls = 0;
    net::tls::config sc;
    sc.alpn = {"h2", "http/1.1"};
    sc.identity_for = [a, b, &calls](const net::tls::client_hello& h) -> async::task<expected<net::tls::identity, io::error>> {
        calls.fetch_add(1);
        EXPECT_EQ(h.alpn.size(), 1u);
        if (h.alpn.size() == 1) {
            EXPECT_EQ(std::string(h.alpn[0].as_string_view()), "http/1.1");
        }
        co_return h.server_name == "a.test" ? a : b;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value()) << l.error().message().as_string_view();
    auto serving = async::spawn(answer(*l));
    for (std::string name : {"a.test", "b.test", "a.test"}) {
        auto cc = client_for(ca, name);
        cc.alpn = {"http/1.1"};
        auto c = net::tls::connect(string(at(*l)), cc);
        ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
        EXPECT_EQ(served(*c), name);
        EXPECT_EQ(line_of(*c), "ok");
        EXPECT_EQ(net::tls::state_of(*c)->alpn, "http/1.1");
    }
    EXPECT_EQ(calls.load(), 3);
    (void)l->close();
    serving.wait();
}

// An error of identity_for, and its exception of both kinds, end that
// handshake as for no identity (the client reads internal_error); the
// exception is told to on_error once a handshake (DESIGN 1244: before, it
// was dropped unseen) and the listener goes on; on_unhandled hears nothing
TEST(TlsIdentityFor, AnErrorEndsTheHandshakeAndTheListenerGoesOn) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    Ca ca;
    auto a = ca.issue("a.test");
    net::tls::config sc;
    hook_throw::tell_into(sc, log);
    sc.identity_for = [a](const net::tls::client_hello& h) -> async::task<expected<net::tls::identity, io::error>> {
        if (h.server_name == "refused.test") {
            co_return unexpected(io::error(std::make_error_code(std::errc::permission_denied), "identity_for", h.server_name));
        }
        if (h.server_name == "throws.test") {
            hook_throw::raise(hook_throw::kind::standard);
        }
        if (h.server_name == "other.test") {
            hook_throw::raise(hook_throw::kind::other);
        }
        co_return a;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn(answer(*l));
    for (std::string name : {"refused.test", "throws.test", "other.test"}) {
        auto c = net::tls::connect(string(at(*l)), client_for(ca, name));
        ASSERT_FALSE(c.has_value());
        EXPECT_EQ(net::tls::alert_of(c.error()), net::tls::alert::internal_error) << c.error().message().as_string_view();
        EXPECT_TRUE(net::tls::is_remote(c.error()));
    }
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() == 2; }));
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_EQ(log->at(i).find("identity_for threw"), 0u) << log->at(i);
    }
    auto ok = net::tls::connect(string(at(*l)), client_for(ca, "a.test"));
    ASSERT_TRUE(ok.has_value()) << ok.error().message().as_string_view();
    EXPECT_EQ(served(*ok), "a.test");
    (void)l->close();
    serving.wait();
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

TEST(TlsIdentityFor, ServerOnAThreadAndAsyncServerInATask) {
    Ca ca;
    auto a = ca.issue("a.test");
    net::tls::config sc;
    sc.identity_for = [a](const net::tls::client_hello&) -> async::task<expected<net::tls::identity, io::error>> {
        co_await async::sleep(std::chrono::milliseconds(5));   // a choice that waits
        co_return a;
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    // server() blocking on a thread of its own
    std::thread t([&] {
        auto c = l->accept();
        ASSERT_TRUE(c.has_value());
        auto s = net::tls::server(*c, sc);
        ASSERT_TRUE(s.has_value()) << s.error().message().as_string_view();
        EXPECT_EQ(net::tls::state_of(*s)->server_name, "a.test");
        (void)s->write("one\n");
        (void)s->close();
    });
    auto c1 = net::tls::connect(string(at(*l)), client_for(ca, "a.test"));
    ASSERT_TRUE(c1.has_value()) << c1.error().message().as_string_view();
    EXPECT_EQ(line_of(*c1), "one");
    t.join();
    // async_server in a task
    auto serving = async::spawn([](net::listener l, net::tls::config sc) -> async::task<> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        auto s = co_await net::tls::async_server(*c, sc);
        EXPECT_TRUE(s.has_value());
        if (s) {
            (void)co_await s->async_write("two\n");
            (void)co_await s->async_close();
        }
    }(*l, sc));
    auto c2 = net::tls::connect(string(at(*l)), client_for(ca, "a.test"));
    ASSERT_TRUE(c2.has_value()) << c2.error().message().as_string_view();
    EXPECT_EQ(line_of(*c2), "two");
    serving.wait();
    (void)l->close();
}

TEST(TlsIdentityFor, AConfigNeedsIdentitiesOrIdentityFor) {
    net::tls::config sc;
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_FALSE(l.has_value());
    EXPECT_EQ(l.error().code(), std::errc::invalid_argument);
    sc.identity_for = [](const net::tls::client_hello&) -> async::task<expected<net::tls::identity, io::error>> {
        co_return unexpected(io::error(std::make_error_code(std::errc::permission_denied), "identity_for"));
    };
    auto l2 = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l2.has_value());
    (void)l2->close();
}

namespace {
    // A choice that answers only once the test lets it go (`state` 1), then
    // marks its end (2); 20 s a net, which only a handshake that waits for
    // the choice reaches (DESIGN 1244). Its state in the frame: the
    // parameters, not a lambda's captures
    async::task<expected<net::tls::identity, io::error>> held_choice(net::tls::identity a, tracked_ptr<std::atomic<int>> state) {
        for (int i = 0; i < 4000 && state->load() == 0; ++i) {
            co_await async::sleep(std::chrono::milliseconds(5));
        }
        state->store(2);
        co_return a;
    }
}

// The choice's bound, identity_for_timeout, unset here and so
// handshake_timeout's 300 ms, ends async_server's handshake while
// identity_for's task still runs (DESIGN 1244): the transport is closed at
// the bound, so the client's connect fails while the choice is still held;
// outside a listener nothing holds a place for the choice, so async_server
// returns only once the choice has ended (round 2: the caller's own wait
// is the place, as before the package). The signal is the order of the
// ends, not a time. The choice gives back the identity's use it took;
// on_error hears of the timeout once
TEST(TlsIdentityFor, ASlowChoiceIsBoundedByTheHandshakeTimeout) {
    Ca ca;
    auto a = ca.issue("a.test");
    tracked_ptr log = make_tracked<hook_throw::Log>();
    net::tls::config sc;
    sc.handshake_timeout = std::chrono::milliseconds(300);
    hook_throw::tell_into(sc, log);
    tracked_ptr state = make_tracked<std::atomic<int>>(0);   // shared with the choice's frame
    sc.identity_for = [a, state](const net::tls::client_hello&) {
        return held_choice(a, state);
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn([](net::listener l, net::tls::config sc) -> async::task<expected<net::connection, io::error>> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return unexpected(c.error());
        }
        co_return co_await net::tls::async_server(*c, sc);
    }(*l, sc));
    auto cc = client_for(ca, "a.test");
    cc.handshake_timeout = std::chrono::seconds(5);
    auto c = net::tls::connect(string(at(*l)), cc);
    EXPECT_FALSE(c.has_value());
    EXPECT_EQ(state->load(), 0) << "the peer let go at the bound, the choice still held";
    EXPECT_FALSE(serving.done()) << "async_server returns only once the choice has ended";
    state->store(1);   // the choice let go now
    auto s = serving.wait();
    EXPECT_EQ(state->load(), 2) << "async_server returned after the choice's end";
    ASSERT_FALSE(s.has_value());
    EXPECT_EQ(s.error().code(), std::errc::timed_out);
    EXPECT_TRUE(test_wait::eventually([&] {
        return (net::tls::detail::IdentityAccess::state(a).handshakes.load(std::memory_order_acquire) & net::tls::detail::IdentityState::Count) == 0;
    })) << "the late choice's use of the identity given back";
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() >= 1; }));
    EXPECT_EQ(log->size(), 1u);
    EXPECT_EQ(log->at(0), "identity_for gave no answer within identity_for_timeout");
    (void)l->close();
}

namespace {
    // The choices running now and the most that ran at once
    struct Running {
        std::atomic<int> now = 0;
        std::atomic<int> most = 0;
    };

    // held_choice, counted in `r` from its start to its end
    async::task<expected<net::tls::identity, io::error>> counted_choice(net::tls::identity a, tracked_ptr<std::atomic<int>> state, tracked_ptr<Running> r) {
        const int n = r->now.fetch_add(1) + 1;
        int m = r->most.load();
        while (n > m && !r->most.compare_exchange_weak(m, n)) {
        }
        auto out = co_await held_choice(a, state);
        r->now.fetch_sub(1);
        co_return out;
    }

    // config::identity_for_timeout set where the config has it (DESIGN
    // 1244, round 1), so that the tests also build on the code before it,
    // where they fail
    template<class C>
    bool set_identity_for_timeout(C& c, duration d) {
        if constexpr (requires { c.identity_for_timeout = d; }) {
            c.identity_for_timeout = d;
            return true;
        }
        return false;
    }
}

// A choice that passed its bound runs on and holds its handshake's places
// to its end (DESIGN 1244, round 1): the choices running at once stay
// within max_handshakes, and within the address's share, whatever became
// of their handshakes. Eight clients, one after another, each handshake's
// choice held: the first two end at their bound and their choices keep
// the two places, the next six are refused at the accept, no choice of
// theirs started (before, each handshake gave its places back at its
// bound, and all eight choices ran at once). Once the choices are let go
// and end, the places are free and a client is served
TEST(TlsIdentityFor, ASlowChoiceHoldsItsPlaces) {
    struct Case {
        uint32_t max_handshakes;
        uint32_t per_address;
    };
    for (const Case k : {Case{2, 0}, Case{0, 2}}) {
        SCOPED_TRACE(testing::Message() << "max_handshakes " << k.max_handshakes << ", per address " << k.per_address);
        Ca ca;
        auto a = ca.issue("a.test");
        tracked_ptr log = make_tracked<hook_throw::Log>();
        net::tls::config sc;
        sc.handshake_timeout = std::chrono::milliseconds(100);
        sc.max_handshakes = k.max_handshakes;
        sc.max_handshakes_per_address = k.per_address;
        hook_throw::tell_into(sc, log);
        tracked_ptr state = make_tracked<std::atomic<int>>(0);
        tracked_ptr running = make_tracked<Running>();
        sc.identity_for = [a, state, running](const net::tls::client_hello&) {
            return counted_choice(a, state, running);
        };
        auto l = net::tls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l.has_value());
        auto serving = async::spawn(answer(*l));
        auto cc = client_for(ca, "a.test");
        cc.handshake_timeout = std::chrono::seconds(5);
        for (int i = 0; i < 8; ++i) {
            auto c = net::tls::connect(string(at(*l)), cc);
            EXPECT_FALSE(c.has_value()) << "client " << i;
        }
        EXPECT_EQ(running->most.load(), 2) << "the choices running at once";
        EXPECT_EQ(running->now.load(), 2) << "the two held choices";
        EXPECT_EQ(state->load(), 0);
        state->store(1);
        ASSERT_TRUE(test_wait::eventually([&] { return running->now.load() == 0; }));
        EXPECT_TRUE(test_wait::eventually([&] {
            return (net::tls::detail::IdentityAccess::state(a).handshakes.load(std::memory_order_acquire) & net::tls::detail::IdentityState::Count) == 0;
        })) << "the late choices' uses of the identity given back";
        // the places come back as the choices end (a condition: the last
        // holder's release runs after the count dropped)
        bool served = false;
        ASSERT_TRUE(test_wait::eventually([&] {
            auto c = net::tls::connect(string(at(*l)), cc);
            served = c.has_value() && line_of(*c) == "ok";
            return served;
        }));
        EXPECT_EQ(running->most.load(), 2);
        EXPECT_EQ(log->size(), 2u) << "on_error told of the two bounds passed";
        (void)l->close();
        serving.wait();
    }
}

// The two timeouts count apart (DESIGN 1244, round 1): a choice slower
// than handshake_timeout and within identity_for_timeout is served, the
// handshake's deadline moved on by the choice's time; a peer that sends
// nothing is cut at handshake_timeout although identity_for_timeout is
// long (the choice never starts). The choice waits three handshake
// timeouts by a sleep, a lower bound, so it is slower than the
// handshake's timeout under any load; 20 s of identity_for_timeout a net
TEST(TlsIdentityFor, TheTwoTimeoutsCountApart) {
    Ca ca;
    auto a = ca.issue("a.test");
    tracked_ptr<std::atomic<int>> calls = make_tracked<std::atomic<int>>(0);
    net::tls::config sc;
    sc.handshake_timeout = std::chrono::milliseconds(300);
    EXPECT_TRUE(set_identity_for_timeout(sc, std::chrono::milliseconds(20000)));   // on the code before it, the choice bounded by handshake_timeout: the connect below fails
    sc.identity_for = [a, calls](const net::tls::client_hello&) -> async::task<expected<net::tls::identity, io::error>> {
        calls->fetch_add(1);
        co_await async::sleep(std::chrono::milliseconds(900));
        co_return a;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn(answer(*l));
    auto cc = client_for(ca, "a.test");
    cc.handshake_timeout = std::chrono::seconds(20);
    auto c = net::tls::connect(string(at(*l)), cc);
    ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
    EXPECT_EQ(line_of(*c), "ok");
    EXPECT_EQ(calls->load(), 1);
    // a peer that sends nothing: the server ends the connection at its
    // handshake_timeout, the read sees the end (its own 15 s a net, below
    // identity_for_timeout's 20 s)
    auto raw = net::tcp::connect(string(at(*l)));
    ASSERT_TRUE(raw.has_value());
    raw->set_deadline(sgcl::clock::now() + std::chrono::seconds(15));
    std::array<byte, 16> room;
    auto got = raw->read(span<byte>(room));
    EXPECT_TRUE(!got || *got == 0) << "the server ended the silent peer's connection";
    if (!got) {
        EXPECT_NE(got.error().code(), std::errc::timed_out) << got.error().message().as_string_view();
    }
    EXPECT_EQ(calls->load(), 1) << "no choice for a peer that sent no hello";
    (void)raw->close();
    (void)l->close();
    serving.wait();
}

// The same on the blocking form, server() on a thread of its own: the
// client let go at the bound, server() returning once the choice has
// ended; what the thread saw goes back as plain data
TEST(TlsIdentityFor, ASlowChoiceIsBoundedOnTheBlockingServer) {
    Ca ca;
    auto a = ca.issue("a.test");
    tracked_ptr log = make_tracked<hook_throw::Log>();
    net::tls::config sc;
    sc.handshake_timeout = std::chrono::milliseconds(300);
    hook_throw::tell_into(sc, log);
    tracked_ptr state = make_tracked<std::atomic<int>>(0);
    sc.identity_for = [a, state](const net::tls::client_hello&) {
        return held_choice(a, state);
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    std::atomic<bool> returned = false;
    std::atomic<int> state_at_return = -1;
    std::atomic<bool> timed_out = false;
    std::thread t([&] {
        auto c = l->accept();
        if (!c) {
            return;
        }
        auto s = net::tls::server(*c, sc);
        state_at_return = state->load();
        timed_out = !s.has_value() && s.error().code() == std::errc::timed_out;
        returned = true;
    });
    auto cc = client_for(ca, "a.test");
    cc.handshake_timeout = std::chrono::seconds(5);
    auto c = net::tls::connect(string(at(*l)), cc);
    EXPECT_FALSE(c.has_value());
    EXPECT_EQ(state->load(), 0) << "the peer let go at the bound, the choice still held";
    EXPECT_FALSE(returned.load()) << "server() returns only once the choice has ended";
    state->store(1);
    t.join();
    EXPECT_EQ(state_at_return.load(), 2);
    EXPECT_TRUE(timed_out.load());
    EXPECT_TRUE(test_wait::eventually([&] {
        return (net::tls::detail::IdentityAccess::state(a).handshakes.load(std::memory_order_acquire) & net::tls::detail::IdentityState::Count) == 0;
    })) << "the late choice's use of the identity given back";
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() >= 1; }));
    EXPECT_EQ(log->size(), 1u);
    (void)l->close();
}

// The STARTTLS shape (smtp, imap and pop3 call async_server inside a
// session, one session at a time here): with no listener's place, a choice
// past identity_for_timeout holds its session to its end, so the sessions'
// own caps bound the choices running at once (DESIGN 1244, round 2; on
// round 1 each session ended at the bound and freed its place while its
// choice ran on: six clients, six choices at once). Six clients one after
// another, the choices held: at most one runs; the first client is let go
// at the bound, the next wait for the session and give up at their own
// timeout. Once the choices are let go, a client is served
TEST(TlsIdentityFor, AChoiceOutsideAListenerHoldsItsSession) {
    Ca ca;
    auto a = ca.issue("a.test");
    tracked_ptr log = make_tracked<hook_throw::Log>();
    net::tls::config sc;
    sc.handshake_timeout = std::chrono::milliseconds(100);
    hook_throw::tell_into(sc, log);
    tracked_ptr state = make_tracked<std::atomic<int>>(0);
    tracked_ptr running = make_tracked<Running>();
    sc.identity_for = [a, state, running](const net::tls::client_hello&) {
        return counted_choice(a, state, running);
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn([](net::listener l, net::tls::config sc) -> async::task<> {
        for (;;) {   // one session at a time, as a server of max_connections 1
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            auto s = co_await net::tls::async_server(*c, sc);
            if (s) {
                (void)co_await s->async_write("ok\n");
                (void)co_await s->async_close();
            }
        }
    }(*l, sc));
    auto cc = client_for(ca, "a.test");
    cc.handshake_timeout = std::chrono::milliseconds(400);
    for (int i = 0; i < 6; ++i) {
        auto c = net::tls::connect(string(at(*l)), cc);
        EXPECT_FALSE(c.has_value()) << "client " << i;
    }
    EXPECT_EQ(running->most.load(), 1) << "the choices running at once";
    EXPECT_EQ(state->load(), 0);
    state->store(1);
    ASSERT_TRUE(test_wait::eventually([&] { return running->now.load() == 0; }));
    cc.handshake_timeout = std::chrono::seconds(5);
    bool served = false;
    ASSERT_TRUE(test_wait::eventually([&] {
        auto c = net::tls::connect(string(at(*l)), cc);
        served = c.has_value() && line_of(*c) == "ok";
        return served;
    }));
    EXPECT_LE(running->most.load(), 1);
    EXPECT_TRUE(test_wait::eventually([&] {
        return (net::tls::detail::IdentityAccess::state(a).handshakes.load(std::memory_order_acquire) & net::tls::detail::IdentityState::Count) == 0;
    }));
    (void)l->close();
    serving.wait();
}

// handshake_timeout and identity_for_timeout of duration::max() are no
// limit (DESIGN 1244, round 2): the handshake's deadline, moved on by the
// choice's time, saturates at time_point::max() (on round 1 a
// handshake_timeout of max() wrapped it into the past, and every handshake
// with an identity_for failed). A choice of 30 ms, served each way
TEST(TlsIdentityFor, TimeoutsOfNoLimitServeAChoice) {
    struct Case {
        bool handshake_max;
        bool choice_max;
    };
    for (const Case k : {Case{true, false}, Case{false, true}, Case{true, true}}) {
        SCOPED_TRACE(testing::Message() << "handshake_timeout " << (k.handshake_max ? "max" : "10 s") << ", identity_for_timeout " << (k.choice_max ? "max" : "unset"));
        Ca ca;
        auto a = ca.issue("a.test");
        net::tls::config sc;
        if (k.handshake_max) {
            sc.handshake_timeout = duration::max();
        }
        if (k.choice_max) {
            EXPECT_TRUE(set_identity_for_timeout(sc, duration::max()));
        }
        sc.identity_for = [a](const net::tls::client_hello&) -> async::task<expected<net::tls::identity, io::error>> {
            co_await async::sleep(std::chrono::milliseconds(30));
            co_return a;
        };
        for (bool listener : {true, false}) {
            SCOPED_TRACE(listener ? "listen" : "async_server");
            optional<net::listener> l;
            optional<async::task<>> serving;
            if (listener) {
                l = value_of(net::tls::listen("127.0.0.1:0", sc));
                serving = async::spawn(answer(*l));
            } else {
                l = value_of(net::tcp::listen("127.0.0.1:0"));
                serving = async::spawn([](net::listener l, net::tls::config sc) -> async::task<> {
                    auto c = co_await l.async_accept();
                    if (!c) {
                        co_return;
                    }
                    auto s = co_await net::tls::async_server(*c, sc);
                    if (s) {
                        (void)co_await s->async_write("ok\n");
                        (void)co_await s->async_close();
                    }
                }(*l, sc));
            }
            auto c = net::tls::connect(string(at(*l)), client_for(ca, "a.test"));
            ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
            EXPECT_EQ(line_of(*c), "ok");
            (void)l->close();
            serving->wait();
        }
    }
}

TEST(TlsIdentityFor, ManyHellosAtOnce) {
    Ca ca;
    auto a = ca.issue("a.test");
    std::atomic<int> calls = 0;
    net::tls::config sc;
    sc.identity_for = [a, &calls](const net::tls::client_hello&) -> async::task<expected<net::tls::identity, io::error>> {
        calls.fetch_add(1);
        co_await async::yield();
        co_return a;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn(answer(*l));
    const std::string where = at(*l);
    std::atomic<int> ok = 0;
    {
        async::wait_group wg;
        for (int i = 0; i < 32; ++i) {
            wg.add();
            async::go([](net::tls::config cc, string where, async::wait_group wg, std::atomic<int>* ok) -> async::task<> {
                auto c = co_await net::tls::async_connect(where, cc);
                if (c) {
                    auto line = co_await c->async_read_line();
                    if (line && *line && **line == "ok") {
                        ok->fetch_add(1);
                    }
                }
                wg.done();
            }(client_for(ca, "a.test"), string(where), wg, &ok));
        }
        wg.wait();
    }
    EXPECT_EQ(ok.load(), 32);
    EXPECT_EQ(calls.load(), 32);
    (void)l->close();
    serving.wait();
}

TEST(TlsIdentityFor, ResumptionAndAHelloWithoutSni) {
    Ca ca;
    auto a = ca.issue("a.test");
    std::atomic<int> no_sni = 0;
    net::tls::config sc;
    sc.identity_for = [a, &no_sni](const net::tls::client_hello& h) -> async::task<expected<net::tls::identity, io::error>> {
        if (h.server_name.empty()) {
            no_sni.fetch_add(1);
        }
        co_return a;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn(answer(*l));
    auto cc = client_for(ca, "a.test");
    cc.session_cache = net::tls::session_cache();
    for (int i = 0; i < 2; ++i) {
        auto c = net::tls::connect(string(at(*l)), cc);
        ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
        EXPECT_EQ(line_of(*c), "ok");
        EXPECT_EQ(net::tls::state_of(*c)->resumed, i == 1);
    }
    // an address as the client's name: no SNI is sent (RFC 6066 §3)
    net::tls::config by_address;
    by_address.server_name = "127.0.0.1";
    by_address.insecure_skip_verify = true;
    auto c = net::tls::connect(string(at(*l)), by_address);
    ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
    EXPECT_EQ(no_sni.load(), 1);
    (void)l->close();
    serving.wait();
}

TEST(TlsIdentityFor, AcmeTls1IsNegotiatedForTheValidator) {
    Ca ca;
    auto a = ca.issue("a.test");
    auto challenge = ca.issue("a.test");
    net::tls::config sc;
    sc.alpn = {"h2", "http/1.1", "acme-tls/1"};
    sc.identity_for = [a, challenge](const net::tls::client_hello& h) -> async::task<expected<net::tls::identity, io::error>> {
        co_return h.alpn.size() == 1 && h.alpn[0] == "acme-tls/1" ? challenge : a;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value());
    auto serving = async::spawn(answer(*l));
    auto validator = client_for(ca, "a.test");
    validator.alpn = {"acme-tls/1"};
    auto c = net::tls::connect(string(at(*l)), validator);
    ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
    auto st = net::tls::state_of(*c);
    EXPECT_EQ(st->alpn, "acme-tls/1");
    EXPECT_TRUE(st->peer_certificates[0] == challenge.certificates()[0]);
    auto browser = client_for(ca, "a.test");
    browser.alpn = {"h2", "http/1.1"};
    auto b = net::tls::connect(string(at(*l)), browser);
    ASSERT_TRUE(b.has_value());
    EXPECT_EQ(net::tls::state_of(*b)->alpn, "h2");
    EXPECT_TRUE(net::tls::state_of(*b)->peer_certificates[0] == a.certificates()[0]);
    (void)l->close();
    serving.wait();
}

// RFC 6066 §3 (net-tls 6 of the audit): the server name is sent without a
// trailing dot, as Go's hostnameInSNI; the certificate is still checked for
// the name as given ("a.test." is a.test). A name over 253 bytes (the dot
// apart) is the config's error before anything is sent
TEST(TlsIdentityFor, TheServerNameIsSentWithoutItsTrailingDot) {
    Ca ca;
    auto a = ca.issue("a.test");
    std::mutex m;
    std::vector<std::string> seen;
    net::tls::config sc;
    sc.identity_for = [a, &m, &seen](const net::tls::client_hello& h) -> async::task<expected<net::tls::identity, io::error>> {
        {
            std::lock_guard<std::mutex> g(m);
            seen.emplace_back(h.server_name.as_string_view());
        }
        co_return a;
    };
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value()) << l.error().message().as_string_view();
    auto serving = async::spawn(answer(*l));
    for (std::string name : {"a.test.", "a.test"}) {
        auto c = net::tls::connect(string(at(*l)), client_for(ca, name));
        ASSERT_TRUE(c.has_value()) << name << ": " << c.error().message().as_string_view();
        EXPECT_EQ(line_of(*c), "ok");
        EXPECT_EQ(std::string(net::tls::state_of(*c)->server_name.as_string_view()), name);   // the state keeps the name as given
    }
    {
        std::lock_guard<std::mutex> g(m);
        ASSERT_EQ(seen.size(), 2u);
        EXPECT_EQ(seen[0], "a.test");
        EXPECT_EQ(seen[1], "a.test");
    }
    // 253 bytes, and 253 with the dot: taken (the certificate is a.test's,
    // so the check of the name fails, not the config); 254: the config's error
    const std::string label(63, 'n');
    const std::string longest = label + "." + label + "." + label + "." + std::string(61, 'n');
    ASSERT_EQ(longest.size(), 253u);
    for (std::string name : {longest, longest + "."}) {
        auto c = net::tls::connect(string(at(*l)), client_for(ca, name));
        ASSERT_FALSE(c.has_value());
        EXPECT_NE(c.error().code(), std::errc::invalid_argument) << c.error().message().as_string_view();
    }
    for (std::string name : {longest + "n", longest + "n."}) {
        auto c = net::tls::connect(string(at(*l)), client_for(ca, name));
        ASSERT_FALSE(c.has_value());
        EXPECT_EQ(c.error().code(), std::errc::invalid_argument) << c.error().message().as_string_view();
    }
    (void)l->close();
    serving.wait();
}

// An identity its manager closed between giving it and the handshake's
// taking of its use (acme::manager's replacement; DESIGN 1145) is asked for
// again, up to four answers; past them the handshake ends as on the
// function's error. The function here retires (as the manager does) the
// first k identities it gives before giving them. Each identity names
// itself (n<i>.test beside example.test), so the client tells which one it
// was served; every identity's word of uses is 0 after the handshake, the
// retired ones' with Retired alone. White-box: the word and
// retire_identity are src/net/tls_state.h's
namespace {
    struct Answers {
        std::atomic<int> calls = 0;
        std::atomic<int> retire_first = 0;
        vector<net::tls::identity> given;
    };

    net::tls::identity issue_numbered(const Ca& ca, int i) {
        auto k = crypto::p256::private_key::generate();
        crypto::x509::certificate_template t;
        t.dns_names = {string("example.test"), string("n" + std::to_string(i) + ".test")};
        auto spki = k.public_key().to_pkix_der();
        auto leaf = value_of(crypto::x509::create_certificate(t, spki.as_slice(), *ca.root, ca.key));
        return value_of(net::tls::identity::from_key(crypto::x509::chain{leaf}, k));
    }

    // The second DNS name of what the server sent: n<i>.test
    std::string served_number(const net::connection& c) {
        auto st = net::tls::state_of(c);
        if (!st || st->peer_certificates.empty() || st->peer_certificates[0].dns_names().size() < 2) {
            return "";
        }
        auto& n = st->peer_certificates[0].dns_names()[1];
        return std::string(n.data(), n.size());
    }

    uint64_t uses_of(const net::tls::identity& id) {
        return net::tls::detail::IdentityAccess::state(id).handshakes.load(std::memory_order_acquire);
    }

    // Every identity's count of uses back to 0: the server's handshake
    // gives its use back as it ends, after the client's end for a failed
    // one (a condition waited on; 30 s is a net)
    bool uses_given_back(const Answers& a) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;) {
            bool none = true;
            for (auto& id : a.given) {
                none = none && (uses_of(id) & net::tls::detail::IdentityState::Count) == 0;
            }
            if (none) {
                return true;
            }
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

TEST(TlsIdentityFor, AnIdentityClosedAsItWasGivenIsAskedForAgain) {
    using net::tls::detail::IdentityState;
    Ca ca;
    Ca other;   // the root of a client that refuses the server's certificate
    struct Case {
        int retire_first;
        bool trusted;
        int calls;           // identity_for's calls the handshake made
        const char* served;  // the identity the client got; "" for a failed handshake
    };
    const Case cases[] = {
        {0, true, 1, "n0.test"},    // none retired
        {1, true, 2, "n1.test"},    // the first answer retired
        {3, true, 4, "n3.test"},    // three answers retired
        {8, true, 4, ""},           // every answer retired: four calls, then internal_error
        {0, false, 1, ""},          // none retired, the client refuses the certificate
    };
    for (const Case& k : cases) {
        SCOPED_TRACE(testing::Message() << "retired " << k.retire_first << (k.trusted ? ", trusted" : ", refused by the client"));
        tracked_ptr<Answers> a = make_tracked<Answers>();
        a->retire_first = k.retire_first;
        for (int i = 0; i < 8; ++i) {
            a->given.push_back(issue_numbered(ca, i));
        }
        net::tls::config sc;
        sc.identity_for = [a](const net::tls::client_hello&) -> async::task<expected<net::tls::identity, io::error>> {
            const int n = a->calls.fetch_add(1);
            net::tls::identity id = a->given[size_t(n)];
            if (n < a->retire_first.load()) {
                net::tls::detail::retire_identity(id);   // its manager replaced it between the answer and the taking
            }
            co_return id;
        };
        auto l = net::tls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l.has_value()) << l.error().message().as_string_view();
        auto serving = async::spawn(answer(*l));
        auto c = net::tls::connect(string(at(*l)), client_for(k.trusted ? ca : other, "example.test"));
        if (*k.served) {
            ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
            EXPECT_EQ(served_number(*c), k.served);
            EXPECT_EQ(line_of(*c), "ok");
            (void)c->close();
        } else {
            ASSERT_FALSE(c.has_value());
            if (k.trusted) {
                EXPECT_EQ(net::tls::alert_of(c.error()), net::tls::alert::internal_error) << c.error().message().as_string_view();
                EXPECT_TRUE(net::tls::is_remote(c.error()));
            }
        }
        EXPECT_EQ(a->calls.load(), k.calls);
        EXPECT_TRUE(uses_given_back(*a));
        for (int i = 0; i < 8; ++i) {
            const bool retired = i < k.retire_first && i < k.calls;
            EXPECT_EQ(uses_of(a->given[size_t(i)]), retired ? IdentityState::Retired : uint64_t(0)) << "identity " << i;
        }
        if (k.retire_first == 8) {
            // the listener goes on: the fifth answer, not retired, is served
            a->retire_first = 4;
            auto again = net::tls::connect(string(at(*l)), client_for(ca, "example.test"));
            ASSERT_TRUE(again.has_value()) << again.error().message().as_string_view();
            EXPECT_EQ(served_number(*again), "n4.test");
            EXPECT_EQ(line_of(*again), "ok");
            (void)again->close();
            EXPECT_TRUE(uses_given_back(*a));
            EXPECT_EQ(a->calls.load(), 5);
        }
        (void)l->close();
        serving.wait();
    }
}
