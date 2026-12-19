//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mqtt::broker: the client's packets a session's frame reads, the CONNECT
// first, before the client is authenticated (DESIGN 1423): counted plain
// memory while the frame waits for the rest (tests/net/held_counted.h), and
// nothing left to the sweep by connections let go of with a CONNECT cut
// (tests/net/dropped_plain.h)
#include <tests/net/mqtt/helpers.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_counted.h>

#include <sgcl/net/net.h>

#include <cstddef>
#include <string>

using namespace mqtt_test;

namespace {
    // A CONNECT whose fixed header declares 200 000 bytes (under
    // maximum_packet_size, 1 MiB) and brings `body` of them
    std::string connect_cut(size_t body) {
        std::string p;
        p += '\x10';
        p += '\xC0';   // 200 000 as a variable byte integer: 0xC0 0x9A 0x0C
        p += '\x9A';
        p += '\x0C';
        p.append(body, '\0');
        return p;
    }

    net::connection send_to(const Broker& b, const std::string& bytes) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(b.port())));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        return *c;
    }
}

// 150 000 bytes of a CONNECT held while the session waits for the rest
// (within connect_timeout, 10 s), against 4: the session's read buffer is
// counted, its rise at least half the bytes that came (the count lags the
// truth by up to 64 KB a thread). Over the code before
// this package (63e36522b) it was a std::string the count does not see
TEST(MqttCountedFrames, ACONNECTBeingReadIsCounted) {
    Broker b;
    const std::string control = connect_cut(4);
    const std::string input = connect_cut(150000);
    const double per = sgcl_test::held_counted("mqtt connect", 8, 150000, [&](bool in) { return send_to(b, in ? input : control); },
                                               [&] { return b.b.connections(); });
    EXPECT_GE(per, 75000.0);   // half the bytes held: the count lags the truth by up to 64 KB a thread (plain_bytes.h)
}

// Connections let go of with such a CONNECT, their clients gone, the
// broker's end of each waited for: what they leave the sweep. The bound:
// 4 096 B a connection of the heap's whole figure (the heap's noise), at n
// and 4n
TEST(MqttCountedFrames, CONNECTsCutLeaveNoPlainMemory) {
    Broker b;
    const std::string control = connect_cut(4);
    const std::string input = connect_cut(150000);
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("mqtt connect", n, [&](bool in) {
            auto c = send_to(b, in ? input : control);
            (void)c.close();
            ASSERT_TRUE(test_wait::eventually([&] { return b.b.connections() == 0; }));
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}
