//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A client's CONNECT is written into wiping storage by mqtt_encode_connect
// (RULES 3.17, DESIGN 1017 C3); mqtt_encode writes it too (the broker's
// tests, the fuzz harness). Two implementations of one packet, held equal
// (RULES 7, review R4) over its boundaries: the levels 3 (3.1), 4 (3.1.1)
// and 5, passwords of 0 to 65536 bytes (65535 the most a two-byte length
// holds, MQTT 5 §1.5.6: past it neither writes anything), with and without
// a user and a will, and a Remaining Length at each step of its variable
// byte integer (§1.5.5: 127/128, 16383/16384, 2097151/2097152). The
// mqtt_fuzz harness holds the same equality for every CONNECT it reads.
#include <src/net/mqtt/detail/codec.h>
#include <sgcl/crypto/secret.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>

using namespace sgcl;
namespace md = sgcl::net::mqtt::detail;

namespace {
    bool same(const md::MqttPacket& p, uint8_t level) {
        const std::string plain = md::mqtt_encode(p, level);
        const crypto::secret_bytes wiped = md::mqtt_encode_connect(p, level);
        const span<const byte> w = wiped.as_span();
        return w.size() == plain.size() && std::equal(w.begin(), w.end(), reinterpret_cast<const byte*>(plain.data()));
    }

    md::MqttPacket connect(size_t client_id, int mask, size_t password) {
        md::MqttPacket p;
        p.type = md::packet::connect;
        p.clean_start = true;
        p.keep_alive = 60;
        p.client_id = std::string(client_id, 'c');
        p.has_user = (mask & 1) != 0;
        if (p.has_user) {
            p.user = "user";
        }
        p.has_password = (mask & 2) != 0;
        if (p.has_password) {
            p.password = crypto::secret_text(std::string(password, 'p'));
        }
        if (mask & 4) {
            p.has_will = true;
            p.will_qos = 1;
            p.will_topic = "will/topic";
            p.will_payload = "gone";
        }
        return p;
    }

    // The Remaining Length of the packet (its body's size), from its own
    // first bytes (§2.1.4: seven bits a byte, the top bit "more")
    size_t remaining(const std::string& packet) {
        size_t v = 0, shift = 0;
        for (size_t i = 1; i < packet.size() && i < 5; ++i) {
            v |= size_t(uint8_t(packet[i]) & 0x7F) << shift;
            shift += 7;
            if (!(uint8_t(packet[i]) & 0x80)) {
                break;
            }
        }
        return v;
    }
}

TEST(MqttConnectEncoder, EqualsMqttEncodeAcrossLevelsPasswordsAndFields) {
    size_t cases = 0;
    for (uint8_t level : {uint8_t(3), uint8_t(4), uint8_t(5)}) {
        for (size_t password : {size_t(0), size_t(1), size_t(127), size_t(128), size_t(16383), size_t(16384), size_t(65535), size_t(65536)}) {
            for (int mask = 0; mask < 8; ++mask) {
                for (size_t client_id : {size_t(0), size_t(23), size_t(65535)}) {
                    ASSERT_TRUE(same(connect(client_id, mask, password), level))
                        << "level " << int(level) << " password " << password << " mask " << mask << " client id " << client_id;
                    ++cases;
                }
            }
        }
    }
    EXPECT_EQ(cases, 3u * 8 * 8 * 3);
    // past 65535 bytes of password neither writes a packet
    EXPECT_TRUE(md::mqtt_encode(connect(1, 2, 65536), 4).empty());
    EXPECT_TRUE(md::mqtt_encode_connect(connect(1, 2, 65536), 4).empty());
}

// The client id chosen so that the Remaining Length is each side of each
// step of its variable byte integer: 127/128 and 16383/16384 at every
// level; 2097151/2097152 at level 5, user properties carrying the rest
TEST(MqttConnectEncoder, EqualsMqttEncodeAtEachRemainingLengthStep) {
    for (uint8_t level : {uint8_t(3), uint8_t(4), uint8_t(5)}) {
        for (int mask : {0, 3}) {
            for (size_t target : {size_t(127), size_t(128), size_t(16383), size_t(16384), size_t(2097151), size_t(2097152)}) {
                const bool big = target > 65535 * 3;
                if (big && level < 5) {
                    continue;   // no properties before 5: a CONNECT of 3.1.1 stays below 2^21
                }
                md::MqttPacket p = connect(0, mask, 5);
                if (big) {
                    // user properties (§3.1.2.11.8: 0x26, two strings: 5 bytes and
                    // the two) until the body is within one client id of the
                    // target, each adding at most 131 075 bytes and leaving at
                    // least 32 767 for the client id
                    for (;;) {
                        const size_t now = remaining(md::mqtt_encode(p, level));
                        if (target - now <= 65535) {
                            break;
                        }
                        const size_t both = std::min<size_t>(131075, target - now - 32768) - 5;
                        const size_t key = std::min<size_t>(65535, both / 2);
                        p.props.user.push_back({std::string(key, 'k'), std::string(both - key, 'v')});
                    }
                }
                const size_t empty_body = remaining(md::mqtt_encode(p, level));
                ASSERT_LE(empty_body, target) << int(level) << " " << target;
                ASSERT_LE(target - empty_body, 65535u) << int(level) << " " << target;
                p.client_id = std::string(target - empty_body, 'c');
                const std::string plain = md::mqtt_encode(p, level);
                ASSERT_EQ(remaining(plain), target) << "level " << int(level) << " mask " << mask;
                EXPECT_TRUE(same(p, level)) << "level " << int(level) << " mask " << mask << " remaining " << target;
            }
        }
    }
}

// One CONNECT written out by hand from MQTT 3.1.1 §3.1, so that the two
// encoders do not agree on a wrong form: clean session, keep alive 60,
// client id "c", user "u", password "pw"
TEST(MqttConnectEncoder, AKnownPacket) {
    // flags: user 0x80, password 0x40, clean session 0x02; the body:
    // 00 04 "MQTT" (6), level 4 (1), flags (1), keep alive (2), "c" (3),
    // "u" (3), "pw" (4): 20 (0x14)
    const uint8_t expected_bytes[] = {0x10, 0x14, 0x00, 0x04, 'M',  'Q',  'T',  'T', 0x04, 0xC2, 0x00, 0x3C,
                                      0x00, 0x01, 'c',  0x00, 0x01, 'u',  0x00, 0x02, 'p',  'w'};
    md::MqttPacket p = connect(1, 3, 2);
    p.user = "u";
    p.password = crypto::secret_text("pw");
    const crypto::secret_bytes m = md::mqtt_encode_connect(p, 4);
    const span<const byte> s = m.as_span();
    ASSERT_EQ(s.size(), sizeof expected_bytes);
    EXPECT_TRUE(std::equal(s.begin(), s.end(), reinterpret_cast<const byte*>(expected_bytes)));
}
