//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The credentials of the messaging clients and of ldap's binds (RULES 3.17,
// DESIGN 1017 C4): each request that carries one is built in wiping storage
// sized once and zeroed once written; a URL's userinfo is parsed where the
// program's text lies, never copied into plain memory. After the call no
// plain block freed by any thread holds the password, and (where the
// program gave it in a crypto::secret_text, not inside a URL string of its
// own) no managed memory holds it; net::url::parse zeroes its working
// copies of a URL with a userinfo (DESIGN 1033), so nats's URL leaves no
// plain block either. The peer is the test's own on this
// thread, reading into a stack buffer zeroed after; the clients run on the
// runtime's workers. On b47e0c8d2: ldap's bind request lived in an ASN.1
// element and its encoded bytes, unzeroed, through the exchange; amqp's
// start-ok frame grew past its block with the PLAIN response in it; mqtt's
// CONNECT grew through a writer, and over WebSocket the whole URL was copied
// twice; nats copied the URL twice and zeroed a token decoded from the URL
// on one branch only. Here, in tests_crypto, whose operator new keeps the
// freed-block watch (secret_bytes.cpp, freed_watch.h).
#include <sgcl/async/async.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/ldap/client.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/nats/client.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/url.h>
#include <tests/crypto/freed_watch.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;

namespace {
    // A password of n characters, distinctive in every 16-byte window, of
    // letters and digits alone (no escape in a URL, none in JSON)
    std::string password_of(size_t n, size_t seed) {
        std::string p;
        p.reserve(n + 4);   // once: no growth leaves a piece of it in a freed block a later allocation reuses
        for (size_t i = 0; p.size() < n; ++i) {
            p += char('A' + (i * 7 + 3 + seed) % 26);
            p += char('a' + (i * 11 + 5 + seed) % 26);
            p += char('0' + (i * 3 + 1 + seed) % 10);
        }
        p.resize(n);
        return p;
    }

    std::vector<managed_scan::bytes_t> windows_of(const std::string& p) {
        std::vector<managed_scan::bytes_t> w;
        for (size_t at = 0; at + 16 <= p.size(); at += 16) {
            w.emplace_back(p.begin() + std::ptrdiff_t(at), p.begin() + std::ptrdiff_t(at + 16));
        }
        return w;
    }

    span<const byte> span_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    span<byte> room(uint8_t* p, size_t n) {
        return span<byte>(reinterpret_cast<byte*>(p), n);
    }

    bool holds(const uint8_t* in, size_t n, const std::string& text) {
        return std::string_view(reinterpret_cast<const char*>(in), n).find(text) != std::string_view::npos;
    }

    sgcl::string at_port(const char* scheme, const char* userinfo, const net::listener& l, const char* path = "") {
        return sgcl::string(std::string(scheme) + "://" + userinfo + "127.0.0.1:" + std::to_string(l.local_endpoint().port()) + path);
    }

    // The peer's end: accepted, a read deadline as a net (RULES, tests
    // under load), not a measure
    expected<net::connection, io::error> accepted(const net::listener& l) {
        auto c = l.accept();
        if (c) {
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
        }
        return c;
    }

    // ---------------------------------------------------------------- ldap
    // One BER element read whole (its tag, its length in either form, its
    // contents): its size, 0 when it does not come or does not fit
    size_t read_ber(const net::connection& c, uint8_t* in, size_t cap) {
        if (!c.read_full(room(in, 2))) {
            return 0;
        }
        size_t len = in[1];
        size_t head = 2;
        if (len & 0x80) {
            const size_t k = len & 0x7F;
            if (k == 0 || k > 3 || !c.read_full(room(in + 2, k))) {
                return 0;
            }
            len = 0;
            for (size_t i = 0; i < k; ++i) {
                len = len << 8 | in[2 + i];
            }
            head += k;
        }
        if (head + len > cap || !c.read_full(room(in + head, len))) {
            return 0;
        }
        return head + len;
    }

