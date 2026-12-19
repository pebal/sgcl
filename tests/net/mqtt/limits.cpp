//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::mqtt's limits and checks after the audit (net-msg 2, 4, 5, 6, 7, 13,
// 17, 28): the will authorized as a publication, a session never given to
// another user, the broker's quotas (bytes queued per session, sessions,
// retained messages and their bytes, subscriptions) and their defaults,
// retained messages expiring from their arrival, a Subscription Identifier
// from a client refused, the packets of one read taken in time linear in
// their number (broker and client, over WebSocket, where one read is one
// whole message), a field past its length never written, and the client's
// maximum packet size applied to CONNACK.
#include <tests/net/mqtt/helpers.h>
#include <src/net/mqtt/detail/messages.h>
#include <src/net/mqtt/detail/codec.h>
#include <tests/common/linearity.h>

#include <atomic>
#include <set>
#include <thread>

using namespace mqtt_test;
namespace d = sgcl::net::mqtt::detail;

namespace {
    mqtt::client::options named(const char* id, bool clean = true, std::chrono::seconds expiry = 0s) {
        mqtt::client::options o;
        o.client_id = id;
        o.clean_start = clean;
        o.session_expiry = expiry;
        return o;
    }

    mqtt::client::options as_user(const char* id, const char* user, const char* password, bool clean) {
        mqtt::client::options o = named(id, clean, 60s);
        o.user = user;
        o.password = crypto::secret_text(std::string_view(password));
        return o;
    }

    span<const byte> bytes_of(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // A client that speaks MQTT packet by packet over TCP: what the module's
    // client never sends
    struct Raw {
    public:
        using families = sgcl::families<io::family::reader>;

        net::connection c;
        std::string buf;

        explicit Raw(uint16_t port)
        : c(net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port))).value()) {
            c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        }

        void send(const std::string& bytes) {
            ASSERT_FALSE(bytes.empty());
            ASSERT_TRUE(c.write(bytes_of(bytes)));
        }

        // The next whole packet decoded; type 0 at the connection's end (or
        // its deadline) or for a packet that does not decode
        d::MqttPacket next(uint8_t level = 5) {
            for (;;) {
                size_t header = 0, total = 0;
                const int f = d::mqtt_frame(buf, header, total);
                if (f < 0) {
                    return d::MqttPacket();
                }
                if (f > 0 && buf.size() >= total) {
                    d::MqttPacket p;
                    uint8_t reason = 0;
                    if (!d::mqtt_decode(uint8_t(buf[0]), std::string_view(buf).substr(header, total - header), level, p, reason)) {
                        p = d::MqttPacket();
                    }
                    buf.erase(0, total);
                    return p;
                }
                char block[4096];
                auto n = c.read(span<byte>(reinterpret_cast<byte*>(block), sizeof block));
                if (!n || *n == 0) {
                    return d::MqttPacket();
                }
                buf.append(block, *n);
            }
        }
    };

    // The text (topic) of the next message within next()'s net; "(none)" when none comes
    std::string next_text(const mqtt::client& c) {
        auto m = next(c);
        return m ? str(m->text()) : std::string("(none)");
    }

    std::string next_topic(const mqtt::client& c) {
        auto m = next(c);
        return m ? str(m->topic) : std::string("(none)");
    }

    // Until the broker has no connection (a client's close seen: its session
    // offline), within the hang net (RULES, tests under load)
    void wait_offline(const Broker& b) {
        (void)test_wait::eventually([&] { return b.b.connections() == 0; });
        EXPECT_EQ(b.b.connections(), 0u);
    }

    // The next `n` messages, each within next()'s net, then a window of
    // `quiet` in which none more may come (appended to what came): a drain
    // that ended at the first quiet gap ended early on a loaded machine
    vector<mqtt::message> next_n(const mqtt::client& c, size_t n, std::chrono::milliseconds quiet) {
        vector<mqtt::message> got;
        for (size_t i = 0; i < n; ++i) {
            auto m = next(c);
            if (!m) {
                return got;
            }
            got.push_back(*m);
        }
        while (auto m = next(c, quiet)) {
            got.push_back(*m);
        }
        return got;
    }

    std::string connect_bytes(const char* id, uint8_t level = 5) {
        d::MqttPacket c;
        c.type = d::packet::connect;
        c.clean_start = true;
        c.client_id = id;
        return d::mqtt_encode(c, level);
    }

    // The broker of a test behind an http::server's WebSocket route, where
    // one read is one whole binary message
    struct WsBroker {
        mqtt::broker b;
        net::http::server srv;
        net::listener l;
        async::task<expected<void, io::error>> serving;

        explicit WsBroker(uint32_t maximum_packet_size) {
            b.allow_anonymous = true;   // open: a test of packet sizes, not of who connects (DESIGN 1465)
            b.maximum_packet_size = maximum_packet_size;
            mqtt::broker copy = b;
            srv.route("/mqtt", [copy](net::http::request r, net::http::response_writer w) -> async::task<> {
                (void)co_await copy.async_accept(r, w);
            });
            l = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(l));
        }

        ~WsBroker() {
            b.close();
            srv.close();
            serving.wait();
        }

        sgcl::string url() const {
            return sgcl::string("ws://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/mqtt");
        }
    };

    // A broker of one connection over WebSocket, written here: CONNACK to
    // whatever CONNECT comes, then each burst of `bursts` sent as one binary
    // message (a free coroutine: its arguments live in its frame)
    async::task<> burst_broker(net::http::request r, net::http::response_writer w, async::channel<vector<byte>> bursts) {
        net::http::websocket::options o;
        o.subprotocols.push_back(sgcl::string("mqtt"));
        o.max_message_bytes = size_t(64) << 20;
        auto ws = co_await net::http::websocket::async_accept(r, w, o);
        if (!ws) {
            co_return;
        }
        if (!co_await ws->async_receive()) {   // the CONNECT
            co_return;
        }
        const vector<byte> connack = {byte(0x20), byte(3), byte(0), byte(0), byte(0)};
        if (!co_await ws->async_send(connack)) {
            co_return;
        }
        while (auto b = co_await bursts.receive()) {
            if (!co_await ws->async_send(*b)) {
                co_return;
            }
        }
        (void)ws->connection().close();
    }

    // A broker that answers CONNECT with the header of a CONNACK of `claim`
    // bytes and nothing more, then holds the connection until the client's end
    async::task<> claiming_broker(net::listener l, uint32_t claim) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        sgcl::vector<byte> block(4096);   // an async read keeps its buffer: a managed one
        if (!co_await c->async_read(block.as_slice())) {
            co_return;
        }
        d::MqttWriter w;
        w.u8(0x20);
        w.varint(claim);
        w.u8(0);
        w.u8(0);
        if (!co_await c->async_write(w.out)) {
            co_return;
        }
        c->set_read_deadline(sgcl::clock::now() + 30s);   // a net for the client's end (RULES, tests under load)
        while (auto n = co_await c->async_read(block.as_slice())) {
            if (*n == 0) {
                break;
            }
        }
        (void)c->close();
    }
}

