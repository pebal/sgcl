//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// amqp's client turns its connection's switch of the read after a short
// read on (DESIGN 1436): its reader's read after an answer goes to the
// readiness wait with no try, so a get makes no recv that finds nothing
// (the base made one a get: 2.00 recv a get, one of them EAGAIN; package
// 1432's trace). Counted through the library's hook (tests/net/recv_count.h)
// on the client's connection, the one to the broker's port; fails on the
// base, which has no hook.
#include <tests/types.h>
#include <tests/net/amqp/server.h>
#include <tests/net/recv_count.h>

using namespace amqp_test;

TEST(AmqpShortRead, AGetMakesNoRecvThatFindsNothing) {
    Broker b;
    auto c = amqp::client::connect(b.url()).value();
    auto ch = c.open_channel().value();
    ASSERT_TRUE(ch.declare_queue("q"));
    constexpr int N = 400;
    for (int i = 0; i < N; ++i) {
        ASSERT_TRUE(ch.publish("", "q", sgcl::string(std::to_string(i))));
    }
    ASSERT_EQ(ch.declare_queue("q", {.passive = true})->messages, uint32_t(N));
    sgcl_test::RecvCount count(b.port());   // the client's connection: the one to the broker's port
    ASSERT_TRUE(count.hooked());
    int right = 0;
    for (int i = 0; i < N; ++i) {
        auto d = ch.get("q", true);
        ASSERT_TRUE(d && *d);
        right += str((*d)->text()) == std::to_string(i);
    }
    EXPECT_EQ(right, N);
    EXPECT_GE(count.reads(), long(N));
    EXPECT_LE(count.would_wait(), long(N / 20)) << count.would_wait() << " recv calls found nothing in " << N << " gets";
    EXPECT_TRUE(c.close());
}