    // The message id of an LDAPMessage of a one-byte id (RFC 4511 4.1.1)
    uint8_t ldap_id(const uint8_t* in) {
        const size_t head = in[1] & 0x80 ? 2 + (in[1] & 0x7F) : 2;
        return in[head] == 0x02 && in[head + 1] == 1 ? in[head + 2] : 0;
    }

    // A bind answered success by the test's peer; true when the request
    // read held the password
    template<class Bind>
    bool ldap_bind_through_peer(const std::string& password, Bind bind) {
        auto l = net::tcp::listen("127.0.0.1:0");
        if (!l) {
            return false;
        }
        net::ldap::client::options o;
        o.security = net::ldap::security::none;
        o.timeout = std::chrono::seconds(30);
        auto connecting = async::spawn(net::ldap::client::async_connect(at_port("ldap", "", *l), o));
        auto served = accepted(*l);
        auto c = connecting.wait();
        if (!served || !c) {
            return false;
        }
        auto binding = async::spawn(bind(*c));
        uint8_t in[1024];
        const size_t n = read_ber(*served, in, sizeof in);
        const bool heard = n && holds(in, n, password);
        const uint8_t id = n ? ldap_id(in) : 0;
        crypto::detail::secure_zero(in, sizeof in);
        const uint8_t done[] = {0x30, 0x0C, 0x02, 0x01, id, 0x61, 0x07, 0x0A, 0x01, 0x00, 0x04, 0x00, 0x04, 0x00};   // bindResponse, success
        (void)served->write(span<const byte>(reinterpret_cast<const byte*>(done), sizeof done));
        auto bound = binding.wait();
        (void)c->close();
        (void)served->close();
        (void)l->close();
        return heard && bound.has_value();
    }

    // ---------------------------------------------------------------- amqp
    // One frame read whole (RFC-less: AMQP 0-9-1 2.3.5, type, channel,
    // size, payload, frame-end): its class and method, 0 when none
    uint32_t read_frame(const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
        n = 0;
        if (!c.read_full(room(in, 7))) {
            return 0;
        }
        const size_t size = size_t(in[3]) << 24 | size_t(in[4]) << 16 | size_t(in[5]) << 8 | in[6];
        if (7 + size + 1 > cap || !c.read_full(room(in + 7, size + 1))) {
            return 0;
        }
        n = 7 + size + 1;
        return in[0] == 1 && size >= 4 ? uint32_t(in[7]) << 24 | uint32_t(in[8]) << 16 | uint32_t(in[9]) << 8 | in[10] : 0;
    }

    std::string method_frame(std::string_view payload) {
        std::string f("\x01\x00\x00", 3);
        const uint32_t size = uint32_t(payload.size());
        f += char(size >> 24);
        f += char(size >> 16);
        f += char(size >> 8);
        f += char(size);
        f += payload;
        f += '\xCE';
        return f;
    }

    // ---------------------------------------------------------------- mqtt
    // One control packet read whole (MQTT 2.1, 2.1.4's variable byte
    // integer): its size
    size_t read_packet(const net::connection& c, uint8_t* in, size_t cap) {
        if (!c.read_full(room(in, 2))) {
            return 0;
        }
        size_t len = in[1] & 0x7F;
        size_t head = 2;
        for (unsigned shift = 7; in[head - 1] & 0x80; shift += 7) {
            if (head == 5 || !c.read_full(room(in + head, 1))) {
                return 0;
            }
            len |= size_t(in[head] & 0x7F) << shift;
            ++head;
        }
        if (head + len > cap || !c.read_full(room(in + head, len))) {
            return 0;
        }
        return head + len;
    }

    // ---------------------------------------------------------------- nats
    // The bytes up to and with "PING\r\n" (the client's CONNECT then PING)
    size_t read_to_ping(const net::connection& c, uint8_t* in, size_t cap) {
        size_t n = 0;
        while (n < cap) {
            auto r = c.read(room(in + n, cap - n));
            if (!r || *r == 0) {
                return 0;
            }
            n += *r;
            if (holds(in, n, "PING\r\n")) {
                return n;
            }
        }
        return 0;
    }

