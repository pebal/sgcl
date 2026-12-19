//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server and http::client: what a connection whose peer went away
// mid-input, or whose work ended, leaves in plain memory for the
// collector's sweep (DESIGN 1388, tests/net/dropped_plain.h). The server,
// HTTP/1.1: a head that never ends grows the connection's read block (Wire)
// from io's 8 KB to the head's limit; HTTP/2 over h2c: a field block across
// CONTINUATIONs that never ends fills the machine's field block up to its
// limit. Both were plain memory let go of by the sweep alone (probe 1385's
// F5 and F4: 32 760 and 73 142 B a connection against 8 186 and 7 607 B of
// the controls, no cycle in 100 connections). The client: the same read
// block grows for a response's head or an HTTP/2 frame, and each end of the
// client's work with it gives the room back (Wire::let_go_room): a failed
// exchange, a response read to its end on a connection that is not pooled,
// the end of the HTTP/2 reader, whose machine gives its field block back
// there too. Those blocks are counted plain memory (DESIGN 1412): a live
// connection's are in the collector's count, and each test bounds what a
// connection leaves to the sweep counted or not, the heap's whole figure
// (tests/net/dropped_plain.h says why not the counted figure alone). The
// event reader's parser: a reader let go of inside an event, and the end of
// the reading.
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <tests/common/eventually.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/http/events.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/net.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
// the library's own state the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/detail/server_state_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;
    namespace hd = sgcl::net::http::detail;

    struct Serving {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Serving(http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Serving() {
            server.close();
            (void)serving.wait();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    // Every connection of the server ended (its task past its close and
    // out of the server's list), waited for by the list, never for a time:
    // the 60 s is only a net for a server that never gets there
    void wait_no_connections(const http::server& s) {
        const auto& impl = hd::ServerAccess::impl(s);
        const auto limit = std::chrono::steady_clock::now() + 60s;
        while (!impl->snapshot().empty()) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "a connection still served after 60 s";
            }
            std::this_thread::sleep_for(200us);
        }
    }

    // One connection: the bytes, our end of writing, whatever the server
    // answers read to its close, then the server's end of it waited for
    void one(const Serving& r, const std::string& bytes) {
        auto c = net::tcp::connect(string(r.address()));
        ASSERT_TRUE(c);
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        // from the caller's bytes: a managed copy of them would bring the
        // collector's cycle that sweeps what the loop measures
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        (void)c->close_write();
        std::byte b[4096];
        for (;;) {
            auto n = c->read(b);
            if (!n || *n == 0) {
                break;
            }
        }
        (void)c->close();
        wait_no_connections(r.server);
    }

    std::string frame(uint8_t type, uint8_t flags, uint32_t stream, const std::string& payload) {
        std::string f;
        f += char(payload.size() >> 16);
        f += char(payload.size() >> 8);
        f += char(payload.size());
        f += char(type);
        f += char(flags);
        f += char((stream >> 24) & 0x7F);
        f += char(stream >> 16);
        f += char(stream >> 8);
        f += char(stream);
        return f + payload;
    }
}

// HTTP/1.1: a head of 31 000 bytes (under max_header_bytes, 32 KB), never
// ended, against one byte of a request. The read block grows to the head's
// limit by doubling (8, 16, 32 KB); at 39f17e0a1 it was a plain block the
// sweep alone gave back: 24 594 B a connection beyond the control, as this
// test printed there (it fails there). Now the room past the 8 KB block,
// plain as the block, is given back when the connection's work ends (the
// client gone: Wire::let_go_room at the end of serve_exchanges; DESIGN
// 1388, 1394), and the block is counted plain memory (DESIGN 1412). The
// bound: what a connection with input may leave beyond the control,
// counted or not, 4 096 B (the heap's noise over a loop of a few dozen
// connections, a fraction of the 8 KB block the control makes)
TEST(HttpDroppedPlain, AHeadNeverEndedLeavesNoPlainMemory) {
    Serving r{http::server()};
    const std::string head = "GET / HTTP/1.1\r\nHost: a\r\nX-A: " + std::string(31000, 'x');
    auto d = sgcl_test::dropped_plain("http1 head", 32, [&](bool input) { one(r, input ? head : std::string("G")); });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " connections, counted or not";
}

