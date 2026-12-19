//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The order of the client's PDUs around a bind and StartTLS (DESIGN 1055).
// RFC 4511 §4.2.1: "After sending a BindRequest, clients MUST NOT send
// further LDAP PDUs until receiving the BindResponse." A bind started while
// operations are in flight is held back until every one of them has ended
// (its last message, or its timeout), and is then the next PDU; while its
// response is awaited every call waits, and the AbandonRequest of an
// operation given up meanwhile follows the BindResponse. On d74d41f7f the
// BindRequest went out at once, beside a search in flight, and a call made
// during a bind sent its request before the BindResponse. StartTLS checks
// that nothing is in flight and registers itself under one hold of the
// state's lock, so no call slips in between (on d74d41f7f two holds). The
// assertions are the order in which the server reads the PDUs, each wait
// on a condition (the client's state, the server's socket), never on time.
#include <tests/net/ldap/peer.h>
#include <src/net/ldap/client_state.h>
#include <sgcl/async/timer.h>
#include <tests/common/temp_dir.h>

#include <atomic>
#include <string>
#include <thread>

using namespace ldap_test;
using namespace std::chrono_literals;

namespace {
    const tracked_ptr<ld::LdapClientState>& state_of(ldap::client& c) {
        return sgcl::detail::HandleWord::word(c);
    }

    // The calls the client holds back (behind a bind, or a bind behind the
    // operations in flight); a state that holds none back has no such list
    // and answers 0, so that the test reads the same against the old code
    // in the check that it fails there (RULES §7)
    template<class S>
    size_t held_back(S& s) {
        if constexpr (requires { s.held.size(); }) {
            std::lock_guard g(s.lock);
            return s.held.size();
        } else {
            return 0;
        }
    }

    // The client has held a call back, or has sent something: what a test
    // waits for before it looks whether a PDU went out
    bool settled(Wire& w, ldap::client& c, size_t held) {
        return test_wait::eventually([&] { return w.has_bytes() || held_back(*state_of(c)) == held; });
    }

    // The three forms that send a BindRequest
    using BindForm = async::task<expected<void, io::error>> (*)(const ldap::client&);

    async::task<expected<void, io::error>> simple(const ldap::client& c) {
        return c.async_bind(sgcl::string("cn=admin,dc=example,dc=com"), sgcl::crypto::secret_text("s3cret"));
    }

    async::task<expected<void, io::error>> plain(const ldap::client& c) {
        return c.async_bind_plain(sgcl::string("admin"), sgcl::crypto::secret_text("s3cret"));
    }

    async::task<expected<void, io::error>> external(const ldap::client& c) {
        return c.async_bind_external();
    }

    const BindForm forms[] = {simple, plain, external};

    std::string search_done(int32_t id) {
        return message(id, final_op(ld::op::search_done));
    }

    std::string bind_response(int32_t id, uint8_t code = 0) {
        return message(id, final_op(ld::op::bind_response, code));
    }

    async::task<expected<ldap::search_result, io::error>> search_of(const ldap::client& c) {
        return c.async_search(sgcl::string("dc=example,dc=com"), sgcl::string("(objectClass=*)"));
    }
}

// A bind started while a search is in flight is held back: the server reads
// the BindRequest only once it has answered the search, and both calls
// succeed (on d74d41f7f the BindRequest went out at once)
TEST(LdapOrder, ABindWaitsForTheOperationsInFlight) {
    for (BindForm bind : forms) {
        Peer p;
        auto searching = async::spawn(search_of(p.client));
        Request s = p.read();
        ASSERT_EQ(s.tag, ld::op::search_request);
        auto binding = async::spawn(bind(p.client));
        ASSERT_TRUE(settled(p, p.client, 1));
        EXPECT_FALSE(p.has_bytes()) << "a PDU went out beside the search in flight";
        ASSERT_TRUE(p.write(search_done(s.id)));
        Request b = p.read();
        EXPECT_EQ(b.tag, ld::op::bind_request);
        ASSERT_TRUE(p.write(bind_response(b.id)));
        auto found = searching.wait();
        EXPECT_TRUE(found) << str(found.error().message());
        auto bound = binding.wait();
        EXPECT_TRUE(bound) << str(bound.error().message());
    }
}

