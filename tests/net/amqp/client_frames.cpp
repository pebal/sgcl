//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// amqp::client: what the reader's frame holds of a frame the broker is still
// sending (DESIGN 1433; the loop of tests/net/client_frames.h). The reader
// gathers a frame's bytes in a local across its reads; on 6578f7a08 it was a
// std::string the collector's count does not see. The broker is the test's
// own, by hand: the handshake, then the head of a method frame of 131 060
// bytes on channel 0 and 120 000 of them (the control: nothing), its end
// never sent; the client let go of by the program.
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <src/net/amqp/detail/codec.h>
#include <sgcl/net/amqp.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <cstdint>
#include <string>

using namespace sgcl;
namespace amqp = sgcl::net::amqp;
namespace ad = sgcl::net::amqp::detail;

namespace {
    std::string method(uint16_t channel, uint32_t m, void (*args)(ad::AmqpWriter&)) {
        std::string out;
        size_t at = ad::amqp_method_begin(out, channel, m);
        ad::AmqpWriter w(out);
        args(w);
        w.finish();
        ad::amqp_frame_end(out, at);
        return out;
    }

    // The client's frames read until a method frame of `want`
    bool expect(sgcl_test::ServerEnd& s, uint32_t want) {
        for (;;) {
            if (!s.fill(7)) {
                return false;
            }
            const size_t size = size_t(uint8_t(s.in[3])) << 24 | size_t(uint8_t(s.in[4])) << 16 | size_t(uint8_t(s.in[5])) << 8 | uint8_t(s.in[6]);
            if (!s.fill(7 + size + 1)) {
                return false;
            }
            const uint32_t m = s.in[0] == ad::FrameMethod && size >= 4
                                   ? uint32_t(uint8_t(s.in[7])) << 24 | uint32_t(uint8_t(s.in[8])) << 16 | uint32_t(uint8_t(s.in[9])) << 8 | uint8_t(s.in[10])
                                   : 0;
            s.in.erase(0, 7 + size + 1);
            if (m == want) {
                return true;
            }
        }
    }

    constexpr size_t Sent = 120000;   // the frame's bytes sent

    // One client: connected (frame_max 131 072, no heartbeat, no timeout),
    // then, with input, a frame begun; the client let go of unclosed, the
    // broker's end kept open
    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input) {
        amqp::client::options o;
        o.heartbeat = duration();
        o.timeout = duration();
        auto connecting = async::spawn(amqp::client::async_connect(string("amqp://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/"), o));
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.fill(8));
        s.in.erase(0, 8);
        ASSERT_TRUE(s.send(method(0, ad::m::connection_start, [](ad::AmqpWriter& w) {
            w.u8(0);
            w.u8(9);
            w.table({});
            w.longstr("PLAIN");
            w.longstr("en_US");
        })));
        ASSERT_TRUE(expect(s, ad::m::connection_start_ok));
        ASSERT_TRUE(s.send(method(0, ad::m::connection_tune, [](ad::AmqpWriter& w) {
            w.u16(2047);
            w.u32(131072);
            w.u16(0);
        })));
        ASSERT_TRUE(expect(s, ad::m::connection_open));
        ASSERT_TRUE(s.send(method(0, ad::m::connection_open_ok, [](ad::AmqpWriter& w) { w.shortstr(""); })));
        {
            auto c = connecting.wait();
            ASSERT_TRUE(c.has_value()) << c.error().message();
        }
        if (input) {
            const uint32_t size = 131060;   // within frame_max with the head and the end octet
            std::string head("\x01\x00\x00", 3);
            head += char(size >> 24);
            head += char(size >> 16);
            head += char(size >> 8);
            head += char(size);
            ASSERT_TRUE(s.send(head));
            static const std::string body(Sent, 'f');   // the test's own: a managed copy would bring cycles
            ASSERT_TRUE(s.send(body));
        }
        held.keep(s);
    }
}

// The bounds, a client: the count's rise at least half the frame's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (the frame's 120 007 bytes gathered by
// reads of the connection's block, a growth that doubles from what came: at
// most twice the frame's 131 072); everything given back once the broker's
// end closes. At k 8 and 32. On 6578f7a08 the local was a std::string: the
// rise is about 0
TEST(AmqpClientFrames, AReaderInsideAFrameHoldsItCounted) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("amqp reader frame", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input); });
        EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
}
