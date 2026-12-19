//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::smtp::server: a hook of the program's that throws inside a session
// (auth, on_sender, on_recipient) ends that session alone (DESIGN 1244):
// the client reads the replies made before and a 421, then the end;
// on_error is told once; the session's places are given back; the server
// serves the next client; on_unhandled hears nothing. Before, the exception
// went on to on_unhandled, whose default handler ends the process.
#include <tests/net/hook_throw.h>
#include <tests/net/mail_per_address.h>
#include <sgcl/net/smtp.h>
#include <src/net/smtp/server_state.h>   // ServerAccess, SmtpServerImpl

#include <string>

namespace {
    using namespace sgcl;
    using hook_throw::kind;

    struct Side {
        using server = net::smtp::server;
        using access = net::smtp::detail::ServerAccess;
    };

    constexpr const char* Internal = "421 4.3.0 Internal error, closing the connection";

    // EHLO answered (its last line read)
    void ehlo(mail_per_address::Peer& p) {
        p.send("EHLO test\r\n");
        for (std::string l = p.line(); l.rfind("250 ", 0) != 0; l = p.line()) {
            if (l == "EOF") {
                ADD_FAILURE() << "no answer to EHLO";
                return;
            }
        }
    }

    // The sender's address says what on_sender does: "boom0@…" throws a
    // std::exception, "boom1@…" an int, any other is taken
    void arm_sender(net::smtp::server& s) {
        s.on_sender = [](const net::smtp::envelope& e) -> net::smtp::reply {
            if (e.from.as_string_view().starts_with("boom0")) {
                hook_throw::raise(kind::standard);
            }
            if (e.from.as_string_view().starts_with("boom1")) {
                hook_throw::raise(kind::other);
            }
            return net::smtp::reply();
        };
    }

    bool idle(const net::smtp::server& s) {
        return mail_per_address::places<Side>(s, net::ip_address::loopback_v4()) == 0 && Side::access::impl(s)->active.load() == 0;
    }
}

// More throwing sessions than the server's limit and the address's share,
// both kinds: each client reads 421 and the end, its places are given back
// (the next one is greeted), on_error is told once a session, and a client
// that behaves is then served
TEST(SmtpHookThrow, AThrowingOnSenderEndsItsSessionAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    mail_per_address::Running<Side> r;
    r.srv.max_connections = 2;
    r.srv.max_connections_per_address = 1;
    r.srv.on_error = hook_throw::sink(log);
    arm_sender(r.srv);
    r.start();
    for (int i = 0; i < 4; ++i) {
        const kind k = hook_throw::kinds[i % 2];
        mail_per_address::Peer a(r.at4());
        ASSERT_EQ(a.line().substr(0, 4), "220 ") << i;
        ehlo(a);
        a.send(std::string("MAIL FROM:<boom") + char('0' + i % 2) + "@example.com>\r\n");
        EXPECT_EQ(a.line(), Internal) << i;
        EXPECT_EQ(a.line(), "EOF") << i;
        ASSERT_TRUE(test_wait::eventually([&] { return idle(r.srv); })) << i;
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == size_t(i + 1); })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(size_t(i)), k)) << log->at(size_t(i));
        EXPECT_NE(log->at(size_t(i)).find("a hook of a session of 127.0.0.1:"), std::string::npos) << log->at(size_t(i));
    }
    mail_per_address::Peer good(r.at4());
    ASSERT_EQ(good.line().substr(0, 4), "220 ");
    ehlo(good);
    good.send("MAIL FROM:<good@example.com>\r\n");
    EXPECT_EQ(good.line().substr(0, 4), "250 ");
    good.send("QUIT\r\n");
    EXPECT_EQ(good.line().substr(0, 4), "221 ");
    good.close();
    r.stop();
    EXPECT_EQ(log->size(), 4u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// Replies made before the throw in the same read go out before the 421:
// RSET and NOOP pipelined ahead of the MAIL whose hook throws
TEST(SmtpHookThrow, TheRepliesBeforeTheThrowAreSent) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    mail_per_address::Running<Side> r;
    r.srv.on_error = hook_throw::sink(log);
    arm_sender(r.srv);
    r.start();
    mail_per_address::Peer a(r.at4());
    ASSERT_EQ(a.line().substr(0, 4), "220 ");
    ehlo(a);
    a.send("RSET\r\nNOOP\r\nMAIL FROM:<boom0@example.com>\r\n");
    EXPECT_EQ(a.line().substr(0, 4), "250 ");
    EXPECT_EQ(a.line().substr(0, 4), "250 ");
    EXPECT_EQ(a.line(), Internal);
    EXPECT_EQ(a.line(), "EOF");
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() == 1; }));
    r.stop();
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// on_recipient and auth: the same end of the session alone
TEST(SmtpHookThrow, AThrowingOnRecipientOrAuthEndsItsSessionAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    mail_per_address::Running<Side> r;
    r.srv.on_error = hook_throw::sink(log);
    r.srv.allow_insecure_auth = true;
    r.srv.on_recipient = [](const net::smtp::envelope&, const string& to) -> net::smtp::reply {
        if (to.as_string_view().starts_with("boom")) {
            hook_throw::raise(kind::other);
        }
        return net::smtp::reply();
    };
    r.srv.auth = [](const string& user, string_view) -> bool {
        if (user.as_string_view() == "boom") {
            hook_throw::raise(kind::standard);
        }
        return true;
    };
    r.start();
    {
        mail_per_address::Peer a(r.at4());
        ASSERT_EQ(a.line().substr(0, 4), "220 ");
        ehlo(a);
        a.send("MAIL FROM:<a@example.com>\r\n");
        EXPECT_EQ(a.line().substr(0, 4), "250 ");
        a.send("RCPT TO:<boom@example.com>\r\n");
        EXPECT_EQ(a.line(), Internal);
        EXPECT_EQ(a.line(), "EOF");
    }
    {
        mail_per_address::Peer a(r.at4());
        ASSERT_EQ(a.line().substr(0, 4), "220 ");
        ehlo(a);
        a.send("AUTH PLAIN AGJvb20AcHc=\r\n");   // "\0boom\0pw"
        EXPECT_EQ(a.line(), Internal);
        EXPECT_EQ(a.line(), "EOF");
    }
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() == 2 && idle(r.srv); }));
    EXPECT_TRUE(hook_throw::told(log->at(0), kind::other)) << log->at(0);
    EXPECT_TRUE(hook_throw::told(log->at(1), kind::standard)) << log->at(1);
    mail_per_address::Peer good(r.at4());
    ASSERT_EQ(good.line().substr(0, 4), "220 ");
    ehlo(good);
    good.send("AUTH PLAIN AHVzZXIAcHc=\r\n");   // "\0user\0pw"
    EXPECT_EQ(good.line().substr(0, 4), "235 ");
    good.close();
    r.stop();
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}