// A call made while a bind awaits its response waits for it: the server
// reads the call's request only once it has answered the bind, whether the
// bind succeeded or was refused (a refused bind leaves the session as it
// was); on d74d41f7f the request went out before the BindResponse
TEST(LdapOrder, ACallDuringABindWaitsForItsResponse) {
    for (uint8_t code : {uint8_t(0), uint8_t(49)}) {
        for (BindForm bind : forms) {
            Peer p;
            auto binding = async::spawn(bind(p.client));
            Request b = p.read();
            ASSERT_EQ(b.tag, ld::op::bind_request);
            auto asking = async::spawn(p.client.async_who_am_i());
            ASSERT_TRUE(settled(p, p.client, 1));
            EXPECT_FALSE(p.has_bytes()) << "a PDU went out before the BindResponse";
            ASSERT_TRUE(p.write(bind_response(b.id, code)));
            Request e = p.read();
            EXPECT_EQ(e.tag, ld::op::extended_request);
            ASSERT_TRUE(p.write(message(e.id, extended_op("dn:x"))));
            auto bound = binding.wait();
            EXPECT_EQ(bool(bound), code == 0);
            if (!bound) {
                EXPECT_EQ(bound.error().code(), ldap::errc::invalid_credentials);
            }
            auto who = asking.wait();
            ASSERT_TRUE(who) << str(who.error().message());
            EXPECT_EQ(str(*who), "dn:x");
        }
    }
}

// Two binds behind a search: each held until the one before it has its
// response, the second through a moved-from copy of the handle (the same
// session, RULES §4)
TEST(LdapOrder, TwoBindsInTurn) {
    Peer p;
    auto searching = async::spawn(search_of(p.client));
    Request s = p.read();
    ASSERT_EQ(s.tag, ld::op::search_request);
    auto first = async::spawn(simple(p.client));
    ASSERT_TRUE(settled(p, p.client, 1));
    ldap::client copy = p.client;
    ldap::client taker = std::move(copy);
    auto second = async::spawn(plain(copy));
    ASSERT_TRUE(settled(p, p.client, 2));
    EXPECT_FALSE(p.has_bytes()) << "a PDU went out beside the search in flight";
    ASSERT_TRUE(p.write(search_done(s.id)));
    Request b1 = p.read();
    EXPECT_EQ(b1.tag, ld::op::bind_request);
    ASSERT_TRUE(settled(p, p.client, 1));
    EXPECT_FALSE(p.has_bytes()) << "a PDU went out before the first BindResponse";
    ASSERT_TRUE(p.write(bind_response(b1.id)));
    Request b2 = p.read();
    EXPECT_EQ(b2.tag, ld::op::bind_request);
    EXPECT_NE(b2.id, b1.id);
    ASSERT_TRUE(p.write(bind_response(b2.id)));
    EXPECT_TRUE(searching.wait());
    EXPECT_TRUE(first.wait());
    EXPECT_TRUE(second.wait());
    EXPECT_TRUE(taker == p.client);
}

