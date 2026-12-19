//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dtls client against net::dtls listener over loopback UDP: DTLS 1.3
// and 1.2, each suite, an echo of messages both ways.
#include <tests/types.h>
#include <tests/net/dtls/dtls_test.h>
#include <sgcl/async/async.h>
#include <tests/common/text_bytes.h>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

namespace {
    namespace dtls = sgcl::net::dtls;
    namespace tls = sgcl::net::tls;
    using namespace dtls_test;

    async::task<> echo(dtls::listener l, int n) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        for (int i = 0; i < n; ++i) {
            sgcl::vector<byte> buf(16384);
            auto got = co_await c->async_receive(buf.as_slice());
            if (!got) {
                break;
            }
            (void)co_await c->async_send(kept_bytes(span<const byte>(buf.data(), *got)));
        }
    }
}

TEST(DtlsLoopback, EchoBothVersions) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        auto sc = server();
        auto l = dtls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l) << str(l.error().message());
        auto served = async::spawn(echo(*l, 3));
        auto cc = client();
        cc.min_version = v;
        cc.max_version = v;
        auto c = dtls::connect(l->local_endpoint().to_string(), cc);
        ASSERT_TRUE(c) << str(c.error().message());
        EXPECT_EQ(c->state().version, v);
        for (int i = 0; i < 3; ++i) {
            std::string msg = "hello over DTLS " + std::to_string(i);
            ASSERT_TRUE(c->send(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size())));
            sgcl::vector<byte> buf(16384);
            auto n = c->receive(buf.as_slice());
            ASSERT_TRUE(n) << str(n.error().message());
            EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf.data()), *n), msg);
        }
        served.wait();
        ASSERT_TRUE(c->close());
        ASSERT_TRUE(l->close());
    }
}
