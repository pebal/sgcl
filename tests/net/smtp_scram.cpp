//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AUTH SCRAM-SHA-1 and SCRAM-SHA-256 of SMTP (RFC 4954 with RFC 5802, RFC
// 7677) between our client and our server: EHLO's AUTH line (SCRAM alone
// with credentials and no password check, -PLUS after STARTTLS), the
// client's automatic choice and each mechanism by name, a wrong password,
// and the exchange by hand (its 334 challenges, an empty line after the
// server-final, a cancel).
#include <tests/net/smtp_common.h>
#include <sgcl/net/sasl.h>

#include <atomic>
#include <string>

using namespace smtp_test;
using namespace std::chrono_literals;
namespace sasl = sgcl::net::sasl;

namespace {
    std::atomic<int> lookups = 0;

    void scram_on(smtp::server& srv) {
        srv.scram_credentials = [](const sgcl::string& user, sasl::scram_hash h) -> optional<sasl::scram_credentials> {
            ++lookups;
            if (user != "alice") {
                return nullopt;
            }
            return sasl::scram_credentials::derive("p@ss:word", h, vector<byte>(16, byte(9)), 4096);
        };
    }

    std::string b64(const std::string& s) {
        return str(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
    }

    std::string unb64(const std::string& s) {
        auto d = encoding::base64::standard.decode(sgcl::string(s));
        return d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string("<bad>");
    }

    struct Lines {
        net::connection c;

        explicit Lines(const sgcl::string& address) {
            c = net::tcp::connect(address).value();
            c.set_deadline(sgcl::clock::now() + 30s);   // a net, not a measure
        }

        std::string reply() {
            std::string out;
            for (;;) {
                auto line = c.read_line();
                if (!line || !*line) {
                    return out + "EOF";
                }
                std::string l = str(**line);
                if (!l.empty() && l.back() == '\r') {
                    l.pop_back();
                }
                out += (out.empty() ? "" : "\n") + l;
                if (l.size() < 4 || l[3] != '-') {
                    return out;
                }
            }
        }

        std::string say(const std::string& line) {
            (void)c.write(sgcl::string(line + "\r\n"));
            return reply();
        }
    };
}

TEST(SmtpScram_Tests, ClientAgainstServer) {
    Running r;
    r.srv.starttls = serving();
    scram_on(r.srv);
    r.start();
    smtp::options o;
    o.tls = trusted();
    o.username = "alice";
    o.password = "p@ss:word";
    lookups = 0;
    auto sent = smtp::send(r.url(), simple_message(), o);
    ASSERT_TRUE(sent) << str(sent.error().message());
    EXPECT_EQ(lookups.load(), 1);
    EXPECT_EQ(str(r.taken->envelope(0).user), "alice");
    for (const char* m : {"SCRAM-SHA-1", "SCRAM-SHA-256", "SCRAM-SHA-256-PLUS", "SCRAM-SHA-1-PLUS"}) {
        o.auth = m;
        auto named = smtp::send(r.url(), simple_message(), o);
        EXPECT_TRUE(named) << m << " " << (named ? std::string() : str(named.error().message()));
    }
    o.auth = "PLAIN";   // no password check set: PLAIN not offered
    auto plain = smtp::send(r.url(), simple_message(), o);
    ASSERT_FALSE(plain);
    EXPECT_EQ(plain.error().code(), net::errc::smtp_unsupported);
    o.auth = "";
    o.password = "nope";
    auto bad = smtp::send(r.url(), simple_message(), o);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), net::errc::smtp_auth_failed) << str(bad.error().message());
    r.stop();
}

TEST(SmtpScram_Tests, ByHand) {
    Running r;
    r.srv.allow_insecure_auth = true;
    scram_on(r.srv);
    r.start();
    Lines t(r.address());
    (void)t.reply();
    std::string ehlo = t.say("EHLO c.test");
    EXPECT_NE(ehlo.find("250-AUTH SCRAM-SHA-256 SCRAM-SHA-1\n"), std::string::npos) << ehlo;
    EXPECT_EQ(ehlo.find("PLAIN"), std::string::npos) << ehlo;
    sasl::scram_client c(sasl::scram_hash::sha256, "alice", "p@ss:word");
    std::string sf = t.say("AUTH SCRAM-SHA-256 " + b64(std::string(c.first().as_string_view())));
    ASSERT_EQ(sf.substr(0, 4), "334 ") << sf;
    auto f = c.final(sgcl::string(unb64(sf.substr(4))));
    ASSERT_TRUE(f);
    std::string sv = t.say(b64(std::string(f->as_string_view())));
    ASSERT_EQ(sv.substr(0, 4), "334 ") << sv;
    EXPECT_TRUE(c.verify(sgcl::string(unb64(sv.substr(4)))));
    EXPECT_EQ(t.say("").substr(0, 3), "235");
    EXPECT_EQ(t.say("AUTH SCRAM-SHA-256").substr(0, 3), "503");   // once
    Lines t2(r.address());
    (void)t2.reply();
    (void)t2.say("EHLO c.test");
    EXPECT_EQ(t2.say("AUTH SCRAM-SHA-1"), "334 ");
    EXPECT_EQ(t2.say("*").substr(0, 3), "501");
    EXPECT_EQ(t2.say("AUTH SCRAM-SHA-256-PLUS").substr(0, 3), "504");   // no TLS: not offered
    EXPECT_EQ(t2.say("AUTH SCRAM-SHA-256 " + b64("p=tls-exporter,,n=alice,r=x")).substr(0, 3), "535");
    sasl::scram_client wrong(sasl::scram_hash::sha256, "alice", "nope");
    std::string sf2 = t2.say("AUTH SCRAM-SHA-256 " + b64(std::string(wrong.first().as_string_view())));
    ASSERT_EQ(sf2.substr(0, 4), "334 ");
    EXPECT_EQ(t2.say(b64(std::string(wrong.final(sgcl::string(unb64(sf2.substr(4))))->as_string_view()))).substr(0, 3), "535");
    r.stop();
}
