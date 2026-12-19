//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::client: what a request's frame holds of a proxy's answer to its
// CONNECT while the proxy is still sending the head (DESIGN 1433; the loop
// of tests/net/client_frames.h). The tunnel's opening gathers the proxy's
// head in a local across its reads (client.cpp, open_tunnel), up to
// max_response_header_bytes (1 MiB by default); on 6578f7a08 it was a
// std::string the collector's count does not see. The proxy is the test's
// own, by hand: the CONNECT read, then a head of 120 000 bytes begun (the
// control: its status line alone), never ended; the request and the client
// let go of by the program.
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <sgcl/net/http.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <string>

using namespace sgcl;
namespace http = sgcl::net::http;

namespace {
    constexpr size_t Sent = 120000;   // the head's bytes past its status line

    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input) {
        http::client c;
        c.proxy = http::proxy(string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port())));
        c.connect_timeout = std::chrono::seconds(60);   // a net: the dial waits for the proxy's head
        held.let_go(c.async_get(string("https://origin.test/")));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.take_through("\r\n\r\n"));   // the CONNECT
        ASSERT_TRUE(s.send("HTTP/1.1 200 Connection established\r\n"));
        if (input) {
            ASSERT_TRUE(s.send("X-Pad: "));
            static const std::string pad(Sent, 'p');   // the test's own: a managed copy would bring cycles
            ASSERT_TRUE(s.send(pad));
        }
        held.keep(s);
    }
}

// The bounds, a client: the count's rise at least half the head's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (120 044 bytes appended by reads of
// config::io_copy_buffer_size into a string that grows by doubling: at most
// twice what came); everything given back once the proxy's end closes. At
// k 8 and 32. On 6578f7a08 the local was a std::string: the rise is about 0
TEST(HttpClientFrames, ATunnelsOpeningInsideTheProxysHeadHoldsItCounted) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("http proxy head", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input); });
        EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
}
