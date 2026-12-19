//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mqtt's payloads as bytes (DESIGN 1037) through the library's broker: every
// kind of payload through publish and async_publish at each QoS arrives as
// its bytes, a message received has its payload in a string of its own
// (text() that string); the asynchronous forms made from temporaries keep
// their payloads across collections; a vector<byte> is shared until the form
// ends; the broker's largest packet goes, one byte more is
// packet_too_large. The broker keeps one payload for all its sessions (no
// copy a subscriber), and what it keeps past a publish (the session queues,
// the retained messages) holds the payload's own bytes, never a larger
// object a piece of it lay in.
#include <tests/net/mqtt/helpers.h>
#include <tests/net/payload_kinds.h>
#include <sgcl/core/array.h>
#include <sgcl/core/collector.h>

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

using namespace mqtt_test;

namespace {
    // The bytes of the next message, and whether text() is its payload's own string
    std::string next_bytes(const mqtt::client& c, bool& shared) {
        auto m = next(c);
        if (!m) {
            return "<none>";
        }
        shared = m->payload.empty() || m->text().data() == reinterpret_cast<const char*>(m->payload.data());
        return sgcl_test::payload_chars(m->payload);
    }

    // Every managed byte reachable after a full collection
    size_t live_managed() {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            n += s.live_bytes;
        }
        return n;
    }

    // Persistent sessions of their own client ids, subscribed to `filter`
    // and then offline: what the broker routes to them waits in their queues
    void offline_sessions(const Broker& b, size_t n, const char* filter) {
        for (size_t i = 0; i < n; ++i) {
            mqtt::client::options o;
            o.client_id = sgcl::string("keeper-" + std::to_string(i));
            o.clean_start = false;
            o.session_expiry = 600s;
            auto c = b.connect(o);
            ASSERT_TRUE(c.subscribe(filter, mqtt::qos::at_least_once));
            ASSERT_TRUE(c.disconnect());
        }
    }
}

TEST(MqttPayload, EveryKindThroughEveryForm) {
    Broker b;
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("p/#", mqtt::qos::exactly_once));
    sgcl_test::each_payload([&](const char* what, const auto& p, const std::string& want) {
        for (auto q : {mqtt::qos::at_most_once, mqtt::qos::at_least_once, mqtt::qos::exactly_once}) {
            bool shared = false;
            ASSERT_TRUE(c.publish("p/sync", p, q)) << what;
            EXPECT_EQ(next_bytes(c, shared), want) << what;
            EXPECT_TRUE(shared) << what;
            ASSERT_TRUE(c.async_publish("p/async", p, q).wait()) << what;
            EXPECT_EQ(next_bytes(c, shared), want) << what;
        }
        // the message's own constructor, its correlation data a slice too
        mqtt::message m("p/message", p, mqtt::qos::at_least_once);
        m.correlation_data = sgcl_test::payload_bytes("corr");
        ASSERT_TRUE(c.publish(m)) << what;
        auto got = next(c);
        ASSERT_TRUE(got) << what;
        EXPECT_EQ(sgcl_test::payload_chars(got->payload), want) << what;
        EXPECT_EQ(sgcl_test::payload_chars(got->correlation_data), "corr") << what;
    });
    // the broker's own publish of each kind
    sgcl_test::each_payload([&](const char* what, const auto& p, const std::string& want) {
        ASSERT_TRUE(b.b.publish(mqtt::message("p/broker", p))) << what;
        bool shared = false;
        EXPECT_EQ(next_bytes(c, shared), want) << what;
    });
    c.close();
}

// The asynchronous forms made from temporaries, the memory reused and
// collected before the tasks run: every payload intact
TEST(MqttPayload, AsyncFormsOfTemporariesSurviveCollections) {
    Broker b;
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("t", mqtt::qos::at_least_once));
    vector<async::task<expected<void, io::error>>> tasks;
    auto make = [&] {
        tasks.push_back(c.async_publish("t", sgcl::string(std::string(1000, 'a'))));
        tasks.push_back(c.async_publish("t", sgcl_test::payload_bytes(std::string(2000, 'b')), mqtt::qos::at_least_once));
        tasks.push_back(c.async_publish("t", std::string(3000, 'c'), mqtt::qos::exactly_once));
        tasks.push_back(c.async_publish("t", sgcl::string(std::string(4000, 'd')).as_slice(1, 3998)));
        std::vector<std::byte> raw(5000, std::byte('e'));
        tasks.push_back(c.async_publish("t", span<const byte>(raw.data(), raw.size())));
        raw.assign(raw.size(), std::byte('X'));
    };
    make();
    for (int i = 0; i < 100; ++i) {
        (void)sgcl::string(std::string(4096, 'z'));
    }
    collector::force_collect(true);
    collector::force_collect(true);
    for (auto& t : tasks) {
        ASSERT_TRUE(t.wait());
    }
    std::vector<std::string> got;
    for (int i = 0; i < 5; ++i) {
        bool shared = false;
        got.push_back(next_bytes(c, shared));
    }
    std::sort(got.begin(), got.end());   // the QoS 1 and 2 ones may come in another order than the QoS 0 ones
    const std::vector<std::string> want = {std::string(1000, 'a'), std::string(2000, 'b'), std::string(3000, 'c'), std::string(3998, 'd'), std::string(5000, 'e')};
    EXPECT_EQ(got, want);
    c.close();
}