// --- the broker's checks ------------------------------------------------------

TEST(MqttLimits, Defaults) {
    mqtt::broker b;
    EXPECT_EQ(b.max_queued_bytes, size_t(16) << 20);
    EXPECT_EQ(b.max_sessions, 10000u);
    EXPECT_EQ(b.max_retained, 10000u);
    EXPECT_EQ(b.max_retained_bytes, size_t(64) << 20);
    EXPECT_EQ(b.max_subscriptions, 1000u);
    EXPECT_EQ(b.max_connections, 10000u);
    EXPECT_FALSE(b.allow_anonymous);   // DESIGN 1465
    EXPECT_EQ(mqtt::client::options().maximum_packet_size, uint32_t(16) << 20);
}

// A will is a publication (net-msg 2): a client that may not publish to a
// topic may not leave a will there either, retained or not; its CONNECT is
// refused (0x87, 3.1.1's 5) as Mosquitto and EMQX refuse it
TEST(MqttLimits, TheWillIsAuthorizedAsAPublication) {
    Broker b([](mqtt::broker& x) {
        x.authorize = [](const sgcl::string&, const sgcl::string&, const sgcl::string& topic, bool subscribe) {
            return subscribe || !topic.as_string_view().starts_with("secret");
        };
    });
    auto watcher = b.connect();
    ASSERT_TRUE(watcher.subscribe("secret/#", mqtt::qos::at_least_once));
    ASSERT_TRUE(watcher.subscribe("open/#", mqtt::qos::at_least_once));
    for (auto v : {mqtt::version::v5, mqtt::version::v3_1_1}) {
        mqtt::client::options o;
        o.version = v;
        o.will = mqtt::message("secret/door", "open", mqtt::qos::at_least_once, true);
        auto c = mqtt::client::connect(b.url(), o);
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), mqtt::errc::refused);
        EXPECT_EQ(mqtt::reason_of(c.error()), uint8_t(0x87));
    }
    EXPECT_FALSE(next(watcher, 300ms));
    auto late = b.connect();
    ASSERT_TRUE(late.subscribe("secret/#"));
    EXPECT_FALSE(next(late, 300ms));   // nothing retained either
    // a will on a topic the client may publish to: taken, and published at a drop
    mqtt::client::options ok;
    ok.will = mqtt::message("open/door", "closed", mqtt::qos::at_least_once);
    auto c = b.connect(ok);
    ASSERT_TRUE(c);
    c.close();
    auto w = next(watcher);
    ASSERT_TRUE(w);
    EXPECT_EQ(str(w->topic), "open/door");
}

// A client id is anyone's to send (net-msg 6): a session of one user is
// never resumed, replaced by a clean start or taken over by another (0x87);
// its own user gets it back whole
TEST(MqttLimits, AnotherUsersSessionIsNeverTaken) {
    Broker b([](mqtt::broker& x) {
        x.authenticate = [](const sgcl::string&, const sgcl::string& user, std::string_view password) {
            return (user.as_string_view() == "alice" && password == "a") || (user.as_string_view() == "bob" && password == "b");
        };
    });
    auto alice = b.connect(as_user("phone", "alice", "a", false));
    ASSERT_TRUE(alice.subscribe("inbox/alice", mqtt::qos::at_least_once));
    alice.close();
    auto pub = b.connect(as_user("bob-pc", "bob", "b", true));
    ASSERT_TRUE(pub.publish("inbox/alice", "for alice", mqtt::qos::at_least_once));
    for (bool clean : {false, true}) {
        auto bob = mqtt::client::connect(b.url(), as_user("phone", "bob", "b", clean));
        ASSERT_FALSE(bob);
        EXPECT_EQ(bob.error().code(), mqtt::errc::refused);
        EXPECT_EQ(mqtt::reason_of(bob.error()), uint8_t(0x87));
    }
    mqtt::client::options v3 = as_user("phone", "bob", "b", false);
    v3.version = mqtt::version::v3_1_1;
    auto bob3 = mqtt::client::connect(b.url(), v3);
    ASSERT_FALSE(bob3);
    EXPECT_EQ(mqtt::reason_of(bob3.error()), uint8_t(0x87));
    auto back = b.connect(as_user("phone", "alice", "a", false));
    EXPECT_TRUE(back.session_present());
    auto m = next(back);
    ASSERT_TRUE(m);
    EXPECT_EQ(str(m->text()), "for alice");
    // a takeover while she is connected: refused, her connection kept
    auto taker = mqtt::client::connect(b.url(), as_user("phone", "bob", "b", false));
    ASSERT_FALSE(taker);
    EXPECT_EQ(mqtt::reason_of(taker.error()), uint8_t(0x87));
    EXPECT_TRUE(back.is_connected());
    EXPECT_TRUE(back.publish("inbox/alice", "still here", mqtt::qos::at_least_once));
    EXPECT_EQ(next_text(back), "still here");
}

