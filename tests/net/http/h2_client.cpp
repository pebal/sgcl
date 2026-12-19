//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http/2: the module's client over HTTP/2 (detail/h2/transport.h) against
// Go's net/http server (tools/h2_oracle.go, built with go; skipped without
// it): h2 chosen by ALPN over TLS, h2c by prior knowledge, HTTP/1.1 when
// the server or the client leaves h2 out; bodies both ways within the
// windows (in memory and a stream), a hundred requests at once on one
// connection, a second connection only past the server's
// MAX_CONCURRENT_STREAMS, GOAWAY, a stream reset by the server, a
// request's deadline that resets its stream and leaves the connection, a
// body nobody reads beside one that flows. Every request has a timeout:
// nothing here waits unbounded.
#include <tests/types.h>
#include <tests/net/loopback_target.h>
#include <tests/common/temp_dir.h>
#include <tests/common/eventually.h>
#include <src/net/http/detail/h2/transport.h>
#include <src/net/http/detail/h2/serve.h>
#include <src/net/http/detail/h2/client_connection.h>
#include <tests/net/helper_process.h>
#include <tests/source_root.h>
#include <sgcl/net/http/http.h>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    const std::string& oracle() {
        static std::string path = [] {
            if (!test_helpers::have_tool("go")) {
                return std::string();
            }
            return test_helpers::go_helper("tools/h2_oracle.go", "sgcl_h2_oracle_client_tests");
        }();
        return path;
    }

    // The oracle's server under the cap of a program that serves
    // (tests/net/capped_starts.h), stopped when the test ends: SIGTERM to the
    // cap's wrapper, which kills its group
    struct Server {
        test_helpers::helper_process p;
        int port = 0;

        explicit Server(const std::string& args)
        : p("'" + oracle() + "' " + args + " 2>/dev/null", test_helpers::ServeCap) {
            std::string line;
            if (p && p.read_line(line) && line.rfind("LISTEN ", 0) == 0) {
                port = std::atoi(line.c_str() + 7);
            }
        }

        sgcl::string url(bool tls, const std::string& path) const {
            return sgcl_test::loopback_url(tls ? "https" : "http", port, path);
        }
    };

    std::string tls_args(const std::string& more = "") {
        return "-cert '" + testdata("ecdsa.pem") + "' -key '" + testdata("ecdsa.key") + "' " + more;
    }

    net::http::client tls_client() {
        net::http::client c;
        c.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        c.timeout = 30s;   // a net (RULES, tests under load), not a measure
        return c;
    }

    // The server's counters, from /stats
    long stat(net::http::client& c, const Server& s, bool tls, const std::string& name) {
        auto r = c.get(s.url(tls, "/stats"));
        if (!r) {
            return -1;
        }
        auto t = r->text();
        if (!t) {
            return -1;
        }
        std::string body = text(*t);
        auto at = body.find(name + "=");
        return at == std::string::npos ? -1 : std::atol(body.c_str() + at + name.size() + 1);
    }

    uint32_t crc32(const std::string& s) {
        uint32_t c = 0xFFFFFFFFu;
        for (unsigned char b : s) {
            c ^= b;
            for (int k = 0; k < 8; ++k) {
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
            }
        }
        return ~c;
    }

    std::string pattern(size_t n, size_t at = 0) {
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = char((at + i) % 251);
        }
        return s;
    }

    std::string size_answer(const std::string& body) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "bytes=%zu crc32=%08x\n", body.size(), crc32(body));
        return buf;
    }
}

