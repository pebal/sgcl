//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// nats's client turns its connection's switch of the read after a short
// read on (DESIGN 1436): its reader's read after a message goes to the
// readiness wait with no try, so a request makes no recv that finds nothing
// (the base made one a message read). Counted through the library's hook
// (tests/net/recv_count.h) on the requesting client's connection, the one
// to the server's port, and the responder's (both are clients of the same
// server); fails on the base, which has no hook.
#include <tests/types.h>
#include <tests/net/nats/server.h>
#include <tests/net/recv_count.h>

using namespace nats_test;

TEST(NatsShortRead, ARequestMakesNoRecvThatFindsNothing) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto rc = nats::client::connect(s.url()).value();
    auto service = rc.subscribe("echo").value();
    ASSERT_TRUE(rc.flush());
    auto responder = async::spawn([](nats::client rc, nats::subscription service) -> async::task<int> {
        int n = 0;
        for (;;) {
            auto m = co_await service.async_receive();
            if (!m) {
                co_return n;
            }
            ++n;
            (void)co_await rc.async_respond(*m, sgcl::string(str(m->text())));
        }
    }(rc, service));
    ASSERT_TRUE(nc.request("echo", "warm", std::chrono::seconds(30)));
    sgcl_test::RecvCount count(s.port());
    ASSERT_TRUE(count.hooked());
    constexpr int N = 400;
    int right = 0;
    for (int i = 0; i < N; ++i) {
        auto r = nc.request("echo", sgcl::string(std::to_string(i)), std::chrono::seconds(30));
        ASSERT_TRUE(r);
        right += str(r->text()) == std::to_string(i);
    }
    EXPECT_EQ(right, N);
    // two clients read a message each a request (the responder its request, the requester its reply)
    EXPECT_GE(count.reads(), long(2 * N));
    EXPECT_LE(count.would_wait(), long(N / 10)) << count.would_wait() << " recv calls found nothing in " << N << " requests";
    ASSERT_TRUE(rc.drain());
    EXPECT_EQ(responder.wait(), N + 1);
    EXPECT_TRUE(nc.close());
}
