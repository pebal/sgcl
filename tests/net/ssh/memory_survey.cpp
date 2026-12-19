//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions of net::ssh shown
// on the code as it is, each test stating the bound the fixed code must
// meet. B6: the transport's read buffer sized to a packet's declared length
// before its bytes arrive, and kept at the largest packet's size after it;
// B18: a channel's input buffer keeps the capacity of its largest backlog.
// Both are unmanaged per-connection buffers (std::vector), read here as
// capacities on the test thread after the connection (a ServerConn over a
// transport fed from a string, as audit_fixes.cpp drives it) did its reads
// on the scheduler's threads: what is counted is the buffer itself, not
// the thread's allocations. Disabled until the fix; the coordinator runs
// them by name.
#include <tests/net/ssh/audit_helpers.h>
#include <src/net/ssh/server_state.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/detail/checked.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <cstdio>
#include <string>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace sgcl_ssh_audit;
namespace d = sgcl::net::ssh::detail;

namespace {
    // The 4 bytes of a packet's length field (big-endian)
    std::string ssh_survey_length(uint32_t n) {
        std::string s;
        s.push_back(char(n >> 24));
        s.push_back(char(n >> 16));
        s.push_back(char(n >> 8));
        s.push_back(char(n));
        return s;
    }

    // A plaintext IGNORE packet (RFC 4253 §11.2) carrying `n` bytes
    std::string ssh_survey_ignore(size_t n) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgIgnore).string(std::string(n, 'x'));
        return plain_packet(b);
    }
}

// memory survey B6: measured 256 KiB read buffer for a 64-byte stalled header on 675b0e0e2; enable with the fix
// A peer that sends the length field of a packet of the first exchange
// declaring 262140 bytes (the largest one there: 4 + 262140 is a multiple of
// the plaintext's block of 8, and 262140 <= MaxPacketLength = 256 KiB), then
// 60 bytes of its body, then stalls (here: ends). co_fill(total) resizes the
// read buffer to the declared total (262144 B, zero-filled) before reading.
// The fix grows the buffer with IngressReserve{.declared = total, .arrived =
// have}: initial() = min(declared, arrived + IngressSlack), so with 64 bytes
// here the buffer is at most IngressSlack (64 KiB) + the 64 bytes that came;
// today it is 262144 (resize from 64 KiB to 262144: libc++ recommends
// max(2 x 65536, 262144) = 262144). What is counted: rbuf.capacity(), the
// connection's own unmanaged buffer, read on the test thread after the read
// (on a scheduler thread) ended at the input's end.
TEST(SshMemorySurvey, B6_AStalledHeaderTakesTheDeclaredPacket) {
    const uint32_t declared = d::MaxPacketLength - 4;
    std::string input = ssh_survey_length(declared);
    input.append(60, '\0');   // the padding length and the first bytes of the body
    auto f = feed(input);
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    auto r = c->co_read_packet().wait();
    const size_t capacity = c->t->rbuf.capacity();
    const size_t size = c->t->rbuf.size();
    std::printf("memory-survey B6: input=%zu declared=%u rbuf_size=%zu rbuf_capacity=%zu bound=%zu\n", input.size(), declared, size, capacity,
                size_t(sgcl::detail::IngressSlack) + input.size());
    c->fail_with(io::error(io::errc::closed, "test"));
    EXPECT_FALSE(r);   // the input ended inside the packet
    EXPECT_LE(capacity, size_t(sgcl::detail::IngressSlack) + input.size());
}

// The fix of B6 on packets that do come (fix-mem-pa): the read buffer
// grows only when full, to twice the bytes held and never past the packet,
// so packets of every size around its steps (64 KiB at first, then 128 and
// 256) are read whole and in order: IGNOREs of 16 bytes, 64 KiB - 64,
// 64 KiB + 100, 100 000, 200 000 and 256 KiB - 512, one after another, then
// a small one; each payload its own bytes
TEST(SshMemorySurvey, B6_PacketsOfEverySizeAreReadWhole) {
    const size_t sizes[] = {16, 65536 - 64, 65536 + 100, 100000, 200000, d::MaxPacketLength - 512, 16};
    std::string input;
    for (size_t n : sizes) {
        input += ssh_survey_ignore(n);
    }
    auto f = feed(input);
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    for (size_t n : sizes) {
        auto p = c->co_read_packet().wait();
        ASSERT_TRUE(p) << n;
        ASSERT_EQ(p->n, 1 + 4 + n) << n;
        EXPECT_EQ(p->view().substr(5), std::string(n, 'x')) << n;
    }
    std::printf("memory-survey B6: packets read whole, the buffer at %zu\n", c->t->rbuf.capacity());
    EXPECT_LE(c->t->rbuf.capacity(), size_t(d::MaxPacketLength) + 64);
    c->fail_with(io::error(io::errc::closed, "test"));
}

