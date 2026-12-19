//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::mqtt::broker's share of one peer address in its connections
// (max_connections_per_address, DESIGN 1102; the mail servers' shape of
// DESIGN 1044): one past it closed at once at its accept, as one past
// max_connections, nothing read, counted or made for it (round 1 of the
// package: before, both were answered CONNACK 0x9F at the CONNECT, the
// slot held until then). A client is the connection's remote address
// without its port. The loopback of this
// machine has no 127.0.0.2 bound by default, so the test that needs two
// clients names them through a listener of the PROXY protocol
// (proxy_protocol::listen), whose connections' address is the header's
// source, as the field's comment says the share counts.
#include <tests/net/mqtt/helpers.h>
#include <tests/net/hook_throw.h>
#include <tests/common/temp_dir.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/timeout.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

using namespace mqtt_test;

namespace {
    // A CONNECT of MQTT 5 written here (clean start, keep alive 60 s, no
    // properties, an empty client id the broker assigns one for: §3.1),
    // so that any connection, a proxied or a Unix one, can carry it
    constexpr uint8_t RawConnect[] = {0x10, 0x0D, 0x00, 0x04, 'M', 'Q', 'T', 'T', 0x05, 0x02, 0x00, 0x3C, 0x00, 0x00, 0x00};

    // The CONNACK's reason code for a CONNECT sent on the connection; -1
    // when the connection ends first (a refusal at the accept) (its deadline of 30 s a net for an
    // answer that comes, RULES, tests under load, not a measure)
    int connack(const net::connection& c) {
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(RawConnect), sizeof RawConnect))) {
            return -1;
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        char buf[256];
        // the fixed header, the remaining length (one byte for a CONNACK of
        // fewer than 128), the acknowledge flags, the reason code
        while (got.size() < 4) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n || *n == 0) {
                return -1;
            }
            got.append(buf, *n);
        }
        if (uint8_t(got[0]) != 0x20 || (uint8_t(got[1]) & 0x80)) {
            return -2;
        }
        return uint8_t(got[3]);
    }

    // A connection through the PROXY protocol naming the source address
    net::connection from(const net::listener& l, const char* source) {
        net::proxy_protocol::header h;
        h.source = net::endpoint(net::ip_address(source), 51000);
        h.destination = net::endpoint("192.0.2.200:1883");
        auto c = net::proxy_protocol::connect(l.local_endpoint().to_string(), h);
        EXPECT_TRUE(c) << c.error().message().as_string_view();
        return c ? *c : net::connection();
    }

    // The broker serving the listener for as long as the object lives
    struct Serving {
        mqtt::broker b;
        net::listener l;
        async::task<expected<void, io::error>> serving;

        Serving(const mqtt::broker& broker, const net::listener& listener)
        : b(broker)
        , l(listener) {
            serving = async::spawn(b.async_serve(l));
        }

        ~Serving() {
            b.close();
            (void)serving.wait();
        }
    };

    // A client of a connection's end: tried again until the broker has seen
    // an earlier connection's end, in its own time (30 s a net)
    optional<mqtt::client> connect_in_time(const sgcl::string& url) {
        for (const auto until = std::chrono::steady_clock::now() + 30s; std::chrono::steady_clock::now() < until;) {
            auto c = mqtt::client::connect(url);
            if (c) {
                return *c;
            }
            std::this_thread::sleep_for(50ms);
        }
        return nullopt;
    }
}

// The defaults: no share (a broker behind a balancer or a proxy sees every
// connection from the proxy's address), the limit of before
TEST(MqttPerAddress, TheDefaults) {
    mqtt::broker b;
    EXPECT_EQ(b.max_connections_per_address, 0u);
    EXPECT_EQ(b.max_connections, 10000u);
}

// A share of 2: the third connection of 127.0.0.1 closed at its accept, as
// one past max_connections (before: taken), over MQTT 5 and 3.1.1; the
// broker's count stays 2; once one of the two ends, a new one is taken
TEST(MqttPerAddress, AtTheShare) {
    Broker b([](mqtt::broker& x) {
        x.max_connections = 100;
        x.max_connections_per_address = 2;
    });
    auto first = b.connect();
    auto second = b.connect();
    ASSERT_TRUE(test_wait::eventually([&] { return b.b.connections() == 2; }));
    for (auto v : {mqtt::version::v5, mqtt::version::v3_1_1}) {
        mqtt::client::options o;
        o.version = v;
        auto c = mqtt::client::connect(b.url(), o);
        ASSERT_FALSE(c);
        EXPECT_NE(c.error().code(), mqtt::errc::refused);   // no CONNACK: the connection's end
        EXPECT_EQ(b.b.connections(), 2u);                   // nothing kept for it: its slot given back before its close
    }
    ASSERT_TRUE(test_wait::eventually([&] { return b.b.connections() == 2; }));   // the refused ones counted no longer
    EXPECT_EQ(b.b.connections(), 2u);
    ASSERT_TRUE(first.disconnect());
    auto again = connect_in_time(b.url());
    EXPECT_TRUE(again);
    if (again) {
        (void)again->close();
    }
    (void)second.close();
}