// max_queued_bytes (net-msg 4): what a session holds, queued while it is
// offline and in flight, stays under its bytes; 10 messages of 512 KB to a
// session of 1 MB leave one of them, not 5 MB
TEST(MqttLimits, QueuedBytesPerSession) {
    Broker b([](mqtt::broker& x) { x.max_queued_bytes = size_t(1) << 20; });
    auto off = b.connect(named("offline", false, 60s));
    ASSERT_TRUE(off.subscribe("big/#", mqtt::qos::at_least_once));
    off.close();
    wait_offline(b);
    auto p = b.connect();
    const sgcl::string half(std::string(512 * 1024, 'h'));
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(p.publish("big/x", half, mqtt::qos::at_least_once));
    }
    auto back = b.connect(named("offline", false, 60s));
    EXPECT_TRUE(back.session_present());
    auto kept = next_n(back, 1, 500ms);
    for (auto& m : kept) {
        EXPECT_EQ(m.payload.size(), half.size());
    }
    EXPECT_EQ(kept.size(), 1u);   // 1 MB holds one with its topic and entry, not two
    // what is acknowledged is given back: one after another, every one comes
    const sgcl::string third(std::string(300 * 1024, 't'));
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(p.publish("big/y", third, mqtt::qos::at_least_once));
        auto m = next(back);
        ASSERT_TRUE(m) << i;
        EXPECT_EQ(m->payload.size(), third.size());
    }
    // zero: no limit
    Broker unlimited([](mqtt::broker& x) { x.max_queued_bytes = 0; });
    auto u = unlimited.connect(named("u", false, 60s));
    ASSERT_TRUE(u.subscribe("big/#", mqtt::qos::at_least_once));
    u.close();
    wait_offline(unlimited);
    auto up = unlimited.connect();
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(up.publish("big/x", half, mqtt::qos::at_least_once));
    }
    auto ub = unlimited.connect(named("u", false, 60s));
    EXPECT_EQ(next_n(ub, 4, 500ms).size(), 4u);
}

// Past max_queued_bytes the oldest QoS 0 messages make room; when none is
// there, the new message is dropped (the QoS 1 ones kept)
TEST(MqttLimits, TheOldestQos0MessagesMakeRoom) {
    Broker b([](mqtt::broker& x) { x.max_queued_bytes = size_t(1) << 20; });
    auto off = b.connect(named("q0", false, 60s));
    ASSERT_TRUE(off.subscribe("m/#", mqtt::qos::at_least_once));
    off.close();
    wait_offline(b);
    auto p = b.connect();
    auto k400 = [](char c) { return sgcl::string(std::string(400 * 1024, c)); };
    ASSERT_TRUE(p.publish("m/0", k400('a'), mqtt::qos::at_most_once));
    ASSERT_TRUE(p.publish("m/1", k400('b'), mqtt::qos::at_least_once));   // its PUBACK: m/0 taken before it
    ASSERT_TRUE(p.publish("m/2", k400('c'), mqtt::qos::at_least_once));   // room made: m/0 dropped
    ASSERT_TRUE(p.publish("m/3", k400('d'), mqtt::qos::at_least_once));   // no QoS 0 left: m/3 dropped
    auto back = b.connect(named("q0", false, 60s));
    std::string topics;
    for (auto& m : next_n(back, 2, 500ms)) {
        topics += str(m.topic) + " ";
    }
    EXPECT_EQ(topics, "m/1 m/2 ");
}

// max_retained and max_retained_bytes (net-msg 4): a new retained message
// past them is refused (PUBACK and PUBREC 0x97, broker::publish
// quota_exceeded) and neither kept nor routed; a topic kept already may
// change, and a deletion makes room
TEST(MqttLimits, RetainedQuota) {
    Broker b([](mqtt::broker& x) { x.max_retained = 2; });
    auto c = b.connect();
    ASSERT_TRUE(c.publish("r/a", "1", mqtt::qos::at_least_once, true));
    ASSERT_TRUE(c.publish("r/b", "2", mqtt::qos::at_least_once, true));
    auto watcher = b.connect();
    ASSERT_TRUE(watcher.subscribe("live/#"));
    ASSERT_TRUE(watcher.subscribe("r/c"));
    for (auto q : {mqtt::qos::at_least_once, mqtt::qos::exactly_once}) {
        auto third = c.publish("r/c", "3", q, true);
        ASSERT_FALSE(third);
        EXPECT_EQ(third.error().code(), mqtt::errc::publish_refused);
        EXPECT_EQ(mqtt::reason_of(third.error()), uint8_t(0x97));
    }
    EXPECT_FALSE(next(watcher, 300ms));   // refused: not routed either
    ASSERT_TRUE(c.publish("r/a", "1b", mqtt::qos::at_least_once, true));   // a topic kept: replaced
    ASSERT_TRUE(c.publish("r/b", "", mqtt::qos::at_least_once, true));     // deleted: room
    ASSERT_TRUE(c.publish("r/c", "3", mqtt::qos::at_least_once, true));
    EXPECT_EQ(next_text(watcher), "3");
    auto own = b.b.publish(mqtt::message("r/d", "4", mqtt::qos::at_most_once, true));
    ASSERT_FALSE(own);
    EXPECT_EQ(own.error().code(), mqtt::errc::quota_exceeded);
    EXPECT_EQ(mqtt::reason_of(own.error()), uint8_t(0x97));
    ASSERT_TRUE(c.publish("live/x", "not retained", mqtt::qos::at_least_once));   // no quota
    EXPECT_EQ(next_text(watcher), "not retained");
    auto s = b.connect();
    ASSERT_TRUE(s.subscribe("r/#"));
    std::set<std::string> kept;
    for (auto& m : next_n(s, 2, 300ms)) {
        kept.insert(str(m.topic) + "=" + str(m.text()));
    }
    EXPECT_EQ(kept, (std::set<std::string>{"r/a=1b", "r/c=3"}));
    // bytes: one past max_retained_bytes refused, one under it kept
    Broker small([](mqtt::broker& x) {
        x.max_retained_bytes = 1000;
        x.max_retained_per_client = 0;   // the bound alone (a client's share: MqttClientShares)
    });
    auto t = small.connect();
    auto big = t.publish("big", sgcl::string(std::string(2000, 'x')), mqtt::qos::at_least_once, true);
    ASSERT_FALSE(big);
    EXPECT_EQ(mqtt::reason_of(big.error()), uint8_t(0x97));
    EXPECT_TRUE(t.publish("big", sgcl::string(std::string(500, 'x')), mqtt::qos::at_least_once, true));
    // zero: no limit
    Broker none([](mqtt::broker& x) {
        x.max_retained = 0;
        x.max_retained_bytes = 0;
    });
    auto n = none.connect();
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(n.publish(sgcl::string("r/" + std::to_string(i)), "x", mqtt::qos::at_least_once, true));
    }
}

