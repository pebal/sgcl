//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): B9, the AMQP client's reader
// accumulating a body of many frames in an unmanaged std::string (grown by
// std::string's doubling, not by the size the content header declares),
// copying it whole into the delivery's managed string and keeping the
// std::string's capacity on the channel afterwards. The reader
// (detail::amqp_read_loop) runs over a transport fed from strings in
// pieces (a read never crosses a piece's end), with a channel made by hand;
// the transport starts a memory_meter on the reader's thread at its first
// read and stops it at the end of the input, so the meter counts the
// reader's own allocations (one thread: a read loop that never waits stays
// on its worker; the test says so when it did not). Enabled with the fix
// (fix-mem-pb, DESIGN 561).
#include <tests/types.h>
#include <src/net/amqp/detail/codec.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/amqp.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/amqp/client_state.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;

namespace {
    namespace ad = sgcl::net::amqp::detail;
    namespace amqp = sgcl::net::amqp;

    // A transport whose reads are the pieces given, in order (a read never
    // crosses a piece's end), then the end; writes taken and dropped. The
    // reader's thread is metered from its first read to the end: the
    // thread's unmanaged bytes held when each piece starts, its peak and
    // what it allocated
    class AmqpSurveyFeed final : public net::detail::ConnImpl {
    public:
        using families = sgcl::families<io::family::closer>;

    public:
        explicit AmqpSurveyFeed(std::vector<std::string> pieces)
        : piece_live(pieces.size(), 0)
        , _pieces(std::move(pieces)) {
        }

        std::optional<memory_meter> meter;
        std::vector<int64_t> piece_live;   // the reader thread's live unmanaged bytes at each piece's first read
        int64_t base_live = 0;             // ... at the first read
        int64_t end_live = 0;              // ... at the end of the input
        std::thread::id thread;
        bool moved = false;                // a read on another thread than the first
        bool ended = false;

        expected<size_t, io::error> raw_read(span<byte> buffer) override {
            return _read(buffer);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> buffer) noexcept override {
            co_return _read(buffer);
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            return data.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            co_return data.size();
        }

        // the read loop's end closes the connection (amqp_end), on the
        // reading thread, a loop that ends before the read past the last
        // piece too (a malformed input): the meter is stopped there
        expected<void, io::error> close() noexcept override {
            _stop_meter();
            _closed.store(true);
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed.load();
        }

        expected<void, io::error> close_write() override {
            return {};
        }

        void set_deadline(int, time_point) noexcept override {
        }

        time_point deadline(int) const noexcept override {
            return time_point();
        }

        net::endpoint remote_endpoint() const noexcept override {
            return net::endpoint();
        }

        sgcl::string describe() const noexcept override {
            return sgcl::string("feed");
        }

    private:
        static int64_t _live() noexcept {
            auto* k = memory_meter_detail::thread_counters();
            return k ? k->live.load(std::memory_order_relaxed) : 0;
        }

        // The meter stopped at every end of the read loop, on the thread it
        // measures, never left to the sweep, which would stop it on a
        // collector thread while a later meter runs on that worker (DESIGN
        // 1126); a loop that moved to another thread abandons it (the test
        // then skips)
        void _stop_meter() noexcept {
            if (!meter) {
                return;
            }
            if (std::this_thread::get_id() == thread && !moved) {
                meter->stop();
            } else {
                meter->abandon();
            }
        }

        size_t _read(span<byte> buffer) {
            if (!meter) {
                thread = std::this_thread::get_id();
                meter.emplace();
                base_live = _live();
            } else if (std::this_thread::get_id() != thread) {
                moved = true;
            }
            if (_piece >= _pieces.size()) {
                if (!ended) {
                    ended = true;
                    end_live = _live();
                    _stop_meter();
                }
                return 0;
            }
            if (_at == 0) {
                piece_live[_piece] = _live();
            }
            const std::string& p = _pieces[_piece];
            const size_t n = std::min(buffer.size(), p.size() - _at);
            std::copy(p.data() + _at, p.data() + _at + n, reinterpret_cast<char*>(buffer.data()));
            _at += n;
            if (_at == p.size()) {
                ++_piece;
                _at = 0;
            }
            return n;
        }

