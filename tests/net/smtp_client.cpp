//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::smtp's client against the module's own server: the one-line send and
// its envelope, a session of several messages, refusals of MAIL and RCPT
// (partial acceptance), SIZE, STARTTLS and implicit TLS, AUTH, SMTPUTF8,
// 8BITMIME, DSN, a large message, the timeouts and the stop, replies that
// break the protocol, the refusals of what cannot be sent, and delivery to
// a domain's exchanger by its MX record.
#include <tests/net/smtp_common.h>
#include <src/net/smtp/client_state.h>
#include <src/net/smtp/detail/wire.h>
#include <tests/net/scram_end_probe.h>
#include <tests/net/dns_server.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/handle_word.h>

#include <atomic>
#include <concepts>
#include <random>

using namespace smtp_test;
using namespace std::chrono_literals;

namespace {
    // A handler that answers only once the test lets it go (60 s a net).
    // The flag is a managed object the frame holds: the handler's task is
    // dropped by the server and runs to its end (RULES 3.10), past the
    // block of the test that set the flag, so a flag on the test's stack
    // was read after its block ended (the address sanitizer's
    // stack-use-after-scope, the probe of 2026-10-25)
    async::task<> held_until(tracked_ptr<std::atomic<bool>> go) {
        for (int i = 0; i < 12000 && !go->load(); ++i) {
            co_await async::sleep(5ms);
        }
    }

    sgcl::vector<byte> bytes_of(std::string_view s) {
        sgcl::vector<byte> v;
        for (char c : s) {
            v.push_back(byte(uint8_t(c)));
        }
        return v;
    }
}

TEST(SmtpClient_Tests, OneLineSendAndItsEnvelope) {
    Running r;
    r.start();
    encoding::email m("Alice <alice@example.com>", {"bob@example.org", "Carol <carol@example.net>"}, "Hello", "Hi.\n");
    m.add_cc("dave@example.org").add_bcc("hidden@example.org").add_cc("bob@example.org");
    auto got = smtp::send(r.url(), m);
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(got->reply.code, 250);
    EXPECT_EQ(str(got->reply.enhanced), "2.0.0");
    EXPECT_TRUE(got->rejected.empty());
    ASSERT_EQ(r.taken->size(), 1u);
    auto e = r.taken->envelope(0);
    EXPECT_EQ(str(e.from), "alice@example.com");
    ASSERT_EQ(e.to.size(), 4u);   // To, Cc, Bcc, each once
    EXPECT_EQ(str(e.to[0]), "bob@example.org");
    EXPECT_EQ(str(e.to[1]), "carol@example.net");
    EXPECT_EQ(str(e.to[2]), "dave@example.org");
    EXPECT_EQ(str(e.to[3]), "hidden@example.org");
    EXPECT_EQ(e.client.address().to_string(), sgcl::string("127.0.0.1"));
    EXPECT_FALSE(e.helo.empty());
    auto text = r.taken->text(0);
    EXPECT_EQ(text.find("Bcc:"), std::string::npos);   // never in what is sent
    EXPECT_EQ(text.find("hidden@"), std::string::npos);
    auto back = encoding::email::parse(sgcl::string(text));
    ASSERT_TRUE(back);
    EXPECT_EQ(str(back->subject()), "Hello");
    EXPECT_EQ(str(back->text()), "Hi.\n");
    auto in_task = smtp::async_send(r.url(), m).wait();
    ASSERT_TRUE(in_task);
    EXPECT_EQ(r.taken->size(), 2u);
    r.stop();
}

TEST(SmtpClient_Tests, ASessionOfSeveralMessages) {
    Running r;
    r.srv.hostname = "mx.test";
    r.start();
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_TRUE(bool(*c));
    EXPECT_EQ(str(c->greeting()), "mx.test ESMTP ready");
    EXPECT_TRUE(c->has("pipelining"));
    EXPECT_TRUE(c->has("CHUNKING"));
    EXPECT_FALSE(c->has("STARTTLS"));
    EXPECT_EQ(str(c->extension("SIZE")), std::to_string(32 << 20));
    EXPECT_EQ(c->max_size(), uint64_t(32) << 20);
    EXPECT_EQ(str(c->extension("NONE")), "");
    EXPECT_FALSE(c->is_tls());
    for (int i : range(5)) {
        encoding::email m("a@example.com", {"b@example.com"}, sgcl::string("n" + std::to_string(i)), "x");
        auto s = c->send(m);
        ASSERT_TRUE(s) << str(s.error().message());
    }
    ASSERT_TRUE(c->noop());
    ASSERT_TRUE(c->reset());
    auto v = c->verify("b@example.com");
    ASSERT_TRUE(v);
    EXPECT_EQ(v->code, 252);
    EXPECT_TRUE(c->async_noop().wait());
    EXPECT_TRUE(c->async_reset().wait());
    EXPECT_TRUE(c->async_verify("x@example.com").wait());
    smtp::envelope e;
    e.from = "raw@example.com";
    e.to.push_back(sgcl::string("r@example.com"));
    ASSERT_TRUE(c->send(e, "Subject: raw\r\n\r\nraw body\r\n"));
    ASSERT_TRUE(c->async_send(e, "Subject: raw2\r\n\r\nbody\r\n").wait());
    encoding::email m("a@example.com", {"b@example.com"}, "env", "x");
    smtp::envelope other;
    other.from = "bounce@example.com";
    other.to.push_back(sgcl::string("elsewhere@example.com"));
    ASSERT_TRUE(c->send(m, other));
    ASSERT_TRUE(c->async_send(m, other).wait());
    ASSERT_TRUE(c->async_send(m).wait());
    ASSERT_TRUE(c->quit());
    EXPECT_EQ(r.taken->size(), 10u);
    EXPECT_EQ(str(r.taken->envelope(7).from), "bounce@example.com");
    EXPECT_EQ(str(r.taken->envelope(5).from), "raw@example.com");
    EXPECT_NE(r.taken->text(5).find("raw body"), std::string::npos);
    // after QUIT the session is over
    auto after = c->send(m);
    ASSERT_FALSE(after);
    EXPECT_TRUE(after.error().is_closed());
    auto again = smtp::client::async_connect(r.url()).wait();
    ASSERT_TRUE(again);
    EXPECT_FALSE(*again == *c);
    EXPECT_TRUE(*again == *again);
    EXPECT_TRUE(again->close());
    EXPECT_FALSE(again->noop());
    EXPECT_TRUE(again->async_quit().wait());
    smtp::client none;
    EXPECT_FALSE(none);
    r.stop();
}

