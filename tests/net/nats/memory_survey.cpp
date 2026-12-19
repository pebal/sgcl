//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the NATS part of B17. The
// client's reader (detail::nats_read_loop) keeps its read buffer (a local,
// a std::string then, counted since DESIGN 1433) at the largest message's size for the connection's life,
// copies each payload out of it into the message's managed string, and
// takes the server's INFO max_payload as its only limit. The reader runs
// over a transport fed from strings in pieces (a read never crosses a
// piece's end); the transport starts a memory_meter on the reader's thread
// at its first read and notes the thread's live unmanaged bytes at the
// first read of each piece and at the end, so the meter counts the
// reader's own allocations (one thread: a read loop that never waits stays
// on its worker; the test says so when it did not). Disabled until the fix;
// the coordinator runs them by name.
#include <tests/types.h>
#include <src/net/nats/detail/protocol.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/net.h>
#include <sgcl/net/nats.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/nats/client_state.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;

namespace {
    namespace nd = sgcl::net::nats::detail;

    // A transport whose reads are the pieces given, in order (a read never
    // crosses a piece's end), then the end; writes taken and dropped. The
    // reader's thread is metered from its first read to the end
    class NatsSurveyFeed final : public net::detail::ConnImpl {
    public:
        using families = sgcl::families<io::family::closer>;

    public:
        explicit NatsSurveyFeed(std::vector<std::string> pieces)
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

        // the read loop's end closes the connection (nats_end), on the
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

    // MSG <subject> <sid> <size>\r\n<payload>\r\n, to a sid nobody
    // subscribed (the reader parses it and drops it)
    std::string nats_survey_msg(size_t n) {
        return "MSG survey.subject 7 " + std::to_string(n) + "\r\n" + std::string(n, 'p') + "\r\n";
    }

    // The client's state over the feed, its reader run to the end of the
    // input; max_payload 64 MiB, as a server's INFO could have set it
    tracked_ptr<nd::NatsState> nats_survey_read(const tracked_ptr<NatsSurveyFeed>& f) {
        tracked_ptr s = make_tracked<nd::NatsState>();
        s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
        s->server = sgcl::string("feed");
        s->max_payload = size_t(64) << 20;
        nd::nats_read_loop(s, {}).wait();
        return s;
    }
}

// memory survey B17: measured 17 MB kept after one 8 MiB message on 675b0e0e2; fixed by close-net
// One MSG of 8 MiB, then three of 100 bytes in a read of their own, then the
// end. The reader's buffer (a local of nats_read_loop, counted, grown by
// 32 KiB appends to >= 8 MiB) is erased from the front, never shrunk: when
// the small messages are read it still holds >= 8 MiB, and at the end too.
// The fix swaps it for an empty one when it is read out and its capacity is
// past 1 MiB, so the reader then holds at most 1 MiB. Counted: the reader
// thread's live unmanaged bytes at the first read of the small messages
// and at the end, less those at its first read (the reader's own
// allocations on its thread; the messages are managed and not in it).
TEST(NatsMemorySurvey, B17_TheReadBufferKeepsTheLargestMessage) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this program";
    }
    constexpr size_t N = size_t(8) << 20;
    const std::string small = nats_survey_msg(100) + nats_survey_msg(100) + nats_survey_msg(100);
    tracked_ptr f = make_tracked<NatsSurveyFeed>(std::vector<std::string>{nats_survey_msg(N), small});
    auto s = nats_survey_read(f);
    ASSERT_TRUE(f->ended);
    if (f->moved) {
        GTEST_SKIP() << "the read loop moved between threads: the meter on its first thread saw a part of it";
    }
    const int64_t after_big = f->piece_live[1] - f->base_live;
    const int64_t retained = f->end_live - f->base_live;
    std::printf("memory-survey B17 nats: input=%zu message=%zu held_after_big=%lld retained=%lld peak=%zu bound=%d\n", N + small.size(), N, (long long)after_big,
                (long long)retained, f->meter->unmanaged().peak_bytes, 1 << 20);
    EXPECT_LE(retained, int64_t(1) << 20);
    EXPECT_LE(after_big, int64_t(1) << 20);
}

