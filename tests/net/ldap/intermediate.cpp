//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An extended operation's intermediate responses (RFC 4511 §4.13; DESIGN
// 1017, review R1): counted, never kept (no result carries them), at most
// 100 000 of them and 256 MiB of their messages, the defaults of a search's
// max_entries and max_bytes. Past either the operation answers
// errc::limit_exceeded at once, without waiting for its last message, and
// abandons itself (AbandonRequest, §4.11); its later messages are dropped
// and the session goes on. On 16af6c4e0 every intermediate response was
// kept until the last message, without a bound. StartTLS alone, past the
// bound or at its timeout (the ends of its wait that would leave the
// session open), sends no
// AbandonRequest and ends the session: RFC 4511 §4.11 "Abandon,
// Bind, Unbind, and StartTLS operations cannot be abandoned.", and §4.14.1
// "The client MUST NOT send any LDAP PDUs at this LDAP message layer
// following this request until it receives a StartTLS Extended response";
// on 9a9d1fa76 (past the bound) and on 0c0b07511 (at its timeout) it
// abandoned itself and the session went on in clear text. A bind at its
// timeout alike: "After sending a BindRequest, clients MUST NOT send further
// LDAP PDUs until receiving the BindResponse." (§4.2.1), Bind among §4.11's
// operations that cannot be abandoned; on 9161dd534 it abandoned itself and
// the session went on, its authorization state unknown.
#include <tests/net/ldap/peer.h>
#include <src/net/ldap/client_state.h>

#include <string>

using namespace ldap_test;

namespace {
    // An LDAPMessage holding an IntermediateResponse whose responseValue
    // makes it exactly `size` bytes long
    std::string intermediate_of(int32_t id, size_t size) {
        size_t value = size - 32;
        for (;;) {
            std::string m = message(id, intermediate_op(value, true));
            if (m.size() == size) {
                return m;
            }
            value += size - m.size();   // the lengths' forms settle within two steps
        }
    }

    std::string times(const std::string& one, size_t n) {
        std::string out;
        out.reserve(one.size() * n);
        for (size_t i = 0; i < n; ++i) {
            out += one;
        }
        return out;
    }

    // who_am_i answered by `n` copies of `one(id)` and, when `last` is
    // given, its ExtendedResponse with that value
    template<class One>
    expected<sgcl::string, io::error> who_am_i(Peer& p, One one, size_t n, const char* last) {
        auto asking = async::spawn(p.client.async_who_am_i());
        Request r = p.read();
        EXPECT_EQ(r.tag, ld::op::extended_request);
        std::string out = times(one(r.id), n);
        if (last) {
            out += message(r.id, extended_op(last));
        }
        EXPECT_TRUE(p.write(out));
        auto got = asking.wait();
        if (!got && got.error().code() == ldap::errc::limit_exceeded) {
            // the operation abandoned on the server: an AbandonRequest naming it
            Request a = p.read();
            EXPECT_EQ(a.tag, ld::op::abandon_request);
            EXPECT_EQ(a.op, integer_content(uint32_t(r.id)));
            // what the server still sends under that id: dropped
            EXPECT_TRUE(p.write(message(r.id, intermediate_op()) + message(r.id, extended_op("late"))));
        }
        return got;
    }

    // start_tls() answered by `n` copies of `one(id)`: past the bound
    // limit_exceeded, the connection's end the next thing the server reads
    // (no AbandonRequest), and every later call answering the session's error
    template<class One>
    void start_tls_past_the_bound(One one, size_t n) {
        Peer p;
        auto starting = async::spawn(p.client.async_start_tls());
        Request r = p.read();
        EXPECT_EQ(r.tag, ld::op::extended_request);
        (void)p.write(times(one(r.id), n));   // the client may end the connection as the last bytes arrive
        auto got = starting.wait();
        ASSERT_FALSE(got);
        EXPECT_EQ(got.error().code(), ldap::errc::limit_exceeded);
        Request next = p.read();
        EXPECT_EQ(next.tag, 0u) << "the server read a PDU after StartTLS's request, tag " << next.tag;
        EXPECT_EQ(next.id, 0);
        auto later = p.client.who_am_i();
        ASSERT_FALSE(later);
        EXPECT_EQ(later.error().code(), ldap::errc::limit_exceeded);
        EXPECT_EQ(str(later.error().message()), str(got.error().message()));
    }
}

TEST(LdapIntermediate, TheBoundsAreTheSearchsDefaults) {
    EXPECT_EQ(ld::LdapIntermediateCap, ldap::search_request().max_entries);
    EXPECT_EQ(ld::LdapIntermediateByteCap, ldap::search_request().max_bytes);
    EXPECT_EQ(ld::LdapIntermediateCap, 100000u);
    EXPECT_EQ(ld::LdapIntermediateByteCap, size_t(256) << 20);
}

