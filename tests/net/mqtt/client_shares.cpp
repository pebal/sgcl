//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::mqtt::broker's shares of one client in the stores its requests fill
// (DESIGN 1248, 1314; RULES §5 "The group rules", DESIGN 1040): the retained
// messages (and as much of max_retained_bytes) and the sessions. Two shares:
// by the authenticated user (max_retained_per_client,
// max_sessions_per_client, 1000 each by default, counted only where
// authenticate is set, the user name as sent) and by the peer address
// (max_retained_per_address, max_sessions_per_address, 0 by default: none;
// the address as max_connections_per_address reads it, DESIGN 1102: an
// IPv4-mapped one as its IPv4 address, a Unix socket's peer in none); both
// apply where both are set. Two addresses are named through a listener of
// the PROXY protocol (the loopback has no 127.0.0.2), whose connections'
// address is the header's source; the packets of those connections are
// written here.
#include <tests/net/mqtt/helpers.h>
#include <tests/common/temp_dir.h>
#include <src/net/mqtt/broker_state.h>
#include <src/net/mqtt/detail/codec.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>

#include <tests/common/memory_meter.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::mqtt::detail {
    // The tests' reading of the broker's state (a friend of broker)
    struct BrokerAccess {
        static size_t clients(const broker& b) {
            std::lock_guard g(b._impl->lock);
            return b._impl->clients.size();
        }

        static size_t retained(const broker& b) {
            std::lock_guard g(b._impl->lock);
            return b._impl->retained.size();
        }

        // How many of the sessions and retained messages that count in a
        // client's share keep a key of their own instead of their row's
        // (the string's characters where the row's are not), and how many
        // count at all
        static std::pair<size_t, size_t> keys_apart(const broker& b) {
            std::lock_guard g(b._impl->lock);
            size_t apart = 0, counted = 0;
            auto check = [&](const string& client) {
                if (client.empty()) {
                    return;
                }
                ++counted;
                auto row = b._impl->clients.find(client);
                apart += row == b._impl->clients.end() || row->first.as_string_view().data() != client.as_string_view().data() ? 1 : 0;
            };
            for (auto& [id, s] : b._impl->sessions) {
                std::lock_guard sg(s->lock);
                check(s->client.user);
                check(s->client.address);
            }
            for (auto& [t, r] : b._impl->retained) {
                check(r.client.user);
                check(r.client.address);
            }
            return {apart, counted};
        }
    };
}

using namespace mqtt_test;
namespace md = sgcl::net::mqtt::detail;

namespace {
    // A client of MQTT 5 whose packets are written here, over any connection
    // (a proxied one names its address); each answer awaited within a net of
    // 30 s (RULES §7, tests under load: a net, not a measure)
    struct Raw {
        net::connection c;
        std::string in;
        uint16_t next_id = 1;
        std::string user;   // the CONNECT's user name; empty: none sent

        bool send(const std::string& bytes) {
            return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        }

        // The next packet, or nullopt at the connection's end
        optional<md::MqttPacket> receive() {
            c.set_read_deadline(sgcl::clock::now() + 30s);
            for (;;) {
                size_t header = 0, total = 0;
                if (md::mqtt_frame(in, header, total) > 0 && in.size() >= total) {
                    md::MqttPacket p;
                    uint8_t reason = 0;
                    const bool ok = md::mqtt_decode(uint8_t(in[0]), std::string_view(in).substr(header, total - header), 5, p, reason);
                    in.erase(0, total);
                    if (!ok) {
                        return nullopt;
                    }
                    return p;
                }
                char buf[4096];
                auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
                if (!n || *n == 0) {
                    return nullopt;
                }
                in.append(buf, *n);
            }
        }

        // The CONNACK's reason code; -1 at the connection's end
        int connect(const std::string& id, bool clean = true, uint32_t expiry = 0, optional<md::MqttPacket> will = nullopt) {
            md::MqttPacket p;
            p.type = md::packet::connect;
            p.level = 5;
            p.clean_start = clean;
            p.keep_alive = 60;
            p.client_id = id;
            if (!user.empty()) {
                p.has_user = true;
                p.user = user;
            }
            if (expiry) {
                p.props.session_expiry = expiry;
            }
            if (will) {
                p.has_will = true;
                p.will_topic = will->topic;
                p.will_payload = std::string(will->payload);
                p.will_retain = will->retain;
                p.will_qos = will->qos;
            }
            if (!send(md::mqtt_encode(p, 5))) {
                return -1;
            }
            auto a = receive();
            return a && a->type == md::packet::connack ? a->reason : -1;
        }

        // A retained PUBLISH at QoS 1: the PUBACK's reason code; -1 at the end
        int retain(const std::string& topic, std::string_view payload) {
            md::MqttPacket p;
            p.type = md::packet::publish;
            p.qos = 1;
            p.retain = true;
            p.topic = topic;
            p.payload = payload;
            p.id = next_id++;
            if (!send(md::mqtt_encode(p, 5))) {
                return -1;
            }
            auto a = receive();
            return a && a->type == md::packet::puback ? a->reason : -1;
        }

        void close() {
            (void)c.close();
        }
    };

    // A connection through the PROXY protocol naming the source address
    Raw from(const net::listener& l, const char* source) {
        net::proxy_protocol::header h;
        h.source = net::endpoint(net::ip_address(source), 51000);
        h.destination = net::endpoint(net::ip_address(source).is_v4() ? "192.0.2.200:1883" : "[2001:db8::200]:1883");
        auto c = net::proxy_protocol::connect(l.local_endpoint().to_string(), h);
        EXPECT_TRUE(c) << c.error().message().as_string_view();
        return Raw{c ? *c : net::connection()};
    }

