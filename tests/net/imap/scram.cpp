//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AUTHENTICATE SCRAM-SHA-1 and SCRAM-SHA-256 (RFC 5802, RFC 7677) between our
// client and our server: chosen first by automatic when the server offers it
// (its credentials looked up, the password never sent), -PLUS over TLS
// (STARTTLS and imaps), each mechanism asked for by name, a wrong password
// and a user without credentials refused, the capabilities offered, and the
// exchange by hand (the continuations, a cancel, a client-first of -PLUS on
// the plain mechanism).
#include <tests/net/imap/helpers.h>
#include <sgcl/encoding.h>
#include <sgcl/net/sasl.h>

#include <atomic>
#include <string>

using namespace sgcl;
using namespace sgcl_test::imap;
namespace imap = sgcl::net::imap;
namespace sasl = sgcl::net::sasl;

namespace {
    std::atomic<int> lookups = 0;

    void with_scram(imap::server& srv) {
        srv.scram_credentials = [](const sgcl::string& user, sasl::scram_hash h) -> optional<sasl::scram_credentials> {
            ++lookups;
            if (user != "alice") {
                return nullopt;
            }
            return sasl::scram_credentials::derive("secret", h, vector<byte>(16, byte(7)), 4096);
        };
    }

    void with_scram_and_tls(imap::server& srv) {
        with_scram(srv);
        srv.tls = server_tls();
    }

    imap::client::options login(imap::mechanism m = imap::mechanism::automatic) {
        imap::client::options o;
        o.security = imap::security::none;
        o.user = "alice";
        o.password = "secret";
        o.mechanism = m;
        return o;
    }

    std::string b64(const std::string& s) {
        return text(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
    }

    std::string unb64(const std::string& s) {
        auto d = encoding::base64::standard.decode(sgcl::string(s));
        return d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string("<bad>");
    }
}

TEST(ImapScram, AutomaticChoosesScram) {
    Server s(standard_mail(), false, with_scram);
    lookups = 0;
    auto c = imap::client::connect(sgcl::string(s.address()), login());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(lookups.load(), 1);
    EXPECT_TRUE(c->noop());
    for (auto m : {imap::mechanism::scram_sha1, imap::mechanism::scram_sha256}) {
        lookups = 0;
        auto named = imap::client::connect(sgcl::string(s.address()), login(m));
        ASSERT_TRUE(named) << int(m) << " " << text(named.error().message());
        EXPECT_EQ(lookups.load(), 1);
    }
    // PLAIN still there for whom asks for it (the backend's password)
    EXPECT_TRUE(imap::client::connect(sgcl::string(s.address()), login(imap::mechanism::plain)));
}

TEST(ImapScram, Refusals) {
    Server s(standard_mail(), false, with_scram);
    auto o = login(imap::mechanism::scram_sha256);
    o.password = "wrong";
    auto bad = imap::client::connect(sgcl::string(s.address()), o);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), imap::errc::authentication_failed) << text(bad.error().message());
    auto nobody = login(imap::mechanism::scram_sha256);
    nobody.user = "bob";   // a user of the backend, without SCRAM credentials
    EXPECT_FALSE(imap::client::connect(sgcl::string(s.address()), nobody));
    // a server without SCRAM: automatic takes PLAIN, scram_sha256 asked for is refused by the server
    Server plain(standard_mail());
    EXPECT_TRUE(imap::client::connect(sgcl::string(plain.address()), login()));
    EXPECT_FALSE(imap::client::connect(sgcl::string(plain.address()), login(imap::mechanism::scram_sha256)));
}

TEST(ImapScram, PlusOverTls) {
    Server s(standard_mail(), false, with_scram_and_tls);
    auto o = login();
    o.security = imap::security::starttls;
    o.tls = client_tls();
    auto c = imap::client::connect(sgcl::string(s.address()), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(c->is_tls());
    Server implicit(standard_mail(), true, with_scram);
    imap::client::options o2 = login();
    o2.security = imap::security::tls;
    o2.tls = client_tls();
    auto c2 = imap::client::connect(sgcl::string("127.0.0.1:" + std::to_string(implicit.port)), o2);
    ASSERT_TRUE(c2) << text(c2.error().message());
}

// The exchange by hand: the capabilities, the continuations, the end
TEST(ImapScram, ByHand) {
    Server s(standard_mail(), false, with_scram);
    Raw r(s.port);
    (void)r.line();
    r.send("a CAPABILITY\r\n");
    std::string caps = r.line();
    EXPECT_NE(caps.find("AUTH=SCRAM-SHA-256"), std::string::npos) << caps;
    EXPECT_EQ(caps.find("SCRAM-SHA-256-PLUS"), std::string::npos) << caps;   // no TLS: no -PLUS
    (void)r.line();
    sasl::scram_client::options co;
    co.nonce = "clientnonce";
    sasl::scram_client c(sasl::scram_hash::sha256, "alice", "secret", co);
    r.send("b AUTHENTICATE SCRAM-SHA-256\r\n");
    EXPECT_EQ(r.line(), "+ ");
    r.send(b64(std::string(c.first().as_string_view())) + "\r\n");
    std::string sf = r.line();
    ASSERT_EQ(sf.substr(0, 2), "+ ");
    auto f = c.final(sgcl::string(unb64(sf.substr(2))));
    ASSERT_TRUE(f);
    r.send(b64(std::string(f->as_string_view())) + "\r\n");
    std::string sv = r.line();
    ASSERT_EQ(sv.substr(0, 2), "+ ");
    EXPECT_TRUE(c.verify(sgcl::string(unb64(sv.substr(2)))));
    r.send("\r\n");
    EXPECT_EQ(r.line().substr(0, 4), "b OK");
    // a cancel, and a -PLUS client-first on the plain mechanism
    Raw r2(s.port);
    (void)r2.line();
    r2.send("c AUTHENTICATE SCRAM-SHA-1\r\n");
    (void)r2.line();
    r2.send("*\r\n");
    EXPECT_EQ(r2.line().substr(0, 5), "c BAD");
    r2.send("d AUTHENTICATE SCRAM-SHA-256 " + b64("p=tls-exporter,,n=alice,r=x") + "\r\n");
    EXPECT_EQ(r2.line().substr(0, 4), "d NO");
    r2.send("e AUTHENTICATE SCRAM-SHA-256-PLUS\r\n");   // no TLS: not offered
    EXPECT_EQ(r2.line().substr(0, 4), "e NO");
}
