//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mqtt::broker: the client's topic aliases, the topics a session's frame
// keeps across its reads (DESIGN 1429): counted plain memory while the
// session waits for the next packet (tests/net/held_plain.h); sessions let
// go of with them leave the sweep nothing (tests/net/dropped_plain.h)
#include <tests/net/mqtt/helpers.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_plain.h>

#include <sgcl/net/net.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

using namespace mqtt_test;
using namespace std::chrono_literals;

namespace {
    void put_length(std::string& p, size_t n) {
        do {
            uint8_t b = uint8_t(n % 128);
            n /= 128;
            if (n > 0) {
                b |= 0x80;
            }
            p += char(b);
        } while (n > 0);
    }

    // MQTT 5's CONNECT (§3.1): clean start, no keep alive, no properties,
    // an empty client id (the broker assigns one)
    std::string connect_v5() {
        return std::string("\x10\x0D\x00\x04MQTT\x05\x02\x00\x00\x00\x00\x00", 15);
    }

    // A PUBLISH of QoS 0 (§3.3) to `topic` that sets topic alias `alias`
    // (property 0x23), no payload
    std::string publish_alias(const std::string& topic, uint16_t alias) {
        std::string vh;
        vh += char(topic.size() >> 8);
        vh += char(topic.size() & 0xFF);
        vh += topic;
        vh += '\x03';   // the properties' length
        vh += '\x23';
        vh += char(alias >> 8);
        vh += char(alias & 0xFF);
        std::string p;
        p += '\x30';
        put_length(p, vh.size());
        return p + vh;
    }

    // A session that sets `aliases` aliases of topics of `topic` bytes
    std::string aliases_of(size_t aliases, size_t topic) {
        std::string out = connect_v5();
        for (size_t i = 0; i < aliases; ++i) {
            out += publish_alias(std::string(topic, char('a' + i % 26)), uint16_t(i + 1));
        }
        return out;
    }

    // The session's bytes sent and the broker's CONNACK read: a refusal (a
    // reason code other than 0, §3.2.2.2) is a failure at once, and so is a
    // DISCONNECT within 20 ms after it (a PUBLISH refused: its aliases are
    // QoS 0, answered by nothing else)
    net::connection send_to(const Broker& b, const std::string& bytes) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(b.port())));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        c->set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        // the CONNACK whole: its type, its remaining length (one byte: a
        // CONNACK of this broker is under 128 bytes), the flags, the reason
        // code and the properties (the client id the broker assigned)
        std::string got;
        std::byte buf[256];
        size_t whole = 4;
        while (got.size() < whole) {
            auto r = c->read(span<byte>(buf, whole - got.size()));
            if (!r || *r == 0) {
                ADD_FAILURE() << "the session ended before its CONNACK";
                return *c;
            }
            got.append(reinterpret_cast<const char*>(buf), *r);
            if (got.size() >= 2 && (uint8_t(got[1]) & 0x80) == 0) {
                whole = std::max<size_t>(4, 2 + uint8_t(got[1]));
            }
        }
        if (uint8_t(got[0]) != 0x20 || (uint8_t(got[1]) & 0x80) != 0 || got[3] != 0) {
            ADD_FAILURE() << "not a CONNACK of success: type " << int(uint8_t(got[0])) << ", reason " << int(uint8_t(got[3]));
            return *c;
        }
        c->set_read_deadline(sgcl::clock::now() + 20ms);
        if (auto r = c->read(buf); r && *r > 0) {
            ADD_FAILURE() << "the broker answered the PUBLISHes: type " << int(uint8_t(buf[0]));
        }
        c->set_read_deadline(sgcl::clock::time_point());
        return *c;
    }
}

// Four topic aliases of 50 000-byte topics held while the session waits
// for its next packet, against four of a byte: the aliases are counted, the
// count read whole (tests/net/held_plain.h): the rise is at least the four
// topics' blocks, 200 000 bytes less the count's slack (the session's read
// buffer gives its room back once its packets are read); 199 976 B a
// session in the run that set it. Over the code before (6578f7a08) they were a
// std::map of std::string the count does not see, and the rise is about 0
TEST(MqttCountedServers, TopicAliasesAreCounted) {
    Broker b;
    const std::string control = aliases_of(4, 1);
    const std::string input = aliases_of(4, 50000);
    const auto held = sgcl_test::held_plain("mqtt topic aliases", 8, 0, 200000, [&](bool in) { return send_to(b, in ? input : control); },
                                            [&] { return b.b.connections() == 8; }, [&] { return b.b.connections(); });
    EXPECT_GE(held.counted, 200000.0 - sgcl_test::count_slack);
}

// Sessions let go of with such aliases, their clients gone, the broker's
// end of each waited for: what they leave the sweep. The bound: 4 096 B a
// session of the heap's whole figure, at n and 4n. The loop cannot see
// the counted form: a session's end frees its aliases either way; it
// bounds what the sweep is left
TEST(MqttCountedServers, SessionsLetGoOfWithAliasesLeaveNoPlainMemory) {
    Broker b;
    const std::string control = aliases_of(4, 1);
    const std::string input = aliases_of(4, 50000);
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("mqtt topic aliases", n, [&](bool in) {
            auto c = send_to(b, in ? input : control);
            (void)c.close();
            ASSERT_TRUE(test_wait::eventually([&] { return b.b.connections() == 0; }, sgcl_test::held_net()));
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}