    // The broker serving a listener of the PROXY protocol for as long as the
    // object lives
    struct Proxied {
        mqtt::broker b;
        net::listener l;
        async::task<expected<void, io::error>> serving;

        explicit Proxied(const mqtt::broker& broker)
        : b(broker)
        , l(net::proxy_protocol::listen("127.0.0.1:0").value()) {
            serving = async::spawn(b.async_serve(l));
        }

        ~Proxied() {
            b.close();
            (void)serving.wait();
        }

        Raw client(const char* source, const char* user = "") const {
            Raw r = from(l, source);
            r.user = user;
            return r;
        }
    };
}

// ---- retained messages (max_retained_per_client, max_retained_per_address)

// The defaults (DESIGN 1314): a user's share a tenth of max_retained, as
// http's uploads and the idempotency store have it, counted only with
// authenticate; an address's share none
TEST(MqttClientShares, RetainedShareDefault) {
    mqtt::broker b;
    EXPECT_EQ(b.max_retained_per_client, 1000u);
    EXPECT_EQ(b.max_retained_per_address, 0u);
    EXPECT_EQ(b.max_retained, 10000u);
}

// One address fills its share (max_retained_per_address): its next retained message is refused PUBACK
// 0x97, as one past max_retained, and another client's is still kept. The
// boundary (the second taken, the third refused); a topic of its own replaced
// in place at its share; one it clears gives its place back; one another
// client replaces moves to that client's count
TEST(MqttClientShares, RetainedOneClientAtItsShareAnotherServed) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained_per_address = 2;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    Raw b = s.client("192.0.2.2");
    ASSERT_EQ(a.connect("a"), 0);
    ASSERT_EQ(b.connect("b"), 0);
    EXPECT_EQ(a.retain("r/a1", "1"), 0);
    EXPECT_EQ(a.retain("r/a2", "2"), 0);      // the last one its share takes
    EXPECT_EQ(a.retain("r/a3", "3"), 0x97);   // past it (before: 0, kept)
    EXPECT_EQ(b.retain("r/b1", "4"), 0);      // another client served
    EXPECT_EQ(a.retain("r/a1", "1b"), 0);     // its own topic: replaced, nothing more held
    EXPECT_EQ(a.retain("r/a2", ""), 0);       // cleared: its place back
    EXPECT_EQ(a.retain("r/a3", "3"), 0);
    EXPECT_EQ(a.retain("r/a4", "5"), 0x97);
    EXPECT_EQ(b.retain("r/a1", "6"), 0);      // another client's now: a's place back, b's count up
    EXPECT_EQ(a.retain("r/a4", "5"), 0);
    EXPECT_EQ(b.retain("r/b2", "7"), 0x97);   // b holds r/b1 and r/a1
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 2u);
    a.close();
    b.close();
}

// An address's share of 1000 (as the user's default) at its boundary: one
// address's 1000th retained message kept, its 1001st refused, another
// address's kept
TEST(MqttClientShares, RetainedDefaultShareAtItsBoundary) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained_per_address = 1000;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    ASSERT_EQ(a.connect("a"), 0);
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << i;
    }
    EXPECT_EQ(a.retain("r/1000", "x"), 0x97);
    Raw b = s.client("192.0.2.2");
    ASSERT_EQ(b.connect("b"), 0);
    EXPECT_EQ(b.retain("r/b", "x"), 0);
    a.close();
    b.close();
}

// The bytes: a client holds as much of max_retained_bytes as its share of
// max_retained (max_retained_bytes x the share / max_retained): 10 messages
// and 10000 bytes, a share of 2, so 2000 bytes a client; 1000 bytes and
// 10000 messages, a share of 1000, 100 bytes (no quotient rounded to zero)
TEST(MqttClientShares, RetainedBytesShare) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained = 10;
    cfg.max_retained_bytes = 10000;
    cfg.max_retained_per_address = 2;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    Raw b = s.client("192.0.2.2");
    ASSERT_EQ(a.connect("a"), 0);
    ASSERT_EQ(b.connect("b"), 0);
    const std::string big(1500, 'x');
    EXPECT_EQ(a.retain("r/a1", big), 0);
    EXPECT_EQ(a.retain("r/a2", std::string(600, 'y')), 0x97);   // 1500 + 600 and what each entry costs: past 2000
    EXPECT_EQ(a.retain("r/a2", "small"), 0);                     // within it
    EXPECT_EQ(b.retain("r/b1", big), 0);                         // another client's bytes apart
    a.close();
    b.close();
    mqtt::broker few;
    few.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    few.max_retained_bytes = 1000;
    few.max_retained_per_address = 1000;
    Proxied t(few);
    Raw c = t.client("192.0.2.1");
    ASSERT_EQ(c.connect("c"), 0);
    EXPECT_EQ(c.retain("r/c1", "x"), 0);                         // within 100 bytes
    EXPECT_EQ(c.retain("r/c2", std::string(200, 'x')), 0x97);   // past them
    c.close();
}

// Zero is no share: a client takes the whole store
TEST(MqttClientShares, RetainedZeroIsNoShare) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained = 5;
    cfg.max_retained_per_address = 0;
    cfg.max_sessions_per_address = 0;   // the table of clients then holds nothing
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    ASSERT_EQ(a.connect("a"), 0);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << i;
    }
    EXPECT_EQ(a.retain("r/5", "x"), 0x97);   // max_retained alone
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 0u);
    a.close();
}