        std::vector<std::string> _pieces;
        size_t _piece = 0;
        size_t _at = 0;
        std::atomic<bool> _closed{false};
    };

    // basic.deliver on a channel (0-9-1 §1.8.3.9): consumer tag, delivery
    // tag, redelivered, exchange, routing key
    void amqp_survey_deliver(std::string& out, uint16_t channel, uint64_t tag) {
        size_t at = ad::amqp_method_begin(out, channel, ad::m::basic_deliver);
        ad::AmqpWriter w(out);
        w.shortstr("survey");
        w.u64(tag);
        w.bit(false);
        w.shortstr("ex");
        w.shortstr("rk");
        w.finish();
        ad::amqp_frame_end(out, at);
    }

    // A delivery of `n` bytes on channel 1 in body frames of 4096 bytes
    // (frame_max 4104: the 7 bytes of a frame's head and its end octet)
    std::string amqp_survey_message(uint64_t tag, size_t n) {
        std::string out;
        amqp_survey_deliver(out, 1, tag);
        const std::string body(n, 'm');
        EXPECT_EQ(ad::amqp_content(out, 1, amqp::properties{}, body, 4096 + 8), ad::AmqpContent::ok);
        return out;
    }

    // A connection's state over the feed with channel 1 open (and the
    // consumer given, subscribed), its reader run to the end of the input;
    // the channel's state for the test to look at
    tracked_ptr<ad::AmqpChannelState> amqp_survey_read(const tracked_ptr<AmqpSurveyFeed>& f, const tracked_ptr<ad::AmqpConsumerState>& consumer = {}) {
        tracked_ptr s = make_tracked<ad::AmqpConnState>();
        s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
        s->server = sgcl::string("feed");
        tracked_ptr ch = make_tracked<ad::AmqpChannelState>();
        ch->id = 1;
        ch->conn = s;
        s->channels[uint16_t(1)] = ch;
        if (consumer) {
            ch->consumers[consumer->tag] = consumer;
        }
        ad::amqp_read_loop(s, {}).wait();
        return ch;
    }
}

// memory survey B9: measured 6.6 MB peak, 8.8 MB allocated (unmanaged) for a 4 MiB body on 675b0e0e2; fixed by fix-mem-pb: 69.6 KB peak (Release; see the bound)
// One delivery of 4 MiB in 1024 body frames of 4 KiB. Today the reader
// appends each frame to ch->body, a std::string grown by doubling (not by
// the body size the content header declares), so at its last growth it
// holds the old 2 MiB and the new 4 MiB at once (1.5 x the body), then
// copies it whole into the delivery's managed string (string(ch->body)).
// The fix (part 1: IngressReserve on the content header's body size, the
// body built in the delivery's own managed string, no copy) leaves the
// reader's unmanaged memory to its read buffer: a 16 KiB block appended to
// at most one unfinished frame of 4104 bytes, under 2 x 20488 with
// std::string's growth: at most 64 KiB, against >= 6 MiB today. Counted:
// the reader thread's unmanaged peak (the meter the transport started at
// the first read; Release and Debug). The managed bytes it allocated are
// printed (Debug only): today the copy, 4 MiB; after the fix the body's
// own buffer, at most about 2 x 4 MiB with IngressReserve's doubling.
TEST(AmqpMemorySurvey, B9_ABodyIsAccumulatedThenCopied) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this program";
    }
    constexpr size_t N = size_t(4) << 20;
    {
        // a delivery first, unmeasured: the thread's and the engine's
        // state made once (130 KB more when this test runs first)
        tracked_ptr warm = make_tracked<AmqpSurveyFeed>(std::vector<std::string>{amqp_survey_message(1, 100000)});
        (void)amqp_survey_read(warm);
    }
    tracked_ptr f = make_tracked<AmqpSurveyFeed>(std::vector<std::string>{amqp_survey_message(1, N)});
    auto ch = amqp_survey_read(f);
    ASSERT_TRUE(f->ended);
    if (f->moved) {
        GTEST_SKIP() << "the read loop moved between threads: the meter on its first thread saw a part of it";
    }
    const size_t peak = f->meter->unmanaged().peak_bytes;
    const size_t allocated = f->meter->unmanaged().allocated_bytes;
    const size_t managed = f->meter->managed().allocated_bytes;
    // (fix-mem-pb: measured 69 632 and, run alone, 135 392 after the fix;
    // past the reader's own bytes it is not the reader's: the managed
    // body's pages take their headers from the engine's header slab, blocks
    // of 64 KiB from operator new kept for the process (sgcl/core/detail/
    // header_slab.h), which the meter counts as unmanaged. The body's rooms
    // add up to under 2 x 4 MiB, 128 pages of 64 KiB, whose headers took
    // one block, or two when the block in use was partly taken (measured;
    // the header's size is the engine's). Bound: the reader's 64 KiB and
    // three slab blocks, one of margin.)
    const size_t bound = 65536 + 3 * 65536;
    std::printf("memory-survey B9: input=%zu body=%zu peak=%zu allocated=%zu managed_allocated=%zu body_capacity=%zu bound=%zu\n", N + N / 4096 * 8, N, peak, allocated, managed,
                ch->body.capacity(), bound);
    EXPECT_LE(peak, bound);
}

