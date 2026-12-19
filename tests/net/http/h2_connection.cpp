//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http/2: the server's connection machine, pure (sgcl/net/http/detail/h2/
// connection.h), fed frames written by a client made here (FrameWriter and
// HPACK's Encoder) and read back from its output. One test per rule of
// RFC 9113 it keeps, named by the section: the preface, SETTINGS and its
// acknowledgement, the states of a stream (§5.1), identifiers, the limit
// of concurrent streams, flow control both ways (§5.2, §6.9), field blocks
// across CONTINUATION, trailers, RST_STREAM, PING, GOAWAY; each error with
// the code and the reach (GOAWAY or RST_STREAM) the RFC names. Then one
// test per attack the machine limits: rapid reset (CVE-2023-44487), the
// CONTINUATION flood (CVE-2023-45288), the HPACK bomb (431), control-frame
// and empty-frame floods, a window held at zero. Then what a connection
// holds: its tables grow with its streams and entries, not with the limits
// it announces, and a burst's room is given back (DESIGN 564, P-D).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <src/net/http/detail/h2/connection.h>
#include <tests/common/text_bytes.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::net::http::detail::h2;

namespace {
    // What the machine told the server (std types: nothing managed kept
    // past a call)
    struct Sink {
        struct Request {
            uint32_t id;
            std::string path;
            bool end;
            bool start;
        };
        std::vector<Request> requests;
        std::vector<uint32_t> started;
        std::vector<uint32_t> trailers;
        std::vector<std::pair<uint32_t, ErrorCode>> resets;
        std::vector<uint32_t> windows;
        std::string body;
        bool body_end = false;
        int goaways = 0;
        ErrorCode verdict = ErrorCode::no_error;

        ErrorCode on_request(uint32_t id, Block&& b, bool end, bool start) {
            requests.push_back({id, std::string(b.fields.get(":path").as_string_view()), end, start});
            return verdict;
        }

        void on_start(uint32_t id) {
            started.push_back(id);
        }

        void on_trailers(uint32_t id, Block&&) {
            trailers.push_back(id);
        }

        void on_data(uint32_t, const uint8_t* p, size_t n, bool end) {
            body.append(reinterpret_cast<const char*>(p), n);
            body_end = body_end || end;
        }

        void on_reset(uint32_t id, ErrorCode code) {
            resets.emplace_back(id, code);
        }

        void on_window(uint32_t id) {
            windows.push_back(id);
        }

        void on_goaway(uint32_t, ErrorCode) {
            ++goaways;
        }

        std::vector<std::string> pongs;

        void on_ping_ack(const uint8_t* opaque) {
            pongs.emplace_back(reinterpret_cast<const char*>(opaque), 8);
        }
    };

    // A frame the machine wrote
    struct Out {
        FrameType type;
        uint8_t flags;
        uint32_t stream;
        uint32_t code = 0;
        uint32_t last = 0;
        uint32_t increment = 0;
        std::string payload;
    };

    using Machine = ServerConnection<Sink>;

    struct Rig {
        Sink sink;
        Machine m;
        Encoder enc;
        std::string wire;         // the client's bytes not yet fed
        std::vector<Out> out;     // the machine's frames read so far
        int64_t now = 1;

        explicit Rig(const ServerSettings& s = ServerSettings(), bool preface = true)
        : m(sink, s) {
            m.start(now);
            if (preface) {
                wire.append(Preface, PrefaceSize);
                settings({});
            }
        }

        FrameWriter<std::string> w() {
            return FrameWriter(wire);
        }

        void settings(std::vector<Setting> s) {
            w().settings(s.data(), s.size());
        }

        std::string block(const std::string& path, std::vector<std::pair<std::string, std::string>> extra = {}) {
            std::string b;
            enc.begin_block(b);
            enc.encode(b, ":method", "GET");
            enc.encode(b, ":scheme", "https");
            enc.encode(b, ":authority", "example.com");
            enc.encode(b, ":path", path);
            for (auto& [n, v] : extra) {
                enc.encode(b, n, v);
            }
            return b;
        }

        void request(uint32_t id, const std::string& path, bool end_stream = true) {
            const std::string b = block(path);
            w().headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), end_stream, true);
        }

        void data(uint32_t id, const std::string& s, bool end) {
            w().data(id, reinterpret_cast<const uint8_t*>(s.data()), s.size(), end);
        }

        // a body in frames of the default size
        void body(uint32_t id, const std::string& s, bool end) {
            for (size_t at = 0; at < s.size(); at += DefaultMaxFrameSize) {
                const size_t n = std::min<size_t>(DefaultMaxFrameSize, s.size() - at);
                w().data(id, reinterpret_cast<const uint8_t*>(s.data()) + at, n, end && at + n == s.size());
            }
        }

        // everything written so far fed at once; the machine's output read
        expected<size_t, Error> feed() {
            auto r = m.feed(reinterpret_cast<const uint8_t*>(wire.data()), wire.size(), now);
            if (r.has_value()) {
                wire.erase(0, *r);
            }
            drain();
            return r;
        }

        void drain() {
            auto o = m.output();
            const uint8_t* p = reinterpret_cast<const uint8_t*>(o.data());
            size_t at = 0;
            while (at < o.size()) {
                auto f = parse_frame(p + at, o.size() - at, LargestMaxFrameSize);
                ASSERT_TRUE(f.has_value());
                ASSERT_GT(f->size, 0u);
                const Frame& fr = f->frame;
                Out x{fr.type(), fr.header.flags, fr.header.stream, fr.error_code, fr.last_stream, fr.increment,
                      std::string(reinterpret_cast<const char*>(fr.payload.data()), fr.payload.size())};
                out.push_back(x);
                at += f->size;
            }
            m.written(o.size());
        }

        const Out* last(FrameType t) const {
            for (size_t i = out.size(); i-- > 0;) {
                if (out[i].type == t) {
                    return &out[i];
                }
            }
            return nullptr;
        }

        size_t count(FrameType t) const {
            size_t n = 0;
            for (auto& o : out) {
                n += o.type == t;
            }
            return n;
        }

        // the connection's error: GOAWAY with the code, feed refused
        void expect_goaway(ErrorCode code) {
            auto r = feed();
            ASSERT_FALSE(r.has_value());
            EXPECT_EQ(r.error().code, code) << r.error().what;
            const Out* g = last(FrameType::goaway);
            ASSERT_NE(g, nullptr);
            EXPECT_EQ(g->code, uint32_t(code));
            EXPECT_TRUE(m.failed());
        }

        // the stream's error: RST_STREAM with the code, the connection lives
        void expect_rst(uint32_t id, ErrorCode code) {
            auto r = feed();
            ASSERT_TRUE(r.has_value()) << r.error().what;
            const Out* rst = last(FrameType::rst_stream);
            ASSERT_NE(rst, nullptr);
            EXPECT_EQ(rst->stream, id);
            EXPECT_EQ(rst->code, uint32_t(code));
            EXPECT_EQ(last(FrameType::goaway), nullptr);
        }
    };

    std::string bytes(size_t n, char c = 'x') {
        return std::string(n, c);
    }
}

TEST(H2Connection_Tests, Preface_3_4) {
    Rig r(ServerSettings(), false);
    // the server's own preface: SETTINGS, then the connection's window
    r.drain();
    ASSERT_GE(r.out.size(), 2u);
    EXPECT_EQ(r.out[0].type, FrameType::settings);
    EXPECT_EQ(r.out[1].type, FrameType::window_update);
    EXPECT_EQ(r.out[1].increment, (1u << 20) - DefaultWindow);
    // the client's, a byte at a time: nothing taken until it is whole
    std::string p(Preface, PrefaceSize);
    for (size_t n = 0; n < PrefaceSize; ++n) {
        auto f = r.m.feed(reinterpret_cast<const uint8_t*>(p.data()), n, 1);
        ASSERT_TRUE(f.has_value());
        EXPECT_EQ(*f, 0u);
    }
    Rig bad(ServerSettings(), false);
    bad.wire = "GET / HTTP/1.1\r\nHost: x\r\n\r\n";
    bad.expect_goaway(ErrorCode::protocol_error);
}

