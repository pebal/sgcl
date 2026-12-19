//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ldap::client: what a paged search's frame holds of the server's cookie
// while it waits for the next page (DESIGN 1433; the loop of tests/net/
// client_frames.h). The search keeps the page's cookie (RFC 2696), the
// server's bytes, across the next page's exchange; on 6578f7a08 it was a
// std::string the collector's count does not see. The server is the
// test's own, by hand (tests/net/ldap/peer.h's BER): a first page of no
// entries whose cookie is 120 000 bytes (the control: one byte), then the
// next page's request read and never answered; the call and the client let
// go of by the program.
#include <tests/net/ldap/peer.h>
#include <tests/net/client_frames.h>
#include <src/net/ldap/detail/protocol.h>

#include <chrono>
#include <string>

using namespace ldap_test;

namespace {
    constexpr size_t Sent = 120000;   // the cookie's bytes

    // A SearchResultDone with the paged results control (RFC 2696 §2):
    // size 0 and `cookie`
    std::string done_with_cookie(int32_t id, const std::string& cookie) {
        const std::string value = tlv(0x30, tlv(0x02, integer_content(0)) + tlv(0x04, cookie));
        const std::string control = tlv(0x30, tlv(0x04, std::string(ld::OidPagedResults)) + tlv(0x04, value));
        return tlv(0x30, tlv(0x02, integer_content(uint32_t(id))) + final_op(5) + tlv(0xA0, control));
    }

    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input) {
        ldap::client::options o;
        o.security = ldap::security::none;
        o.timeout = std::chrono::seconds(60);   // a net: the call waits for the next page
        auto connecting = async::spawn(ldap::client::async_connect(sgcl::string("ldap://127.0.0.1:" + std::to_string(l.local_endpoint().port())), o));
        Wire w;
        w.served = l.accept().value();
        auto c = connecting.wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        ldap::search_request r;
        r.base = "dc=example,dc=com";
        r.page_size = 10;
        held.let_go(c->async_search(r));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        Request first = w.read();
        ASSERT_EQ(first.tag, ld::op::search_request);
        static const std::string big(Sent, 'c');   // the test's own: a managed copy would bring cycles
        ASSERT_TRUE(w.write(done_with_cookie(first.id, input ? big : std::string("c"))));
        Request next = w.read();
        ASSERT_EQ(next.tag, ld::op::search_request) << "the next page's request";
        held.keep(w.served);
    }
}

// The bounds, a client: the count's rise at least half the cookie's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (the cookie's 120 000 bytes assigned
// once at their size, and the reader's buffer, which took the page's
// message and is counted since package 1413, at most twice that message);
// everything given back once the server's end closes. At k 8 and 32. On
// 6578f7a08 the cookie was a std::string: the rise is the reader's buffer
// alone
TEST(LdapClientFrames, APagedSearchWaitingForItsNextPageHoldsTheCookieCounted) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("ldap paged cookie", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input); });
        EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
}
