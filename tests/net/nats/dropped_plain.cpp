//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// nats::client: what a client leaves in plain memory for the collector's
// sweep when it is let go of with a full outbox against a server that does
// not read (DESIGN 1413, tests/net/dropped_plain.h). Publications go to the
// connection's outbox, which the flusher writes; past NatsOutboxLimit (4
// MiB) a publication waits for room. A server that takes nothing fills the
// socket, the flusher's write waits past the options' timeout and ends the
// connection. At f20a17078 the outbox and the flusher's block (std::string)
// stayed with the connection's state to its sweep, up to 4 MiB and more a
// client, uncounted (probe 1385's row); now both are counted and given back
// at the connection's end. The server is the test's own, by hand: INFO, the
// client's CONNECT and PING read, PONG; then nothing read.
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <sgcl/net/net.h>
#include <sgcl/net/nats.h>

#include <chrono>
#include <string>

using namespace sgcl;
namespace nats = sgcl::net::nats;

namespace {
    // The connection's handshake on the server's side: INFO written, read
    // up to the client's PING, PONG written
    bool greet(net::connection& c) {
        const std::string info = "INFO {\"server_id\":\"t\",\"version\":\"2.10.0\",\"proto\":1,\"max_payload\":1048576,\"headers\":true}\r\n";
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(info.data()), info.size()))) {
            return false;
        }
        std::string got;
        while (got.find("PING\r\n") == std::string::npos) {
            char b[4096];
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
            if (!n || *n == 0) {
                return false;
            }
            got.append(b, *n);
        }
        const std::string pong = "PONG\r\n";
        return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(pong.data()), pong.size())));
    }

    // One client: connected; with input, 64 KiB publications until one
    // fails (the server reads nothing after the handshake: the outbox past
    // its limit, the flusher's write past the timeout), then the client let
    // go of unclosed; the control publishes one and closes. A publication's
    // failure comes from the connection's end, after which nothing of its
    // output is held (client.cpp: nats_end, nats_flusher)
    void one(const net::listener& l, bool input) {
        nats::client::options o;
        o.timeout = std::chrono::seconds(1);   // the write's wait, what ends the client with input (and the handshake's bound)
        o.ping_interval = duration::zero();     // no PINGs: the write's wait alone ends it
        auto connecting = async::spawn(nats::client::async_connect(string(std::string("nats://") + std::string(l.local_endpoint().to_string().as_string_view())), o));
        auto served = l.accept();
        ASSERT_TRUE(served.has_value());
        served->set_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        ASSERT_TRUE(greet(*served));
        auto c = connecting.wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        static const std::string body(65536, 'b');   // the test's buffer: a managed one a client would bring cycles
        if (!input) {
            ASSERT_TRUE(c->publish("s", std::string_view(body)));
            (void)c->close();
            (void)served->close();
            return;
        }
        int sent = 0;
        for (; sent < 4000; ++sent) {
            if (!c->publish("s", std::string_view(body))) {
                break;
            }
        }
        (void)served->close();
        ASSERT_LT(sent, 4000) << "a publication failed once the server read nothing";
        ASSERT_GT(sent, 64) << "the outbox filled to its limit first (4 MiB of 64 KiB publications)";
    }
}

// The bound: 4 096 B a client beyond the control, counted or not (the
// heap's noise over a loop of a few dozen clients), against an outbox of 4
// MiB and more a client. At f20a17078 this test fails: each client's outbox
// and its flusher's block left to the sweep
TEST(NatsDroppedPlain, ClientsLetGoOfWithAFullOutboxLeaveNoPlainMemory) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    auto d = sgcl_test::dropped_plain("nats outbox", 8, [&](bool input) { one(*l, input); }, 2);
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " clients";
    EXPECT_LT(d.per_connection(), 4096.0) << "uncounted: control " << d.control << " B, input " << d.input << " B";
    (void)l->close();
}
