//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Who an mqtt::broker takes (DESIGN 1465): with no authenticate, no client
// unless the field allow_anonymous says so. A refusal is CONNACK 0x87, Not
// authorized (MQTT 5 §3.2.2.2; 3.1.1's return code 5, §3.2.2.3), after the
// CONNECT's own checks, and the connection closed: no session, will,
// subscription or publication made, over TCP and over WebSocket alike.
// Written so that it builds on the code before the change too, where it
// fails (the old-code check): the field is set and read through requires
// expressions.
#include <tests/types.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/http.h>
#include <sgcl/net/mqtt.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;
namespace mqtt = sgcl::net::mqtt;

namespace {
    template<class B>
    void set_anonymous(B& b, bool v) {
        if constexpr (requires { b.allow_anonymous = v; }) {
            b.allow_anonymous = v;
        }
    }

    template<class B>
    bool anonymous_of(const B& b) {
        if constexpr (requires { bool(b.allow_anonymous); }) {
            return b.allow_anonymous;
        } else {
            return true;   // before the change a broker without authenticate took anyone
        }
    }

    // A broker on 127.0.0.1 over TCP and over WebSocket (/mqtt), its fields
    // set by the test before start(); authorize counts what it is asked
    // (a will, a subscription, a publication), letting everything in
    struct Broker {
        std::atomic<int> authorized{0};
        mqtt::broker b;
        net::listener l;
        net::http::server srv;
        net::listener ws;
        async::task<expected<void, io::error>> serving;
        async::task<expected<void, io::error>> serving_ws;
        bool started = false;

        Broker() {
            b.authorize = [this](const sgcl::string&, const sgcl::string&, const sgcl::string&, bool) {
                authorized.fetch_add(1);
                return true;
            };
        }

        void start() {
            l = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(b.async_serve(l));
            mqtt::broker copy = b;
            srv.route("/mqtt", [copy](net::http::request r, net::http::response_writer w) -> async::task<> {
                (void)co_await copy.async_accept(r, w);
            });
            ws = net::tcp::listen("127.0.0.1:0").value();
            serving_ws = async::spawn(srv.async_serve(ws));
            started = true;
        }

        ~Broker() {
            if (started) {
                b.close();
                srv.close();
                (void)serving.wait();
                (void)serving_ws.wait();
            }
        }

        sgcl::string url() const {
            return sgcl::string("mqtt://127.0.0.1:" + std::to_string(l.local_endpoint().port()));
        }

        sgcl::string ws_url() const {
            return sgcl::string("ws://127.0.0.1:" + std::to_string(ws.local_endpoint().port()) + "/mqtt");
        }
    };

    std::string utf8(const std::string& s) {
        return std::string(1, char(s.size() >> 8)) + char(s.size() & 0xFF) + s;
    }

    std::string packet(uint8_t first, const std::string& body) {
        return std::string(1, char(first)) + char(body.size()) + body;   // every packet here under 128 bytes
    }

    // A CONNECT of the level (4: 3.1.1, 5) with a retained will on "w",
    // then a SUBSCRIBE of "#" and a retained PUBLISH on "p", in one write:
    // what a refused client sends before it reads the refusal
    std::string connect_and_more(uint8_t level) {
        const std::string props = level >= 5 ? std::string(1, '\0') : std::string();
        // flags: will retain (0x20), will QoS 0, will (0x04), clean start (0x02)
        std::string connect = utf8("MQTT") + char(level) + char(0x26) + std::string("\x00\x3c", 2) + props + utf8("anon") + props + utf8("w") + utf8("will");
        std::string subscribe = std::string("\x00\x01", 2) + props + utf8("#") + char(0);
        std::string publish = utf8("p") + props + "retained";
        return packet(0x10, connect) + packet(0x82, subscribe) + packet(0x31, publish);
    }