TEST(SmtpClient_Tests, RefusedRecipientsAndSenders) {
    Running r;
    r.srv.on_recipient = [](const smtp::envelope&, const sgcl::string& to) {
        if (to.as_string_view().starts_with("bad")) {
            return smtp::reply{550, sgcl::string("5.1.1"), sgcl::string("No such user here")};
        }
        return smtp::reply();
    };
    r.srv.on_sender = [](const smtp::envelope& e) {
        if (e.from.as_string_view().starts_with("spammer")) {
            return smtp::reply{550, sgcl::string("5.7.1"), sgcl::string("Go away\nfor good")};
        }
        return smtp::reply();
    };
    r.start();
    encoding::email m("a@example.com", {"good@example.com", "bad1@example.com", "also@example.com", "bad2@example.com"}, "s", "t");
    auto got = smtp::send(r.url(), m);
    ASSERT_TRUE(got) << str(got.error().message());
    ASSERT_EQ(got->rejected.size(), 2u);
    EXPECT_EQ(str(got->rejected[0].recipient), "bad1@example.com");
    EXPECT_EQ(got->rejected[0].reply.code, 550);
    EXPECT_EQ(str(got->rejected[0].reply.enhanced), "5.1.1");
    EXPECT_EQ(str(got->rejected[0].reply.text), "No such user here");
    ASSERT_EQ(r.taken->size(), 1u);
    EXPECT_EQ(r.taken->envelope(0).to.size(), 2u);

    encoding::email none("a@example.com", {"bad@example.com", "bad3@example.com"}, "s", "t");
    auto all = smtp::send(r.url(), none);
    ASSERT_FALSE(all);
    EXPECT_EQ(all.error().code(), net::errc::smtp_reply);
    auto rep = smtp::reply_of(all.error());
    ASSERT_TRUE(rep);
    EXPECT_EQ(rep->code, 550);
    EXPECT_EQ(str(rep->enhanced), "5.1.1");
    EXPECT_EQ(str(rep->text), "No such user here");
    EXPECT_NE(str(all.error().message()).find("RCPT TO:<bad3@example.com>"), std::string::npos) << str(all.error().message());

    encoding::email spam("spammer@example.com", {"good@example.com"}, "s", "t");
    auto refused = smtp::send(r.url(), spam);
    ASSERT_FALSE(refused);
    auto sr = smtp::reply_of(refused.error());
    ASSERT_TRUE(sr);
    EXPECT_EQ(sr->code, 550);
    EXPECT_EQ(str(sr->text), "Go away\nfor good");
    EXPECT_EQ(str(sr->to_string()), "550 5.7.1 Go away; for good");
    EXPECT_EQ(r.taken->size(), 1u);
    // the session goes on after a refusal
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    EXPECT_FALSE(c->send(spam));
    EXPECT_TRUE(c->send(m));
    EXPECT_FALSE(c->send(none));
    EXPECT_TRUE(c->send(m));
    (void)c->quit();
    EXPECT_EQ(r.taken->size(), 3u);
    r.stop();
}

TEST(SmtpClient_Tests, AHandlersRefusal) {
    Running r;
    r.srv.handle([](smtp::message m) {
        if (m.size() > 2000) {
            return smtp::reply{554, sgcl::string("5.6.0"), sgcl::string("Content rejected")};
        }
        return smtp::reply{250, sgcl::string("2.0.0"), sgcl::string("Ok: queued as XYZ")};
    });
    r.start(false);
    auto ok = smtp::send(r.url(), simple_message());
    ASSERT_TRUE(ok) << str(ok.error().message());
    EXPECT_EQ(str(ok->reply.text), "Ok: queued as XYZ");
    encoding::email big("a@example.com", {"b@example.com"}, "s", sgcl::string(std::string(5000, 'x')));
    auto no = smtp::send(r.url(), big);
    ASSERT_FALSE(no);
    EXPECT_EQ(smtp::reply_of(no.error())->code, 554);
    r.stop();
}

TEST(SmtpClient_Tests, SizeIsCheckedBeforeSending) {
    Running r;
    r.srv.max_message_bytes = 1000;
    r.start();
    encoding::email big("a@example.com", {"b@example.com"}, "s", sgcl::string(std::string(5000, 'x')));
    auto got = smtp::send(r.url(), big);
    ASSERT_FALSE(got);
    EXPECT_EQ(got.error().code(), net::errc::smtp_unsupported);
    EXPECT_EQ(r.taken->size(), 0u);
    EXPECT_TRUE(smtp::send(r.url(), simple_message()));
    r.stop();
}

TEST(SmtpClient_Tests, StartTlsAndImplicitTls) {
    Running r;
    r.srv.starttls = serving();
    r.start();
    smtp::options o;
    o.tls = trusted();
    auto c = smtp::client::connect(r.url(), o);
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_TRUE(c->is_tls());
    EXPECT_FALSE(c->has("STARTTLS"));   // the second EHLO's list
    ASSERT_TRUE(c->send(simple_message()));
    (void)c->quit();
    EXPECT_TRUE(r.taken->envelope(0).tls);
    // an untrusted certificate is the error, never clear text
    smtp::options untrusted;
    auto bad = smtp::client::connect(r.url(), untrusted);
    ASSERT_FALSE(bad);
    // STARTTLS off: clear text, by choice
    smtp::options plain;
    plain.starttls = false;
    auto p = smtp::client::connect(r.url(), plain);
    ASSERT_TRUE(p);
    EXPECT_FALSE(p->is_tls());
    EXPECT_TRUE(p->has("STARTTLS"));
    (void)p->quit();
    r.stop();

    // a server without STARTTLS: required is refused
    Running clear;
    clear.start();
    smtp::options req;
    req.require_tls = true;
    auto refused = smtp::client::connect(clear.url(), req);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::smtp_tls_required);
    auto opportunistic = smtp::client::connect(clear.url());
    ASSERT_TRUE(opportunistic);
    EXPECT_FALSE(opportunistic->is_tls());
    (void)opportunistic->quit();
    clear.stop();

    // smtps://: TLS from the first byte
    Running implicit;
    implicit.start(true, true);
    auto s = smtp::send(implicit.url("smtps"), simple_message(), o);
    ASSERT_TRUE(s) << str(s.error().message());
    EXPECT_TRUE(implicit.taken->envelope(0).tls);
    implicit.stop();
}

TEST(SmtpClient_Tests, Authentication) {
    Running r;
    r.srv.starttls = serving();
    r.srv.auth = [](const sgcl::string& user, sgcl::string_view pass) { return user == "alice" && pass == "p@ss:word"; };
    r.start();
    smtp::options o;
    o.tls = trusted();
    o.username = "alice";
    o.password = "p@ss:word";
    ASSERT_TRUE(smtp::send(r.url(), simple_message(), o));
    EXPECT_EQ(str(r.taken->envelope(0).user), "alice");
    // the credentials in the URL, percent-encoded
    smtp::options tls_only;
    tls_only.tls = trusted();
    auto by_url = smtp::send(r.url("smtp", "alice:p%40ss%3Aword@"), simple_message(), tls_only);
    ASSERT_TRUE(by_url) << str(by_url.error().message());
    // LOGIN asked for
    o.auth = "login";
    ASSERT_TRUE(smtp::send(r.url(), simple_message(), o));
    o.auth = "";
    // a wrong password
    o.password = "nope";
    auto bad = smtp::send(r.url(), simple_message(), o);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), net::errc::smtp_auth_failed);
    EXPECT_EQ(smtp::reply_of(bad.error())->code, 535);
    EXPECT_EQ(str(smtp::reply_of(bad.error())->enhanced), "5.7.8");
    // a mechanism the server does not offer
    o.password = "p@ss:word";
    o.auth = "XOAUTH2";
    auto mech = smtp::send(r.url(), simple_message(), o);
    ASSERT_FALSE(mech);
    EXPECT_EQ(mech.error().code(), net::errc::smtp_unsupported);
    // never in clear text unless allowed
    smtp::options clear;
    clear.starttls = false;
    clear.username = "alice";
    clear.password = "p@ss:word";
    auto refused = smtp::send(r.url(), simple_message(), clear);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::smtp_tls_required);
    clear.allow_insecure_auth = true;
    auto unoffered = smtp::send(r.url(), simple_message(), clear);   // the server offers AUTH over TLS only
    ASSERT_FALSE(unoffered);
    EXPECT_EQ(unoffered.error().code(), net::errc::smtp_unsupported);
    EXPECT_EQ(r.taken->size(), 3u);
    r.stop();

    Running lax;
    lax.srv.auth = [](const sgcl::string& user, sgcl::string_view pass) { return user == "u" && pass == "p"; };
    lax.srv.allow_insecure_auth = true;
    lax.start();
    smtp::options l;
    l.username = "u";
    l.password = "p";
    l.allow_insecure_auth = true;
    ASSERT_TRUE(smtp::send(lax.url(), simple_message(), l));
    EXPECT_EQ(str(lax.taken->envelope(0).user), "u");
    lax.stop();
}