// A share at or past max_retained leaves the bound alone to refuse: nothing
// counted
TEST(MqttClientShares, RetainedShareAtTheBoundIsTheBound) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained = 3;
    cfg.max_retained_per_address = 3;   // the sessions' share by address none: the table of clients then holds nothing
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    ASSERT_EQ(a.connect("a"), 0);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << i;
    }
    EXPECT_EQ(a.retain("r/3", "x"), 0x97);
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 0u);
    a.close();
}

// The client's forms. An IPv4-mapped address is its IPv4 address: one
// share for 192.0.2.1 and ::ffff:192.0.2.1; an IPv6 address a client of its
// own
TEST(MqttClientShares, RetainedAnIpv4MappedAddressIsItsIpv4Address) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained_per_address = 1;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    Raw m = s.client("::ffff:192.0.2.1");
    Raw v6 = s.client("2001:db8::1");
    ASSERT_EQ(a.connect("a"), 0);
    ASSERT_EQ(m.connect("m"), 0);
    ASSERT_EQ(v6.connect("v6"), 0);
    EXPECT_EQ(a.retain("r/a", "x"), 0);
    EXPECT_EQ(m.retain("r/m", "x"), 0x97);   // the same client
    EXPECT_EQ(v6.retain("r/v6", "x"), 0);
    a.close();
    m.close();
    v6.close();
}

// With authenticate set the client is the authenticated user, whatever its
// address: two users of 127.0.0.1 hold a share each, and one user's two
// connections one share
TEST(MqttClientShares, RetainedTheClientIsTheAuthenticatedUser) {
    Broker b([](mqtt::broker& x) {
        x.authenticate = [](const sgcl::string&, const sgcl::string&, string_view) { return true; };
        x.max_retained_per_client = 1;
    });
    mqtt::client::options ann;
    ann.user = sgcl::string("ann");
    mqtt::client::options bob;
    bob.user = sgcl::string("bob");
    auto a1 = b.connect(ann);
    auto a2 = b.connect(ann);
    auto b1 = b.connect(bob);
    ASSERT_TRUE(a1.publish("r/a1", "x", mqtt::qos::at_least_once, true));
    auto past = a2.publish("r/a2", "x", mqtt::qos::at_least_once, true);
    ASSERT_FALSE(past);
    EXPECT_EQ(mqtt::reason_of(past.error()), uint8_t(0x97));
    EXPECT_TRUE(b1.publish("r/b1", "x", mqtt::qos::at_least_once, true));
    (void)a1.close();
    (void)a2.close();
    (void)b1.close();
}

// A Unix socket's peer counts in no client (DESIGN 1102's reading of an
// address): its messages bounded by max_retained alone
TEST(MqttClientShares, RetainedAUnixSocketsPeerCountsInNone) {
    auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());
    const sgcl::string path = io::path::join(*dir, "s");
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained_per_address = 1;
    mqtt::broker served = cfg;
    auto serving = async::spawn(served.async_serve(*l));
    {
        auto c = net::unix_domain::connect(path);
        ASSERT_TRUE(c);
        Raw a{*c};
        ASSERT_EQ(a.connect("a"), 0);
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << i;
        }
        EXPECT_EQ(md::BrokerAccess::clients(served), 0u);
        a.close();
    }
    served.close();
    (void)serving.wait();
}

// broker::publish counts in no client's share: the program fills the store
// to max_retained
TEST(MqttClientShares, RetainedTheProgramsPublishCountsInNone) {
    Broker b([](mqtt::broker& x) {
        x.max_retained = 5;
        x.max_retained_per_address = 1;
    });
    for (int i = 0; i < 5; ++i) {
        EXPECT_TRUE(b.b.publish(mqtt::message(sgcl::string("r/" + std::to_string(i)), "x", mqtt::qos::at_most_once, true))) << i;
    }
    EXPECT_EQ(md::BrokerAccess::clients(b.b), 0u);
}

// A will's retained message counts for its connection's client: with a share
// of 1 taken, the will of a connection that ends without DISCONNECT is not
// kept (it goes to the subscribers there are); once the share is free, it is
// kept, in that client's share
TEST(MqttClientShares, RetainedAWillCountsForItsClient) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained_per_address = 1;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    ASSERT_EQ(a.connect("a"), 0);
    ASSERT_EQ(a.retain("r/held", "x"), 0);
    md::MqttPacket will;
    will.topic = "w/a";
    will.payload = "gone";
    will.retain = true;
    {
        Raw w = s.client("192.0.2.1");
        ASSERT_EQ(w.connect("w1", true, 0, will), 0);
        w.close();   // without DISCONNECT: the will published
    }
    // its end seen (the will is routed before the connection's places go)
    ASSERT_TRUE(test_wait::eventually([&] { return s.b.connections() == 1; }));
    EXPECT_EQ(md::BrokerAccess::retained(s.b), 1u);   // r/held alone: the will not kept (before: kept)
    EXPECT_EQ(a.retain("r/held", ""), 0);             // the share free again
    {
        Raw w = s.client("192.0.2.1");
        ASSERT_EQ(w.connect("w2", true, 0, will), 0);
        w.close();
    }
    ASSERT_TRUE(test_wait::eventually([&] { return s.b.connections() == 1; }));
    EXPECT_EQ(md::BrokerAccess::retained(s.b), 1u);   // the will kept
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 1u);    // in 192.0.2.1's share
    EXPECT_EQ(a.retain("r/again", "x"), 0x97);         // which it fills
    Raw late = s.client("192.0.2.8");
    ASSERT_EQ(late.connect("late"), 0);
    md::MqttPacket sub;
    sub.type = md::packet::subscribe;
    sub.id = 1;
    md::MqttSub f;
    f.filter = "w/a";
    sub.subs.push_back(f);
    ASSERT_TRUE(late.send(md::mqtt_encode(sub, 5)));
    auto ack = late.receive();
    ASSERT_TRUE(ack && ack->type == md::packet::suback);
    auto kept = late.receive();
    ASSERT_TRUE(kept && kept->type == md::packet::publish);
    EXPECT_TRUE(kept->retain);
    EXPECT_EQ(kept->payload, "gone");
    a.close();
    late.close();
}

