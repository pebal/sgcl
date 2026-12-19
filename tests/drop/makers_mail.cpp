//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's makers of the mail and messaging protocols (tests/drop/
// row.h): each server serving with a client in the middle of a command (a
// plain socket of the harness's, peer()); each client connected, idle, to
// a server of the fixture's (the library's own, or the tests' broker where
// the library has none: tests/net/amqp/server.h, nats/server.h,
// ldap/server.h).
#include <tests/drop/makers.h>
#include <tests/net/amqp/server.h>
#include <tests/net/ldap/server.h>
#include <tests/net/nats/server.h>

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/encoding/email.h>
#include <sgcl/net/amqp.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/ldap.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net/nats.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/socket.h>

#include <string>

using namespace sgcl;

namespace {
    using back_ptr = tracked_ptr<void>;
    using drop_makers::peer;

    std::string loopback(const net::listener& l) {
        return "127.0.0.1:" + std::to_string(l.local_endpoint().port());
    }

    net::imap::memory_backend mailbox() {
        net::imap::memory_backend mail;
        mail.add_user("alice", "secret");
        mail.append("alice", "INBOX", "From: bob@example.com\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
        return mail;
    }

    // A library server of the fixture's: served until the teardown closes it
    template<class S>
    void serve_in_fixture(drop::fixture& f, S srv) {
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.port = l.local_endpoint().port();
        f.address = loopback(l);
        f.hold(srv);
        f.hold(l);
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
    }
}

namespace drop_makers {
    // ---- smtp ----
    void net_smtp_server(drop::ctx& c) {
        net::smtp::server srv;
        srv.hostname = "mx.example";
        // the peer's EHLO is followed by a wait for its next command under
        // timeout, 5 min: an hour keeps the connection past the longest
        // net, 300 s under the thread sanitizer (DESIGN 1516)
        srv.timeout = std::chrono::hours(1);
        srv.handle([back = c.back()](net::smtp::message) { (void)back; });
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), "EHLO cl");
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    // A message the program took out of the server's handler, the server
    // serving; the client that sent it closed
    void net_smtp_message(drop::ctx& c) {
        net::smtp::server srv;
        srv.hostname = "mx.example";
        async::channel<net::smtp::message> got(1);
        srv.handle([got, back = c.back()](net::smtp::message m) {
            (void)back;
            (void)got.try_send(m);
        });
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        auto sent = net::smtp::send(string("smtp://" + loopback(l)),
                                    encoding::email("a@example.com", {"bob@example.org"}, "Hi", "Hello."));
        ASSERT_TRUE(sent) << sent.error().message();
        auto m = got.receive().wait();
        ASSERT_TRUE(m);
        c.keep(*m);
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    void net_smtp_client_setup(drop::fixture& f) {
        net::smtp::server srv;
        srv.hostname = "mx.example";
        srv.handle([](net::smtp::message) {});
        serve_in_fixture(f, srv);
    }

    void net_smtp_client(drop::ctx& c) {
        auto cl = net::smtp::client::connect(string("smtp://" + c.fix().address));
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    // ---- pop3 ----
    void net_pop3_server(drop::ctx& c) {
        net::pop3::server srv;
        srv.backend = mailbox();
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), "USER al");
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    void net_pop3_client_setup(drop::fixture& f) {
        net::pop3::server srv;
        srv.backend = mailbox();
        serve_in_fixture(f, srv);
    }

    void net_pop3_client(drop::ctx& c) {
        net::pop3::client::options o;
        o.user = "alice";
        o.password = "secret";
        o.security = net::pop3::security::none;
        // the deadline of the connect and the login stays armed until its
        // time (net_http_client's note): 2 s, the login's exchange in it
        o.timeout = std::chrono::seconds(2);
        auto cl = net::pop3::client::connect(string(c.fix().address), o);
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    // ---- imap ----
    void net_imap_server(drop::ctx& c) {
        net::imap::server srv;
        srv.backend = mailbox();
        // the LOGIN begun waits under login_timeout, 60 s, inside the net of
        // a sanitizer's build: an hour keeps the connection past the longest
        // net, 300 s under the thread sanitizer (DESIGN 1516)
        srv.login_timeout = std::chrono::hours(1);
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), "a1 LOGIN al");
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    void net_imap_client_setup(drop::fixture& f) {
        net::imap::server srv;
        srv.backend = mailbox();
        serve_in_fixture(f, srv);
    }

    void net_imap_client(drop::ctx& c) {
        net::imap::client::options o;
        o.user = "alice";
        o.password = "secret";
        o.security = net::imap::security::none;
        // the deadline of the connect and the login stays armed until its
        // time (net_http_client's note): 2 s, the login's exchange in it
        o.timeout = std::chrono::seconds(2);
        auto cl = net::imap::client::connect(string(c.fix().address), o);
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    // ---- mqtt ----
    void net_mqtt_broker(drop::ctx& c) {
        net::mqtt::broker b;
        b.allow_anonymous = true;   // open: a test of a broker dropped unclosed, not of who connects (DESIGN 1465)
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(b.async_serve(l));
        // a whole CONNECT of MQTT 3.1.1 (client "drop", a clean session,
        // keep alive 0): the session is open and its reads wait under no
        // deadline. A CONNECT cut short waits under the broker's
        // connect_timeout, 10 s, ending within the net, which no public
        // field sets (DESIGN 1516)
        static constexpr char connect[] = "\x10\x10"                         // CONNECT, 16 bytes follow
                                          "\x00\x04MQTT\x04\x02\x00\x00"  // the protocol, level 4, clean session, keep alive 0
                                          "\x00\x04" "drop";               // the client identifier
        peer(c, l.local_endpoint().port(), std::string_view(connect, sizeof(connect) - 1));
        c.keep(b);
        c.keep(l);
        c.keep(std::move(serving));
    }

    void net_mqtt_client_setup(drop::fixture& f) {
        net::mqtt::broker b;
        b.allow_anonymous = true;   // open: the clients' drop cases connect without a name (DESIGN 1465)
        serve_in_fixture(f, b);
    }

    // A client subscribed, its deliveries to come
    void net_mqtt_client(drop::ctx& c) {
        // the connect's deadline as the nats row's: an hour past the net
        // (DESIGN 1516); keep_alive's ping, 60 s, inside the longest net
        // (300 s under the thread sanitizer), an hour too
        net::mqtt::client::options o;
        o.timeout = std::chrono::hours(1);
        o.keep_alive = std::chrono::hours(1);
        auto cl = net::mqtt::client::connect(string("mqtt://" + c.fix().address), o);
        ASSERT_TRUE(cl) << cl.error().message();
        (void)cl->subscribe("drop/+", net::mqtt::qos::at_least_once);
        c.keep(*cl);
    }

    // ---- nats (the tests' server: the library has none) ----
    void net_nats_client_setup(drop::fixture& f) {
        auto& s = f.own<nats_test::Server>();
        f.address = std::string(s.url().as_string_view());
    }

    void net_nats_client(drop::ctx& c) {
        // the connect's deadline stays, with its timer, until its time
        // (net_http_client's note): the default 30 s ended it within the
        // net, so that a count taken late lacked what one taken early had
        // and the mark held only an early count (DESIGN 1516); an hour keeps
        // it past the net, the same at every count
        net::nats::client::options o;
        o.timeout = std::chrono::hours(1);
        o.ping_interval = std::chrono::hours(1);   // 2 min, inside the longest net (300 s under the thread sanitizer)
        auto cl = net::nats::client::connect(string(c.fix().address), o);
        ASSERT_TRUE(cl) << cl.error().message();
        auto sub = cl->subscribe("drop.*");
        ASSERT_TRUE(sub);
        c.keep(*sub);
        c.keep(*cl);
    }

    // ---- ldap (the tests' server) ----
    void net_ldap_client_setup(drop::fixture& f) {
        auto& s = f.own<ldap_test::Server>();
        // the test server keeps each accepted connection, closed at the
        // client's end, until its own end (tests/net/ldap/server.h, conns)
        f.partner_keeps.push_back("sgcl::v1::net::detail::SocketConn");
        f.address = std::string(s.url().as_string_view());
    }

    void net_ldap_client(drop::ctx& c) {
        net::ldap::client::options o;
        o.security = net::ldap::security::none;
        // the connection's deadline: a won dial leaves its timer armed until
        // it (net_http_client's note), 30 s by default, the harness's net
        o.timeout = std::chrono::seconds(1);
        auto cl = net::ldap::client::connect(string(c.fix().address), o);
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    // ---- amqp (the tests' broker) ----
    void net_amqp_setup(drop::fixture& f) {
        auto& b = f.own<amqp_test::Broker>();
        f.address = std::string(b.url().as_string_view());
    }

    // the connect's deadline stays, with its timer, until its time (the
    // nats row's note): the default 30 s ended it within the net, so that
    // a count taken late lacked what one taken early had (DESIGN 1516); an
    // hour keeps it past the net, the same at every count. The heartbeat
    // likewise: the tests' broker offers none, so the client's 60 s is
    // taken and a broker silent for twice it (120 s, inside the longest
    // net, 300 s under the thread sanitizer) ends the connection; an hour
    // keeps it past that net
    net::amqp::client::options amqp_options() {
        net::amqp::client::options o;
        o.timeout = std::chrono::hours(1);
        o.heartbeat = std::chrono::hours(1);
        return o;
    }

    void net_amqp_client(drop::ctx& c) {
        auto cl = net::amqp::client::connect(string(c.fix().address), amqp_options());
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    void net_amqp_channel(drop::ctx& c) {
        auto cl = net::amqp::client::connect(string(c.fix().address), amqp_options());
        ASSERT_TRUE(cl) << cl.error().message();
        auto ch = cl->open_channel();
        ASSERT_TRUE(ch) << ch.error().message();
        c.keep(*cl);
        c.keep(*ch);
    }

    void net_amqp_consumer(drop::ctx& c) {
        auto cl = net::amqp::client::connect(string(c.fix().address), amqp_options());
        ASSERT_TRUE(cl) << cl.error().message();
        auto ch = cl->open_channel();
        ASSERT_TRUE(ch) << ch.error().message();
        ASSERT_TRUE(ch->declare_queue("drop"));
        auto in = ch->consume("drop");
        ASSERT_TRUE(in) << in.error().message();
        c.keep(*cl);
        c.keep(*ch);
        c.keep(*in);
    }
}