TEST(H2Connection_Tests, FirstFrameIsSettings_3_4) {
    Rig r(ServerSettings(), false);
    r.wire.append(Preface, PrefaceSize);
    const uint8_t ping[8] = {};
    r.w().ping(ping, false);
    r.expect_goaway(ErrorCode::protocol_error);
}

TEST(H2Connection_Tests, Settings_6_5) {
    Rig r;
    r.settings({{uint16_t(SettingId::max_frame_size), 1 << 15}, {uint16_t(SettingId::header_table_size), 100}});
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.count(FrameType::settings), 3u);   // ours, and an ACK for each of the client's two
    const Out* ack = r.last(FrameType::settings);
    EXPECT_EQ(ack->flags, flag::ack);
    EXPECT_EQ(r.m.peer().max_frame_size, 1u << 15);
    EXPECT_EQ(r.m.peer().header_table_size, 100u);
    // an ACK of ours; then one for nothing
    r.w().settings_ack();
    ASSERT_TRUE(r.feed().has_value());
    r.w().settings_ack();
    r.expect_goaway(ErrorCode::protocol_error);
}

TEST(H2Connection_Tests, SettingsTimeout_6_5_3) {
    Rig r;
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_TRUE(r.m.tick(r.now + 9'000'000'000).has_value());
    auto t = r.m.tick(r.now + 11'000'000'000);
    ASSERT_FALSE(t.has_value());
    EXPECT_EQ(t.error().code, ErrorCode::settings_timeout);
    // acknowledged in time: no timeout
    Rig ok;
    ok.w().settings_ack();
    ASSERT_TRUE(ok.feed().has_value());
    EXPECT_TRUE(ok.m.tick(ok.now + 60'000'000'000).has_value());
}

TEST(H2Connection_Tests, Request_8_1) {
    Rig r;
    r.request(1, "/hello");
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.sink.requests.size(), 1u);
    EXPECT_EQ(r.sink.requests[0].id, 1u);
    EXPECT_EQ(r.sink.requests[0].path, "/hello");
    EXPECT_TRUE(r.sink.requests[0].end);
    EXPECT_TRUE(r.sink.requests[0].start);
    EXPECT_EQ(r.m.open_streams(), 1u);   // half-closed (remote)
    // the answer: HEADERS, then DATA with END_STREAM; the stream closes
    const uint8_t status200[] = {0x88};
    EXPECT_TRUE(r.m.send_headers(1, status200, 1, false));
    const std::string body = "hi";
    EXPECT_EQ(r.m.send_data(1, reinterpret_cast<const uint8_t*>(body.data()), 2, true), 2u);
    r.drain();
    EXPECT_EQ(r.m.open_streams(), 0u);
    const Out* h = r.last(FrameType::headers);
    ASSERT_NE(h, nullptr);
    EXPECT_EQ(h->payload, "\x88");
    EXPECT_EQ(h->flags, flag::end_headers);
    const Out* d = r.last(FrameType::data);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(d->payload, "hi");
    EXPECT_EQ(d->flags, flag::end_stream);
    // nothing more may be sent on it
    EXPECT_FALSE(r.m.send_headers(1, status200, 1, true));
    r.m.release(1);
    EXPECT_EQ(r.m.handlers(), 0u);
}

TEST(H2Connection_Tests, RequestBody_6_1) {
    Rig r;
    r.request(1, "/upload", false);
    r.data(1, "abc", false);
    // padded: the padding is given back at once
    const std::string pad = std::string("\x04", 1) + "def" + std::string(4, '\0');
    r.wire += std::string{0, 0, char(pad.size()), 0, char(flag::padded | flag::end_stream), 0, 0, 0, 1} + pad;
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.sink.body, "abcdef");
    EXPECT_TRUE(r.sink.body_end);
    // consumed: WINDOW_UPDATE once half a window has gathered
    r.m.consumed(1, 6);
    r.drain();
    const size_t updates = r.count(FrameType::window_update);
    r.m.consumed(1, (1u << 19));
    r.drain();
    EXPECT_GT(r.count(FrameType::window_update), updates);
    EXPECT_EQ(r.last(FrameType::window_update)->stream, 0u);   // the stream ended: only the connection's
}

TEST(H2Connection_Tests, StreamWindowUpdate_6_9) {
    Rig r;
    r.request(1, "/upload", false);
    r.data(1, bytes(1000), false);
    ASSERT_TRUE(r.feed().has_value());
    r.m.consumed(1, 1000);
    r.drain();
    EXPECT_EQ(r.count(FrameType::window_update), 1u);   // our preface's only: not half a window yet
    r.data(1, bytes(16000), false);
    for (int i = 0; i < 40; ++i) {
        r.data(1, bytes(16000), false);
    }
    ASSERT_TRUE(r.feed().has_value());
    r.m.consumed(1, 41 * 16000);
    r.drain();
    bool stream = false, connection = false;
    for (auto& o : r.out) {
        if (o.type == FrameType::window_update && o.stream == 1) {
            stream = true;
        }
        if (o.type == FrameType::window_update && o.stream == 0 && o.increment < (1u << 20) - DefaultWindow) {
            connection = true;
        }
    }
    EXPECT_TRUE(stream);
    EXPECT_TRUE(connection);
}

TEST(H2Connection_Tests, Continuation_6_10) {
    Rig r;
    const std::string b = r.block("/joined", {{"x-long", bytes(100, 'v')}});
    r.w().headers(1, reinterpret_cast<const uint8_t*>(b.data()), 10, true, false);
    r.w().continuation(1, reinterpret_cast<const uint8_t*>(b.data()) + 10, 20, false);
    r.w().continuation(1, reinterpret_cast<const uint8_t*>(b.data()) + 30, b.size() - 30, true);
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.sink.requests.size(), 1u);
    EXPECT_EQ(r.sink.requests[0].path, "/joined");
    // a frame cutting a block
    Rig cut;
    const std::string c = cut.block("/x");
    cut.w().headers(1, reinterpret_cast<const uint8_t*>(c.data()), 2, true, false);
    const uint8_t ping[8] = {};
    cut.w().ping(ping, false);
    cut.expect_goaway(ErrorCode::protocol_error);
    // CONTINUATION on another stream
    Rig other;
    const std::string o = other.block("/x");
    other.w().headers(1, reinterpret_cast<const uint8_t*>(o.data()), 2, true, false);
    other.w().continuation(3, reinterpret_cast<const uint8_t*>(o.data()) + 2, o.size() - 2, true);
    other.expect_goaway(ErrorCode::protocol_error);
    // CONTINUATION with nothing before it
    Rig alone;
    alone.w().continuation(1, reinterpret_cast<const uint8_t*>(o.data()), o.size(), true);
    alone.expect_goaway(ErrorCode::protocol_error);
}

TEST(H2Connection_Tests, StreamIdentifiers_5_1_1) {
    Rig even;
    even.request(2, "/");
    even.expect_goaway(ErrorCode::protocol_error);
    // a smaller identifier than one seen: a closed stream
    Rig down;
    down.request(5, "/");
    down.request(3, "/");
    down.expect_goaway(ErrorCode::stream_closed);
    EXPECT_EQ(down.sink.requests.size(), 1u);
}

TEST(H2Connection_Tests, Idle_5_1) {
    Rig data;
    data.data(1, "x", false);
    data.expect_goaway(ErrorCode::protocol_error);
    Rig window;
    window.w().window_update(1, 10);
    window.expect_goaway(ErrorCode::protocol_error);
    Rig rst;
    rst.w().rst_stream(1, ErrorCode::cancel);
    rst.expect_goaway(ErrorCode::protocol_error);
    // an increment of 0 is a stream's error, but on an idle stream the
    // connection's
    Rig zero;
    zero.w().window_update(1, 0);
    zero.expect_goaway(ErrorCode::protocol_error);
    Rig open;
    open.request(1, "/", false);
    open.w().window_update(1, 0);
    open.expect_rst(1, ErrorCode::protocol_error);
    // PRIORITY on an idle stream is allowed and opens nothing
    Rig priority;
    priority.w().priority(3, Priority{false, 0, 15});
    priority.request(1, "/");
    ASSERT_TRUE(priority.feed().has_value());
    EXPECT_EQ(priority.sink.requests.size(), 1u);
}

TEST(H2Connection_Tests, HalfClosedRemote_5_1) {
    Rig r;
    r.request(1, "/");
    r.data(1, "late", false);
    r.expect_rst(1, ErrorCode::stream_closed);
    EXPECT_EQ(r.sink.resets.size(), 1u);
}

TEST(H2Connection_Tests, Closed_5_1) {
    // reset by us: late frames are ignored, no second RST
    Rig r;
    r.request(1, "/", false);
    ASSERT_TRUE(r.feed().has_value());
    r.m.reset(1, ErrorCode::cancel);
    r.drain();
    EXPECT_EQ(r.count(FrameType::rst_stream), 1u);
    r.data(1, "in flight", true);
    r.w().window_update(1, 5);
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.count(FrameType::rst_stream), 1u);
    EXPECT_EQ(r.sink.body, "");
    // reset by the peer: the server is told; a DATA after it is a closed stream
    Rig p;
    p.request(1, "/", false);
    p.w().rst_stream(1, ErrorCode::cancel);
    ASSERT_TRUE(p.feed().has_value());
    ASSERT_EQ(p.sink.resets.size(), 1u);
    EXPECT_EQ(p.sink.resets[0].second, ErrorCode::cancel);
    p.data(1, "x", false);
    p.expect_rst(1, ErrorCode::stream_closed);
}

TEST(H2Connection_Tests, MaxConcurrentStreams_5_1_2) {
    ServerSettings s;
    s.max_concurrent_streams = 2;
    Rig r(s);
    r.request(1, "/a", false);
    r.request(3, "/b", false);
    r.request(5, "/c", false);
    r.expect_rst(5, ErrorCode::refused_stream);
    EXPECT_EQ(r.sink.requests.size(), 2u);
    // the refused stream's block was decoded all the same: the next block,
    // which indexes the table the refused one filled, reads right
    r.data(1, "", true);
    ASSERT_TRUE(r.feed().has_value());
    const uint8_t status[] = {0x88};
    r.m.send_headers(1, status, 1, true);
    r.request(7, "/c");
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.sink.requests.size(), 3u);
    EXPECT_EQ(r.sink.requests[2].path, "/c");
}