// memory survey B9: measured 4.2 MB body buffer kept by the channel on 675b0e0e2; fixed by fix-mem-pb: 0 kept
// The same 4 MiB delivery, then a small one of 6000 bytes in two frames (a
// body of more than one frame goes through ch->body), then the end. Today
// ch->body is cleared after each delivery and keeps its capacity (>= 4
// MiB) for the channel's life. The fix releases it after the delivery
// (swap, or the body built in the delivery itself): what the channel holds
// then is at most what one frame's growth needs, bounded here by the same
// 64 KiB as the read buffer above (0 when the body is not kept on the
// channel at all). Counted: ch->body.capacity(), the channel's unmanaged
// buffer, read on the test thread after the reader ended.
TEST(AmqpMemorySurvey, B9_TheChannelKeepsTheLargestBody) {
    constexpr size_t N = size_t(4) << 20;
    tracked_ptr f = make_tracked<AmqpSurveyFeed>(std::vector<std::string>{amqp_survey_message(1, N), amqp_survey_message(2, 6000)});
    auto ch = amqp_survey_read(f);
    ASSERT_TRUE(f->ended);
    const size_t retained = ch->body.capacity();
    std::printf("memory-survey B9: input=%zu body=%zu then=6000 retained=%zu bound=%d\n", N + 6000, N, retained, 65536);
    EXPECT_LE(retained, size_t(65536));
}

namespace {
    // A content of `body` on channel 1 in body frames of `frame` bytes
    // (amqp_content's frames, of any size: it raises frame_max to 4096)
    void amqp_survey_content(std::string& out, std::string_view body, size_t frame) {
        size_t at = out.size();
        const char h[7] = {char(ad::FrameHeader), 0, 1, 0, 0, 0, 0};
        out.append(h, 7);
        ad::AmqpWriter w(out);
        w.u16(60);
        w.u16(0);
        w.u64(body.size());
        w.properties(amqp::properties{});
        ad::amqp_frame_end(out, at);
        for (size_t off = 0; off < body.size(); off += frame) {
            const size_t n = std::min(frame, body.size() - off);
            const size_t b = out.size();
            const char bh[7] = {char(ad::FrameBody), 0, 1, 0, 0, 0, 0};
            out.append(bh, 7);
            out.append(body.data() + off, n);
            ad::amqp_frame_end(out, b);
        }
    }

}

// B9's fix keeps the bytes: a body of many frames is the body sent, at
// frame sizes from 16 bytes to 100 000, read from pieces that cut frames
// anywhere (the transport's reads of 1 000 bytes and of whole frames), as
// the consumer receives it
TEST(AmqpMemorySurvey, B9_ABodyOfManyFramesIsTheBody) {
    std::string body(300000, '\0');
    for (size_t i = 0; i < body.size(); ++i) {
        body[i] = char(i * 131 + i / 7);
    }
    for (uint32_t frame : {16u, 4096u, 100000u}) {
        SCOPED_TRACE(frame);
        std::string bytes;
        amqp_survey_deliver(bytes, 1, 1);
        amqp_survey_content(bytes, body, frame);
        for (size_t piece : {size_t(1000), bytes.size()}) {
            std::vector<std::string> pieces;
            for (size_t at = 0; at < bytes.size(); at += piece) {
                pieces.push_back(bytes.substr(at, piece));
            }
            tracked_ptr f = make_tracked<AmqpSurveyFeed>(pieces);
            tracked_ptr consumer = make_tracked<ad::AmqpConsumerState>(size_t(4));
            consumer->tag = sgcl::string("survey");
            auto ch = amqp_survey_read(f, consumer);
            ASSERT_TRUE(f->ended);
            auto d = consumer->incoming.try_receive();   // queued before the end of the input ended the channel
            ASSERT_TRUE(d);
            EXPECT_TRUE(d->text().as_string_view() == body) << "frame " << frame << ", piece " << piece;
            EXPECT_EQ(ch->body.capacity(), 0u);
        }
    }
}