// A retained message's expiry counts from its arrival (MQTT 5 §3.3.2.3.3,
// net-msg 13): a subscriber gets what is left of it, and an expired one is
// not sent at all (it used to be kept for ever, its expiry restarted at
// each subscribe). The longer one lives 30 s, so that a loaded machine's
// delay never expires it too; at least the pause of 1.5 s is gone of it
TEST(MqttLimits, RetainedExpiryCountsFromArrival) {
    Broker b;
    auto c = b.connect();
    mqtt::message brief("exp/a", "short", mqtt::qos::at_least_once, true);
    brief.expiry = 1s;
    ASSERT_TRUE(c.publish(brief));
    mqtt::message longer("exp/b", "long", mqtt::qos::at_least_once, true);
    longer.expiry = 30s;
    ASSERT_TRUE(c.publish(longer));
    std::this_thread::sleep_for(1500ms);
    auto s = b.connect();
    ASSERT_TRUE(s.subscribe("exp/#", mqtt::qos::at_least_once));
    vector<mqtt::message> got = next_n(s, 1, 500ms);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(str(got[0].topic), "exp/b");
    EXPECT_TRUE(got[0].retain);
    EXPECT_GT(got[0].expiry, 0s);
    EXPECT_LE(got[0].expiry, 29s);   // at most 28.5 s of 30 s left, in whole seconds
}

// max_sessions (net-msg 4): sessions, offline ones included; a CONNECT of a
// new one past it is refused (0x97; 3.1.1 has no such code: 3, server
// unavailable); a session kept is resumed or replaced as before, and one
// that ends makes room
TEST(MqttLimits, MaxSessions) {
    Broker b([](mqtt::broker& x) { x.max_sessions = 2; });
    auto s1 = b.connect(named("s1", false, 60s));
    s1.close();
    auto s2 = b.connect(named("s2", false, 60s));
    s2.close();
    auto third = mqtt::client::connect(b.url(), named("s3"));
    ASSERT_FALSE(third);
    EXPECT_EQ(third.error().code(), mqtt::errc::refused);
    EXPECT_EQ(mqtt::reason_of(third.error()), uint8_t(0x97));
    mqtt::client::options v3 = named("s3");
    v3.version = mqtt::version::v3_1_1;
    auto third3 = mqtt::client::connect(b.url(), v3);
    ASSERT_FALSE(third3);
    EXPECT_EQ(mqtt::reason_of(third3.error()), uint8_t(0x88));
    auto again = b.connect(named("s1", false, 60s));
    EXPECT_TRUE(again.session_present());
    auto fresh = b.connect(named("s2", true));   // replaced by a clean one, of no expiry
    EXPECT_FALSE(fresh.session_present());
    ASSERT_TRUE(fresh.disconnect());             // its end removes it
    // the end seen by the broker in its time: tried until taken, within the
    // hang net (RULES, tests under load)
    EXPECT_TRUE(test_wait::eventually([&] { return bool(mqtt::client::connect(b.url(), named("s3"))); }));
}

// max_subscriptions (net-msg 4): a session's new subscription past it is
// refused in SUBACK (0x97; 3.1.1 0x80); a filter subscribed again is none
// new, and an unsubscribe makes room
TEST(MqttLimits, MaxSubscriptions) {
    Broker b([](mqtt::broker& x) { x.max_subscriptions = 3; });
    auto c = b.connect();
    vector<mqtt::subscription> four;
    for (const char* f : {"a", "b", "c", "d"}) {
        mqtt::subscription s;
        s.filter = f;
        s.qos = mqtt::qos::at_least_once;
        four.push_back(s);
    }
    auto r = c.subscribe(four);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), mqtt::errc::subscribe_refused);
    EXPECT_EQ(mqtt::reason_of(r.error()), uint8_t(0x97));
    auto p = b.connect();
    ASSERT_TRUE(p.publish("a", "1", mqtt::qos::at_least_once));
    ASSERT_TRUE(p.publish("d", "4", mqtt::qos::at_least_once));
    ASSERT_TRUE(p.publish("c", "3", mqtt::qos::at_least_once));
    EXPECT_EQ(next_topic(c), "a");
    EXPECT_EQ(next_topic(c), "c");   // d was refused
    EXPECT_TRUE(c.subscribe("a", mqtt::qos::at_most_once));   // again: not new
    ASSERT_TRUE(c.unsubscribe("b"));
    EXPECT_TRUE(c.subscribe("d"));
    auto e = c.subscribe("e");
    ASSERT_FALSE(e);
    EXPECT_EQ(mqtt::reason_of(e.error()), uint8_t(0x97));
    auto v3 = b.connect_v3();
    ASSERT_TRUE(v3.subscribe("x"));
    ASSERT_TRUE(v3.subscribe("y"));
    ASSERT_TRUE(v3.subscribe("z"));
    auto past = v3.subscribe("w");
    ASSERT_FALSE(past);
    EXPECT_EQ(mqtt::reason_of(past.error()), uint8_t(0x80));
}