// A vector<byte> given to an asynchronous form is shared, not a snapshot
TEST(MqttPayload, AVectorIsSharedNotASnapshot) {
    Broker b;
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("v"));
    vector<byte> v = sgcl_test::payload_bytes("abc");
    auto t = c.async_publish("v", v);
    v[0] = byte('z');
    ASSERT_TRUE(t.wait());
    bool shared = false;
    EXPECT_EQ(next_bytes(c, shared), "zbc");
    c.close();
}

// The broker's largest packet (maximum_packet_size, 1 MiB) goes; one byte
// more is packet_too_large, nothing sent. A PUBLISH of QoS 0 under MQTT 5,
// topic "p", no aliases, no properties (MQTT 5 §3.3): 1 byte of fixed
// header, the remaining length's 3 bytes (16384 to 2097151), the topic's
// 2 + 1, the properties' length 1, then the payload: 1 MiB - 8 of payload
// makes 1 MiB
TEST(MqttPayload, TheLargestPayloadAndOnePast) {
    Broker b([](mqtt::broker& x) { x.maximum_packet_size = 1 << 20; });
    mqtt::client::options o;
    o.topic_aliases = false;
    auto c = b.connect(o);
    ASSERT_TRUE(c.subscribe("p"));
    const size_t n = (size_t(1) << 20) - 8;
    const sgcl::string at(std::string(n, 'm'));
    const vector<byte> past = sgcl_test::payload_bytes(std::string(n + 1, 'm'));
    ASSERT_TRUE(c.publish("p", at));
    bool shared = false;
    EXPECT_EQ(next_bytes(c, shared).size(), n);
    ASSERT_TRUE(c.publish("p", span<const byte>(past.data(), n)));
    EXPECT_EQ(next_bytes(c, shared).size(), n);
    EXPECT_EQ(c.publish("p", past).error().code(), mqtt::errc::packet_too_large);
    EXPECT_EQ(c.publish("p", std::string(n + 1, 'm')).error().code(), mqtt::errc::packet_too_large);
    EXPECT_EQ(c.async_publish("p", span<const byte>(past.data(), past.size())).wait().error().code(), mqtt::errc::packet_too_large);
    EXPECT_FALSE(next(c, 300ms));
    EXPECT_TRUE(c.is_connected());
    c.close();
}

// The broker routes one payload to all its sessions: a message of 1 MiB to
// 64 offline sessions keeps 1 MiB and each session's entry, not 64 MiB (the
// broker copied the payload once a subscriber before DESIGN 1037). Bound:
// at 1 session, the payload's block (1 MiB and the string's header take 17
// granules of 64 KiB: 1114112 B measured) and an entry; at 64, the same
// payload and 64
// entries (a message of 144 B, its queue slot, the queue's growth: about
// 240 B measured), well under 4 KiB a delivery
TEST(MqttPayload, TheBrokerSharesOnePayloadAmongItsSessions) {
    const size_t payload = size_t(1) << 20;
    {
        const sgcl::string warm(std::string(payload, 'w'));   // the engine's one-time table for large objects (~66 KB a thread) made before the count
    }
    for (size_t sessions : {size_t(1), size_t(64)}) {
        Broker b;
        offline_sessions(b, sessions, "fan");
        const size_t before = live_managed();
        {
            const sgcl::string big(std::string(payload, 'f'));
            ASSERT_TRUE(b.b.publish(mqtt::message("fan", big, mqtt::qos::at_least_once)));
        }
        const size_t after = live_managed();
        const double per_delivery = double(after > before ? after - before : 0) / double(sessions);
        std::printf("broker fan-out of %zu B to %zu sessions: %zu B kept, %.0f B a delivery\n", payload, sessions, after - before, per_delivery);
        EXPECT_GE(after - before, payload);   // the payload is kept (offline sessions queue it)
        EXPECT_LE(after - before, payload + 65536 + sessions * 4096);   // the string's block: 1 MiB and its header, in 64 KiB granules (17 of them)
    }
}