TEST(H2Connection_Tests, Refused_8_1_1) {
    // a request the server finds malformed: RST_STREAM with its code
    Rig r;
    r.sink.verdict = ErrorCode::protocol_error;
    r.request(1, "/");
    r.expect_rst(1, ErrorCode::protocol_error);
    EXPECT_EQ(r.m.open_streams(), 0u);
    EXPECT_EQ(r.m.handlers(), 0u);
}

TEST(H2Connection_Tests, ReceiveWindow_6_9_1) {
    ServerSettings s;
    s.initial_window = DefaultWindow;
    s.connection_window = 1 << 20;
    Rig r(s);
    r.request(1, "/", false);
    r.body(1, bytes(DefaultWindow), false);
    ASSERT_TRUE(r.feed().has_value());
    r.data(1, "!", false);
    r.expect_rst(1, ErrorCode::flow_control_error);
    // the connection's window
    ServerSettings c;
    c.initial_window = LargestWindow;
    c.connection_window = DefaultWindow;
    Rig k(c);
    k.request(1, "/", false);
    k.body(1, bytes(DefaultWindow), false);
    ASSERT_TRUE(k.feed().has_value());
    k.data(1, "!", false);
    k.expect_goaway(ErrorCode::flow_control_error);
}

TEST(H2Connection_Tests, SendWindow_6_9) {
    Rig r;
    r.settings({{uint16_t(SettingId::initial_window_size), 10}});
    r.request(1, "/", true);
    ASSERT_TRUE(r.feed().has_value());
    const std::string body = bytes(25);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(body.data());
    EXPECT_EQ(r.m.send_data(1, p, 25, true), 10u);
    EXPECT_EQ(r.m.stream_send_window(1), 0);
    // the peer's WINDOW_UPDATE opens it
    r.w().window_update(1, 5);
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_FALSE(r.sink.windows.empty());
    EXPECT_EQ(r.sink.windows.back(), 1u);
    EXPECT_EQ(r.m.send_data(1, p + 10, 15, true), 5u);
    // a larger SETTINGS_INITIAL_WINDOW_SIZE moves the open stream's window
    r.settings({{uint16_t(SettingId::initial_window_size), 100}});
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.m.stream_send_window(1), 90);
    EXPECT_EQ(r.m.send_data(1, p + 15, 10, true), 10u);
    r.drain();
    size_t sent = 0;
    for (auto& o : r.out) {
        if (o.type == FrameType::data) {
            sent += o.payload.size();
        }
    }
    EXPECT_EQ(sent, 25u);
    EXPECT_EQ(r.last(FrameType::data)->flags, flag::end_stream);
}

// A payload in place is a slice of the block it lies in, holding it: the
// writer's pieces name managed memory through its owner, never by a raw
// address (a raw word into managed memory beside data is what the
// collector's rule-2 diagnostic reports: H2Server_Tests.HundredStreams
// printed it on every run under the debug build). A slice of unmanaged
// memory gives pieces with no owner; nothing taken, no piece
TEST(H2Connection_Tests, DataInPlaceHoldsItsBlock) {
    using Block = sgcl::array<std::byte, 32768>;
    tracked_ptr<Block> block = make_tracked<Block>();
    for (size_t i = 0; i < block->size(); ++i) {
        (*block)[i] = std::byte(i * 7);
    }
    const slice<const byte> owned(tracked_ptr<const void>(block), block->data() + 100, 32000);
    Rig r;
    r.settings({{uint16_t(SettingId::initial_window_size), 1 << 20}});
    r.w().window_update(0, 1 << 20);
    r.request(1, "/", true);
    r.request(3, "/", true);
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.m.send_data_in_place(1, owned, false), 32000u);   // two frames of the peer's 16384
    Bytes head;
    sgcl::vector<Machine::OutPiece> pieces;
    r.m.take_output(head, pieces);
    ASSERT_EQ(pieces.size(), 2u);
    size_t at = 0;
    for (auto& q : pieces) {
        EXPECT_EQ(q.piece.owner(), tracked_ptr<const void>(block));
        EXPECT_EQ(q.piece.data(), owned.data() + at);
        at += q.piece.size();
    }
    EXPECT_EQ(at, owned.size());
    EXPECT_EQ(pieces[0].piece.size(), 16384u);
    // a string's bytes: the piece holds the string (a slice holds its owner, DESIGN 682)
    const sgcl::string text(bytes(1000));
    EXPECT_EQ(r.m.send_data_in_place(3, slice<const byte>(text), false), 1000u);
    r.m.take_output(head, pieces);
    ASSERT_EQ(pieces.size(), 1u);
    EXPECT_TRUE(pieces[0].piece.owner());
    EXPECT_EQ(pieces[0].piece.data(), text.as_span().data());
    EXPECT_EQ(pieces[0].piece.size(), 1000u);
    // empty with END_STREAM: the frame and no piece; a closed stream: nothing
    EXPECT_EQ(r.m.send_data_in_place(3, slice<const byte>(), true), 0u);
    r.m.take_output(head, pieces);
    EXPECT_TRUE(pieces.empty());
    EXPECT_FALSE(head.empty());
    EXPECT_EQ(r.m.send_data_in_place(3, owned, false), 0u);
    r.m.take_output(head, pieces);
    EXPECT_TRUE(pieces.empty());
    EXPECT_TRUE(head.empty());
}

