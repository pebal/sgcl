//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): A11, the JSON-RPC stream link
// (net/jsonrpc/peer.h RpcStreamLink), its memory on today's code and the
// bound the fixed code must meet, derived in each test's comment; enabled
// with the fix (fix-mem-pb, DESIGN 561). Each prints one line
// "memory-survey A11: ...". The link is driven on this thread (its read() run on an executor
// of this thread, the peer's bytes written from a thread of their own), so
// the meter sees what it allocates: unmanaged in every build, managed in
// Debug. The suspicion's time part (a line rescanned from its start on
// every read, O(L^2 / 16 KB)) has no operation counter to count by, so
// only its memory is tested here (the time: stream_link.cpp).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/net/feed_connection.h>
#include <sgcl/async.h>
#include <sgcl/net/jsonrpc.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>

using namespace sgcl;

namespace {
    namespace rpc = sgcl::net::jsonrpc;
    namespace rd = sgcl::net::jsonrpc::detail;

    // The bytes written to `peer` in pieces of 16 KB (the link's read
    // block), each taken by the reader before the next (the ends in memory
    // are a rendezvous); the pieces are made on the writing thread
    void survey_rpc_send(const net::connection& peer, const std::string& bytes) {
        const std::string_view all(bytes);
        for (size_t at = 0; at < all.size(); at += 16384) {
            if (!peer.write(sgcl::string(all.substr(at, 16384)))) {
                return;
            }
        }
    }

    // One message read by a stream link of the framing given, its bytes
    // sent by another thread: the message's size, 0 for none
    size_t survey_rpc_read(const std::string& bytes, rpc::framing framing) {
        auto ends = net::connection::in_memory();
        const net::connection peer = ends.first;
        const net::connection near = ends.second;
        tracked_ptr<rd::RpcStreamLink> link = make_tracked<rd::RpcStreamLink>(near, framing, size_t(64) << 20);
        std::thread writer([&] { survey_rpc_send(peer, bytes); });
        async::executor ex;
        auto r = ex.run(link->read());
        writer.join();
        (void)peer.close();
        (void)near.close();
        return r && *r ? (*r)->size() : 0;
    }

    // This thread's unmanaged bytes held now (the meter's counters)
    int64_t survey_rpc_live() {
        return memory_meter_detail::start_thread().live;
    }
}

