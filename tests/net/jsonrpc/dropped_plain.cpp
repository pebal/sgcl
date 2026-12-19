//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// jsonrpc::peer over a stream: what a link whose other side sent part of a
// message keeps in plain memory (DESIGN 1388, tests/net/dropped_plain.h). The
// bytes not framed yet (a line not ended, a head not ended) gather in the
// link's buffer, up to max_message (64 MiB by default), before any
// authentication; at 39f17e0a1 that buffer was plain memory the sweep alone
// gave back, and the link's end (the other side gone, an error, a refused
// message) did not give it back either (probe 1385's F2: 447 KB a link at 1
// MiB sent, 44.7 MB over 100 links in one cycle). A link the program let go
// of while its other side is still sending is let go of by the sweep: so
// the buffer is counted plain memory (DESIGN 1402; managed memory from
// package 1388 to it), which the collector's trigger counts, and the link's
// end gives it back besides.
//
// The connections are in-memory pairs, a rendezvous: a write returns once
// the reader took its bytes, so a write after the message's part returns
// once the link has appended that part to its buffer.
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <sgcl/async.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net/net.h>

#include <cstdio>
#include <string>

using namespace sgcl;

namespace {
    namespace rpc = sgcl::net::jsonrpc;

    rpc::peer::options line_framing() {
        rpc::peer::options o;
        o.framing = rpc::framing::line;
        return o;
    }

    // 256 KiB of a message whose line never ends, or a byte of one
    std::string part(bool input) {
        return input ? "{\"jsonrpc\":\"2.0\",\"method\":\"m\",\"params\":\"" + std::string(size_t(256) << 10, 'x') : std::string("{");
    }
}

// The other side sends part of a message and goes away: the link's read
// ends at the end of the stream, its peer ends (wait() returns), the
// program lets go of it. At 39f17e0a1 the buffer was kept to the sweep:
// this test fails there (69 635 B a link beyond the control as it printed
// there, 21 of the collector's cycles in its loops sweeping the rest of the
// 256 KiB). The bound: 4 096 B a link beyond the
// control (the heap's noise over a loop of a few dozen links), of the
// memory the trigger does not see and of the counted memory alike: the
// buffer is counted since DESIGN 1402, and the link gives it back when its
// reading ends, so a let-go taken out shows in the counted figure
TEST(JsonRpcDroppedPlain, ALinkEndedInsideAMessageLeavesNoPlainMemory) {
    const auto o = line_framing();
    auto d = sgcl_test::dropped_plain("jsonrpc ended", 32, [&](bool input) {
        auto ends = net::connection::in_memory();
        auto p = rpc::peer::connect(ends.second, o);
        ASSERT_TRUE(ends.first.write(string(part(input))));
        (void)ends.first.close();
        (void)p.wait();
    });
    EXPECT_LT(d.per_connection(), 4096.0) << "control " << d.control << " B, input " << d.input << " B over " << d.n << " links";
    EXPECT_LT(d.counted_per_connection(), 4096.0) << "counted: control " << d.control_counted << " B, input " << d.input_counted << " B over " << d.n << " links";
}

// The links still open, each with part of a message in its buffer: what a
// program that lets go of such a peer leaves to the sweep, while it holds
// them. The buffer is counted plain memory: none of it is plain memory the
// collector's trigger does not see, and the count holds it, a link's 256
// KiB at least (the heap's growth less the count's is the uncounted part);
// at 39f17e0a1 each link held its 256 KiB plain and uncounted (276 499 B a
// link as this test printed there: it fails there), and at c3b67f3ab
// managed, uncounted by the count of plain memory (it fails there on the
// count). The bound of the uncounted part: 4 096 B a link (the heap's
// noise), and 16 KiB more where the counted allocator puts its 16-byte
// size header before each block (sgcl::detail::counted_sized, a build with
// assertions): the buffer's 512 KiB then asks the system's allocator for
// 524 304 B, which it rounds to 540 672 (its pages of 16 KiB on macOS
// arm64), 16 368 B a link the count does not see (13 925 B a link as this
// test printed in that build); a block of 512 KiB alone is not rounded
TEST(JsonRpcDroppedPlain, ALinkInsideAMessageHoldsNoPlainMemory) {
    const auto o = line_framing();
    size_t counted = 0;
    auto held = [&](size_t n, bool input) {
        collector::force_collect(true);
        const size_t h0 = memory_meter::process_heap_in_use();
        const size_t p0 = counted_plain_bytes();
        vector<rpc::peer> peers;
        vector<net::connection> others;
        peers.reserve(n);
        others.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            auto ends = net::connection::in_memory();
            peers.push_back(rpc::peer::connect(ends.second, o));
            EXPECT_TRUE(ends.first.write(string(part(input))));
            EXPECT_TRUE(ends.first.write(string("x")));   // taken once the part is in the buffer
            others.push_back(ends.first);
        }
        const size_t h1 = memory_meter::process_heap_in_use();
        const size_t p1 = counted_plain_bytes();
        for (auto& c : others) {
            (void)c.close();
        }
        for (auto& p : peers) {
            (void)p.wait();
        }
        counted = p1 > p0 ? p1 - p0 : 0;
        const size_t heap = h1 > h0 ? h1 - h0 : 0;
        return heap > counted ? heap - counted : 0;
    };
    (void)held(4, true);
    const size_t n = 32;
    const size_t control = held(n, false);
    const size_t control_counted = counted;
    const size_t input = held(n, true);
    const size_t input_counted = counted;
    const double per = input > control ? double(input - control) / double(n) : 0.0;
    const double per_counted = input_counted > control_counted ? double(input_counted - control_counted) / double(n) : 0.0;
    std::printf("dropped-plain jsonrpc held: n=%zu control=%zu input=%zu counted_control=%zu counted_input=%zu per_connection=%.0f counted_per_connection=%.0f\n", n, control,
                input, control_counted, input_counted, per, per_counted);
    const double bound = sgcl::detail::counted_sized ? 4096.0 + 16384.0 : 4096.0;
    EXPECT_LT(per, bound) << "control " << control << " B, input " << input << " B over " << n << " links";
    EXPECT_GE(per_counted, double(size_t(256) << 10)) << "counted: control " << control_counted << " B, input " << input_counted << " B over " << n << " links";
}