// The body's own string grows with what arrived (IngressReserve: from the
// first frame plus 64 KiB, doubling, never past the declared size): the
// managed bytes allocated per body byte stay under 2 (the doubling's sum)
// and an eighth for the size classes, measured at 1 MiB and 4 MiB (Debug,
// where managed memory is counted); before the fix, 1 (the copy) besides
// the unmanaged 2 of std::string's growth
TEST(AmqpMemorySurvey, B9_TheBodyCostsUnderTwiceItsSize) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    auto managed_for = [](size_t n) -> std::optional<size_t> {
        tracked_ptr f = make_tracked<AmqpSurveyFeed>(std::vector<std::string>{amqp_survey_message(1, n)});
        auto ch = amqp_survey_read(f);
        EXPECT_TRUE(f->ended);
        if (f->moved) {
            return std::nullopt;
        }
        return f->meter->managed().allocated_bytes;
    };
    const size_t n1 = size_t(1) << 20, n2 = size_t(4) << 20;
    const auto a1 = managed_for(n1);
    const auto a2 = managed_for(n2);
    if (!a1 || !a2) {
        GTEST_SKIP() << "the read loop moved between threads";
    }
    const double per_byte = (double(*a2) - double(*a1)) / double(n2 - n1);
    std::printf("memory-survey B9: case=per_unit input=%zu,%zu managed_allocated=%zu,%zu per_byte=%.3f\n", n1, n2, *a1, *a2, per_byte);
    EXPECT_LE(per_byte, 2.25);
}

// A body frame not all arrived is read straight into its message (DESIGN
// 1048: IngressString's room, no gathering in the reader's buffer and no
// copy out of it): the managed bytes still grow with what arrived, IngressReserve's
// rooms, each the double of the one before up to the declared size. Over
// bodies of 256 KiB and 1 MiB in frames of 100 000 bytes, read from pieces
// of 16 KiB (the reader's own block; every frame read straight into the
// message over several reads), each more body byte adds at most 2.25 bytes to
// the peak and to what was allocated (measured 2.08: the rooms' doubling,
// 2 in whole pages, and the frames of the transport's reads, about 1.1 KB
// a read, which pieces of 1 000 bytes would raise to 3.13; Debug, where
// managed memory is counted, over every thread: the reader runs on a
// worker)
TEST(AmqpMemorySurvey, ABodyReadIntoItsMessageGrowsWithIt) {
    auto gen = [](size_t n) {
        std::string bytes;
        amqp_survey_deliver(bytes, 1, 1);
        amqp_survey_content(bytes, std::string(n, 'm'), 100000);
        std::vector<std::string> pieces;
        for (size_t at = 0; at < bytes.size(); at += 16384) {
            pieces.push_back(bytes.substr(at, 16384));
        }
        tracked_ptr<AmqpSurveyFeed> f = make_tracked<AmqpSurveyFeed>(pieces);   // held: the reader binds to it
        return f;
    };
    auto run = [](const tracked_ptr<AmqpSurveyFeed>& feed) {
        tracked_ptr consumer = make_tracked<ad::AmqpConsumerState>(size_t(4));
        consumer->tag = sgcl::string("survey");
        (void)amqp_survey_read(feed, consumer);
        auto d = consumer->incoming.try_receive();
        EXPECT_TRUE(d);
        return d;
    };
    EXPECT_MEMORY_LINEAR(gen, run, memory_linearity::Options{.n = size_t(1) << 18, .peak_per_unit = 2.25, .allocated_per_unit = 2.25, .which = memory_linearity::memory::managed, .process_wide = true});
}
