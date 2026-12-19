//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// amqp::client: what a client leaves in plain memory for the collector's
// sweep when it is let go of with a full outbox against a broker that does
// not read (DESIGN 1413, tests/net/dropped_plain.h). Publications without
// confirms go to the connection's outbox, which the flusher writes; past
// AmqpOutboxLimit (4 MiB) a publication waits for room. A broker that takes
// nothing more fills the socket, the flusher's write waits past the
// options' timeout and ends the connection. At f20a17078 the outbox and the
// flusher's block (std::string) stayed with the connection's state to its
// sweep, up to 4 MiB and more a client, uncounted (probe 1385's row); now
// both are counted and given back at the connection's end.
#include <tests/net/amqp/server.h>
#include <tests/net/dropped_plain.h>

#include <chrono>
#include <string>

using namespace amqp_test;

namespace {
    // One client: connected, a channel open; with input, 64 KiB
    // publications until one fails (the broker deaf once the channel is open:
    // the outbox past its limit, the flusher's write past the timeout), then
    // the client let go of unclosed; the control publishes one and closes.
    // A publication's failure comes from the connection's end, after which
    // nothing of its output is held (client.cpp: amqp_end, amqp_flusher)
    void one(Broker& b, bool input) {
        b.deaf = false;
        amqp::client::options o;
        o.timeout = std::chrono::seconds(1);   // the write's wait, what ends the client with input (and the handshake's bound: a second of loopback round trips)
        auto c = amqp::client::connect(b.url(), o);
        ASSERT_TRUE(c.has_value()) << c.error().message();
        auto ch = c->open_channel();
        ASSERT_TRUE(ch.has_value()) << ch.error().message();
        static const std::string body(65536, 'b');   // the test's buffer: a managed one a client would bring cycles
        const span<const byte> bytes(reinterpret_cast<const byte*>(body.data()), body.size());
        if (!input) {
            ASSERT_TRUE(ch->publish("", "q", bytes));
            (void)c->close();
            return;
        }
        b.deaf = true;
        int sent = 0;
        for (; sent < 4000; ++sent) {
            if (!ch->publish("", "q", bytes)) {
                break;
            }
        }
        ASSERT_LT(sent, 4000) << "a publication failed once the broker took nothing more";
        ASSERT_GT(sent, 64) << "the outbox filled to its limit first (4 MiB of 64 KiB publications)";
    }
}

// The bound: 4 096 B a client beyond the control, counted or not (the
// heap's noise over a loop of a few dozen clients), against an outbox of 4
// MiB and more a client. At f20a17078 this test fails: each client's outbox
// and its flusher's block left to the sweep
TEST(AmqpDroppedPlain, ClientsLetGoOfWithAFullOutboxLeaveNoPlainMemory) {
    Broker b;
    auto d = sgcl_test::dropped_plain("amqp outbox", 8, [&](bool input) { one(b, input); }, 2);
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " clients";
    EXPECT_LT(d.per_connection(), 4096.0) << "uncounted: control " << d.control << " B, input " << d.input << " B";
}