// HTTP/2 by prior knowledge (h2c): a HEADERS without END_HEADERS and three
// CONTINUATIONs of 16 000 bytes (64 000 in all, under the block's limit of
// max(2 x max_header_list_size, 64 KB)), never ended, against the preface
// and SETTINGS alone. At 39f17e0a1 the machine's field block (and the
// connection's own encoding and output buffers) stayed plain until the
// sweep: 65 570 B a connection beyond the control, as this test printed
// there (it fails there). The bound as above
TEST(HttpDroppedPlain, AFieldBlockNeverEndedLeavesNoPlainMemory) {
    http::server s;
    s.h2c = true;
    Serving r{s};
    const std::string start = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n" + frame(4, 0, 0, "");
    std::string block = start + frame(1, 0x1, 1, std::string(16000, '\x40'));   // HEADERS, END_STREAM, no END_HEADERS
    for (int i = 0; i < 3; ++i) {
        block += frame(9, 0, 1, std::string(16000, '\x40'));
    }
    auto d = sgcl_test::dropped_plain("h2c field block", 32, [&](bool input) { one(r, input ? block : start); });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " connections, counted or not";
}

namespace {
    // An HPACK integer of an N-bit prefix (RFC 7541 §5.1), its first byte's
    // high bits `first`
    std::string hpack_int(uint8_t first, int prefix, size_t v) {
        std::string out;
        const size_t max = (size_t(1) << prefix) - 1;
        if (v < max) {
            out += char(first | uint8_t(v));
            return out;
        }
        out += char(first | uint8_t(max));
        v -= max;
        while (v >= 128) {
            out += char(0x80 | (v & 0x7F));
            v >>= 7;
        }
        out += char(v);
        return out;
    }

    // A literal field without indexing, its name new (§6.2.2), no Huffman
    std::string hpack_literal(const std::string& name, const std::string& value) {
        return std::string(1, '\0') + hpack_int(0, 7, name.size()) + name + hpack_int(0, 7, value.size()) + value;
    }

    // A whole request on stream 1 after the preface and our SETTINGS: GET /
    // (:method GET, :scheme http, :path / from the static table, §A) and the
    // fields given, as HEADERS and CONTINUATIONs of at most 16 000 bytes,
    // END_STREAM on the HEADERS, END_HEADERS on the last
    std::string h2c_request(const std::string& fields) {
        const std::string block = std::string("\x82\x86\x84") + hpack_literal(":authority", "x") + fields;
        std::string out = std::string("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n") + frame(4, 0, 0, "");
        size_t at = 0;
        bool first = true;
        do {
            const size_t k = std::min<size_t>(16000, block.size() - at);
            const bool last = at + k == block.size();
            out += frame(first ? 1 : 9, uint8_t((first ? 0x1 : 0) | (last ? 0x4 : 0)), 1, block.substr(at, k));
            at += k;
            first = false;
        } while (at < block.size());
        return out;
    }
}

// HTTP/2, a whole field block of 30 000 bytes of fields (two of 15 000,
// under the 32 KB max_header_list_size the server announces) decoded and
// answered (404, no route), against a request with no field of its own.
// The decoder's scratch takes the block's names and values and its refs a
// place a field; both are kept up to 64 KB between blocks and given back
// at the connection's end (Decoder::let_go_room through the machine's,
// DESIGN 1412), not with the connection's state at the sweep. Bound as
// above. With that give-back taken out the room waits for the sweep (the
// review's F1 of package 1412)
TEST(HttpDroppedPlain, ALargeFieldBlockDecodedLeavesNoPlainMemory) {
    http::server s;
    s.h2c = true;
    Serving r{s};
    const std::string small = h2c_request("");
    const std::string large = h2c_request(hpack_literal("x-a", std::string(15000, 'a')) + hpack_literal("x-b", std::string(15000, 'b')));
    auto d = sgcl_test::dropped_plain("h2c large field block", 32, [&](bool input) { one(r, input ? large : small); });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " connections, counted or not";
}