// memory survey B17: measured 21 MB peak (unmanaged) for an 8 MiB payload on 675b0e0e2; fixed by close-net
// One MSG of 8 MiB, then the end. Today the payload is gathered in the
// reader's unmanaged buffer (std::string doubling: the old and the new
// buffer at its last growth, >= 1.5 x 8 MiB) and then copied whole into
// the message's managed string (string(payload)): the payload held twice.
// The fix keeps the payload once (part 1: "keep the payload as a view, or
// move the buffer into the message"; a managed message cannot take over a
// std::string, so once means the payload read into managed memory as it
// arrives): the reader's unmanaged buffer then holds at most an unfinished
// line (NatsLineMax, 64 KiB + 256) and one 32 KiB block (NatsBlock), at
// most doubled by std::string's growth: 2 x (NatsLineMax + 32768). Counted:
// the reader thread's unmanaged peak (Release and Debug); the managed bytes
// it allocated are printed (Debug only).
TEST(NatsMemorySurvey, B17_ThePayloadIsHeldTwice) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this program";
    }
    constexpr size_t N = size_t(8) << 20;
    tracked_ptr f = make_tracked<NatsSurveyFeed>(std::vector<std::string>{nats_survey_msg(N)});
    auto s = nats_survey_read(f);
    ASSERT_TRUE(f->ended);
    if (f->moved) {
        GTEST_SKIP() << "the read loop moved between threads: the meter on its first thread saw a part of it";
    }
    const size_t peak = f->meter->unmanaged().peak_bytes;
    const size_t bound = 2 * (nd::NatsLineMax + 32768);
    std::printf("memory-survey B17 nats: input=%zu payload=%zu peak=%zu allocated=%zu managed_allocated=%zu bound=%zu\n", nats_survey_msg(N).size(), N, peak,
                f->meter->unmanaged().allocated_bytes, f->meter->managed().allocated_bytes, bound);
    EXPECT_LE(peak, bound);
}

// memory survey B17: measured a server's max_payload of 1 GiB taken as the client's limit on 675b0e0e2; fixed by close-net
// A server's INFO announcing max_payload of 1 GiB: the client takes it as
// its limit (s->max_payload = 1 GiB), so a MSG of 1 GiB (2 GiB with the
// copy above) is then read whole. The fix caps it with a client option
// whose default is at most 64 MiB (part 1), the bound here. Counted: the
// limit the reader applies afterwards (no memory is allocated here).
TEST(NatsMemorySurvey, B17_TheServersMaxPayloadIsTrusted) {
    tracked_ptr f = make_tracked<NatsSurveyFeed>(std::vector<std::string>{"INFO {\"server_id\":\"survey\",\"max_payload\":1073741824}\r\n"});
    tracked_ptr s = make_tracked<nd::NatsState>();
    s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
    s->server = sgcl::string("feed");
    nd::nats_read_loop(s, {}).wait();
    ASSERT_TRUE(f->ended);
    size_t limit;
    {
        std::lock_guard<std::mutex> g(s->lock);
        limit = s->max_payload;
    }
    std::printf("memory-survey B17 nats: announced=%llu limit=%zu bound=%zu\n", 1073741824ull, limit, size_t(64) << 20);
    EXPECT_LE(limit, size_t(64) << 20);
}

namespace {
    // The client's state over the feed with a subscription of sid 7 on
    // "survey.>", its reader run to the end; the messages it got and the end
    struct NatsSurveyRun {
        sgcl::vector<net::nats::message> got;
        optional<io::error> end;
    };

    NatsSurveyRun nats_survey_deliver(std::vector<std::string> pieces) {
        tracked_ptr f = make_tracked<NatsSurveyFeed>(std::move(pieces));
        tracked_ptr s = make_tracked<nd::NatsState>();
        s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
        s->server = sgcl::string("feed");
        s->max_payload = size_t(64) << 20;
        tracked_ptr sub = make_tracked<nd::NatsSubState>(size_t(64));
        sub->sid = 7;
        sub->subject = sgcl::string("survey.>");
        s->subs[7] = sub;
        nd::nats_read_loop(s, {}).wait();
        NatsSurveyRun run;
        while (auto m = sub->incoming.try_receive()) {
            run.got.push_back(std::move(*m));
        }
        run.end = s->end;
        return run;
    }

    // The bytes cut in pieces of n (the last shorter)
    std::vector<std::string> nats_survey_cut(const std::string& bytes, size_t n) {
        std::vector<std::string> out;
        for (size_t i = 0; i < bytes.size(); i += n) {
            out.push_back(bytes.substr(i, n));
        }
        return out;
    }

    // A payload of n bytes, no two neighbouring blocks alike
    std::string nats_survey_payload(size_t n) {
        std::string p(n, 'a');
        uint32_t x = 20261014;
        for (auto& c : p) {
            x = x * 1664525u + 1013904223u;
            c = char('a' + (x >> 27));
        }
        return p;
    }
}