TEST(H2Client_Tests, OverTlsByAlpn) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args());
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    auto r = c.get(s.url(true, "/echo"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 200);
    EXPECT_EQ(r->proto(), "HTTP/2.0");
    EXPECT_EQ(r->header("x-alpn"), "h2");
    EXPECT_EQ(r->header("x-proto"), "HTTP/2.0");
    EXPECT_EQ(r->header("x-req-user-agent"), "");   // nothing the client did not set
    EXPECT_EQ(*r->text(), "");
    // a body of 1 MB each way, past every window
    const std::string big = pattern(1 << 20);
    auto echo = c.post(s.url(true, "/echo"), "application/octet-stream", sgcl::string(big));
    ASSERT_TRUE(echo) << text(echo.error().message());
    EXPECT_EQ(echo->header("x-body-bytes"), "1048576");
    EXPECT_EQ(echo->header("x-req-content-type"), "application/octet-stream");
    EXPECT_EQ(text(*echo->text()), big);
    // 10 MB up, read whole by the server
    const std::string huge = pattern(10 << 20);
    auto size = c.post(s.url(true, "/size"), "application/octet-stream", sgcl::string(huge));
    ASSERT_TRUE(size) << text(size.error().message());
    EXPECT_EQ(text(*size->text()), size_answer(huge));
    // a stream without a length
    net::http::request streamed("PUT", s.url(true, "/size"));
    const std::string two = pattern(2 << 20);
    streamed.set_body(io::reader(make_tracked<io::buffer>(sgcl::string(two))));
    auto put = c.send(streamed);
    ASSERT_TRUE(put) << text(put.error().message());
    EXPECT_EQ(text(*put->text()), size_answer(two));
    // a response flushed in pieces
    auto pieces = c.get(s.url(true, "/stream?n=50&size=16384"));
    ASSERT_TRUE(pieces);
    EXPECT_EQ(text(*pieces->text()), pattern(50 * 16384));
    // HEAD: no body
    auto head = c.head(s.url(true, "/echo"));
    ASSERT_TRUE(head);
    EXPECT_EQ(*head->text(), "");
    // a status of the server's choosing, fields both ways
    net::http::request teapot("GET", s.url(true, "/echo?status=418"));
    teapot.set_header("X-Mixed-Case", "Value");
    auto t = c.send(teapot);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->status(), 418);
    EXPECT_EQ(t->header("x-req-x-mixed-case"), "Value");
    // one connection for all of it
    EXPECT_EQ(stat(c, s, true, "conns"), 1);
}

TEST(H2Client_Tests, HundredAtOnceOnOneConnection) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args());
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    // each held by the server until fifty are in at once (the oracle's
    // ?hold, a condition and not a time: a delay of 200 ms before, which a
    // loaded machine could spend sending them one by one); one at a time,
    // the defect, never gets there, and the oracle lets them go after 30 s
    // with inflight_max short
    std::vector<async::task<expected<net::http::response, io::error>>> tasks;
    for (int i = 0; i < 100; ++i) {
        tasks.push_back(async::spawn(c.async_get(s.url(true, "/echo?hold=50"))));
    }
    int ok = 0;
    for (auto& t : tasks) {
        auto r = t.wait();
        if (r && r->status() == 200 && r->proto() == "HTTP/2.0") {
            ++ok;
        }
    }
    EXPECT_EQ(ok, 100);
    EXPECT_EQ(stat(c, s, true, "conns"), 1);
    EXPECT_GE(stat(c, s, true, "inflight_max"), 50);
}

TEST(H2Client_Tests, H2cByPriorKnowledge) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s("");   // HTTP/1.1 and h2c on one port
    ASSERT_GT(s.port, 0);
    net::http::client c;
    c.timeout = 30s;   // a net (RULES, tests under load), not a measure
    c.h2c = true;
    auto r = c.post(s.url(false, "/echo"), "text/plain", "over h2c");
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->proto(), "HTTP/2.0");
    EXPECT_EQ(r->header("x-alpn"), "-");
    EXPECT_EQ(*r->text(), "over h2c");
    net::http::client plain;
    plain.timeout = 30s;
    auto h1 = plain.get(s.url(false, "/echo"));
    ASSERT_TRUE(h1);
    EXPECT_EQ(h1->proto(), "HTTP/1.1");
}

TEST(H2Client_Tests, Http11WhenH2IsLeftOut) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    // the server without h2
    Server h1(tls_args("-protocols h1"));
    ASSERT_GT(h1.port, 0);
    auto c = tls_client();
    auto r = c.get(h1.url(true, "/echo"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->proto(), "HTTP/1.1");
    EXPECT_EQ(r->header("x-alpn"), "http/1.1");
    auto again = c.get(h1.url(true, "/echo"));   // from the pool of HTTP/1.1 connections
    ASSERT_TRUE(again);
    EXPECT_EQ(stat(c, h1, true, "conns"), 1);
    // the client without it
    Server both(tls_args());
    ASSERT_GT(both.port, 0);
    auto off = tls_client();
    off.http2 = false;
    auto o = off.get(both.url(true, "/echo"));
    ASSERT_TRUE(o) << text(o.error().message());
    EXPECT_EQ(o->proto(), "HTTP/1.1");
    EXPECT_EQ(o->header("x-alpn"), "http/1.1");
}

TEST(H2Client_Tests, SecondConnectionPastMaxStreams) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args("-max-streams 5"));
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    ASSERT_TRUE(c.get(s.url(true, "/echo")));   // the server's SETTINGS known
    // each held by the server until all twenty are in at once (the
    // oracle's ?hold: a delay of 300 ms before), so none ends to give its
    // place to a later one: twenty streams side by side need four
    // connections of five; a client that waits for a free stream instead
    // never gets twenty in, and the oracle lets them go after 30 s
    std::vector<async::task<expected<net::http::response, io::error>>> tasks;
    for (int i = 0; i < 20; ++i) {
        tasks.push_back(async::spawn(c.async_get(s.url(true, "/echo?hold=20"))));
    }
    int ok = 0;
    for (auto& t : tasks) {
        auto r = t.wait();
        ok += r && r->status() == 200;
    }
    EXPECT_EQ(ok, 20);
    EXPECT_EQ(stat(c, s, true, "conns"), 4);   // 20 streams, 5 a connection
}