// The search's timeout falls while the bind held behind it waits: the search
// ends at its timeout, the bind goes out, and the search's AbandonRequest
// follows the BindResponse; the session goes on. The module's clock is the
// test's (manual_clock), so the order of the deadlines is the test's
TEST(LdapOrder, AnAbandonFallingDueDuringABindFollowsItsResponse) {
    sgcl::async::manual_clock clock;
    clock.install();
    {
        Peer p(10s);
        auto searching = async::spawn(search_of(p.client));
        Request s = p.read();
        ASSERT_EQ(s.tag, ld::op::search_request);
        clock.advance(5s);
        auto binding = async::spawn(simple(p.client));   // its timeout 5 s past the search's
        ASSERT_TRUE(settled(p, p.client, 1));
        EXPECT_FALSE(p.has_bytes()) << "a PDU went out beside the search in flight";
        clock.advance(5s + 1ms);   // the search's timeout
        auto found = searching.wait();
        ASSERT_FALSE(found);
        EXPECT_EQ(found.error().code(), std::errc::timed_out);
        Request b = p.read();
        EXPECT_EQ(b.tag, ld::op::bind_request) << "the server read tag " << b.tag << " before the BindRequest";
        EXPECT_FALSE(p.has_bytes()) << "a PDU went out before the BindResponse";
        ASSERT_TRUE(p.write(bind_response(b.id)));
        Request a = p.read();
        EXPECT_EQ(a.tag, ld::op::abandon_request);
        EXPECT_EQ(a.op, integer_content(uint32_t(s.id)));
        auto bound = binding.wait();
        EXPECT_TRUE(bound) << str(bound.error().message());
        auto asking = async::spawn(p.client.async_who_am_i());
        Request e = p.read();
        EXPECT_EQ(e.tag, ld::op::extended_request);
        ASSERT_TRUE(p.write(message(e.id, extended_op("dn:after"))));
        auto who = asking.wait();
        ASSERT_TRUE(who) << str(who.error().message());
        EXPECT_EQ(str(*who), "dn:after");
    }
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

// A bind held behind a search that then reaches its own timeout: the bind
// goes out at the search's timeout, nothing follows the BindRequest (not
// the search's AbandonRequest), and at the bind's timeout the session ends
// as bind.md's Notes say, every later call answering the bind's error
TEST(LdapOrder, ABindBehindASearchAtItsTimeoutEndsTheSession) {
    sgcl::async::manual_clock clock;
    clock.install();
    {
        Peer p(10s);
        auto searching = async::spawn(search_of(p.client));
        Request s = p.read();
        ASSERT_EQ(s.tag, ld::op::search_request);
        clock.advance(5s);
        auto binding = async::spawn(simple(p.client));
        ASSERT_TRUE(settled(p, p.client, 1));
        EXPECT_FALSE(p.has_bytes()) << "a PDU went out beside the search in flight";
        clock.advance(5s + 1ms);   // the search's timeout
        auto found = searching.wait();
        ASSERT_FALSE(found);
        EXPECT_EQ(found.error().code(), std::errc::timed_out);
        Request b = p.read();
        EXPECT_EQ(b.tag, ld::op::bind_request);
        clock.advance(5s);   // the bind's timeout
        auto bound = binding.wait();
        ASSERT_FALSE(bound);
        EXPECT_EQ(bound.error().code(), std::errc::timed_out);
        EXPECT_NE(str(bound.error().message()).find("ldap bind"), std::string::npos) << str(bound.error().message());
        Request next = p.read();
        EXPECT_EQ(next.id, 0) << "the server read a PDU after the BindRequest, tag " << next.tag;
        auto later = p.client.who_am_i();
        ASSERT_FALSE(later);
        EXPECT_EQ(str(later.error().message()), str(bound.error().message()));
    }
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

// close() while a bind is held: the held bind and the search in flight end
// with io::errc::closed, the BindRequest never sent; a bind on the closed
// client answers the same, sending nothing
TEST(LdapOrder, CloseWhileABindIsHeld) {
    Peer p;
    auto searching = async::spawn(search_of(p.client));
    Request s = p.read();
    ASSERT_EQ(s.tag, ld::op::search_request);
    auto binding = async::spawn(simple(p.client));
    ASSERT_TRUE(settled(p, p.client, 1));
    EXPECT_FALSE(p.has_bytes()) << "a PDU went out beside the search in flight";
    (void)p.client.close();
    auto bound = binding.wait();
    ASSERT_FALSE(bound);
    EXPECT_EQ(bound.error().code(), io::errc::closed);
    auto found = searching.wait();
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error().code(), io::errc::closed);
    auto again = p.client.bind("cn=admin,dc=example,dc=com", "s3cret");
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), io::errc::closed);
    Request next = p.read();
    EXPECT_EQ(next.id, 0) << "the server read a PDU after the search, tag " << next.tag;
}

// unbind() while a bind awaits its response, a Who am I? held before it:
// the UnbindRequest waits for the BindResponse and is the session's last
// PDU (RFC 4511 §4.3); the held call is never sent and answers closed (on
// 4075c59b7 its request went out beside the UnbindRequest, answered closed)
TEST(LdapOrder, AnUnbindDuringABindWaitsForItsResponse) {
    Peer p;
    auto binding = async::spawn(simple(p.client));
    Request b = p.read();
    ASSERT_EQ(b.tag, ld::op::bind_request);
    auto asking = async::spawn(p.client.async_who_am_i());
    ASSERT_TRUE(settled(p, p.client, 1));
    auto unbinding = async::spawn(p.client.async_unbind());
    ASSERT_TRUE(settled(p, p.client, 2));
    EXPECT_FALSE(p.has_bytes()) << "a PDU went out before the BindResponse";
    ASSERT_TRUE(p.write(bind_response(b.id)));
    Request u = p.read();
    EXPECT_EQ(u.tag, ld::op::unbind_request);
    Request next = p.read();
    EXPECT_EQ(next.id, 0) << "the server read a PDU after the UnbindRequest, tag " << next.tag;
    EXPECT_TRUE(binding.wait());
    EXPECT_TRUE(unbinding.wait());
    auto who = asking.wait();
    ASSERT_FALSE(who);
    EXPECT_EQ(who.error().code(), io::errc::closed);
}