// DATA in place (send_data_in_place, the server's body blocks): the frames'
// headers in the output, their payloads as pieces taken beside it; the
// bytes put together are the frames send_data writes, through the windows,
// the peer's frame size, frames of control between and END_STREAM
TEST(H2Connection_Tests, DataInPlaceIsDataCopied) {
    auto taken = [](Machine& m) {
        Bytes bytes;
        sgcl::vector<Machine::OutPiece> pieces;
        m.take_output(bytes, pieces);
        std::string whole;
        size_t at = 0;
        for (auto& q : pieces) {
            EXPECT_GE(q.at, at);
            whole.append(bytes, at, q.at - at);
            whole.append(reinterpret_cast<const char*>(q.piece.data()), q.piece.size());
            at = q.at;
        }
        whole.append(bytes, at, std::string::npos);
        return whole;
    };
    auto copied = [](Machine& m) {
        auto o = m.output();
        std::string whole(reinterpret_cast<const char*>(o.data()), o.size());
        m.written(o.size());
        return whole;
    };
    const std::string body = bytes(70000);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(body.data());
    const slice<const byte> owned_body = kept_bytes(body);   // the body in place holds its owner
    auto in = [&](size_t at, size_t n) {
        return owned_body.subslice(at, n);
    };
    Rig a;
    Rig b;
    for (Rig* r : {&a, &b}) {
        r->settings({{uint16_t(SettingId::initial_window_size), 30000}});
        r->request(1, "/", true);
        r->request(3, "/", true);
        ASSERT_TRUE(r->feed().has_value());
    }
    // the stream's window takes 30000 of the first 50000
    EXPECT_EQ(a.m.send_data(1, p, 50000, false), 30000u);
    EXPECT_EQ(b.m.send_data_in_place(1, in(0, 50000), false), 30000u);
    const uint8_t opaque[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    a.m.ping(opaque);
    b.m.ping(opaque);
    EXPECT_EQ(a.m.send_data(3, p + 7, 20000, true), 20000u);
    EXPECT_EQ(b.m.send_data_in_place(3, in(7, 20000), true), 20000u);
    const std::string first = copied(a.m);
    EXPECT_EQ(taken(b.m), first);
    // the rest when the peer opens the windows
    for (Rig* r : {&a, &b}) {
        r->w().window_update(0, 1 << 20);
        r->w().window_update(1, 1 << 20);
        ASSERT_TRUE(r->feed().has_value());
    }
    EXPECT_EQ(a.m.send_data(1, p + 30000, 40000, true), 40000u);
    EXPECT_EQ(b.m.send_data_in_place(1, in(30000, 40000), true), 40000u);
    EXPECT_EQ(taken(b.m), copied(a.m));
    // what was taken parses as the frames: the payloads whole, in order
    const std::string& all = first;
    size_t payload = 0;
    for (size_t at = 0; at < all.size();) {
        auto f = parse_frame(reinterpret_cast<const uint8_t*>(all.data()) + at, all.size() - at, LargestMaxFrameSize);
        ASSERT_TRUE(f.has_value());
        ASSERT_GT(f->size, 0u);
        if (f->frame.type() == FrameType::data) {
            payload += f->frame.payload.size();
        }
        at += f->size;
    }
    EXPECT_EQ(payload, 50000u);
}

TEST(H2Connection_Tests, WindowOverflow_6_9_1) {
    Rig r;
    r.w().window_update(0, LargestWindow);
    r.expect_goaway(ErrorCode::flow_control_error);
    Rig s;
    s.request(1, "/");
    s.w().window_update(1, LargestWindow);
    s.expect_rst(1, ErrorCode::flow_control_error);
    // through SETTINGS: the connection's error (§6.9.2)
    Rig t;
    t.request(1, "/");
    ASSERT_TRUE(t.feed().has_value());
    t.w().window_update(1, LargestWindow - DefaultWindow);
    t.settings({{uint16_t(SettingId::initial_window_size), DefaultWindow + 1}});
    t.expect_goaway(ErrorCode::flow_control_error);
}

TEST(H2Connection_Tests, PeerFrameSize_4_2) {
    Rig r;
    r.request(1, "/");
    ASSERT_TRUE(r.feed().has_value());
    r.w().window_update(0, 1 << 20);
    r.w().window_update(1, 1 << 20);
    ASSERT_TRUE(r.feed().has_value());
    const std::string body = bytes(40000);
    EXPECT_EQ(r.m.send_data(1, reinterpret_cast<const uint8_t*>(body.data()), body.size(), false), body.size());
    const std::string block = bytes(20000, '\x40');
    EXPECT_TRUE(r.m.send_headers(1, reinterpret_cast<const uint8_t*>(block.data()), block.size(), true));
    r.drain();
    size_t data = 0;
    for (auto& o : r.out) {
        EXPECT_LE(o.payload.size(), DefaultMaxFrameSize);
        data += o.type == FrameType::data;
    }
    EXPECT_EQ(data, 3u);
    EXPECT_EQ(r.count(FrameType::continuation), 1u);
    EXPECT_EQ(r.last(FrameType::continuation)->flags, flag::end_headers);
}

TEST(H2Connection_Tests, Trailers_8_1) {
    Rig r;
    r.request(1, "/", false);
    r.data(1, "body", false);
    std::string t;
    r.enc.encode(t, "x-checksum", "abc");
    r.w().headers(1, reinterpret_cast<const uint8_t*>(t.data()), t.size(), true, true);
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.sink.trailers.size(), 1u);
    // trailers without END_STREAM
    Rig bad;
    bad.request(1, "/", false);
    std::string u;
    bad.enc.encode(u, "x-checksum", "abc");
    bad.w().headers(1, reinterpret_cast<const uint8_t*>(u.data()), u.size(), false, true);
    bad.expect_rst(1, ErrorCode::protocol_error);
}

TEST(H2Connection_Tests, SelfDependency_5_3_1) {
    Rig r;
    const std::string b = r.block("/self", {{"x-a", "1"}});
    Priority p{false, 1, 15};
    r.w().headers(1, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true, &p);
    r.expect_rst(1, ErrorCode::protocol_error);
    EXPECT_TRUE(r.sink.requests.empty());
    // its block was decoded: the next, indexing what it added, reads right
    r.request(3, "/self");
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.sink.requests.size(), 1u);
    EXPECT_EQ(r.sink.requests[0].path, "/self");
    // PRIORITY depending on itself, and of a wrong length
    r.w().priority(5, Priority{false, 5, 1});
    r.expect_rst(5, ErrorCode::protocol_error);
    r.wire += std::string{0, 0, 4, 2, 0, 0, 0, 0, 7} + std::string(4, '\0');
    r.expect_rst(7, ErrorCode::frame_size_error);
}