// max_connections first, the share second, and a connection the share
// refuses takes no place of max_connections: with three places and a share
// of 2, the third connection of 192.0.2.1 is closed at its accept, one of
// 192.0.2.2 takes the third place, one of 192.0.2.3 is closed by
// max_connections. Through a listener of the PROXY protocol the
// address counted is the header's source
TEST(MqttPerAddress, TheRefusedTakeNoPlaceOfMaxConnections) {
    auto l = net::proxy_protocol::listen("127.0.0.1:0");
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the connections' places, not of who connects (DESIGN 1465)
    cfg.max_connections = 3;
    cfg.max_connections_per_address = 2;
    Serving s(cfg, *l);
    auto a = from(*l, "192.0.2.1");
    auto b = from(*l, "192.0.2.1");
    EXPECT_EQ(connack(a), 0);
    EXPECT_EQ(connack(b), 0);
    auto c = from(*l, "192.0.2.1");
    EXPECT_EQ(connack(c), -1);   // closed at its accept (before: 0, taken)
    (void)c.close();
    EXPECT_EQ(s.b.connections(), 2u);
    auto d = from(*l, "192.0.2.2");
    EXPECT_EQ(connack(d), 0);   // the third place was free
    auto e = from(*l, "192.0.2.3");
    EXPECT_EQ(connack(e), -1);   // past max_connections: closed at its accept
    (void)e.close();
    // a's place given back: one of its address taken again
    (void)a.close();
    ASSERT_TRUE(test_wait::eventually([&] { return s.b.connections() == 2; }));
    auto f = from(*l, "192.0.2.1");
    EXPECT_EQ(connack(f), 0);
    (void)f.close();
    (void)b.close();
    (void)d.close();
}

// Zero is no share: five clients of one address taken where a share of 2
// refuses the third (AtTheShare)
TEST(MqttPerAddress, ZeroIsNoShare) {
    Broker b([](mqtt::broker& x) {
        x.max_connections_per_address = 0;
    });
    sgcl::vector<mqtt::client> held;
    for (int i = 0; i < 5; ++i) {
        auto c = mqtt::client::connect(b.url());
        ASSERT_TRUE(c) << i << ' ' << c.error().message().as_string_view();
        held.push_back(*c);
    }
    EXPECT_EQ(b.b.connections(), 5u);
    for (auto& c : held) {
        (void)c.close();
    }
}

namespace {
    std::atomic<int> ws_refused = {0};   // broker::accept's refusals of the test below
}

// Over WebSocket (an http::server's route handing the upgrade to the
// broker) the address is that of the HTTP connection: a share of 1, the
// second client of 127.0.0.1 refused, its connection closed once upgraded
// and broker::accept returning errc::quota_exceeded
TEST(MqttPerAddress, OverWebSocket) {
    ws_refused.store(0);
    mqtt::broker b;
    b.allow_anonymous = true;   // open: a test of the connections' places, not of who connects (DESIGN 1465)
    b.max_connections_per_address = 1;
    mqtt::broker copy = b;   // the fields as set: a copy shares the state and has the fields
    net::http::server srv;
    srv.route("/mqtt", [copy](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto served = co_await copy.async_accept(r, w);
        if (!served && served.error().code() == mqtt::errc::quota_exceeded) {
            ws_refused.fetch_add(1);
        }
    });
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(srv.async_serve(l));
    const sgcl::string url("ws://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/mqtt");
    {
        auto first = mqtt::client::connect(url);
        ASSERT_TRUE(first) << first.error().message().as_string_view();
        auto second = mqtt::client::connect(url);
        ASSERT_FALSE(second);
        EXPECT_TRUE(test_wait::eventually([] { return ws_refused.load() == 1; }));
        (void)first->close();
    }
    b.close();
    srv.close();
    (void)serving.wait();
}

// A connection without an IP address (a Unix socket's) counts in no
// address: two of them taken with a share of 1
TEST(MqttPerAddress, AUnixSocketCountsInNoAddress) {
    auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string path = io::path::join(*dir, "s");
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the connections' places, not of who connects (DESIGN 1465)
    cfg.max_connections_per_address = 1;
    Serving s(cfg, *l);
    auto a = net::unix_domain::connect(path);
    auto b = net::unix_domain::connect(path);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_EQ(connack(*a), 0);
    EXPECT_EQ(connack(*b), 0);
    (void)a->close();
    (void)b->close();
}