    struct NatsRun {
        bool connected = false;
        bool sent = false;   // the secret in what the client sent
    };

    // The URL made before a watch begins (the test's own copies of the
    // userinfo are no library's)
    NatsRun nats_through_peer(const net::listener& l, const sgcl::string& url, net::nats::client::options o, const std::string& secret) {
        NatsRun run;
        o.timeout = std::chrono::seconds(30);
        auto connecting = async::spawn(net::nats::client::async_connect(url, std::move(o)));
        auto served = accepted(l);
        if (served) {
            (void)served->write(span_of("INFO {\"server_id\":\"t\",\"version\":\"2.10.0\",\"proto\":1,\"max_payload\":1048576,\"auth_required\":true}\r\n"));
            uint8_t in[2048];
            const size_t n = read_to_ping(*served, in, sizeof in);
            run.sent = n && holds(in, n, secret);
            crypto::detail::secure_zero(in, sizeof in);
            (void)served->write(span_of("PONG\r\n"));
        }
        auto c = connecting.wait();
        run.connected = c.has_value();
        if (c) {
            (void)c->close();
        }
        if (served) {
            (void)served->close();
        }
        return run;
    }
}

// ldap's simple bind and SASL PLAIN bind (RFC 4511 4.2, RFC 4616): both
// scans after the bind returns and the client closes
TEST(MessagingSecretsFreed_Tests, LdapBindsLeaveNoPasswordBehind) {
    const std::string password = password_of(96, 1);
    std::vector<managed_scan::bytes_t> patterns = windows_of(password);
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the binds";
    bool simple = false;
    bool plain = false;
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        crypto_test::begin_freed_watch_all_threads(password.data() + 16, 32);
        simple = ldap_bind_through_peer(password, [&](const net::ldap::client& c) {
            return c.async_bind(sgcl::string("cn=admin,dc=example,dc=com"), crypto::secret_text(std::string_view(password)));
        });
        plain = ldap_bind_through_peer(password, [&](const net::ldap::client& c) {
            return c.async_bind_plain(sgcl::string("alice"), crypto::secret_text(std::string_view(password)));
        });
        freed = crypto_test::end_freed_watch_all_threads();
    });
    EXPECT_TRUE(simple) << "the simple bind did not reach the peer with its password, or failed";
    EXPECT_TRUE(plain) << "the PLAIN bind did not reach the peer with its password, or failed";
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
    EXPECT_EQ(managed, 0u) << "the password in managed memory after the binds";
}

// amqp's connection.start-ok with the PLAIN response, the password from the
// options (D1): both scans after connect and close
TEST(MessagingSecretsFreed_Tests, AmqpLoginLeavesNoPasswordBehind) {
    const std::string password = password_of(96, 2);
    std::vector<managed_scan::bytes_t> patterns = windows_of(password);
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the login";
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    bool heard = false;
    bool connected = false;
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        crypto_test::begin_freed_watch_all_threads(password.data() + 16, 32);
        {
            net::amqp::client::options o;
            o.user = sgcl::string("alice");
            o.password = crypto::secret_text(std::string_view(password));
            o.timeout = std::chrono::seconds(30);
            auto connecting = async::spawn(net::amqp::client::async_connect(at_port("amqp", "", *l, "/"), o));
            auto served = accepted(*l);
            ASSERT_TRUE(served);
            uint8_t in[4096];
            ASSERT_TRUE(served->read_full(room(in, 8)));   // "AMQP" 0 0 9 1
            // connection.start: version 0-9, no server properties, PLAIN, en_US
            ASSERT_TRUE(served->write(span_of(method_frame(std::string_view("\x00\x0A\x00\x0A\x00\x09\x00\x00\x00\x00\x00\x00\x00\x05PLAIN\x00\x00\x00\x05" "en_US", 28)))));
            size_t n = 0;
            ASSERT_EQ(read_frame(*served, in, sizeof in, n), 0x000A000Bu);   // start-ok
            heard = holds(in, n, password);
            crypto::detail::secure_zero(in, sizeof in);
            // connection.tune: no channel limit, frames of 128 KiB, no heartbeat
            ASSERT_TRUE(served->write(span_of(method_frame(std::string_view("\x00\x0A\x00\x1E\x00\x00\x00\x02\x00\x00\x00\x00", 12)))));
            uint32_t m = 0;
            while ((m = read_frame(*served, in, sizeof in, n)) != 0x000A0028u && m != 0) {   // tune-ok, then open
            }
            ASSERT_EQ(m, 0x000A0028u);
            ASSERT_TRUE(served->write(span_of(method_frame(std::string_view("\x00\x0A\x00\x29\x00", 5)))));   // open-ok
            auto c = connecting.wait();
            connected = c.has_value();
            if (c) {
                auto closing = async::spawn(c->async_close());
                while ((m = read_frame(*served, in, sizeof in, n)) != 0x000A0032u && m != 0) {   // connection.close
                }
                (void)served->write(span_of(method_frame(std::string_view("\x00\x0A\x00\x33", 4))));   // close-ok
                (void)closing.wait();
            }
            (void)served->close();
        }
        freed = crypto_test::end_freed_watch_all_threads();
    });
    (void)l->close();
    EXPECT_TRUE(heard) << "the peer read another start-ok";
    EXPECT_TRUE(connected);
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
    EXPECT_EQ(managed, 0u) << "the password in managed memory after the login";
}

