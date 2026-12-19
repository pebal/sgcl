//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// socks5::server: what a BIND whose client sent bytes during the wait for
// its peer leaves in plain memory for the collector's sweep (DESIGN 1388,
// tests/net/dropped_plain.h). The bytes a client sends while its BIND waits
// are kept for the peer, at most Socks5BindWait::Max (64 KiB) and one more;
// at 39f17e0a1 they lay in the wait's record, which the sweep alone let go
// of (probe 1385's A1, argued; measured here).
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <sgcl/net/net.h>
#include <sgcl/net/socks5.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    struct Proxy {
        net::socks5::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Proxy(net::socks5::server s) : srv(s) {
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Proxy() {
            srv.close();
            (void)serving.wait();
        }
    };

    // One BIND (RFC 1928 §4, to 0.0.0.0: any peer): the greeting, the
    // request, its first reply; then, with input, 66 000 bytes, past what
    // the wait keeps (its end); our end of writing, the server's answers
    // read to its close, the server's end of the client waited for (its
    // count, never a time: the 60 s is a net)
    void one(const Proxy& p, bool input) {
        auto c = net::tcp::connect(p.listener.local_endpoint().to_string());
        ASSERT_TRUE(c);
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        const uint8_t hello[] = {0x05, 0x01, 0x00};
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(hello), sizeof hello)));
        vector<byte> two(2);
        ASSERT_TRUE(c->read_full(two.as_slice()));
        const uint8_t bind[] = {0x05, 0x02, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bind), sizeof bind)));
        vector<byte> head(10);
        ASSERT_TRUE(c->read_full(head.as_slice()));
        ASSERT_EQ(uint8_t(head[1]), 0x00);
        if (input) {
            // from a buffer of the test's: a managed copy (66 000 bytes a
            // client) would bring the collector's cycle that sweeps what the
            // loop measures
            static const std::string early(66000, 'e');
            ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(early.data()), early.size())));
        }
        (void)c->close_write();
        std::byte b[4096];
        for (;;) {
            auto n = c->read(b);
            if (!n || *n == 0) {
                break;
            }
        }
        (void)c->close();
        const auto limit = std::chrono::steady_clock::now() + 60s;
        while (p.srv.connections() != 0) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "a client still served after 60 s";
            }
            std::this_thread::sleep_for(200us);
        }
    }

    // One BIND whose peer never comes and whose client stays: the greeting,
    // the request, its first reply; with input, 60 000 bytes, within what
    // the wait keeps; then nothing until the server's wait for the peer
    // ends at its timeout (the reply 0x06, TTL expired, RFC 1928 §6) and it
    // closes; the server's end of the client waited for (its count)
    void one_unmet(const Proxy& p, bool input) {
        auto c = net::tcp::connect(p.listener.local_endpoint().to_string());
        ASSERT_TRUE(c);
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        const uint8_t hello[] = {0x05, 0x01, 0x00};
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(hello), sizeof hello)));
        vector<byte> two(2);
        ASSERT_TRUE(c->read_full(two.as_slice()));
        const uint8_t bind[] = {0x05, 0x02, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bind), sizeof bind)));
        vector<byte> head(10);
        ASSERT_TRUE(c->read_full(head.as_slice()));
        ASSERT_EQ(uint8_t(head[1]), 0x00);
        if (input) {
            static const std::string early(60000, 'e');   // the test's buffer, as one() says
            ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(early.data()), early.size())));
        }
        vector<byte> second(10);
        ASSERT_TRUE(c->read_full(second.as_slice()));
        EXPECT_EQ(uint8_t(second[1]), 0x06) << "the wait for the peer ended at its timeout";
        std::byte b[4096];
        for (;;) {
            auto n = c->read(b);
            if (!n || *n == 0) {
                break;
            }
        }
        (void)c->close();
        const auto limit = std::chrono::steady_clock::now() + 60s;
        while (p.srv.connections() != 0) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "a client still served after 60 s";
            }
            std::this_thread::sleep_for(200us);
        }
    }
}

// The wait's other end, its timeout (DESIGN 1413): the client's bytes kept
// for a peer that never came are taken by the BIND's frame as the wait ends
// and given back with it; the record keeps none for the sweep. The bound of
// the test below, over 8 BINDs of half a second's wait each (the server's timeout,
// which also bounds the greeting and the request: 500 ms of loopback round
// trips). The frame's own copy lives until the frame ends, a coroutine's
// local (DESIGN 1397: the frame is a managed object, swept with it only
// when the frame itself is let go of unfinished, which a BIND's frame never
// is: it runs to its end)
TEST(Socks5DroppedPlain, ABindWhosePeerNeverComesLeavesNoPlainMemory) {
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the memory a BIND leaves, not of who is served (DESIGN 1465)
    s.max_connections_per_address = 0;
    s.timeout = std::chrono::milliseconds(500);
    Proxy p(s);
    auto d = sgcl_test::dropped_plain("socks5 bind unmet", 8, [&](bool input) { one_unmet(p, input); }, 2);
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " binds";
    EXPECT_LT(d.per_connection(), 4096.0) << "uncounted: control " << d.control << " B, input " << d.input << " B";
}

// The bound: 4 096 B a BIND beyond the control (the heap's noise over a
// loop of a few dozen clients). At 39f17e0a1 this test fails: 43 540 B a
// BIND beyond the control, as it printed there (each client's 66 000 bytes
// in a wait's record, part of them swept by the collector's cycles in the
// loops)
TEST(Socks5DroppedPlain, ABindsEarlyBytesLeaveNoPlainMemory) {
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the memory a BIND leaves, not of who is served (DESIGN 1465)
    s.max_connections_per_address = 0;
    Proxy p(s);
    auto d = sgcl_test::dropped_plain("socks5 bind", 32, [&](bool input) { one(p, input); });
    EXPECT_LT(d.per_connection(), 4096.0) << "control " << d.control << " B, input " << d.input << " B over " << d.n << " binds";
    EXPECT_LT(d.counted_per_connection(), 4096.0) << "counted: control " << d.control_counted << " B, input " << d.input_counted << " B over " << d.n << " binds";
}