// The same block malformed (a field name in upper case, RFC 9113 §8.2.1):
// decoded whole, then its stream reset with PROTOCOL_ERROR from the list of
// a feed's malformed streams (ServerH2::_malformed), which is given back at
// the connection's end beside the decoder's room. The list's own few bytes
// are under what a loop can see; the decoder's room shows as above
TEST(HttpDroppedPlain, AMalformedFieldBlockLeavesNoPlainMemory) {
    http::server s;
    s.h2c = true;
    Serving r{s};
    const std::string small = h2c_request("");
    const std::string large = h2c_request(hpack_literal("x-a", std::string(15000, 'a')) + hpack_literal("X-B", std::string(15000, 'b')));
    auto d = sgcl_test::dropped_plain("h2c malformed field block", 32, [&](bool input) { one(r, input ? large : small); });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " connections, counted or not";
}

// --- the client's side ------------------------------------------------------------------------

namespace {
    // One exchange of an http::client against this thread as its server:
    // `answer` gets the accepted connection once the request has come (its
    // head, or for h2c its HEADERS) and writes; the listener is closed, our
    // writing ended, the client's result waited for, `after` given it, and
    // the connection closed. The client's work with its connection has ended
    // by then: the exchange failed, or its body was read to its end. The
    // listener goes first: an HTTP/2 GET whose connection was lost goes again
    // on a new connection (twice at most), which then is refused at once
    // instead of waiting in the listener's backlog for an answer
    template<class Answer, class After>
    void client_exchange(bool h2c, Answer&& answer, After&& after) {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l);
        auto accepting = async::spawn(l->async_accept());
        http::client web;
        web.h2c = h2c;
        auto asking = async::spawn(web.async_get(sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/")));
        auto accepted = async::with_timeout(std::move(accepting), 60s).wait();   // a net, not a measure
        ASSERT_TRUE(accepted && *accepted);
        auto server = std::move(*accepted);
        server->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));
        answer(*server);
        (void)l->close();
        (void)server->close_write();
        auto r = asking.wait();
        after(r);
        (void)server->close();
    }

    void write_text(const net::connection& c, const std::string& bytes) {
        // from the test's bytes: a managed copy would bring a cycle
        (void)c.write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()));
    }

    // The request's head read, to its blank line
    void read_head(const net::connection& c) {
        std::string got;
        std::byte b[4096];
        while (got.find("\r\n\r\n") == std::string::npos) {
            auto n = c.read(b);
            if (!n || *n == 0) {
                return;
            }
            got.append(reinterpret_cast<const char*>(b), *n);
        }
    }

    // Our SETTINGS first (the server's preface, RFC 9113 §3.4: a client may
    // wait for it before its request), then the client's preface and frames
    // read until a HEADERS with END_HEADERS (§4.1, §6.2)
    void read_to_headers(const net::connection& c) {
        write_text(c, frame(4, 0, 0, ""));
        std::string got;
        std::byte b[4096];
        size_t at = 24;   // past the preface
        for (;;) {
            while (got.size() >= at + 9) {
                const size_t len = (size_t(uint8_t(got[at])) << 16) | (size_t(uint8_t(got[at + 1])) << 8) | uint8_t(got[at + 2]);
                if (got.size() < at + 9 + len) {
                    break;
                }
                const bool headers_end = got[at + 3] == 1 && (uint8_t(got[at + 4]) & 0x4);
                at += 9 + len;
                if (headers_end) {
                    return;
                }
            }
            auto n = c.read(b);
            if (!n || *n == 0) {
                return;
            }
            got.append(reinterpret_cast<const char*>(b), *n);
        }
    }

}

