//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// nats::client: what the reader's frame holds of a message the server is
// still sending (DESIGN 1433; the loop of tests/net/client_frames.h). The
// reader gathers the server's units in a local across its reads; on
// 6578f7a08 it was a std::string the collector's count does not see. The
// server is the test's own, by hand: INFO (max_payload 1 MiB, headers),
// the client's CONNECT and PING answered, then an HMSG whose header block
// declares 200 000 bytes and brings 120 000 of them (the control:
// nothing), never ended; the client let go of by the program. A message
// whose data is large goes into its own string as it comes, but a header
// block is gathered whole in the reader's buffer first (client.cpp,
// nats_read_loop).
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <sgcl/net/nats.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <string>

using namespace sgcl;
namespace nats = sgcl::net::nats;

namespace {
    constexpr size_t Sent = 120000;   // the header block's bytes sent

    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input) {
        nats::client::options o;
        o.timeout = duration();
        o.ping_interval = duration::zero();   // no PINGs: nothing but the server's bytes
        auto connecting = async::spawn(nats::client::async_connect(string(std::string("nats://") + std::string(l.local_endpoint().to_string().as_string_view())), o));
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.send("INFO {\"server_id\":\"t\",\"version\":\"2.10.0\",\"proto\":1,\"max_payload\":1048576,\"headers\":true}\r\n"));
        ASSERT_TRUE(s.take_through("PING\r\n"));
        ASSERT_TRUE(s.send("PONG\r\n"));
        {
            auto c = connecting.wait();
            ASSERT_TRUE(c.has_value()) << c.error().message();
        }
        if (input) {
            // header block 200 000 bytes, the whole message 200 010
            ASSERT_TRUE(s.send("HMSG s 1 200000 200010\r\nNATS/1.0\r\n"));
            static const std::string block(Sent, 'h');   // the test's own: a managed copy would bring cycles
            ASSERT_TRUE(s.send(block));
        }
        held.keep(s);
    }
}

// The bounds, a client: the count's rise at least half the block's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (120 036 bytes gathered by reads of
// the connection's block into a buffer that grows by doubling: at most
// twice what came, rounded to the doubling's 131 072); everything given back
// once the server's end closes. At k 8 and 32. On 6578f7a08 the local was a
// std::string: the rise is about 0
TEST(NatsClientFrames, AReaderInsideAHeaderBlockHoldsItCounted) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("nats reader header block", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input); });
        EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
}
