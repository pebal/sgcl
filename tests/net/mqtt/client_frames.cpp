//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mqtt::client: what a QoS 2 publication's frame holds of the broker's
// PUBREC while it waits for the PUBCOMP (DESIGN 1433; the loop of tests/net/
// client_frames.h, its heap form). The PUBREC's acknowledgement, its reason
// string the broker's (up to the packet limit), was held by the call across
// the PUBREL's write and the PUBCOMP's wait on 6578f7a08, twice: a local and
// the copy the call's promise keeps (a local too, to the call's end); both
// are let go of before them now. The broker is the test's own, by hand: a CONNACK, then
// for the client's QoS 2 PUBLISH a PUBREC whose reason string is 60 000
// bytes (the control: none), the client's PUBREL read and no PUBCOMP ever
// sent; the call and the client let go of by the program.
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <src/net/mqtt/detail/codec.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <cstdint>
#include <string>

using namespace sgcl;
namespace mqtt = sgcl::net::mqtt;
namespace md = sgcl::net::mqtt::detail;

namespace {
    constexpr size_t Sent = 60000;   // the reason string's bytes

    // The next whole packet of the client's: its first byte and body
    bool next(sgcl_test::ServerEnd& s, uint8_t& first, std::string& body) {
        for (;;) {
            size_t header = 0, total = 0;
            const int f = md::mqtt_frame(s.in, header, total);
            if (f < 0) {
                return false;
            }
            if (f > 0 && s.in.size() >= total) {
                first = uint8_t(s.in[0]);
                body = s.in.substr(header, total - header);
                s.in.erase(0, total);
                return true;
            }
            if (!s.fill(s.in.size() + 1)) {
                return false;
            }
        }
    }

    bool expect(sgcl_test::ServerEnd& s, uint8_t type, std::string& body) {
        uint8_t first = 0;
        return next(s, first, body) && first >> 4 == type;
    }

    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input) {
        mqtt::client::options o;
        o.keep_alive = duration();   // none: no PINGREQ
        o.timeout = duration();      // none: the call waits for the PUBCOMP
        auto connecting = async::spawn(mqtt::client::async_connect(string("mqtt://127.0.0.1:" + std::to_string(l.local_endpoint().port())), o));
        sgcl_test::ServerEnd s(l.accept().value());
        std::string body;
        ASSERT_TRUE(expect(s, md::packet::connect, body));
        md::MqttPacket ack;
        ack.type = md::packet::connack;
        ASSERT_TRUE(s.send(md::mqtt_encode(ack, 5)));
        auto c = connecting.wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        held.let_go(c->async_publish(string("t"), string("p"), mqtt::qos::exactly_once));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        ASSERT_TRUE(expect(s, md::packet::publish, body));
        // the topic's length (2 bytes), "t", then the identifier
        ASSERT_GE(body.size(), size_t(5));
        md::MqttPacket rec;
        rec.type = md::packet::pubrec;
        rec.id = uint16_t(uint8_t(body[3]) << 8 | uint8_t(body[4]));
        if (input) {
            rec.props.reason_string.assign(Sent, 'r');
            rec.props.has_reason_string = true;
        }
        ASSERT_TRUE(s.send(md::mqtt_encode(rec, 5)));
        ASSERT_TRUE(expect(s, md::packet::pubrel, body));   // the call is past the PUBREC: in the wait for the PUBCOMP
        held.keep(s);
    }
}

// The bound, a client: the uncounted heap's rise under 16 384 B beyond the
// control's, against the reason string's 60 000 bytes (the noise of a heap
// reading, and a counted rise not yet brought to the count: up to 64 KB a
// thread, over k clients). The reader's buffer, which took the PUBREC, is
// counted and kept to its BufferKeep (package 1423), so not in the figure.
// At k 8 and 32. On 6578f7a08 the call held the acknowledgement across the
// wait: the rise is about twice the reason string's 60 000 bytes a client
TEST(MqttClientFrames, APublicationWaitingForItsPUBCOMPHoldsNoPUBREC) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_heap("mqtt pubrec", k, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input); });
        EXPECT_LT(f.per_client(k), 16384.0) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
    }
    (void)l->close();
}