// HTTP/1.1, a failed exchange (src/net/http/client.cpp, the exchange's
// `failed`): a server answers 500 000 bytes of a head that never ends
// (under max_response_header_bytes, 1 MiB) and ends; the client's read
// block grows to 512 KB and the exchange fails (unexpected EOF). The
// control: one byte, then the end. At 39f17e0a1 the room waited for the
// sweep: 516 096 B an exchange beyond the control, and 516 292 B on the
// package with that one let-go taken out of `failed`, as this test printed
// (the review's probe; DESIGN 1388). The bound as above
TEST(HttpDroppedPlain, AClientsHeadNeverEndedLeavesNoPlainMemory) {
    static const std::string big = "HTTP/1.1 200 OK\r\nX-A: " + std::string(500000, 'x');
    auto d = sgcl_test::dropped_plain("http1 client head", 16, [&](bool input) {
        client_exchange(
            false,
            [&](const net::connection& c) {
                read_head(c);
                write_text(c, input ? big : std::string("H"));
            },
            [](const expected<http::response, io::error>& r) { EXPECT_FALSE(r); });
    });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " exchanges, counted or not";
}

// HTTP/1.1, a connection that is not pooled (src/net/http/client.cpp, the
// body's end): a response of a head of 20 000 bytes with Connection: close,
// its body of one byte read to its end. The read block grows to 32 KB for
// the head; the body's end closes the connection. The control: the same
// response with a head of a few bytes. 24 568 B an exchange beyond the
// control at 39f17e0a1, 24 614 B on the package with the let-go of the
// body's end taken out, as this test printed. The bound as above
TEST(HttpDroppedPlain, AClientsLargeHeadOnAClosedConnectionLeavesNoPlainMemory) {
    static const std::string big = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 1\r\nX-A: " + std::string(20000, 'x') + "\r\n\r\nx";
    static const std::string small = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 1\r\n\r\nx";
    auto d = sgcl_test::dropped_plain("http1 client not pooled", 16, [&](bool input) {
        client_exchange(
            false,
            [&](const net::connection& c) {
                read_head(c);
                write_text(c, input ? big : small);
            },
            [](const expected<http::response, io::error>& r) {
                ASSERT_TRUE(r);
                auto t = r->text();
                ASSERT_TRUE(t);
                EXPECT_EQ(t->as_string_view(), "x");
            });
    });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " exchanges, counted or not";
}

// HTTP/2 by prior knowledge, the end of the client's reader
// (src/net/http/detail/h2/transport.cpp): the server's SETTINGS, the
// request's HEADERS read, then a DATA frame of stream 1 announcing 16 000
// bytes (under the 16 384 a client takes by default) of which 12 000 come,
// then the end. The
// client's read block grows past 8 KB for the frame; the reader ends at the
// end of the input, the request failed. The control: the frame's header and
// 10 bytes of it. 8 163 B an exchange beyond the control at 39f17e0a1,
// 8 192 B on the package with the reader's let-go taken out, as this test
// printed. The bound as above. A first form of this test waited forever: a
// GET whose HTTP/2 connection was lost goes again on a new connection, and
// the listener, still open, kept it in its backlog (client_exchange now
// closes it first)
TEST(HttpDroppedPlain, AClientsFrameNeverEndedLeavesNoPlainMemory) {
    static const std::string big = frame(0, 0, 1, std::string(16000, 'x')).substr(0, 9 + 12000);
    static const std::string small = frame(0, 0, 1, std::string(16000, 'x')).substr(0, 9 + 10);
    auto d = sgcl_test::dropped_plain("h2c client frame", 16, [&](bool input) {
        client_exchange(
            true,
            [&](const net::connection& c) {
                read_to_headers(c);
                write_text(c, input ? big : small);
            },
            [](const expected<http::response, io::error>& r) { EXPECT_FALSE(r); });
    });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " exchanges, counted or not";
}

