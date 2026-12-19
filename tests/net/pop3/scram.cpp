//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AUTH SCRAM-SHA-1 and SCRAM-SHA-256 of POP3 (RFC 5034 with RFC 5802, RFC
// 7677) between our client and our server: CAPA's SASL line, automatic
// choosing SCRAM, each mechanism by name, -PLUS over STLS and pop3s, a wrong
// password refused, and the exchange by hand (its "+ " challenges, a
// cancel, AUTH's list of the mechanisms).
#include <tests/net/pop3/helpers.h>
#include <sgcl/encoding.h>
#include <sgcl/net/sasl.h>

#include <atomic>
#include <string>

using namespace pop3_test;
namespace sasl = sgcl::net::sasl;

namespace {
    std::atomic<int> lookups = 0;

    void with_scram(pop3::server& srv) {
        srv.scram_credentials = [](const sgcl::string& user, sasl::scram_hash h) -> optional<sasl::scram_credentials> {
            ++lookups;
            if (user != "alice") {
                return nullopt;
            }
            return sasl::scram_credentials::derive("secret", h, vector<byte>(16, byte(3)), 4096);
        };
    }

    void with_scram_and_tls(pop3::server& srv) {
        with_scram(srv);
        srv.tls = server_tls();
    }

    std::string b64(const std::string& s) {
        return str(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
    }

    std::string unb64(const std::string& s) {
        auto d = encoding::base64::standard.decode(sgcl::string(s));
        return d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string("<bad>");
    }
}

TEST(Pop3Scram, AutomaticAndByName) {
    Server s(with_scram);
    lookups = 0;
    auto c = pop3::client::connect(s.address(), plain_options());
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(lookups.load(), 1);
    EXPECT_TRUE(c->noop());
    (void)c->quit();   // the maildrop's lock let go: the next sessions are the same user's
    for (auto m : {pop3::mechanism::scram_sha1, pop3::mechanism::scram_sha256}) {
        auto o = plain_options();
        o.mechanism = m;
        lookups = 0;
        auto named = pop3::client::connect(s.address(), o);
        ASSERT_TRUE(named) << int(m) << " " << str(named.error().message());
        EXPECT_EQ(lookups.load(), 1);
        (void)named->quit();
    }
    auto wrong = pop3::client::connect(s.address(), plain_options("alice", "nope"));
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), pop3::errc::authentication_failed) << str(wrong.error().message());
}

TEST(Pop3Scram, PlusOverTls) {
    Server s(with_scram_and_tls);
    auto o = plain_options();
    o.security = pop3::security::starttls;
    o.tls = client_tls();
    auto c = pop3::client::connect(s.address(), o);
    ASSERT_TRUE(c) << str(c.error().message());
    (void)c->quit();
    Server implicit(with_scram, true);
    auto o2 = plain_options();
    o2.security = pop3::security::tls;
    o2.tls = client_tls();
    auto c2 = pop3::client::connect(implicit.address(), o2);
    ASSERT_TRUE(c2) << str(c2.error().message());
    (void)c2->quit();
}

TEST(Pop3Scram, ByHand) {
    Server s(with_scram);
    Talk t(s.address());
    (void)t.line();
    t.send("CAPA\r\n");
    std::string all;
    for (std::string l = t.line(); l != "." && l != "EOF"; l = t.line()) {
        all += l + "\n";
    }
    EXPECT_NE(all.find("SASL SCRAM-SHA-256 SCRAM-SHA-1 PLAIN"), std::string::npos) << all;
    t.send("AUTH\r\n");
    std::string list;
    for (std::string l = t.line(); l != "." && l != "EOF"; l = t.line()) {
        list += l + "\n";
    }
    EXPECT_NE(list.find("SCRAM-SHA-256\nSCRAM-SHA-1\nPLAIN"), std::string::npos) << list;
    sasl::scram_client c(sasl::scram_hash::sha256, "alice", "secret");
    t.send("AUTH SCRAM-SHA-256 " + b64(std::string(c.first().as_string_view())) + "\r\n");
    std::string sf = t.line();
    ASSERT_EQ(sf.substr(0, 2), "+ ") << sf;
    auto f = c.final(sgcl::string(unb64(sf.substr(2))));
    ASSERT_TRUE(f);
    t.send(b64(std::string(f->as_string_view())) + "\r\n");
    std::string sv = t.line();
    ASSERT_EQ(sv.substr(0, 2), "+ ") << sv;
    EXPECT_TRUE(c.verify(sgcl::string(unb64(sv.substr(2)))));
    t.send("\r\n");
    EXPECT_EQ(t.line().substr(0, 3), "+OK");
    Talk t2(s.address());
    (void)t2.line();
    t2.send("AUTH SCRAM-SHA-1\r\n");
    EXPECT_EQ(t2.line(), "+ ");
    t2.send("*\r\n");
    EXPECT_EQ(t2.line().substr(0, 4), "-ERR");
    t2.send("AUTH SCRAM-SHA-256-PLUS\r\n");   // no TLS: not offered
    EXPECT_EQ(t2.line().substr(0, 4), "-ERR");
}