// An expired retained message gives its place back: a client at its share
// whose message expired retains a new one
TEST(MqttClientShares, RetainedAnExpiredMessageGivesItsPlaceBack) {
    Broker b([](mqtt::broker& x) { x.max_retained_per_address = 1; });
    auto c = b.connect();
    mqtt::message m(sgcl::string("r/short"), "x", mqtt::qos::at_least_once, true);
    m.expiry = 1s;   // the Message Expiry Interval: kept a second from its arrival
    ASSERT_TRUE(c.publish(m));
    auto refused = c.publish("r/other", "y", mqtt::qos::at_least_once, true);
    ASSERT_FALSE(refused);
    EXPECT_EQ(mqtt::reason_of(refused.error()), uint8_t(0x97));
    // once it expired (its expiry counts from its arrival), the place is back
    EXPECT_TRUE(test_wait::eventually([&] { return bool(c.publish("r/other", "y", mqtt::qos::at_least_once, true)); }));
    (void)c.close();
}

// The table of the clients holds a row only while a client holds something
// (RULES §14 point 20): 2000 addresses each retain a message and clear it,
// and the table is empty again; with the messages kept it holds a row a client
TEST(MqttClientShares, RetainedTheTableDoesNotGrowWithClientsThatLeft) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_retained_per_address = 1000;
    Proxied s(cfg);
    for (int i = 0; i < 2000; ++i) {
        const std::string addr = "10.0." + std::to_string(i / 250) + "." + std::to_string(i % 250 + 1);
        Raw c = s.client(addr.c_str());
        ASSERT_EQ(c.connect("c" + std::to_string(i)), 0) << i;
        ASSERT_EQ(c.retain("r/" + std::to_string(i), "x"), 0) << i;
        ASSERT_EQ(c.retain("r/" + std::to_string(i), ""), 0) << i;
        c.close();
    }
    // the sessions (no expiry) end with their connections, in the broker's time
    EXPECT_TRUE(test_wait::eventually([&] { return md::BrokerAccess::clients(s.b) == 0; }));
    for (int i = 0; i < 100; ++i) {
        const std::string addr = "10.1.0." + std::to_string(i + 1);
        Raw c = s.client(addr.c_str());
        ASSERT_EQ(c.connect("k" + std::to_string(i)), 0) << i;
        ASSERT_EQ(c.retain("k/" + std::to_string(i), "x"), 0) << i;
        c.close();
    }
    EXPECT_TRUE(test_wait::eventually([&] { return md::BrokerAccess::clients(s.b) == 100; }));
}

// ---- sessions (max_sessions_per_client, max_sessions_per_address)

// The defaults (DESIGN 1314): a user's share a tenth of max_sessions,
// counted only with authenticate; an address's share none
TEST(MqttClientShares, SessionShareDefault) {
    mqtt::broker b;
    EXPECT_EQ(b.max_sessions_per_client, 1000u);
    EXPECT_EQ(b.max_sessions_per_address, 0u);
    EXPECT_EQ(b.max_sessions, 10000u);
}

// One address fills its share (max_sessions_per_address) with sessions kept offline (clean start off,
// an expiry of an hour): a CONNECT of a new one is refused 0x97, as past
// max_sessions, and another client's is taken. The boundary (the second
// taken, the third refused); a session of its own resumed or replaced by a
// clean start costs nothing more
TEST(MqttClientShares, SessionsOneClientAtItsShareAnotherServed) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_sessions_per_address = 2;
    Proxied s(cfg);
    for (const char* id : {"s1", "s2"}) {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect(id, false, 3600), 0) << id;
        a.close();   // offline, kept for its hour
    }
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("s3", false, 3600), 0x97);   // past its share (before: 0)
    }
    {
        Raw b = s.client("192.0.2.2");
        EXPECT_EQ(b.connect("b1", false, 3600), 0);      // another client served
        b.close();
    }
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("s1", false, 3600), 0);      // resumed: nothing more held
        a.close();
    }
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("s2", true, 3600), 0);       // replaced by a clean start: its own place
        a.close();
    }
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 2u);
}

// An offline session counts until it expires, then its place is back; one
// without an expiry leaves with its connection
TEST(MqttClientShares, SessionsAnEndedSessionGivesItsPlaceBack) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_sessions_per_address = 1;
    Proxied s(cfg);
    {
        Raw a = s.client("192.0.2.1");
        ASSERT_EQ(a.connect("short", false, 1), 0);   // kept a second after its connection
        a.close();
    }
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("next", false, 1), 0x97);
    }
    EXPECT_TRUE(test_wait::eventually([&] {
        Raw a = s.client("192.0.2.1");
        const int r = a.connect("next", true, 0);
        a.close();
        return r == 0;
    }));
    // no expiry: the session ends with its connection
    ASSERT_TRUE(test_wait::eventually([&] { return md::BrokerAccess::clients(s.b) == 0; }));
    Raw held = s.client("192.0.2.1");
    ASSERT_EQ(held.connect("held", true, 0), 0);
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("other", true, 0), 0x97);   // while held is online
    }
    held.close();
    EXPECT_TRUE(test_wait::eventually([&] {
        Raw a = s.client("192.0.2.1");
        const int r = a.connect("other", true, 0);
        a.close();
        return r == 0;
    }));
}