TEST(H2Client_Tests, Goaway) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args("-goaway-after 2"));
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    for (int i = 0; i < 5; ++i) {
        auto r = c.get(s.url(true, "/echo"));
        ASSERT_TRUE(r) << i << ": " << text(r.error().message());
        EXPECT_EQ(r->status(), 200);
        EXPECT_EQ(*r->text(), "");
    }
    EXPECT_EQ(stat(c, s, true, "conns"), 3);   // requests 1-2, 3-4, 5 and this one
}

TEST(H2Client_Tests, StreamResetByTheServer) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args());
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    auto r = c.get(s.url(true, "/abort?after=1000"));
    ASSERT_TRUE(r) << text(r.error().message());   // the head came
    auto body = r->text();
    EXPECT_FALSE(body);
    // the connection lives
    auto next = c.get(s.url(true, "/echo"));
    ASSERT_TRUE(next);
    EXPECT_EQ(next->status(), 200);
    EXPECT_EQ(stat(c, s, true, "conns"), 1);
}

TEST(H2Client_Tests, DeadlineResetsTheStreamNotTheConnection) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args());
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    ASSERT_TRUE(c.get(s.url(true, "/echo")));
    // the answers the deadlines must win against come a minute late (they
    // came after 2 s against 300 ms: a loaded machine could run the
    // deadline late); timed_out tells the deadline's end from the answer
    // (RULES, tests under load)
    c.timeout = 300ms;
    auto slow = c.get(s.url(true, "/echo?delay=60000"));
    ASSERT_FALSE(slow);
    EXPECT_EQ(slow.error().code(), std::errc::timed_out);
    // the head's deadline alone
    c.timeout = 30s;
    c.response_header_timeout = 300ms;
    auto slow_head = c.get(s.url(true, "/echo?delay=60000"));
    ASSERT_FALSE(slow_head);
    EXPECT_EQ(slow_head.error().code(), std::errc::timed_out);
    c.response_header_timeout = duration::zero();
    // a body read past the deadline: the deadline on the module's clock, a
    // manual one, so that the head comes with no time passed however slow
    // the machine, and the clock moved past the deadline ends the body (a
    // minute long); 500 ms of real time against the head before
    {
        async::manual_clock clock;
        clock.install();
        c.timeout = 500ms;
        auto trickle = c.get(s.url(true, "/stream?n=600&size=100&pause=100"));
        ASSERT_TRUE(trickle) << text(trickle.error().message());
        clock.advance(1s);
        auto rest = trickle->text();
        ASSERT_FALSE(rest);
        EXPECT_EQ(rest.error().code(), std::errc::timed_out);
        clock.uninstall();
    }
    c.timeout = 30s;
    auto next = c.get(s.url(true, "/echo"));
    ASSERT_TRUE(next);
    EXPECT_EQ(stat(c, s, true, "conns"), 1);
}

TEST(H2Client_Tests, UnreadBodyBesideOneThatFlows) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build the oracle with";
    }
    Server s(tls_args());
    ASSERT_GT(s.port, 0);
    auto c = tls_client();
    // 4 MB nobody reads for now: its stream stops at its window (1 MB)
    auto unread = c.get(s.url(true, "/stream?n=256&size=16384"));
    ASSERT_TRUE(unread);
    // the connection's window (16 MB) lets another flow
    auto flows = c.get(s.url(true, "/stream?n=512&size=16384"));
    ASSERT_TRUE(flows);
    EXPECT_EQ(text(*flows->text()), pattern(512 * 16384));
    // the first read at last, whole
    EXPECT_EQ(text(*unread->text()), pattern(256 * 16384));
    EXPECT_EQ(stat(c, s, true, "conns"), 1);
}

// --- a scripted server: the cases Go's server cannot be made to show ----------

namespace {
    namespace h2 = net::http::detail::h2;