TEST(SmtpClient_Tests, Utf8EightBitAndDsn) {
    Running r;
    r.start();
    encoding::email m("Łucja <łucja@przykład.pl>", {"zoë@example.fr"}, "Zażółć", "Treść ąę\n");
    auto got = smtp::send(r.url(), m);
    ASSERT_TRUE(got) << str(got.error().message());
    auto e = r.taken->envelope(0);
    EXPECT_TRUE(e.smtputf8);
    EXPECT_EQ(str(e.from), "łucja@przykład.pl");
    EXPECT_EQ(str(e.body), "8BITMIME");
    auto text = r.taken->text(0);
    EXPECT_NE(text.find("From: Łucja <łucja@przykład.pl>"), std::string::npos) << text;   // RFC 6532 in the head
    EXPECT_NE(text.find("Content-Transfer-Encoding: 8bit"), std::string::npos);
    // ASCII addresses: no SMTPUTF8, the head encoded, the body 8bit
    encoding::email a("Łucja <lucja@example.pl>", {"zoe@example.fr"}, "Zażółć", "Treść\n");
    ASSERT_TRUE(smtp::send(r.url(), a));
    EXPECT_FALSE(r.taken->envelope(1).smtputf8);
    EXPECT_EQ(r.taken->text(1).find("Łucja"), std::string::npos);

    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    smtp::envelope dsn;
    dsn.from = "a@example.com";
    dsn.to.push_back(sgcl::string("b@example.com"));
    dsn.to.push_back(sgcl::string("c@example.com"));
    dsn.ret = "hdrs";
    dsn.envid = "QQ314159 +=x";
    dsn.notify.push_back(sgcl::string("SUCCESS,FAILURE"));
    dsn.orcpt.push_back(sgcl::string("rfc822;b@example.com"));
    dsn.orcpt.push_back(sgcl::string("c+x@example.com"));
    ASSERT_TRUE(c->send(simple_message(), dsn));
    (void)c->quit();
    auto d = r.taken->envelope(2);
    EXPECT_EQ(str(d.ret), "HDRS");
    EXPECT_EQ(str(d.envid), "QQ314159 +=x");
    ASSERT_EQ(d.notify.size(), 2u);
    EXPECT_EQ(str(d.notify[0]), "SUCCESS,FAILURE");
    EXPECT_EQ(str(d.notify[1]), "SUCCESS,FAILURE");
    ASSERT_EQ(d.orcpt.size(), 2u);
    EXPECT_EQ(str(d.orcpt[0]), "rfc822;b@example.com");
    EXPECT_EQ(str(d.orcpt[1]), "rfc822;c+x@example.com");
    EXPECT_GT(d.size, 0u);
    r.stop();
}

TEST(SmtpClient_Tests, ALargeMessage) {
    Running r;
    r.start();
    encoding::email m("a@example.com", {"b@example.com"}, "big", "see the file");
    std::string data(5 << 20, '\0');
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = char(i * 2654435761u >> 13);
    }
    m.attach("big.bin", bytes_of(data));
    auto got = smtp::send(r.url(), m);
    ASSERT_TRUE(got) << str(got.error().message());
    auto back = encoding::email::parse(sgcl::string(r.taken->text(0)));
    ASSERT_TRUE(back);
    auto atts = back->attachments();
    ASSERT_EQ(atts.size(), 1u);
    EXPECT_EQ(str(atts[0].content()), data);
    r.stop();
}

TEST(SmtpClient_Tests, DotsLineBreaksAndBinaryOfARawMessage) {
    Running r;
    r.start();
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    smtp::envelope e;
    e.from = "a@example.com";
    e.to.push_back(sgcl::string("b@example.com"));
    // BDAT (the server offers CHUNKING): bytes as they are, line breaks CRLF
    ASSERT_TRUE(c->send(e, ".\n..\n. x\nlf only\nbare\rcr\nno end"));
    EXPECT_EQ(r.taken->text(0), ".\r\n..\r\n. x\r\nlf only\r\nbare\r\ncr\r\nno end\r\n");
    ASSERT_TRUE(c->send(e, ""));
    EXPECT_EQ(r.taken->text(1), "");
    (void)c->quit();
    r.stop();
}

TEST(SmtpClient_Tests, RefusalsOfWhatCannotBeSent) {
    Running r;
    r.start();
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    smtp::envelope empty;
    empty.from = "a@example.com";
    auto none = c->send(empty, "x");
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), std::errc::invalid_argument);
    smtp::envelope inject;
    inject.from = "a@example.com>\r\nRCPT TO:<evil@example.com";
    inject.to.push_back(sgcl::string("b@example.com"));
    auto i = c->send(inject, "x");
    ASSERT_FALSE(i);
    EXPECT_EQ(i.error().code(), std::errc::invalid_argument);
    smtp::envelope bad_to;
    bad_to.from = "a@example.com";
    bad_to.to.push_back(sgcl::string("b@example.com>"));
    EXPECT_FALSE(c->send(bad_to, "x"));
    bad_to.to.clear();
    bad_to.to.push_back(sgcl::string(""));
    EXPECT_FALSE(c->send(bad_to, "x"));
    ASSERT_TRUE(c->noop());   // nothing was sent: the session is whole
    (void)c->quit();
    EXPECT_EQ(r.taken->size(), 0u);
    encoding::email no_rcpt;
    no_rcpt.set_from("a@example.com");
    EXPECT_FALSE(smtp::send(r.url(), no_rcpt));
    r.stop();

    EXPECT_EQ(smtp::send("http://x/", simple_message()).error().code(), net::errc::unsupported_scheme);
    EXPECT_EQ(smtp::send("smtp://", simple_message()).error().code(), net::errc::invalid_url);
    EXPECT_EQ(smtp::send("not a url", simple_message()).error().code(), net::errc::invalid_url);
    EXPECT_EQ(smtp::send("smtp://127.0.0.1:1", simple_message()).error().code(), std::errc::connection_refused);
    EXPECT_FALSE(smtp::reply_of(io::error(io::errc::closed, "x")));
    EXPECT_FALSE(smtp::reply_of(net::detail::net_error(net::errc::smtp_reply, "x", sgcl::string("garbage"))));
    auto plain = smtp::reply_of(net::detail::net_error(net::errc::smtp_reply, "x", sgcl::string("421 Service closing")));
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->code, 421);
    EXPECT_EQ(str(plain->enhanced), "");
    EXPECT_EQ(str(plain->text), "Service closing");
    EXPECT_TRUE(smtp::reply{354}.positive());
    EXPECT_FALSE(smtp::reply{450}.positive());
    EXPECT_FALSE(smtp::reply().positive());
    EXPECT_EQ(str(smtp::reply{250}.to_string()), "250");
}