// A session another client replaces by a clean start moves to that client's
// count: the first's place back, the second's taken
TEST(MqttClientShares, SessionsAReplacedSessionMovesToItsNewClient) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_sessions_per_address = 1;
    Proxied s(cfg);
    {
        Raw a = s.client("192.0.2.1");
        ASSERT_EQ(a.connect("shared", false, 3600), 0);
        a.close();
    }
    {
        Raw b = s.client("192.0.2.2");
        ASSERT_EQ(b.connect("shared", true, 3600), 0);   // the same id, a clean start: a new session of 192.0.2.2's
        b.close();
    }
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("mine", false, 3600), 0);    // 192.0.2.1's place back
        a.close();
    }
    {
        Raw b = s.client("192.0.2.2");
        EXPECT_EQ(b.connect("more", false, 3600), 0x97);   // 192.0.2.2 holds "shared"
    }
}

// An address's share of 1000 (as the user's default) at its boundary: one
// address's 1000th session taken, its 1001st refused, another address's
// taken
TEST(MqttClientShares, SessionsDefaultShareAtItsBoundary) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_sessions_per_address = 1000;
    Proxied s(cfg);
    for (int i = 0; i < 1000; ++i) {
        Raw a = s.client("192.0.2.1");
        ASSERT_EQ(a.connect("s" + std::to_string(i), false, 3600), 0) << i;
        a.close();
    }
    {
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("s1000", false, 3600), 0x97);
    }
    Raw b = s.client("192.0.2.2");
    EXPECT_EQ(b.connect("b", false, 3600), 0);
    b.close();
}

// Zero is no share; a share at or past max_sessions is the bound alone
TEST(MqttClientShares, SessionsZeroIsNoShare) {
    for (size_t share : {size_t(0), size_t(3)}) {
        mqtt::broker cfg;
        cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
        cfg.max_sessions = 3;
        cfg.max_sessions_per_address = share;
        Proxied s(cfg);
        for (int i = 0; i < 3; ++i) {
            Raw a = s.client("192.0.2.1");
            EXPECT_EQ(a.connect("s" + std::to_string(i), false, 3600), 0) << share << ' ' << i;
            a.close();
        }
        Raw a = s.client("192.0.2.1");
        EXPECT_EQ(a.connect("s3", false, 3600), 0x97) << share;   // max_sessions alone
        EXPECT_EQ(md::BrokerAccess::clients(s.b), 0u);
    }
}

// The client's forms: the authenticated user where authenticate is set (two
// users of 127.0.0.1 a share each), an IPv4-mapped address its IPv4 address,
// a Unix socket's peer none
TEST(MqttClientShares, SessionsTheClientsForms) {
    {
        Broker b([](mqtt::broker& x) {
            x.authenticate = [](const sgcl::string&, const sgcl::string&, string_view) { return true; };
            x.max_sessions_per_client = 1;
        });
        mqtt::client::options ann;
        ann.user = sgcl::string("ann");
        ann.client_id = sgcl::string("ann1");
        auto a1 = b.connect(ann);
        ann.client_id = sgcl::string("ann2");
        auto a2 = mqtt::client::connect(b.url(), ann);
        ASSERT_FALSE(a2);
        EXPECT_EQ(mqtt::reason_of(a2.error()), uint8_t(0x97));
        mqtt::client::options bob;
        bob.user = sgcl::string("bob");
        bob.client_id = sgcl::string("bob1");
        auto b1 = b.connect(bob);
        (void)a1.close();
        (void)b1.close();
    }
    {
        mqtt::broker cfg;
        cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
        cfg.max_sessions_per_address = 1;
        Proxied s(cfg);
        Raw a = s.client("192.0.2.1");
        ASSERT_EQ(a.connect("v4", false, 3600), 0);
        Raw m = s.client("::ffff:192.0.2.1");
        EXPECT_EQ(m.connect("mapped", false, 3600), 0x97);   // the same client
        Raw v6 = s.client("2001:db8::1");
        EXPECT_EQ(v6.connect("v6", false, 3600), 0);
        a.close();
        v6.close();
    }
    {
        auto dir = io::make_temp_dir("/tmp", "u");
        ASSERT_TRUE(dir);
        auto removed = sgcl_test::TempDir::adopt(dir->str());
        const sgcl::string path = io::path::join(*dir, "s");
        auto l = net::unix_domain::listen(path);
        ASSERT_TRUE(l) << l.error().message().as_string_view();
        mqtt::broker cfg;
        cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
        cfg.max_sessions_per_address = 1;
        mqtt::broker served = cfg;
        auto serving = async::spawn(served.async_serve(*l));
        for (int i = 0; i < 3; ++i) {
            auto c = net::unix_domain::connect(path);
            ASSERT_TRUE(c);
            Raw a{*c};
            EXPECT_EQ(a.connect("u" + std::to_string(i), false, 3600), 0) << i;
            a.close();
        }
        EXPECT_EQ(md::BrokerAccess::clients(served), 0u);
        served.close();
        (void)serving.wait();
    }
}