// memory survey B6: measured 256 KiB kept after one large packet on 675b0e0e2; enable with the fix
// One real packet of the largest size (an IGNORE of 256 KiB - 512 bytes,
// sealed in the clear: its total below MaxPacketLength + 4 whatever padding
// the sealing picks), then a small one (IGNORE of 16 bytes), then the end.
// Today the buffer keeps the big packet's size for the connection's life
// (nothing cuts it back). The fix swaps it back to 64 KiB once it is empty
// (rpos == rend at the next fill); after the small packet the buffer then
// holds at most IngressSlack plus the small packet that came after it. The
// third read (the end of the input) is the fill at which an emptied buffer
// is cut back. Counted: rbuf.capacity() as above.
TEST(SshMemorySurvey, DISABLED_B6_TheReadBufferKeepsTheLargestPacket) {
    const std::string big = ssh_survey_ignore(d::MaxPacketLength - 512);
    const std::string small = ssh_survey_ignore(16);
    auto f = feed(big + small);
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    auto p1 = c->co_read_packet().wait();
    ASSERT_TRUE(p1);
    EXPECT_EQ(p1->n, size_t(1 + 4 + d::MaxPacketLength - 512));
    const size_t after_big = c->t->rbuf.capacity();
    auto p2 = c->co_read_packet().wait();
    ASSERT_TRUE(p2);
    EXPECT_EQ(p2->n, size_t(1 + 4 + 16));
    auto p3 = c->co_read_packet().wait();
    EXPECT_FALSE(p3);   // the end of the input
    const size_t retained = c->t->rbuf.capacity();
    const size_t bound = size_t(sgcl::detail::IngressSlack) + small.size();
    std::printf("memory-survey B6: input=%zu big_packet=%zu small_packet=%zu capacity_after_big=%zu retained=%zu bound=%zu\n", big.size() + small.size(), big.size(),
                small.size(), after_big, retained, bound);
    c->fail_with(io::error(io::errc::closed, "test"));
    EXPECT_LE(retained, bound);
}

// memory survey B18: measured 16 MiB kept by 8 channels (2 MiB each) after a backlog on 675b0e0e2; fixed by fix-mem-pb: 800 B kept by the 8 (Release)
// 8 channels of one connection, each receiving its whole window (2 MiB, the
// default ConnSettings::window, OpenSSH's) in 64 packets of 32 KiB (the
// default max_packet), which the program reads (co_channel_read, 64 KiB at a
// time), then 100 bytes more, also read. _deliver_locked appends to
// in[stream] (a vector's growth, 32 KiB doubling to 2 MiB: std::vector then,
// a vector of counted plain memory since DESIGN 1402) and, once all was read,
// only cleared it: each channel kept 2 MiB of capacity while it idled.
// The fix swaps the buffer for an empty one when it is read out and its
// capacity is past 64 KiB, so after the small burst each channel holds at
// most 64 KiB: 8 x 64 KiB for the 8 (today 8 x 2 MiB). Counted: the sum of
// in[0].capacity() over the channels, read on the test thread.
TEST(SshMemorySurvey, B18_AChannelKeepsItsLargestBacklog) {
    constexpr size_t Channels = 8;
    const uint32_t window = d::ConnSettings().window;
    const uint32_t packet = d::ConnSettings().max_packet;
    auto f = feed();
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    c->authenticated.store(true);
    vector<tracked_ptr<d::ChannelImpl>> channels;
    for (size_t i = 0; i < Channels; ++i) {
        channels.push_back(make_tracked<d::ChannelImpl>(tracked_ptr<d::SshConn>(c), uint32_t(i), "session", window, packet));
    }
    const std::string chunk(packet, 'b');
    const std::string tail(100, 't');
    vector<byte> buf(65536);
    size_t read_total = 0;
    for (auto& ch : channels) {
        for (size_t sent = 0; sent + packet <= window; sent += packet) {
            ASSERT_TRUE(ch->deliver(0, reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size()));
        }
        for (size_t got = 0; got < window;) {
            auto n = d::SshConn::co_channel_read(tracked_ptr<d::SshConn>(c), ch, 0, buf.as_slice()).wait();
            ASSERT_TRUE(n);
            ASSERT_GT(*n, 0u);
            got += *n;
            read_total += *n;
        }
        ASSERT_TRUE(ch->deliver(0, reinterpret_cast<const uint8_t*>(tail.data()), tail.size()));
        auto n = d::SshConn::co_channel_read(tracked_ptr<d::SshConn>(c), ch, 0, buf.as_slice()).wait();
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, tail.size());
        read_total += *n;
    }
    size_t retained = 0;
    size_t largest = 0;
    for (auto& ch : channels) {
        std::lock_guard<std::mutex> g(ch->m);
        retained += ch->in[0].capacity();
        largest = std::max(largest, ch->in[0].capacity());
    }
    const size_t bound = Channels * 65536;
    std::printf("memory-survey B18: channels=%zu window=%u read=%zu retained=%zu per_channel_max=%zu bound=%zu\n", Channels, window, read_total, retained, largest, bound);
    c->fail_with(io::error(io::errc::closed, "test"));
    EXPECT_LE(retained, bound);
}