// A connection the share refuses holds no slot of max_connections while it
// says nothing (review D1 of round 0): with three places and a share of 1,
// three silent connections of 127.0.0.1 leave two places free, and a client
// of ::1 (a second listener of the same broker, whose count is the broker's)
// is taken. Before, each silent connection held a slot until its CONNECT or
// the CONNECT's timeout (10 s), and the client of ::1 was refused 0x9F
TEST(MqttPerAddress, ASilentConnectionPastTheShareHoldsNoSlot) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the connections' places, not of who connects (DESIGN 1465)
    cfg.max_connections = 3;
    cfg.max_connections_per_address = 1;
    Serving s4(cfg, net::tcp::listen("127.0.0.1:0").value());
    auto l6 = net::tcp::listen("[::1]:0");
    ASSERT_TRUE(l6) << l6.error().message().as_string_view();
    auto serving6 = async::spawn(s4.b.async_serve(*l6));
    sgcl::vector<net::connection> silent;
    for (int i = 0; i < 3; ++i) {
        silent.push_back(net::tcp::connect(s4.l.local_endpoint()).value());
    }
    // the three taken by the accept: either counted (before) or the two past
    // the share ended (now), a read of 10 ms a look, the net 30 s
    auto ended = [](const net::connection& c) {
        c.set_read_deadline(sgcl::clock::now() + 10ms);
        byte one[1];
        auto r = c.read(span<byte>(one, 1));
        return r ? *r == 0 : !r.error().is_timeout();
    };
    ASSERT_TRUE(test_wait::eventually([&] { return s4.b.connections() == 3 || (s4.b.connections() == 1 && ended(silent[1]) && ended(silent[2])); }));
    auto other = net::tcp::connect(l6->local_endpoint()).value();
    EXPECT_EQ(connack(other), 0);   // before: 0x9F, the broker full of silence
    (void)other.close();
    for (auto& c : silent) {
        (void)c.close();
    }
    s4.b.close();
    (void)serving6.wait();
}

namespace {
    using hook_throw::kind;
    std::atomic<int> authenticate_calls = {0};
}