// The table of the clients holds a row only while a client holds something
// (RULES §14 point 20): 2000 addresses each with a session that ends with
// its connection, and the table is empty again
TEST(MqttClientShares, SessionsTheTableDoesNotGrowWithClientsThatLeft) {
    mqtt::broker cfg;
    cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
    cfg.max_sessions_per_address = 1000;
    Proxied s(cfg);
    for (int i = 0; i < 2000; ++i) {
        const std::string addr = "10.0." + std::to_string(i / 250) + "." + std::to_string(i % 250 + 1);
        Raw c = s.client(addr.c_str());
        ASSERT_EQ(c.connect("c" + std::to_string(i), true, 0), 0) << i;
        c.close();
    }
    EXPECT_TRUE(test_wait::eventually([&] { return md::BrokerAccess::clients(s.b) == 0; }));
}

// ---- the two shares together (DESIGN 1314)

namespace {
    // A broker that lets every user in
    mqtt::broker authenticating() {
        mqtt::broker cfg;
        cfg.authenticate = [](const sgcl::string&, const sgcl::string&, string_view) { return true; };
        return cfg;
    }
}

// Without authenticate and with the defaults nothing is shared: one peer
// fills the whole store, sessions and retained messages, up to the caps
// (before DESIGN 1314: refused at a tenth of them), and the table of the
// clients holds nothing; max_*_per_client set without authenticate counts
// nothing either
TEST(MqttClientShares, NoAuthenticateTheDefaultsShareNothing) {
    for (size_t per_client : {size_t(1000), size_t(1)}) {
        mqtt::broker cfg;
        cfg.allow_anonymous = true;   // open: a test of the shares by address, not of who connects (DESIGN 1465)
        cfg.max_sessions = 20;
        cfg.max_retained = 20;
        cfg.max_sessions_per_client = per_client;
        cfg.max_retained_per_client = per_client;
        Proxied s(cfg);
        Raw a = s.client("192.0.2.1");
        ASSERT_EQ(a.connect("a"), 0);
        for (int i = 0; i < 20; ++i) {
            EXPECT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << per_client << ' ' << i;
        }
        EXPECT_EQ(a.retain("r/20", "x"), 0x97) << per_client;   // max_retained alone
        for (int i = 1; i < 20; ++i) {
            Raw k = s.client("192.0.2.1");
            EXPECT_EQ(k.connect("k" + std::to_string(i), false, 3600), 0) << per_client << ' ' << i;
            k.close();
        }
        Raw past = s.client("192.0.2.1");
        EXPECT_EQ(past.connect("k20", false, 3600), 0x97) << per_client;   // max_sessions alone
        EXPECT_EQ(md::BrokerAccess::clients(s.b), 0u);
        a.close();
    }
}

// With authenticate and the defaults the user's share holds at its boundary:
// one user's 1000th retained message and session taken, its 1001st refused,
// another user's taken; the address (the same for both) holds no share
TEST(MqttClientShares, AuthenticateTheDefaultUserShareAtItsBoundary) {
    Proxied s(authenticating());
    Raw a = s.client("192.0.2.1", "ann");
    ASSERT_EQ(a.connect("a", false, 3600), 0);
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << i;
    }
    EXPECT_EQ(a.retain("r/1000", "x"), 0x97);
    for (int i = 1; i < 1000; ++i) {
        Raw k = s.client("192.0.2.1", "ann");
        ASSERT_EQ(k.connect("a" + std::to_string(i), false, 3600), 0) << i;
        k.close();
    }
    {
        Raw k = s.client("192.0.2.1", "ann");
        EXPECT_EQ(k.connect("a1000", false, 3600), 0x97);
    }
    Raw b = s.client("192.0.2.1", "bob");
    ASSERT_EQ(b.connect("b", false, 3600), 0);
    EXPECT_EQ(b.retain("r/b", "x"), 0);
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 2u);   // ann's row and bob's
    a.close();
    b.close();
}

// The user's share at zero with authenticate: none, a user takes the store
TEST(MqttClientShares, AuthenticateTheUserShareAtZero) {
    mqtt::broker cfg = authenticating();
    cfg.max_retained = 5;
    cfg.max_retained_per_client = 0;
    cfg.max_sessions_per_client = 0;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1", "ann");
    ASSERT_EQ(a.connect("a"), 0);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(a.retain("r/" + std::to_string(i), "x"), 0) << i;
    }
    EXPECT_EQ(a.retain("r/5", "x"), 0x97);   // max_retained alone
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 0u);
    a.close();
}

// Every client that sends no user name is one user: two anonymous peers of
// two addresses share one share
TEST(MqttClientShares, AuthenticateTheClientsWithoutANameAreOneUser) {
    mqtt::broker cfg = authenticating();
    cfg.max_retained_per_client = 1;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1");
    Raw b = s.client("192.0.2.2");
    ASSERT_EQ(a.connect("a"), 0);
    ASSERT_EQ(b.connect("b"), 0);
    EXPECT_EQ(a.retain("r/a", "x"), 0);
    EXPECT_EQ(b.retain("r/b", "x"), 0x97);
    a.close();
    b.close();
}