// unbind() on a session that has ended while a bind was in flight, before the
// session's closed flag is stored (the window between ldap_end's lock and its
// store, made here by hand under the state's lock): it answers the end at
// once (on 4075c59b7 it held itself on a list nobody drains, and waited for
// ever)
TEST(LdapOrder, AnUnbindAfterTheSessionsEndAnswersIt) {
    Peer p;
    const tracked_ptr<ld::LdapClientState>& st = state_of(p.client);
    {
        std::lock_guard g(st->lock);
        st->binding = true;
        st->end = io::error(io::errc::closed, "ldap", sgcl::string("ended meanwhile"));
    }
    auto unbinding = async::spawn(p.client.async_unbind());
    const bool returned = test_wait::eventually([&] { return unbinding.done(); });
    EXPECT_TRUE(returned) << "unbind waits on an ended session";
    (void)p.client.close();   // the end's second half (and what lets a held unbind go)
    auto r = unbinding.wait();
    ASSERT_FALSE(r);
    EXPECT_NE(str(r.error().message()).find("ended meanwhile"), std::string::npos) << str(r.error().message());
    EXPECT_FALSE(p.has_bytes() && p.read().id != 0) << "a PDU went out on the ended session";
}

// unbind() while StartTLS awaits its response: refused as every other call
// ("StartTLS in progress"; RFC 4511 §4.14.1), nothing sent; StartTLS refused
// by the server, the session goes on (on 4075c59b7 the UnbindRequest went out)
TEST(LdapOrder, AnUnbindDuringStartTlsIsRefused) {
    Peer p;
    auto starting = async::spawn(p.client.async_start_tls());
    Request t = p.read();
    ASSERT_EQ(t.tag, ld::op::extended_request);
    auto unbound = async::spawn(p.client.async_unbind()).wait();
    ASSERT_FALSE(unbound);
    EXPECT_EQ(unbound.error().code(), ldap::errc::operations_error);
    EXPECT_NE(str(unbound.error().message()).find("StartTLS in progress"), std::string::npos) << str(unbound.error().message());
    EXPECT_FALSE(p.has_bytes()) << "a PDU went out after StartTLS's request";
    ASSERT_TRUE(p.write(message(t.id, tlv(0x60 | 24, result_content(53)))));
    auto started = starting.wait();
    ASSERT_FALSE(started);
    EXPECT_EQ(started.error().code(), ldap::errc::unwilling_to_perform);
    auto asking = async::spawn(p.client.async_who_am_i());
    Request e = p.read();
    EXPECT_EQ(e.tag, ld::op::extended_request);
    ASSERT_TRUE(p.write(message(e.id, extended_op("dn:x"))));
    auto who = asking.wait();
    ASSERT_TRUE(who) << str(who.error().message());
}

// A held call reaching its own timeout before its turn (a bind in flight made
// by hand: the state's binding flag under its lock): ETIMEDOUT, nothing sent,
// off the held list; the session goes on (README rule 5)
TEST(LdapOrder, AHeldCallAtItsOwnTimeout) {
    sgcl::async::manual_clock clock;
    clock.install();
    {
        Peer p(10s);
        const tracked_ptr<ld::LdapClientState>& st = state_of(p.client);
        {
            std::lock_guard g(st->lock);
            st->binding = true;
        }
        auto asking = async::spawn(p.client.async_who_am_i());
        ASSERT_TRUE(settled(p, p.client, 1));
        clock.advance(10s + 1ms);   // its timeout
        auto who = asking.wait();
        ASSERT_FALSE(who);
        EXPECT_EQ(who.error().code(), std::errc::timed_out);
        EXPECT_EQ(held_back(*st), 0u);
        EXPECT_FALSE(p.has_bytes()) << "a held call sent something";
        {
            std::lock_guard g(st->lock);
            st->binding = false;
        }
        auto again = async::spawn(p.client.async_who_am_i());
        Request e = p.read();
        EXPECT_EQ(e.tag, ld::op::extended_request);
        ASSERT_TRUE(p.write(message(e.id, extended_op("dn:after"))));
        auto after = again.wait();
        ASSERT_TRUE(after) << str(after.error().message());
        EXPECT_EQ(str(*after), "dn:after");
    }
    clock.uninstall();
    sgcl::async::scheduler::stop();
}