// 100 000 intermediate responses and the last message: the answer; 100 001
// and no last message: limit_exceeded at once (on 16af6c4e0 the operation
// waited for its last message, here never sent, until its timeout); the
// session goes on, the abandoned operation's later messages dropped
TEST(LdapIntermediate, AtTheCountBoundAndOnePast) {
    Peer p;
    auto small = [](int32_t id) { return message(id, intermediate_op()); };
    auto at = who_am_i(p, small, 100000, "dn:at");
    ASSERT_TRUE(at) << str(at.error().message());
    EXPECT_EQ(str(*at), "dn:at");
    auto past = who_am_i(p, small, 100001, nullptr);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), ldap::errc::limit_exceeded);
    EXPECT_NE(str(past.error().message()).find("limit exceeded"), std::string::npos) << str(past.error().message());
    auto after = who_am_i(p, small, 0, "dn:after");
    ASSERT_TRUE(after) << str(after.error().message());
    EXPECT_EQ(str(*after), "dn:after");
}

// 4 096 messages of 64 KiB, 256 MiB exactly, and the last message: the
// answer; 4 097: limit_exceeded at once; the session goes on
TEST(LdapIntermediate, AtTheByteBoundAndOnePast) {
    Peer p;
    auto big = [](int32_t id) { return intermediate_of(id, 65536); };
    ASSERT_EQ(big(1).size(), 65536u);
    ASSERT_EQ(big(300).size(), 65536u);
    auto at = who_am_i(p, big, 4096, "dn:at");
    ASSERT_TRUE(at) << str(at.error().message());
    EXPECT_EQ(str(*at), "dn:at");
    auto past = who_am_i(p, big, 4097, nullptr);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), ldap::errc::limit_exceeded);
    auto after = who_am_i(p, big, 1, "dn:after");
    ASSERT_TRUE(after) << str(after.error().message());
    EXPECT_EQ(str(*after), "dn:after");
}

// The code: the client's own (past 999), so no server's result
TEST(LdapIntermediate, TheCode) {
    const auto e = ldap::make_error_code(ldap::errc::limit_exceeded);
    EXPECT_EQ(e.value(), 1002);
    EXPECT_EQ(e.message(), "limit exceeded");
    EXPECT_FALSE(ldap::result_of(ld::ldap_error(ldap::errc::limit_exceeded, "ldap")));
}

// StartTLS past the bound: no AbandonRequest, the session ends (DESIGN 1017,
// the re-review's D1); by count and by bytes
TEST(LdapIntermediate, StartTlsPastTheBoundEndsTheSession) {
    start_tls_past_the_bound([](int32_t id) { return message(id, intermediate_op()); }, 100001);
    start_tls_past_the_bound([](int32_t id) { return intermediate_of(id, 65536); }, 4097);
}

// StartTLS at its timeout, the server silent: no AbandonRequest (RFC 4511
// §4.11, §4.14.1 as above), the session ends with the timeout's error, a
// later call answering the same; the client's timeout short, the test
// waiting on the connection's end, never on the clock (DESIGN 1017)
TEST(LdapIntermediate, StartTlsAtItsTimeoutEndsTheSession) {
    Peer p(std::chrono::milliseconds(200));
    auto starting = async::spawn(p.client.async_start_tls());
    Request r = p.read();
    EXPECT_EQ(r.tag, ld::op::extended_request);
    auto got = starting.wait();
    ASSERT_FALSE(got);
    EXPECT_EQ(got.error().code(), std::errc::timed_out);
    Request next = p.read();
    EXPECT_EQ(next.tag, 0u) << "the server read a PDU after StartTLS's request, tag " << next.tag;
    EXPECT_EQ(next.id, 0);
    auto later = p.client.who_am_i();
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), std::errc::timed_out);
    EXPECT_EQ(str(later.error().message()), str(got.error().message()));
}

namespace {
    // A bind of a silent server at the client's short timeout: timed_out, no
    // AbandonRequest (the server's next read the connection's end), the
    // session ended, a later call answering the same error
    template<class Bind>
    void bind_at_its_timeout(Bind bind) {
        Peer p(std::chrono::milliseconds(200));
        auto binding = async::spawn(bind(p.client));
        Request r = p.read();
        EXPECT_EQ(r.tag, ld::op::bind_request);
        EXPECT_NE(r.id, 0);
        auto got = binding.wait();
        ASSERT_FALSE(got);
        EXPECT_EQ(got.error().code(), std::errc::timed_out);
        Request next = p.read();
        EXPECT_EQ(next.id, 0) << "the server read a PDU after the BindRequest, tag " << next.tag;
        EXPECT_NE(next.tag, ld::op::abandon_request);
        auto later = p.client.who_am_i();
        ASSERT_FALSE(later);
        EXPECT_EQ(later.error().code(), std::errc::timed_out);
        EXPECT_EQ(str(later.error().message()), str(got.error().message()));
    }
}

// The simple bind and a SASL bind's step (PLAIN; EXTERNAL is the same one
// message) at the timeout, the end of a bind's wait that would leave the
// session open (a bind is answered by one message, so never past the bound)
TEST(LdapIntermediate, BindAtItsTimeoutEndsTheSession) {
    bind_at_its_timeout([](const ldap::client& c) { return c.async_bind(sgcl::string("cn=admin,dc=example,dc=com"), sgcl::crypto::secret_text("s3cret")); });
    bind_at_its_timeout([](const ldap::client& c) { return c.async_bind_plain(sgcl::string("admin"), sgcl::crypto::secret_text("s3cret")); });
}