// Both shares at once, the smaller wins whichever it is. A user's share of
// 3 beside an address's of 2: ann's third retained message and session from
// 192.0.2.1 refused (the address's), from 192.0.2.2 taken (ann's third), her
// fourth from 192.0.2.3 refused (her own); an address's share of 3 beside a
// user's of 2: ann's third from one address refused (hers), bob's from that
// address taken, the address's fourth refused
TEST(MqttClientShares, BothSharesTheSmallerWins) {
    {
        mqtt::broker cfg = authenticating();
        cfg.max_retained_per_client = 3;
        cfg.max_retained_per_address = 2;
        cfg.max_sessions_per_client = 3;
        cfg.max_sessions_per_address = 2;
        Proxied s(cfg);
        Raw a1 = s.client("192.0.2.1", "ann");
        ASSERT_EQ(a1.connect("a1", false, 3600), 0);
        EXPECT_EQ(a1.retain("r/1", "x"), 0);
        EXPECT_EQ(a1.retain("r/2", "x"), 0);
        EXPECT_EQ(a1.retain("r/3", "x"), 0x97);   // the address's 2
        Raw a2 = s.client("192.0.2.1", "ann");
        ASSERT_EQ(a2.connect("a2", false, 3600), 0);
        {
            Raw a3 = s.client("192.0.2.1", "ann");
            EXPECT_EQ(a3.connect("a3", false, 3600), 0x97);   // the address's 2
        }
        Raw b1 = s.client("192.0.2.2", "ann");
        ASSERT_EQ(b1.connect("b1", false, 3600), 0);   // ann's third session
        EXPECT_EQ(b1.retain("r/3", "x"), 0);           // ann's third message
        {
            Raw c1 = s.client("192.0.2.3", "ann");
            EXPECT_EQ(c1.connect("c1", false, 3600), 0x97);   // ann's 3
        }
        EXPECT_EQ(b1.retain("r/4", "x"), 0x97);   // ann's 3
        EXPECT_EQ(md::BrokerAccess::clients(s.b), 3u);   // ann, 192.0.2.1, 192.0.2.2
        a1.close();
        a2.close();
        b1.close();
    }
    {
        mqtt::broker cfg = authenticating();
        cfg.max_retained_per_client = 2;
        cfg.max_retained_per_address = 3;
        Proxied s(cfg);
        Raw a = s.client("192.0.2.1", "ann");
        Raw b = s.client("192.0.2.1", "bob");
        ASSERT_EQ(a.connect("a"), 0);
        ASSERT_EQ(b.connect("b"), 0);
        EXPECT_EQ(a.retain("r/1", "x"), 0);
        EXPECT_EQ(a.retain("r/2", "x"), 0);
        EXPECT_EQ(a.retain("r/3", "x"), 0x97);   // ann's 2
        EXPECT_EQ(b.retain("r/4", "x"), 0);      // the address's third
        EXPECT_EQ(b.retain("r/5", "x"), 0x97);   // the address's 3
        // a message cleared gives its place back in both
        EXPECT_EQ(a.retain("r/1", ""), 0);
        EXPECT_EQ(b.retain("r/5", "x"), 0);
        a.close();
        b.close();
    }
}

// ---- what a client's row costs (review D1, D2)

// The sessions and the retained messages of one client keep its rows' keys,
// the same strings, never keys of their own (review D2: a key made a
// connection and kept by its session, a copy beside the session's user):
// with both shares set, three connections of one user from one address, a
// session each and two retained messages, each counted in two rows (the
// user's and the address's), and every one of them on its row's string
TEST(MqttClientShares, SessionsAndRetainedKeepTheirRowsKey) {
    mqtt::broker cfg = authenticating();
    cfg.max_sessions_per_address = 1000;
    cfg.max_retained_per_address = 1000;
    Proxied s(cfg);
    Raw a = s.client("192.0.2.1", "ann");
    Raw b = s.client("192.0.2.1", "ann");
    Raw c = s.client("192.0.2.1", "ann");
    ASSERT_EQ(a.connect("a"), 0);
    ASSERT_EQ(b.connect("b"), 0);
    ASSERT_EQ(c.connect("c"), 0);
    EXPECT_EQ(b.retain("r/1", "1"), 0);
    EXPECT_EQ(c.retain("r/2", "2"), 0);
    EXPECT_EQ(md::BrokerAccess::clients(s.b), 2u);   // ann's row and 192.0.2.1's
    const auto [apart, counted] = md::BrokerAccess::keys_apart(s.b);
    EXPECT_EQ(counted, 10u);
    EXPECT_EQ(apart, 0u);
    a.close();
    b.close();
    c.close();
}