    // A server of HTTP/2 by prior knowledge on the loopback, written here
    // with the frames and HPACK of the module and plain sockets: what it
    // does to the first request of its first connection is the case's;
    // every other request is answered 200 "ok" (reset_after_end: every
    // request is the case's). Every wait has a timeout. The client's
    // WINDOW_UPDATEs on stream 0 after its first are summed
    struct Scripted {
        enum class Case {
            refused, goaway, cut,
            reset_after_end,      // 1 MB with END_STREAM, then RST_STREAM NO_ERROR (an upload cut short)
            head_data,            // 600 KB of DATA to a HEAD
            length_short,         // content-length 3, "hello"
            length_long,          // content-length 10, "hello" and END_STREAM
            length_end_headers,   // content-length 5 on HEADERS that end the stream
            bad_field,            // a field value with CR LF
            bad_informational,    // a 103 whose field value holds CR LF, then the 200
            five_informational,   // five 103s, then the 200
            many_informational,   // fifty 103s, then the 200
            bad_trailers,         // trailers whose field value holds CR LF
            malformed_then_reset, // content-length 63 frames + 4, the 63 frames, then 5 bytes and RST_STREAM CANCEL in one write
            bodiless_length,      // 304 with content-length 5, the stream ended on its HEADERS
        };

        Case what;
        int listener = -1;
        int port = 0;
        std::atomic<int> conns = 0;
        std::atomic<bool> stop = false;
        std::atomic<uint64_t> window_given = 0;   // the WINDOW_UPDATEs on stream 0 after the first, summed
        std::atomic<int> window_updates = 0;      // ...and their count
        std::thread thread;

        explicit Scripted(Case c)
        : what(c) {
            listener = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ::bind(listener, reinterpret_cast<sockaddr*>(&a), sizeof(a));
            socklen_t n = sizeof(a);
            ::getsockname(listener, reinterpret_cast<sockaddr*>(&a), &n);
            port = ntohs(a.sin_port);
            ::listen(listener, 8);
            thread = std::thread([this] { run(); });
        }

        ~Scripted() {
            stop = true;
            thread.join();
            ::close(listener);
        }

        sgcl::string url() const {
            return sgcl::string("http://127.0.0.1:" + std::to_string(port) + "/x");
        }

        static void send_all(int fd, const std::string& s) {
            size_t at = 0;
            while (at < s.size()) {
                auto k = ::send(fd, s.data() + at, s.size() - at, 0);
                if (k <= 0) {
                    return;
                }
                at += size_t(k);
            }
        }

