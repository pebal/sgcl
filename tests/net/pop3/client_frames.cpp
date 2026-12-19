//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// pop3::client: what list()'s frame holds of the server's listing while it
// waits for the UIDL answer (DESIGN 1433; the loop of tests/net/
// client_frames.h, its heap form). list reads the LIST body, then sends
// UIDL and waits for its answer, which the server may hold open
// (src/net/pop3/client.cpp, _co_list); on b14497113 the listing, an
// expected<std::string>, lived to the function's end. The server is the
// test's own, by hand: a greeting, CAPA answered (UIDL, no PIPELINING),
// LIST answered with a listing of 11 000 lines (the control: one), the UIDL
// read and never answered; the call and the client let go of by the
// program. The client's wire keeps its buffer's room past a message (its
// largest so far: package 1429's Pop3Wire::buf), so the control's CAPA
// carries as many bytes as the input's listing: both wires grow alike, and
// the figure, input less control, is what the frame holds of the listing.
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <sgcl/net/net.h>
#include <sgcl/net/pop3.h>

#include <chrono>
#include <string>

using namespace sgcl;
namespace pop3 = sgcl::net::pop3;

namespace {
    constexpr size_t Lines = 11000;   // the listing's lines: "n 1000\r\n", 120 894 bytes

    std::string listing_of(size_t n) {
        std::string body;
        for (size_t i = 1; i <= n; ++i) {
            body += std::to_string(i) + " 1000\r\n";
        }
        return body;
    }

    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input, size_t big) {
        pop3::client::options o;
        o.security = pop3::security::none;
        o.timeout = duration();   // none: the call waits for the server's answer
        auto connecting = async::spawn(pop3::client::async_connect(string("127.0.0.1:" + std::to_string(l.local_endpoint().port())), o));
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.send("+OK ready\r\n"));
        ASSERT_TRUE(s.take_through("CAPA\r\n"));
        std::string capa = "+OK\r\nUIDL\r\n";
        if (!input) {   // the control's wire grown as the input's: capabilities of the listing's bytes
            while (capa.size() < big) {
                capa += "X-FILLER-CAPABILITY\r\n";
            }
        }
        ASSERT_TRUE(s.send(capa + ".\r\n"));
        auto c = connecting.wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        held.let_go(c->async_list());   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        ASSERT_TRUE(s.take_through("LIST\r\n"));
        ASSERT_TRUE(s.send("+OK\r\n" + listing_of(input ? Lines : 1) + ".\r\n"));
        ASSERT_TRUE(s.take_through("UIDL\r\n")) << "the UIDL, sent once the listing is read";
        held.keep(s);
    }
}

// The bound, a client: the malloc heap less the count, input less control,
// under half the listing's bytes while the UIDL waits, so that no copy of
// the listing stays in the frame. On b14497113 the listing lived across the
// UIDL exchange: about its block, 131 072 B a client
TEST(Pop3ClientFrames, AListWaitingForItsUidlHoldsNoListing) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    const size_t big = listing_of(Lines).size();
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_heap("pop3 list listing", k, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input, big); });
        EXPECT_LT(f.per_client(k), double(big) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
    }
    (void)l->close();
}