// A client's keys are bounded whatever the name a peer sends (review D2):
// the user name as itself up to 64 bytes, a longer one as '#' and the hex
// of its SHA-256 (the digests from python3's hashlib.sha256: the million
// 'a's of FIPS 180-2's third example, and 65 'a's); an address as its
// sixteen bytes, an IPv4 address as ::ffff:a.b.c.d (RFC 4291 §2.5.5.2), so
// an IPv4-mapped one is its IPv4 address. A key is made only where a share
// counts by it
TEST(MqttClientShares, TheClientsKeyIsBounded) {
    md::BrokerSettings cfg;
    const net::endpoint at("192.0.2.1:5000");
    auto keys = md::broker_keys(cfg, at, "ann");
    EXPECT_TRUE(keys.user.empty());      // no share set: no key
    EXPECT_TRUE(keys.address.empty());
    cfg.retained_share = 1000;           // a share by user (set only with authenticate)
    cfg.session_address_share = 1000;    // and by address
    keys = md::broker_keys(cfg, at, "ann");
    EXPECT_EQ(keys.user.as_string_view(), "u:ann");
    const std::string v4 = "a:" + std::string(10, '\0') + std::string("\xff\xff\xc0\x00\x02\x01", 6);
    EXPECT_EQ(keys.address.as_string_view(), v4);
    const std::string sixty_four(64, 'a');
    EXPECT_EQ(md::broker_keys(cfg, at, sixty_four).user.as_string_view(), "u:" + sixty_four);
    EXPECT_EQ(md::broker_keys(cfg, at, std::string(65, 'a')).user.as_string_view(),
              "u:#635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0");
    EXPECT_EQ(md::broker_keys(cfg, at, std::string(1000000, 'a')).user.as_string_view(),
              "u:#cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    // a name of 64 bytes and one of 65 never meet (the key's lengths differ)
    EXPECT_EQ(md::broker_keys(cfg, at, std::string(65536, 'x')).user.size(), 2u + 65u);
    EXPECT_EQ(md::broker_keys(cfg, net::endpoint("[::ffff:192.0.2.1]:5000"), "").address.as_string_view(), v4);
    const std::string v6 = "a:" + std::string("\x20\x01\x0d\xb8", 4) + std::string(11, '\0') + "\x01";
    EXPECT_EQ(md::broker_keys(cfg, net::endpoint("[2001:db8::1]:5000"), "").address.as_string_view(), v6);
}

namespace {
    // n clients before any is the broker's: each a user name of 1000 bytes
    // and an IPv6 address, the shares by user and by address set
    struct Clients {
        sgcl::unique_ptr<md::BrokerImpl> b = make_tracked<md::BrokerImpl>();
        md::BrokerSettings cfg;
        std::vector<std::string> names;
        std::vector<net::endpoint> addresses;

        explicit Clients(size_t n) {
            cfg.session_share = 1000;
            cfg.session_address_share = 1000;
            names.reserve(n);
            addresses.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                std::string name = std::to_string(i);
                name.resize(1000, 'n');
                names.push_back(std::move(name));
                char text[64];
                std::snprintf(text, sizeof text, "[2001:db8:aaaa:bbbb:cccc:dddd:%04zx:%04zx]:5000", 0x1000 + i / 0xf000, 0x1000 + i % 0xf000);
                addresses.push_back(net::endpoint(string(text)));
            }
        }

        // The i-th client's keys, as a CONNECT makes them
        md::BrokerKeys keys(size_t i) const {
            return md::broker_keys(cfg, addresses[i], names[i]);
        }
    };
}

// The memory a client's rows cost (RULES §7 "Memory per unit", review D1):
// n clients take a session's place each, as a CONNECT does (the keys made,
// the rows taken), and one more client adds its row alone, by user and by
// address, each measured apart. A user's row: the tree's node (a managed
// object of its three links, the key's word and the three counts: 56 B) and
// its key (a managed string of its 16 B header, at most 67 characters, "u:#"
// and 64 hex digits for a name of 1000 bytes, and the terminator: 84 B),
// 140 B; the key's std::string made on the way (a malloc block of 80 B,
// freed at once) counts in the allocated bytes alone. An address's row: the
// node, 56 B, and its key ("a:" and the address's sixteen bytes: 16 + 18 +
// 1, 36 B as the engine rounds an object to 4 B), 92 B, nothing else made on
// the way. The bounds add 20 B of slack; with the user name's key kept as the peer sent
// it (before review D2) a row costs some 1000 B more. Managed memory is
// counted in Debug alone (the test skips in Release); the figures printed
TEST(MqttClientShares, AClientsRowMemory) {
    const bool by_user[] = {true, false};
    for (bool user : by_user) {
        auto gen = [user](size_t n) {
            Clients c(n);
            (user ? c.cfg.session_address_share : c.cfg.session_share) = SIZE_MAX;   // the other share off: its key not made
            return c;
        };
        auto take = [](Clients& c) {
            std::lock_guard g(c.b->lock);
            for (size_t i = 0; i < c.names.size(); ++i) {
                const md::BrokerKeys k = c.keys(i);
                c.b->clients_take(k.user, k.address, md::BrokerClient{.sessions = 1});
            }
            return c.b->clients.size();
        };
        const double row = user ? 140 : 92;
        const double made = user ? 80 : 0;
        const auto r = memory_linearity::measure(gen, take, memory_linearity::Options{.peak_per_unit = row + 20, .allocated_per_unit = row + made + 20});
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("a row by %s: %.1f B, %.1f B allocated\n", user ? "user" : "address", r.peak_per_unit, r.allocated_per_unit);
        EXPECT_TRUE(r.ok) << (user ? "by user: " : "by address: ") << r.describe();
    }
}

// Clients that came and went leave nothing: each takes its places and gives
// them back, and the table is empty; with every one of n clients still
// holding its places, two rows a client
TEST(MqttClientShares, ClientsThatLeftLeaveNoRow) {
    Clients c(1000);
    std::lock_guard g(c.b->lock);
    for (size_t i = 0; i < c.names.size(); ++i) {
        const md::BrokerKeys k = c.keys(i);
        const md::BrokerKeys kept = c.b->clients_take(k.user, k.address, md::BrokerClient{.sessions = 1, .retained = 1, .retained_bytes = 10});
        EXPECT_EQ(c.b->clients.size(), 2u);
        c.b->clients_give(kept, md::BrokerClient{.sessions = 1, .retained = 1, .retained_bytes = 10});
        EXPECT_EQ(c.b->clients.size(), 0u);
    }
    for (size_t i = 0; i < c.names.size(); ++i) {
        const md::BrokerKeys k = c.keys(i);
        c.b->clients_take(k.user, k.address, md::BrokerClient{.sessions = 1});
    }
    EXPECT_EQ(c.b->clients.size(), 2000u);
}