// mqtt's CONNECT over TCP, the password from the options: both scans
TEST(MessagingSecretsFreed_Tests, MqttConnectLeavesNoPasswordBehind) {
    const std::string password = password_of(96, 3);
    std::vector<managed_scan::bytes_t> patterns = windows_of(password);
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the CONNECT";
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    bool heard = false;
    bool connected = false;
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        crypto_test::begin_freed_watch_all_threads(password.data() + 16, 32);
        {
            net::mqtt::client::options o;
            o.user = sgcl::string("alice");
            o.password = crypto::secret_text(std::string_view(password));
            o.timeout = std::chrono::seconds(30);
            auto connecting = async::spawn(net::mqtt::client::async_connect(at_port("mqtt", "", *l), o));
            auto served = accepted(*l);
            ASSERT_TRUE(served);
            uint8_t in[1024];
            const size_t n = read_packet(*served, in, sizeof in);
            heard = n && in[0] == 0x10 && holds(in, n, password);
            crypto::detail::secure_zero(in, sizeof in);
            ASSERT_TRUE(served->write(span_of(std::string_view("\x20\x03\x00\x00\x00", 5))));   // CONNACK v5, success, no properties
            auto c = connecting.wait();
            connected = c.has_value();
            if (c) {
                (void)c->close();
            }
            (void)served->close();
        }
        freed = crypto_test::end_freed_watch_all_threads();
    });
    (void)l->close();
    EXPECT_TRUE(heard) << "the peer read another CONNECT";
    EXPECT_TRUE(connected);
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
    EXPECT_EQ(managed, 0u) << "the password in managed memory after the CONNECT";
}

// mqtt over WebSocket, the password in the program's URL: the handshake's
// target goes without the userinfo, nothing of the URL copied into a plain
// block (the URL is the program's managed string: no managed scan). The
// peer answers 404: the connect fails after the request was read
TEST(MessagingSecretsFreed_Tests, MqttWebSocketUrlLeavesNoPasswordBehind) {
    const std::string password = password_of(96, 4);
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const sgcl::string url = at_port("ws", ("alice:" + password + "@").c_str(), *l, "/mqtt");
    bool read_request = false;
    bool sent = true;
    bool refused = false;
    crypto_test::begin_freed_watch_all_threads(password.data() + 16, 32);
    {
        net::mqtt::client::options o;
        o.timeout = std::chrono::seconds(30);
        auto connecting = async::spawn(net::mqtt::client::async_connect(url, o));
        auto served = accepted(*l);
        ASSERT_TRUE(served);
        uint8_t in[4096];
        size_t n = 0;
        while (n < sizeof in && !holds(in, n, "\r\n\r\n")) {
            auto r = served->read(room(in + n, sizeof in - n));
            if (!r || *r == 0) {
                break;
            }
            n += *r;
        }
        read_request = holds(in, n, "GET /mqtt ");
        sent = holds(in, n, password);
        crypto::detail::secure_zero(in, sizeof in);
        (void)served->write(span_of("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"));
        refused = !connecting.wait();
        (void)served->close();
    }
    const size_t freed = crypto_test::end_freed_watch_all_threads();
    (void)l->close();
    EXPECT_TRUE(read_request) << "the peer read no handshake of /mqtt";
    EXPECT_FALSE(sent) << "the password went into the handshake";
    EXPECT_TRUE(refused);
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
}