TEST(H2Connection_Tests, PushPromise_8_4) {
    Rig r;
    r.request(1, "/");
    const uint8_t b[] = {0x82};
    r.w().push_promise(1, 2, b, 1, true);
    r.expect_goaway(ErrorCode::protocol_error);
}

TEST(H2Connection_Tests, Ping_6_7) {
    Rig r;
    const uint8_t opaque[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    r.w().ping(opaque, false);
    ASSERT_TRUE(r.feed().has_value());
    const Out* p = r.last(FrameType::ping);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(p->flags, flag::ack);
    EXPECT_EQ(p->payload, std::string("\1\2\3\4\5\6\7\x08"));
    // an ACK is not answered; it is our ping()'s answer
    r.w().ping(opaque, true);
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.count(FrameType::ping), 1u);
    ASSERT_EQ(r.sink.pongs.size(), 1u);
    EXPECT_EQ(r.sink.pongs[0], std::string("\1\2\3\4\5\6\7\x08"));
    r.m.ping(opaque);
    r.drain();
    EXPECT_EQ(r.count(FrameType::ping), 2u);
    EXPECT_EQ(r.last(FrameType::ping)->flags, 0);
}

TEST(H2Connection_Tests, PeerTableSize_6_5_2) {
    // the encoder's table follows the peer's SETTINGS_HEADER_TABLE_SIZE
    Rig r;
    r.settings({{uint16_t(SettingId::header_table_size), 100}});
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.m.encoder().table().limit(), 100u);
    // the next block starts with a Dynamic Table Size Update (RFC 7541 §4.2)
    std::string b;
    r.m.encoder().begin_block(b);
    ASSERT_FALSE(b.empty());
    EXPECT_EQ(uint8_t(b[0]) & 0xE0, 0x20);
}

TEST(H2Connection_Tests, ResetGivesWindowBack_6_9) {
    // bytes a stream received and its owner never took go back to the
    // connection's window when it is reset
    ServerSettings s;
    s.connection_window = DefaultWindow;
    Rig r(s);
    r.request(1, "/", false);
    r.body(1, bytes(40000), false);
    ASSERT_TRUE(r.feed().has_value());
    const size_t before = r.count(FrameType::window_update);
    r.m.reset(1, ErrorCode::cancel);
    r.drain();
    ASSERT_EQ(r.count(FrameType::window_update), before + 1);
    EXPECT_EQ(r.last(FrameType::window_update)->stream, 0u);
    EXPECT_EQ(r.last(FrameType::window_update)->increment, 40000u);
    // the same when the peer resets it
    Rig p(s);
    p.request(1, "/", false);
    p.body(1, bytes(40000), false);
    p.w().rst_stream(1, ErrorCode::cancel);
    ASSERT_TRUE(p.feed().has_value());
    ASSERT_NE(p.last(FrameType::window_update), nullptr);
    EXPECT_EQ(p.last(FrameType::window_update)->increment, 40000u);
}

TEST(H2Connection_Tests, Goaway_6_8) {
    Rig r;
    r.request(1, "/", false);
    ASSERT_TRUE(r.feed().has_value());
    r.m.drain();
    r.drain();
    const Out* g = r.last(FrameType::goaway);
    ASSERT_NE(g, nullptr);
    EXPECT_EQ(g->last, 0x7FFFFFFFu);
    const Out* ping = r.last(FrameType::ping);
    ASSERT_NE(ping, nullptr);
    // a stream opened before the PING comes back is still served
    r.request(3, "/", true);
    r.w().ping(reinterpret_cast<const uint8_t*>(ping->payload.data()), true);
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.sink.requests.size(), 2u);
    g = r.last(FrameType::goaway);
    EXPECT_EQ(g->last, 3u);
    EXPECT_EQ(g->code, uint32_t(ErrorCode::no_error));
    // after it: not served, the block still decoded
    r.request(5, "/");
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.sink.requests.size(), 2u);
    EXPECT_FALSE(r.m.finished());
    const uint8_t status[] = {0x88};
    r.m.send_headers(3, status, 1, true);
    r.m.reset(1, ErrorCode::no_error);
    EXPECT_TRUE(r.m.finished());
    // the peer's GOAWAY is told to the server
    Rig p;
    p.w().goaway(0, ErrorCode::no_error);
    ASSERT_TRUE(p.feed().has_value());
    EXPECT_EQ(p.sink.goaways, 1);
}

// --- the attacks ---------------------------------------------------------------

TEST(H2Connection_Tests, Attack_HpackBomb_431) {
    // a list past max_header_list_size in a block under the bytes' limit:
    // 431 on the stream, the connection lives
    ServerSettings s;
    s.max_header_list_size = 1024;
    Rig r(s);
    const std::string b = r.block("/bomb", {{"x-big", bytes(2000)}});
    ASSERT_LT(b.size(), 64u * 1024);
    r.w().headers(1, reinterpret_cast<const uint8_t*>(b.data()), b.size(), false, true);
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_TRUE(r.sink.requests.empty());
    const Out* h = r.last(FrameType::headers);
    ASSERT_NE(h, nullptr);
    EXPECT_EQ(h->stream, 1u);
    EXPECT_EQ(h->payload, std::string("\x08\x03" "431", 5));
    EXPECT_EQ(h->flags, flag::end_stream | flag::end_headers);
    const Out* rst = r.last(FrameType::rst_stream);
    ASSERT_NE(rst, nullptr);
    EXPECT_EQ(rst->code, uint32_t(ErrorCode::no_error));
    // its body in flight is ignored; the next request is served
    r.data(1, "rest", true);
    r.request(3, "/next");
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.sink.requests.size(), 1u);
    EXPECT_EQ(r.sink.requests[0].path, "/next");
    EXPECT_EQ(r.count(FrameType::rst_stream), 1u);
}

// The 431 the machine answers by itself counts as a control frame: requests
// of lists past max_header_list_size, their answers never read, end the
// connection past the 10 000 control frames waiting (DESIGN 540; before:
// the 431s gathered without bound, a HEADERS for each block of a few bytes)
TEST(H2Connection_Tests, Attack_431sCountAsControlFrames) {
    ServerSettings s;
    s.max_header_list_size = 1024;
    Rig r(s);
    ASSERT_TRUE(r.feed().has_value());
    std::string flood;
    uint32_t id = 1;
    for (int i = 0; i < 10001; ++i, id += 2) {
        const std::string b = r.block("/bomb", {{"x-big", bytes(1100)}});   // indexed after the first: a few bytes each
        FrameWriter(flood).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
    }
    auto h = r.m.feed(reinterpret_cast<const uint8_t*>(flood.data()), flood.size(), r.now);
    ASSERT_FALSE(h.has_value());
    EXPECT_EQ(h.error().code, ErrorCode::enhance_your_calm);
    EXPECT_TRUE(r.sink.requests.empty());
    // read as they come, they never pile up: the connection lives
    Rig ok(s);
    ASSERT_TRUE(ok.feed().has_value());
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 5000; ++i) {
            const std::string b = ok.block("/bomb", {{"x-big", bytes(1100)}});
            ok.w().headers(uint32_t(1 + 2 * (round * 5000 + i)), reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
        }
        ASSERT_TRUE(ok.feed().has_value()) << round;
    }
    EXPECT_EQ(ok.count(FrameType::headers), 15000u);
}