// A message with neither Sender nor From is refused before anything goes
// out; null_sender takes the null path <> for it (a bounce, a DSN)
TEST(SmtpClient_Tests, AMessageWithoutASender) {
    Running r;
    r.start();
    encoding::email nobody({.to = {"bob@example.org"}, .subject = "s", .text = "t"});
    auto refused = smtp::send(r.url(), nobody);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::invalid_argument);
    EXPECT_NE(str(refused.error().message()).find("the message has no sender (From or Sender)"), std::string::npos);
    // decided before the connection: a server that is not there is never reached
    auto unreached = smtp::send("smtp://127.0.0.1:1", nobody);
    ASSERT_FALSE(unreached);
    EXPECT_EQ(unreached.error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(smtp::async_send(r.url(), nobody).wait());
    smtp::options far;
    far.port = 1;
    auto undelivered = smtp::deliver(nobody, far);
    ASSERT_FALSE(undelivered);
    EXPECT_EQ(undelivered.error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(smtp::async_deliver(nobody, far).wait());
    // a session: refused, the session whole, no MAIL sent
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    auto in_session = c->send(nobody);
    ASSERT_FALSE(in_session);
    EXPECT_EQ(in_session.error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(c->async_send(nobody).wait());
    ASSERT_TRUE(c->noop());
    EXPECT_EQ(r.taken->size(), 0u);
    // From: as before
    encoding::email from_only({.from = "alice@example.com", .to = {"bob@example.org"}});
    ASSERT_TRUE(c->send(from_only));
    EXPECT_EQ(str(r.taken->envelope(0).from), "alice@example.com");
    // Sender alone: the reverse path
    encoding::email by_sender({.to = {"bob@example.org"}});
    by_sender.set_header("Sender", "Secretary <sec@example.com>");
    ASSERT_TRUE(c->send(by_sender));
    EXPECT_EQ(str(r.taken->envelope(1).from), "sec@example.com");
    // an envelope the program gives is its own: "" is the null path, as asked
    smtp::envelope bounce;
    bounce.to.push_back(sgcl::string("bob@example.org"));
    ASSERT_TRUE(c->send(nobody, bounce));
    EXPECT_EQ(str(r.taken->envelope(2).from), "");
    (void)c->quit();
    // null_sender: MAIL FROM:<>, one line and in a session
    smtp::options null_path;
    null_path.null_sender = true;
    auto sent = smtp::send(r.url(), nobody, null_path);
    ASSERT_TRUE(sent) << str(sent.error().message());
    ASSERT_EQ(r.taken->size(), 4u);
    EXPECT_EQ(str(r.taken->envelope(3).from), "");
    auto with_null = smtp::client::connect(r.url(), null_path);
    ASSERT_TRUE(with_null);
    ASSERT_TRUE(with_null->send(nobody));
    EXPECT_EQ(str(r.taken->envelope(4).from), "");
    // with a From, null_sender changes nothing
    ASSERT_TRUE(with_null->send(from_only));
    EXPECT_EQ(str(r.taken->envelope(5).from), "alice@example.com");
    (void)with_null->quit();
    r.stop();
}

TEST(SmtpClient_Tests, MalformedReplies) {
    auto expect = [](std::vector<std::string> script, error_code code, const char* what) {
        RawPeer p(std::move(script));
        auto c = smtp::client::connect(p.url());
        ASSERT_FALSE(c) << what;
        EXPECT_EQ(c.error().code(), code) << what << ": " << str(c.error().message());
    };
    expect({"hello there\r\n"}, net::errc::malformed_smtp_reply, "not a reply");
    expect({"220-first\r\n221 other code\r\n"}, net::errc::malformed_smtp_reply, "codes differ");
    expect({"220x no space\r\n"}, net::errc::malformed_smtp_reply, "no separator");
    expect({"220 " + std::string(5000, 'x') + "\r\n"}, net::errc::malformed_smtp_reply, "line too long");
    expect({"220-going on\r\n"}, io::errc::unexpected_eof, "cut short");
    expect({}, io::errc::unexpected_eof, "nothing");
    expect({"554 5.7.1 No service for you\r\n"}, net::errc::smtp_reply, "refused greeting");
    expect({"220 ok\r\n", "250-x\r\n999 bad\r\n"}, net::errc::malformed_smtp_reply, "EHLO broken");
    expect({"220 ok\r\n", "451 4.3.0 later\r\n"}, net::errc::smtp_reply, "EHLO temporary");
    // EHLO unknown: HELO, no extensions
    {
        RawPeer p({"220 old\r\n", "500 what\r\n", "250 old.test\r\n", "221 bye\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_FALSE(c->has("PIPELINING"));
        EXPECT_EQ(c->max_size(), 0u);
        (void)c->quit();
    }
    // a multi-line greeting
    {
        RawPeer p({"220-mx.test\r\n220-second line\r\n220 third\r\n", "250-mx.test\r\n250-SIZE 100\r\n250 AUTH=LOGIN\r\n", "221 bye\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_EQ(str(c->greeting()), "mx.test\nsecond line\nthird");
        EXPECT_EQ(c->max_size(), 100u);
        EXPECT_EQ(str(c->extension("AUTH")), "LOGIN");
        (void)c->quit();
    }
    // the reply to the data never comes: the connection's end
    {
        RawPeer p({"220 ok\r\n", "250 ok\r\n", "250 ok\r\n", "250 ok\r\n", "354 go\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c);
        auto s = c->send(simple_message());
        ASSERT_FALSE(s);
        EXPECT_TRUE(s.error().is_eof() || s.error().code() == std::errc::connection_reset || s.error().code() == std::errc::broken_pipe)
            << str(s.error().message());
        EXPECT_FALSE(c->noop());   // broken
    }
}

namespace {
    // The server's side of an in-memory pair: each piece one write, which a
    // read of the client takes alone (a write of connection::in_memory waits
    // for the reads that take it, nothing buffered between the ends), then
    // the end of the stream
    async::task<> written_in_pieces(net::connection c, std::vector<std::string> pieces) {
        for (const std::string& p : pieces) {
            if (!co_await c.async_write(sgcl::string(p))) {
                break;
            }
        }
        (void)c.close_write();
    }

    // A reply as the client's reader reads it from those pieces
    expected<smtp::reply, io::error> reply_from(std::vector<std::string> pieces) {
        auto [client, server] = net::connection::in_memory();
        tracked_ptr s = make_tracked<smtp::detail::ClientState>();
        s->server = sgcl::string("memory");
        s->o.timeout = 60s;   // a net: every byte is written before the reader waits for it
        s->wire = make_tracked<smtp::detail::SmtpWire>(client);
        auto writing = async::spawn(written_in_pieces(server, std::move(pieces)));
        auto r = async::spawn(smtp::detail::read_reply(s, smtp::detail::GreetingWait, sgcl::string("greeting"))).wait();
        (void)client.close();
        writing.wait();
        (void)server.close();
        return r;
    }
}

// A reply line of exactly the reader's limit (MaxReplyLine: 4096 bytes
// without its CRLF) is taken however the reads cut it, also when one ends
// between its CR and its LF: the buffer then holds the limit and the CR, no
// line past the limit yet, as the server's machine judges it (machine.h,
// _take_line; DESIGN 959). Taken whole, it was taken before too; cut there,
// it was refused as too long. A line one byte longer is refused however it
// comes.
// A SIZE past 2^64 - 1 (RFC 1870 §4 sets no bound on the number) is no
// limit the client can hold: max_size() answers 0, as for a SIZE without
// a number, its text kept as it came. The module review's D5: the number
// wrapped, 2^64 + 3 read as 3, and every message over 3 bytes was refused
// before it was sent
TEST(SmtpClient_Tests, ASizePastTwoToTheSixtyFourIsNoLimit) {
    struct Case {
        const char* size;
        uint64_t max;
    };
    const std::vector<Case> cases = {
        {"18446744073709551615", UINT64_MAX},   // 2^64 - 1: at the limit, taken
        {"18446744073709551616", 0},            // 2^64
        {"18446744073709551619", 0},            // 2^64 + 3
        {"99999999999999999999999", 0},
        {"", 0},                                // SIZE without a number
    };
    for (const auto& c : cases) {
        const std::string ehlo = std::string("250-mx.test\r\n250 SIZE") + (*c.size ? " " : "") + c.size + "\r\n";
        RawPeer p({"220 ok\r\n", ehlo, "221 bye\r\n"});
        auto cl = smtp::client::connect(p.url());
        ASSERT_TRUE(cl) << str(cl.error().message());
        EXPECT_EQ(cl->max_size(), c.max) << c.size;
        EXPECT_EQ(str(cl->extension("SIZE")), c.size);
        (void)cl->quit();
    }
}

// has(), extension() and capabilities() at their edges (DESIGN 1021 point
// 3): a keyword in any case, an empty one, a part of one, one with a space
// after it; "AUTH=" of old servers joined to "AUTH"; a line with no keyword
// names nothing; a server announcing none (HELO's)
TEST(SmtpClient_Tests, ExtensionsAtTheirEdges) {
    {
        RawPeer p({"220 ok\r\n", "250-mx.test\r\n250-size 100\r\n250-PIPELINING\r\n250-\r\n250-AUTH PLAIN\r\n250 AUTH=LOGIN\r\n", "221 bye\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_TRUE(c->has("Pipelining"));
        EXPECT_TRUE(c->has("SIZE"));
        EXPECT_FALSE(c->has(""));
        EXPECT_FALSE(c->has("PIPE"));
        EXPECT_FALSE(c->has("PIPELINING "));
        EXPECT_FALSE(c->has("STARTTLS"));
        EXPECT_EQ(str(c->extension("auth")), "PLAIN LOGIN");
        EXPECT_EQ(str(c->extension("")), "");
        const auto caps = c->capabilities();
        ASSERT_EQ(caps.size(), 3u);
        EXPECT_EQ(str(caps[0]), "SIZE 100");
        EXPECT_EQ(str(caps[1]), "PIPELINING");
        EXPECT_EQ(str(caps[2]), "AUTH PLAIN LOGIN");
        (void)c->quit();
    }
    {
        RawPeer p({"220 old\r\n", "500 what\r\n", "250 old.test\r\n", "221 bye\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_TRUE(c->capabilities().empty());
        EXPECT_FALSE(c->has("SIZE"));
        EXPECT_FALSE(c->has(""));
        (void)c->quit();
    }
}

// What one EHLO reply makes the client keep is bounded (DESIGN 1006 item 3:
// a store the server fills): 64 extension lines and 16384 bytes of them
// are kept, one line or one byte more fails the connect with
// limit_exceeded (the reply breaks no RFC; the bound is the client's), the
// counts in the error and the connection closed. The old client kept every
// line of a reply (up to the reader's 1000 lines of 4096 bytes)
TEST(SmtpClient_Tests, AnEhloReplyIsKeptUpToItsBound) {
    const size_t lines = smtp::detail::MaxEhloLines, bytes = smtp::detail::MaxEhloBytes;
    ASSERT_EQ(lines, 64u);
    ASSERT_EQ(bytes, 16384u);
    // n extension lines "X<i>", the last one ending the reply
    auto reply_of = [](const std::vector<std::string>& ext) {
        std::string r = "250-mx.test\r\n";
        for (size_t i = 0; i < ext.size(); ++i) {
            r += (i + 1 < ext.size() ? "250-" : "250 ") + ext[i] + "\r\n";
        }
        return r;
    };
    auto named = [](size_t n) {
        std::vector<std::string> ext;
        for (size_t i = 0; i < n; ++i) {
            ext.push_back("X" + std::to_string(i));
        }
        return ext;
    };
    // 8 lines of 2048 bytes: 16384 bytes, the bound itself
    auto long_lines = [](size_t extra) {
        std::vector<std::string> ext;
        for (size_t i = 0; i < 8; ++i) {
            ext.push_back("L" + std::to_string(i) + " " + std::string(2048 - 3 + (i == 7 ? extra : 0), 'p'));
        }
        return ext;
    };
    {
        RawPeer p({"220 ok\r\n", reply_of(named(lines)), "221 bye\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_EQ(c->capabilities().size(), lines);
        EXPECT_TRUE(c->has("X63"));
        (void)c->quit();
    }
    {
        RawPeer p({"220 ok\r\n", reply_of(named(lines + 1))});
        auto c = smtp::client::connect(p.url());
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), net::errc::limit_exceeded);
        EXPECT_EQ(str(c.error().op()), "smtp EHLO");
        EXPECT_NE(str(c.error().message()).find("65 extension lines"), std::string::npos) << str(c.error().message());
    }
    {
        const auto at = long_lines(0);
        size_t sum = 0;
        for (const auto& l : at) {
            sum += l.size();
        }
        ASSERT_EQ(sum, bytes);
        RawPeer p({"220 ok\r\n", reply_of(at), "221 bye\r\n"});
        auto c = smtp::client::connect(p.url());
        ASSERT_TRUE(c) << str(c.error().message());
        ASSERT_EQ(c->capabilities().size(), 8u);
        EXPECT_EQ(c->extension("L7").size(), 2045u);
        (void)c->quit();
    }
    {
        RawPeer p({"220 ok\r\n", reply_of(long_lines(1))});
        auto c = smtp::client::connect(p.url());
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), net::errc::limit_exceeded);
        EXPECT_NE(str(c.error().message()).find("of 16385 bytes"), std::string::npos) << str(c.error().message());
    }
}

// The client takes part in the atomics by its word (core/detail/handle_word.h;
// RULES 4 "Shape of types"): store, load, exchange and compare_exchange by the
// session's identity, as a connection does; the constructor from the word is
// the protocol's, not the program's
static_assert(sgcl::req::handle<smtp::client>);
static_assert(std::equality_comparable<smtp::client>);
static_assert(!std::is_constructible_v<smtp::client, sgcl::detail::FromWord, const sgcl::tracked_ptr<smtp::detail::ClientState>&>);

TEST(SmtpClient_Tests, AnAtomicClientByIdentity) {
    RawPeer pa({"220 ok\r\n", "250 a.test\r\n", "221 bye\r\n"});
    RawPeer pb({"220 ok\r\n", "250 b.test\r\n", "221 bye\r\n"});
    auto a = smtp::client::connect(pa.url());
    ASSERT_TRUE(a) << str(a.error().message());
    auto b = smtp::client::connect(pb.url());
    ASSERT_TRUE(b) << str(b.error().message());
    sgcl::atomic<smtp::client> current;
    EXPECT_TRUE(current.load() == smtp::client());   // empty until stored
    current.store(*a);
    EXPECT_TRUE(current.load() == *a);
    smtp::client expected = *b;
    EXPECT_FALSE(current.compare_exchange_strong(expected, *b));   // not the session held
    EXPECT_TRUE(expected == *a);                                   // given back the one held
    EXPECT_TRUE(current.compare_exchange_strong(expected, *b));
    EXPECT_TRUE(current.load() == *b);
    EXPECT_TRUE(current.exchange(*a) == *b);
    EXPECT_TRUE(current.load().quit());   // the session itself, through the loaded handle
    EXPECT_TRUE(b->quit());
}

// A live client moved from is the same session, as its page says (a move of
// a handle copies its word): == its source and its target, and an
// operation through it reaches the session
TEST(SmtpClient_Tests, AMovedFromClientIsTheSameSession) {
    RawPeer p({"220 ok\r\n", "250 mx.test\r\n", "250 2.0.0 reset\r\n", "221 bye\r\n"});
    auto c = smtp::client::connect(p.url());
    ASSERT_TRUE(c) << str(c.error().message());
    smtp::client moved = *c;
    const smtp::client taken = std::move(moved);
    EXPECT_TRUE(taken == *c);
    EXPECT_TRUE(moved == *c);   // the word kept: the same session
    EXPECT_TRUE(bool(moved));
    EXPECT_TRUE(moved.reset());   // RSET through the moved-from handle, answered by the session's server
    EXPECT_TRUE(taken.quit());
}

TEST(SmtpClient_Tests, AReplyLineOfTheLimitCutBetweenItsCrAndLf) {
    using pieces = std::vector<std::string>;
    const size_t max = smtp::detail::MaxReplyLine;
    const std::string at_limit = "220 " + std::string(max - 4, 'x');
    ASSERT_EQ(at_limit.size(), 4096u);
    for (const pieces& p : {pieces{at_limit + "\r\n"}, pieces{at_limit + "\r", "\n"}, pieces{at_limit, "\r", "\n"}}) {
        auto r = reply_from(p);
        ASSERT_TRUE(r) << p.size() << " pieces: " << str(r.error().message());
        EXPECT_EQ(r->code, 220);
        EXPECT_EQ(r->text.size(), max - 4);
    }
    const std::string over = at_limit + "x";
    for (const pieces& p : {pieces{over + "\r\n"}, pieces{over + "\r", "\n"}, pieces{over, "\r\n"}}) {
        auto r = reply_from(p);
        ASSERT_FALSE(r) << p.size() << " pieces";
        EXPECT_EQ(r.error().code(), net::errc::malformed_smtp_reply);
        EXPECT_NE(str(r.error().message()).find("line too long"), std::string::npos) << str(r.error().message());
    }
}

// The peer that never greets stays silent until the client hangs up: what
// ends each wait is the client's timeout or its stop, which the error tells
// (with neither, the peer's net of 60 s ends it with the end of the stream),
// not how soon it came (RULES, tests under load)
TEST(SmtpClient_Tests, TimeoutsAndTheStop) {
    {
        RawPeer p({"<wait>"}, false);   // never greets
        smtp::options o;
        o.timeout = 200ms;
        auto c = smtp::client::connect(p.url(), o);
        ASSERT_FALSE(c);
        EXPECT_TRUE(c.error().is_timeout()) << str(c.error().message());
    }
    {
        RawPeer p({"<wait>"}, false);
        async::stop_source stop;
        smtp::options o;
        o.stop = stop.token();
        auto t = async::spawn(smtp::client::async_connect(p.url(), o));
        std::this_thread::sleep_for(100ms);   // the connect waiting for the greeting, likely; stopped before it, it ends the same
        stop.request_stop();
        auto c = t.wait();
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), std::errc::operation_canceled);
    }
    {
        async::stop_source stop;
        stop.request_stop();
        smtp::options o;
        o.stop = stop.token();
        Running r;
        r.start();
        auto c = smtp::client::connect(r.url(), o);
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), std::errc::operation_canceled);
        r.stop();
    }
    {
        // a stop during a session's send: the handler answers only after
        // the stop and the send's end, so that the send cannot end first
        // on a slow machine (it waited 3 s before)
        tracked_ptr<std::atomic<bool>> go = make_tracked<std::atomic<bool>>(false);
        Running r;
        r.srv.handle([go](smtp::message) { return held_until(go); });
        r.start(false);
        async::stop_source stop;
        smtp::options o;
        o.stop = stop.token();
        auto c = smtp::client::connect(r.url(), o);
        ASSERT_TRUE(c);
        auto t = async::spawn(c->async_send(simple_message()));
        std::this_thread::sleep_for(100ms);
        stop.request_stop();
        auto s = t.wait();
        *go = true;
        ASSERT_FALSE(s);
        EXPECT_EQ(s.error().code(), std::errc::operation_canceled);
        EXPECT_FALSE(c->noop());
        r.stop();
    }
}

TEST(SmtpClient_Tests, DeliveryByMx) {
    using namespace dns_test;
    Running r;
    r.start(true, false, true);   // the exchanger localhost.: both loopbacks (DESIGN 1482)
    Behaviour b;
    b.zone = {rr_mx("example.test.", 10, "localhost."), rr_mx("null.test.", 0, ".")};
    b.rcode["gone.test."] = 3;   // NXDOMAIN
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    smtp::options o;
    o.dns = dns.options();
    o.port = r.port;
    encoding::email m("a@sender.test", {"x@example.test", "y@example.test"}, "direct", "hi");
    auto got = smtp::deliver(m, o);
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_TRUE(got->rejected.empty());
    ASSERT_EQ(r.taken->size(), 1u);
    EXPECT_EQ(r.taken->envelope(0).to.size(), 2u);
    // a domain that takes no mail, one that is not there: rejections beside the delivery
    encoding::email mixed("a@sender.test", {"x@example.test", "n@null.test", "g@gone.test"}, "direct", "hi");
    auto part = smtp::async_deliver(mixed, o).wait();
    ASSERT_TRUE(part) << str(part.error().message());
    ASSERT_EQ(part->rejected.size(), 2u);
    EXPECT_EQ(str(part->rejected[0].recipient), "n@null.test");
    EXPECT_EQ(part->rejected[0].reply.code, 556);
    EXPECT_EQ(part->rejected[1].reply.code, 0);
    encoding::email nowhere("a@sender.test", {"n@null.test"}, "direct", "hi");
    auto failed = smtp::deliver(nowhere, o);
    ASSERT_FALSE(failed);
    EXPECT_EQ(smtp::reply_of(failed.error())->code, 556);
    // no sender: refused before the DNS; with null_sender, delivered from <>
    encoding::email nobody({.to = {"x@example.test"}, .subject = "bounce"});
    auto refused = smtp::deliver(nobody, o);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::invalid_argument);
    smtp::options null_path = o;
    null_path.null_sender = true;
    auto bounced = smtp::deliver(nobody, null_path);
    ASSERT_TRUE(bounced) << str(bounced.error().message());
    EXPECT_EQ(str(r.taken->envelope(r.taken->size() - 1).from), "");
    r.stop();
}

// The audit's findings (DESIGN 540, net-mail-cloud 5, 11, 20): each case below
// was sent or reported as it was before the repair

// net-mail-cloud 5: no string of the program writes a command of its own. A
// CR or LF in VRFY's argument, in RET, NOTIFY or ORCPT's address type, in the
// name EHLO gives: EINVAL, nothing sent, the session usable after
TEST(SmtpClientAudit, NoStringWritesACommand) {
    Running r;
    r.start();
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c) << str(c.error().message());
    for (const char* bad : {"a\r\nNOOP", "a@b\r\nRCPT TO:<x@evil.test>", "a\nb", "a\rb", "a\x1b[2Jb"}) {
        auto v = c->verify(sgcl::string(bad));
        ASSERT_FALSE(v) << bad;
        EXPECT_EQ(v.error().code(), std::errc::invalid_argument) << bad;
    }
    auto nul = c->verify(sgcl::string(std::string_view("a\0b", 3)));
    ASSERT_FALSE(nul);
    EXPECT_EQ(nul.error().code(), std::errc::invalid_argument);
    auto still = c->verify("b@example.com");
    ASSERT_TRUE(still) << str(still.error().message());
    EXPECT_EQ(still->code, 252);   // the reply to this VRFY, not to a command written before
    auto refused = [&](smtp::envelope e, const char* what) {
        auto s = c->send(e, "Subject: x\r\n\r\nx\r\n");
        ASSERT_FALSE(s) << what;
        EXPECT_EQ(s.error().code(), std::errc::invalid_argument) << what << ": " << str(s.error().message());
    };
    smtp::envelope base;
    base.from = "a@example.com";
    base.to.push_back(sgcl::string("b@example.com"));
    {
        auto e = base;
        e.notify.push_back(sgcl::string("NEVER\r\nRSET"));
        refused(e, "NOTIFY with a line break");
    }
    for (const char* notify : {"NEVER,SUCCESS", "SUCCESS,", ",DELAY", "SOMETIMES", "SUCCESS FAILURE"}) {
        auto e = base;
        e.notify.push_back(sgcl::string(notify));
        refused(e, notify);
    }
    for (const char* ret : {"FULL\r\nRSET", "PARTIAL", "FULL "}) {
        auto e = base;
        e.ret = sgcl::string(ret);
        refused(e, ret);
    }
    for (const char* orcpt : {"rfc822\r\nRSET;a@b", "rfc 822;a@b", ";a@b", "rfc822<x>;a@b"}) {
        auto e = base;
        e.orcpt.push_back(sgcl::string(orcpt));
        refused(e, orcpt);
    }
    EXPECT_EQ(r.taken->size(), 0u);
    // the values RFC 3461 has, in any case, are sent
    auto good = base;
    good.ret = "full";
    good.notify.push_back(sgcl::string("success,Failure,DELAY"));
    good.orcpt.push_back(sgcl::string("x-local+1;a b@c"));
    auto sent = c->send(good, "Subject: x\r\n\r\nx\r\n");
    ASSERT_TRUE(sent) << str(sent.error().message());
    ASSERT_EQ(r.taken->size(), 1u);
    EXPECT_EQ(str(r.taken->envelope(0).notify[0]), "SUCCESS,FAILURE,DELAY");
    EXPECT_EQ(str(r.taken->envelope(0).orcpt[0]), "x-local+1;a b@c");
    (void)c->quit();
    // the name EHLO gives
    for (const char* name : {"mx.test\r\nRSET", "mx test", "mx\x01.test"}) {
        smtp::options o;
        o.hostname = name;
        auto h = smtp::client::connect(r.url(), o);
        ASSERT_FALSE(h) << name;
        EXPECT_EQ(h.error().code(), std::errc::invalid_argument) << name;
    }
    smtp::options named;
    named.hostname = "client.example.test";
    EXPECT_TRUE(smtp::client::connect(r.url(), named));
    // refused before anything is dialled: nothing listens on port 1
    smtp::options bad_name;
    bad_name.hostname = "mx\r\nRSET";
    auto undialled = smtp::client::connect("smtp://127.0.0.1:1", bad_name);
    ASSERT_FALSE(undialled);
    EXPECT_EQ(undialled.error().code(), std::errc::invalid_argument);
    auto unsent = smtp::send("smtp://127.0.0.1:1", simple_message(), bad_name);
    ASSERT_FALSE(unsent);
    EXPECT_EQ(unsent.error().code(), std::errc::invalid_argument);
    r.stop();
}

// net-mail-cloud 20: an address with a control or a space outside quotes is
// refused before it is sent (EINVAL), not left to the server's 501
TEST(SmtpClientAudit, PathsWithoutControlsOrSpaces) {
    for (const char* bad : {"a b@c.test", "a\x01@c.test", "a@c.test\x7f", "a\t@c.test", "<a@c.test>", "a@c\r.test", "\"a\\>\"@c.test",
                            "\"a\\<x\"@c.test", "\"a b@c.test", "\"a\\"}) {
        EXPECT_FALSE(smtp::detail::smtp_path_ok(bad)) << bad;
    }
    for (const char* good : {"a@c.test", "\"a b\"@c.test", "\"a\\\"b c\"@c.test", "łucja@przykład.pl", "", "a+tag@c.test"}) {
        EXPECT_TRUE(smtp::detail::smtp_path_ok(good)) << good;
    }
    EXPECT_FALSE(smtp::detail::smtp_path_ok(std::string(1025, 'a')));
    EXPECT_TRUE(smtp::detail::smtp_path_ok(std::string(1024, 'a')));
    Running r;
    r.start();
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    smtp::envelope e;
    e.from = "a b@example.com";
    e.to.push_back(sgcl::string("b@example.com"));
    auto s = c->send(e, "Subject: x\r\n\r\nx\r\n");
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().code(), std::errc::invalid_argument);
    e.from = "a@example.com";
    e.to[0] = "b\x01@example.com";
    s = c->send(e, "Subject: x\r\n\r\nx\r\n");
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().code(), std::errc::invalid_argument);
    // the refused address escaped in the error's text: no control reaches a log
    EXPECT_NE(str(s.error().message()).find("b\\x01@example.com"), std::string::npos) << str(s.error().message());
    EXPECT_EQ(str(s.error().message()).find('\x01'), std::string::npos);
    e.from = "a\r\nRSET@example.com";
    e.to[0] = "b@example.com";
    s = c->send(e, "Subject: x\r\n\r\nx\r\n");
    ASSERT_FALSE(s);
    EXPECT_NE(str(s.error().message()).find("a\\x0D\\x0ARSET@example.com"), std::string::npos) << str(s.error().message());
    EXPECT_EQ(str(s.error().message()).find('\r'), std::string::npos);
    EXPECT_EQ(r.taken->size(), 0u);
    r.stop();
}

// net-mail-cloud 11: an URL that cannot be used is reported without its
// password: the error's message never holds the userinfo
TEST(SmtpClientAudit, ErrorsHoldNoPassword) {
    for (const char* url : {"smtps//u:hunter2pw@mx.test", "smtpx://u:hunter2pw@127.0.0.1:1", "smtp://u:hunter2pw@:25", "http://u:hunter2pw@mx.test/"}) {
        auto c = smtp::client::connect(sgcl::string(url));
        ASSERT_FALSE(c) << url;
        EXPECT_EQ(str(c.error().message()).find("hunter2pw"), std::string::npos) << str(c.error().message());
        EXPECT_TRUE(c.error().code() == net::errc::invalid_url || c.error().code() == net::errc::unsupported_scheme) << url;
        auto s = smtp::send(sgcl::string(url), simple_message());
        ASSERT_FALSE(s) << url;
        EXPECT_EQ(str(s.error().message()).find("hunter2pw"), std::string::npos) << str(s.error().message());
    }
}

// The audit's item 4 (DESIGN 540, P6b): deliver checks the addresses once,
// before any lookup, not on each exchanger it dialled: a sender that could
// never be written (a domain literal with "<" or a space) fails the
// delivery at once, no DNS query made, no exchanger reached
TEST(SmtpClientAudit, DeliverChecksTheAddressesOnce) {
    using namespace dns_test;
    Running r;
    r.start(true, false, true);   // the exchanger localhost.: both loopbacks (DESIGN 1482)
    Behaviour b;
    b.zone = {rr_mx("example.test.", 10, "localhost."), rr_mx("example.test.", 20, "localhost.")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    smtp::options o;
    o.dns = dns.options();
    o.port = r.port;
    o.mta_sts = false;
    for (const char* from : {"a@[x<y]", "a@[1.2 3]"}) {
        encoding::email m(from, {"x@example.test"}, "direct", "hi");
        ASSERT_TRUE(m.from()) << from;   // the address the message carries
        ASSERT_FALSE(m.from()->addr().empty()) << from;
        auto got = smtp::deliver(m, o);
        ASSERT_FALSE(got) << from;
        EXPECT_EQ(got.error().code(), std::errc::invalid_argument) << from << ": " << str(got.error().message());
    }
    EXPECT_EQ(b.udp_queries.load() + b.tcp_queries.load(), 0);
    EXPECT_EQ(r.taken->size(), 0u);
    // a good one is delivered, through the lookup
    encoding::email good("a@sender.test", {"x@example.test"}, "direct", "hi");
    auto sent = smtp::deliver(good, o);
    ASSERT_TRUE(sent) << str(sent.error().message());
    EXPECT_GT(b.udp_queries.load() + b.tcp_queries.load(), 0);
    r.stop();
}

// The review of net-mail-cloud 10's repair: deliver's TLS without a policy
// to enforce is not authenticated, so the options' credentials never go
// over it (an exchanger is not authenticated to), and its session is not
// kept for a later handshake that verifies
TEST(SmtpClientAudit, DeliverSendsNoCredentialsOverUncheckedTls) {
    using namespace dns_test;
    sgcl::tracked_ptr<std::atomic<int>> asked = sgcl::make_tracked<std::atomic<int>>(0);
    Running r;
    r.srv.starttls = serving();
    r.srv.auth = [asked](const sgcl::string&, sgcl::string_view) {
        asked->fetch_add(1);
        return true;
    };
    r.start(true, false, true);   // the exchanger localhost.: both loopbacks (DESIGN 1482)
    Behaviour b;
    b.zone = {rr_mx("example.test.", 10, "localhost.")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    smtp::options o;
    o.dns = dns.options();
    o.port = r.port;
    o.mta_sts = false;
    o.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata() + "other_ca.pem")));
    o.tls.session_cache = net::tls::session_cache();
    o.username = "alice";
    o.password = "secret";
    encoding::email m("a@sender.test", {"x@example.test"}, "direct", "hi");
    auto got = smtp::deliver(m, o);
    ASSERT_TRUE(got) << str(got.error().message());
    ASSERT_EQ(r.taken->size(), 1u);
    EXPECT_TRUE(r.taken->envelope(0).tls);
    EXPECT_EQ(str(r.taken->envelope(0).user), "");
    EXPECT_EQ(asked->load(), 0);
    // the unchecked session's tickets never reach the program's cache
    EXPECT_EQ(o.tls.session_cache->size(), 0u);
    // the control: a verified session of the same server and cache keeps its ticket
    smtp::options verified;
    verified.tls = trusted();
    verified.tls.session_cache = o.tls.session_cache;
    auto c = smtp::client::connect(r.url(), verified);
    ASSERT_TRUE(c) << str(c.error().message());
    ASSERT_TRUE(c->send(simple_message()));
    (void)c->quit();
    EXPECT_GT(o.tls.session_cache->size(), 0u);
    r.stop();
}

// email::to_string refuses a word no line of 998 holds in a field written as
// it is (a References of 1100 characters): send and deliver let that
// invalid_argument out of their tasks; now EINVAL, nothing sent
TEST(SmtpClientAudit, AMessageNoLineHoldsIsEinval) {
    Running r;
    r.start();
    encoding::email m({.from = "alice@example.org", .to = {"bob@example.org"}, .subject = "s", .text = "t"});
    m.set_header(string("References"), string("<" + std::string(1100, 'a') + "@example.org>"));
    EXPECT_THROW((void)m.to_string(), std::invalid_argument);
    auto sent = smtp::send(r.url(), m);
    ASSERT_FALSE(sent);
    EXPECT_EQ(sent.error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(smtp::async_send(r.url(), m).wait());
    smtp::options far;
    far.port = 1;
    auto undelivered = smtp::deliver(m, far);
    ASSERT_FALSE(undelivered);
    EXPECT_EQ(undelivered.error().code(), std::errc::invalid_argument);
    auto c = smtp::client::connect(r.url());
    ASSERT_TRUE(c);
    auto in_session = c->send(m);
    ASSERT_FALSE(in_session);
    EXPECT_EQ(in_session.error().code(), std::errc::invalid_argument);
}

// The message as the client sends it (smtp_stuffed: its CRs and LFs 64
// bytes at a time in one mask, the bytes between written whole) against
// the rule written here line by line: a line ends at CRLF, a bare CR or a
// bare LF and is sent with CRLF; a dot that begins a line is doubled (RFC
// 5321 §4.5.2) when the message goes by DATA; a last line without a line
// break gets one; DATA's end follows. Random messages over the bytes that
// matter and plain runs of every length around the blocks
TEST(SmtpClientAudit, StuffedAsTheRuleSays) {
    std::mt19937 rng(20261014);
    const std::vector<std::string> pieces = {".", "..", "x", "\r", "\n", "\r\n", "\n\r", "abcdefghijklmnopqrstuvwxyz0123456789"};
    for (int round = 0; round < 4000; ++round) {
        std::string m;
        for (size_t k = rng() % 16; k > 0; --k) {
            m += rng() % 4 ? pieces[rng() % pieces.size()] : std::string(rng() % 90, 'p');
        }
        for (bool dots : {false, true}) {
            std::string expected;
            size_t at = 0;
            while (at < m.size()) {
                size_t e = m.find_first_of("\r\n", at);
                const size_t line_end = e == std::string::npos ? m.size() : e;
                if (dots && m[at] == '.') {
                    expected += '.';
                }
                expected.append(m, at, line_end - at);
                expected += "\r\n";
                if (e == std::string::npos) {
                    at = m.size();
                } else {
                    at = m[e] == '\r' && e + 1 < m.size() && m[e + 1] == '\n' ? e + 2 : e + 1;
                }
            }
            if (dots) {
                expected += ".\r\n";
            }
            std::string out = "prefix";
            smtp::detail::smtp_stuffed(m, out, dots);
            ASSERT_EQ(out, "prefix" + expected) << round << " dots " << dots;
        }
    }
}

// options::password and oauth_token are crypto::secret_text (DESIGN 770): a
// literal as before, a string by name, the URL's percent-decoded into one;
// the server's hook sees the bytes the client sent (a colon and non-ASCII
// bytes among them) and refuses a wrong, an empty and a moved-from one. The
// session zeroes both once AUTH is over, whatever its outcome
TEST(SmtpClient_Tests, SecretTextPasswordForms) {
    Running r;
    r.srv.starttls = serving();
    r.srv.auth = [](const sgcl::string& user, sgcl::string_view pass) { return user == "carol" && pass == "p:\xC3\xA4$s"; };
    r.start();
    const std::string typed = "p:\xC3\xA4$s";
    smtp::options o;
    o.tls = trusted();
    o.username = "carol";
    o.password = crypto::secret_text(typed);
    ASSERT_TRUE(smtp::send(r.url(), simple_message(), o));
    o.auth = "login";
    ASSERT_TRUE(smtp::send(r.url(), simple_message(), o));
    o.auth = "";
    smtp::options copy = o;   // the options copy their secret with themselves
    EXPECT_TRUE(copy.password == o.password);
    ASSERT_TRUE(smtp::send(r.url(), simple_message(), copy));
    // the URL's user:password@ form, percent-encoded
    smtp::options tls_only;
    tls_only.tls = trusted();
    auto by_url = smtp::send(r.url("smtp", "carol:p%3A%C3%A4%24s@"), simple_message(), tls_only);
    ASSERT_TRUE(by_url) << str(by_url.error().message());
    // a wrong one, an empty one, a moved-from one
    o.password = "p:\xC3\xA4$";
    auto wrong = smtp::send(r.url(), simple_message(), o);
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), net::errc::smtp_auth_failed);
    o.password = crypto::secret_text();
    auto empty = smtp::send(r.url(), simple_message(), o);
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code(), net::errc::smtp_auth_failed);
    crypto::secret_text once(typed);
    o.password = std::move(once);
    ASSERT_TRUE(smtp::send(r.url(), simple_message(), o));
    o.password = std::move(once);   // moved-from: an empty secret
    EXPECT_TRUE(o.password.empty());
    EXPECT_EQ(smtp::send(r.url(), simple_message(), o).error().code(), net::errc::smtp_auth_failed);
    EXPECT_EQ(r.taken->size(), 5u);
    r.stop();
    static_assert(std::is_same_v<decltype(smtp::options::password), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(smtp::options::oauth_token), crypto::secret_text>);
}