// A Subscription Identifier is the server's to send (MQTT 5 §3.3.4,
// MQTT-3.3.4-6, net-msg 17): a client's PUBLISH with one is a protocol
// error, DISCONNECT 0x82, the message not routed
TEST(MqttLimits, ASubscriptionIdentifierFromAClientIsAProtocolError) {
    Broker b;
    auto watcher = b.connect();
    ASSERT_TRUE(watcher.subscribe("t"));
    Raw r(b.port());
    r.send(connect_bytes("raw"));
    auto ack = r.next();
    ASSERT_EQ(ack.type, d::packet::connack);
    EXPECT_EQ(ack.reason, 0);
    d::MqttPacket p;
    p.type = d::packet::publish;
    p.topic = "t";
    p.payload = "x";
    p.props.subscription_ids = {5};
    r.send(d::mqtt_encode(p, 5));
    auto end = r.next();
    EXPECT_EQ(end.type, d::packet::disconnect);
    EXPECT_EQ(end.reason, 0x82);
    EXPECT_FALSE(next(watcher, 300ms));
}

// --- reading: the packets of one read ------------------------------------------

namespace {
    // n PUBACKs of an identifier nobody uses (no answer, nothing awaited)
    // and a PINGREQ after them
    vector<byte> pubacks(size_t n) {
        vector<byte> out(n * 4 + 2);
        for (size_t i = 0; i < n; ++i) {
            out[i * 4] = byte(0x40);
            out[i * 4 + 1] = byte(2);
            out[i * 4 + 2] = byte(0x12);
            out[i * 4 + 3] = byte(0x34);
        }
        out[n * 4] = byte(0xC0);
        out[n * 4 + 1] = byte(0);
        return out;
    }

    // n PUBLISHes of QoS 0 to "a", payload "x", under MQTT 5
    vector<byte> publishes(size_t n) {
        static constexpr uint8_t one[] = {0x30, 0x05, 0x00, 0x01, 'a', 0x00, 'x'};
        vector<byte> out(n * sizeof one);
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = byte(one[i % sizeof one]);
        }
        return out;
    }
}

// One read holding many packets (a WebSocket message is one read): the
// broker took each packet off the front of its buffer, moving the rest each
// time, quadratic in the packets of a read (net-msg 5); now they are taken
// from an offset, the buffer cut once
TEST(MqttLimits, TheBrokerReadsManyPacketsOfOneReadInLinearTime) {
    WsBroker wb(uint32_t(8) << 20);
    net::http::websocket::options o;
    o.subprotocols.push_back(sgcl::string("mqtt"));
    auto ws = net::http::websocket::connect(wb.url(), o);
    ASSERT_TRUE(ws) << str(ws.error().message());
    const std::string connect = connect_bytes("many");
    ASSERT_TRUE(ws->send(bytes_of(connect)));
    auto ack = ws->receive();
    ASSERT_TRUE(ack);
    ASSERT_GE(ack->data.size(), 2u);
    EXPECT_EQ(uint8_t(ack->data[0]), 0x20);
    auto round = [&ws](const vector<byte>& bytes) {
        if (!ws->send(bytes)) {
            return false;
        }
        for (;;) {   // the PINGRESP after them all
            auto m = ws->receive();
            if (!m) {
                return false;
            }
            if (m->data.size() == 2 && uint8_t(m->data[0]) == 0xD0) {
                return true;
            }
        }
    };
    ASSERT_TRUE(round(pubacks(250000)));   // the audit's 1 MB of PUBACKs, at once
    EXPECT_LINEAR([](size_t n) { return pubacks(n); }, round, linearity::Options{.n = 16384, .max_n = size_t(1) << 20});   // from 64 KB a read: the old copies dominate
    (void)ws->close();
}

// The client's reader the same way: many PUBLISHes in one WebSocket message
TEST(MqttLimits, TheClientReadsManyPacketsOfOneReadInLinearTime) {
    async::channel<vector<byte>> bursts(4);
    net::http::server srv;
    srv.route("/mqtt", [bursts](net::http::request r, net::http::response_writer w) { return burst_broker(r, w, bursts); });
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(srv.async_serve(l));
    struct Stop {   // the server closed however the test ends
        net::http::server& srv;
        async::channel<vector<byte>>& bursts;
        async::task<expected<void, io::error>>& serving;
        ~Stop() {
            bursts.close();
            srv.close();
            serving.wait();
        }
    } stop{srv, bursts, serving};
    mqtt::client::options o;
    o.max_received = size_t(1) << 17;   // every message of the largest burst kept: the reader never waits for receive()
    o.keep_alive = 0s;
    auto c = mqtt::client::connect(sgcl::string("ws://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/mqtt"), o);
    ASSERT_TRUE(c) << str(c.error().message());
    auto round = [&bursts, &c](const vector<byte>& bytes) {
        const size_t n = bytes.size() / 7;
        if (!bursts.send(bytes).wait()) {
            return size_t(0);
        }
        size_t got = 0;
        while (got < n && c->receive()) {
            ++got;
        }
        return got;
    };
    EXPECT_EQ(round(publishes(1000)), 1000u);
    EXPECT_LINEAR([](size_t n) { return publishes(n); }, round, linearity::Options{.n = 16384, .max_n = size_t(1) << 17});   // 115 KB a read at n: the old copies dominate
    (void)c->close();
}

// --- writing: a field past its length --------------------------------------------