TEST(H2Connection_Tests, Attack_ContinuationFlood) {
    // CONTINUATIONs without end: past max(2 × list, 64 KB) the connection
    // ends before anything is decoded
    Rig r;
    const std::string b = r.block("/flood");
    r.w().headers(1, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, false);
    const std::string chunk = bytes(16000, '\x40');
    for (int i = 0; i < 4; ++i) {
        r.w().continuation(1, reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size(), false);
    }
    ASSERT_TRUE(r.feed().has_value());   // 64 000 bytes and a little: still under
    r.w().continuation(1, reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size(), false);
    r.expect_goaway(ErrorCode::enhance_your_calm);
    EXPECT_TRUE(r.sink.requests.empty());
}

TEST(H2Connection_Tests, Attack_FirstFragment) {
    // with a large SETTINGS_MAX_FRAME_SIZE, one HEADERS alone past the
    // bytes' limit: GOAWAY before anything is gathered or decoded
    ServerSettings s;
    s.max_frame_size = 1 << 20;
    Rig r(s);
    const std::string big = bytes(100 * 1024, '\x40');
    r.w().headers(1, reinterpret_cast<const uint8_t*>(big.data()), big.size(), true, false);
    r.expect_goaway(ErrorCode::enhance_your_calm);
    Rig whole(s);
    whole.w().headers(1, reinterpret_cast<const uint8_t*>(big.data()), big.size(), true, true);
    whole.expect_goaway(ErrorCode::enhance_your_calm);
    EXPECT_TRUE(whole.sink.requests.empty());
}

TEST(H2Connection_Tests, Attack_ResetRate) {
    // nghttp2's bucket beside Go's queue: RST_STREAM received past
    // max_resets, refilled at resets_per_second
    ServerSettings s;
    s.max_resets = 10;
    s.resets_per_second = 2;
    Rig r(s);
    uint32_t id = 1;
    auto open_and_reset = [&](int n) {
        for (int i = 0; i < n; ++i, id += 2) {
            r.request(id, "/", true);
            r.w().rst_stream(id, ErrorCode::cancel);
        }
    };
    open_and_reset(10);
    ASSERT_TRUE(r.feed().has_value());
    r.now += 1'000'000'000;   // a second: two more
    open_and_reset(2);
    ASSERT_TRUE(r.feed().has_value());
    open_and_reset(1);
    r.expect_goaway(ErrorCode::enhance_your_calm);
    // the defaults are nghttp2's
    ServerSettings d;
    EXPECT_EQ(d.max_resets, 1000u);
    EXPECT_EQ(d.resets_per_second, 33u);
}

TEST(H2Connection_Tests, Attack_RapidReset) {
    // handlers that do not end at once; streams opened and reset one after
    // another: past max_concurrent_streams they wait, past 4 × that waiting
    // the connection ends (Go's numbers)
    ServerSettings s;
    s.max_concurrent_streams = 4;
    Rig r(s);
    uint32_t id = 1;
    for (int i = 0; i < 4; ++i, id += 2) {
        r.request(id, "/", true);
        r.w().rst_stream(id, ErrorCode::cancel);
    }
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.m.handlers(), 4u);
    EXPECT_EQ(r.m.open_streams(), 0u);
    EXPECT_EQ(r.sink.resets.size(), 4u);
    for (int i = 0; i < 17; ++i, id += 2) {
        r.request(id, "/", true);
        r.w().rst_stream(id, ErrorCode::cancel);
    }
    ASSERT_TRUE(r.feed().has_value());   // 17 waiting: 4 × 4 + 1, the most Go keeps
    r.request(id, "/", true);
    r.expect_goaway(ErrorCode::enhance_your_calm);
    // a handler ending passes its place to a live request, skipping the reset
    Rig q(s);
    for (uint32_t k = 1; k <= 7; k += 2) {
        q.request(k, "/", true);
        q.w().rst_stream(k, ErrorCode::cancel);
    }
    q.request(9, "/", false);
    q.request(11, "/", false);
    q.w().rst_stream(9, ErrorCode::cancel);
    ASSERT_TRUE(q.feed().has_value());
    EXPECT_EQ(q.m.handlers(), 4u);
    EXPECT_FALSE(q.sink.requests[4].start);
    EXPECT_FALSE(q.sink.requests[5].start);
    q.m.release(1);
    ASSERT_EQ(q.sink.started.size(), 1u);
    EXPECT_EQ(q.sink.started[0], 11u);
}

TEST(H2Connection_Tests, Attack_ControlFlood) {
    // PINGs whose answers the peer never reads
    Rig r;
    ASSERT_TRUE(r.feed().has_value());
    const uint8_t opaque[8] = {};
    std::string many;
    for (int i = 0; i < 10001; ++i) {
        FrameWriter(many).ping(opaque, false);
    }
    auto f = r.m.feed(reinterpret_cast<const uint8_t*>(many.data()), many.size(), r.now);
    ASSERT_FALSE(f.has_value());
    EXPECT_EQ(f.error().code, ErrorCode::enhance_your_calm);
    // read as they come: no limit reached
    Rig ok;
    ASSERT_TRUE(ok.feed().has_value());
    for (int i = 0; i < 20; ++i) {
        std::string some;
        for (int j = 0; j < 1000; ++j) {
            FrameWriter(some).ping(opaque, false);
        }
        auto g = ok.m.feed(reinterpret_cast<const uint8_t*>(some.data()), some.size(), ok.now);
        ASSERT_TRUE(g.has_value());
        ok.m.written(ok.m.output().size());
    }
    // SETTINGS the same
    Rig s;
    ASSERT_TRUE(s.feed().has_value());
    std::string settings;
    for (int i = 0; i < 10001; ++i) {
        FrameWriter(settings).settings(nullptr, 0);
    }
    auto h = s.m.feed(reinterpret_cast<const uint8_t*>(settings.data()), settings.size(), s.now);
    ASSERT_FALSE(h.has_value());
    EXPECT_EQ(h.error().code, ErrorCode::enhance_your_calm);
}

TEST(H2Connection_Tests, Attack_EmptyFrames) {
    Rig r;
    r.request(1, "/", false);
    for (int i = 0; i < 1000; ++i) {
        r.data(1, "", false);
    }
    ASSERT_TRUE(r.feed().has_value());
    r.data(1, "", false);
    r.expect_goaway(ErrorCode::enhance_your_calm);
    // with something between them: allowed
    Rig ok;
    ok.request(1, "/", false);
    for (int i = 0; i < 3000; ++i) {
        ok.data(1, "", false);
        if (i % 500 == 0) {
            ok.data(1, "x", false);
        }
    }
    ASSERT_TRUE(ok.feed().has_value());
    // PRIORITY and unknown frames count too
    Rig p;
    for (int i = 0; i < 1001; ++i) {
        p.w().priority(3, Priority{false, 0, 1});
    }
    p.expect_goaway(ErrorCode::enhance_your_calm);
}