// HTTP/2 by prior knowledge, the client's machine (src/net/http/detail/h2/
// connection.h, transport.cpp): the server's SETTINGS, the request's
// HEADERS read, then a HEADERS of stream 1 without END_HEADERS and three
// CONTINUATIONs of 16 000 bytes (64 000 in all, under the block's limit),
// never ended, then the end. The machine gathers the field block, the
// client's read block grows for the frames; the reader ends at the end of
// the input, the request failed, and the reader's end gives the machine's
// room and the transport's blocks back (DESIGN 1412). The control: a
// HEADERS of 10 bytes without END_HEADERS. Before the package the field
// block was plain memory outside the count, left to the sweep: the figures
// this test printed on the old code are in the package's report (it fails
// there). The bound as above
TEST(HttpDroppedPlain, AClientsFieldBlockNeverEndedLeavesNoPlainMemory) {
    static const std::string big = [] {
        std::string b = frame(1, 0, 1, std::string(16000, '\x40'));   // HEADERS, no END_HEADERS
        for (int i = 0; i < 3; ++i) {
            b += frame(9, 0, 1, std::string(16000, '\x40'));          // CONTINUATION, none ends the block
        }
        return b;
    }();
    static const std::string small = frame(1, 0, 1, std::string(10, '\x40'));
    auto d = sgcl_test::dropped_plain("h2c client field block", 16, [&](bool input) {
        client_exchange(
            true,
            [&](const net::connection& c) {
                read_to_headers(c);
                write_text(c, input ? big : small);
            },
            [](const expected<http::response, io::error>& r) { EXPECT_FALSE(r); });
    });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " exchanges, counted or not";
}

// A live connection's blocks are in the collector's count (DESIGN 1412):
// 16 HTTP/1.1 connections, each holding a head of 600 000 bytes not yet
// ended, to a server whose max_header_bytes is 1 MiB. Each one's read block
// (Wire) grows past its head and stays while the connection waits for the
// rest. The count of plain memory (collector::statistics::plain_bytes)
// rises by those blocks while the connections live: at least half of
// 16 x 600 000 bytes (a thread's word holds up to 64 KB of its count not
// yet brought, either way: 24 workers, 1.5 MB at most, against 9.6 MB).
// Before the package the block was plain memory outside the count: the
// count did not rise and the wait ran out. Then the connections end and
// each gives its room past the 8 KB block back (Wire::let_go_room): the
// count falls back below a quarter of the blocks
TEST(HttpDroppedPlain, ALiveConnectionsBlocksAreCounted) {
    http::server s;
    s.max_header_bytes = size_t(1) << 20;
    Serving r{s};
    const std::string head = "GET / HTTP/1.1\r\nHost: a\r\nX-A: " + std::string(600000, 'x');
    constexpr size_t k = 16;
    const size_t blocks = k * 600000;
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t before = counted_plain_bytes();
    vector<net::connection> held;
    for (size_t i = 0; i < k; ++i) {
        auto c = net::tcp::connect(string(r.address()));
        ASSERT_TRUE(c);
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(head.data()), head.size())));
        held.push_back(*c);
    }
    size_t rose = 0;
    EXPECT_TRUE(test_wait::eventually([&] {
        const size_t now = counted_plain_bytes();
        rose = now > before ? now - before : 0;
        return rose >= blocks / 2;
    })) << "the count rose by " << rose << " B with " << k << " connections holding " << head.size() << " B each";
    std::printf("live connections: the count rose by %zu B with %zu connections holding %zu B each\n", rose, k, head.size());
    for (auto& c : held) {
        (void)c.close();
    }
    held.clear();
    wait_no_connections(r.server);
    size_t left = 0;
    EXPECT_TRUE(test_wait::eventually([&] {
        const size_t now = counted_plain_bytes();
        left = now > before ? now - before : 0;
        return left < blocks / 4;
    })) << "the count still " << left << " B above its start after the connections' end";
}

// --- the event reader -------------------------------------------------------------------------

namespace {
    // A reader over the test's bytes, read where they lie: a copy for each
    // reader would be plain memory of the loop's own
    struct TextBody : io::mixin::reader<TextBody> {
        using families = sgcl::families<io::family::reader>;

        const std::string* text = nullptr;
        size_t at = 0;