// A string or binary field past 65535 bytes used to be written with its
// length cut to 16 bits and all its bytes after it: the field's tail read
// as more fields (here a Response Topic "evil!"), the packet well-formed
// (net-msg 7). The writer now gives no packet at all
TEST(MqttLimits, AFieldPastItsLengthIsNeverWritten) {
    d::MqttPacket p;
    p.type = d::packet::publish;
    p.topic = "t";
    p.payload = "x";
    p.props.user.push_back({std::string("k"), std::string(65536, 'v') + std::string("\x08\x00\x05" "evil!", 8)});
    EXPECT_TRUE(d::mqtt_encode(p, 5).empty());
    p.props.user[0].second = std::string(65535, 'v');   // the boundary: written, and read back as one property
    std::string bytes = d::mqtt_encode(p, 5);
    ASSERT_FALSE(bytes.empty());
    size_t header = 0, total = 0;
    ASSERT_EQ(d::mqtt_frame(bytes, header, total), 1);
    d::MqttPacket back;
    uint8_t reason = 0;
    ASSERT_TRUE(d::mqtt_decode(uint8_t(bytes[0]), std::string_view(bytes).substr(header), 5, back, reason));
    ASSERT_EQ(back.props.user.size(), 1u);
    EXPECT_EQ(back.props.user[0].second.size(), 65535u);
    EXPECT_FALSE(back.props.has_response_topic);
    // a CONNECT's client id, a will's payload
    d::MqttPacket c;
    c.type = d::packet::connect;
    c.client_id = std::string(65536, 'c');
    EXPECT_TRUE(d::mqtt_encode(c, 5).empty());
    EXPECT_TRUE(d::mqtt_encode(c, 4).empty());
    c.client_id = "c";
    c.has_will = true;
    c.will_topic = "w";
    c.will_payload = std::string(65536, 'p');
    EXPECT_TRUE(d::mqtt_encode(c, 5).empty());
    // a variable byte integer past four bytes of seven bits
    d::MqttWriter w;
    w.varint(268435455);
    EXPECT_FALSE(w.bad);
    w.varint(268435456);
    EXPECT_TRUE(w.bad);
    // what a message may carry, told before the encoder
    mqtt::message m("t", "x");
    EXPECT_TRUE(d::mqtt_fields_fit(m));
    m.content_type = sgcl::string(std::string(65535, 'c'));
    EXPECT_TRUE(d::mqtt_fields_fit(m));
    m.content_type = sgcl::string(std::string(65536, 'c'));
    EXPECT_FALSE(d::mqtt_fields_fit(m));
    m.content_type = sgcl::string();
    m.user_properties.push_back({sgcl::string("k"), sgcl::string(std::string(65537, 'v'))});
    EXPECT_FALSE(d::mqtt_fields_fit(m));
}

// The client and the broker refuse such a message (packet_too_large),
// nothing sent; the connection goes on
TEST(MqttLimits, AFieldPastItsLengthIsPacketTooLarge) {
    Broker b;
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("t", mqtt::qos::at_least_once));
    mqtt::message m("t", "x", mqtt::qos::at_least_once);
    m.user_properties.push_back({sgcl::string("k"), sgcl::string(std::string(65537, 'v'))});
    for (auto q : {mqtt::qos::at_most_once, mqtt::qos::at_least_once, mqtt::qos::exactly_once}) {
        m.qos = q;
        auto r = c.publish(m);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), mqtt::errc::packet_too_large);
    }
    auto own = b.b.publish(m);
    ASSERT_FALSE(own);
    EXPECT_EQ(own.error().code(), mqtt::errc::packet_too_large);
    EXPECT_FALSE(next(c, 300ms));
    EXPECT_TRUE(c.is_connected());
    m.user_properties[0].second = sgcl::string(std::string(65535, 'v'));
    ASSERT_TRUE(c.publish(m));
    auto r = next(c);
    ASSERT_TRUE(r);
    ASSERT_EQ(r->user_properties.size(), 1u);
    EXPECT_EQ(r->user_properties[0].second.size(), 65535u);
    auto long_id = mqtt::client::connect(b.url(), named(std::string(65536, 'i').c_str()));
    ASSERT_FALSE(long_id);
    EXPECT_EQ(long_id.error().code(), mqtt::errc::packet_too_large);
    mqtt::client::options will;
    will.will = mqtt::message(sgcl::string("w"), sgcl::string(std::string(65536, 'p')));
    auto long_will = mqtt::client::connect(b.url(), will);
    ASSERT_FALSE(long_will);
    EXPECT_EQ(long_will.error().code(), mqtt::errc::packet_too_large);
}

// The client's maximum_packet_size (16 MB by default, net-msg 28) holds for
// CONNACK too: one that claims 20 MB is refused at its header, not buffered
// until it comes (or the timeout). The error's code tells the two apart; the
// timeout is past the hang net, which is no measure (RULES, tests under load)
TEST(MqttLimits, ACONNACKPastTheMaximumPacketSize) {
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto fake = async::spawn(claiming_broker(l, uint32_t(20) << 20));
    mqtt::client::options o;
    o.timeout = 60s;
    const auto start = std::chrono::steady_clock::now();
    auto c = mqtt::client::connect(sgcl::string("mqtt://127.0.0.1:" + std::to_string(l.local_endpoint().port())), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), mqtt::errc::packet_too_large);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 30s);
    fake.wait();
    (void)l.close();
}

// --- after the review of the change -------------------------------------------------

// Expired messages queued for an offline session make room before anything
// is dropped: a queue full of them used to refuse every new message until
// the session came back
TEST(MqttLimits, ExpiredMessagesMakeRoom) {
    Broker b([](mqtt::broker& x) { x.max_queued_bytes = size_t(1) << 20; });
    auto off = b.connect(named("exp", false, 60s));
    ASSERT_TRUE(off.subscribe("e/#", mqtt::qos::at_least_once));
    off.close();
    wait_offline(b);
    auto p = b.connect();
    for (int i = 0; i < 2; ++i) {
        mqtt::message brief("e/old", sgcl::string(std::string(400 * 1024, 'o')), mqtt::qos::at_least_once);
        brief.expiry = 1s;
        ASSERT_TRUE(p.publish(brief));
    }
    std::this_thread::sleep_for(1500ms);
    ASSERT_TRUE(p.publish("e/new", sgcl::string(std::string(400 * 1024, 'n')), mqtt::qos::at_least_once));
    auto back = b.connect(named("exp", false, 60s));
    std::string topics;
    for (auto& m : next_n(back, 1, 500ms)) {
        topics += str(m.topic) + " ";
    }
    EXPECT_EQ(topics, "e/new ");
}