// authenticate throwing at a CONNECT, both kinds, more connections than
// max_connections and the address's share (1): each is answered CONNACK
// 0x80 (unspecified error) and closed, its places are given back (the next
// one is read), on_error is told once a CONNECT, and a client the hook takes
// is then answered 0; on_unhandled hears nothing and shutdown() returns.
// Before, the exception went on to on_unhandled (review D2 of round 0,
// DESIGN 1102), whose default handler ends the process (DESIGN 1244)
TEST(MqttPerAddress, AThrowingAuthenticateRefusesThatConnect) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    authenticate_calls.store(0);
    mqtt::broker cfg;
    cfg.max_connections = 1;
    cfg.max_connections_per_address = 1;
    cfg.on_error = hook_throw::sink(log);
    // the first four calls throw, a std::exception and an int in turn
    cfg.authenticate = [](const sgcl::string&, const sgcl::string&, string_view) -> bool {
        const int n = authenticate_calls.fetch_add(1);
        if (n < 4) {
            hook_throw::raise(hook_throw::kinds[n % 2]);
        }
        return true;
    };
    auto l = net::tcp::listen("127.0.0.1:0").value();
    mqtt::broker b = cfg;
    auto serving = async::spawn(b.async_serve(l));
    for (int i = 0; i < 4; ++i) {
        auto c = net::tcp::connect(l.local_endpoint()).value();
        EXPECT_EQ(connack(c), 0x80) << i;   // refused: unspecified error (MQTT 5 §3.2.2.2)
        c.set_read_deadline(sgcl::clock::now() + 30s);
        vector<byte> one(1);
        auto e = c.read(one.as_slice());
        EXPECT_TRUE(e ? *e == 0 : !e.error().is_timeout()) << i;   // then closed by the broker
        (void)c.close();
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == size_t(i + 1) && b.connections() == 0; })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(size_t(i)), hook_throw::kinds[i % 2])) << log->at(size_t(i));
        EXPECT_NE(log->at(size_t(i)).find(": a hook of a CONNECT threw"), std::string::npos) << log->at(size_t(i));
    }
    {
        auto c = net::tcp::connect(l.local_endpoint()).value();
        EXPECT_EQ(connack(c), 0);   // the places given back: taken
        (void)c.close();
    }
    b.close();
    (void)serving.wait();
    // shutdown() waits for every connection's running mark: a net of 30 s
    auto shut = async::with_timeout(b.async_shutdown(), 30s).wait();
    EXPECT_TRUE(shut.has_value());
    EXPECT_EQ(log->size(), 4u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

namespace {
    std::atomic<int> authorize_throws = {0};

    // authorize of a broker that throws for the topic or filter "boom" (a
    // std::exception) and "boom1" (an int), for a PUBLISH and a SUBSCRIBE
    // alike, and lets everything else through
    bool authorize_or_throw(const sgcl::string&, const sgcl::string&, const sgcl::string& topic, bool) {
        if (topic.as_string_view() == "boom") {
            authorize_throws.fetch_add(1);
            hook_throw::raise(kind::standard);
        }
        if (topic.as_string_view() == "boom1") {
            authorize_throws.fetch_add(1);
            hook_throw::raise(kind::other);
        }
        return true;
    }

    mqtt::client::options with_id(const char* id, duration expiry = {}) {
        mqtt::client::options o;
        o.client_id = sgcl::string(id);
        o.session_expiry = expiry;
        o.timeout = 30s;   // a net for answers that come (RULES, tests under load)
        return o;
    }
}

// authorize throwing at a SUBSCRIBE and at a PUBLISH of a linked session,
// both kinds: that session ends (a DISCONNECT 0x80 to the client of 5,
// DESIGN 1244) as at any end of its connection, so a session of no expiry is
// removed and its place of max_sessions given back (DESIGN 1144); on_error
// is told once a throw and on_unhandled hears nothing. With max_sessions 1,
// a client of another id is taken after each throw, and the broker serves on
TEST(MqttPerAddress, AThrowingAuthorizeEndsTheSession) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    authorize_throws.store(0);
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of a throwing authorize, not of who connects (DESIGN 1465)
    cfg.max_sessions = 1;
    cfg.authorize = authorize_or_throw;
    cfg.on_error = hook_throw::sink(log);
    Serving s(cfg, net::tcp::listen("127.0.0.1:0").value());
    const sgcl::string url("mqtt://" + std::string(s.l.local_endpoint().to_string().as_string_view()));
    {
        auto a = mqtt::client::connect(url, with_id("first"));
        ASSERT_TRUE(a) << a.error().message().as_string_view();
        EXPECT_FALSE(a->subscribe("boom"));   // the hook threw: the session ended, no SUBACK
    }
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() == 1 && s.b.connections() == 0; }));
    EXPECT_TRUE(hook_throw::told(log->at(0), kind::standard)) << log->at(0);
    EXPECT_NE(log->at(0).find(": authorize threw"), std::string::npos) << log->at(0);
    {
        auto b = mqtt::client::connect(url, with_id("second"));
        ASSERT_TRUE(b) << b.error().message().as_string_view();   // before DESIGN 1144: quota exceeded, the first's session kept
        EXPECT_FALSE(b->session_present());
        // a PUBLISH of QoS 1, whose PUBACK the client waits for, the same way
        EXPECT_FALSE(b->publish("boom1", sgcl::string("x"), mqtt::qos::at_least_once));
    }
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() == 2 && s.b.connections() == 0; }));
    EXPECT_TRUE(hook_throw::told(log->at(1), kind::other)) << log->at(1);
    EXPECT_EQ(authorize_throws.load(), 2);
    {
        auto c = mqtt::client::connect(url, with_id("third"));
        ASSERT_TRUE(c) << c.error().message().as_string_view();
        EXPECT_TRUE(c->subscribe("fine"));   // the broker serves on
        EXPECT_TRUE(c->disconnect());
    }
    auto shut = async::with_timeout(s.b.async_shutdown(), 30s).wait();
    EXPECT_TRUE(shut.has_value());
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// The same throw on a session the client asked to keep (an expiry of an
// hour): kept, as at any end of its connection, and resumed by its client
// (session present); counted in max_sessions while offline, so a client of
// another id is refused, as the page of max_sessions says
TEST(MqttPerAddress, AThrowingAuthorizeKeepsAPersistentSession) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    authorize_throws.store(0);
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of a throwing authorize, not of who connects (DESIGN 1465)
    cfg.max_sessions = 1;
    cfg.authorize = authorize_or_throw;
    cfg.on_error = hook_throw::sink(log);
    Serving s(cfg, net::tcp::listen("127.0.0.1:0").value());
    const sgcl::string url("mqtt://" + std::string(s.l.local_endpoint().to_string().as_string_view()));
    {
        auto a = mqtt::client::connect(url, with_id("kept", std::chrono::hours(1)));
        ASSERT_TRUE(a) << a.error().message().as_string_view();
        EXPECT_TRUE(a->subscribe("fine"));
        EXPECT_FALSE(a->subscribe("boom"));
    }
    ASSERT_TRUE(test_wait::eventually([&] { return log->size() == 1 && s.b.connections() == 0; }));
    auto other = mqtt::client::connect(url, with_id("other"));
    EXPECT_FALSE(other);   // the kept session holds the one place of max_sessions
    auto o = with_id("kept", std::chrono::hours(1));
    o.clean_start = false;
    auto again = mqtt::client::connect(url, o);
    ASSERT_TRUE(again) << again.error().message().as_string_view();
    EXPECT_TRUE(again->session_present());
    EXPECT_TRUE(again->disconnect());
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}