// RULES 3.17 (the review of DESIGN 770, F1): a session that fails before
// AUTH (the dial, the greeting, EHLO) hands no client out that quit() or
// close() could zero its secrets through, and they were left in its state
// for the sweep; open() zeroes them on every way it ends. The state is
// reached as the library's own code reaches it (detail::new_state and
// detail::open, src/net/smtp/client_state.h), as connect() and send() run it
TEST(SmtpClient_Tests, AFailedOpenLeavesNoSecretInItsState) {
    auto failed_open = [](const sgcl::string& url, bool url_password) {
        auto t = smtp::detail::smtp_target(url);
        EXPECT_TRUE(t);
        smtp::options o;
        o.username = "carol";
        if (!url_password) {
            o.password = "hunter2-secret";
            o.oauth_token = "token-secret";
        }
        auto s = smtp::detail::new_state(*t, o);
        EXPECT_FALSE(s->o.password.empty());
        auto r = smtp::detail::open(s, *t).wait();
        EXPECT_FALSE(r);
        EXPECT_TRUE(s->o.password.empty()) << str(url);
        EXPECT_TRUE(s->o.oauth_token.empty()) << str(url);
    };
    {
        RawPeer p({"554 5.7.1 go away\r\n"});   // the greeting refused
        failed_open(p.url(), false);
    }
    {
        RawPeer p({"220 ok\r\n", "451 4.3.0 later\r\n"});   // EHLO refused
        failed_open(p.url(), false);
    }
    {
        RawPeer p({"220 ok\r\n"});   // the connection's end after the greeting
        failed_open(p.url(), false);
    }
    {
        RawPeer p({"554 5.7.1 go away\r\n"});   // the URL's password
        failed_open(sgcl::string("smtp://carol:pw%3As@127.0.0.1:" + std::to_string(p.port)), true);
    }
    // the dial: nothing listens on the port
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const uint16_t port = l->local_endpoint().port();
    (void)l->close();
    failed_open(sgcl::string("smtp://127.0.0.1:" + std::to_string(port)), false);
}

// RULES 3.17 (the review of DESIGN 770, F2): a SCRAM exchange cut after the
// client-first (the server closes on AUTH's line) zeroes its prepared
// password when authenticate() returns, not in the sweep
TEST(SmtpClient_Tests, AScramExchangeCutShortLeavesNoPassword) {
    scram_end_probe::Watch w;
    RawPeer p({"220 ok\r\n", "250-mx.test\r\n250 AUTH SCRAM-SHA-256\r\n", ""});   // AUTH's line read, then the end
    smtp::options o;
    o.username = "carol";
    o.password = "pencil";
    o.allow_insecure_auth = true;
    auto c = smtp::client::connect(p.url(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(w.cut(), 1);
}
