//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::smtp::server's replies read by Python's smtplib as a client (beside
// curl and Go's net/smtp of smtp_interop.cpp): an independent
// implementation run, never read, by a client script of the test's own
// (smtp_python/smtplib_client.py) under the time cap of
// tests/common/capped_run.h. One session: EHLO and the extensions smtplib
// parses from it (RFC 5321 §4.1.1.1), STARTTLS (RFC 3207) with the server's
// certificate checked and EHLO again, AUTH LOGIN and, in a second session,
// what smtplib's login() chooses (PLAIN) after a wrong password, NOOP, RSET,
// VRFY, a message whose lines begin with dots (§4.5.2) to two recipients,
// one refused, a message of 8-bit text between SMTPUTF8 addresses (RFC 6531,
// RFC 6152), a message over the SIZE announced (RFC 1870 §6: refused at
// MAIL). smtplib does not pipeline: it waits for each reply even where the
// server announces PIPELINING, so its commands come one at a time, the form
// this test covers; the pipelined batch is smtp_server.cpp's and
// smtp_interop.cpp's (Go's server, the client's side).
#include <tests/net/smtp_common.h>
#include <tests/common/capped_run.h>

#include <map>
#include <sstream>

using namespace smtp_test;

namespace {
    // The script's lines, "step value"; a step seen twice keeps each value in order
    std::multimap<std::string, std::string> steps(const std::string& out) {
        std::multimap<std::string, std::string> m;
        std::istringstream in(out);
        std::string line;
        while (std::getline(in, line)) {
            const size_t sp = line.find(' ');
            m.emplace(line.substr(0, sp), sp == std::string::npos ? "" : line.substr(sp + 1));
        }
        return m;
    }

    std::vector<std::string> all(const std::multimap<std::string, std::string>& m, const std::string& key) {
        std::vector<std::string> out;
        auto [a, b] = m.equal_range(key);
        for (; a != b; ++a) {
            out.push_back(a->second);
        }
        return out;
    }
}

TEST(SmtpSmtplib_Tests, AWholeSessionAsSmtplibReadsIt) {
    if (sgcl_test::run_capped("python3 -c pass", 30).status != 0) {
        GTEST_SKIP() << "no python3";
    }
    Running r;
    r.srv.hostname = "mx.example.test";
    r.srv.starttls = serving();
    r.srv.auth = [](const sgcl::string& u, sgcl::string_view p) { return u == "pyuser" && p == "pypass"; };
    r.srv.max_message_bytes = 10000;
    r.srv.on_recipient = [](const smtp::envelope&, const sgcl::string& to) {
        return to.as_string_view().starts_with("refused@") ? smtp::reply{550, sgcl::string("5.1.1"), sgcl::string("no such user")} : smtp::reply();
    };
    r.start();
    auto run = sgcl_test::run_capped("python3 -I '" + (source_root() / "tests/net/smtp_python/smtplib_client.py").string() + "' " + std::to_string(r.port) + " '" + testdata() +
                                         "ca.pem'",
                                     120, {.merge_err = true});
    r.stop();
    std::printf("[ smtplib ] dropped queries: %d\n", run.capped ? 1 : 0);
    ASSERT_FALSE(run.capped) << "a dropped query: smtplib_client.py past its cap of 120 s";
    ASSERT_EQ(run.status, 0) << run.out;
    auto m = steps(run.out);
    // EHLO before and after STARTTLS: the extensions announced, as
    // smtplib keys them; STARTTLS and AUTH only where RFC 3207 §4.2 and
    // RFC 4954 §4 allow them (before TLS no AUTH, after it no STARTTLS)
    EXPECT_EQ(all(m, "ehlo"), (std::vector<std::string>{"250", "250"}));
    EXPECT_EQ(all(m, "features"), (std::vector<std::string>{"8bitmime,binarymime,chunking,dsn,enhancedstatuscodes,help,pipelining,size,smtputf8,starttls",
                                                            "8bitmime,auth,binarymime,chunking,dsn,enhancedstatuscodes,help,pipelining,size,smtputf8"}))
        << run.out;
    EXPECT_EQ(all(m, "size"), (std::vector<std::string>{"10000"}));
    EXPECT_EQ(all(m, "starttls"), (std::vector<std::string>{"220"}));
    EXPECT_EQ(all(m, "auth"), (std::vector<std::string>{"PLAIN LOGIN"}));
    EXPECT_EQ(all(m, "auth-login"), (std::vector<std::string>{"235"}));
    EXPECT_EQ(all(m, "noop"), (std::vector<std::string>{"250"}));
    EXPECT_EQ(all(m, "rset"), (std::vector<std::string>{"250"}));
    EXPECT_EQ(all(m, "vrfy"), (std::vector<std::string>{"252"}));   // RFC 5321 §3.5.3: not verified, will be tried
    EXPECT_EQ(all(m, "refused"), (std::vector<std::string>{"refused@example.com:550"}));
    EXPECT_EQ(all(m, "utf8"), (std::vector<std::string>{"0"}));
    EXPECT_EQ(all(m, "oversize"), (std::vector<std::string>{"552"}));   // RFC 1870 §6.1: the declared size refused at MAIL
    EXPECT_EQ(all(m, "wrong"), (std::vector<std::string>{"535"}));
    EXPECT_EQ(all(m, "login"), (std::vector<std::string>{"235"}));
    EXPECT_EQ(all(m, "quit"), (std::vector<std::string>{"221", "221"}));
    // what the server took: the dots smtplib stuffed taken off, the text as
    // sent; the 8-bit message with its SMTPUTF8 envelope
    ASSERT_EQ(r.taken->size(), 2u);
    EXPECT_EQ(r.taken->text(0), "Subject: dots\r\n\r\n.one dot\r\n..two dots\r\n.\r\n. \r\nlast\r\n");
    auto e0 = r.taken->envelope(0);
    EXPECT_EQ(str(e0.from), "from@example.com");
    ASSERT_EQ(e0.to.size(), 1u);
    EXPECT_EQ(str(e0.to[0]), "to@example.com");
    EXPECT_TRUE(e0.tls);
    EXPECT_EQ(str(e0.user), "pyuser");
    EXPECT_EQ(str(e0.helo), "client.example");
    EXPECT_GT(e0.size, 0u);   // smtplib declares SIZE when it is announced
    auto e1 = r.taken->envelope(1);
    EXPECT_EQ(str(e1.from), "zażółć@example.com");
    ASSERT_EQ(e1.to.size(), 1u);
    EXPECT_EQ(str(e1.to[0]), "日本@example.jp");
    EXPECT_TRUE(e1.smtputf8);
    EXPECT_EQ(str(e1.body), "8BITMIME");
    EXPECT_EQ(r.taken->text(1), "Subject: zażółć\r\n\r\ngęślą jaźń 日本語\r\n");
}