// A message in flight when its client went away is sent again at its
// return (§4.4) with what is left of its expiry, counted from its arrival
// (it used to start again whole); one that expired meanwhile goes again too,
// with an expiry of a second: its delivery had begun (§3.3.2.3.3), and its
// client may hold its identifier. Acknowledged, it gives its place of the
// client's receive maximum back
TEST(MqttLimits, AnInFlightMessageIsSentAgainWithWhatIsLeftOfItsExpiry) {
    Broker b;
    auto p = b.connect();
    struct Case {
        const char* id;
        int expiry;      // seconds
        uint32_t most;   // the most left of it 1.5 s later
    };
    for (const Case& k : {Case{"left", 3, 2}, Case{"gone", 1, 1}}) {
        const char* id = k.id;
        const int expiry = k.expiry;
        const uint32_t most = k.most;
        auto connect_raw = [id](Raw& r, bool clean) {
            d::MqttPacket c;
            c.type = d::packet::connect;
            c.clean_start = clean;
            c.client_id = id;
            c.props.session_expiry = 60;
            c.props.receive_maximum = 1;
            r.send(d::mqtt_encode(c, 5));
            return r.next();
        };
        const std::string topic = std::string("x/") + id;
        {
            Raw r(b.port());
            ASSERT_EQ(connect_raw(r, true).type, d::packet::connack);
            d::MqttPacket sub;
            sub.type = d::packet::subscribe;
            sub.id = 1;
            sub.subs.push_back(d::MqttSub{topic, 1});
            r.send(d::mqtt_encode(sub, 5));
            ASSERT_EQ(r.next().type, d::packet::suback);
            mqtt::message m(sgcl::string(topic), "first", mqtt::qos::at_least_once);
            m.expiry = std::chrono::seconds(expiry);
            ASSERT_TRUE(p.publish(m));
            auto got = r.next();
            ASSERT_EQ(got.type, d::packet::publish);
            EXPECT_EQ(got.payload, "first");
            (void)r.c.close();   // no PUBACK: in flight
        }
        std::this_thread::sleep_for(1500ms);
        Raw again(b.port());
        auto ack = connect_raw(again, false);
        ASSERT_EQ(ack.type, d::packet::connack);
        EXPECT_TRUE(ack.session_present);
        auto resent = again.next();
        ASSERT_EQ(resent.type, d::packet::publish) << id;
        EXPECT_EQ(resent.payload, "first");
        EXPECT_TRUE(resent.dup);
        ASSERT_TRUE(resent.props.message_expiry);
        EXPECT_GE(*resent.props.message_expiry, 1u);
        EXPECT_LE(*resent.props.message_expiry, most) << id;
        ASSERT_TRUE(p.publish(sgcl::string(topic), "fresh", mqtt::qos::at_least_once));
        d::MqttPacket puback;
        puback.type = d::packet::puback;
        puback.id = resent.id;
        again.send(d::mqtt_encode(puback, 5));
        auto fresh = again.next();
        ASSERT_EQ(fresh.type, d::packet::publish);
        EXPECT_EQ(fresh.payload, "fresh");
        EXPECT_FALSE(fresh.dup);
    }
}

namespace {
    // A broker that answers a QoS 2 PUBLISH with PUBREC, and the PUBREL
    // with a second PUBREC instead of PUBCOMP
    async::task<> second_pubrec_broker(net::listener l) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        c->set_read_deadline(sgcl::clock::now() + 30s);   // a net for the client's end (RULES, tests under load)
        std::string buf;
        sgcl::vector<byte> block(4096);   // an async read keeps its buffer: a managed one
        for (;;) {
            size_t header = 0, total = 0;
            const int f = d::mqtt_frame(buf, header, total);
            if (f < 0) {
                break;
            }
            if (f > 0 && buf.size() >= total) {
                d::MqttPacket p;
                uint8_t reason = 0;
                if (!d::mqtt_decode(uint8_t(buf[0]), std::string_view(buf).substr(header, total - header), 5, p, reason)) {
                    break;
                }
                buf.erase(0, total);
                d::MqttPacket a;
                if (p.type == d::packet::connect) {
                    a.type = d::packet::connack;
                } else if ((p.type == d::packet::publish && p.qos == 2) || p.type == d::packet::pubrel) {
                    a.type = d::packet::pubrec;
                    a.id = p.id;
                } else {
                    continue;
                }
                if (!co_await c->async_write(d::mqtt_encode(a, 5))) {
                    break;
                }
                continue;
            }
            auto n = co_await c->async_read(block.as_slice());
            if (!n || *n == 0) {
                break;
            }
            buf.append(reinterpret_cast<const char*>(block.data()), *n);
        }
        (void)c->close();
    }
}

// QoS 2's second wait takes PUBCOMP alone: a second PUBREC in its place used
// to complete the publication; now the exchange is broken (protocol_error)
// and its identifier let go of, the session going on
TEST(MqttLimits, ASecondPubrecIsNoPubcomp) {
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto fake = async::spawn(second_pubrec_broker(l));
    mqtt::client::options o;
    o.timeout = 30s;   // a net for the answers that come (RULES, tests under load), not a measure
    o.keep_alive = 0s;
    auto c = mqtt::client::connect(sgcl::string("mqtt://127.0.0.1:" + std::to_string(l.local_endpoint().port())), o);
    ASSERT_TRUE(c) << str(c.error().message());
    auto r = c->publish("t", "x", mqtt::qos::exactly_once);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), mqtt::errc::protocol_error);
    EXPECT_TRUE(c->publish("t", "y"));
    (void)c->close();
    fake.wait();
    (void)l.close();
}

// A SUBSCRIBE the client cannot write (an identifier past the variable byte
// integer: packet_too_large) leaves the session up and lets its packet
// identifier go: in the first form of the fix the 65536th such call found no
// identifier free and looped for ever (on the base, the SUBSCRIBE went out
// malformed and the broker ended the session)
TEST(MqttLimits, AnUnsentSubscribeLetsItsIdentifierGo) {
    Broker b;
    auto c = b.connect();
    mqtt::subscription bad;
    bad.filter = "t";
    bad.identifier = 268435456;
    vector<mqtt::subscription> one{bad};
    for (int i = 0; i < 66000; ++i) {
        auto r = c.subscribe(one);
        ASSERT_FALSE(r);
        ASSERT_EQ(r.error().code(), mqtt::errc::packet_too_large) << i;
    }
    EXPECT_TRUE(c.is_connected());
    EXPECT_TRUE(c.subscribe("t", mqtt::qos::at_least_once));
    EXPECT_TRUE(c.publish("t", "z", mqtt::qos::at_least_once));
    EXPECT_EQ(next_text(c), "z");
}