        void run() {
            while (!stop) {
                pollfd p{listener, POLLIN, 0};
                if (::poll(&p, 1, 50) <= 0) {
                    continue;
                }
                int fd = ::accept(listener, nullptr, nullptr);
                if (fd < 0) {
                    continue;
                }
                const int on = 1;
                ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));   // a client gone: an error, not a signal
                serve(fd, conns++);
                ::close(fd);
            }
        }

        void answer(int fd, h2::Encoder& enc, uint32_t id) {
            std::string out, block;
            enc.begin_block(block);
            enc.encode(block, ":status", "200");
            h2::FrameWriter w(out);
            w.headers(id, reinterpret_cast<const uint8_t*>(block.data()), block.size(), false, true);
            w.data(id, reinterpret_cast<const uint8_t*>("ok"), 2, true);
            send_all(fd, out);
        }

        // A response of the fields given (":status" first), its body in
        // DATA frames of 16 KB (the client's SETTINGS_MAX_FRAME_SIZE), the
        // stream ended with the last (on the HEADERS for no body)
        void respond(int fd, h2::Encoder& enc, uint32_t id, const std::vector<std::pair<std::string, std::string>>& fields, const std::string& body,
                     bool reset_after = false) {
            std::string out, block;
            enc.begin_block(block);
            for (auto& [n, v] : fields) {
                enc.encode(block, n, v);
            }
            h2::FrameWriter w(out);
            w.headers(id, reinterpret_cast<const uint8_t*>(block.data()), block.size(), body.empty(), true);
            for (size_t at = 0; at < body.size(); at += 16384) {
                const size_t n = std::min<size_t>(16384, body.size() - at);
                w.data(id, reinterpret_cast<const uint8_t*>(body.data() + at), n, at + n == body.size());
            }
            if (reset_after) {
                w.rst_stream(id, h2::ErrorCode::no_error);
            }
            send_all(fd, out);
        }

        // The case's answer to a request; false when it was not the case's
        bool scripted(int fd, h2::Encoder& enc, uint32_t id) {
            switch (what) {
            case Case::reset_after_end:
                respond(fd, enc, id, {{":status", "200"}, {"content-length", "1048576"}}, std::string(size_t(1) << 20, 'r'), true);
                return true;
            case Case::head_data:
                respond(fd, enc, id, {{":status", "200"}}, std::string(size_t(600) << 10, 'h'));
                return true;
            case Case::length_short:
                respond(fd, enc, id, {{":status", "200"}, {"content-length", "3"}}, "hello");
                return true;
            case Case::length_long:
                respond(fd, enc, id, {{":status", "200"}, {"content-length", "10"}}, "hello");
                return true;
            case Case::length_end_headers:
                respond(fd, enc, id, {{":status", "200"}, {"content-length", "5"}}, "");
                return true;
            case Case::bad_field:
                respond(fd, enc, id, {{":status", "200"}, {"x-a", "b\r\nInjected: 1"}}, "ok");
                return true;
            case Case::bad_informational: {
                std::string out, block;
                enc.begin_block(block);
                enc.encode(block, ":status", "103");
                enc.encode(block, "link", "</a>\r\nInjected: 1");
                h2::FrameWriter(out).headers(id, reinterpret_cast<const uint8_t*>(block.data()), block.size(), false, true);
                send_all(fd, out);
                respond(fd, enc, id, {{":status", "200"}}, "ok");
                return true;
            }
            case Case::five_informational:
            case Case::many_informational: {
                std::string out;
                for (int i = 0; i < (what == Case::five_informational ? 5 : 50); ++i) {
                    std::string block;
                    enc.begin_block(block);
                    enc.encode(block, ":status", "103");
                    enc.encode(block, "link", "</a.css>; rel=preload");
                    h2::FrameWriter(out).headers(id, reinterpret_cast<const uint8_t*>(block.data()), block.size(), false, true);
                }
                send_all(fd, out);
                respond(fd, enc, id, {{":status", "200"}}, "ok");
                return true;
            }
            case Case::bad_trailers: {
                std::string out, head, tail;
                enc.begin_block(head);
                enc.encode(head, ":status", "200");
                enc.encode(tail, "x-sum", "1\r\nInjected: 1");
                h2::FrameWriter w(out);
                w.headers(id, reinterpret_cast<const uint8_t*>(head.data()), head.size(), false, true);
                w.data(id, reinterpret_cast<const uint8_t*>("ok"), 2, false);
                w.headers(id, reinterpret_cast<const uint8_t*>(tail.data()), tail.size(), true, true);
                send_all(fd, out);
                return true;
            }
            case Case::malformed_then_reset: {
                std::string out, block;
                enc.begin_block(block);
                enc.encode(block, ":status", "200");
                enc.encode(block, "content-length", std::to_string(63 * 16384 + 4));
                h2::FrameWriter w(out);
                w.headers(id, reinterpret_cast<const uint8_t*>(block.data()), block.size(), false, true);
                const std::string body(16384, 'm');
                for (int i = 0; i < 63; ++i) {
                    w.data(id, reinterpret_cast<const uint8_t*>(body.data()), body.size(), false);
                }
                send_all(fd, out);
                // the DATA that breaks the length (5 bytes, one past it) and
                // the reset in one small write after a pause: the client
                // reads them together, in one feed (a full frame fills its
                // buffer of a frame alone, and the reset would come in the next)
                ::usleep(50000);
                std::string tail;
                h2::FrameWriter t(tail);
                t.data(id, reinterpret_cast<const uint8_t*>(body.data()), 5, false);
                t.rst_stream(id, h2::ErrorCode::cancel);
                send_all(fd, tail);
                return true;
            }
            case Case::bodiless_length:
                respond(fd, enc, id, {{":status", "304"}, {"content-length", "5"}}, "");
                return true;
            default:
                return false;
            }
        }

        void serve(int fd, int index) {
            timeval tv{30, 0};   // a net (RULES, tests under load), not a measure
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            std::string out;
            h2::FrameWriter(out).settings(nullptr, 0);
            send_all(fd, out);
            h2::Encoder enc;
            h2::Decoder dec;
            std::string in;
            bool preface = false;
            bool first = true;
            char buf[16384];
            for (;;) {
                // until the bytes, the test's end or 30 s (a net, RULES,
                // tests under load, not a measure)
                int waited = 0;
                pollfd p{fd, POLLIN, 0};
                while (!stop && waited < 30000 && ::poll(&p, 1, 50) == 0) {
                    waited += 50;
                }
                if (stop || waited >= 30000) {
                    return;
                }
                auto k = ::recv(fd, buf, sizeof(buf), 0);
                if (k <= 0) {
                    return;
                }
                in.append(buf, size_t(k));
                if (!preface) {
                    if (in.size() < h2::PrefaceSize) {
                        continue;
                    }
                    in.erase(0, h2::PrefaceSize);
                    preface = true;
                }
                for (;;) {
                    auto f = h2::parse_frame(reinterpret_cast<const uint8_t*>(in.data()), in.size(), h2::LargestMaxFrameSize);
                    if (!f || f->size == 0) {
                        break;
                    }
                    const h2::Frame fr = f->frame;
                    const uint32_t id = fr.header.stream;
                    if (fr.type() == h2::FrameType::settings && !fr.ack()) {
                        std::string ack;
                        h2::FrameWriter(ack).settings_ack();
                        send_all(fd, ack);
                    } else if (fr.type() == h2::FrameType::window_update && id == 0) {
                        if (window_updates++ > 0) {
                            window_given += fr.increment;
                        }
                    } else if (fr.type() == h2::FrameType::headers) {
                        (void)dec.decode(fr.payload, 1 << 20);
                        if ((what == Case::reset_after_end || what == Case::malformed_then_reset || (first && index == 0)) && scripted(fd, enc, id)) {
                            first = false;
                        } else if (first && index == 0) {
                            first = false;
                            std::string x;
                            if (what == Case::refused) {
                                h2::FrameWriter(x).rst_stream(id, h2::ErrorCode::refused_stream);
                                send_all(fd, x);
                            } else if (what == Case::goaway) {
                                h2::FrameWriter(x).goaway(id - 2, h2::ErrorCode::no_error);   // this stream never processed
                                send_all(fd, x);
                                ::usleep(100000);
                                return;
                            } else {
                                return;   // cut after the request's head
                            }
                        } else {
                            answer(fd, enc, id);
                        }
                    }
                    in.erase(0, f->size);
                }
            }
        }
    };

    net::http::client h2c_client() {
        net::http::client c;
        c.h2c = true;
        c.timeout = 30s;   // a net (RULES, tests under load), not a measure
        return c;
    }
}