    // The bytes written in one write, then what the broker answered before it
    // closed, or the first `enough` bytes (a read of 30 s a net, RULES)
    std::string exchange(const Broker& b, const std::string& bytes, size_t enough) {
        auto c = net::tcp::connect(b.l.local_endpoint()).value();
        (void)c.write(sgcl::string(bytes));
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        sgcl::vector<byte> buf(256);
        while (got.size() < enough) {
            auto r = c.read(span<byte>(buf.data(), buf.size()));
            if (!r || *r == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
        (void)c.close();
        return got;
    }

    // Whether a refused client's CONNECT left nothing: no connection held, no
    // hook asked, and a client of an open serve of the same broker, its
    // retained messages and sessions shared, finds no retained message
    void expect_nothing_left(Broker& b) {
        for (const auto until = std::chrono::steady_clock::now() + 30s; b.b.connections() != 0 && std::chrono::steady_clock::now() < until;) {
            std::this_thread::sleep_for(2ms);
        }
        EXPECT_EQ(b.b.connections(), 0u);
        EXPECT_EQ(b.authorized.load(), 0);
        mqtt::broker open = b.b;   // the same broker; its fields read by the serve below
        set_anonymous(open, true);
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(open.async_serve(l));
        auto c = mqtt::client::connect(sgcl::string("mqtt://127.0.0.1:" + std::to_string(l.local_endpoint().port())));
        ASSERT_TRUE(c) << c.error().message().as_string_view();
        EXPECT_TRUE(c->subscribe(sgcl::string("#")));
        // a window in which nothing may come: no will, no retained publication
        const auto until = std::chrono::steady_clock::now() + 200ms;
        bool any = false;
        while (!any && std::chrono::steady_clock::now() < until) {
            any = bool(c->try_receive());
            std::this_thread::sleep_for(2ms);
        }
        EXPECT_FALSE(any);
        (void)c->close();
        (void)l.close();
        (void)serving.wait();
    }
}

// The default: no authenticate, the field false. A CONNECT of 3.1.1 refused
// 20 02 00 05, one of 5 with reason 0x87, the connection closed after it:
// the SUBSCRIBE and the PUBLISH sent with it never read, the will never kept
TEST(MqttAnonymous, TheDefaultTakesNoOne) {
    {
        Broker b;
        EXPECT_FALSE(anonymous_of(b.b));
        b.start();
        EXPECT_EQ(exchange(b, connect_and_more(4), 5), std::string("\x20\x02\x00\x05", 4));
        expect_nothing_left(b);
    }
    Broker b;
    b.start();
    const std::string got = exchange(b, connect_and_more(5), 64);
    ASSERT_GE(got.size(), 4u);
    EXPECT_EQ(uint8_t(got[0]), 0x20);                  // CONNACK
    EXPECT_EQ(size_t(uint8_t(got[1])) + 2, got.size());  // and nothing after it
    EXPECT_EQ(uint8_t(got[2]), 0);                      // no session present
    EXPECT_EQ(uint8_t(got[3]), 0x87);                   // Not authorized
    expect_nothing_left(b);
}

// The same over WebSocket: the client's connect fails, refused 0x87, under
// both versions
TEST(MqttAnonymous, TheDefaultTakesNoOneOverWebSocket) {
    Broker b;
    b.start();
    for (mqtt::version v : {mqtt::version::v5, mqtt::version::v3_1_1}) {
        mqtt::client::options o;
        o.version = v;
        auto c = mqtt::client::connect(b.ws_url(), o);
        ASSERT_FALSE(c) << int(v);
        EXPECT_EQ(c.error().code(), mqtt::errc::refused) << c.error().message().as_string_view();
        EXPECT_EQ(mqtt::reason_of(c.error()), optional<uint8_t>(0x87)) << int(v);
    }
    EXPECT_EQ(b.authorized.load(), 0);
}

// The field true: every client taken, as before the change, over both
// transports; a copy of the broker copies its fields
TEST(MqttAnonymous, TheFieldTakesAnyone) {
    Broker b;
    set_anonymous(b.b, true);
    EXPECT_TRUE(anonymous_of(b.b));
    mqtt::broker copy = b.b;
    EXPECT_TRUE(anonymous_of(copy));
    b.start();
    const std::string got = exchange(b, connect_and_more(4), 4);
    ASSERT_GE(got.size(), 4u);
    EXPECT_EQ(got.substr(0, 4), std::string("\x20\x02\x00\x00", 4));   // accepted (the SUBACK may follow in the same read)
    auto c = mqtt::client::connect(b.ws_url());
    ASSERT_TRUE(c) << c.error().message().as_string_view();
    (void)c->close();
}

// authenticate set: it alone decides, the field at either value: a client it
// refuses gets 0x86 (bad user name or password; 3.1.1's 4), one it lets in
// is taken
TEST(MqttAnonymous, AnAuthenticateDecidesWhateverTheField) {
    for (bool field : {false, true}) {
        Broker b;
        set_anonymous(b.b, field);
        b.b.authenticate = [](const sgcl::string&, const sgcl::string& user, string_view pw) { return user == "alice" && pw == "secret"; };
        b.start();
        EXPECT_EQ(exchange(b, connect_and_more(4), 5), std::string("\x20\x02\x00\x04", 4)) << field;
        mqtt::client::options o;
        o.user = "alice";
        o.password = crypto::secret_text("wrong");
        auto refused = mqtt::client::connect(b.ws_url(), o);
        ASSERT_FALSE(refused) << field;
        EXPECT_EQ(mqtt::reason_of(refused.error()), optional<uint8_t>(0x86)) << field;
        o.password = crypto::secret_text("secret");
        auto in = mqtt::client::connect(b.url(), o);
        ASSERT_TRUE(in) << in.error().message().as_string_view();
        (void)in->close();
        auto in_ws = mqtt::client::connect(b.ws_url(), o);
        ASSERT_TRUE(in_ws) << in_ws.error().message().as_string_view();
        (void)in_ws->close();
    }
}