TEST(H2Connection_Tests, Attack_WindowZero) {
    // a peer that never opens its window: the waiting stream is reset
    Rig r;
    r.settings({{uint16_t(SettingId::initial_window_size), 0}});
    r.w().settings_ack();
    r.request(1, "/");
    ASSERT_TRUE(r.feed().has_value());
    const std::string body = bytes(100);
    EXPECT_EQ(r.m.send_data(1, reinterpret_cast<const uint8_t*>(body.data()), body.size(), true), 0u);
    EXPECT_TRUE(r.m.tick(r.now + 29'000'000'000).has_value());
    EXPECT_TRUE(r.sink.resets.empty());
    EXPECT_TRUE(r.m.tick(r.now + 31'000'000'000).has_value());
    ASSERT_EQ(r.sink.resets.size(), 1u);
    EXPECT_EQ(r.sink.resets[0].second, ErrorCode::cancel);
    r.drain();
    EXPECT_EQ(r.last(FrameType::rst_stream)->code, uint32_t(ErrorCode::cancel));
    EXPECT_EQ(r.m.open_streams(), 0u);
}

// DESIGN 408: frames at the sizes SETTINGS allow. Ours (2^14): a DATA of
// exactly that is read. The peer's: a larger SETTINGS_MAX_FRAME_SIZE lets
// our DATA go in frames of up to it, its largest (2^24 - 1) one frame for
// a body under it, a body of exactly the size one frame
TEST(H2Connection_Tests, FramesAtTheMaxFrameSize_4_2) {
    Rig r;
    r.request(1, "/", false);
    r.data(1, std::string(DefaultMaxFrameSize, 'a'), true);
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.sink.body.size(), size_t(DefaultMaxFrameSize));
    EXPECT_TRUE(r.sink.body_end);
    for (uint32_t most : {uint32_t(20000), LargestMaxFrameSize}) {
        Rig p;
        p.settings({{uint16_t(SettingId::max_frame_size), most}, {uint16_t(SettingId::initial_window_size), LargestWindow}});
        p.request(1, "/");
        p.w().window_update(0, LargestWindow - DefaultWindow);
        ASSERT_TRUE(p.feed().has_value());
        const std::string body = bytes(40000);
        EXPECT_EQ(p.m.send_data(1, reinterpret_cast<const uint8_t*>(body.data()), body.size(), true), body.size());
        p.drain();
        std::vector<size_t> sizes;
        for (auto& o : p.out) {
            if (o.type == FrameType::data) {
                sizes.push_back(o.payload.size());
            }
        }
        if (most == 20000) {
            EXPECT_EQ(sizes, (std::vector<size_t>{20000, 20000}));
        } else {
            EXPECT_EQ(sizes, (std::vector<size_t>{40000}));
        }
    }
}

// DESIGN 408: the peer's SETTINGS_HEADER_TABLE_SIZE of 0: the encoder
// holds no entry, the next block starts with an update to 0, and what it
// writes reads back through a decoder that took the update
TEST(H2Connection_Tests, PeerTableSizeZero_6_5_2) {
    Rig r;
    r.settings({{uint16_t(SettingId::header_table_size), 0}});
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.m.encoder().table().limit(), 0u);
    std::string b;
    r.m.encoder().begin_block(b);
    ASSERT_EQ(b.size(), 1u);
    EXPECT_EQ(uint8_t(b[0]), 0x20);                              // a Dynamic Table Size Update to 0
    r.m.encoder().encode(b, "x-one", "1");
    r.m.encoder().encode(b, "x-one", "1");
    EXPECT_EQ(r.m.encoder().table().count(), 0u);
    Decoder d(4096);
    auto back = d.decode(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()), 1 << 20);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->fields.get_all("x-one").size(), 2u);
    EXPECT_EQ(d.table().count(), 0u);
    EXPECT_EQ(d.table().limit(), 0u);
}

// RFC 7541 §4.2: the peer lowered its header table to 0; the 431 the
// machine answers by itself is the first block after it and starts with
// the Dynamic Table Size Update the encoder owes (a strict decoder fails
// the connection without it)
TEST(H2Connection_Tests, Attack_HpackBomb_431AfterTheTableLowered) {
    ServerSettings s;
    s.max_header_list_size = 1024;
    Rig r(s);
    r.settings({{uint16_t(SettingId::header_table_size), 0}});
    const std::string b = r.block("/bomb", {{"x-big", bytes(2000)}});
    r.w().headers(1, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
    ASSERT_TRUE(r.feed().has_value());
    const Out* h = r.last(FrameType::headers);
    ASSERT_NE(h, nullptr);
    EXPECT_EQ(h->payload, std::string("\x20\x08\x03" "431", 6));
    Decoder strict(4096);
    strict.set_max_table_size(0);   // the update must start the block
    auto back = strict.decode(span<const byte>(reinterpret_cast<const byte*>(h->payload.data()), h->payload.size()), 1 << 16);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->fields.get(":status"), "431");
}

// RFC 9113 §6.5.3: until the peer acknowledges our SETTINGS its encoder
// keeps the table of 4096 bytes. Ours of 1024: the decoder holds 4096 until
// the acknowledgement, so the peer's second request, which names the first
// of two entries of 935 bytes by index, is served (a table of 1024 had
// evicted it: COMPRESSION_ERROR); after the acknowledgement the peer's
// block starts with the update to 1024 the lower table requires
TEST(H2Connection_Tests, DecoderAt4096UntilOurSettingsAreAcknowledged_6_5_3) {
    ServerSettings s;
    s.header_table_size = 1024;
    Rig r(s);
    const std::string a = r.block("/one", {{"x-a", bytes(900, 'a')}, {"x-b", bytes(900, 'b')}});
    r.w().headers(1, reinterpret_cast<const uint8_t*>(a.data()), a.size(), true, true);
    ASSERT_TRUE(r.feed().has_value());
    const std::string again = r.block("/two", {{"x-a", bytes(900, 'a')}});
    ASSERT_LT(again.size(), 100u);   // x-a by its index, not written out
    r.w().headers(3, reinterpret_cast<const uint8_t*>(again.data()), again.size(), true, true);
    auto fed = r.feed();
    ASSERT_TRUE(fed.has_value()) << fed.error().what;
    ASSERT_EQ(r.sink.requests.size(), 2u);
    EXPECT_EQ(r.sink.requests[1].path, "/two");
    EXPECT_EQ(r.last(FrameType::goaway), nullptr);
    // our SETTINGS acknowledged: the table of 1024, met by the peer's update
    r.w().settings_ack();
    ASSERT_TRUE(r.feed().has_value());
    r.enc.set_peer_max_table_size(1024);
    r.request(5, "/three");
    auto third = r.feed();
    ASSERT_TRUE(third.has_value()) << third.error().what;
    ASSERT_EQ(r.sink.requests.size(), 3u);
    EXPECT_EQ(r.sink.requests[2].path, "/three");
}

// --- memory (DESIGN 564, P-D) ----------------------------------------------------------------

namespace {
    // An owner that keeps nothing: the machine's own memory alone is measured
    struct Quiet {
        ErrorCode on_request(uint32_t, Block&&, bool, bool) {
            return ErrorCode::no_error;
        }

        void on_start(uint32_t) {
        }

        void on_trailers(uint32_t, Block&&) {
        }

        void on_data(uint32_t, const uint8_t*, size_t, bool) {
        }

        void on_reset(uint32_t, ErrorCode) {
        }

        void on_window(uint32_t) {
        }

        void on_goaway(uint32_t, ErrorCode) {
        }

        void on_ping_ack(const uint8_t*) {
        }
    };