TEST(H2Client_Tests, RefusedStreamRetriedForAnyMethod_8_7) {
    Scripted s(Scripted::Case::refused);
    auto c = h2c_client();
    auto r = c.post(s.url(), "text/plain", "x");
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 200);
    EXPECT_EQ(*r->text(), "ok");
    EXPECT_EQ(s.conns.load(), 1);   // the same connection
}

TEST(H2Client_Tests, AfterGoawayOnlyIdempotentRetried_6_8) {
    {
        Scripted s(Scripted::Case::goaway);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(*r->text(), "ok");
        EXPECT_EQ(s.conns.load(), 2);
    }
    {
        Scripted s(Scripted::Case::goaway);
        auto c = h2c_client();
        auto r = c.post(s.url(), "text/plain", "x");
        EXPECT_FALSE(r);   // not in v1: a POST is not sent again (sketch-http2.md, H5)
        EXPECT_EQ(s.conns.load(), 1);
    }
}

TEST(H2Client_Tests, ConnectionCutAfterTheHead) {
    {
        Scripted s(Scripted::Case::cut);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(*r->text(), "ok");
        EXPECT_EQ(s.conns.load(), 2);
    }
    {
        Scripted s(Scripted::Case::cut);
        auto c = h2c_client();
        auto r = c.post(s.url(), "text/plain", "x");
        EXPECT_FALSE(r);
        EXPECT_EQ(s.conns.load(), 1);
    }
}

// A connection closed is garbage at once: nothing of the client's (its
// ticker asleep for a second among them) keeps it, its TLS state or its
// buffers alive past its end; nor of the server's, its connection's
TEST(H2Client_Tests, AClosedConnectionIsGarbageAtOnce) {
    auto live = [](const std::type_info& type) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (!s.buffers && *s.type == type) {
                n += s.live_objects;
            }
        }
        return n;
    };
    auto live_connections = [&] {
        return live(typeid(net::http::detail::h2::ClientH2)) + live(typeid(net::http::detail::h2::ServerH2));
    };
    // The module's time stopped for the whole test (a manual clock moved
    // only by the test): the tickers sleep through it, so a ticker that held
    // a connection keeps it for good and the wait below ends at its net.
    // Before, a window of 700 ms of a loaded machine's time had to fall
    // within the ticker's second (RULES, tests under load). The
    // GOAWAY, the server's close and the reader's end wait on no timer
    async::manual_clock clock;
    clock.install();
    net::http::server srv;
    srv.h2c = true;
    srv.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.write("ok");
    });
    net::listener listener = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(listener));
    const auto url = sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/");
    {
        net::http::client web;
        web.h2c = true;
        web.timeout = 10s;   // the stream's timers must not keep it either
        {
            auto r = web.get(url);
            ASSERT_TRUE(r) << text(r.error().message());
            EXPECT_EQ(r->proto(), "HTTP/2.0");
            EXPECT_EQ(*r->text(), "ok");
        }
        EXPECT_GE(live(typeid(net::http::detail::h2::ClientH2)), 1u);
        EXPECT_GE(live(typeid(net::http::detail::h2::ServerH2)), 1u);
        // Both tickers' second (a period of a second: idle_timeout 90 s, no
        // timeout of the server's): each ticks once and sleeps again, as a
        // ticker of a connection that has lived a while does. A ticker that
        // kept something of its tick in its frame (a build without
        // optimization keeps every local of a coroutine there: the lock's
        // guard named the connection's lock) held the connection after its
        // end; one that never ticked held nothing (its frame zeroed)
        clock.advance(1s);
        web.close_idle_connections();   // GOAWAY, the server closes, the reader ends
    }
    // gone once the connection has ended (the GOAWAY's round trip, the
    // server's close after it, then the client's reader's end), looked for
    // in real time up to the hang net (30 s, eventually.h), not a measure
    const auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
    size_t left = 1;
    while (left && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(5ms);
        collector::force_collect(true);
        left = live_connections();
    }
    EXPECT_EQ(left, 0u);
    srv.close();
    (void)serving.wait();
    clock.uninstall();
}

