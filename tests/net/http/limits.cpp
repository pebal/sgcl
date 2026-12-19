//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http: the limits of the audit's package P7 (DESIGN 540, groups (a) and
// (h)). A declared Content-Length is not made before its bytes (a body of
// a megabyte announced and not sent costs no megabyte, one past the limit
// fails before a read), the bounds of the exact path; chunked framing past
// what its data forgives (Go's CVE-2023-39326 rule) is 400, one byte a chunk
// is not; a body whose bytes stop coming ends after body_idle_timeout (408,
// a steady trickle read whole, zero for none, read_timeout's deadline
// first); an h2c preface cut short waited for as a head; a form read no
// further than its 10 MB; the client's interim responses at most five; a
// WebSocket frame grown by what came; rate_limit at the same cost with its
// table full, least recently used dropped first; max_connections; Digest
// auth-int refusing a forged nonce before a byte of the body.
#include <tests/types.h>
#include <src/net/http/detail/websocket.h>
#include <tests/common/linearity.h>
#include <tests/common/eventually.h>
#include <sgcl/async/timeout.h>
#include <sgcl/net/http/http.h>
#include <src/net/http/detail/parser.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/middleware_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;
    namespace hd = sgcl::net::http::detail;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // The managed bytes of the live buffers (strings' and vectors'), after
    // a full cycle
    size_t buffer_bytes() {
        collector::force_collect(true);
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (s.buffers) {
                n += s.live_bytes;
            }
        }
        return n;
    }

    // The managed objects alive now, by address, sorted (a full cycle first)
    std::vector<uintptr_t> live_objects() {
        std::vector<uintptr_t> out;
        {
            auto [guard, objects] = collector::get_live_objects();
            out.reserve(objects.size());
            for (void* p : objects) {
                out.push_back(reinterpret_cast<uintptr_t>(p));
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // The bytes of a read's room, made since `before` (live_objects()): of
    // the objects made since then, the least that holds `room` bytes or
    // more (its slot or pages: the bytes that die with it alone, and the
    // room holds nothing). Only objects made since `before` count, so that
    // another test's objects that die meanwhile take nothing off; one of
    // them made meanwhile and as large is passed over for the smaller
    // room. 0 while no such object is there
    size_t room_made_since(const std::vector<uintptr_t>& before, size_t room) {
        const auto now = live_objects();
        std::vector<uintptr_t> made;
        std::set_difference(now.begin(), now.end(), before.begin(), before.end(), std::back_inserter(made));
        size_t least = 0;
        for (uintptr_t p : made) {
            const size_t bytes = collector::get_retained(reinterpret_cast<const void*>(p)).bytes;
            if (bytes >= room && (!least || bytes < least)) {
                least = bytes;
            }
        }
        return least;
    }

    void put(const net::connection& c, const std::string& s) {
        ASSERT_TRUE(c.write(sgcl::string(std::string_view(s))));
    }

    struct Running {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Running(http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        net::connection connect() const {
            return *net::tcp::connect(listener.local_endpoint());
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }
    };

    // What the server sends back to the end of a head (or its close),
    // within `within`: 30 s where a head comes, a net (RULES, tests
    // under load), not a measure; a short `within` is a window in which
    // nothing may come
    std::string head_within(const net::connection& c, std::chrono::milliseconds within) {
        std::string got;
        c.set_read_deadline(sgcl::clock::now() + within);
        char buf[4096];
        while (got.find("\r\n\r\n") == std::string::npos) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
            if (!n || *n == 0) {
                break;
            }
            got.append(buf, *n);
        }
        return got;
    }

    template<class T>
    bool done_within(const async::task<T>& t, std::chrono::milliseconds within) {
        auto until = std::chrono::steady_clock::now() + within;
        while (!t.done() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(5ms);
        }
        return t.done();
    }

    void settle(async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(20ms);
        clock.advance(0ms);
    }

    // A body of HTTP/1.1 over the ends of an in-memory connection: the
    // request's side reads from `wire`, the test writes to `peer`
    struct MemoryBody {
        net::connection peer;
        net::connection near;
        tracked_ptr<hd::Wire> wire;
        tracked_ptr<hd::Body> body;

        MemoryBody(uint64_t length, uint64_t limit) {
            auto [a, b] = net::connection::in_memory();
            peer = a;
            near = b;
            wire = make_tracked<hd::Wire>(near);
            hd::BodyFraming f;
            f.kind = hd::Framing::length;
            f.length = length;
            body = make_tracked<hd::Body>(wire, f, limit, false);
        }

        ~MemoryBody() {
            (void)peer.close();
            (void)near.close();
        }
    };

    std::string pattern(size_t n) {
        std::string s(n, 'a');
        for (size_t i = 0; i < n; ++i) {
            s[i] = char('a' + i % 26);
        }
        return s;
    }
}

// --- a declared length -----------------------------------------------------------------------

// A Content-Length of a megabyte and nothing after it: the read waits with
// no megabyte made (the body gathered as its bytes come, in unmanaged
// memory); its bytes, when they come, read whole. Before: a string (a
// vector) of the declared size at once, 10^4 times the bytes of the head
TEST(HttpLimits_Tests, ADeclaredLengthIsNotMadeBeforeItsBytes) {
    const size_t n = size_t(1) << 20;
    const std::string bytes = pattern(n);
    for (bool as_text : {true, false}) {
        SCOPED_TRACE(as_text ? "read_text" : "read_everything");
        MemoryBody m(n, 0);
        const size_t before = buffer_bytes();
        optional<async::task<expected<string, io::error>>> text_read;
        optional<async::task<expected<vector<byte>, io::error>>> bytes_read;
        if (as_text) {
            text_read = async::spawn(m.body->read_text());
        } else {
            bytes_read = async::spawn(m.body->read_everything());
        }
        std::this_thread::sleep_for(30ms);   // the read waiting for the body
        const size_t now_bytes = buffer_bytes();
        const size_t during = now_bytes > before ? now_bytes - before : 0;
        EXPECT_LT(during, size_t(256) << 10) << "a body declared and not sent took " << during << " managed bytes";
        for (size_t at = 0; at < n; at += 65536) {
            put(m.peer, bytes.substr(at, 65536));
        }
        if (as_text) {
            auto got = text_read->wait();
            ASSERT_TRUE(got);
            EXPECT_EQ(got->size(), n);
            EXPECT_TRUE(text(*got) == bytes);
        } else {
            auto got = bytes_read->wait();
            ASSERT_TRUE(got);
            ASSERT_EQ(got->size(), n);
            EXPECT_TRUE(std::string(reinterpret_cast<const char*>(got->data()), got->size()) == bytes);
        }
        EXPECT_TRUE(m.body->done());
        EXPECT_EQ(m.body->read_total(), n);
    }
}

// A length past the body's limit (a body_limit's, the server's): refused
// before a byte is read or anything made, 413 for the server
TEST(HttpLimits_Tests, ALengthPastTheLimitFailsBeforeARead) {
    for (bool as_text : {true, false}) {
        SCOPED_TRACE(as_text ? "read_text" : "read_everything");
        MemoryBody m(11, 10);
        bool failed = false;
        if (as_text) {
            auto t = async::spawn(m.body->read_text());
            ASSERT_TRUE(done_within(t, 30000ms));   // a net (RULES, tests under load), not a measure; before: it waited for the 11 bytes
            auto got = t.wait();
            ASSERT_FALSE(got);
            failed = got.error().code() == net::errc::body_too_large;
        } else {
            auto t = async::spawn(m.body->read_everything());
            ASSERT_TRUE(done_within(t, 30000ms));
            auto got = t.wait();
            ASSERT_FALSE(got);
            failed = got.error().code() == net::errc::body_too_large;
        }
        EXPECT_TRUE(failed);
        EXPECT_EQ(m.body->error_status(), 413);
        EXPECT_EQ(m.body->read_total(), 0u);
        EXPECT_TRUE(m.body->failed());
    }
    // a limit the length meets exactly reads it
    MemoryBody fits(10, 10);
    auto t = async::spawn(fits.body->read_text());
    put(fits.peer, "0123456789");
    auto got = t.wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(text(*got), "0123456789");
}

// The bounds of a declared length's room (IngressReserve): a body of up to
// 64 KB (IngressSlack) not yet come is read into its size made at once; a
// longer one into 64 KB first, grown as its bytes come (a megabyte declared
// and nothing sent costs no megabyte); a body that is in the buffer whole is
// taken without a read, whatever its size; the bytes the same every way
TEST(HttpLimits_Tests, TheBoundsOfTheExactPath) {
    // the room seen in the managed heap while the read waits for the body
    for (size_t n : {size_t(65536), size_t(65537), size_t(1) << 20}) {
        SCOPED_TRACE(n);
        MemoryBody m(n, 0);
        // the read's own room, not every buffer of the process: in a run of
        // the whole program another test's buffers freed meanwhile took
        // their bytes off a difference of the process's totals (55552 of 65536)
        const auto before = live_objects();
        auto t = async::spawn(m.body->read_text());
        const size_t room = std::min<size_t>(n, 65536);
        size_t during = 0;
        const auto limit = sgcl::clock::now() + 30s;   // a net for a read that never makes its room, not a measure
        while (during == 0 && sgcl::clock::now() < limit) {   // until the room is made (the read's first step)
            std::this_thread::sleep_for(10ms);
            during = room_made_since(before, room);
        }
        EXPECT_GE(during, room);
        // the room in whole pages of the heap (64 KB and its header take two) and 8 KB of the read's own
        EXPECT_LE(during, room + (size_t(72) << 10)) << during << " managed bytes made before the body came";
        const std::string bytes = pattern(n);
        put(m.peer, bytes);
        auto got = t.wait();
        ASSERT_TRUE(got);
        EXPECT_TRUE(text(*got) == bytes);
    }
    for (size_t n : {size_t(1), size_t(65535), size_t(65536), size_t(65537), size_t(300000)}) {
        SCOPED_TRACE(n);
        const std::string bytes = pattern(n);
        MemoryBody m(n, 0);
        auto t = async::spawn(m.body->read_text());
        for (size_t at = 0; at < n; at += 1000) {
            put(m.peer, bytes.substr(at, 1000));
        }
        auto got = t.wait();
        ASSERT_TRUE(got);
        EXPECT_TRUE(text(*got) == bytes);
        EXPECT_TRUE(m.body->done());
    }
    // in the buffer whole (come with its head): no read of the connection
    const std::string whole = pattern(200000);
    MemoryBody m(whole.size(), 0);
    m.wire->preload(whole);
    auto t = async::spawn(m.body->read_text());
    ASSERT_TRUE(done_within(t, 30000ms));
    auto got = t.wait();
    ASSERT_TRUE(got);
    EXPECT_TRUE(text(*got) == whole);
}

// Twenty connections each sending a head that declares a megabyte and no
// body, their handlers all reading: the managed heap holds far less than
// twenty megabytes (before: a string of 1 MB each)
TEST(HttpLimits_Tests, ConnectionsDeclaringAMegabyteHoldLittle) {
    http::server s;
    tracked_ptr reading = make_tracked<std::atomic<int>>(0);
    s.route("POST /up", [reading](http::request r, http::response_writer w) -> async::task<> {
        ++*reading;
        auto t = co_await r.async_text();
        w.write(t ? "read" : "not read");
    });
    Running run(s);
    const size_t before = buffer_bytes();
    sgcl::vector<net::connection> conns;
    for (int i : range(20)) {
        (void)i;
        conns.push_back(run.connect());
        put(conns.back(), "POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 1048576\r\n\r\n");
    }
    (void)test_wait::eventually([&] { return reading->load() >= 20; });   // 30 s a net, not a measure
    ASSERT_EQ(reading->load(), 20);
    std::this_thread::sleep_for(30ms);
    const size_t after = buffer_bytes();
    const size_t during = after > before ? after - before : 0;
    EXPECT_LT(during, size_t(4) << 20) << during << " managed bytes for 20 bodies declared and not sent";
    for (auto& c : conns) {
        (void)c.close();
    }
}

// --- chunked framing -------------------------------------------------------------------------

// Size lines of 4 KB of extensions around a byte each: refused within a few
// chunks (16 KB of framing past what the data forgives), not read to the
// end; one byte a chunk with no extension, and extensions beside data
// enough, read whole
TEST(HttpLimits_Tests, ChunkedFramingPastItsDataIsRefused) {
    auto run = [](const std::string& all, size_t& consumed) {
        hd::ChunkedDecoder d;
        consumed = 0;
        size_t data = 0;
        while (consumed < all.size()) {
            auto st = d.step(std::string_view(all).substr(consumed), size_t(-1));
            if (st.error) {
                return -1;
            }
            data += st.data_size;
            consumed += st.consumed;
            if (st.done) {
                break;
            }
            if (st.consumed == 0) {
                return -2;   // nothing taken: would loop
            }
        }
        return int(data);
    };
    const std::string padded = "1;" + std::string(3990, 'a') + "\r\nX\r\n";
    std::string flood;
    for (int i : range(10000)) {
        (void)i;
        flood += padded;
    }
    flood += "0\r\n\r\n";
    size_t consumed = 0;
    EXPECT_EQ(run(flood, consumed), -1);
    EXPECT_LT(consumed, 10 * padded.size()) << "refused only after " << consumed / padded.size() << " chunks";
    std::string bytewise;
    for (int i : range(10000)) {
        (void)i;
        bytewise += "1\r\nX\r\n";
    }
    bytewise += "0\r\n\r\n";
    EXPECT_EQ(run(bytewise, consumed), 10000);
    std::string beside;   // 4 KB of extension beside 4 KB of data: forgiven
    for (int i : range(100)) {
        (void)i;
        beside += "1000;" + std::string(4000, 'e') + "\r\n" + std::string(4096, 'd') + "\r\n";
    }
    beside += "0\r\n\r\n";
    EXPECT_EQ(run(beside, consumed), 409600);
    // the boundary: a single size line of the most a line holds is taken
    EXPECT_EQ(run("1;" + std::string(hd::ChunkedDecoder::MaxLine - 5, 'a') + "\r\nX\r\n0\r\n\r\n", consumed), 1);

    // over a server: a handler reading such a body gets the failure, the
    // server answers 400 (before: 200 and the 20 bytes)
    http::server s;
    s.route("POST /up", [](http::request r, http::response_writer w) -> async::task<> {
        auto t = co_await r.async_text();
        if (t) {
            w.write(sgcl::string("read " + std::to_string(t->size())));
        }
    });
    Running srv(s);
    auto c = srv.connect();
    std::string req = "POST /up HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n";
    for (int i : range(20)) {
        (void)i;
        req += padded;
    }
    req += "0\r\n\r\n";
    put(c, req);
    auto head = head_within(c, 30000ms);
    EXPECT_EQ(head.substr(0, 12), "HTTP/1.1 400") << head;
    (void)c.close();
}

// --- a body whose bytes stop coming -----------------------------------------------------------

namespace {
    // A handler reading its body a read at a time, the reads counted before
    // each (the test waits for a read to have begun, and so armed its
    // deadline, before it moves the manual clock: a read the reactor had not
    // yet delivered would arm it late); nothing written on a failure: the
    // server answers
    http::server body_reader(const tracked_ptr<std::atomic<int>>& reads) {
        http::server s;
        s.route("POST /up", [reads](http::request r, http::response_writer w) -> async::task<> {
            io::reader body = r.body();
            tracked_ptr<array<std::byte, 64>> buf = make_tracked<array<std::byte, 64>>();
            std::string got;
            for (;;) {
                ++*reads;
                auto n = co_await body.async_read(slice<byte>(buf, buf->data(), buf->size()));   // the array with its owner
                if (!n) {
                    co_return;
                }
                if (*n == 0) {
                    break;
                }
                got.append(reinterpret_cast<const char*>(buf->data()), *n);
            }
            w.write(sgcl::string("read " + got));
        });
        return s;
    }

    // Until the handler has begun its n-th read (real time, 30 s a net:
    // eventually.h), then the reactor settled
    bool reading(async::manual_clock& clock, const tracked_ptr<std::atomic<int>>& reads, int n) {
        (void)test_wait::eventually([&] { return reads->load() >= n; });
        settle(clock);
        return reads->load() >= n;
    }

    // Moves the manual clock on until the task is done (a lingering close
    // waits on that clock too), at most `steps` seconds of it; then waits in
    // real time for the task (30 s a net: eventually.h), the clock still: what
    // the server did by then reaches the test's side through the reactor, in
    // real time, which ten steps of 20 ms did not always give a loaded
    // machine (RULES, tests under load). A timeout due later than the
    // steps never fires, so the bound on the clock is the check it was
    template<class T>
    bool advance_until_done(async::manual_clock& clock, const async::task<T>& t, int steps) {
        for (int i = 0; i < steps && !t.done(); ++i) {
            clock.advance(1s);
            settle(clock);
        }
        return test_wait::eventually([&] { return t.done(); });
    }
}

// A head and one byte of ten, then nothing: the read ends after
// body_idle_timeout (60 s by default) and the server answers 408 (before:
// the connection and its handler held for ever)
TEST(HttpLimits_Tests, ABodyWhoseBytesStopEndsAfterBodyIdleTimeout) {
    async::manual_clock clock;
    clock.install();
    {
        tracked_ptr reads = make_tracked<std::atomic<int>>(0);
        http::server s = body_reader(reads);
        EXPECT_TRUE(s.body_idle_timeout == duration(60s));
        Running run(s);
        auto c = run.connect();
        put(c, "POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\n1");
        auto end = async::spawn(c.async_read_all_text());
        ASSERT_TRUE(reading(clock, reads, 2));   // the byte read, the next read waiting
        clock.advance(59s);
        settle(clock);
        EXPECT_FALSE(end.done());
        clock.advance(2s);
        settle(clock);
        // within 10 s more: 60 s told from 120 s (idle_timeout's). The read's
        // deadline was armed before the 59 s step: reading() settles the
        // clock, which waits until every task has reached its wait, the
        // handler's past its count and in its read
        ASSERT_TRUE(advance_until_done(clock, end, 10));
        auto got = end.wait();
        ASSERT_TRUE(got);
        EXPECT_EQ(text(*got).substr(0, 12), "HTTP/1.1 408") << text(*got);
        EXPECT_NE(text(*got).find("Connection: close"), std::string::npos);
    }
    clock.uninstall();
}

// The idle time is per read: a byte every 40 s keeps the body going past
// 60 s in all; read_timeout's deadline comes first when it is earlier; zero
// is none
TEST(HttpLimits_Tests, BodyIdleTimeoutIsPerRead) {
    async::manual_clock clock;
    clock.install();
    {
        tracked_ptr reads = make_tracked<std::atomic<int>>(0);
        Running run(body_reader(reads));
        auto c = run.connect();
        put(c, "POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\nConnection: close\r\n\r\n");
        auto end = async::spawn(c.async_read_all_text());
        int n = 1;
        for (char ch : std::string("abcde")) {
            ASSERT_TRUE(reading(clock, reads, n));   // the read waiting, its deadline armed now
            clock.advance(40s);
            settle(clock);
            EXPECT_FALSE(end.done());
            put(c, std::string(1, ch));
            ++n;
        }
        ASSERT_TRUE(advance_until_done(clock, end, 10));
        auto got = end.wait();
        ASSERT_TRUE(got);
        EXPECT_NE(text(*got).find("\r\n\r\nread abcde"), std::string::npos) << text(*got);
    }
    {
        tracked_ptr reads = make_tracked<std::atomic<int>>(0);
        http::server s = body_reader(reads);
        s.read_timeout = 30s;   // the head and the body: earlier than the idle time
        Running run(s);
        auto c = run.connect();
        put(c, "POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\n1");
        auto end = async::spawn(c.async_read_all_text());
        ASSERT_TRUE(reading(clock, reads, 2));
        clock.advance(29s);
        settle(clock);
        EXPECT_FALSE(end.done());
        clock.advance(2s);
        settle(clock);
        ASSERT_TRUE(advance_until_done(clock, end, 10));
        auto got = end.wait();
        ASSERT_TRUE(got);
        EXPECT_EQ(text(*got).substr(0, 12), "HTTP/1.1 408") << text(*got);
    }
    {
        tracked_ptr reads = make_tracked<std::atomic<int>>(0);
        http::server s = body_reader(reads);
        s.body_idle_timeout = duration::zero();   // none
        Running run(s);
        auto c = run.connect();
        put(c, "POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\nConnection: close\r\n\r\n1");
        auto end = async::spawn(c.async_read_all_text());
        ASSERT_TRUE(reading(clock, reads, 2));
        clock.advance(600s);
        settle(clock);
        EXPECT_FALSE(end.done());
        put(c, "2");
        ASSERT_TRUE(advance_until_done(clock, end, 10));
        auto got = end.wait();
        ASSERT_TRUE(got);
        EXPECT_NE(text(*got).find("\r\n\r\nread 12"), std::string::npos) << text(*got);
    }
    clock.uninstall();
}

// h2c: a preface cut short is waited for read_header_timeout (10 s), as a
// head, not idle_timeout (120 s)
TEST(HttpLimits_Tests, AnH2cPrefaceCutShortIsWaitedForAsAHead) {
    async::manual_clock clock;
    clock.install();
    {
        http::server s;
        s.h2c = true;
        s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
        Running run(s);
        auto c = run.connect();
        put(c, "PRI * HTTP/2.0\r\n");
        auto end = async::spawn(c.async_read_all_text());
        std::this_thread::sleep_for(50ms);   // the bytes read by the server (its deadline from then)
        settle(clock);
        clock.advance(9s);
        settle(clock);
        EXPECT_FALSE(end.done());
        // closed within read_header_timeout and a little (a deadline armed a
        // moment late), far under idle_timeout's 120 s (before)
        ASSERT_TRUE(advance_until_done(clock, end, 20));
        auto got = end.wait();
        EXPECT_TRUE(!got || got->empty());
    }
    clock.uninstall();
}

// --- forms -----------------------------------------------------------------------------------

// A urlencoded form is read no further than its 10 MB: a length past them is
// 413 at once (before: the server's 32 MB read first, then refused); a form
// of exactly 10 MB is read
TEST(HttpLimits_Tests, AFormReadsNoFurtherThanItsLimit) {
    http::server s;
    s.route("POST /form", [](http::request r, http::response_writer w) -> async::task<> {
        auto f = co_await r.async_form();
        if (f) {
            w.write(sgcl::string("form " + std::to_string(f->get("a").size())));
        }
    });
    Running run(s);
    auto c = run.connect();
    put(c, "POST /form HTTP/1.1\r\nHost: x\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 12000000\r\n\r\n");
    auto head = head_within(c, 30000ms);
    EXPECT_EQ(head.substr(0, 12), "HTTP/1.1 413") << head;
    (void)c.close();

    const size_t most = size_t(10) << 20;
    auto ok = run.connect();
    put(ok, "POST /form HTTP/1.1\r\nHost: x\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " + std::to_string(most) +
                "\r\nConnection: close\r\n\r\na=" + std::string(most - 2, 'b'));
    auto all = ok.read_all_text();
    ASSERT_TRUE(all);
    EXPECT_NE(text(*all).find("\r\n\r\nform " + std::to_string(most - 2)), std::string::npos) << text(*all).substr(0, 200);
}

// --- the client's interim responses ----------------------------------------------------------

namespace {
    // A server of one exchange: the request read, `interim` 100 Continue,
    // then 200 "done"
    std::string interim_exchange(int interim, bool& ok, error_code& code) {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l);
        auto accepting = async::spawn(l->async_accept());
        http::client web;
        auto asking = async::spawn(web.async_get(sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/")));
        // the accept waited for at most a minute: a client that never
        // connected (a refused connect) ends the exchange with a failure
        // instead of a wait that never ends (fix-load-net)
        auto accepted = async::with_timeout(std::move(accepting), 60s).wait();
        if (!accepted || !*accepted) {
            (void)l->close();
            auto r = asking.wait();
            ADD_FAILURE() << "no connection accepted: " << (r ? std::string("the client got an answer") : text(r.error().message()));
            ok = (bool)r;
            code = r ? error_code() : r.error().code();
            return std::string();
        }
        auto server = std::move(*accepted);
        std::string got = head_within(*server, 30000ms);
        std::string answer;
        for (int i : range(interim)) {
            (void)i;
            answer += "HTTP/1.1 100 Continue\r\n\r\n";
        }
        answer += "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\ndone";
        (void)server->write(sgcl::string(std::string_view(answer)));
        auto r = asking.wait();
        ok = (bool)r;
        code = r ? error_code() : r.error().code();
        std::string body = r ? text(*r->text()) : std::string();
        (void)server->close();
        (void)l->close();
        return body;
    }
}

TEST(HttpLimits_Tests, TheClientTakesAtMostFiveInterimResponses) {
    bool ok = false;
    error_code code;
    ASSERT_EQ(interim_exchange(5, ok, code), "done");   // ASSERT: a server not reached ends the test at the first exchange
    EXPECT_TRUE(ok);
    EXPECT_EQ(interim_exchange(0, ok, code), "done");
    EXPECT_TRUE(ok);
    interim_exchange(6, ok, code);
    EXPECT_FALSE(ok);
    EXPECT_EQ(code, net::errc::malformed_response);
    interim_exchange(50, ok, code);   // before: all fifty taken
    EXPECT_FALSE(ok);
    EXPECT_EQ(code, net::errc::malformed_response);
}

// --- WebSocket -------------------------------------------------------------------------------

// Ten connections whose frame headers declare 8 MB each and send nothing
// after: the messages hold what came (64 KB each at most), not 80 MB; a
// message of 300 KB sent in pieces still arrives whole
TEST(HttpLimits_Tests, AWebSocketFrameGrowsByWhatCame) {
    http::server s;
    tracked_ptr receiving = make_tracked<std::atomic<int>>(0);
    s.route("/ws", [receiving](http::request r, http::response_writer w) -> async::task<> {
        auto ws = co_await http::websocket::async_accept(r, w, {.max_message_bytes = size_t(16) << 20});
        if (!ws) {
            co_return;
        }
        ++*receiving;
        auto m = co_await ws->async_receive();
        if (m) {
            (void)co_await ws->async_send(sgcl::string("got " + std::to_string(m->data.size())));
        }
    });
    Running run(s);
    const size_t before = buffer_bytes();
    sgcl::vector<net::connection> conns;
    for (int i : range(10)) {
        (void)i;
        auto c = run.connect();
        put(c, "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
        auto head = head_within(c, 30000ms);
        ASSERT_EQ(head.substr(0, 12), "HTTP/1.1 101") << head;
        uint8_t h[14];
        size_t k = hd::write_ws_header(h, true, false, hd::WsOpcode::binary, uint64_t(8) << 20, true, 0x11223344u);
        put(c, std::string(reinterpret_cast<const char*>(h), k));
        conns.push_back(c);
    }
    (void)test_wait::eventually([&] { return receiving->load() >= 10; });   // 30 s a net, not a measure
    ASSERT_EQ(receiving->load(), 10);
    std::this_thread::sleep_for(50ms);   // each receive at its frame's payload
    const size_t after = buffer_bytes();
    const size_t during = after > before ? after - before : 0;
    EXPECT_LT(during, size_t(4) << 20) << during << " managed bytes for 10 frames of 8 MB declared";
    for (auto& c : conns) {
        (void)c.close();
    }
    // a message of 300 KB, the client's frame sent in pieces: whole
    auto ws = http::websocket::connect(sgcl::string("ws://127.0.0.1:" + std::to_string(run.port()) + "/ws"));
    ASSERT_TRUE(ws) << text(ws.error().message());
    const std::string big = pattern(300 * 1024);
    ASSERT_TRUE(ws->send(span<const byte>(reinterpret_cast<const byte*>(big.data()), big.size())));
    auto m = ws->receive();
    ASSERT_TRUE(m);
    EXPECT_EQ(text(m->text()), "got " + std::to_string(big.size()));
    (void)ws->close();
}

// --- rate_limit ------------------------------------------------------------------------------

namespace {
    struct RateKeys {
        tracked_ptr<hd::RateLimitState> st;
        sgcl::vector<sgcl::string> keys;
    };

    RateKeys rate_keys(size_t n) {
        RateKeys k;
        k.st = make_tracked<hd::RateLimitState>();
        k.st->per_second = 1;
        k.st->burst = 1;
        k.st->idle_ns = int64_t(1) << 60;   // never idle
        k.st->max_keys = n;
        for (size_t i = 0; i < 2 * n; ++i) {
            k.keys.push_back(sgcl::string("key-" + std::to_string(i)));
        }
        return k;
    }

    bool has_key(const hd::RateLimitState& st, const char* k) {
        return st.buckets.find(sgcl::string(k)) != st.buckets.end();
    }
}

// The table full of keys that are not idle, each new key: the least recently
// used dropped in a step of its own. n new keys over a table of n cost
// linearly in n (before: a scan of the table per key, n²)
TEST(HttpLimits_Tests, RateLimitCostsTheSameWithItsTableFull) {
    EXPECT_LINEAR([](size_t n) { return rate_keys(n); },
                  [](RateKeys& k) {
                      int64_t now = 1;
                      for (auto& key : k.keys) {
                          (void)k.st->bucket(key, now++);
                      }
                      return k.st->buckets.size();
                  },
                  linearity::Options{.n = 1000, .max_n = size_t(1) << 18});
}

TEST(HttpLimits_Tests, RateLimitDropsTheLeastRecentlyUsed) {
    auto k = rate_keys(2);
    auto& st = *k.st;
    (void)st.bucket(sgcl::string("a"), 1);
    (void)st.bucket(sgcl::string("b"), 2);
    (void)st.bucket(sgcl::string("a"), 3);   // a used again: b is the oldest
    (void)st.bucket(sgcl::string("c"), 4);
    EXPECT_TRUE(has_key(st, "a"));
    EXPECT_FALSE(has_key(st, "b"));
    EXPECT_TRUE(has_key(st, "c"));
    EXPECT_EQ(st.buckets.size(), 2u);
    // the same bucket for a key while it lives
    auto a1 = st.bucket(sgcl::string("a"), 5);
    auto a2 = st.bucket(sgcl::string("a"), 6);
    EXPECT_TRUE(a1 == a2);
    // idle ones dropped from the old end when a key is made, however many
    st.idle_ns = 10;
    st.max_keys = 100;
    (void)st.bucket(sgcl::string("d"), 100);
    EXPECT_FALSE(has_key(st, "a"));
    EXPECT_FALSE(has_key(st, "c"));
    EXPECT_TRUE(has_key(st, "d"));
    EXPECT_EQ(st.buckets.size(), 1u);
    // max_keys of one: each new key takes the one place
    st.max_keys = 1;
    (void)st.bucket(sgcl::string("e"), 101);
    EXPECT_TRUE(has_key(st, "e"));
    EXPECT_EQ(st.buckets.size(), 1u);
}

// --- max_connections --------------------------------------------------------------------------

// At most max_connections of a serve() at once: one past them is closed at
// once, nothing read; a place given back by a connection's end is taken by
// the next. 10 000 by default
TEST(HttpLimits_Tests, MaxConnections) {
    EXPECT_EQ(http::server().max_connections, 10000u);
    http::server s;
    s.max_connections = 2;
    s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
    Running run(s);
    auto a = run.connect();
    auto b = run.connect();
    put(a, "GET / HTTP/1.1\r\nHost: x\r\n\r\n");   // both served: the places taken
    put(b, "GET / HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_EQ(head_within(a, 30000ms).substr(0, 12), "HTTP/1.1 200");
    EXPECT_EQ(head_within(b, 30000ms).substr(0, 12), "HTTP/1.1 200");
    auto c = run.connect();
    (void)c.write(sgcl::string("GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net for a close that never comes (RULES, tests under load), not a measure
    auto refused = c.read_all_text();
    // closed with nothing sent (before: served, "HTTP/1.1 200 ...", then closed)
    EXPECT_TRUE(refused ? refused->empty() : refused.error().code() != std::errc::timed_out)
        << (refused ? text(*refused) : text(refused.error().message()));
    (void)c.close();
    (void)a.close();
    // a's end seen by the server, its place free: a new connection served
    // (tried again for a while: the server sees the end in its own time;
    // 30 s a net, RULES, tests under load, not a measure)
    std::string answer;
    for (const auto until = std::chrono::steady_clock::now() + 30s;
         answer.find("\r\n\r\nok") == std::string::npos && std::chrono::steady_clock::now() < until;) {
        std::this_thread::sleep_for(50ms);
        auto d = run.connect();
        put(d, "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        d.set_read_deadline(sgcl::clock::now() + 3000ms);
        auto served = d.read_all_text();
        answer = served ? text(*served) : std::string();
        (void)d.close();
    }
    EXPECT_NE(answer.find("\r\n\r\nok"), std::string::npos) << answer;
    (void)b.close();
}

namespace {
    // A WebSocket served by a task of its own after its handler returned
    // (the connection hijacked, the handler gone): until the peer's close
    async::task<> echo_until_closed(http::websocket ws) {
        for (;;) {
            auto m = co_await ws.async_receive();
            if (!m) {
                break;
            }
        }
        (void)co_await ws.async_close();
    }
}

// A hijacked connection keeps its place in max_connections until it is
// closed: with two places and two WebSockets open (their handlers returned,
// tasks of their own serving them), a third connection is closed at once;
// once a WebSocket closes, its place goes to the next (before: a hijacked
// connection gave its place back at its handler's return, so the long-lived
// connections were not counted)
TEST(HttpLimits_Tests, AHijackedConnectionKeepsItsPlaceUntilItCloses) {
    http::server s;
    s.max_connections = 2;
    s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
    s.route("/ws", [](http::request r, http::response_writer w) -> async::task<> {
        auto ws = co_await http::websocket::async_accept(r, w);
        if (ws) {
            async::go(echo_until_closed(*ws));
        }
    });
    Running run(s);
    const sgcl::string url("ws://127.0.0.1:" + std::to_string(run.port()) + "/ws");
    auto first = http::websocket::connect(url);
    ASSERT_TRUE(first) << text(first.error().message());
    auto second = http::websocket::connect(url);
    ASSERT_TRUE(second) << text(second.error().message());
    std::this_thread::sleep_for(200ms);   // both handlers returned (before: both places given back then)
    auto c = run.connect();
    (void)c.write(sgcl::string("GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net for a close that never comes (RULES, tests under load), not a measure
    auto refused = c.read_all_text();
    EXPECT_TRUE(refused ? refused->empty() : refused.error().code() != std::errc::timed_out)
        << (refused ? text(*refused) : text(refused.error().message()));
    (void)c.close();
    // the first WebSocket closed: its place free in the server's own time
    // (30 s a net, RULES, tests under load, not a measure)
    (void)first->close();
    std::string answer;
    for (const auto until = std::chrono::steady_clock::now() + 30s;
         answer.find("\r\n\r\nok") == std::string::npos && std::chrono::steady_clock::now() < until;) {
        std::this_thread::sleep_for(50ms);
        auto d = run.connect();
        put(d, "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        d.set_read_deadline(sgcl::clock::now() + 3000ms);
        auto served = d.read_all_text();
        answer = served ? text(*served) : std::string();
        (void)d.close();
    }
    EXPECT_NE(answer.find("\r\n\r\nok"), std::string::npos) << answer;
    (void)second->close();
}

// --- Digest auth-int ---------------------------------------------------------------------------

namespace {
    optional<crypto::secret_text> ann(const sgcl::string& user) {
        if (user == "ann") {
            return crypto::secret_text("secret");
        }
        return nullopt;
    }
}

// auth-int with a nonce that is not the server's (or a user not known):
// 401 before a byte of the body is read (before: the whole body read, up to
// max_body_bytes, by a client with no credentials)
TEST(HttpLimits_Tests, AuthIntWithAForgedNonceReadsNoBody) {
    http::server s;
    s.use(http::digest_auth("r", ann, {.algorithms = {http::digest_auth::algorithm::sha256}, .auth_int = true}));
    s.route("/me", [](http::request r, http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();
        w.write(r.authenticated_user() + ":" + (body ? *body : sgcl::string("?")));
    });
    Running run(s);
    for (const char* who : {"ann", "nobody"}) {
        SCOPED_TRACE(who);
        auto c = run.connect();
        put(c, std::string("POST /me HTTP/1.1\r\nHost: x\r\nAuthorization: Digest username=\"") + who +
                   "\", realm=\"r\", nonce=\"forged\", uri=\"/me\", algorithm=SHA-256, qop=auth-int, nc=00000001, cnonce=\"c\", "
                   "response=\"00\"\r\nContent-Length: 10485760\r\n\r\n");
        auto head = head_within(c, 30000ms);
        EXPECT_EQ(head.substr(0, 12), "HTTP/1.1 401") << head;
        EXPECT_NE(head.find("WWW-Authenticate: Digest"), std::string::npos) << head;
        (void)c.close();
    }
    // a nonce of the server's: the body is read before the answer, for a
    // name known and one not alike (an answer at once for an unknown name
    // would tell which names exist)
    auto first = run.connect();
    put(first, "GET /me HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    auto challenge = first.read_all_text();
    ASSERT_TRUE(challenge);
    const std::string ch = text(*challenge);
    const size_t at = ch.find("nonce=\"");
    ASSERT_NE(at, std::string::npos) << ch;
    const std::string nonce = ch.substr(at + 7, ch.find('"', at + 7) - at - 7);
    for (const char* who : {"ann", "nobody"}) {
        SCOPED_TRACE(who);
        auto c = run.connect();
        put(c, std::string("POST /me HTTP/1.1\r\nHost: x\r\nAuthorization: Digest username=\"") + who + "\", realm=\"r\", nonce=\"" +
                   nonce + "\", uri=\"/me\", algorithm=SHA-256, qop=auth-int, nc=00000001, cnonce=\"c\", response=\"00\"\r\n"
                   "Content-Length: 4\r\n\r\n");
        EXPECT_EQ(head_within(c, 300ms), "");   // waiting for the body, whoever the user
        put(c, "body");
        auto head = head_within(c, 30000ms);
        EXPECT_EQ(head.substr(0, 12), "HTTP/1.1 401") << head;   // the response hash is wrong
        (void)c.close();
    }
}