// nats with a password in the URL: the CONNECT line carries it, no plain
// block freed with it, the URL parser's working copies among them (on
// 2a30b3ac8 the parser alone left 3; the URL is the program's: no managed
// scan)
TEST(MessagingSecretsFreed_Tests, NatsPasswordInTheUrlLeavesNoCopyBehind) {
    const std::string password = password_of(96, 5);
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const sgcl::string url = at_port("nats", ("alice:" + password + "@").c_str(), *l);
    crypto_test::begin_freed_watch_all_threads(password.data() + 16, 32);
    const NatsRun run = nats_through_peer(*l, url, net::nats::client::options(), password);
    const size_t freed = crypto_test::end_freed_watch_all_threads();
    (void)l->close();
    EXPECT_TRUE(run.connected);
    EXPECT_TRUE(run.sent) << "the peer read another CONNECT";
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
}

// nats with a token in the URL (a user alone): taken as the token when the
// options give no user, passed over when they give one; its decoding
// zeroed on both branches, the URL parser's copies too
TEST(MessagingSecretsFreed_Tests, NatsTokenInTheUrlLeavesNoCopyBehind) {
    const std::string token = password_of(96, 6);
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const sgcl::string url = at_port("nats", (token + "@").c_str(), *l);
    net::nats::client::options with_user;
    with_user.user = sgcl::string("alice");
    with_user.password = crypto::secret_text("pw");
    crypto_test::begin_freed_watch_all_threads(token.data() + 16, 32);
    const NatsRun passed_over = nats_through_peer(*l, url, std::move(with_user), token);
    const size_t freed_passed_over = crypto_test::end_freed_watch_all_threads();
    crypto_test::begin_freed_watch_all_threads(token.data() + 16, 32);
    const NatsRun taken = nats_through_peer(*l, url, net::nats::client::options(), token);
    const size_t freed_taken = crypto_test::end_freed_watch_all_threads();
    (void)l->close();
    EXPECT_TRUE(passed_over.connected);
    EXPECT_FALSE(passed_over.sent) << "the URL's token sent beside the options' user";
    EXPECT_TRUE(taken.connected);
    EXPECT_TRUE(taken.sent) << "the token not sent";
    EXPECT_EQ(freed_passed_over, 0u) << "a plain block freed with the token in it";
    EXPECT_EQ(freed_taken, 0u) << "a plain block freed with the token in it";
}