// RFC 9113 §8.1: the server answers an upload with the whole response (1 MB
// and END_STREAM) and RST_STREAM NO_ERROR while the upload waits for its
// window. The machine gives back what the stream held when it lets the
// stream go; a read after that gives nothing more. Five rounds of 1 MB, each
// read 100 ms after the reset, give back the 5 MB received: under half the
// connection's 16 MB, no WINDOW_UPDATE on stream 0 past the first. Given
// twice they were 10 MB, past half: one of 8 MB and more
TEST(H2Client_Tests, AResponseResetAfterItsEndIsCreditedOnce_8_1) {
    Scripted s(Scripted::Case::reset_after_end);
    auto c = h2c_client();
    for (int i = 0; i < 5; ++i) {
        SCOPED_TRACE(i);
        // past the server's window of 64 KB: the upload waits when the answer comes
        auto r = c.post(s.url(), "application/octet-stream", sgcl::string(std::string(size_t(1) << 20, 'u')));
        ASSERT_TRUE(r) << text(r.error().message());
        std::this_thread::sleep_for(100ms);   // its DATA and the RST_STREAM read by then
        auto body = r->text();
        ASSERT_TRUE(body) << text(body.error().message());
        EXPECT_EQ(body->size(), size_t(1) << 20);
    }
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(s.conns.load(), 1);
    EXPECT_LE(s.window_given.load(), uint64_t(5) << 20);
}

// DATA on a HEAD's response (a server that should not send it) is given
// back on its own stream: no WINDOW_UPDATE on stream 0 of the stream
// table's empty slot (600 KB past half a stream's window of 1 MB made one);
// the connection serves the next request
TEST(H2Client_Tests, DataOnAHeadResponseGivenBackOnItsStream) {
    Scripted s(Scripted::Case::head_data);
    auto c = h2c_client();
    auto head = c.head(s.url());
    ASSERT_TRUE(head) << text(head.error().message());
    EXPECT_EQ(head->status(), 200);
    auto nothing = head->text();
    ASSERT_TRUE(nothing) << text(nothing.error().message());
    EXPECT_EQ(text(*nothing), "");
    std::this_thread::sleep_for(100ms);   // the 600 KB read by then
    auto next = c.get(s.url());
    ASSERT_TRUE(next) << text(next.error().message());
    auto ok = next->text();
    ASSERT_TRUE(ok) << text(ok.error().message());
    EXPECT_EQ(text(*ok), "ok");
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(s.conns.load(), 1);
    EXPECT_EQ(s.window_updates.load(), 1);   // the connection's first alone
}

// RFC 9113 §8.1.1: a response whose DATA does not add up to its
// content-length is malformed and never accepted (a client "MUST NOT"):
// more bytes than the length, fewer by END_STREAM, HEADERS that end the
// stream with a length above 0. The body's reader gets malformed_response
TEST(H2Client_Tests, AResponseBodyHeldToItsContentLength_8_1_1) {
    for (auto what : {Scripted::Case::length_short, Scripted::Case::length_long}) {
        SCOPED_TRACE(int(what));
        Scripted s(what);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_TRUE(r) << text(r.error().message());   // the head was fine
        auto body = r->text();
        ASSERT_FALSE(body) << text(*body);
        EXPECT_EQ(body.error().code(), net::errc::malformed_response);
    }
    {
        // the HEADERS end the stream: the machine has let it go before the
        // head is judged, and the request still learns its fate, not at its
        // timeout: malformed_response tells it, a request that waited for
        // the timeout failing timed_out (the elapsed time was checked
        // against 5 s: RULES, tests under load)
        Scripted s(Scripted::Case::length_end_headers);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::malformed_response);
    }
}