    // A client's first bytes, as a browser's: the preface, its SETTINGS,
    // the acknowledgement of ours, one GET with the fields it sends (each
    // indexed into the server's table)
    const std::string& browser_get() {
        static const std::string bytes = [] {
            std::string w(Preface, PrefaceSize);
            FrameWriter(w).settings(nullptr, 0);
            FrameWriter(w).settings_ack();
            Encoder e;
            std::string b;
            e.encode(b, ":method", "GET");
            e.encode(b, ":scheme", "https");
            e.encode(b, ":authority", "www.example.com");
            e.encode(b, ":path", "/index.html");
            e.encode(b, "user-agent", "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15");
            e.encode(b, "accept", "text/html,application/xhtml+xml");
            e.encode(b, "accept-language", "en-GB,en;q=0.9");
            e.encode(b, "accept-encoding", "gzip, deflate, br");
            FrameWriter(w).headers(1, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
            return w;
        }();
        return bytes;
    }

    // n server connections, each after one GET answered (200, text/html,
    // its length): idle, as a browser leaves it. Managed objects, as the
    // transport's (the machine holds a vector of the library's)
    vector<tracked_ptr<ServerConnection<Quiet>>> idle_servers(size_t n, const ServerSettings& s) {
        static Quiet quiet;
        vector<tracked_ptr<ServerConnection<Quiet>>> all;
        all.reserve(n);
        std::string block;
        block.reserve(256);
        const std::string& in = browser_get();
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<ServerConnection<Quiet>> m = make_tracked<ServerConnection<Quiet>>(quiet, s);
            m->start(1);
            auto r = m->feed(reinterpret_cast<const uint8_t*>(in.data()), in.size(), 1);
            EXPECT_TRUE(r.has_value() && *r == in.size());
            block.clear();
            m->encoder().begin_block(block);
            m->encoder().encode(block, ":status", "200");
            m->encoder().encode(block, "content-type", "text/html; charset=utf-8");
            m->encoder().encode(block, "content-length", "1024");
            EXPECT_TRUE(m->send_headers(1, reinterpret_cast<const uint8_t*>(block.data()), block.size(), true));
            m->release(1);
            m->written(m->output().size());
            EXPECT_EQ(m->open_streams(), 0u);
            all.push_back(m);
        }
        return all;
    }
}

// What an idle server connection holds (memory survey A1; the mem-per-unit
// benchmark's h2_idle): its stream table follows the streams open, its
// HPACK tables their entries, the queue of waiting requests is made with
// the first. Per connection: its table's first 16
// places of 48 bytes (768, kept once made), the decoder's table with the
// GET's five entries (a block of 256 then 512 bytes, the old one beside the
// new while it is copied, and 8 places of 12: about 870), the encoder's
// with the answer's two (256 + 96), the decoder's scratch for the block's
// names and values (about 200, a string's growth: 256) and their places (9
// of 24, a vector's growth: 384), the output's own string (the SETTINGS
// and answers, about 100 bytes, its growth: 128); with the allocator's
// rounding, 4 KB (the machine itself is a managed object, as the
// transport's: not counted here). The tables made at the limits took
// 512 x 48 + 1002 x 4 +
// 2 x 9.7 KB (48 KB) at the default 250 streams, 32768 x 48 + 40002 x 4
// (1.7 MB) at 10 000
TEST(H2Connection_Tests, Memory_AnIdleConnectionHoldsLittle) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the unmanaged allocations are not counted in this program";
    }
    const double bound = 4096;
    for (uint32_t streams : {250u, 10000u}) {
        ServerSettings s;
        s.max_concurrent_streams = streams;
        auto r = memory_linearity::measure([](size_t n) { return n; },
                                           [&](size_t n) {
                                               auto all = idle_servers(n, s);
                                               return all.size();
                                           },
                                           memory_linearity::Options{.n = 100, .peak_per_unit = bound, .allocated_per_unit = 4 * bound,
                                                                     .which = memory_linearity::memory::unmanaged});
        std::printf("h2 server connection, %u streams: %s\n", streams, r.describe().c_str());
        EXPECT_TRUE(r.ok || r.skipped) << r.describe();
    }
}

// A burst leaves nothing behind (memory survey A1, A2): 100 handlers whose
// streams the client reset, three waves of 100 more waiting for them (300
// in the queue: it grew to 512 places), all served; 300 fields of 1000
// bytes in one field block across CONTINUATIONs (about 190 KB Huffman
// coded, gathered; 300 KB of names and values in the decoder's scratch:
// both past KeepRoom); 5000 PINGs answered in one output (85 KB). After it the
// machine holds no more than an idle connection that used its HPACK tables
// to their size: the decoder's at 4096 (twice 4096 + 1 bytes and 129
// entries of 12: 9.7 KB), the encoder's the same, and the first blocks of
// the rest (the table's 16 places, a field block's and the output's
// strings, the scratch below KeepRoom: 4 KB). The machine kept the
// largest of each: the gathered block, the scratch and the output's 85 KB
TEST(H2Connection_Tests, Memory_ABurstLeavesNothingBehind) {
    ServerSettings s;
    s.max_concurrent_streams = 100;
    s.max_header_list_size = 1u << 20;   // a block of 300 KB is a list within the limit (its bytes within 2 MB)
    Rig r(s);
    ASSERT_TRUE(r.feed().has_value());
    auto answer = [&](uint32_t id) {
        std::string b;
        r.m.encoder().begin_block(b);
        r.m.encoder().encode(b, ":status", "200");
        ASSERT_TRUE(r.m.send_headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true));
        r.m.release(id);
    };
    uint32_t id = 1;
    std::vector<uint32_t> running;
    for (int i = 0; i < 100; ++i, id += 2) {
        r.request(id, "/run");
        running.push_back(id);
    }
    ASSERT_TRUE(r.feed().has_value());
    ASSERT_EQ(r.m.handlers(), 100u);
    std::vector<uint32_t> last;
    for (int wave = 0; wave < 3; ++wave) {
        for (uint32_t x = (wave == 0 ? 1 : id - 200); x < id; x += 2) {
            r.w().rst_stream(x, ErrorCode::cancel);   // the client resets what it opened: the places free, the handlers run
        }
        last.clear();
        for (int i = 0; i < 100; ++i, id += 2) {
            r.request(id, "/wait");
            last.push_back(id);
        }
        auto fed = r.feed();
        ASSERT_TRUE(fed.has_value()) << fed.error().what;
    }
    ASSERT_EQ(r.sink.requests.size(), 400u);
    EXPECT_GT(r.m.held_bytes(), 300u * 4);   // the queue of 300 identifiers
    for (uint32_t x : running) {
        r.m.release(x);   // the handlers end: the last wave starts, the reset ones are skipped
    }
    ASSERT_EQ(r.sink.started.size(), 100u);
    for (uint32_t x : last) {
        answer(x);
    }
    r.drain();
    EXPECT_EQ(r.m.open_streams(), 0u);
    // 300 KB of fields in one block across CONTINUATIONs, then its stream answered
    std::vector<std::pair<std::string, std::string>> fields;
    for (int i = 0; i < 300; ++i) {
        fields.emplace_back("x-field-" + std::to_string(i), bytes(1000, char('a' + i % 26)));
    }
    const std::string big = r.block("/big", fields);
    ASSERT_GT(big.size(), size_t(KeepRoom));
    size_t at = std::min<size_t>(big.size(), DefaultMaxFrameSize);
    r.w().headers(id, reinterpret_cast<const uint8_t*>(big.data()), at, true, false);
    while (at < big.size()) {
        const size_t k = std::min<size_t>(big.size() - at, DefaultMaxFrameSize);
        r.w().continuation(id, reinterpret_cast<const uint8_t*>(big.data()) + at, k, at + k == big.size());
        at += k;
    }
    auto fed = r.feed();
    ASSERT_TRUE(fed.has_value()) << fed.error().what;
    ASSERT_EQ(r.sink.requests.back().path, "/big");
    answer(id);
    // 5000 PINGs in one feed: their answers in one output, then written
    const uint8_t opaque[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    for (int i = 0; i < 5000; ++i) {
        r.w().ping(opaque, false);
    }
    ASSERT_TRUE(r.feed().has_value());
    EXPECT_EQ(r.count(FrameType::ping), 5000u);
    EXPECT_EQ(r.m.open_streams(), 0u);
    const size_t held = r.m.held_bytes();
    std::printf("h2 server connection after the burst: %zu bytes held\n", held);
    EXPECT_LE(held, 2 * (2 * 4096 + 1 + 129 * 12) + 4096u);
}