// A message from NatsStreamFrom up is read into its own string as it comes:
// the same message whatever the reads' sizes (one read, 1000-byte reads, a
// read of one byte at the CRLF), its reply and the messages around it
// kept; one byte under the threshold takes the buffer's path, the same
TEST(NatsMemorySurvey, B17_ALargeMessageIsTheMessageSentInAnyPieces) {
    for (size_t n : {nd::NatsStreamFrom - 1, nd::NatsStreamFrom, nd::NatsStreamFrom + 1, size_t(300000)}) {
        const std::string payload = nats_survey_payload(n);
        const std::string bytes = "MSG survey.a 7 5\r\nfirst\r\nMSG survey.big 7 reply.to " + std::to_string(n) + "\r\n" + payload + "\r\nMSG survey.b 7 4\r\nlast\r\n";
        for (size_t piece : {bytes.size(), size_t(1000), size_t(7)}) {
            if (piece == 7 && n > nd::NatsStreamFrom + 1) {
                continue;   // 300 000 bytes in reads of 7: the same paths as 1000, only slower
            }
            auto run = nats_survey_deliver(nats_survey_cut(bytes, piece));
            ASSERT_EQ(run.got.size(), 3u) << "n=" << n << " piece=" << piece;
            EXPECT_EQ(run.got[0].text().as_string_view(), "first");
            EXPECT_EQ(run.got[1].subject.as_string_view(), "survey.big");
            EXPECT_EQ(run.got[1].reply.as_string_view(), "reply.to");
            EXPECT_TRUE(run.got[1].text().as_string_view() == payload) << "n=" << n << " piece=" << piece;
            EXPECT_EQ(run.got[2].text().as_string_view(), "last");
            ASSERT_TRUE(run.end.has_value());
            EXPECT_EQ(run.end->code(), io::errc::unexpected_eof) << std::string(run.end->message().as_string_view());
        }
    }
}

// HMSG of a large data part: its header block read from the buffer, its
// data streamed; a headers-only HMSG (data under the threshold) as before
TEST(NatsMemorySurvey, B17_ALargeHmsgKeepsItsHeaders) {
    const std::string block = "NATS/1.0\r\nName: value\r\n\r\n";
    const std::string payload = nats_survey_payload(100000);
    const std::string bytes = "HMSG survey.h 7 " + std::to_string(block.size()) + " " + std::to_string(block.size() + payload.size()) + "\r\n" + block + payload + "\r\n";
    for (size_t piece : {bytes.size(), size_t(10), size_t(4096)}) {
        auto run = nats_survey_deliver(nats_survey_cut(bytes, piece));
        ASSERT_EQ(run.got.size(), 1u) << "piece=" << piece;
        EXPECT_EQ(run.got[0].header(sgcl::string("Name")).as_string_view(), "value");
        EXPECT_TRUE(run.got[0].text().as_string_view() == payload);
    }
}

// A large payload not followed by its CRLF ends the connection as
// malformed, as the buffer's path does; one cut short ends it at the end
// of the input with nothing delivered
TEST(NatsMemorySurvey, B17_ALargePayloadWithoutItsCrlfIsMalformed) {
    const std::string payload = nats_survey_payload(50000);
    auto bad = nats_survey_deliver({"MSG survey.big 7 50000\r\n" + payload + "XY"});
    EXPECT_TRUE(bad.got.empty());
    ASSERT_TRUE(bad.end.has_value());
    EXPECT_EQ(bad.end->code(), net::nats::errc::malformed) << std::string(bad.end->message().as_string_view());
    auto cut = nats_survey_deliver({"MSG survey.big 7 50000\r\n" + payload.substr(0, 40000)});
    EXPECT_TRUE(cut.got.empty());
    ASSERT_TRUE(cut.end.has_value());
    EXPECT_EQ(cut.end->code(), io::errc::unexpected_eof);
}

// The ceiling of max_payload: a value under it kept as announced, one at it
// and past it cut to it (nats_payload_limit), as the reader takes an INFO
TEST(NatsMemorySurvey, B17_MaxPayloadUnderTheCeilingIsKept) {
    EXPECT_EQ(nd::nats_payload_limit(1), 1u);
    EXPECT_EQ(nd::nats_payload_limit(1 << 20), size_t(1) << 20);
    EXPECT_EQ(nd::nats_payload_limit(int64_t(nd::NatsPayloadCeiling) - 1), nd::NatsPayloadCeiling - 1);
    EXPECT_EQ(nd::nats_payload_limit(int64_t(nd::NatsPayloadCeiling)), nd::NatsPayloadCeiling);
    EXPECT_EQ(nd::nats_payload_limit(int64_t(1) << 40), nd::NatsPayloadCeiling);
    tracked_ptr f = make_tracked<NatsSurveyFeed>(std::vector<std::string>{"INFO {\"max_payload\":2097152}\r\n"});
    tracked_ptr s = make_tracked<nd::NatsState>();
    s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
    s->server = sgcl::string("feed");
    nd::nats_read_loop(s, {}).wait();
    std::lock_guard<std::mutex> g(s->lock);
    EXPECT_EQ(s->max_payload, size_t(2) << 20);
}