// net::url::parse of a URL with a userinfo (DESIGN 1033): its working copies
// (the general parser's buffer and record for every scheme that is not
// special, the one-pass path's room for http and ws, the serialization's
// room, the copy of a text with a tab, a base's record in resolve, a
// setter's escaping) zeroed before they go: no plain block freed by any
// thread holds the password. The URL itself keeps its text (the page says
// so): no managed scan but of the error path, whose message is made
// without a copy of the whole text. On 2a30b3ac8: 3 blocks for each scheme
// that is not special, more for the long and the odd forms
TEST(MessagingSecretsFreed_Tests, UrlParseLeavesNoPasswordBehind) {
    struct Case {
        std::string text;
        const char* what;
    };
    const std::string pw = password_of(96, 7);
    // a '\' at 60, past the watched window [16, 48): the general parser
    // gathers the userinfo in two runs (a '\' stops a run), and a growth
    // between them would free a block holding the window
    std::string backslashed = pw;
    backslashed[60] = '\\';
    const std::string long_pw = password_of(400, 8);   // a URL past the one-pass path's 1 KB room and the serialization's 256 B
    const std::vector<Case> cases = {
        {"amqp://alice:" + pw + "@127.0.0.1:5672/vhost", "amqp"},
        {"nats://alice:" + pw + "@127.0.0.1:4222", "nats"},
        {"mqtt://alice:" + pw + "@127.0.0.1:1883", "mqtt"},
        {"ldap://cn=admin:" + pw + "@127.0.0.1:389/dc=x", "ldap"},
        {"nats://" + pw + "@127.0.0.1:4222", "nats, a token alone"},
        {"amqp://al@ice:" + pw + "@127.0.0.1/", "two '@'"},
        {"amqp://alice:" + backslashed + "@127.0.0.1/", "a '\\' in the password"},
        {"ws://alice:" + pw + "@127.0.0.1:80/mqtt", "ws"},
        {"http://alice:" + pw + "@127.0.0.1:80/", "http"},
        {"https://alice:" + long_pw + "@127.0.0.1/", "https, long"},
        {"nats://alice:" + long_pw + "@127.0.0.1:4222", "nats, long"},
        {"nats://alice:" + pw + "@127.0.0.1:4222/\tx", "a tab: the text copied"},
        {"http://alice:" + pw + "@127.0.0.1/\xc3\xa9", "a byte past ASCII: the text copied"},
    };
    for (const Case& c : cases) {
        const std::string& secret = c.text.find(long_pw) != std::string::npos ? long_pw : pw;
        crypto_test::begin_freed_watch_all_threads(secret.data() + 16, 32);
        {
            auto u = net::url::parse(c.text);
            EXPECT_TRUE(u) << c.what;
        }
        EXPECT_EQ(crypto_test::end_freed_watch_all_threads(), 0u) << c.what;
    }
    // a base's record (resolve) and a setter's escaping
    const std::string base_text = "amqp://alice:" + pw + "@127.0.0.1/a/";
    const std::string dotted = base_text + "x/../y";   // the test's own text, made before the watch
    auto base = net::url::parse(base_text);
    ASSERT_TRUE(base);
    crypto_test::begin_freed_watch_all_threads(pw.data() + 16, 32);
    {
        auto r = base->resolve("b?q=1");
        EXPECT_TRUE(r);
        auto relative = net::url::parse(dotted);
        EXPECT_TRUE(relative);
    }
    EXPECT_EQ(crypto_test::end_freed_watch_all_threads(), 0u) << "resolve against a base with a password";
    auto plain = net::url::parse(std::string_view("amqp://alice@127.0.0.1/"));
    ASSERT_TRUE(plain);
    crypto_test::begin_freed_watch_all_threads(pw.data() + 16, 32);
    {
        auto w = plain->with_password(pw);
        ASSERT_TRUE(w);
        auto again = w->with_password("other");   // the record's old password replaced
        EXPECT_TRUE(again);
        auto user = w->with_username("bob");
        EXPECT_TRUE(user);
    }
    EXPECT_EQ(crypto_test::end_freed_watch_all_threads(), 0u) << "with_password, with_username";
    // a text that does not parse: its message made without the userinfo,
    // and without a managed copy of the whole text. A password of its own:
    // the URLs above keep theirs in managed text, which the free slots of
    // the heap still hold after they die
    const std::string bad_pw = password_of(96, 9);
    std::vector<managed_scan::bytes_t> patterns = windows_of(bad_pw);
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the parse";
    const std::string bad = "amqp://alice:" + bad_pw + "@[::1";
    const std::string window = bad_pw.substr(16, 32);
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        crypto_test::begin_freed_watch_all_threads(bad_pw.data() + 16, 32);
        {
            auto u = net::url::parse(bad);
            ASSERT_FALSE(u);
            EXPECT_EQ(u.error().message().as_string_view().find(window), std::string_view::npos);
        }
        freed = crypto_test::end_freed_watch_all_threads();
    });
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password of a text that does not parse";
    EXPECT_EQ(managed, 0u) << "the password in managed memory after a failed parse";
}