// The bind connect makes from the URL's user and password, nothing in
// flight: it goes out at once, and the session it makes goes on
TEST(LdapOrder, TheBindOfAClientConnectingGoesOutAtOnce) {
    auto listener = net::tcp::listen("127.0.0.1:0").value();
    ldap::client::options o;
    o.security = ldap::security::none;
    auto url = sgcl::string("ldap://cn=admin:s3cret@127.0.0.1:" + std::to_string(listener.local_endpoint().port()));
    auto connecting = async::spawn(ldap::client::async_connect(url, o));
    Wire w;
    w.served = listener.accept().value();
    Request b = w.read();
    ASSERT_EQ(b.tag, ld::op::bind_request);
    ASSERT_TRUE(w.write(bind_response(b.id)));
    auto c = connecting.wait();
    ASSERT_TRUE(c) << str(c.error().message());
    auto asking = async::spawn(c->async_who_am_i());
    Request e = w.read();
    EXPECT_EQ(e.tag, ld::op::extended_request);
    ASSERT_TRUE(w.write(message(e.id, extended_op("dn:cn=admin"))));
    auto who = asking.wait();
    ASSERT_TRUE(who) << str(who.error().message());
    EXPECT_EQ(str(*who), "dn:cn=admin");
    (void)c->close();
    (void)w.served.close();
    (void)listener.close();
}

namespace {
    // A StartTLS refused by the server (unwillingToPerform): the session
    // goes on in clear text
    std::string start_tls_refused(int32_t id) {
        return message(id, tlv(0x60 | 24, result_content(53)));
    }

    constexpr size_t Rounds = 2000;
}

// StartTLS and a Who am I? started at the same moment on two threads, round
// after round: the server reads one request and holds its answer, and the
// other call is refused by the client ("StartTLS in progress" or
// "operations in flight") before anything of it is sent; never a second
// request beside the first, which would leave StartTLS reading past its own
// response (on d74d41f7f StartTLS checked and registered under two holds of
// the lock: both requests went out in 292 of 8965 rounds of the probe). The
// test counts the orderings and the rounds where both went out. The
// connections are a unix socket's, so that the rounds use no ports
TEST(LdapOrder, StartTlsAndACallAtOnce) {
    sgcl_test::TempDir dir("ldap");
    const sgcl::string path((dir / "s").string());
    auto listener = net::unix_domain::listen(path).value();
    ldap::client::options o;
    o.security = ldap::security::none;
    size_t tls_first = 0, call_first = 0, both = 0;
    for (size_t round = 0; round < Rounds; ++round) {
        auto transport = net::unix_domain::connect(path).value();
        Wire w;
        w.served = listener.accept().value();
        ldap::client client = ldap::client::connect(transport, o).value();
        std::atomic<int> ready{0};
        std::atomic<bool> tls_done{false}, call_done{false};
        std::string tls_error, call_error;   // plain data back from the threads (pitfall 11)
        std::thread tls([&] {
            ++ready;
            while (ready.load() < 2) {
            }
            auto r = client.start_tls();
            tls_error = r ? std::string() : str(r.error().message());
            tls_done = true;
        });
        std::thread call([&] {
            ++ready;
            while (ready.load() < 2) {
            }
            auto r = client.who_am_i();
            call_error = r ? std::string() : str(r.error().message());
            call_done = true;
        });
        Request first = w.read();
        const bool tls_is_first = first.op.find(ld::OidStartTls) != std::string::npos;
        std::atomic<bool>& other = tls_is_first ? call_done : tls_done;
        EXPECT_TRUE(test_wait::eventually([&] { return other.load() || w.has_bytes(); }));
        const bool second = w.has_bytes();
        (void)w.write(tls_is_first ? start_tls_refused(first.id) : message(first.id, extended_op("dn:x")));
        if (second) {
            ++both;
            Request next = w.read();
            const bool next_tls = next.op.find(ld::OidStartTls) != std::string::npos;
            (void)w.write(next_tls ? start_tls_refused(next.id) : message(next.id, extended_op("dn:x")));
            (void)client.close();   // StartTLS, no longer leading its own read, would wait for its timeout
        }
        tls.join();
        call.join();
        if (!second) {
            if (tls_is_first) {
                ++tls_first;
                EXPECT_NE(call_error.find("StartTLS in progress"), std::string::npos) << call_error;
            } else {
                ++call_first;
                EXPECT_NE(tls_error.find("operations in flight"), std::string::npos) << tls_error;
            }
        }
        (void)w.served.close();   // the server's side first
        (void)client.close();
    }
    (void)listener.close();
    RecordProperty("start_tls_first", std::to_string(tls_first));
    RecordProperty("call_first", std::to_string(call_first));
    EXPECT_EQ(both, 0u) << "of " << Rounds << " rounds: StartTLS first " << tls_first << ", the call first " << call_first;
    std::printf("LdapOrder rounds %zu: StartTLS first %zu, the call first %zu, both on the wire %zu\n", Rounds, tls_first, call_first, both);
}