// What the broker keeps past a publish holds the payload's own bytes: a
// piece of a large object, published by the program, is copied into a
// byte buffer of its size class before it goes into the retained messages
// or a session's queue, so the object is not kept alive by the broker. Per message, n
// against 4n: a retained message (its entry, topic and 16 bytes of
// payload) and a queued one well under 2 KiB; a kept 64 KiB owner would
// show as 64 KiB a message
TEST(MqttPayload, KeptPayloadsHoldNoLargerOwner) {
    Broker b;
    offline_sessions(b, 1, "kept/#");
    auto keep = [&](size_t from, size_t count) {
        for (size_t i = from; i < from + count; ++i) {
            const sgcl::string owner(std::string(65536, char('a' + i % 26)));
            mqtt::message m(sgcl::string("kept/" + std::to_string(i)), owner.as_slice(100, 16), mqtt::qos::at_least_once, true);
            ASSERT_TRUE(b.b.publish(m));
        }
    };
    const size_t n = 50;
    const size_t base = live_managed();
    keep(0, n);
    const size_t at_n = live_managed();
    keep(n, 3 * n);
    const size_t at_4n = live_managed();
    const double per_message = double(at_4n - at_n) / double(3 * n);
    std::printf("kept pieces: %.0f B a message (retained and queued), n=%zu: %zu B, 4n: %zu B\n", per_message, n, at_n - base, at_4n - base);
    EXPECT_LE(per_message, 2048.0);
    // the pieces read back whole
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("kept/7"));
    bool shared = false;
    EXPECT_EQ(next_bytes(c, shared), std::string(16, char('a' + 7)));
    c.close();
}

// The synchronous form of a member without a slice of its own (a class with
// as_span() alone, an sgcl::array) lends its bytes to the frame as the span
// form does: no copy into managed memory (counted in Debug builds; before
// DESIGN 1022 round 1 the inline form made slice<const byte>(x), a copy of
// the whole payload, 16384 B and its header)
TEST(MqttPayload, SyncFormsLendAMemberWithoutASliceOfItsOwn) {
    Broker b;
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("lend"));
    sgcl_test::PayloadSpanOnly<16384> own;
    own.bytes.fill(byte('o'));
    sgcl::array<byte, 16384> arr;
    arr.fill(byte('a'));
    bool shared = false;
    ASSERT_TRUE(c.publish("lend", own));
    EXPECT_EQ(next_bytes(c, shared), std::string(16384, 'o'));
    ASSERT_TRUE(c.publish("lend", arr, mqtt::qos::at_least_once));
    EXPECT_EQ(next_bytes(c, shared), std::string(16384, 'a'));
    const size_t by_class = sgcl_test::managed_bytes_of([&] { ASSERT_TRUE(c.publish("nowhere", own)); });
    const size_t by_array = sgcl_test::managed_bytes_of([&] { ASSERT_TRUE(c.publish("nowhere", arr)); });
    std::printf("mqtt synchronous publish, managed bytes on the caller's thread: a span-only class %zu, an array %zu\n", by_class, by_array);
    EXPECT_LT(by_class, 16384u);
    EXPECT_LT(by_array, 16384u);
    c.close();
}

// An expected of a member passed whole (`c.async_publish(t, io::read_file(p))`,
// DESIGN 1079) is taken as its value: async_publish shares a vector<byte>
// until it ends, as for the vector itself (before 1079 the expected
// converted to the span form and was copied at the call: a snapshot),
// publish sends its bytes, and a temporary expected keeps its value's buffer
// across collections until the task runs
TEST(MqttPayload, AnExpectedPassedWholeIsTakenAsItsValue) {
    using bytes_result = expected<vector<byte>, io::error>;
    Broker b;
    auto c = b.connect();
    ASSERT_TRUE(c.subscribe("e"));
    bool shared = false;
    {
        bytes_result e = sgcl_test::payload_bytes("abc");
        auto t = c.async_publish("e", e);
        (*e)[0] = byte('z');   // the value's own bytes, after the call and before the task runs
        ASSERT_TRUE(t.wait());
        EXPECT_EQ(next_bytes(c, shared), "zbc");
    }
    ASSERT_TRUE(c.publish("e", bytes_result(sgcl_test::payload_bytes("sync")), mqtt::qos::at_least_once));
    EXPECT_EQ(next_bytes(c, shared), "sync");
    vector<async::task<expected<void, io::error>>> tasks;
    off_frame([&] {
        tasks.push_back(c.async_publish("e", bytes_result(sgcl_test::payload_bytes(std::string(3000, 'a')))));
        tasks.push_back(c.async_publish("e", expected<sgcl::string, io::error>(sgcl::string(std::string(2000, 'b')))));
    });
    collector::clear_stack();
    collector::force_collect(true);
    for (auto& t : tasks) {
        ASSERT_TRUE(t.wait());
    }
    EXPECT_EQ(next_bytes(c, shared), std::string(3000, 'a'));
    EXPECT_EQ(next_bytes(c, shared), std::string(2000, 'b'));
    c.close();
}