// A retained message past the quota whose sender cannot be told (QoS 0,
// 3.1.1, a will) is not kept but still goes to the subscribers, as a
// message not retained; a refusal is only what can be reported
TEST(MqttLimits, ARetainedMessageThatCannotBeRefusedIsRoutedNotKept) {
    Broker b([](mqtt::broker& x) { x.max_retained = 1; });
    auto c = b.connect();
    ASSERT_TRUE(c.publish("q/a", "kept", mqtt::qos::at_least_once, true));
    auto watcher = b.connect();
    ASSERT_TRUE(watcher.subscribe("q/b"));
    ASSERT_TRUE(c.publish("q/b", "qos 0", mqtt::qos::at_most_once, true));
    auto m = next(watcher);
    ASSERT_TRUE(m);
    EXPECT_EQ(str(m->text()), "qos 0");
    auto v3 = b.connect_v3();
    ASSERT_TRUE(v3.publish("q/b", "3.1.1", mqtt::qos::at_least_once, true));   // its PUBACK has no reason to tell
    auto m3 = next(watcher);
    ASSERT_TRUE(m3);
    EXPECT_EQ(str(m3->text()), "3.1.1");
    auto refused = c.publish("q/b", "v5", mqtt::qos::at_least_once, true);
    ASSERT_FALSE(refused);
    EXPECT_EQ(mqtt::reason_of(refused.error()), uint8_t(0x97));
    EXPECT_FALSE(next(watcher, 300ms));
    auto late = b.connect();
    ASSERT_TRUE(late.subscribe("q/#"));
    std::set<std::string> kept;
    for (auto& r : next_n(late, 1, 300ms)) {
        kept.insert(str(r.topic));
    }
    EXPECT_EQ(kept, (std::set<std::string>{"q/a"}));
}

// Zero is no limit: subscriptions past the default thousand, and sessions
TEST(MqttLimits, ZeroIsNoLimit) {
    Broker b([](mqtt::broker& x) {
        x.max_subscriptions = 0;
        x.max_sessions = 0;
    });
    auto c = b.connect();
    vector<mqtt::subscription> many;
    for (int i = 0; i < 1100; ++i) {
        mqtt::subscription s;
        s.filter = sgcl::string("f/" + std::to_string(i));
        many.push_back(s);
    }
    auto r = c.subscribe(many);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size(), 1100u);
    auto p = b.connect();
    ASSERT_TRUE(p.publish("f/1099", "last", mqtt::qos::at_least_once));
    EXPECT_EQ(next_text(c), "last");
    for (int i = 0; i < 20; ++i) {
        auto s = b.connect(named(("s" + std::to_string(i)).c_str(), false, 60s));
        ASSERT_TRUE(s);
        s.close();
    }
}

// A SUBSCRIBE's filters found by an index of the session's subscriptions,
// not by a walk of them for each filter, and the broker's lock taken only
// for a share's new member: a packet of n new filters (shares among them,
// no limit of subscriptions) and the UNSUBSCRIBE of them handled in time
// linear in n (each was n x the session's subscriptions, the broker's lock
// taken for every share's filter)
TEST(MqttLimits, ASubscribeOfManyFiltersInLinearTime) {
    Broker b([](mqtt::broker& x) {
        x.max_subscriptions = 0;
        x.maximum_packet_size = 8u << 20;
    });
    Raw r(b.port());
    r.send(connect_bytes("many-filters"));
    ASSERT_EQ(r.next().type, d::packet::connack);
    struct Packets {
        std::string subscribe;
        std::string unsubscribe;
        size_t n = 0;
    };
    auto packets = [](size_t n) {
        d::MqttPacket sub;
        sub.type = d::packet::subscribe;
        sub.id = 1;
        d::MqttPacket un;
        un.type = d::packet::unsubscribe;
        un.id = 2;
        for (size_t i = 0; i < n; ++i) {
            const std::string f = (i % 4 == 0 ? "$share/g/f/" : "f/") + std::to_string(i);
            sub.subs.push_back(d::MqttSub{f, 0});
            un.filters.push_back(f);
        }
        return Packets{d::mqtt_encode(sub, 5), d::mqtt_encode(un, 5), n};
    };
    // n subscribed, then let go of: the session as it was before the next round
    auto round = [&r](const Packets& p) {
        r.c.set_read_deadline(sgcl::clock::now() + 60s);
        if (!r.c.write(bytes_of(p.subscribe))) {
            return false;
        }
        auto ack = r.next();
        if (ack.type != d::packet::suback || ack.reasons.size() != p.n) {
            return false;
        }
        if (!r.c.write(bytes_of(p.unsubscribe))) {
            return false;
        }
        auto unack = r.next();
        return unack.type == d::packet::unsuback && unack.reasons.size() == p.n && unack.reasons.back() == 0x00;
    };
    ASSERT_TRUE(round(packets(1000)));
    EXPECT_LINEAR(packets, round, linearity::Options{.n = 2048, .max_n = size_t(1) << 16});
    // a filter twice in one packet: one subscription, its options the later's
    d::MqttPacket twice;
    twice.type = d::packet::subscribe;
    twice.id = 3;
    twice.subs = {d::MqttSub{"$share/g/x", 0}, d::MqttSub{"$share/g/x", 1}, d::MqttSub{"y", 0}};
    r.send(d::mqtt_encode(twice, 5));
    auto ack = r.next();
    ASSERT_EQ(ack.type, d::packet::suback);
    EXPECT_EQ(ack.reasons, (std::vector<uint8_t>{0, 1, 0}));
    d::MqttPacket un;
    un.type = d::packet::unsubscribe;
    un.id = 4;
    un.filters = {"$share/g/x", "y", "$share/g/x"};
    r.send(d::mqtt_encode(un, 5));
    auto unack = r.next();
    ASSERT_EQ(unack.type, d::packet::unsuback);
    EXPECT_EQ(unack.reasons, (std::vector<uint8_t>{0x00, 0x00, 0x11}));   // the second: gone with the first
}