// memory survey A11: measured 43.7 KB peak, 53.3 KB allocated per 16 KB of a line message (Debug) on 675b0e0e2; fixed by fix-mem-pb (Debug numbers in the progress file)
// Content-Length framing, one message of L = n x 16 KB sent in 16 KB
// pieces: today each piece is appended to `_buf` (an std::string grown by
// doubling, unmanaged), then `string text(substr)` copies the message out
// (managed). Per 16 KB unit (n = 8 and 32): allocated about 2-4 L of the
// string's growth plus L of the copy, and at the peak the old and new room
// of the last growth plus the copy, about 4 L at n = 32. The fix (part 1):
// once the head is read, the body read straight into a string grown with
// IngressReserve{.declared = L, .arrived = buffered}: sizes doubling from
// 64 KiB, never past L, their sum under 2 L; the managed peak the meter
// reports is that total. Bound: 2.25 B a byte (the sum below 2 L and up to
// an eighth of size-class rounding), 36 KiB a 16 KB unit, peak and
// allocated. (fix-mem-pb: the rooms start at what arrived with the head
// plus 64 KiB, 81 896 B here, then double, each a range of whole pages of
// 64 KiB: at n = 8 two pages and L (3 pages), at n = 32 two, four and L
// (9): 2 B a byte between the two before rounding.)
TEST(JsonRpcMemorySurvey, A11_AMessageIsGatheredThenCopied) {
    auto gen = [](size_t n) {
        const size_t length = n * 16384;
        return "Content-Length: " + std::to_string(length) + "\r\n\r\n" + std::string(length, 'a');
    };
    auto f = [](const std::string& bytes) {
        return survey_rpc_read(bytes, rpc::framing::content_length);
    };
    ASSERT_EQ(f(gen(2)), size_t(2 * 16384));
    auto r = memory_linearity::measure(gen, f, memory_linearity::Options{.n = 8, .peak_per_unit = 36864, .allocated_per_unit = 36864});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("memory-survey A11: unit=16KB n=%zu factor=%zu peak_n=%zu peak_kn=%zu allocated_n=%zu allocated_kn=%zu peak_per_unit=%.1f allocated_per_unit=%.1f\n",
                r.n, r.o.factor, r.at_n.peak_bytes, r.at_kn.peak_bytes, r.at_n.allocated_bytes, r.at_kn.allocated_bytes, r.peak_per_unit, r.allocated_per_unit);
    std::fflush(stdout);
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey A11: measured 4.3 MB unmanaged kept after one 4 MiB line message on 675b0e0e2; fixed by fix-mem-pb: 0 B kept (Release)
// Line framing: one line of 4 MiB, then a message of 2 bytes. `_buf` is
// erased from its front but never shrunk, so the room of the largest
// message (8 MiB: 4 MiB + 1 doubled) stays with the connection. Measured:
// this thread's unmanaged bytes held after the small message against
// before the first read (the link's reads run on this thread's executor;
// the managed text of each message is dropped before). The fix (part 1):
// `_buf` given back (swapped with an empty string) after a message past
// 64 KiB when nothing is buffered. Bound: at most 64 KiB held.
//
// Warmed up by the same exchange on a link of its own first: under TSan
// (Debug, 2026-10-16) 2 runs alone of 3 held 65 720 and 65 736 B against
// 184 B in the third: a block of 64 KiB the process makes once and keeps
// (by its size the managed heap's page headers, HeaderSlab, taken on this
// thread when it is the first to need it), which fell on the measurement.
TEST(JsonRpcMemorySurvey, A11_TheBufferKeepsTheLargestMessage) {
    const size_t big = size_t(4) << 20;
    const std::string first = std::string(big, 'a') + "\n";
    const std::string second = "{}\n";
    struct Got {
        size_t first = 0, second = 0;
        int64_t held = 0;
    };
    auto exchange = [&]() {
        auto ends = net::connection::in_memory();
        const net::connection peer = ends.first;
        const net::connection near = ends.second;
        tracked_ptr<rd::RpcStreamLink> link = make_tracked<rd::RpcStreamLink>(near, rpc::framing::line, size_t(64) << 20);
        std::thread writer([&] {
            survey_rpc_send(peer, first);
            survey_rpc_send(peer, second);
        });
        async::executor ex;
        Got g;
        const int64_t live0 = survey_rpc_live();
        {
            auto r = ex.run(link->read());
            g.first = r && *r ? (*r)->size() : 0;
        }
        {
            auto r = ex.run(link->read());
            g.second = r && *r ? (*r)->size() : 0;
        }
        g.held = survey_rpc_live() - live0;
        writer.join();
        (void)peer.close();
        (void)near.close();
        return g;
    };
    (void)exchange();   // the warm-up (above)
    const Got g = exchange();
    std::printf("memory-survey A11: framing=line message=%zu retained_unmanaged=%lld\n", big, (long long)g.held);
    std::fflush(stdout);
    EXPECT_EQ(g.first, big);
    EXPECT_EQ(g.second, 2u);
    EXPECT_LE(g.held, int64_t(64) << 10) << "unmanaged bytes the link keeps after a message of " << big << " bytes";
}

// DESIGN 756: the link read its connection the waiting way (async_read):
// a frame of the connection's and one of the transport's for every read,
// however few bytes it gave, 1120 B a piece of one byte in Debug (the
// jsonrpc harness's input of 998 bytes read in pieces of one, 1.15 MB of
// managed memory on 9f6e3518c). Now the link tries the connection without
// a frame (ConnImpl::try_read) and awaits its readiness in its own frame,
// as the AMQP reader and the HTTP wire do, taking the waiting way only
// over a transport that cannot be tried: a piece costs nothing of the
// link's. Measured: one message of Content-Length n, fed to the link in
// pieces of one byte by a FeedConnection (frameless, as a socket is), its
// read run on this thread's executor so the meter sees it; the unit a
// byte of the body. The message's own cost: its string, read straight
// into its room (IngressReserve, DESIGN 561), under 2.25 B a byte as A11
// above says. Bound: 64 B a byte, the fuzzing's ratio for a parser
// (tests/fuzz/memory_bounds.txt), peak and allocated.
TEST(JsonRpcMemorySurvey, A11_APieceOfOneByteCostsTheLinkNoFrame) {
    auto gen = [](size_t n) {
        return "Content-Length: " + std::to_string(n) + "\r\n\r\n" + std::string(n, 'a');
    };
    auto f = [](const std::string& bytes) {
        tracked_ptr<rd::RpcStreamLink> link = make_tracked<rd::RpcStreamLink>(
            net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<sgcl_test::FeedConnection>(bytes, 1))),
            rpc::framing::content_length, size_t(1) << 20);
        async::executor ex;
        auto r = ex.run(link->read());
        return r && *r ? (*r)->size() : 0;
    };
    ASSERT_EQ(f(gen(5)), 5u);
    auto r = memory_linearity::measure(gen, f, memory_linearity::Options{.n = 2048, .peak_per_unit = 64, .allocated_per_unit = 64});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("memory-survey A11: pieces of one byte, n=%zu factor=%zu peak_n=%zu peak_kn=%zu allocated_n=%zu allocated_kn=%zu peak_per_unit=%.1f allocated_per_unit=%.1f\n",
                r.n, r.o.factor, r.at_n.peak_bytes, r.at_kn.peak_bytes, r.at_n.allocated_bytes, r.at_kn.allocated_bytes, r.peak_per_unit, r.allocated_per_unit);
    std::fflush(stdout);
    EXPECT_TRUE(r.ok) << r.describe();
}