// RFC 9113 §8.2.1: a response field value with CR LF is malformed: the
// request fails with malformed_response, nothing of it reaches the program
TEST(H2Client_Tests, AResponseFieldWithALineBreakIsMalformed_8_2_1) {
    Scripted s(Scripted::Case::bad_field);
    auto c = h2c_client();
    auto r = c.get(s.url());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::malformed_response);
}

// A body past max_response_body_bytes over HTTP/2: text() fails with
// body_too_large, its stream is reset and what came of it given back, so
// that bodies nobody reads hold neither the stream nor the connection's
// window (16 MB): forty refused bodies of 1 MB on one connection, then a
// small one read whole
TEST(H2Client_Tests, ABodyPastTheLimitHoldsNoWindow) {
    net::http::server srv;
    srv.h2c = true;
    srv.route("GET /big", [](net::http::request, net::http::response_writer w) {
        w.write(sgcl::string(std::string(size_t(1) << 20, 'b')));
    });
    srv.route("GET /small", [](net::http::request, net::http::response_writer w) {
        w.write("ok");
    });
    net::listener listener = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(listener));
    const std::string base = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port());
    {
        net::http::client web;
        web.h2c = true;
        web.timeout = 30s;   // a net (RULES, tests under load), not a measure
        web.max_response_body_bytes = 1000;
        for (int i = 0; i < 40; ++i) {
            SCOPED_TRACE(i);
            auto r = web.get(sgcl::string(base + "/big"));
            ASSERT_TRUE(r) << text(r.error().message());
            EXPECT_EQ(r->proto(), "HTTP/2.0");
            auto body = r->text();
            ASSERT_FALSE(body);
            EXPECT_EQ(body.error().code(), net::errc::body_too_large);
        }
        auto small = web.get(sgcl::string(base + "/small"));
        ASSERT_TRUE(small) << text(small.error().message());
        auto body = small->text();
        ASSERT_TRUE(body) << text(body.error().message());
        EXPECT_EQ(text(*body), "ok");
    }
    srv.close();
    (void)serving.wait();
}

// RFC 9113 §8.2.1 for every field block of a response: a 1xx whose field
// holds CR LF makes the response malformed (the final head that follows is
// not taken), and so do trailers with one (the body's reading fails)
TEST(H2Client_Tests, InformationalAndTrailerFieldsAreHeldToo_8_2_1) {
    {
        Scripted s(Scripted::Case::bad_informational);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::malformed_response);
    }
    {
        Scripted s(Scripted::Case::bad_trailers);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_TRUE(r) << text(r.error().message());
        auto body = r->text();
        ASSERT_FALSE(body);
        EXPECT_EQ(body.error().code(), net::errc::malformed_response);
    }
}

// The interim responses of a stream are at most five, as over HTTP/1.1 (Go's
// max1xxResponses): five and the final head are taken, a sixth is
// malformed_response and the stream is reset (before: any number skipped, a
// server streaming 1xx held the exchange for ever)
TEST(H2Client_Tests, AtMostFiveInterimResponses) {
    {
        Scripted s(Scripted::Case::five_informational);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(r->status(), 200);
        EXPECT_EQ(text(*r->text()), "ok");
    }
    {
        Scripted s(Scripted::Case::many_informational);
        auto c = h2c_client();
        auto r = c.get(s.url());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::malformed_response);
    }
}

// A body past its content-length and the server's RST_STREAM in one read:
// the stream is reset by the server before the client resets it for the
// length, and what it held goes back to the connection's window once,
// with the reset. Five rounds of about 1 MB give back at most the 5 MB
// received (given twice they passed half the 16 MB: a WINDOW_UPDATE of 8 MB
// and more)
TEST(H2Client_Tests, AMalformedBodyResetInTheSameReadIsCreditedOnce) {
    Scripted s(Scripted::Case::malformed_then_reset);
    auto c = h2c_client();
    for (int i = 0; i < 5; ++i) {
        SCOPED_TRACE(i);
        auto r = c.get(s.url());
        ASSERT_TRUE(r) << text(r.error().message());
        auto body = r->text();
        EXPECT_FALSE(body);
    }
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(s.conns.load(), 1);
    EXPECT_LE(s.window_given.load(), uint64_t(5) << 20);
}

// §8.1.1 and RFC 9110 §8.6: a 304 (as a 204 and a response to HEAD) has no
// content whatever its content-length says: HEADERS that end the stream
// with content-length 5 are a whole response, not a malformed one
TEST(H2Client_Tests, ABodilessResponseWithAContentLength_8_1_1) {
    Scripted s(Scripted::Case::bodiless_length);
    auto c = h2c_client();
    auto r = c.get(s.url());
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 304);
    auto body = r->text();
    ASSERT_TRUE(body) << text(body.error().message());
    EXPECT_EQ(text(*body), "");
}