        expected<size_t, io::error> read(span<byte> out) {
            const size_t n = std::min(out.size(), text->size() - at);
            std::copy(text->data() + at, text->data() + at + n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            co_return read(out);
        }
    };

    http::event_reader event_reader_over(const std::string& text) {
        tracked_ptr body = make_tracked<TextBody>();
        body->text = &text;
        return http::event_reader(io::reader(body));
    }
}

// An event reader let go of inside an event (src/net/http/events_state.h,
// EventParser): the stream's first event, a data line of 12 000 bytes, is
// given; the second has begun in the same block of 16 KiB, its data line
// cut, when the program lets go of the reader. The parser's line grew to
// the first event's line and keeps that room (under BufferKeep, 64 KB),
// and so does its event's data; both are counted plain memory now (DESIGN
// 1412), left with the reader to the sweep (it has no close), counted
// meanwhile, so readers let go of bring their cycle. The sizes keep each
// block in the system allocator's small blocks (512-byte steps): the count
// is of the bytes asked for, the heap's figure of the blocks given, and a
// block of 30 KB or more takes a step of 32 KB there (a first form of
// 30 000 bytes left 19 112 B a reader of that difference). The control:
// one event "data:a". Two assertions, each guarding one thing:
// - What a reader let go of leaves to the sweep: the heap's whole figure,
//   counted and uncounted together, below the two blocks a reader inside
//   the event holds (the line, "data:" and 12 000 bytes, and the event's
//   data, 12 000: each a block of its size class with the counted
//   allocator's head, tests/common/plain_bytes.h) and the 4 096 B a reader
//   the bound gave before: a third block of 4 KB or more fails it. Not the
//   uncounted figure: the count lags the truth by up to 64 KB a thread
//   whose word has not reached its step (DESIGN 1399), and the sweep's
//   destructors run on several threads, so the subtraction put the words
//   of six to nine threads of the readers' blocks into it (probe 1617-B:
//   11 212 to 17 995 B a reader at n = 32 in the program's whole order,
//   the heap's figure 24 576 B a reader each time); no word holds back the
//   heap's figure (dropped_plain.h).
// - That the two blocks are counted, which the heap's figure does not see:
//   32 readers made and held inside the event on this thread, the bytes
//   each one's making counted read from this thread's own word of the
//   count (src/core/detail/counted_memory.h: brought to the shared count
//   first, so that it starts at zero, and read after the reader's first
//   event), their sum at least the two blocks' 24 000 bytes a reader. Not
//   the shared count's rise (collector::statistics::plain_bytes): another
//   thread brings what it freed before the window into it whenever its word
//   passes its step or the thread ends, which the window cannot keep out,
//   the collector standing at a cycle's start included (round 1's whole
//   runs in the seed's order: rises of 538 641 and 476 833 B, the second
//   with the collector standing, against 768 512 by filter). With the line and the data on std::string,
//   as before package 1412, this assertion fails (nothing counted) and the
//   heap's bound still passes (package 1618's round 1: the review's probe
//   read 24 576 B a reader uncounted, the heap's figure the same).
TEST(HttpEventsDroppedPlain, AReaderLetGoOfInsideAnEventLeavesNoPlainMemory) {
    static const std::string big = "data:" + std::string(12000, 'x') + "\n\ndata:" + std::string(10000, 'y');
    static const std::string small = "data:a\n\n";
    auto d = sgcl_test::dropped_plain("event reader inside an event", 32, [&](bool input) {
        auto r = event_reader_over(input ? big : small);
        auto e = r.next();
        ASSERT_TRUE(e);
        ASSERT_TRUE(e->has_value());
        EXPECT_EQ((*e)->data.size(), input ? 12000u : 1u);
    });
    const double held = counted_block(5 + 12000) + counted_block(12000);   // the line and the event's data
    EXPECT_LT(d.heap_per_connection(), held + 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n
                                                      << " readers (uncounted " << d.per_connection() << " B a reader)";
    // the readers' blocks counted: k held inside the event, each one's
    // counted bytes read from this thread's word
    const size_t k = 32;
    size_t counted = 0;
    size_t unarmed = 0;   // a word not at zero after its flush (a thread that never counted, as with the buffers on std::string)
    sgcl::vector<http::event_reader> readers;
    readers.reserve(k);
    for (size_t i = 0; i < k; ++i) {
        sgcl::detail::counted_flush();
        const ptrdiff_t from = sgcl::detail::counted_line.word;
        unarmed += from != 0 ? 1 : 0;
        auto r = event_reader_over(big);
        auto e = r.next();
        ASSERT_TRUE(e);
        ASSERT_TRUE(e->has_value());
        const ptrdiff_t to = sgcl::detail::counted_line.word;
        counted += to > from ? size_t(to - from) : 0;
        readers.push_back(r);
    }
    std::printf("event reader held inside an event: k=%zu counted %zu B, %zu B a reader\n", k, counted, counted / k);
    EXPECT_EQ(unarmed, 0u);
    EXPECT_GE(counted, k * (12000 + 12000)) << "counted " << counted << " B over " << k << " readers held";
    EXPECT_EQ(readers.size(), k);
}

// The end of the reading inside an event (EventParser::finish): a data line
// of 30 000 bytes and one of 20 000 begin an event the stream's end cuts;
// next() gives the end and the program lets go of the reader. The end gives
// the line's and the event's room back (DESIGN 1412), so nothing of them
// waits for the sweep, counted or not. Before the package the end emptied
// them and kept their room, plain memory outside the count, to the sweep:
// the figures this test printed on the old code are in the package's report
// (it fails there). The control: "data:a" cut by the end. The bound as
// above
TEST(HttpEventsDroppedPlain, AReadersEndGivesTheEventsRoomBack) {
    static const std::string big = "data:" + std::string(30000, 'x') + "\ndata:" + std::string(20000, 'z');
    static const std::string small = "data:a";
    auto d = sgcl_test::dropped_plain("event reader's end", 32, [&](bool input) {
        auto r = event_reader_over(input ? big : small);
        auto e = r.next();
        ASSERT_TRUE(e);
        EXPECT_FALSE(e->has_value());   // the end: the cut event is dropped
    });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " readers, counted or not";
}

// An event source closed inside an event (event_source::close, RULES 3.6
// e): the server sends one event and the start of a second, a data line of
// 12 000 bytes it never ends, in one write, then a comment every 5 ms until
// the client has gone; the program takes the first event and closes the
// source. The reader's parser holds the cut line (counted plain memory,
// DESIGN 1412); close() ends the reading when no next is running, so the
// line's room goes back there, not with the source at the sweep (the
// review's F6 of package 1412). The control: a cut line of one byte. The
// bound as above
TEST(HttpEventsDroppedPlain, ASourceClosedInsideAnEventGivesTheRoomBack) {
    static const std::string big = "data:a\n\ndata:" + std::string(12000, 'x');
    static const std::string small = "data:a\n\ndata:b";
    std::atomic<bool> input_now{false};
    http::server s;
    s.route("GET /events", [&](http::request, http::response_writer w) -> async::task<> {
        w.set_header("Content-Type", "text/event-stream");
        const std::string& t = input_now.load() ? big : small;
        (void)w.write(span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size()));
        if (!co_await w.async_flush()) {
            co_return;
        }
        for (;;) {   // until the client has gone: its close fails a write
            co_await async::sleep(5 * millisecond);
            (void)w.write(span<const byte>(reinterpret_cast<const byte*>(":\n"), 2));
            if (!co_await w.async_flush()) {
                co_return;
            }
        }
    });
    Serving r{s};
    http::client c;
    c.proxy = net::http::proxy();
    const string url = string("http://" + r.address() + "/events");
    auto d = sgcl_test::dropped_plain("event source closed inside an event", 32, [&](bool input) {
        input_now = input;
        http::event_source src(c, url, http::event_source::options());
        auto e = src.next();
        ASSERT_TRUE(e);
        EXPECT_EQ(e->data, string("a"));
        src.close();
        wait_no_connections(r.server);
    });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " sources, counted or not";
}
